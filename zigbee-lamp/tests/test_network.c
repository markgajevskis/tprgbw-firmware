#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "board.h"
#include "zigbee_network.h"
#include "zigbee_lights.h"
#include "esp_zigbee.h"
#include "ezbee/zcl.h"

/* Exercise the firmware callbacks and timer loop with a simulated stack. */
static int64_t now;
static bool factory_new, joined, busy, maintenance;
static const char *expected_restart;
static unsigned init_calls, steering_calls, cancel_calls, local_resets, probes;
static ezb_err_t start_error, probe_error;
static board_pair_event_t button;
static board_zb_state_t indicator;
static ezb_zdo_node_desc_req_t last_probe;

int64_t esp_timer_get_time(void) { return now; }
uint32_t esp_random(void) { return 500000; }
bool ezb_bdb_dev_joined(void) { return joined; }
bool ezb_bdb_is_factory_new(void) { return factory_new; }
void ezb_bdb_set_router_rejoin_required(bool required) { assert(required); }
void ezb_bdb_reset_via_local_action(void) { assert(joined); ++local_resets; }
void board_set_network(board_zb_state_t state) { indicator = state; }
bool board_try_begin_maintenance(void) { return !maintenance; }

_Noreturn void esp_zigbee_factory_reset(void)
{
    assert(expected_restart && !maintenance);
    puts(expected_restart);
    exit(0);
}

board_pair_event_t board_take_pair_event(void)
{
    board_pair_event_t event = button;
    button = BOARD_PAIR_NONE;
    return event;
}

ezb_bdb_comm_status_t ezb_bdb_get_commissioning_status(void)
{
    return busy ? EZB_BDB_STATUS_IN_PROGRESS : EZB_BDB_STATUS_SUCCESS;
}

ezb_err_t ezb_bdb_start_top_level_commissioning(ezb_bdb_comm_mode_mask_t mode)
{
    assert(!busy);
    if (mode == EZB_BDB_MODE_INITIALIZATION) ++init_calls;
    else {
        assert(mode == EZB_BDB_MODE_NETWORK_STEERING && factory_new && !joined);
        ++steering_calls;
    }
    busy = start_error == EZB_ERR_NONE;
    return start_error;
}

ezb_err_t ezb_bdb_cancel_steering(void)
{
    ++cancel_calls;
    return EZB_ERR_NONE;
}

ezb_err_t ezb_nwk_get_next_route(ezb_nwk_info_iterator_t *it, ezb_nwk_route_info_t *route)
{
    (void)it;
    (void)route;
    return EZB_ERR_NOT_FOUND;
}

ezb_err_t ezb_nwk_get_next_neighbor(ezb_nwk_info_iterator_t *it, ezb_nwk_neighbor_info_t *info)
{
    (void)it;
    (void)info;
    return EZB_ERR_NOT_FOUND;
}

ezb_err_t ezb_zdo_node_desc_req(const ezb_zdo_node_desc_req_t *req)
{
    assert(joined && !busy && req->dst_nwk_addr == 0 && req->field.nwk_addr_of_interest == 0);
    last_probe = *req;
    ++probes;
    return probe_error;
}

static void reply(ezb_zdo_node_desc_req_t req)
{
    ezb_zdp_node_desc_rsp_field_t rsp = {0};
    ezb_zdo_node_desc_req_result_t result = {.rsp = &rsp};
    req.cb(&result, req.user_ctx);
}

static ezb_app_signal_type_t signal_type;
ezb_app_signal_type_t ezb_app_signal_get_type(const ezb_app_signal_t *signal)
{
    (void)signal;
    return signal_type;
}

const void *ezb_app_signal_get_params(const ezb_app_signal_t *signal) { return *signal; }

static void emit(ezb_app_signal_type_t type, uint8_t value)
{
    ezb_zdo_signal_leave_params_t leave = {.leave_type = value};
    ezb_bdb_signal_simple_params_t bdb = {.status = value};
    ezb_app_signal_t signal = type == EZB_ZDO_SIGNAL_LEAVE ? (void *)&leave : (void *)&bdb;
    signal_type = type;
    busy = false;
    assert(zigbee_network_signal(&signal));
}

static bool advance(unsigned ms)
{
    now += ms * 1000LL;
    return zigbee_network_tick();
}

