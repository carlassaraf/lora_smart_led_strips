#include "power_sense.h"
#include "sdkconfig.h"
#include "esp_log.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"

static const char *TAG = "power_sense";

/** 12dB attenuation -- widest input range this ADC supports (~0-2.5V well
 *  characterized). See power_sense.h for how that relates to the sensor's
 *  calibrated output range and the lack of a divider on this hardware. */
#define POWER_SENSE_ATTEN    ADC_ATTEN_DB_12
#define POWER_SENSE_BITWIDTH ADC_BITWIDTH_DEFAULT

static adc_oneshot_unit_handle_t s_adc_handle;
static adc_cali_handle_t         s_cali_handle;
static bool                      s_cali_enabled = false;

esp_err_t power_sense_init(void) {
    adc_oneshot_unit_init_cfg_t init_cfg = {
        .unit_id = ADC_UNIT_1,
    };
    esp_err_t err = adc_oneshot_new_unit(&init_cfg, &s_adc_handle);
    if (err != ESP_OK) return err;

    adc_oneshot_chan_cfg_t chan_cfg = {
        .atten    = POWER_SENSE_ATTEN,
        .bitwidth = POWER_SENSE_BITWIDTH,
    };
    err = adc_oneshot_config_channel(s_adc_handle, (adc_channel_t)CONFIG_POWER_SENSE_ADC_CHANNEL, &chan_cfg);
    if (err != ESP_OK) return err;

    /* Calibration scheme differs by chip; ESP32 (original) only supports
     * line-fitting, newer chips only curve-fitting. Falls back to the
     * uncalibrated approximation in power_sense_read_mv() if neither is
     * available/burnt into eFuse -- coarser, but still usable given the
     * calibration constants are themselves an empirical fit, not a precise
     * datasheet value. */
#if ADC_CALI_SCHEME_CURVE_FITTING_SUPPORTED
    adc_cali_curve_fitting_config_t cali_cfg = {
        .unit_id  = ADC_UNIT_1,
        .chan     = CONFIG_POWER_SENSE_ADC_CHANNEL,
        .atten    = POWER_SENSE_ATTEN,
        .bitwidth = POWER_SENSE_BITWIDTH,
    };
    s_cali_enabled = (adc_cali_create_scheme_curve_fitting(&cali_cfg, &s_cali_handle) == ESP_OK);
#elif ADC_CALI_SCHEME_LINE_FITTING_SUPPORTED
    adc_cali_line_fitting_config_t cali_cfg = {
        .unit_id  = ADC_UNIT_1,
        .atten    = POWER_SENSE_ATTEN,
        .bitwidth = POWER_SENSE_BITWIDTH,
    };
    s_cali_enabled = (adc_cali_create_scheme_line_fitting(&cali_cfg, &s_cali_handle) == ESP_OK);
#endif
    if (!s_cali_enabled) {
        ESP_LOGW(TAG, "ADC calibration unavailable on this chip/eFuse, falling back to raw counts");
    }

    ESP_LOGI(TAG, "12V-sense ADC ready on ADC1 channel %d, zero point %dmV (%dmV/%dmA)",
             CONFIG_POWER_SENSE_ADC_CHANNEL, CONFIG_POWER_SENSE_ZERO_MV,
             CONFIG_POWER_SENSE_SENSITIVITY_MV, CONFIG_POWER_SENSE_SENSITIVITY_MA);
    return ESP_OK;
}

adc_oneshot_unit_handle_t power_sense_get_adc_handle(void) {
    return s_adc_handle;
}

int power_sense_read_mv(void) {
    int raw = 0;
    if (adc_oneshot_read(s_adc_handle, (adc_channel_t)CONFIG_POWER_SENSE_ADC_CHANNEL, &raw) != ESP_OK) {
        ESP_LOGW(TAG, "ADC read failed, reporting 0mV");
        return 0;
    }

    int mv;
    if (s_cali_enabled) {
        adc_cali_raw_to_voltage(s_cali_handle, raw, &mv);
    } else {
        /* Approximate conversion without calibration -- ESP32's ADC is
         * fixed 12-bit, and DB_12 attenuation's well characterized range
         * tops out around 2500mV. */
        mv = (raw * 2500) / 4095;
    }
    return mv;
}

int power_sense_calc_ma(int mv) {
    int delta_mv = mv - CONFIG_POWER_SENSE_ZERO_MV;
    int ma = (delta_mv * CONFIG_POWER_SENSE_SENSITIVITY_MA) / CONFIG_POWER_SENSE_SENSITIVITY_MV;
    return ma > 0 ? ma : 0;
}

int power_sense_read_ma(void) {
    return power_sense_calc_ma(power_sense_read_mv());
}
