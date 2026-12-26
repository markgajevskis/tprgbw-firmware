#include "rs485.h"
#include "modbus.h"
#include "nvs.h"
#include <stdio.h>
#include <string.h>

static const char *KEY = "rs485_addr";

bool rs485_read_address(uint8_t *address)
{
    nvs_handle_t nvs;
    uint8_t value = 0;
    esp_err_t err = nvs_open("lamp_settings", NVS_READONLY, &nvs);
    if (err == ESP_OK) {
        err = nvs_get_u8(nvs, KEY, &value);
        nvs_close(nvs);
    }
    *address = 0;
    if (err == ESP_ERR_NVS_NOT_FOUND) return true;
    if (err != ESP_OK || value > RTU_MAX_ADDRESS) return false;
    *address = value;
    return true;
}

static bool save_address(uint8_t address)
{
    uint8_t saved;
    if (rs485_read_address(&saved) && saved == address) return true;
    nvs_handle_t nvs;
    esp_err_t err = nvs_open("lamp_settings", NVS_READWRITE, &nvs);
    if (err != ESP_OK) return false;
    err = nvs_set_u8(nvs, KEY, address);
    if (err == ESP_OK) err = nvs_commit(nvs);
    nvs_close(nvs);
    return err == ESP_OK && rs485_read_address(&saved) && saved == address;
}

static bool parse_address(const char *text, bool tagged, uint8_t *address)
{
    unsigned value = 0;
    const char *p = text;
    while (*p >= '0' && *p <= '9') {
        value = value * 10 + (*p++ - '0');
        if (value > RTU_MAX_ADDRESS) return false;
    }
    if (p == text || (p - text > 1 && *text == '0') || strcmp(p, tagged ? "!" : ""))
        return false;
    *address = value;
    return true;
}

static void format_status(char reply[RAIL_LINE_SIZE], const char *tag, bool readable, uint8_t saved)
{
    static const char *const states[] = {
        [RS485_OFF] = "OFF", [RS485_RUNNING] = "RUNNING", [RS485_ADDRESS_ERROR] = "ADDRESS",
        [RS485_PIN_ERROR] = "PIN", [RS485_UART_ERROR] = "UART", [RS485_TASK_ERROR] = "TASK",
    };
    rs485_status_t s = rs485_status();
    char value[4] = "-";
    if (readable) snprintf(value, sizeof(value), "%u", saved);
    snprintf(reply, RAIL_LINE_SIZE, "TPRGBW-RS485 %.8s STATUS %s %u %s %lu %lu %lu %lu %lu %u",
             tag, value, s.address, states[s.state], (unsigned long)s.baud,
             (unsigned long)s.requests, (unsigned long)s.replies, (unsigned long)s.rx_errors,
             (unsigned long)s.resyncs, s.attempts);
}

/* The guide uses an eight-digit request ID and a final '!' so a truncated
 * address cannot turn into a different SET. Keep the original console syntax
 * for existing tools. Neither protocol changes the running address. */
bool rs485_usb_command(const char *line, char reply[RAIL_LINE_SIZE])
{
    static const char prefix[] = "TPRGBW-RS485 ";
    if (strncmp(line, prefix, sizeof(prefix) - 1)) return false;
    line += sizeof(prefix) - 1;
    bool tagged = strspn(line, "0123456789") == 8 && line[8] == ' ';
    const char *tag = tagged ? line : "";
    if (tagged) line += 9;
    uint8_t address = 0;
    bool readable = true;
    const char *error = NULL;
    if (!strcmp(line, tagged ? "GET!" : "GET")) {
        readable = rs485_read_address(&address);
        if (!readable && !tagged) error = "STORAGE";
    } else if (strncmp(line, "SET ", 4) || !parse_address(line + 4, tagged, &address)) {
        error = "ADDRESS";
    } else if (!save_address(address)) {
        error = "STORAGE";
    }
    if (error) {
        snprintf(reply, RAIL_LINE_SIZE, "TPRGBW-RS485 %.9sERROR %s", tag, error);
    } else if (tagged) {
        format_status(reply, tag, readable, address);
    } else {
        snprintf(reply, RAIL_LINE_SIZE, "TPRGBW-RS485 SAVED %u", address);
    }
    return true;
}
