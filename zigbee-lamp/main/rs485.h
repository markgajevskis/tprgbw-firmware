#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "rail_calibration.h"

typedef enum {
    RS485_OFF, RS485_RUNNING, RS485_ADDRESS_ERROR, RS485_PIN_ERROR, RS485_UART_ERROR,
    RS485_TASK_ERROR
} rs485_state_t;

/* A snapshot of this boot. The saved address is read separately from NVS. */
typedef struct {
    rs485_state_t state;
    uint8_t address, attempts;
    uint32_t baud, requests, replies, rx_errors, resyncs;
} rs485_status_t;

void rs485_start(void);
rs485_status_t rs485_status(void);
bool rs485_read_address(uint8_t *address);
bool rs485_usb_command(const char *line, char reply[RAIL_LINE_SIZE]);
