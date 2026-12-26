#include "modbus.h"
#include <stdbool.h>
#include <string.h>

/* TPRGB application register map. No STM32 bootloader operations on this bus. */
enum { READ = 3, WRITE = 6, WRITE_MANY = 16, BAUD = 0x106, RED = 0x110, BULK = 0x200 };
enum { BAD_FUNCTION = 1, BAD_ADDRESS = 2, BAD_VALUE = 3 };

static uint16_t be16(const uint8_t *p)
{
    return ((uint16_t)p[0] << 8) | p[1];
}

static uint16_t crc16(const uint8_t *data, size_t size)
{
    uint16_t crc = 0xffff;
    while (size--) {
        crc ^= *data++;
        for (int bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ ((crc & 1) ? 0xa001 : 0);
    }
    return crc;
}

bool modbus_valid_frame(const uint8_t *frame, size_t size)
{
    return size >= 4 && size <= RTU_MAX_FRAME && crc16(frame, size) == 0;
}

static bool read_register(const modbus_status_t *s, uint16_t reg, uint16_t *value)
{
    switch (reg) {
    case 0x100: *value = 0x5450; break; /* "TP" */
    case 0x101: *value = 0x0100; break; /* Application protocol v1.0 */
    case 0x102: *value = 0; break;
    case 0x103: *value = s->uptime_ms >> 16; break;
    case 0x104: *value = s->uptime_ms; break;
    case 0x105: *value = s->address; break;
    case BAUD: *value = s->baud / 100; break;
    case RED: case RED + 1: case RED + 2: case RED + 3:
        *value = s->rgbw[reg - RED];
        break;
    case 0x120: *value = s->rail_adc; break;
    case 0x121: *value = s->temp_adc; break;
    case 0x122: *value = 0; break; /* No PB1 on TPRGBW. */
    case 0x123: *value = s->rail_mv; break;
    case 0x124: *value = (uint16_t)s->temperature; break;
    case 0x125: *value = s->firmware >> 16; break;
    case 0x126: *value = s->firmware; break;
    default: return false;
    }
    return true;
}

static uint8_t write_registers(uint8_t address, uint16_t reg, uint16_t count,
                               const uint8_t *data, modbus_write_t *write)
{
    if (reg == BAUD && count == 1) {
        uint16_t units = be16(data);
        if (units < 12 || units > 9216) return BAD_VALUE;
        write->next_baud = units * 100u;
    } else if (reg == BULK) {
        /* The existing gateway broadcasts one four-byte RGBW tuple per
         * lamp, indexed by address. A short list leaves later lamps alone. */
        if (count % 2) return BAD_VALUE;
        if (address > count / 2) return 0;
        data += (address - 1) * 4;
        write->count = 4;
        for (int i = 0; i < 4; ++i) write->rgbw[i] = data[i] * 257u;
    } else {
        /* Validate the entire range before changing even one channel. */
        if (reg < RED || reg >= RED + 4 || count > RED + 4 - reg) return BAD_ADDRESS;
        write->first = reg - RED;
        write->count = count;
        for (unsigned i = 0; i < count; ++i) write->rgbw[i] = be16(data + 2 * i);
    }
    return 0;
}

size_t modbus_process(const modbus_status_t *s, const uint8_t *frame, size_t size,
                      uint8_t reply[RTU_MAX_FRAME], modbus_write_t *write)
{
    *write = (modbus_write_t){0};
    if (!s->address || s->address > RTU_MAX_ADDRESS || !size ||
        (frame[0] && frame[0] != s->address) || !modbus_valid_frame(frame, size)) return 0;
    const bool broadcast = frame[0] == 0;
    uint8_t function = frame[1], error = 0;
    if (broadcast && function != WRITE && function != WRITE_MANY) return 0;
    size_t length = 0;
    if (function == READ || function == WRITE || function == WRITE_MANY) {
        if (function == WRITE_MANY ? size < 9 : size != 8) return 0;
        uint16_t reg = be16(frame + 2), field = be16(frame + 4);
        if (function == READ && (!field || field > 125)) {
            error = BAD_VALUE;
        } else if (function == READ) {
            reply[0] = s->address;
            reply[1] = function;
            reply[2] = field * 2;
            length = 3;
            for (unsigned i = 0; i < field; ++i) {
                uint16_t value;
                if (!read_register(s, reg + i, &value)) {
                    error = BAD_ADDRESS;
                    break;
                }
                reply[length++] = value >> 8;
                reply[length++] = value;
            }
        } else {
            if (function == WRITE && reg == BULK) {
                error = BAD_ADDRESS;
            } else if (function == WRITE_MANY && (!field || field > 123 ||
                    frame[6] != 2 * field || size != 9u + frame[6])) {
                error = BAD_VALUE;
            } else {
                error = write_registers(s->address, reg, function == WRITE ? 1 : field,
                                        frame + (function == WRITE ? 4 : 7), write);
            }
            memcpy(reply, frame, 6);
            length = 6;
        }
    } else {
        error = BAD_FUNCTION;
    }
    if (broadcast) return 0;
    if (error) {
        reply[0] = s->address;
        reply[1] = function | 0x80;
        reply[2] = error;
        length = 3;
    }
    uint16_t crc = crc16(reply, length);
    reply[length++] = crc;
    reply[length++] = crc >> 8;
    return length;
}
