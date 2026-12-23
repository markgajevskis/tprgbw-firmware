#include "zigbee_network.h"
#include "board.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_zigbee.h"
#include "ezbee/af.h"

#define SECOND_US 1000000LL
#define JOIN_WINDOW_US (180 * SECOND_US)
#define COMMISSION_TIMEOUT_US (60 * SECOND_US)
#define PROBE_INTERVAL_US (30 * SECOND_US)

static const char *TAG = "zigbee_net";

/* Only the Zigbee task and callers holding the stack lock access this state.
 * A pending retry, an active BDB procedure and an active probe are exclusive. */
typedef enum {
    STARTING, INIT_DUE, INITIALIZING, IDLE, STEER_DUE, STEERING, CANCELLING,
    MEMBER, LEAVING, RESET_OFFLINE
} network_phase_t;

static network_phase_t phase;
static bool zcl_ready;
static int64_t next_action, join_until, recovery_at;
static struct {
    uint32_t generation;
    unsigned failures;
    bool pending, expedite, retry_expedited;
    int64_t due, sent_at, confirmed_until, expedite_after;
} probe;

static void schedule(network_phase_t next, int64_t at)
{
    phase = next;
    next_action = at;
    probe.pending = false;
    board_set_network(next == IDLE ? BOARD_ZB_IDLE : BOARD_ZB_JOINING);
}

static void retry(network_phase_t next, int64_t now)
{
    /* Spread scans when several lamps power up on the same switch. */
    schedule(next, now + 5 * SECOND_US + esp_random() % 1000000);
}

static void open_window(int64_t now)
{
    join_until = now + JOIN_WINDOW_US;
    if (phase != STEERING) schedule(STEER_DUE, now);
    ESP_LOGI(TAG, "Pairing for 180 s on channels 11..26, scan duration=%u",
             ezb_bdb_get_scan_duration());
}

static void await_coordinator(int64_t now)
{
    phase = MEMBER;
    join_until = 0;
    probe.pending = probe.expedite = probe.retry_expedited = false;
    probe.failures = 0;
    probe.confirmed_until = probe.expedite_after = 0;
    probe.due = now + 2 * SECOND_US;
    board_set_network(BOARD_ZB_JOINING);
    ESP_LOGI(TAG, "Network restored or joined: PAN=%04x channel=%u address=%04x",
             ezb_nwk_get_panid(), ezb_nwk_get_current_channel(), ezb_nwk_get_short_address());
}

bool zigbee_network_observe_zcl(const ezb_zcl_raw_frame_t *frame)
{
    /* A command proves reception only. Ask for a two-way check on the next
     * control tick, leaving the stack free to process the command first. */
    const ezb_zcl_cmd_hdr_t *header = frame ? frame->header : NULL;
    if (phase == MEMBER && !probe.confirmed_until && header &&
        header->profile_id == EZB_AF_HA_PROFILE_ID && ezb_address_is_short(&header->src_addr, 0))
        probe.expedite = true;
    return false;
}

static void coordinator_reply(const ezb_zdo_node_desc_req_result_t *result, void *ctx)
{
    if (!probe.pending || (uint32_t)(uintptr_t)ctx != probe.generation) return;
    probe.pending = false;
    const int64_t now = esp_timer_get_time();
    if (result && result->error == EZB_ERR_NONE && result->rsp &&
        result->rsp->status == 0 && result->rsp->nwk_addr_of_interest == 0) {
        if (!probe.confirmed_until) ESP_LOGI(TAG, "Coordinator reachable");
        probe.failures = 0;
        probe.expedite = false;
        probe.expedite_after = 0;
        probe.confirmed_until = now + 60 * SECOND_US;
        probe.due = now + PROBE_INTERVAL_US;
        board_set_network(BOARD_ZB_JOINED);
    } else {
        ++probe.failures;
        probe.confirmed_until = 0;
        probe.due = now + 10 * SECOND_US;
        board_set_network(BOARD_ZB_JOINING);
        ESP_LOGW(TAG, "Coordinator probe failed: error=%d status=%d consecutive=%u",
                 result ? result->error : EZB_ERR_TIMEOUT,
                 result && result->rsp ? result->rsp->status : -1, probe.failures);
    }
}

