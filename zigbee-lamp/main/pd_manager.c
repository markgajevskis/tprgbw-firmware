#include "pd_manager.h"
#include "pd_startup.h"
#include "board.h"
#include "power_policy.h"
#include "stusb4531.h"
#include <string.h>
#include "esp_check.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "usb_pd";

static stusb4531_sink_config_t sink_config(power_offer_t offer)
{
    stusb4531_sink_config_t cfg = STUSB4531_SINK_CONFIG_12V_2A5();
    /* Until the source is known, match the verified 5 V / 500 mA boot profile. */
    const bool usable = offer.power_mw != 0;
    cfg.device_power_mw = usable ? offer.power_mw : 2500;
    cfg.fixed_pdo_count = usable ? 2 : 1;
    cfg.higher_capability = usable;
    cfg.pdo2_voltage_mv = usable ? offer.voltage_mv : 5000;
    cfg.pps_enabled = usable && offer.pps;
    cfg.pps_min_voltage_mv = cfg.pdo2_voltage_mv;
    cfg.pps_max_voltage_mv = cfg.pdo2_voltage_mv;
    cfg.pps_target_voltage_mv = cfg.pdo2_voltage_mv;
    cfg.pps_max_current_ma = cfg.pps_enabled ? offer.current_ma : 0;
    return cfg;
}

static esp_err_t configure(stusb4531_handle_t pd, const stusb4531_sink_config_t *cfg)
{
    ESP_RETURN_ON_ERROR(stusb4531_wait_nvm_loaded(pd, 100), TAG, "NVM not loaded");
    ESP_RETURN_ON_ERROR(stusb4531_verify_identity(pd), TAG, "Unexpected PD controller");
    stusb4531_profile_snapshot_t before;
    ESP_RETURN_ON_ERROR(stusb4531_get_profile_snapshot(pd, &before), TAG, "Pre-config profile read failed");
    ESP_LOGI(TAG, "Pre-config RAM: APPLI=%02x PDP=%02x NUM_PDO=%02x PARAMS=%02x CAPS=%02x%02x ALGO=%02x APDO=%02x/%02x/%02x",
        before.appli_ctrl, before.profile[0], before.profile[1], before.profile[2],
        before.profile[4], before.profile[3], before.profile[5], before.profile[6],
        before.profile[7], before.profile[8]);
    stusb4531_contract_t initial_contract;
    if (stusb4531_get_contract(pd, &initial_contract) == ESP_OK && initial_contract.valid && initial_contract.decoded)
        ESP_LOGI(TAG, "Pre-config contract: %lumV/%lumA", (unsigned long)initial_contract.voltage_mv,
            (unsigned long)initial_contract.operating_current_ma);
    ESP_RETURN_ON_ERROR(stusb4531_apply_volatile_sink_config(pd, cfg), TAG, "Profile write/readback failed");
    ESP_RETURN_ON_ERROR(stusb4531_alert_set_enabled_events(pd,
        STUSB4531_ALERT_EVENTS_DEFAULT | STUSB4531_EVENT_NVM_DOWNLOADED |
        STUSB4531_EVENT_PD_TRANSITION_WINDOW | STUSB4531_EVENT_PRL_HARD_RESET_RX |
        STUSB4531_EVENT_PRL_HARD_RESET_DONE), TAG, "Alert masks failed");
    stusb4531_alert_snapshot_t startup;
    ESP_RETURN_ON_ERROR(stusb4531_alert_read_and_clear(pd, &startup), TAG, "Startup alerts failed");
    if (startup.events & STUSB4531_EVENT_HARDWARE_ALL) return ESP_ERR_INVALID_STATE;
    ESP_LOGI(TAG, "Profile verified: 5V MCU fallback; target=%lumV PDP=%lumW PPS=%d Imax=%lumA (NVM unchanged)",
        (unsigned long)cfg->pdo2_voltage_mv, (unsigned long)cfg->device_power_mw,
        cfg->pps_enabled, (unsigned long)(cfg->pps_enabled ? cfg->pps_max_current_ma :
        cfg->device_power_mw * 1000 / cfg->pdo2_voltage_mv));
    return ESP_OK;
}

