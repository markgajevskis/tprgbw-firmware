#include "usb_settings.h"
#include "board.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"

bool usb_store_setting(const char *key, uint32_t value)
{
    nvs_handle_t nvs;
    esp_err_t err = nvs_open("lamp_settings", NVS_READWRITE, &nvs);
    if (err != ESP_OK) return false;
    err = nvs_set_u32(nvs, key, value);
    if (err == ESP_OK) err = nvs_commit(nvs);
    uint32_t check = 0;
    if (err == ESP_OK) err = nvs_get_u32(nvs, key, &check);
    nvs_close(nvs);
    return err == ESP_OK && check == value;
}

/* Power settings use the same PWM shutdown as PD maintenance.
 * Only a successful call owns the maintenance lock. */
const char *usb_begin_change(void)
{
    if (!board_read_rail().lights_off) return "LIGHTS";
    if (!board_try_begin_maintenance()) return "BUSY";
    const int64_t deadline = esp_timer_get_time() + 250000;
    while (!board_maintenance_ready()) {
        if (esp_timer_get_time() >= deadline) {
            board_end_maintenance();
            return "BUSY";
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    return NULL;
}
