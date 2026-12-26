#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "ezbee/zcl.h"
#include "ezbee/af.h"
#include "board.h"
#include "light_control.h"
#include "zigbee_lights.h"

typedef struct {
    uint8_t ep;
    uint16_t cluster, id;
    uint8_t size;
    uint16_t value;
} attribute_t;

static attribute_t attributes[] = {
    {RGB_ENDPOINT, EZB_ZCL_CLUSTER_ID_ON_OFF, EZB_ZCL_ATTR_ON_OFF_ON_OFF_ID, 1, 1},
    {RGB_ENDPOINT, EZB_ZCL_CLUSTER_ID_LEVEL, EZB_ZCL_ATTR_LEVEL_CURRENT_LEVEL_ID, 1, 254},
    {RGB_ENDPOINT, EZB_ZCL_CLUSTER_ID_COLOR_CONTROL, EZB_ZCL_ATTR_COLOR_CONTROL_CURRENT_X_ID, 2, 21167},
    {RGB_ENDPOINT, EZB_ZCL_CLUSTER_ID_COLOR_CONTROL, EZB_ZCL_ATTR_COLOR_CONTROL_CURRENT_Y_ID, 2, 21561},
    {WHITE_ENDPOINT, EZB_ZCL_CLUSTER_ID_ON_OFF, EZB_ZCL_ATTR_ON_OFF_ON_OFF_ID, 1, 1},
    {WHITE_ENDPOINT, EZB_ZCL_CLUSTER_ID_LEVEL, EZB_ZCL_ATTR_LEVEL_CURRENT_LEVEL_ID, 1, 127},
    {WHITE_ENDPOINT, EZB_ZCL_CLUSTER_ID_IDENTIFY, EZB_ZCL_ATTR_IDENTIFY_IDENTIFY_TIME_ID, 2, 5},
};

static int fail_at = -1;

ezb_zcl_attr_desc_t ezb_zcl_get_attr_desc(uint8_t ep, uint16_t cluster, uint8_t role,
                                          uint16_t id, uint16_t manufacturer)
{
    assert(role == EZB_ZCL_CLUSTER_SERVER && manufacturer == EZB_ZCL_STD_MANUF_CODE);
    for (size_t i = 0; i < sizeof(attributes) / sizeof(*attributes); ++i) {
        attribute_t *a = &attributes[i];
        if (a->ep == ep && a->cluster == cluster && a->id == id) return a;
    }
    return NULL;
}

uint16_t ezb_zcl_attr_desc_get_value_size(ezb_zcl_attr_desc_t desc)
{
    return ((attribute_t *)desc)->size;
}

ezb_err_t ezb_zcl_attr_desc_get_value(ezb_zcl_attr_desc_t desc, void *out)
{
    attribute_t *a = desc;
    if (a - attributes == fail_at) return EZB_ERR_FAIL;
    if (a->size == 1) *(uint8_t *)out = a->value;
    else memcpy(out, &a->value, sizeof(a->value));
    return EZB_ERR_NONE;
}

static uint16_t output[4];
static bool identifying, fail_write;
void board_load_cancel(void) {}
void board_set_light(const uint16_t pwm[4], bool identify)
{
    memcpy(output, pwm, sizeof(output));
    identifying = identify;
}

ezb_zcl_status_t ezb_zcl_set_attr_value(uint8_t ep, uint16_t cluster, uint8_t role,
                                       uint16_t id, uint16_t manufacturer, void *value, bool check)
{
    assert(!check);
    attribute_t *attr = ezb_zcl_get_attr_desc(ep, cluster, role, id, manufacturer);
    assert(attr);
    if (fail_write) return EZB_ZCL_STATUS_FAIL;
    attr->value = 0;
    memcpy(&attr->value, value, attr->size);
    return EZB_ZCL_STATUS_SUCCESS;
}

static void check_controls(void)
{
    uint16_t input[4] = {65535, 0, 0, 12345}, regs[4];
    light_control_write(0, 4, input); /* Wired operation before joining. */
    assert(output[0] == 4095 && output[1] == 0 && output[3] == 771);
    light_control_sync();
    assert(identifying && attributes[1].value == 254 && attributes[2].value > 45000);
    assert(attributes[4].value && attributes[5].value == 48);
    light_control_read(regs);
    assert(!memcmp(input, regs, sizeof(regs)));

    /* A stale transition and a read request cannot reclaim the colour light. */
    ezb_zcl_cmd_hdr_t cmd = {.profile_id = EZB_AF_HA_PROFILE_ID, .dst_ep = RGB_ENDPOINT,
                             .cluster_id = EZB_ZCL_CLUSTER_ID_LEVEL};
    light_control_command(&cmd);
    attributes[1].value = 80;
    light_control_sync();
    light_control_sync();
    assert(output[0] == 4095 && attributes[1].value == 254);
    cmd.fc = 1;
    light_control_command(&cmd);
    attributes[1].value = 127;
    light_control_sync();
    assert(output[0] == 2048);
    light_control_read(regs);
    assert(regs[3] == input[3]);

    /* A subsequent wire write beats an earlier Zigbee command in the same tick. */
    cmd.dst_ep = WHITE_ENDPOINT;
    cmd.cluster_id = EZB_ZCL_CLUSTER_ID_ON_OFF;
    light_control_command(&cmd);
    attributes[4].value = 0;
    input[3] = 65535;
    light_control_write(3, 1, &input[3]);
    fail_write = true;
    light_control_sync();
    assert(!attributes[4].value && output[3] == 4095);
    fail_write = false;
    light_control_sync();
    assert(attributes[4].value && output[0] == 2048);
    /* An Off received before the next mirror must still win. */
    light_control_write(3, 1, &input[3]);
    light_control_command(&cmd);
    attributes[4].value = 0;
    light_control_sync();
    assert(output[3] == 0 && output[0] == 2048);
    puts("RS-485 and Zigbee arbitration, independent lights, attribute sync and retry: PASS");
}

int main(void)
{
    zigbee_lights_t lights = zigbee_read_lights();
    assert(lights.rgb_level == 254 && lights.white_level == 127 && lights.identify);
    assert(lights.x == 21167 && lights.y == 21561);
    for (fail_at = 0; fail_at < 7; ++fail_at) {
        lights = zigbee_read_lights();
        assert(lights.rgb_level == (fail_at < 4 ? 0 : 254));
        assert(lights.white_level == (fail_at == 4 || fail_at == 5 ? 0 : 127));
        assert(lights.identify == (fail_at != 6));
    }
    attributes[2].size = 1;
    attributes[5].value = 255;
    lights = zigbee_read_lights();
    assert(!lights.rgb_level && !lights.white_level);
    puts("ZCL endpoint isolation, failed reads, reserved level and Identify: PASS");
    attributes[2].size = 2;
    check_controls();
}