static void log_mesh_path(void)
{
    ezb_nwk_info_iterator_t routes = EZB_NWK_INFO_ITERATOR_INIT;
    ezb_nwk_route_info_t route;
    uint16_t next_hop = 0;
    while (ezb_nwk_get_next_route(&routes, &route) == EZB_ERR_NONE) {
        if (route.dest_addr == 0) {
            next_hop = route.next_hop_addr;
            ESP_LOGI(TAG, "Coordinator route: next=%04x state=%u", next_hop, route.flags.status);
            break;
        }
    }

    /* A direct neighbor need not have a routing-table entry. Keep INFO logs
     * short even on a dense mesh since the Zigbee lock is held here. */
    ezb_nwk_info_iterator_t neighbors = EZB_NWK_INFO_ITERATOR_INIT;
    ezb_nwk_neighbor_info_t n;
    unsigned count = 0;
    while (ezb_nwk_get_next_neighbor(&neighbors, &n) == EZB_ERR_NONE) {
        ++count;
        if (n.short_addr == 0 || n.short_addr == next_hop)
            ESP_LOGI(TAG, "Neighbor=%04x RSSI=%d LQI=%u age=%u outgoing=%u",
                     n.short_addr, n.rssi, n.lqi, n.age, n.outgoing_cost);
    }
    ESP_LOGI(TAG, "Channel=%u neighbors=%u probe failures=%u",
             ezb_nwk_get_current_channel(), count, probe.failures);
}

static void check_network(int64_t now)
{
    if (!ezb_bdb_dev_joined()) {
        /* No ZDO requests can be sent in this state. Do not wait for three
         * probe failures that can never happen, or start fresh steering. */
        ESP_LOGW(TAG, "Lost network membership, retrying initialization");
        retry(INIT_DUE, now);
        return;
    }
    if (probe.confirmed_until && now >= probe.confirmed_until) {
        probe.confirmed_until = 0;
        board_set_network(BOARD_ZB_JOINING);
    }

    const bool expedited = probe.expedite && now >= probe.expedite_after;
    if (expedited) {
        /* Give a just-sent request 250 ms to finish. An older one may
         * predate the restart. The generation check rejects late replies. */
        if (probe.pending && now - probe.sent_at < 250000) return;
        probe.pending = false;
        probe.due = now;
        /* A stream of dimmer commands must not keep replacing probes. */
        probe.expedite_after = now + PROBE_INTERVAL_US;
    }
    probe.expedite = false;
    if (probe.pending && now - probe.sent_at >= 15 * SECOND_US)
        coordinator_reply(NULL, (void *)(uintptr_t)probe.generation);

    static int64_t last_diagnostics;
    /* If a command just superseded the outstanding probe, send its replacement
     * before considering rejoin, even if the recovery cooldown has expired. */
    const bool recover = probe.failures >= 3 && now >= recovery_at &&
                         !probe.pending && !expedited && !probe.retry_expedited;
    if (recover || now - last_diagnostics >= 60 * SECOND_US) {
        log_mesh_path();
        last_diagnostics = now;
    }
    if (recover) {
        ESP_LOGW(TAG, "Coordinator unreachable, attempting router rejoin");
        recovery_at = now + 120 * SECOND_US;
        schedule(INIT_DUE, now);
        return;
    }
    if (probe.pending || now < probe.due) return;

    probe.retry_expedited = false;
    probe.pending = true;
    ++probe.generation;
    probe.sent_at = now;
    ezb_zdo_node_desc_req_t req = {
        .dst_nwk_addr = 0, .field = {.nwk_addr_of_interest = 0},
        .cb = coordinator_reply, .user_ctx = (void *)(uintptr_t)probe.generation
    };
    ezb_err_t err = ezb_zdo_node_desc_req(&req);
    if (err == EZB_ERR_BUSY || err == EZB_ERR_NO_MEM) {
        /* Local resource pressure says nothing about the RF path. Give a
         * command-triggered check one queue retry before a pending rejoin.
         * A second busy result must not postpone recovery indefinitely. */
        ESP_LOGW(TAG, "Could not queue coordinator probe: %d", err);
        probe.pending = false;
        probe.retry_expedited = expedited;
        probe.due = now + 10 * SECOND_US;
    } else if (err != EZB_ERR_NONE) {
        const ezb_zdo_node_desc_req_result_t failed = {.error = err};
        coordinator_reply(&failed, req.user_ctx);
    }
}

