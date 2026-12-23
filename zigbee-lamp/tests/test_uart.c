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
static bool installed, sending, fail_config;
static unsigned step, baud, writes, replies, flushes;
static uint8_t data[256];
static const uint8_t command[] = {1,6,1,16,0,255,0xc9,0xb3};
static const uint8_t speed[] = {0,6,1,6,4,128,0x6a,0x86};

bool rs485_read_address(uint8_t *out) { *out = address; return true; }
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
    assert(c->mode == GPIO_MODE_OUTPUT && c->pin_bit_mask == (1ULL << 7));
    return ESP_OK;
}
esp_err_t uart_driver_install(int p, int rx, int tx, int size, QueueHandle_t *out, int flags)
{
    assert(p == 1 && rx >= 256 && !tx && size && !flags && !installed);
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
    return fail_config ? ESP_FAIL : ESP_OK;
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
esp_err_t uart_get_buffered_data_len(int p, size_t *n) { assert(p == 1); *n = 0; return ESP_OK; }
void esp_rom_delay_us(uint32_t us) { assert(us && us < 5000); }
int uart_read_bytes(int p, void *out, size_t n, uint32_t ticks)
{
    assert(p == 1 && !ticks && n <= sizeof(data));
    memcpy(out, data, n);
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
esp_err_t uart_flush_input(int p) { assert(p == 1); ++flushes; return ESP_OK; }
void xQueueReset(QueueHandle_t q) { assert(q == &simulated_queue); }

int xTaskCreate(void (*task)(void *), const char *name, unsigned stack,
                void *arg, unsigned priority, void *handle)
{
    assert(name && stack && !arg && priority && !handle);
    receive = task;
    return pdPASS;
}

int xQueueReceive(QueueHandle_t q, void *ptr, uint32_t ticks)
{
    assert(q == &simulated_queue && ticks == portMAX_DELAY);
    uart_event_t event = {.type = UART_DATA, .size = 8, .timeout_flag = true};
    memcpy(data, command, 8);
    switch (step++) {
    case 0: event.size = 3; event.timeout_flag = false; break;
    case 1: assert(!writes); event.size = 5; memcpy(data, command + 3, 5); break;
    case 2: assert(replies == 1 && writes == 1); event.type = UART_FRAME_ERR; break;
    case 3: break; /* Discard through the first gap following an error. */
    case 4: event.type = UART_FIFO_OVF; break;
    case 5: break;
    case 6: event.size = 250; event.timeout_flag = false; break;
    case 7: break; /* A valid-looking suffix of an oversized request. */
    case 8: assert(replies == 1 && writes == 1); memcpy(data, speed, 8); break;
    case 9: assert(baud == 115200 && replies == 1); break;
    default: longjmp(finish, 1);
    }
    *(uart_event_t *)ptr = event;
    return 1;
}

int main(void)
{
    rs485_start();
    assert(!installed && !receive);
    address = 1;
    fail_config = true;
    rs485_start();
    assert(!installed && !receive);
    fail_config = false;
    rs485_start();
    assert(installed && receive && baud == 19200);
    if (!setjmp(finish)) receive(NULL);
    assert(replies == 2 && writes == 2 && flushes == 1 && !sending);
    puts("RS-485 UART pins, opt-in, split requests, errors, overflow recovery and silent baud change: PASS");
}
