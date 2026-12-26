/* Exercise line framing across USB reads and interrupted serial sessions. */
#include <assert.h>
#include <setjmp.h>
#include <stdio.h>
#include <string.h>
#include "driver/usb_serial_jtag.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "led_load.h"
#include "rs485.h"

static void (*task)(void *);
static jmp_buf done;
static unsigned received;

int xTaskCreate(void (*run)(void *), const char *name, unsigned stack,
                void *arg, unsigned priority, void *handle)
{
    assert(name && stack && !arg && priority && !handle);
    task = run;
    return pdPASS;
}

void vTaskDelay(unsigned ms) { assert(ms == 100); }

int usb_serial_jtag_read_bytes(void *buf, uint32_t length, uint32_t ticks)
{
    static const char *const chunks[] = {
        "TPRGBW-RS485 SET 1", "",                      /* Idle timeout. */
        "\nTPRGBW-RS485 GET\r\n",
        "TPRGBW-RS485 SET 2", "\x18\nTPRGBW-RS485 12345678 GET!\n", /* Cancel. */
        "TPRGBW-RS485 87654321 SET 1", "2!\r\n",       /* Split packet. */
    };
    static unsigned i;
    if (i == sizeof(chunks) / sizeof(*chunks)) longjmp(done, 1);
    assert(ticks == ((i == 1 || i == 4 || i == 6) ? pdMS_TO_TICKS(500) : portMAX_DELAY));
    const char *chunk = chunks[i++];
    assert(strlen(chunk) <= length);
    memcpy(buf, chunk, strlen(chunk));
    return strlen(chunk);
}

bool rs485_usb_command(const char *line, char reply[RAIL_LINE_SIZE])
{
    static const char *const expected[] = {
        "TPRGBW-RS485 GET", "TPRGBW-RS485 12345678 GET!", "TPRGBW-RS485 87654321 SET 12!",
    };
    assert(received < sizeof(expected) / sizeof(*expected));
    assert(!strcmp(line, expected[received++]));
    strcpy(reply, "OK");
    return true;
}

bool led_load_command(const char *line, char reply[RAIL_LINE_SIZE])
{
    (void)line;
    (void)reply;
    assert(false);
    return false;
}

bool rail_command(const char *line, char reply[RAIL_LINE_SIZE])
{
    return led_load_command(line, reply);
}

int main(void)
{
    rail_usb_start();
    assert(task);
    if (!setjmp(done)) task(NULL);
    assert(received == 3);
    puts("USB partial line expiry, session cancellation and split address writes: PASS");
}