static void coordinator_restart(void)
{
    ezb_zcl_cmd_hdr_t header = {
        .profile_id = EZB_AF_HA_PROFILE_ID, .cluster_id = EZB_ZCL_CLUSTER_ID_ON_OFF,
        .src_addr = EZB_ADDRESS_SHORT(0), .dst_ep = RGB_ENDPOINT,
    };
    const ezb_zcl_raw_frame_t frame = {.header = &header};
    /* The observer must always pass the command to the normal ZCL handler. */
    assert(!zigbee_network_observe_zcl(&frame));
    joined = true;
    emit(EZB_BDB_SIGNAL_DEVICE_REBOOT, EZB_BDB_STATUS_SUCCESS);
    assert(advance(1999) && !probes);
    advance(1);
    reply(last_probe);
    assert(probes == 1 && indicator == BOARD_ZB_JOINED);

    /* Normal traffic neither adds probes nor postpones the periodic check. */
    assert(!zigbee_network_observe_zcl(&frame));
    advance(29999);
    assert(probes == 1);
    advance(1);
    assert(probes == 2);
    advance(15000); /* HA is down. The next retry would be ten seconds away. */
    assert(indicator == BOARD_ZB_JOINING);
    assert(!zigbee_network_observe_zcl(NULL));
    assert(!zigbee_network_observe_zcl(&(ezb_zcl_raw_frame_t){0}));
    header.src_addr = EZB_ADDRESS_SHORT(0x1234);
    assert(!zigbee_network_observe_zcl(&frame));
    header.src_addr = EZB_ADDRESS_GROUP(0, 0xFFFF);
    assert(!zigbee_network_observe_zcl(&frame));
    header.src_addr = EZB_ADDRESS_SHORT(0);
    header.profile_id = EZB_AF_SE_PROFILE_ID;
    assert(!zigbee_network_observe_zcl(&frame));
    advance(1000);
    assert(probes == 2);

    /* HA is back. Coalesce a command burst and wait for an actual reply. */
    header.profile_id = EZB_AF_HA_PROFILE_ID;
    for (unsigned i = 0; i < 10; ++i) assert(!zigbee_network_observe_zcl(&frame));
    assert(probes == 2 && indicator == BOARD_ZB_JOINING);
    advance(40);
    assert(probes == 3 && indicator == BOARD_ZB_JOINING);
    for (unsigned i = 0; i < 10; ++i) {
        assert(!zigbee_network_observe_zcl(&frame));
        advance(40);
    }
    assert(probes == 3 && indicator == BOARD_ZB_JOINING);
    reply(last_probe);
    assert(indicator == BOARD_ZB_JOINED);

    /* A request sent during the outage can still be waiting for a reply. */
    advance(30000);
    advance(15000);
    advance(10000);
    assert(probes == 5 && indicator == BOARD_ZB_JOINING);
    const ezb_zdo_node_desc_req_t stale = last_probe;
    header.dst_ep = WHITE_ENDPOINT;
    header.cluster_id = EZB_ZCL_CLUSTER_ID_LEVEL;
    assert(!zigbee_network_observe_zcl(&frame));
    advance(40);
    assert(probes == 5); /* Allow a fresh probe to complete. */
    advance(220);
    assert(probes == 6);
    reply(stale);
    assert(indicator == BOARD_ZB_JOINING);
    reply(last_probe);
    stale.cb(NULL, stale.user_ctx);
    assert(indicator == BOARD_ZB_JOINED && init_calls == 1);

    /* A quick response cancels the queued check. */
    emit(EZB_NWK_SIGNAL_NO_ACTIVE_LINKS_LEFT, 0);
    advance(0);
    assert(!zigbee_network_observe_zcl(&frame));
    advance(40);
    reply(last_probe);
    advance(300);
    assert(probes == 7 && indicator == BOARD_ZB_JOINED);

    /* Continuous inbound traffic on a one-way link must not confirm an
     * OTA boot or suppress normal recovery after three failed checks. */
    advance(30000);
    advance(15000);
    for (unsigned i = 0; i < 2000 && init_calls == 1; ++i) {
        assert(!zigbee_network_observe_zcl(&frame));
        advance(40);
        assert(indicator == BOARD_ZB_JOINING);
    }
    assert(init_calls == 2 && probes <= 12);
    puts("Coordinator restart, two-way check, command bursts, stale replies and one-way loss: PASS");
}

