#include "board_identity.h"
#include <string.h>
#include "esp_partition.h"

/* The ESD wiring change is invisible to the MCU. USB setup stores the
 * revision in a dedicated sector, which survives OTA and network resets. */
static const board_identity_t unknown = {0, "\x11" "TPRGBW HW unknown"};
static const board_identity_t v02 = {2, "\x0e" "TPRGBW HW v0.2"};
static const board_identity_t v03 = {3, "\x0e" "TPRGBW HW v0.3"};

const board_identity_t *board_identity_read(void)
{
    const esp_partition_t *part = esp_partition_find_first((esp_partition_type_t)0x40,
                                                          0x00, "board_id");
    /* An OTA upgrade of a legacy layout has no board_id partition. */
    uint8_t record[32];
    if (!part || part->address != 0x12000 || part->size != 0x1000 ||
        esp_partition_read(part, 0, record, sizeof(record)) != ESP_OK)
        return &unknown;

    /* An inverted copy detects incomplete writes and single-bit errors. */
    for (size_t i = 0; i < 16; ++i)
        if ((record[i] ^ record[i + 16]) != 0xff) return &unknown;
    if (!memcmp(record, "TPRGBW-PCB-v0.2\n", 16)) return &v02;
    if (!memcmp(record, "TPRGBW-PCB-v0.3\n", 16)) return &v03;
    return &unknown;
}
