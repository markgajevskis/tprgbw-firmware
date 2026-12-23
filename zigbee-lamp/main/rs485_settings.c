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

/* Physical USB only. Zero disables the interface. New settings take effect
 * at startup, so a partially received RTU frame never changes destination. */
bool rs485_usb_command(const char *line, char reply[RAIL_LINE_SIZE])
{
    static const char prefix[] = "TPRGBW-RS485 ";
    if (strncmp(line, prefix, sizeof(prefix) - 1)) return false;
    line += sizeof(prefix) - 1;
    uint8_t address;
    if (!strcmp(line, "GET")) {
        if (!rs485_read_address(&address)) goto storage_error;
    } else {
        if (strncmp(line, "SET ", 4)) goto invalid;
        line += 4;
        if (!*line || (*line == '0' && line[1])) goto invalid;
        unsigned value = 0;
        for (; *line; ++line) {
            if (*line < '0' || *line > '9') goto invalid;
            value = value * 10 + (*line - '0');
            if (value > RTU_MAX_ADDRESS) goto invalid;
        }
        address = value;
        if (!save_address(address)) goto storage_error;
    }
    snprintf(reply, RAIL_LINE_SIZE, "TPRGBW-RS485 SAVED %u", address);
    return true;
invalid:
    strcpy(reply, "TPRGBW-RS485 ERROR ADDRESS");
    return true;
storage_error:
    strcpy(reply, "TPRGBW-RS485 ERROR STORAGE");
    return true;
}
