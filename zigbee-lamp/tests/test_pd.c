#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "board.h"
#include "pd_manager.h"
#include "pd_startup.h"
#include "freertos/task.h"

/* Run the production polling loop against simulated plug and contract events.
 * vTaskDelay advances the clock and observes what was published to the board. */
static int64_t now_ms;
static bool aux = true, plugged, offers_12v, ready, fault, first_profile = true;
static bool fail_request;
static bool test_retry, persistent_stall;
static unsigned request_count;
static unsigned contract_mv = 5000, budget, provisions, recoveries;
static stusb4531_sink_config_t profile;
static stusb4531_event_mask_t alerts;

int64_t esp_timer_get_time(void) { return now_ms * 1000; }
bool board_aux_power_good(void) { return aux; }
void board_pd_notify(board_pd_event_t event) { (void)event; }
void board_set_pd(bool enabled, bool failed, uint32_t mv, uint32_t mw)
{
    if (enabled) assert(plugged && offers_12v && contract_mv == 12000 && mv == 12000 && !failed);
    else assert(!mw);
    ready = enabled;
    fault = failed;
    budget = mw;
}

int xTaskCreate(void (*task)(void *), const char *name, unsigned stack,
                void *arg, unsigned priority, void *handle)
{
    (void)name; (void)stack; (void)priority; (void)handle;
    task(arg);
    abort();
}

esp_err_t i2c_new_master_bus(const i2c_master_bus_config_t *cfg, i2c_master_bus_handle_t *bus)
{
    assert(cfg->sda_io_num == BOARD_PD_SDA && cfg->scl_io_num == BOARD_PD_SCL);
    *bus = NULL;
    return ESP_OK;
}

esp_err_t stusb4531_new(i2c_master_bus_handle_t bus, const stusb4531_config_t *cfg,
                        stusb4531_handle_t *out)
{
    (void)bus; (void)cfg;
    *out = NULL;
    return ESP_OK;
}

esp_err_t stusb4531_probe(stusb4531_handle_t pd) { (void)pd; return plugged ? ESP_OK : ESP_FAIL; }
esp_err_t stusb4531_verify_identity(stusb4531_handle_t pd) { (void)pd; return ESP_OK; }
esp_err_t stusb4531_wait_nvm_loaded(stusb4531_handle_t pd, uint32_t ms)
{
    (void)pd; (void)ms;
    return ESP_OK;
}

esp_err_t stusb4531_get_profile_snapshot(stusb4531_handle_t pd, stusb4531_profile_snapshot_t *out)
{
    (void)pd;
    *out = (stusb4531_profile_snapshot_t){0};
    return ESP_OK;
}

esp_err_t stusb4531_get_contract(stusb4531_handle_t pd, stusb4531_contract_t *out)
{
    (void)pd;
    *out = (stusb4531_contract_t){0};
    return ESP_OK;
}

esp_err_t stusb4531_apply_volatile_sink_config(stusb4531_handle_t pd,
                                               const stusb4531_sink_config_t *cfg)
{
    (void)pd;
    assert(!ready);
    if (first_profile || !offers_12v) {
        assert(cfg->pdo2_voltage_mv == 5000 && cfg->device_power_mw == 2500);
        assert(cfg->fixed_pdo_count == 1 && !cfg->pps_enabled && !cfg->higher_capability);
    }
    first_profile = false;
    profile = *cfg;
    return ESP_OK;
}

esp_err_t stusb4531_verify_sink_config(stusb4531_handle_t pd, const stusb4531_sink_config_t *cfg)
{
    (void)pd;
    assert(cfg->device_power_mw == profile.device_power_mw);
    return ESP_OK;
}

esp_err_t stusb4531_alert_set_enabled_events(stusb4531_handle_t pd, stusb4531_event_mask_t events)
{
    (void)pd;
    assert(events & STUSB4531_EVENT_ATTACH_CHANGED);
    return ESP_OK;
}

esp_err_t stusb4531_alert_read_and_clear(stusb4531_handle_t pd, stusb4531_alert_snapshot_t *out)
{
    (void)pd;
    *out = (stusb4531_alert_snapshot_t){.events = alerts};
    alerts = 0;
    return ESP_OK;
}

esp_err_t stusb4531_get_status(stusb4531_handle_t pd, stusb4531_status_t *out)
{
    (void)pd;
    *out = (stusb4531_status_t){.attached = plugged, .pe_state = STUSB4531_PE_SNK_READY};
    return ESP_OK;
}

