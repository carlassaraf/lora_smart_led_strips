#include "temp_sense.h"
#include "sdkconfig.h"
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

int temp_sense_read_mv(void) {
    /* Averaged over CONFIG_TEMP_SENSE_OVERSAMPLE_COUNT raw samples rather
     * than trusting a single one-shot read -- see the Kconfig help text.
     * The LM35's whole everyday-temperature signal is a few hundred mV, so
     * the same absolute sample-to-sample ADC noise that's negligible for
     * power_sense's ~1.6V ACS712 signal is a large relative swing here. */
    int64_t raw_sum = 0;
    for (int i = 0; i < CONFIG_TEMP_SENSE_OVERSAMPLE_COUNT; i++) {
        int raw = 0;
        if (adc_oneshot_read(s_adc_handle, (adc_channel_t)CONFIG_TEMP_SENSE_ADC_CHANNEL, &raw) != ESP_OK) {
            ESP_LOGW(TAG, "ADC read failed, reporting 0mV");
            return 0;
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

int temp_sense_calc_deci_c(int mv) {
    return (mv * 10) / CONFIG_TEMP_SENSE_MV_PER_C;
}

int temp_sense_read_deci_c(void) {
    return temp_sense_calc_deci_c(temp_sense_read_mv());
}
