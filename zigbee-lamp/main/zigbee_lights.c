#include "zigbee_lights.h"
#include <stddef.h>
#include "ezbee/zcl.h"

static bool read_attr(uint8_t ep, uint16_t cluster, uint16_t attr, void *out, size_t size)
{
    ezb_zcl_attr_desc_t desc = ezb_zcl_get_attr_desc(ep, cluster, EZB_ZCL_CLUSTER_SERVER,
                                                   attr, EZB_ZCL_STD_MANUF_CODE);
    return desc && ezb_zcl_attr_desc_get_value_size(desc) == size &&
           ezb_zcl_attr_desc_get_value(desc, out) == EZB_ERR_NONE;
}

static uint8_t read_level(uint8_t ep)
{
    uint8_t on, level;
    if (!read_attr(ep, EZB_ZCL_CLUSTER_ID_ON_OFF, EZB_ZCL_ATTR_ON_OFF_ON_OFF_ID,
                   &on, sizeof(on)) || on != 1) return 0;
    if (!read_attr(ep, EZB_ZCL_CLUSTER_ID_LEVEL, EZB_ZCL_ATTR_LEVEL_CURRENT_LEVEL_ID,
                   &level, sizeof(level)) || level == UINT8_MAX) return 0;
    return level;
}

static bool identifying(uint8_t ep)
{
    uint16_t seconds;
    return read_attr(ep, EZB_ZCL_CLUSTER_ID_IDENTIFY, EZB_ZCL_ATTR_IDENTIFY_IDENTIFY_TIME_ID,
                     &seconds, sizeof(seconds)) && seconds != 0;
}

zigbee_lights_t zigbee_read_lights(void)
{
    zigbee_lights_t lights = {0};
    lights.white_level = read_level(WHITE_ENDPOINT);
    lights.rgb_level = read_level(RGB_ENDPOINT);
    if (lights.rgb_level) {
        const uint16_t color = EZB_ZCL_CLUSTER_ID_COLOR_CONTROL;
        if (!read_attr(RGB_ENDPOINT, color, EZB_ZCL_ATTR_COLOR_CONTROL_CURRENT_X_ID,
                       &lights.x, sizeof(lights.x)) ||
            !read_attr(RGB_ENDPOINT, color, EZB_ZCL_ATTR_COLOR_CONTROL_CURRENT_Y_ID,
                       &lights.y, sizeof(lights.y))) {
            lights.rgb_level = 0;
        }
    }
    lights.identify = identifying(RGB_ENDPOINT) || identifying(WHITE_ENDPOINT);
    return lights;
}