esp_err_t stusb4531_get_source_pdos(stusb4531_handle_t pd, uint32_t *pdos, size_t cap, size_t *count)
{
    (void)pd;
    assert(cap >= 2);
    pdos[0] = (100u << 10) | 300; /* 5 V, 3 A */
    pdos[1] = (240u << 10) | 167; /* 12 V, 1.67 A */
    *count = offers_12v ? 2 : 1;
    return ESP_OK;
}

esp_err_t stusb4531_request_source_capabilities(stusb4531_handle_t pd)
{
    (void)pd;
    if (test_retry) {
        assert(now_ms == 5000 * request_count);
        ++request_count;
        if (request_count == 1) alerts = STUSB4531_EVENT_PRL_TX_DISCARD;
        else if (!persistent_stall) contract_mv = 12000;
    }
    return fail_request ? ESP_FAIL : ESP_OK;
}

esp_err_t stusb4531_get_power_status(stusb4531_handle_t pd,
    const stusb4531_power_requirement_t *req, stusb4531_power_status_t *out)
{
    (void)pd;
    *out = (stusb4531_power_status_t){
        .explicit_contract = true, .lamp_power_ok = req->required_voltage_mv == contract_mv,
        .contract_type = STUSB4531_CONTRACT_FIXED, .negotiated_voltage_mv = contract_mv,
        .operating_current_ma = contract_mv == 5000 ? 500 : 1660
    };
    return ESP_OK;
}

esp_err_t pd_check_startup(stusb4531_handle_t pd, const stusb4531_sink_config_t *boot)
{
    (void)pd;
    assert(!ready && aux && contract_mv == 5000 && !offers_12v && boot->fixed_pdo_count == 1);
    ++provisions;
    return ESP_OK;
}

esp_err_t stusb4531_recover_connection(stusb4531_handle_t pd)
{
    (void)pd;
    assert(aux && !ready && offers_12v);
    ++recoveries;
    return ESP_OK;
}

void vTaskDelay(unsigned ms)
{
    if (test_retry) {
        assert(!aux && !recoveries && !provisions);
        assert(ready == (!persistent_stall && now_ms >= 5500));
        if (now_ms >= 90000) {
            assert(request_count == (persistent_stall ? 4u : 2u));
            puts(persistent_stall ? "Stalled 5 V contract, bounded retries without port resets: PASS" :
                                    "Discarded PD request, retry and stable 12 V without AUX: PASS");
            exit(0);
        }
        now_ms += ms;
        return;
    }
    static unsigned step;
    static int64_t started;
    switch (step) {
    case 0:
        assert(!ready && ms == 250);
        plugged = true;
        ++step;
        break;
    case 1:
        assert(!ready && !recoveries);
        if (now_ms < 30000) break;
        assert(provisions == 1);
        offers_12v = true;
        contract_mv = 12000;
        started = now_ms + ms;
        ++step;
        break;
    case 2:
        assert(profile.device_power_mw == 20000);
        if (now_ms - started < 500) { assert(!ready); break; }
        assert(ready && budget == 19920);
        alerts = STUSB4531_EVENT_PRL_HARD_RESET_RX;
        fail_request = true;
        ++step;
        break;
    case 3:
        assert(!ready && fault && ms == 250);
        fail_request = false;
        first_profile = true;
        contract_mv = 5000; /* Source still advertises 12 V but does not grant it. */
        aux = false;
        started = now_ms;
        ++step;
        break;
    case 4:
        assert(!ready && !recoveries);
        if (now_ms - started < 25000) break;
        aux = true;
        ++step;
        break;
    case 5:
        assert(recoveries == 1);
        started = now_ms;
        ++step;
        break;
    case 6:
        assert(!ready && recoveries == 1);
        if (now_ms - started < 59000) break;
        plugged = false;
        ++step;
        break;
    case 7:
        assert(!ready && !fault && ms == 250);
        puts("PD fallback, renegotiation, I2C failure and AUX-only recovery: PASS");
        exit(0);
    }
    now_ms += ms;
    assert(now_ms < 130000);
}

int main(int argc, char **argv)
{
    if (argc > 1) {
        test_retry = true;
        persistent_stall = !strcmp(argv[1], "stalled");
        aux = false;
        plugged = offers_12v = true;
    }
    pd_manager_start();
    abort();
}
