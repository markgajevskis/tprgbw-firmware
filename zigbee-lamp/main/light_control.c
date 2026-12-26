#include "light_control.h"
#include "board.h"
#include "light_math.h"
#include "zigbee_lights.h"
#include "ezbee/af.h"
#include "ezbee/zcl.h"
#include "freertos/FreeRTOS.h"
#include <string.h>

enum { RGB = 1, WHITE = 2 };
static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
static uint16_t requested[4];
static uint8_t wired, pending, takeover;
static bool identify;

/* The board copies this request under its own lock. Neither lock covers
 * UART I/O, Zigbee calls, flash operations or floating-point conversion. */
static void submit_locked(void)
{
    uint16_t pwm[4];
    for (unsigned i = 0; i < 4; ++i)
        pwm[i] = (requested[i] * BOARD_PWM_MAX + 32767u) / 65535u;
    board_set_light(pwm, identify);
}

void light_control_read(uint16_t rgbw[4])
{
    portENTER_CRITICAL(&lock);
    memcpy(rgbw, requested, sizeof(requested));
    portEXIT_CRITICAL(&lock);
}

void light_control_write(uint8_t first, uint8_t count, const uint16_t *values)
{
    if (!count || first >= 4 || count > 4 - first) return;
    uint8_t mask = (first < 3 ? RGB : 0) | (first + count == 4 ? WHITE : 0);
    portENTER_CRITICAL(&lock);
    memcpy(requested + first, values, count * sizeof(*values));
    wired |= mask;
    pending |= mask;
    takeover &= ~mask;
    submit_locked();
    portEXIT_CRITICAL(&lock);
}

void light_control_command(const ezb_zcl_cmd_hdr_t *h)
{
    /* A poll, report, Identify or unrelated scene operation must not
     * reclaim a light. A repeated Off is still a real light command. */
    if (!h || h->profile_id != EZB_AF_HA_PROFILE_ID || (h->fc & 0x0f) != 1) return;
    uint8_t mask = h->dst_ep == RGB_ENDPOINT ? RGB : h->dst_ep == WHITE_ENDPOINT ? WHITE : 0;
    if (h->cluster_id != EZB_ZCL_CLUSTER_ID_ON_OFF &&
        h->cluster_id != EZB_ZCL_CLUSTER_ID_LEVEL &&
        !(mask == RGB && h->cluster_id == EZB_ZCL_CLUSTER_ID_COLOR_CONTROL) &&
        !(h->cluster_id == EZB_ZCL_CLUSTER_ID_SCENES && h->cmd_id == 5)) return;
    /* A repeated Off can leave every Zigbee attribute unchanged. */
    if (mask) board_load_cancel();
    portENTER_CRITICAL(&lock);
    takeover |= wired & mask;
    wired &= ~mask;
    pending &= ~mask;
    portEXIT_CRITICAL(&lock);
}

static bool publish(uint8_t ep, uint16_t cluster, uint16_t id, void *value)
{
    return ezb_zcl_set_attr_value(ep, cluster, EZB_ZCL_CLUSTER_SERVER, id,
        EZB_ZCL_STD_MANUF_CODE, value, false) == EZB_ZCL_STATUS_SUCCESS;
}

static bool publish_level(uint8_t ep, uint16_t peak)
{
    /* Preserve the previous level and colour for a future On command. */
    uint8_t on = peak != 0;
    if (on) {
        uint8_t level = (peak * 254u + 32767u) / 65535u;
        if (!level) level = 1;
        if (!publish(ep, EZB_ZCL_CLUSTER_ID_LEVEL, EZB_ZCL_ATTR_LEVEL_CURRENT_LEVEL_ID, &level))
            return false;
    }
    return publish(ep, EZB_ZCL_CLUSTER_ID_ON_OFF, EZB_ZCL_ATTR_ON_OFF_ON_OFF_ID, &on);
}

static bool publish_rgb(const uint16_t v[4])
{
    uint16_t peak = v[0] > v[1] ? v[0] : v[1];
    if (v[2] > peak) peak = v[2];
    if (peak) {
        /* Forward Wide RGB D65 matrix for the linear intensities used by
         * light_xy_to_rgbw(). Keep exact 16-bit values in the wire registers. */
        const float x = 0.664511f*v[0] + 0.154324f*v[1] + 0.162028f*v[2];
        const float y = 0.283881f*v[0] + 0.668433f*v[1] + 0.047685f*v[2];
        const float z = 0.000088f*v[0] + 0.072310f*v[1] + 0.986039f*v[2];
        const float scale = 65535.0f / (x + y + z);
        uint16_t cx = x * scale + 0.5f, cy = y * scale + 0.5f;
        if (!publish(RGB_ENDPOINT, EZB_ZCL_CLUSTER_ID_COLOR_CONTROL,
                     EZB_ZCL_ATTR_COLOR_CONTROL_CURRENT_X_ID, &cx) ||
            !publish(RGB_ENDPOINT, EZB_ZCL_CLUSTER_ID_COLOR_CONTROL,
                     EZB_ZCL_ATTR_COLOR_CONTROL_CURRENT_Y_ID, &cy)) return false;
    }
    return publish_level(RGB_ENDPOINT, peak);
}

void light_control_sync(void)
{
    static zigbee_lights_t last;
    uint16_t snapshot[4];
    portENTER_CRITICAL(&lock);
    uint8_t dirty = pending;
    pending = 0;
    memcpy(snapshot, requested, sizeof(snapshot));
    portEXIT_CRITICAL(&lock);

    /* Coalesce a stream of RS-485 frames to one attribute update per
     * control tick. Discard old transition steps after a wired takeover. */
    uint8_t retry = 0;
    if ((dirty & RGB) && !publish_rgb(snapshot)) retry |= RGB;
    if ((dirty & WHITE) && !publish_level(WHITE_ENDPOINT, snapshot[3])) retry |= WHITE;
    zigbee_lights_t next = zigbee_read_lights();
    uint8_t changed = 0;
    if (last.rgb_level != next.rgb_level || last.x != next.x || last.y != next.y) changed |= RGB;
    if (last.white_level != next.white_level) changed |= WHITE;
    last = next;
    portENTER_CRITICAL(&lock);
    pending |= wired & (retry | (changed & ~dirty));
    uint8_t apply = (changed | takeover) & ~wired;
    takeover = 0;
    bool identify_changed = identify != next.identify;
    portEXIT_CRITICAL(&lock);
    if (!apply && !identify_changed) return;
    uint16_t pwm[4];
    light_xy_to_rgbw(next.rgb_level != 0, next.rgb_level, next.x, next.y,
                     next.white_level != 0, next.white_level, pwm);
    portENTER_CRITICAL(&lock);
    /* A later wired frame may have arrived during colour conversion. */
    apply &= ~wired;
    for (unsigned i = 0; i < 4; ++i) {
        if (apply & (i < 3 ? RGB : WHITE))
            requested[i] = (pwm[i] * 65535u + BOARD_PWM_MAX / 2) / BOARD_PWM_MAX;
    }
    identify = next.identify;
    submit_locked();
    portEXIT_CRITICAL(&lock);
}
