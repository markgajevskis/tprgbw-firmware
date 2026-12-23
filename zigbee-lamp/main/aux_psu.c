#include "aux_psu.h"
#include "power_policy.h"
#include "sdkconfig.h"
#include "nvs.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

static const char *TAG = "aux_psu";
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static SemaphoreHandle_t s_write_lock;
/* Inhibit AUX until settings have been loaded successfully. */
static uint32_t s_power_mw;

uint32_t aux_psu_power_mw(void)
{
    portENTER_CRITICAL(&s_lock);
    uint32_t mw = s_power_mw;
    portEXIT_CRITICAL(&s_lock);
    return mw;
}

static void publish(uint32_t mw)
{
    portENTER_CRITICAL(&s_lock);
    s_power_mw = mw;
    portEXIT_CRITICAL(&s_lock);
}

esp_err_t aux_psu_init(void)
{
    s_write_lock = xSemaphoreCreateMutex();
    if (!s_write_lock) return ESP_ERR_NO_MEM;
    uint32_t mw = CONFIG_TPRGBW_AUX_POWER_MW;
    nvs_handle_t nvs;
    esp_err_t err = nvs_open("lamp_settings", NVS_READONLY, &nvs);
    bool saved = false;
    if (err == ESP_OK) {
        err = nvs_get_u32(nvs, "aux_power_mw", &mw);
        saved = err == ESP_OK;
        nvs_close(nvs);
    }
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        mw = CONFIG_TPRGBW_AUX_POWER_MW;
    } else if (err != ESP_OK || mw > POWER_AUX_MAX_MW) {
        /* A broken optional setting must not reboot Zigbee or disable USB PD.
         * Do not substitute a potentially higher PSU rating for a bad entry. */
        publish(0);
        ESP_LOGE(TAG, "AUX LEDs inhibited: %s", err == ESP_OK ? "invalid stored rating" : esp_err_to_name(err));
        return ESP_OK;
    }
    publish(mw);
    ESP_LOGI(TAG, "AUX PSU=%lumW (%s)", (unsigned long)mw, saved ? "restored from NVS" : "build default");
    return ESP_OK;
}

static esp_err_t save_power_mw(uint32_t mw)
{
    nvs_handle_t nvs;
    esp_err_t err = nvs_open("lamp_settings", NVS_READWRITE, &nvs);
    if (err != ESP_OK) return err;
    err = nvs_set_u32(nvs, "aux_power_mw", mw);
    if (err == ESP_OK) err = nvs_commit(nvs);
    nvs_close(nvs);
    return err;
}

esp_err_t aux_psu_set_watts(float watts)
{
    uint32_t mw;
    if (!power_aux_watts_to_mw(watts, &mw)) return ESP_ERR_INVALID_ARG;
    if (!s_write_lock) return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(s_write_lock, portMAX_DELAY);
    esp_err_t err = ESP_OK;
    if (mw != aux_psu_power_mw()) {
        err = save_power_mw(mw);
        if (err == ESP_OK) {
            publish(mw);
            ESP_LOGI(TAG, "AUX PSU=%lumW saved; applying new AUX budget", (unsigned long)mw);
        } else ESP_LOGE(TAG, "AUX setting not applied: %s", esp_err_to_name(err));
    }
    xSemaphoreGive(s_write_lock);
    return err;
}