static void log_pdos(const uint32_t *pdos, size_t count)
{
    for (size_t i = 0; i < count; ++i) {
        uint32_t p = pdos[i];
        if ((p >> 30) == 0)
            ESP_LOGI(TAG, "Source PDO%u raw=%08lx fixed %lumV %lumA", (unsigned)i + 1,
                (unsigned long)p, (unsigned long)(((p >> 10) & 1023) * 50), (unsigned long)((p & 1023) * 10));
        else if ((p >> 28) == 12)
            ESP_LOGI(TAG, "Source PDO%u raw=%08lx PPS %lu..%lumV %lumA limited=%d", (unsigned)i + 1,
                (unsigned long)p, (unsigned long)(((p >> 8) & 255) * 100),
                (unsigned long)(((p >> 17) & 255) * 100), (unsigned long)((p & 127) * 50), !!(p & (1UL << 27)));
        else ESP_LOGI(TAG, "Source PDO%u raw=%08lx unsupported type", (unsigned)i + 1, (unsigned long)p);
    }
}

static bool same_profile(const stusb4531_sink_config_t *a, const stusb4531_sink_config_t *b)
{
    /* Only these fields vary independently with the selected source offer. */
    return a->pdo2_voltage_mv == b->pdo2_voltage_mv &&
           a->device_power_mw == b->device_power_mw &&
           a->pps_enabled == b->pps_enabled && a->pps_max_current_ma == b->pps_max_current_ma;
}

static uint32_t contract_budget(const stusb4531_power_status_t *power,
                                const stusb4531_sink_config_t *cfg)
{
    if (!power->lamp_power_ok || power->negotiated_voltage_mv < 9000 ||
        power->negotiated_voltage_mv > 12000 ||
        (power->contract_type != STUSB4531_CONTRACT_FIXED &&
         !(cfg->pps_enabled && power->contract_type == STUSB4531_CONTRACT_PPS))) return 0;
    const uint32_t ma = power->operating_current_ma < 3000 ? power->operating_current_ma : 3000;
    const uint32_t mw = power->negotiated_voltage_mv * ma / 1000;
    return mw < cfg->device_power_mw ? mw : cfg->device_power_mw;
}