static const char *commission_status(int status)
{
    switch (status) {
    case EZB_BDB_STATUS_NO_NETWORK: return "no network found";
    case EZB_BDB_STATUS_TCLK_EX_FAILURE: return "trust center key exchange failed";
    case EZB_BDB_STATUS_DEV_ANNCE_SEND_FAILURE: return "device announcement failed";
    case EZB_BDB_STATUS_NOT_PERMITTED: return "not permitted";
    case EZB_BDB_STATUS_CANCELLED: return "cancelled";
    case EZB_BDB_STATUS_ON_A_NETWORK: return "already on a network";
    default: return "commissioning failed";
    }
}

static void commissioning_done(bool steering, int status, int64_t now)
{
    if (steering && phase == CANCELLING) {
        /* Cancellation is asynchronous. A join can win the race at 180 s. */
        if (status == EZB_BDB_STATUS_SUCCESS && ezb_bdb_dev_joined()) await_coordinator(now);
        else schedule(IDLE, now);
        return;
    }
    if (steering && phase != STEERING) return;
    if (!steering && phase != INITIALIZING && phase != INIT_DUE) return;
    if (status == EZB_BDB_STATUS_SUCCESS) {
        zcl_ready = true;
        if (!steering && ezb_bdb_is_factory_new()) open_window(now);
        else await_coordinator(now);
        return;
    }
    ESP_LOGW(TAG, "%s: %s (status=%d factory_new=%d joined=%d)",
             steering ? "Steering" : "Initialization/rejoin", commission_status(status),
             status, ezb_bdb_is_factory_new(), ezb_bdb_dev_joined());
    retry(steering ? STEER_DUE : INIT_DUE, now);
}

bool zigbee_network_signal(const ezb_app_signal_t *signal)
{
    const int64_t now = esp_timer_get_time();
    const ezb_app_signal_type_t type = ezb_app_signal_get_type(signal);
    switch (type) {
    case EZB_ZDO_SIGNAL_SKIP_STARTUP:
        schedule(INIT_DUE, now);
        break;
    case EZB_BDB_SIGNAL_DEVICE_FIRST_START:
    case EZB_BDB_SIGNAL_DEVICE_REBOOT:
    case EZB_BDB_SIGNAL_STEERING: {
        const ezb_bdb_signal_simple_params_t *params = ezb_app_signal_get_params(signal);
        commissioning_done(type == EZB_BDB_SIGNAL_STEERING, params ? params->status : -1, now);
        break;
    }
    case EZB_ZDO_SIGNAL_LEAVE: {
        const ezb_zdo_signal_leave_params_t *params = ezb_app_signal_get_params(signal);
        ESP_LOGI(TAG, "Left network (type=%d)", params ? params->leave_type : -1);
        if (phase == RESET_OFFLINE) break;
        if (phase == LEAVING) {
            open_window(now);
        } else if (params && params->leave_type == EZB_ZDO_LEAVE_TYPE_REJOIN) {
            /* The stack can start the rejoin itself. Allow its reboot signal
             * to complete before attempting another initialization. */
            join_until = 0;
            retry(INIT_DUE, now);
        } else if ((phase == STEERING || phase == STEER_DUE) && now < join_until) {
            /* A failed join can also generate a leave during authentication. */
            retry(STEER_DUE, now);
        } else {
            join_until = 0;
            schedule(IDLE, now);
        }
        break;
    }
    case EZB_NWK_SIGNAL_NO_ACTIVE_LINKS_LEFT:
        if (phase == MEMBER) {
            board_set_network(BOARD_ZB_IDLE);
            probe.confirmed_until = 0;
            probe.due = now;
            ESP_LOGW(TAG, "No active Zigbee neighbors, checking membership and coordinator");
        }
        break;
    case EZB_NWK_SIGNAL_NETWORK_STATUS: {
        const ezb_nwk_signal_network_status_params_t *p = ezb_app_signal_get_params(signal);
        if (p) ESP_LOGW(TAG, "Network status=%02x address=%04x", p->status, p->network_addr);
        break;
    }
    default:
        ESP_LOGD(TAG, "Signal: %s (0x%x)", ezb_app_signal_to_string(type), type);
        break;
    }
    return true;
}

