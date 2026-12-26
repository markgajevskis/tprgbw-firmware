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
enum { EVENT_COUNT = 24, START_ATTEMPTS = 3 };
static QueueHandle_t events;
static modbus_status_t lamp = {.baud = RTU_DEFAULT_BAUD};
static unsigned reply_delay_us;
static portMUX_TYPE status_lock = portMUX_INITIALIZER_UNLOCKED;
static rs485_status_t status;

rs485_status_t rs485_status(void)
{
    portENTER_CRITICAL(&status_lock);
    rs485_status_t snapshot = status;
    portEXIT_CRITICAL(&status_lock);
    return snapshot;
}

static void count_event(uint32_t *counter)
{
    portENTER_CRITICAL(&status_lock);
    ++*counter;
    portEXIT_CRITICAL(&status_lock);
}

/* U3 is half duplex. The UART driver asserts RTS for TX and drops it
 * after the final stop bit. Keep the driver off until setup succeeds. */
static esp_err_t listen_only(void)
{
    /* As with the LEDC pads, leave the IDF output reservation to the peripheral.
     * The pull-down holds DE low during the change of pin ownership. */
    gpio_config_t cfg = {
        .pin_bit_mask = 1ULL << BOARD_RS485_DE, .mode = GPIO_MODE_INPUT,
        .pull_down_en = GPIO_PULLDOWN_ENABLE,
    };
    esp_err_t err = gpio_config(&cfg);
    if (err == ESP_OK) err = gpio_set_level(BOARD_RS485_DE, 0);
    if (err == ESP_OK) err = gpio_set_direction(BOARD_RS485_DE, GPIO_MODE_OUTPUT);
    return err;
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
        portENTER_CRITICAL(&status_lock);
        status.baud = baud;
        portEXIT_CRITICAL(&status_lock);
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
    if (!bytes && !write.count && !write.next_baud) {
        /* Traffic for other lamps is normal. Count only damaged envelopes. */
        if (!modbus_valid_frame(frame, size)) count_event(&status.rx_errors);
        return;
    }
    if (bytes) {
        count_event(&status.requests);
        if (reply_delay_us) esp_rom_delay_us(reply_delay_us);
        size_t queued = 0;
        /* Don't act on a late unicast or transmit over the next request. */
        if (uart_get_buffered_data_len(port, &queued) != ESP_OK || queued) return;
    }
    if (write.count) light_control_write(write.first, write.count, write.rgbw);
    if (bytes) {
        if (uart_write_bytes(port, reply, bytes) != (int)bytes ||
            uart_wait_tx_done(port, pdMS_TO_TICKS(1000)) != ESP_OK) {
            ESP_LOGW(TAG, "Reply interrupted");
            return;
        }
        count_event(&status.replies);
    }
    if (write.next_baud && configure_rate(write.next_baud) != ESP_OK) {
        ESP_LOGW(TAG, "Baud change failed");
        if (configure_rate(lamp.baud) != ESP_OK) ESP_LOGE(TAG, "Power-cycle to restore 19200 baud");
    }
}

static void resync(void)
{
    /* In IDF the byte ring and the notification queue are separate. Mask RX
     * across BOTH resets so a fresh packet cannot lose just its notification.
     * uart_flush_input respects the driver's explicitly disabled RX mask. */
    count_event(&status.rx_errors);
    count_event(&status.resyncs);
    esp_err_t stop = uart_disable_rx_intr(port);
    esp_err_t flush = uart_flush_input(port);
    xQueueReset(events);
    esp_err_t start = uart_enable_rx_intr(port);
    if (stop != ESP_OK || flush != ESP_OK || start != ESP_OK)
        ESP_LOGE(TAG, "UART receive reset failed");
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
        /* A full queue may have lost the event for a write. Drop the backlog
         * before applying anything, including broadcasts. */
        bool lost = event.type == UART_FIFO_OVF || event.type == UART_BUFFER_FULL ||
                    uxQueueMessagesWaiting(events) >= EVENT_COUNT - 1;
        if (!lost && event.type == UART_DATA) {
            if (!discard && event.size > sizeof(frame) - used) {
                count_event(&status.rx_errors);
                discard = true;
            }
            /* Consume exactly the bytes belonging to this event. A later
             * frame may already be queued while flash writes are underway. */
            size_t left = event.size;
            while (left) {
                size_t n = left < sizeof(frame) ? left : sizeof(frame);
                int got = uart_read_bytes(port, discard ? frame : frame + used, n, 0);
                if (got != (int)n) {
                    lost = true;
                    break;
                }
                if (!discard) used += n;
                left -= n;
            }
        } else if (event.type == UART_FRAME_ERR || event.type == UART_PARITY_ERR ||
                   event.type == UART_BREAK) {
            count_event(&status.rx_errors);
            discard = true;
        }
        /* Sample bytes first. With one reader, buffered bytes without a
         * matching event would otherwise suppress replies indefinitely. */
        size_t buffered = 0;
        if (lost || uart_get_buffered_data_len(port, &buffered) != ESP_OK ||
            (buffered && !uxQueueMessagesWaiting(events))) {
            resync();
            used = 0;
            /* A suffix may still be on the wire. Wait for a hardware gap. */
            discard = true;
        } else if (event.type == UART_DATA && event.timeout_flag) {
            if (!discard && used) handle_frame(frame, used);
            used = 0;
            discard = false;
        }
    }
}

/* app_main finishes these bounded attempts before starting the USB settings
 * task. A later USB save therefore cannot change the active address. */
static rs485_state_t start_once(void)
{
    if (listen_only() != ESP_OK) return RS485_PIN_ERROR;
    if (!rs485_read_address(&lamp.address)) return RS485_ADDRESS_ERROR;
    if (!lamp.address) return RS485_OFF;
    lamp.firmware = LAMP_OTA_VERSION;
    if (uart_driver_install(port, 2048, 0, EVENT_COUNT, &events, 0) != ESP_OK)
        return RS485_UART_ERROR;
    esp_err_t err = configure_uart();
    if (err == ESP_OK &&
        xTaskCreate(receive_task, "rs485", 4096, NULL, 3, NULL) == pdPASS)
        return RS485_RUNNING;
    if (uart_driver_delete(port) != ESP_OK) ESP_LOGE(TAG, "UART cleanup failed");
    if (listen_only() != ESP_OK) return RS485_PIN_ERROR;
    return err == ESP_OK ? RS485_TASK_ERROR : RS485_UART_ERROR;
}

void rs485_start(void)
{
    status = (rs485_status_t){0};
    for (unsigned attempt = 1; attempt <= START_ATTEMPTS; ++attempt) {
        if (attempt > 1) vTaskDelay(pdMS_TO_TICKS(250));
        status.attempts = attempt;
        status.state = start_once();
        if (status.state == RS485_OFF) return;
        if (status.state == RS485_RUNNING) {
            status.address = lamp.address;
            ESP_LOGI(TAG, "Modbus RTU address %u, 19200 8N1", lamp.address);
            return;
        }
        status.baud = 0;
        ESP_LOGW(TAG, "Start attempt %u failed (state %d)", attempt, status.state);
    }
    ESP_LOGE(TAG, "RS-485 disabled after %d attempts", START_ATTEMPTS);
}
