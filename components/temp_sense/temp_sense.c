#include "temp_sense.h"
#include "sdkconfig.h"
#include <stdlib.h>
#include "esp_log.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"

static const char *TAG = "temp_sense";

/** 6dB attenuation (~150-1750mV characterized on ESP32) -- unlike
 *  power_sense's ACS712 (~1.6V typical, wants the full ~0-2.5V DB_12 range),
 *  the LM35 only outputs a few hundred mV at everyday temperatures (10mV/C:
 *  400mV at 40C) and still tops out at 1500mV even at a scorching 150C, well
 *  inside DB_6's range. DB_12's wider ~2.5V span spreads the same 12-bit ADC
 *  resolution across a range the LM35 mostly never uses, so DB_6 gives
 *  meaningfully better resolution and characterization accuracy exactly
 *  where actual readings fall. See also TEMP_SENSE_OVERSAMPLE_COUNT --
 *  attenuation choice only helps the ADC's characterization curve, it does
 *  nothing for the sample-to-sample noise a single one-shot read carries. */
#define TEMP_SENSE_ATTEN    ADC_ATTEN_DB_6
#define TEMP_SENSE_BITWIDTH ADC_BITWIDTH_DEFAULT
/** Uncalibrated fallback full-scale voltage for TEMP_SENSE_ATTEN (see
 *  temp_sense_read_mv()) -- update this together if TEMP_SENSE_ATTEN ever
 *  changes, they describe the same setting. */
#define TEMP_SENSE_FALLBACK_FULLSCALE_MV 1750

/** Borrowed from power_sense (see temp_sense_init()) -- NOT owned here, so
 *  temp_sense must never call adc_oneshot_del_unit() on it. */
static adc_oneshot_unit_handle_t s_adc_handle;
static adc_cali_handle_t         s_cali_handle;
static bool                      s_cali_enabled = false;

esp_err_t temp_sense_init(adc_oneshot_unit_handle_t adc1_handle) {
    if (!adc1_handle) {
        ESP_LOGE(TAG, "no ADC1 handle given -- power_sense_init() must run first and succeed");
        return ESP_ERR_INVALID_STATE;
    }
    s_adc_handle = adc1_handle;

    adc_oneshot_chan_cfg_t chan_cfg = {
        .atten    = TEMP_SENSE_ATTEN,
        .bitwidth = TEMP_SENSE_BITWIDTH,
    };
    esp_err_t err = adc_oneshot_config_channel(s_adc_handle, (adc_channel_t)CONFIG_TEMP_SENSE_ADC_CHANNEL, &chan_cfg);
    if (err != ESP_OK) return err;

    /* Calibration scheme differs by chip; ESP32 (original) only supports
     * line-fitting, newer chips only curve-fitting. Falls back to the
     * uncalibrated approximation in temp_sense_read_mv() if neither is
     * available/burnt into eFuse -- coarser, but still usable. */
#if ADC_CALI_SCHEME_CURVE_FITTING_SUPPORTED
    adc_cali_curve_fitting_config_t cali_cfg = {
        .unit_id  = ADC_UNIT_1,
        .chan     = CONFIG_TEMP_SENSE_ADC_CHANNEL,
        .atten    = TEMP_SENSE_ATTEN,
        .bitwidth = TEMP_SENSE_BITWIDTH,
    };
    s_cali_enabled = (adc_cali_create_scheme_curve_fitting(&cali_cfg, &s_cali_handle) == ESP_OK);
#elif ADC_CALI_SCHEME_LINE_FITTING_SUPPORTED
    adc_cali_line_fitting_config_t cali_cfg = {
        .unit_id  = ADC_UNIT_1,
        .atten    = TEMP_SENSE_ATTEN,
        .bitwidth = TEMP_SENSE_BITWIDTH,
    };
    s_cali_enabled = (adc_cali_create_scheme_line_fitting(&cali_cfg, &s_cali_handle) == ESP_OK);
#endif
    if (!s_cali_enabled) {
        ESP_LOGW(TAG, "ADC calibration unavailable on this chip/eFuse, falling back to raw counts");
    }

    ESP_LOGI(TAG, "LM35 ADC ready on ADC1 channel %d (%dmV/C)",
             CONFIG_TEMP_SENSE_ADC_CHANNEL, CONFIG_TEMP_SENSE_MV_PER_C);
    return ESP_OK;
}

