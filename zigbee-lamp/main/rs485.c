#include "rs485.h"
#include "board.h"
#include "light_control.h"
#include "modbus.h"
#include "driver/gpio.h"
#include "driver/uart.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

static const char *TAG = "rs485";
static const uart_port_t port = UART_NUM_1;
static QueueHandle_t events;
static modbus_status_t lamp = {.baud = RTU_DEFAULT_BAUD};
static unsigned reply_delay_us;

/* U3 is half duplex. The UART driver asserts RTS for TX and drops it
 * after the final stop bit. Keep the driver off until setup succeeds. */
static esp_err_t listen_only(void)
{
    esp_err_t err = gpio_set_level(BOARD_RS485_DE, 0);
    gpio_config_t cfg = {
        .pin_bit_mask = 1ULL << BOARD_RS485_DE, .mode = GPIO_MODE_OUTPUT,
    };
    return err == ESP_OK ? gpio_config(&cfg) : err;
}

static esp_err_t configure_rate(uint32_t baud)
{
    /* Frame boundaries come from the hardware idle timer, independent
     * of the task tick. Use a fixed ~1.75 ms gap above 19200 baud,
     * capped at the peripheral limit for very fast temporary rates. */
    unsigned symbols = baud <= 19200 ? 3 : (baud * 175u) / 1000000u;
    /* C6 has a 10-bit timeout counter. 8N1 uses ten bits per symbol. */
    if (symbols > 102) symbols = 102;
    esp_err_t err = uart_set_rx_timeout(port, symbols);
    if (err == ESP_OK) err = uart_set_baudrate(port, baud);
    if (err == ESP_OK) {
        lamp.baud = baud;
        /* Complete the remaining fraction of the RTU silent interval
         * before enabling the transmitter. No delay for broadcasts. */
        unsigned gap = baud <= 19200 ? (35000000u + baud - 1) / baud : 1750;
        reply_delay_us = gap - symbols * 10000000u / baud;
    }
    return err;
}

static esp_err_t configure_uart(void)
{
    uart_config_t cfg = {
        .baud_rate = RTU_DEFAULT_BAUD,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    esp_err_t err = uart_param_config(port, &cfg);
    if (err == ESP_OK) err = uart_set_mode(port, UART_MODE_RS485_HALF_DUPLEX);
    if (err == ESP_OK) err = configure_rate(RTU_DEFAULT_BAUD);
    /* Reserve the last byte for a timeout event even at a FIFO boundary. */
    if (err == ESP_OK) uart_set_always_rx_timeout(port, true);
    if (err == ESP_OK)
        err = uart_set_pin(port, BOARD_RS485_TX, BOARD_RS485_RX, BOARD_RS485_DE, UART_PIN_NO_CHANGE);
    return err;
}

static void handle_frame(const uint8_t *frame, size_t size)
{
    uint8_t reply[RTU_MAX_FRAME];
    modbus_write_t write;
    board_rail_t rail = board_read_rail();
    lamp.uptime_ms = esp_timer_get_time() / 1000;
    lamp.rail_adc = rail.rail_adc;
    lamp.temp_adc = rail.temp_adc;
    lamp.rail_mv = rail.rail_mv;
    lamp.temperature = board_temperature_centi_c();
    light_control_read(lamp.rgbw);
    size_t bytes = modbus_process(&lamp, frame, size, reply, &write);
    if (write.count) light_control_write(write.first, write.count, write.rgbw);
    if (bytes) {
        if (reply_delay_us) esp_rom_delay_us(reply_delay_us);
        size_t queued = 0;
        if (uart_get_buffered_data_len(port, &queued) != ESP_OK || queued) return;
        if (uart_write_bytes(port, reply, bytes) != (int)bytes ||
            uart_wait_tx_done(port, pdMS_TO_TICKS(1000)) != ESP_OK) {
            ESP_LOGW(TAG, "Reply interrupted");
            return;
        }
    }
    if (write.next_baud && configure_rate(write.next_baud) != ESP_OK) {
        ESP_LOGW(TAG, "Baud change failed");
        if (configure_rate(lamp.baud) != ESP_OK) ESP_LOGE(TAG, "Power-cycle to restore 19200 baud");
    }
}

static void receive_task(void *arg)
{
    (void)arg;
    uint8_t frame[RTU_MAX_FRAME];
    size_t used = 0;
    bool discard = false;
    uart_event_t event;
    for (;;) {
        if (!xQueueReceive(events, &event, portMAX_DELAY)) continue;
        if (event.type == UART_FIFO_OVF || event.type == UART_BUFFER_FULL) {
            uart_flush_input(port);
            xQueueReset(events);
            used = 0;
            discard = true;
        } else if (event.type == UART_DATA) {
            if (event.size > sizeof(frame) - used) discard = true;
            /* Consume exactly the bytes belonging to this event. A later
             * frame may already be queued while flash writes are underway. */
            size_t left = event.size;
            while (left) {
                size_t n = left < sizeof(frame) ? left : sizeof(frame);
                int got = uart_read_bytes(port, discard ? frame : frame + used, n, 0);
                if (got != (int)n) {
                    discard = true;
                    break;
                }
                if (!discard) used += n;
                left -= n;
            }
            if (event.timeout_flag) {
                if (!discard) handle_frame(frame, used);
                used = 0;
                discard = false;
            }
        } else if (event.type == UART_FRAME_ERR || event.type == UART_PARITY_ERR ||
                   event.type == UART_BREAK) {
            discard = true;
        }
    }
}

void rs485_start(void)
{
    if (listen_only() != ESP_OK || !rs485_read_address(&lamp.address)) {
        ESP_LOGE(TAG, "Could not initialize address or direction pin. RS-485 disabled");
        return;
    }
    if (!lamp.address) return;
    lamp.firmware = LAMP_OTA_VERSION;
    esp_err_t err = uart_driver_install(port, 2048, 0, 24, &events, 0);
    if (err == ESP_OK) {
        err = configure_uart();
        if (err == ESP_OK) {
            if (xTaskCreate(receive_task, "rs485", 4096, NULL, 3, NULL) == pdPASS) {
                ESP_LOGI(TAG, "Modbus RTU address %u, 19200 8N1", lamp.address);
                return;
            }
            err = ESP_ERR_NO_MEM;
        }
        uart_driver_delete(port);
        listen_only();
    }
    ESP_LOGE(TAG, "RS-485 disabled: %s", esp_err_to_name(err));
}
