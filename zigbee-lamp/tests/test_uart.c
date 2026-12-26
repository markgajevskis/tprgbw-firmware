/* Drive the production UART task with ordered FIFO and timeout events. */
#include <assert.h>
#include <setjmp.h>
#include <stdio.h>
#include <string.h>
#include "board.h"
#include "rs485.h"
#include "driver/gpio.h"
#include "driver/uart.h"
#include "freertos/FreeRTOS.h"

static void (*receive)(void *);
static jmp_buf finish;
static uint8_t address, simulated_queue;
static bool installed, sending, rx_masked, during_flush, short_read;
static unsigned fail_config, fail_task, fail_read, delays;
static unsigned baud, writes, replies, flushes, followups;
static uint8_t ring[2048];
static uart_event_t pending[24];
static size_t available, queued;
static const uint8_t command[] = {1,6,1,16,0,255,0xc9,0xb3};
static const uint8_t speed[] = {0,6,1,6,4,128,0x6a,0x86};

bool rs485_read_address(uint8_t *out)
{
    if (fail_read) { --fail_read; return false; }
    *out = address;
    return true;
}
void vTaskDelay(unsigned ms) { assert(ms == 250); ++delays; }
int64_t esp_timer_get_time(void) { return 2000000; }
board_rail_t board_read_rail(void) { return (board_rail_t){0}; }
int16_t board_temperature_centi_c(void) { return 2500; }
void light_control_read(uint16_t rgbw[4]) { memset(rgbw, 0, 8); }
void light_control_write(uint8_t first, uint8_t count, const uint16_t *value)
{
    assert(first == 0 && count == 1 && value[0] == 255);
    ++writes;
}
esp_err_t gpio_set_level(gpio_num_t pin, int level)
{
    assert(pin == 7 && level == 0);
    return ESP_OK;
}
esp_err_t gpio_config(const gpio_config_t *c)
{
    assert(c->mode == GPIO_MODE_INPUT && c->pull_down_en && c->pin_bit_mask == (1ULL << 7));
    return ESP_OK;
}
esp_err_t gpio_set_direction(gpio_num_t pin, int mode)
{
    assert(pin == 7 && mode == GPIO_MODE_OUTPUT);
    return ESP_OK;
}
esp_err_t uart_driver_install(int p, int rx, int tx, int size, QueueHandle_t *out, int flags)
{
    assert(p == 1 && rx == sizeof(ring) && !tx && size == 24 && !flags && !installed);
    *out = &simulated_queue;
    installed = true;
    return ESP_OK;
}
esp_err_t uart_driver_delete(int p) { assert(p == 1); installed = false; return ESP_OK; }
esp_err_t uart_param_config(int p, const uart_config_t *c)
{
    assert(p == 1 && c->baud_rate == 19200 && c->data_bits == UART_DATA_8_BITS &&
           c->parity == UART_PARITY_DISABLE && c->stop_bits == UART_STOP_BITS_1 &&
           c->flow_ctrl == UART_HW_FLOWCTRL_DISABLE);
    if (fail_config) { --fail_config; return ESP_FAIL; }
    return ESP_OK;
}
esp_err_t uart_set_mode(int p, int mode)
{
    assert(p == 1 && mode == UART_MODE_RS485_HALF_DUPLEX);
    return ESP_OK;
}
esp_err_t uart_set_rx_timeout(int p, uint8_t gap)
{
    assert(p == 1 && gap >= 3 && gap <= 102);
    return ESP_OK;
}
esp_err_t uart_set_baudrate(int p, uint32_t rate)
{
    assert(p == 1 && !sending);
    baud = rate;
    return ESP_OK;
}
void uart_set_always_rx_timeout(int p, bool enabled) { assert(p == 1 && enabled); }
esp_err_t uart_set_pin(int p, int tx, int rx, int rts, int cts)
{
    assert(p == 1 && tx == 18 && rx == 19 && rts == 7 && cts == UART_PIN_NO_CHANGE);
    return ESP_OK;
}
esp_err_t uart_get_buffered_data_len(int p, size_t *n) { assert(p == 1); *n = available; return ESP_OK; }
void esp_rom_delay_us(uint32_t us) { assert(us && us < 5000); }
int uart_read_bytes(int p, void *out, size_t n, uint32_t ticks)
{
    assert(p == 1 && !ticks && n <= available);
    if (short_read) { --n; short_read = false; }
    memcpy(out, ring, n);
    available -= n;
    memmove(ring, ring + n, available);
    return n;
}
int uart_write_bytes(int p, const void *buf, size_t n)
{
    assert(p == 1 && !sending && n == 8 && !memcmp(buf, command, n));
    sending = true;
    ++replies;
    return n;
}
esp_err_t uart_wait_tx_done(int p, uint32_t ticks)
{
    assert(p == 1 && ticks && sending);
    sending = false;
    return ESP_OK;
}
/* IDF places bytes in the ring before attempting to post a notification.
 * A full notification queue leaves the bytes in the ring. */
static void enqueue(int type, const uint8_t *data, size_t n, bool timeout)
{
    assert(!rx_masked && available + n <= sizeof(ring));
    if (n) memcpy(ring + available, data, n);
    available += n;
    if (queued < 24)
        pending[queued++] = (uart_event_t){.type = type, .size = n, .timeout_flag = timeout};
}

static void request(void) { enqueue(UART_DATA, command, sizeof(command), true); }

