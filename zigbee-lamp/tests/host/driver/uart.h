#pragma once
#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"
#include "freertos/queue.h"
typedef int uart_port_t;
enum { UART_NUM_1 = 1, UART_DATA_8_BITS, UART_PARITY_DISABLE, UART_STOP_BITS_1,
       UART_HW_FLOWCTRL_DISABLE, UART_SCLK_DEFAULT, UART_MODE_RS485_HALF_DUPLEX,
       UART_PIN_NO_CHANGE, UART_DATA, UART_FIFO_OVF, UART_BUFFER_FULL, UART_FRAME_ERR,
       UART_PARITY_ERR, UART_BREAK };
typedef struct { int baud_rate, data_bits, parity, stop_bits, flow_ctrl, source_clk; } uart_config_t;
typedef struct { int type; size_t size; bool timeout_flag; } uart_event_t;
esp_err_t uart_driver_install(int, int, int, int, QueueHandle_t *, int);
esp_err_t uart_driver_delete(int);
esp_err_t uart_param_config(int, const uart_config_t *);
esp_err_t uart_set_mode(int, int);
esp_err_t uart_set_rx_timeout(int, uint8_t);
esp_err_t uart_set_baudrate(int, uint32_t);
void uart_set_always_rx_timeout(int, bool);
esp_err_t uart_set_pin(int, int, int, int, int);
esp_err_t uart_get_buffered_data_len(int, size_t *);
int uart_read_bytes(int, void *, size_t, uint32_t);
int uart_write_bytes(int, const void *, size_t);
esp_err_t uart_wait_tx_done(int, uint32_t);
esp_err_t uart_flush_input(int);
esp_err_t uart_disable_rx_intr(int);
esp_err_t uart_enable_rx_intr(int);