static void recovery_deadline(const char *scenario)
{
    joined = true;
    emit(EZB_BDB_SIGNAL_DEVICE_REBOOT, EZB_BDB_STATUS_SUCCESS);
    advance(2000);
    for (unsigned i = 0; i < 3; ++i) {
        advance(15000);
        if (i < 2) advance(10000);
    }
    assert(init_calls == 2);
    int64_t recovery = now;
    advance(5000);
    emit(EZB_BDB_SIGNAL_DEVICE_REBOOT, EZB_BDB_STATUS_SUCCESS);
    advance(2000);
    for (unsigned i = 0; i < 4; ++i) {
        advance(15000);
        advance(10000);
    }
    advance(14000);
    assert(now - recovery == 121000000 && init_calls == 2 && probes == 8);
    const ezb_zdo_node_desc_req_t stale = last_probe;
    ezb_zcl_cmd_hdr_t header = {
        .profile_id = EZB_AF_HA_PROFILE_ID, .src_addr = EZB_ADDRESS_SHORT(0),
        .cluster_id = EZB_ZCL_CLUSTER_ID_ON_OFF, .dst_ep = RGB_ENDPOINT,
    };
    const ezb_zcl_raw_frame_t frame = {.header = &header};
    assert(!zigbee_network_observe_zcl(&frame));
    const bool pressure = !strcmp(scenario, "busy") || !strcmp(scenario, "no-memory");
    const bool reply_arrives = !strcmp(scenario, "reply") || !strcmp(scenario, "busy");
    if (pressure) probe_error = EZB_ERR_BUSY;
    advance(40);
    assert(init_calls == 2 && probes == 9);
    reply(stale);
    assert(indicator != BOARD_ZB_JOINED);
    if (pressure) {
        advance(40);
        assert(init_calls == 2 && probes == 9);
        probe_error = reply_arrives ? EZB_ERR_NONE : EZB_ERR_NO_MEM;
        advance(9960);
        assert(init_calls == 2 && probes == 10);
    }
    if (reply_arrives) reply(last_probe);
    advance(15000);
    if (reply_arrives) {
        assert(init_calls == 2 && indicator == BOARD_ZB_JOINED);
        puts(pressure ? "Busy coordinator probe queues once more before rejoin: PASS" :
                        "Coordinator activity at the rejoin deadline gets a fresh probe: PASS");
    } else {
        assert(init_calls == 3 && indicator != BOARD_ZB_JOINED);
        puts(pressure ? "Repeated queue pressure still allows rejoin: PASS" :
                        "No coordinator reply at the deadline still triggers recovery: PASS");
    }
}

static void offline_reset(void)
{
    emit(EZB_BDB_SIGNAL_DEVICE_REBOOT, EZB_BDB_STATUS_NO_NETWORK);
    button = BOARD_PAIR_JOIN;
    assert(!advance(5000) && !steering_calls && init_calls == 1);
    assert(!advance(500) && init_calls == 2);
    maintenance = true;
    button = BOARD_PAIR_RESET;
    assert(!advance(40) && !local_resets);
    assert(!advance(5000) && init_calls == 2);
    maintenance = false;
    expected_restart = "Long PAIR during failed boot rejoin and PD maintenance: PASS";
    advance(40);
    assert(0 && "Offline reset did not restart");
}

static void leave_timeout(void)
{
    joined = true;
    emit(EZB_BDB_SIGNAL_DEVICE_REBOOT, EZB_BDB_STATUS_SUCCESS);
    button = BOARD_PAIR_JOIN;
    assert(advance(0) && !local_resets && !steering_calls);
    button = BOARD_PAIR_RESET;
    assert(advance(0) && local_resets == 1);
    /* No leave acknowledgement. Give the stack 15 seconds before fallback. */
    assert(advance(14999) && !steering_calls && local_resets == 1);
    expected_restart = "Short PAIR keeps membership, stalled leave resets after 15 seconds: PASS";
    advance(1);
    assert(0 && "Stalled leave did not restart");
}

