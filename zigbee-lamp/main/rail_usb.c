#include "rail_calibration.h"
#include "rs485.h"
#include "driver/usb_serial_jtag.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "rail_usb";

static void rail_usb_task(void *arg)
{
    (void)arg;
    char line[RAIL_LINE_SIZE], reply[RAIL_LINE_SIZE];
    size_t used = 0;
    for (;;) {
        uint8_t bytes[64];
        int count = usb_serial_jtag_read_bytes(bytes, sizeof(bytes), portMAX_DELAY);
        if (count <= 0) vTaskDelay(pdMS_TO_TICKS(100));
        for (int i = 0; i < count; ++i) {
            uint8_t c = bytes[i];
            if (c == '\r' || c == '\n') {
                if (used && used < sizeof(line)) {
                    line[used] = '\0';
                    if (rs485_usb_command(line, reply) || rail_command(line, reply))
                        ESP_LOGI(TAG, "%s", reply);
                }
                used = 0;
            } else if (used >= sizeof(line) - 1 || c < ' ' || c > '~') {
                used = sizeof(line); /* Discard the whole malformed line. */
            } else {
                line[used++] = (char)c;
            }
        }
    }
}

void rail_usb_start(void)
{
    if (xTaskCreate(rail_usb_task, "rail_usb", 4096, NULL, 3, NULL) != pdPASS)
        ESP_LOGE(TAG, "USB calibration unavailable");
}