static void pd_task(void *arg)
{
    stusb4531_handle_t pd = arg;
    bool provision_checked = false;
    bool configured = false, absent_logged = false, requested = false, stable_last = false;
    int64_t request_time = 0, last_log = 0, stalled_since = 0, recovery_at = 0;
    unsigned retries = 0;
    uint32_t previous_pdos[STUSB4531_MAX_SOURCE_PDOS] = {0};
    size_t previous_count = 0;
    const stusb4531_sink_config_t fallback = sink_config((power_offer_t){0});
    stusb4531_sink_config_t cfg = fallback;
    for (;;) {
        int64_t now = esp_timer_get_time();
        if (stusb4531_probe(pd) != ESP_OK) {
            board_set_pd(false, false, 0, 0);
            configured = requested = stable_last = false;
            board_pd_notify(BOARD_PD_NONE);
            previous_count = 0;
            if (!absent_logged) ESP_LOGI(TAG, "PD controller unpowered; waiting for USB VBUS (normal on AUX)");
            absent_logged = true;
            stalled_since = now;
            vTaskDelay(pdMS_TO_TICKS(250));
            continue;
        }
        absent_logged = false;
        esp_err_t err;
        if (!configured) {
            board_set_pd(false, false, 0, 0);
            board_pd_notify(BOARD_PD_NEGOTIATING);
            cfg = fallback;
            previous_count = 0;
            err = configure(pd, &cfg);
            if (err != ESP_OK) goto retry;
            configured = true;
            requested = false;
            if (!stalled_since) stalled_since = now;
        }
        err = stusb4531_verify_sink_config(pd, &cfg);
        if (err != ESP_OK) goto retry;
        stusb4531_alert_snapshot_t alert;
        err = stusb4531_alert_read_and_clear(pd, &alert);
        if (err != ESP_OK) goto retry;
        if (alert.events & (STUSB4531_EVENT_NVM_DOWNLOADED | STUSB4531_EVENT_HARDWARE_ALL)) {
            err = ESP_ERR_INVALID_STATE;
            goto retry;
        }
        stusb4531_status_t status;
        err = stusb4531_get_status(pd, &status);
        if (err != ESP_OK) goto retry;
        if (!status.attached || (alert.events & STUSB4531_EVENT_ATTACH_CHANGED)) {
            board_set_pd(false, false, 0, 0);
            board_pd_notify(status.attached ? BOARD_PD_NEGOTIATING : BOARD_PD_NONE);
            requested = stable_last = false;
            previous_count = 0;
            stalled_since = now;
        }
        uint32_t pdos[STUSB4531_MAX_SOURCE_PDOS] = {0};
        size_t count = 0;
        if (status.attached) {
            err = stusb4531_get_source_pdos(pd, pdos, STUSB4531_MAX_SOURCE_PDOS, &count);
            if (err != ESP_OK) goto retry;
        }
        if (count != previous_count || memcmp(pdos, previous_pdos, count * sizeof(*pdos)) ||
            (!count && !same_profile(&cfg, &fallback))) {
            log_pdos(pdos, count);
            power_offer_t offer = power_select_offer(pdos, count);
            memcpy(previous_pdos, pdos, sizeof(pdos));
            previous_count = count;
            stusb4531_sink_config_t next = sink_config(offer);
            if (!same_profile(&next, &cfg)) {
                board_set_pd(false, false, 0, 0);
                board_pd_notify(status.attached ? BOARD_PD_NEGOTIATING : BOARD_PD_NONE);
                cfg = next;
                err = configure(pd, &cfg);
                if (err != ESP_OK) goto retry;
                requested = false;
            }
        }
        if (alert.events & (STUSB4531_EVENT_PRL_HARD_RESET_RX | STUSB4531_EVENT_PRL_HARD_RESET_DONE))
            requested = false;
        stusb4531_power_requirement_t requirement = {.required_voltage_mv = cfg.pdo2_voltage_mv, .minimum_current_ma = 250};
        stusb4531_power_status_t power;
        err = stusb4531_get_power_status(pd, &requirement, &power);
        if (err != ESP_OK) goto retry;
        now = esp_timer_get_time();
        /* A successful I2C write only queues Get_Source_Cap. If the exchange
         * was lost, retry on the existing 5 V contract without cycling VBUS.
         * Three retries fit before the separate 20 s AUX-only port recovery. */
        if (!requested) retries = 0;
        const bool retry_5v = requested && retries < 3 && now - request_time >= 5000000 &&
            count && cfg.pdo2_voltage_mv >= 9000 && power.explicit_contract &&
            power.negotiated_voltage_mv == 5000 && power.state != STUSB4531_POWER_FAULT &&
            !(alert.events & STUSB4531_EVENT_PD_TRANSITION_WINDOW);
        if ((!requested || retry_5v) && status.pe_state == STUSB4531_PE_SNK_READY && status.attached) {
            board_set_pd(false, false, 0, 0);
            if (retry_5v) {
                ++retries;
                ESP_LOGW(TAG, "PD still at 5 V, retrying Get_Source_Cap (%u/3)", retries);
            }
            err = stusb4531_request_source_capabilities(pd);
            /* PE can leave SNK_READY between the status read and this request.
             * In that case wait for the next ready poll without changing PDOs. */
            if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) goto retry;
            if (retry_5v || err == ESP_OK) request_time = esp_timer_get_time();
            if (err == ESP_OK) {
                requested = true;
                ESP_LOGI(TAG, "Get_Source_Cap sent for selected profile");
            }
        }
        const bool settled = requested && now - request_time >= 500000 &&
            status.attached && status.pe_state == STUSB4531_PE_SNK_READY &&
            !(alert.events & STUSB4531_EVENT_PD_TRANSITION_WINDOW);
        const uint32_t contract_mw = settled && count ? contract_budget(&power, &cfg) : 0;
        const bool stable = contract_mw > 0;
        board_set_pd(stable, power.state == STUSB4531_POWER_FAULT,
                     power.negotiated_voltage_mv, contract_mw);

        /* The controller shares its Source PDO RAM with NVM transactions.
         * Never enter NVM mode while requesting a higher voltage. */
        const bool fallback_ready = settled && cfg.pdo2_voltage_mv == 5000 &&
            power.lamp_power_ok && power.contract_type == STUSB4531_CONTRACT_FIXED;
        if (!provision_checked && fallback_ready && board_aux_power_good()) {
            provision_checked = true;
            err = pd_check_startup(pd, &fallback);
            if (err != ESP_OK) ESP_LOGE(TAG, "Startup-profile repair incomplete: %s", esp_err_to_name(err));
            configured = false;
            continue;
        }

        if (stable) {
            retries = 0;
            board_pd_notify(BOARD_PD_SUCCESS);
        } else if (requested && now - request_time > 2000000 && power.explicit_contract) {
            board_pd_notify(BOARD_PD_FAILURE);
        }

        /* An ordinary 5 V-only source cannot be fixed by resetting the port.
         * A 5 V contract despite an advertised lamp offer is a real stall. */
        if (stable || fallback_ready || !status.attached) stalled_since = now;
        if (stable != stable_last || now - last_log >= 5000000) {
            ESP_LOGI(TAG, "%s: %lumV/%lumA budget=%lumW mismatch=%d path=%d attached=%d PE=%02x TypeC=%02x PDOs=%u CC=%02x VBUS=%02x fault=%02x events=%08lx ALERT=%d",
                stusb4531_power_state_str(power.state), (unsigned long)power.negotiated_voltage_mv,
                (unsigned long)power.operating_current_ma, (unsigned long)contract_mw,
                power.capability_mismatch, power.vbus_sink_enabled, status.attached,
                status.pe_state, status.typec_state, status.source_pdo_count,
                status.raw_cc_status, status.raw_vbus_status, status.raw_hw_fault_status,
                (unsigned long)alert.events, gpio_get_level(BOARD_PD_ALERT));
            last_log = now;
            stable_last = stable;
        }
        if (status.attached && now - stalled_since >= 20000000) {
            board_pd_notify(BOARD_PD_FAILURE);
            /* ST alone can also mean Hi-Z. Require a recent, qualified AUX rail.
             * No PDOs can simply mean a non-PD USB host. Leave its power alone. */
            if (count && power.state != STUSB4531_POWER_FAULT &&
                now >= recovery_at && board_aux_power_good()) {
                board_set_pd(false, true, 0, 0);
                recovery_at = now + 60000000;
                ESP_LOGW(TAG, "PD stalled for 20s, Type-C recovery on verified AUX");
                err = stusb4531_recover_connection(pd);
                if (err != ESP_OK) goto retry;
                configured = false;
                stalled_since = now;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(100));
        continue;
retry:
        board_pd_notify(BOARD_PD_FAILURE);
        board_set_pd(false, true, 0, 0);
        configured = requested = false;
        previous_count = 0;
        ESP_LOGW(TAG, "PD state changed or I2C failed (%s); reinitializing", esp_err_to_name(err));
        vTaskDelay(pdMS_TO_TICKS(250));
    }
}

void pd_manager_start(void)
{
    i2c_master_bus_config_t bus_cfg = {.i2c_port = I2C_NUM_0,
        .sda_io_num = BOARD_PD_SDA, .scl_io_num = BOARD_PD_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT, .glitch_ignore_cnt = 7};
    i2c_master_bus_handle_t bus;
    ESP_ERROR_CHECK(i2c_new_master_bus(&bus_cfg, &bus));
    stusb4531_config_t cfg = STUSB4531_CONFIG_DEFAULT();
    cfg.timeout_ms = 30;
    stusb4531_handle_t pd;
    ESP_ERROR_CHECK(stusb4531_new(bus, &cfg, &pd));
    if (xTaskCreate(pd_task, "usb_pd", 4096, pd, 4, NULL) != pdPASS) ESP_ERROR_CHECK(ESP_ERR_NO_MEM);
}