int main(int argc, char **argv)
{
    factory_new = argc == 1;
    emit(EZB_ZDO_SIGNAL_SKIP_STARTUP, 0);
    assert(!advance(0) && init_calls == 1);
    if (argc > 1 && !strcmp(argv[1], "coordinator-restart")) {
        coordinator_restart();
        return 0;
    }
    if (argc > 1 && !strcmp(argv[1], "recovery-deadline")) {
        recovery_deadline(argc == 2 ? "reply" : argv[2]);
        return 0;
    }
    if (argc > 1 && !strcmp(argv[1], "leave-timeout")) leave_timeout();
    if (argc > 1 && !strcmp(argv[1], "removed")) {
        factory_new = true;
        emit(EZB_ZDO_SIGNAL_LEAVE, EZB_ZDO_LEAVE_TYPE_RESET);
        assert(!advance(10000) && indicator == BOARD_ZB_IDLE);
        button = BOARD_PAIR_JOIN;
        assert(!advance(0) && init_calls == 2);
        emit(EZB_BDB_SIGNAL_DEVICE_FIRST_START, EZB_BDB_STATUS_SUCCESS);
        assert(advance(0) && steering_calls == 1);
        puts("Manual pairing after removal during startup: PASS");
        return 0;
    }
    if (!factory_new) offline_reset();

    emit(EZB_BDB_SIGNAL_DEVICE_FIRST_START, EZB_BDB_STATUS_SUCCESS);
    assert(advance(0) && steering_calls == 1);
    emit(EZB_BDB_SIGNAL_STEERING, EZB_BDB_STATUS_NO_NETWORK);
    advance(5499);
    assert(steering_calls == 1);
    start_error = EZB_ERR_BUSY;
    advance(1);
    start_error = EZB_ERR_NONE;
    advance(5500);
    assert(steering_calls == 3);

    /* A leave during authentication must not kill the whole join window. */
    emit(EZB_ZDO_SIGNAL_LEAVE, EZB_ZDO_LEAVE_TYPE_RESET);
    emit(EZB_BDB_SIGNAL_STEERING, EZB_BDB_STATUS_TCLK_EX_FAILURE);
    advance(5500);
    assert(steering_calls == 4);
    advance(60000);
    assert(steering_calls == 4); /* still in progress */
    advance(103500);
    assert(cancel_calls == 1);
    emit(EZB_BDB_SIGNAL_STEERING, EZB_BDB_STATUS_CANCELLED);
    advance(30000);
    assert(indicator == BOARD_ZB_IDLE && steering_calls == 4);

    button = BOARD_PAIR_JOIN;
    advance(0);
    assert(steering_calls == 5);
    advance(180000);
    assert(cancel_calls == 2);
    factory_new = false;
    joined = true; /* completion races with cancellation */
    emit(EZB_BDB_SIGNAL_STEERING, EZB_BDB_STATUS_SUCCESS);
    advance(2000);
    assert(probes == 1 && indicator == BOARD_ZB_JOINING);
    reply(last_probe);
    assert(indicator == BOARD_ZB_JOINED);

    /* Silent membership loss must recover even when probes cannot be sent. */
    advance(30000);
    ezb_zdo_node_desc_req_t stale = last_probe;
    joined = false;
    advance(40);
    advance(5500);
    assert(init_calls == 2 && indicator == BOARD_ZB_JOINING);
    joined = true;
    emit(EZB_BDB_SIGNAL_DEVICE_REBOOT, EZB_BDB_STATUS_SUCCESS);
    advance(2000);
    reply(stale);
    assert(indicator == BOARD_ZB_JOINING);
    reply(last_probe);
    assert(indicator == BOARD_ZB_JOINED);

    /* Local queue pressure does not count as a failed RF exchange. */
    probe_error = EZB_ERR_NO_MEM;
    emit(EZB_NWK_SIGNAL_NO_ACTIVE_LINKS_LEFT, 0);
    advance(0);
    advance(10000);
    advance(10000);
    assert(init_calls == 2);
    probe_error = EZB_ERR_NONE;
    advance(10000);
    for (unsigned i = 0; i < 3; ++i) {
        advance(15000); /* timeout */
        if (i < 2) advance(10000);
    }
    assert(init_calls == 3);
    emit(EZB_BDB_SIGNAL_DEVICE_REBOOT, EZB_BDB_STATUS_SUCCESS);

    /* An explicit rejoin may already be underway in the stack. */
    emit(EZB_ZDO_SIGNAL_LEAVE, EZB_ZDO_LEAVE_TYPE_REJOIN);
    busy = true;
    advance(6000);
    assert(init_calls == 3);
    emit(EZB_BDB_SIGNAL_DEVICE_REBOOT, EZB_BDB_STATUS_SUCCESS);
    advance(2000);
    reply(last_probe);
    assert(indicator == BOARD_ZB_JOINED);
    button = BOARD_PAIR_RESET;
    advance(0);
    assert(local_resets == 1);
    joined = false;
    factory_new = true;
    emit(EZB_ZDO_SIGNAL_LEAVE, EZB_ZDO_LEAVE_TYPE_RESET);
    advance(0);
    assert(steering_calls == 6);

    joined = true;
    factory_new = false;
    emit(EZB_BDB_SIGNAL_STEERING, EZB_BDB_STATUS_SUCCESS);
    joined = false;
    factory_new = true;
    emit(EZB_ZDO_SIGNAL_LEAVE, EZB_ZDO_LEAVE_TYPE_RESET);
    advance(300000);
    assert(indicator == BOARD_ZB_IDLE && steering_calls == 6 && init_calls == 3);
    puts("Pairing, cancellation, probe timeout, late replies, rejoin and removal: PASS");
}
