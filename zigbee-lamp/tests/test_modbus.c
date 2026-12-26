#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "modbus.h"
#include "rs485.h"
#include "nvs.h"

static modbus_status_t lamp = {.address = 1, .baud = 19200, .uptime_ms = 0x12345678};
static modbus_write_t action;
static uint8_t persisted;
static bool missing = true, fail_commit, fail_read;
static unsigned writes;

rs485_status_t rs485_status(void)
{
    return (rs485_status_t){.state = RS485_RUNNING, .address = 4, .baud = 19200, .requests = 52,
                            .replies = 51, .rx_errors = 3, .resyncs = 1, .attempts = 2};
}

esp_err_t nvs_open(const char *ns, int mode, nvs_handle_t *out)
{
    assert(!strcmp(ns, "lamp_settings"));
    if (missing && mode == NVS_READONLY) return ESP_ERR_NVS_NOT_FOUND;
    *out = 1;
    return ESP_OK;
}
void nvs_close(nvs_handle_t h) { assert(h == 1); }
esp_err_t nvs_commit(nvs_handle_t h) { assert(h == 1); return fail_commit ? ESP_FAIL : ESP_OK; }
esp_err_t nvs_get_u8(nvs_handle_t h, const char *key, uint8_t *value)
{
    assert(h == 1 && !strcmp(key, "rs485_addr"));
    if (fail_read) return ESP_FAIL;
    *value = persisted;
    return ESP_OK;
}
esp_err_t nvs_set_u8(nvs_handle_t h, const char *key, uint8_t value)
{
    assert(h == 1 && !strcmp(key, "rs485_addr"));
    ++writes;
    if (!fail_commit) {
        missing = false;
        persisted = value;
    }
    return ESP_OK;
}

static void usb(const char *line, const char *expected)
{
    char reply[RAIL_LINE_SIZE];
    assert(rs485_usb_command(line, reply));
    assert(!strcmp(reply, expected));
}

static void configuration(void)
{
    char reply[RAIL_LINE_SIZE];
    assert(!rs485_usb_command("TPRGBW-CAL 12345678 READ", reply));
    usb("TPRGBW-RS485 GET", "TPRGBW-RS485 SAVED 0");
    usb("TPRGBW-RS485 SET 247", "TPRGBW-RS485 SAVED 247");
    usb("TPRGBW-RS485 SET 247", "TPRGBW-RS485 SAVED 247");
    usb("TPRGBW-RS485 SET 248", "TPRGBW-RS485 ERROR ADDRESS");
    usb("TPRGBW-RS485 SET -1", "TPRGBW-RS485 ERROR ADDRESS");
    usb("TPRGBW-RS485 SET 1a", "TPRGBW-RS485 ERROR ADDRESS");
    usb("TPRGBW-RS485 SET ", "TPRGBW-RS485 ERROR ADDRESS");
    usb("TPRGBW-RS485 SET 04", "TPRGBW-RS485 ERROR ADDRESS");
    assert(persisted == 247 && writes == 1);
    fail_commit = true;
    usb("TPRGBW-RS485 SET 3", "TPRGBW-RS485 ERROR STORAGE");
    fail_commit = false;
    fail_read = true;
    usb("TPRGBW-RS485 SET 4", "TPRGBW-RS485 ERROR STORAGE");
    fail_read = false;
    persisted = 255;
    uint8_t address = 7;
    assert(!rs485_read_address(&address) && address == 0);
    usb("TPRGBW-RS485 SET 0", "TPRGBW-RS485 SAVED 0");
    assert(rs485_read_address(&address) && address == 0);
    usb("TPRGBW-RS485 00000001 GET!", "TPRGBW-RS485 00000001 STATUS 0 4 RUNNING 19200 52 51 3 1 2");
    usb("TPRGBW-RS485 00000002 SET 8!", "TPRGBW-RS485 00000002 STATUS 8 4 RUNNING 19200 52 51 3 1 2");
    unsigned before = writes;
    usb("TPRGBW-RS485 00000003 SET 1", "TPRGBW-RS485 00000003 ERROR ADDRESS");
    usb("TPRGBW-RS485 00000003 SET 00!", "TPRGBW-RS485 00000003 ERROR ADDRESS");
    usb("TPRGBW-RS485 00000003 SET 248!", "TPRGBW-RS485 00000003 ERROR ADDRESS");
    usb("TPRGBW-RS485 00000003 SET 4!5", "TPRGBW-RS485 00000003 ERROR ADDRESS");
    usb("TPRGBW-RS485 000003 SET 4!", "TPRGBW-RS485 ERROR ADDRESS");
    assert(writes == before && persisted == 8);
    fail_commit = true;
    usb("TPRGBW-RS485 12345678 SET 4!", "TPRGBW-RS485 12345678 ERROR STORAGE");
    fail_commit = false;
    fail_read = true;
    usb("TPRGBW-RS485 12345678 GET!", "TPRGBW-RS485 12345678 STATUS - 4 RUNNING 19200 52 51 3 1 2");
    fail_read = false;
    usb("TPRGBW-RS485 12345678 SET 4!", "TPRGBW-RS485 12345678 STATUS 4 4 RUNNING 19200 52 51 3 1 2");
    assert(rs485_read_address(&address) && address == 4);
    puts("RS-485 USB opt-in, NVS persistence, invalid data and storage failures: PASS");
}