/**
 * @brief One "reading": CONFIG_TEMP_SENSE_OVERSAMPLE_COUNT raw ADC samples,
 *        flat-averaged, converted to mV. This is the unit temp_sense_read_mv()
 *        takes CONFIG_TEMP_SENSE_SPIKE_SAMPLE_COUNT of before trimming --
 *        oversampling smooths ordinary sample-to-sample noise *within* one
 *        reading, the outer trimmed mean catches rarer, larger excursions
 *        (e.g. an RF burst from the cellular modem) that could still bias
 *        even a single averaged reading if unlucky.
 * @return mV, or a negative value on an ADC read error.
 */
static int read_one_mv(void) {
    int64_t raw_sum = 0;
    for (int i = 0; i < CONFIG_TEMP_SENSE_OVERSAMPLE_COUNT; i++) {
        int raw = 0;
        if (adc_oneshot_read(s_adc_handle, (adc_channel_t)CONFIG_TEMP_SENSE_ADC_CHANNEL, &raw) != ESP_OK) {
            return -1;
        }
        raw_sum += raw;
    }
    int raw_avg = (int)(raw_sum / CONFIG_TEMP_SENSE_OVERSAMPLE_COUNT);

    int mv;
    if (s_cali_enabled) {
        adc_cali_raw_to_voltage(s_cali_handle, raw_avg, &mv);
    } else {
        /* Approximate conversion without calibration -- ESP32's ADC is
         * fixed 12-bit; see TEMP_SENSE_FALLBACK_FULLSCALE_MV for
         * TEMP_SENSE_ATTEN's well-characterized top end. */
        mv = (raw_avg * TEMP_SENSE_FALLBACK_FULLSCALE_MV) / 4095;
    }
    return mv;
}

/** @brief qsort() comparator for plain ints, ascending. */
static int cmp_int(const void *a, const void *b) {
    return *(const int *)a - *(const int *)b;
}

int temp_sense_read_mv(void) {
    /* Take CONFIG_TEMP_SENSE_SPIKE_SAMPLE_COUNT independent readings (each
     * already an oversampled average -- see read_one_mv()), sort them, and
     * average everything except the CONFIG_TEMP_SENSE_SPIKE_TRIM_COUNT
     * lowest and highest -- a simple trimmed mean, catching whatever spikes
     * actually show up on a given call rather than assuming a fixed count
     * always will. This costs CONFIG_TEMP_SENSE_SPIKE_SAMPLE_COUNT *
     * CONFIG_TEMP_SENSE_OVERSAMPLE_COUNT ADC conversions total (still well
     * under a millisecond), fine given this is only ever called for a
     * status report, never in a hot loop. */
    int samples[CONFIG_TEMP_SENSE_SPIKE_SAMPLE_COUNT];
    for (int i = 0; i < CONFIG_TEMP_SENSE_SPIKE_SAMPLE_COUNT; i++) {
        int mv = read_one_mv();
        if (mv < 0) {
            ESP_LOGW(TAG, "ADC read failed, reporting 0mV");
            return 0;
        }
        samples[i] = mv;
    }
    qsort(samples, CONFIG_TEMP_SENSE_SPIKE_SAMPLE_COUNT, sizeof(int), cmp_int);

    /* Defensive: never trim away every sample, however the two Kconfig
     * values happen to be set relative to each other. */
    int trim = CONFIG_TEMP_SENSE_SPIKE_TRIM_COUNT;
    if (trim * 2 >= CONFIG_TEMP_SENSE_SPIKE_SAMPLE_COUNT) {
        trim = (CONFIG_TEMP_SENSE_SPIKE_SAMPLE_COUNT - 1) / 2;
    }
    int64_t sum = 0;
    int kept = 0;
    for (int i = trim; i < CONFIG_TEMP_SENSE_SPIKE_SAMPLE_COUNT - trim; i++) {
        sum += samples[i];
        kept++;
    }
    return (int)(sum / kept) - CONFIG_TEMP_SENSE_OFFSET_MV;
}

int temp_sense_calc_deci_c(int mv) {
    return (mv * 10) / CONFIG_TEMP_SENSE_MV_PER_C;
}

int temp_sense_read_deci_c(void) {
    return temp_sense_calc_deci_c(temp_sense_read_mv());
}