esp_err_t uart_disable_rx_intr(int p) { assert(p == 1 && !rx_masked); rx_masked = true; return ESP_OK; }
esp_err_t uart_flush_input(int p)
{
    assert(p == 1 && rx_masked);
    ++flushes;
    available = 0;
    return ESP_OK;
}
void xQueueReset(QueueHandle_t q)
{
    assert(q == &simulated_queue && rx_masked);
    queued = 0;
}
esp_err_t uart_enable_rx_intr(int p)
{
    assert(p == 1 && rx_masked);
    rx_masked = false;
    /* A packet received during the reset can only be posted after unmask. */
    if (during_flush) { during_flush = false; request(); }
    return ESP_OK;
}
unsigned uxQueueMessagesWaiting(QueueHandle_t q) { assert(q == &simulated_queue); return queued; }

int xTaskCreate(void (*task)(void *), const char *name, unsigned stack,
                void *arg, unsigned priority, void *handle)
{
    assert(name && stack && !arg && priority && !handle);
    if (fail_task) { --fail_task; return 0; }
    receive = task;
    return pdPASS;
}

int xQueueReceive(QueueHandle_t q, void *ptr, uint32_t ticks)
{
    assert(q == &simulated_queue && ticks == portMAX_DELAY && !rx_masked);
    if (!queued && followups) { --followups; request(); }
    if (!queued) longjmp(finish, 1);
    *(uart_event_t *)ptr = pending[0];
    --queued;
    memmove(pending, pending + 1, queued * sizeof(*pending));
    return 1;
}

static void drive(unsigned clean_requests)
{
    followups = clean_requests;
    writes = replies = flushes = 0;
    if (!setjmp(finish)) receive(NULL);
    assert(!sending && !rx_masked && !available && !queued && !followups);
}

int main(void)
{
    rs485_start();
    assert(!installed && !receive && !delays && rs485_status().state == RS485_OFF);
    address = 1;
    fail_config = 3;
    rs485_start();
    assert(!installed && !receive && delays == 2);
    rs485_status_t s = rs485_status();
    assert(s.state == RS485_UART_ERROR && s.attempts == 3 && !s.address && !s.baud);
    fail_read = 3;
    rs485_start();
    assert(rs485_status().state == RS485_ADDRESS_ERROR && !installed && !receive);
    fail_task = 3;
    rs485_start();
    assert(rs485_status().state == RS485_TASK_ERROR && !installed && !receive);
    fail_read = 1;
    fail_config = 1;
    rs485_start();
    assert(installed && receive && baud == 19200);
    s = rs485_status();
    assert(s.state == RS485_RUNNING && s.attempts == 3 && s.address == 1 && s.baud == baud);
    address = 8; /* USB has written another address without restarting. */
    enqueue(UART_DATA, command, 3, false);
    enqueue(UART_DATA, command + 3, 5, true);
    drive(0);
    s = rs485_status();
    assert(s.address == 1 && s.requests == 1 && s.replies == 1 && !s.rx_errors);
    assert(writes == 1 && replies == 1 && !flushes);

    enqueue(UART_FRAME_ERR, NULL, 0, false);
    drive(2);
    assert(writes == 1 && replies == 1 && !flushes);
    uint8_t oversized[250] = {0};
    enqueue(UART_DATA, oversized, sizeof(oversized), false);
    request(); /* The suffix of the oversized frame must not execute. */
    drive(1);
    assert(writes == 1 && replies == 1 && !flushes);

    const uint8_t bad_crc[] = {1,6,1,16,0,255,0xc9,0};
    const uint8_t foreign[] = {4,3,1,0,0,6,0xc4,0x61};
    enqueue(UART_DATA, bad_crc, sizeof(bad_crc), true);
    enqueue(UART_DATA, foreign, sizeof(foreign), true);
    drive(0);
    s = rs485_status();
    assert(!writes && !replies && s.rx_errors == 3 && s.requests == 3 && s.replies == 3);

    request();
    request(); /* A newer request is already buffered. Suppress the late one. */
    drive(0);
    assert(writes == 1 && replies == 1 && !flushes && rs485_status().requests == 5);

    /* 25 packets, room for only 24 notifications. Neither an old unicast
     * nor a stale broadcast baud change may execute from the backlog. */
    enqueue(UART_DATA, speed, sizeof(speed), true);
    for (int i = 0; i < 24; ++i) request();
    assert(queued == 24 && available == 200);
    drive(1000);
    assert(baud == 19200 && writes == 999 && replies == 999 && flushes == 1);

    /* Lost event without a visible full queue. Buffer still contains the bytes. */
    request();
    request();
    --queued;
    drive(1000);
    assert(writes == 999 && replies == 999 && flushes == 1);
    during_flush = true;
    enqueue(UART_FIFO_OVF, NULL, 0, false);
    drive(1000);
    assert(writes == 1000 && replies == 1000 && flushes == 1);
    short_read = true;
    request();
    drive(2);
    assert(writes == 1 && replies == 1 && flushes == 1);
    s = rs485_status();
    assert(s.resyncs == 4 && s.rx_errors == 7 && s.requests == s.replies + 1);
    enqueue(UART_DATA, speed, sizeof(speed), true);
    drive(0);
    assert(baud == 115200 && rs485_status().baud == 115200 && !writes && !replies);
    puts("RS-485 startup retries, RX loss, late writes, recovery, diagnostics and baud: PASS");
}