static size_t decode(const char *hex, uint8_t *bytes)
{
    size_t i = 0;
    while (*hex) {
        unsigned b;
        assert(i < RTU_MAX_FRAME && sscanf(hex, "%2x", &b) == 1);
        bytes[i++] = b;
        hex += 2;
    }
    return i;
}

/* Complete request and response vectors, including CRC, checked with pymodbus. */
static void check(const char *request, const char *expected)
{
    uint8_t frame[RTU_MAX_FRAME], reply[RTU_MAX_FRAME], want[RTU_MAX_FRAME];
    size_t n = decode(request, frame), m = decode(expected, want);
    assert(modbus_process(&lamp, frame, n, reply, &action) == m);
    assert(!memcmp(reply, want, m));
    /* No truncated prefix of these test writes may execute. */
    for (size_t i = 0; i < n; ++i) {
        modbus_write_t partial;
        modbus_process(&lamp, frame, i, reply, &partial);
        assert(!partial.count && !partial.next_baud);
    }
}

int main(void)
{
    configuration();
    check("01030100000705f4", "01030e54500100000012345678000100c08fa8");
    check("0106011000ffc9b3", "0106011000ffc9b3");
    assert(action.count == 1 && !action.first && action.rgbw[0] == 255);
    check("0110011000040800010203ffff00002002", "011001100004c1f3");
    assert(action.count == 4 && action.rgbw[0] == 1 && action.rgbw[1] == 515 &&
           action.rgbw[2] == 65535 && !action.rgbw[3]);
    check("0110011200040800010203040506078ab2", "019002cdc1");
    assert(!action.count);
    check("01060130000149f9", "018602c3a1");
    check("0106011000ffc9b2", "");
    assert(!action.count);
    check("0003010000018427", "");
    check("0006010604806a86", "");
    assert(action.next_baud == 115200 && !action.count);
    puts("RTU read and write vectors, CRC, partial frames, atomic range checks and baud: PASS");

    for (int address = 0; address <= 247; ++address) {
        lamp.address = address;
        check("00100200000408010203040506070880fc", "");
        if (address == 1 || address == 2) {
            assert(action.count == 4);
            for (int i = 0; i < 4; ++i)
                assert(action.rgbw[i] == ((address - 1)*4 + i + 1)*257);
        } else assert(!action.count);
    }
    check("0106011000ffc9b3", "");
    assert(!action.count);
    puts("RTU foreign address, silent broadcast and packed gateway address selection: PASS");
}
