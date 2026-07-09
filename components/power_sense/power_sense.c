#include "power_sense.h"
#include "sdkconfig.h"
#include "esp_log.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"

static const char *TAG = "power_sense";

/** 12dB attenuation -- widest input range this ADC supports (~0-2.5V well
 *  characterized); still well short of the sensor's raw ~3.6V, hence the
 *  external divider requirement documented in power_sense.h. */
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
     * line-fitting, newer chips only curve-fitting. Falls back to raw
     * counts (still fine for a simple threshold check) if neither is
     * available/burnt into eFuse. */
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

    ESP_LOGI(TAG, "12V-sense ADC ready on ADC1 channel %d, threshold %dmV",
             CONFIG_POWER_SENSE_ADC_CHANNEL, CONFIG_POWER_SENSE_THRESHOLD_MV);
    return ESP_OK;
}

bool power_sense_12v_present(void) {
    int raw = 0;
    if (adc_oneshot_read(s_adc_handle, (adc_channel_t)CONFIG_POWER_SENSE_ADC_CHANNEL, &raw) != ESP_OK) {
        ESP_LOGW(TAG, "ADC read failed, reporting 12V as absent");
        return false;
    }

    int mv;
    if (s_cali_enabled) {
        adc_cali_raw_to_voltage(s_cali_handle, raw, &mv);
    } else {
        /* Approximate conversion so this stays in the same units as
         * CONFIG_POWER_SENSE_THRESHOLD_MV even without calibration --
         * ESP32's ADC is fixed 12-bit, and DB_12 attenuation's well
         * characterized range tops out around 2500mV. */
        mv = (raw * 2500) / 4095;
    }
    return mv >= CONFIG_POWER_SENSE_THRESHOLD_MV;
}
