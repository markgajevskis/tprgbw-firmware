#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include "board_identity.h"
#include "esp_partition.h"

static esp_partition_t sector = {.address = 0x12000, .size = 0x1000};
static uint8_t record[32];
static bool present;
static esp_err_t read_status;

const esp_partition_t *esp_partition_find_first(esp_partition_type_t type, uint8_t subtype,
                                                const char *label)
{
    assert(type == 0x40 && !subtype && !strcmp(label, "board_id"));
    return present ? &sector : NULL;
}

esp_err_t esp_partition_read(const esp_partition_t *part, size_t offset, void *data, size_t n)
{
    assert(part == &sector && !offset && n == sizeof(record));
    memcpy(data, record, n);
    return read_status;
}

static void expect(uint8_t revision, const char *model)
{
    const board_identity_t *id = board_identity_read();
    assert(id->hw_version == revision);
    assert(id->zcl_model[0] == (int)strlen(model));
    assert(!strcmp(id->zcl_model + 1, model));
}

static void set_marker(char minor)
{
    memcpy(record, "TPRGBW-PCB-v0.0\n", 16);
    record[14] = minor;
    for (size_t i = 0; i < 16; ++i) record[i + 16] = (uint8_t)~record[i];
}

int main(void)
{
    const char *unknown = "TPRGBW HW unknown";
    expect(0, unknown); /* Older partition table after OTA */
    present = true;
    memset(record, 0xff, sizeof(record));
    expect(0, unknown);
    set_marker('2');
    expect(2, "TPRGBW HW v0.2");
    record[14] ^= 1; /* A single bit flips ASCII 2 to 3 */
    expect(0, unknown);
    set_marker('3');
    expect(3, "TPRGBW HW v0.3");
    read_status = ESP_FAIL;
    expect(0, unknown);
    read_status = ESP_OK;
    sector.address = 0x9000;
    expect(0, unknown);
    sector.address = 0x12000;
    set_marker('4');
    expect(0, unknown);
    puts("PCB identity, legacy layout, empty sector, bad reads and damaged records: PASS");
}