static void handle_pair_button(int64_t now)
{
    if (phase == STARTING || phase == LEAVING || phase == RESET_OFFLINE) return;
    board_pair_event_t event = board_take_pair_event();
    if (event == BOARD_PAIR_NONE) return;
    if (ezb_bdb_is_factory_new() && !ezb_bdb_dev_joined()) {
        /* Network removal can precede the very first successful BDB init. */
        if (phase == IDLE && !zcl_ready) schedule(INIT_DUE, now);
        else if (zcl_ready && phase != INITIALIZING && phase != INIT_DUE) open_window(now);
        return;
    }
    if (event == BOARD_PAIR_JOIN) {
        ESP_LOGI(TAG, "Network saved. Hold PAIR for 5 s to change networks");
        return;
    }

    /* Only a physical long press authorizes clearing saved network data.
     * BDB local reset has no effect while the device is off the network. */
    join_until = 0;
    if (ezb_bdb_dev_joined()) {
        ESP_LOGI(TAG, "PAIR held, leaving the current Zigbee network");
        schedule(LEAVING, now + 15 * SECOND_US);
        ezb_bdb_reset_via_local_action();
    } else {
        schedule(RESET_OFFLINE, now);
    }
}

static void start_commissioning(int64_t now)
{
    /* A leave-with-rejoin or an asynchronous cancellation may still own BDB. */
    if (ezb_bdb_get_commissioning_status() == EZB_BDB_STATUS_IN_PROGRESS) {
        next_action = now + SECOND_US;
        return;
    }
    bool steering = phase == STEER_DUE;
    if (steering && (!ezb_bdb_is_factory_new() || ezb_bdb_dev_joined())) {
        /* On a paired router steering would permit other devices to join. */
        steering = false;
        join_until = 0;
    }
    if (!steering) ezb_bdb_set_router_rejoin_required(true);
    ESP_LOGI(TAG, "Starting %s (factory_new=%d joined=%d)",
             steering ? "steering" : "initialization/rejoin",
             ezb_bdb_is_factory_new(), ezb_bdb_dev_joined());
    /* Set the phase first so an immediate callback cannot be overwritten. */
    schedule(steering ? STEERING : INITIALIZING, now + COMMISSION_TIMEOUT_US);
    ezb_err_t err = ezb_bdb_start_top_level_commissioning(
        steering ? EZB_BDB_MODE_NETWORK_STEERING : EZB_BDB_MODE_INITIALIZATION);
    if (err != EZB_ERR_NONE) {
        ESP_LOGW(TAG, "Could not start %s: %d", steering ? "steering" : "initialization", err);
        retry(steering ? STEER_DUE : INIT_DUE, now);
    }
}

bool zigbee_network_tick(void)
{
    const int64_t now = esp_timer_get_time();
    handle_pair_button(now);
    if (phase == MEMBER) check_network(now);

    if (join_until && now >= join_until) {
        join_until = 0;
        if (phase == STEERING) {
            schedule(CANCELLING, now + 5 * SECOND_US);
            if (!ezb_bdb_dev_joined() && ezb_bdb_cancel_steering() != EZB_ERR_NONE)
                ESP_LOGW(TAG, "Could not cancel steering");
        } else {
            schedule(IDLE, now);
        }
        ESP_LOGI(TAG, "Pairing window closed. Short-press PAIR to try again");
    }
    if (now >= next_action) {
        switch (phase) {
        case INIT_DUE:
        case STEER_DUE:
            start_commissioning(now);
            break;
        case INITIALIZING:
        case STEERING:
        case CANCELLING:
            /* Recover a missed completion without overlapping an active scan. */
            if (ezb_bdb_get_commissioning_status() == EZB_BDB_STATUS_IN_PROGRESS) {
                next_action = now + 5 * SECOND_US;
            } else if (ezb_bdb_dev_joined() && !ezb_bdb_is_factory_new()) {
                zcl_ready = true;
                await_coordinator(now);
            } else if (phase == CANCELLING) {
                schedule(IDLE, now);
            } else {
                ESP_LOGW(TAG, "Missing commissioning result, retrying");
                retry(phase == STEERING ? STEER_DUE : INIT_DUE, now);
            }
            break;
        case LEAVING:
        case RESET_OFFLINE:
            /* Never restart during the PD controller's one-time NVM repair. */
            if (board_try_begin_maintenance()) {
                ESP_LOGW(TAG, "PAIR held, clearing Zigbee datasets and restarting");
                esp_zigbee_factory_reset();
            }
            break;
        default:
            break;
        }
    }
    return zcl_ready;
}
