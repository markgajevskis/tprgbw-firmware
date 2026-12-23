#include "stusb4531.h"
#include "stusb4531_regs.h"

#include <stdlib.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_attr.h"
#include "esp_log.h"

struct stusb4531_t {
    i2c_master_bus_handle_t bus;
    i2c_master_dev_handle_t dev;
    uint8_t address;
    int timeout_ms;

    gpio_num_t alert_gpio;
    TaskHandle_t alert_task;
    SemaphoreHandle_t alert_stopped_sem;
    stusb4531_alert_callback_t alert_callback;
    void *alert_user_ctx;
    volatile bool alert_stopping;
    bool alert_running;
};

static bool s_gpio_isr_service_installed;

static uint16_t le16(const uint8_t *p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static esp_err_t read_regs(stusb4531_handle_t handle,
                           uint8_t reg,
                           void *data,
                           size_t len)
{
    if (handle == NULL || data == NULL || len == 0) {
        return ESP_ERR_INVALID_ARG;
    }

    return i2c_master_transmit_receive(handle->dev,
                                       &reg,
                                       1,
                                       data,
                                       len,
                                       handle->timeout_ms);
}

static esp_err_t read_u8(stusb4531_handle_t handle,
                         uint8_t reg,
                         uint8_t *value)
{
    return read_regs(handle, reg, value, 1);
}

static esp_err_t write_u8(stusb4531_handle_t handle,
                          uint8_t reg,
                          uint8_t value)
{
    if (handle == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    uint8_t tx[2] = { reg, value };
    return i2c_master_transmit(handle->dev,
                               tx,
                               sizeof(tx),
                               handle->timeout_ms);
}

static esp_err_t read_u16_le(stusb4531_handle_t handle,
                             uint8_t reg,
                             uint16_t *value)
{
    if (value == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    uint8_t raw[2];
    esp_err_t err = read_regs(handle, reg, raw, sizeof(raw));
    if (err != ESP_OK) {
        return err;
    }

    *value = le16(raw);
    return ESP_OK;
}

static esp_err_t write_u16_le(stusb4531_handle_t handle,
                              uint8_t reg,
                              uint16_t value)
{
    if (handle == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    uint8_t tx[3] = {
        reg,
        (uint8_t)(value & 0xFFu),
        (uint8_t)(value >> 8),
    };

    return i2c_master_transmit(handle->dev,
                               tx,
                               sizeof(tx),
                               handle->timeout_ms);
}

static esp_err_t update_u8_bits(stusb4531_handle_t handle,
                                uint8_t reg,
                                uint8_t mask,
                                uint8_t value)
{
    uint8_t current = 0;
    esp_err_t err = read_u8(handle, reg, &current);
    if (err != ESP_OK) {
        return err;
    }

    current = (uint8_t)((current & (uint8_t)~mask) | (value & mask));
    return write_u8(handle, reg, current);
}

esp_err_t stusb4531_new(i2c_master_bus_handle_t bus,
                        const stusb4531_config_t *config,
                        stusb4531_handle_t *out_handle)
{
    if (bus == NULL || config == NULL || out_handle == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    if ((config->i2c_address != STUSB4531_I2C_ADDR_0 &&
         config->i2c_address != STUSB4531_I2C_ADDR_1) ||
        config->scl_speed_hz == 0 ||
        config->timeout_ms < 0) {
        return ESP_ERR_INVALID_ARG;
    }

    stusb4531_handle_t handle = calloc(1, sizeof(*handle));
    if (handle == NULL) {
        return ESP_ERR_NO_MEM;
    }

    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = config->i2c_address,
        .scl_speed_hz = config->scl_speed_hz,
    };

    esp_err_t err = i2c_master_bus_add_device(bus, &dev_cfg, &handle->dev);
    if (err != ESP_OK) {
        free(handle);
        return err;
    }

    handle->bus = bus;
    handle->address = config->i2c_address;
    handle->timeout_ms = config->timeout_ms;
    *out_handle = handle;
    return ESP_OK;
}

esp_err_t stusb4531_del(stusb4531_handle_t handle)
{
    if (handle == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    if (handle->alert_running) {
        esp_err_t stop_err = stusb4531_alert_stop(handle);
        if (stop_err != ESP_OK) {
            return stop_err;
        }
    }

    esp_err_t err = i2c_master_bus_rm_device(handle->dev);
    free(handle);
    return err;
}

esp_err_t stusb4531_probe(stusb4531_handle_t handle)
{
    if (handle == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    return i2c_master_probe(handle->bus, handle->address, handle->timeout_ms);
}

esp_err_t stusb4531_wait_nvm_loaded(stusb4531_handle_t handle, uint32_t timeout_ms)
{
    if (handle == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    TickType_t timeout_ticks = pdMS_TO_TICKS(timeout_ms);
    if (timeout_ticks == 0 && timeout_ms != 0) {
        timeout_ticks = 1;
    }

    TickType_t start = xTaskGetTickCount();

    do {
        uint8_t nvm_status = 0;
        esp_err_t err = read_u8(handle, STUSB4531_REG_NVM_STATUS, &nvm_status);
        if (err != ESP_OK) {
            return err;
        }

        if ((nvm_status & STUSB4531_NVM_STATUS_LOADED) != 0) {
            return ESP_OK;
        }

        if (timeout_ms == 0) {
            break;
        }

        vTaskDelay(1);
    } while ((xTaskGetTickCount() - start) < timeout_ticks);

    return ESP_ERR_TIMEOUT;
}

esp_err_t stusb4531_get_device_info(stusb4531_handle_t handle,
                                    stusb4531_device_info_t *info)
{
    if (handle == NULL || info == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    uint8_t raw[12];
    esp_err_t err = read_regs(handle, STUSB4531_REG_VID_LOW, raw, sizeof(raw));
    if (err != ESP_OK) {
        return err;
    }

    *info = (stusb4531_device_info_t) {
        .vid = le16(&raw[0]),
        .pid = le16(&raw[2]),
        .xid = le32(&raw[4]),
        .fw_revision = raw[8],
        .hw_revision = raw[9],
        .pd_revision_major = (uint8_t)(raw[10] >> 4),
        .pd_revision_minor = (uint8_t)(raw[10] & 0x0F),
        .pd_version_major = (uint8_t)(raw[11] >> 4),
        .pd_version_minor = (uint8_t)(raw[11] & 0x0F),
    };

    return ESP_OK;
}

esp_err_t stusb4531_verify_identity(stusb4531_handle_t handle)
{
    stusb4531_device_info_t info;
    esp_err_t err = stusb4531_get_device_info(handle, &info);
    if (err != ESP_OK) {
        return err;
    }

    if (info.vid != STUSB4531_EXPECTED_VID ||
        info.pid != STUSB4531_EXPECTED_PID) {
        return ESP_ERR_INVALID_RESPONSE;
    }

    return ESP_OK;
}

esp_err_t stusb4531_get_status(stusb4531_handle_t handle,
                               stusb4531_status_t *status)
{
    if (handle == NULL || status == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    /*
     * Do not burst-read across 0x1C (HW_FAULT_TRANS): it is read-to-clear.
     * Keeping status reads away from event registers prevents normal polling
     * from accidentally consuming interrupt events.
     */
    uint8_t conn[2]; /* 0x19..0x1A */
    esp_err_t err = read_regs(handle, STUSB4531_REG_VBUS_STATUS, conn, sizeof(conn));
    if (err != ESP_OK) {
        return err;
    }

    uint8_t runtime[5]; /* 0x1D..0x21 */
    err = read_regs(handle, STUSB4531_REG_HW_FAULT_STATUS, runtime, sizeof(runtime));
    if (err != ESP_OK) {
        return err;
    }

    uint8_t num_pdo = 0;
    err = read_u8(handle, STUSB4531_REG_NUM_PDO, &num_pdo);
    if (err != ESP_OK) {
        return err;
    }

    const uint8_t vbus = conn[0];
    const uint8_t cc = conn[1];
    const uint8_t hw_fault = runtime[0]; /* 0x1D */
    const uint8_t gpio = runtime[1];     /* 0x1E */
    const uint8_t nvm = runtime[2];      /* 0x1F */
    const uint8_t typec = runtime[3];    /* 0x20 */
    const uint8_t pe = runtime[4];       /* 0x21 */

    *status = (stusb4531_status_t) {
        .attached = (cc & STUSB4531_CC_STATUS_ATTACHED) != 0,
        .orientation = (cc & STUSB4531_CC_STATUS_ORIENTATION)
            ? STUSB4531_ORIENTATION_REVERSE
            : STUSB4531_ORIENTATION_DIRECT,
        .cc1_state = (stusb4531_cc_state_t)(cc & STUSB4531_CC_STATUS_CC1_MASK),
        .cc2_state = (stusb4531_cc_state_t)((cc & STUSB4531_CC_STATUS_CC2_MASK) >> STUSB4531_CC_STATUS_CC2_SHIFT),
        .vbus_sink_enabled = (vbus & STUSB4531_VBUS_STATUS_EN_SNK) != 0,
        .nvm_loaded = (nvm & STUSB4531_NVM_STATUS_LOADED) != 0,
        .thermal_warning = (hw_fault & STUSB4531_HW_FAULT_TH_WARN) != 0,
        .thermal_shutdown = (hw_fault & STUSB4531_HW_FAULT_TH_SHUTDOWN) != 0,
        .selected_sink_pdo = (uint8_t)((gpio & STUSB4531_GPIO_POWER_OK_MASK) + 1u),
        .source_pdo_count = (uint8_t)((num_pdo & STUSB4531_NUM_SRC_PDO_MASK) >> STUSB4531_NUM_SRC_PDO_SHIFT),
        .typec_state = (stusb4531_typec_state_t)(typec & STUSB4531_TYPEC_STATE_MASK),
        .pe_state = (stusb4531_pe_state_t)pe,
        .raw_vbus_status = vbus,
        .raw_cc_status = cc,
        .raw_gpio_status = gpio,
        .raw_nvm_status = nvm,
        .raw_hw_fault_status = hw_fault,
    };

    return ESP_OK;
}

esp_err_t stusb4531_get_contract(stusb4531_handle_t handle,
                                 stusb4531_contract_t *contract)
{
    if (handle == NULL || contract == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    memset(contract, 0, sizeof(*contract));

    /*
     * Read CC and PE separately. A burst from 0x1A to 0x21 would cross the
     * read-to-clear HW_FAULT_TRANS register at 0x1C.
     */
    uint8_t cc = 0;
    esp_err_t err = read_u8(handle, STUSB4531_REG_CC_STATUS, &cc);
    if (err != ESP_OK) {
        return err;
    }

    uint8_t pe = 0;
    err = read_u8(handle, STUSB4531_REG_PE_FSM, &pe);
    if (err != ESP_OK) {
        return err;
    }

    if ((cc & STUSB4531_CC_STATUS_ATTACHED) == 0 || pe != STUSB4531_PE_SNK_READY) {
        return ESP_OK;
    }

    /* 0xBC RDO, 0xC0 algo result, 0xC4 negotiated source PDO. */
    uint8_t pd_raw[12];
    err = read_regs(handle, STUSB4531_REG_DPM_RDO, pd_raw, sizeof(pd_raw));
    if (err != ESP_OK) {
        return err;
    }

    /* Reject a snapshot spanning detach or renegotiation. */
    uint8_t cc_after = 0, pe_after = 0;
    err = read_u8(handle, STUSB4531_REG_CC_STATUS, &cc_after);
    if (err != ESP_OK) return err;
    err = read_u8(handle, STUSB4531_REG_PE_FSM, &pe_after);
    if (err != ESP_OK) return err;
    if (!(cc_after & STUSB4531_CC_STATUS_ATTACHED) || pe_after != STUSB4531_PE_SNK_READY) return ESP_OK;

    const uint32_t rdo = le32(&pd_raw[0]);
    const uint32_t src_pdo = le32(&pd_raw[8]);
    const uint8_t object_position = (uint8_t)((rdo & STUSB4531_RDO_OBJECT_POSITION_MASK) >>
                                               STUSB4531_RDO_OBJECT_POSITION_SHIFT);

    if (object_position == 0) {
        return ESP_OK;
    }

    contract->valid = true;
    contract->object_position = object_position;
    contract->source_pdo_raw = src_pdo;
    contract->rdo_raw = rdo;
    contract->capability_mismatch = (rdo & STUSB4531_RDO_CAPABILITY_MISMATCH) != 0u;

    const uint8_t pdo_type = (uint8_t)((src_pdo & STUSB4531_PDO_TYPE_MASK) >>
                                       STUSB4531_PDO_TYPE_SHIFT);

    switch (pdo_type) {
    case 0: /* Fixed */
        contract->type = STUSB4531_CONTRACT_FIXED;
        contract->voltage_mv = ((src_pdo >> 10) & 0x3FFu) * 50u;
        contract->operating_current_ma = ((rdo >> 10) & 0x3FFu) * 10u;
        contract->decoded = true;
        break;

    case 3: { /* APDO */
        const uint8_t apdo_type = (uint8_t)((src_pdo & STUSB4531_APDO_TYPE_MASK) >>
                                            STUSB4531_APDO_TYPE_SHIFT);
        contract->operating_current_ma = (rdo & 0x7Fu) * 50u;

        if (apdo_type == 0) {
            contract->type = STUSB4531_CONTRACT_PPS;
            contract->voltage_mv = ((rdo >> 9) & 0x0FFFu) * 20u;
            contract->decoded = true;
        } else if (apdo_type == 1) {
            contract->type = STUSB4531_CONTRACT_EPR_AVS;
            contract->voltage_mv = ((rdo >> 9) & 0x0FFFu) * 25u;
            contract->decoded = true;
        } else if (apdo_type == 2) {
            contract->type = STUSB4531_CONTRACT_SPR_AVS;
            contract->voltage_mv = ((rdo >> 9) & 0x0FFFu) * 25u;
            contract->decoded = true;
        }
        break;
    }

    default:
        /* Battery/Variable source PDOs are preserved as raw data. */
        contract->type = STUSB4531_CONTRACT_UNKNOWN;
        break;
    }

    return ESP_OK;
}

esp_err_t stusb4531_get_source_pdos(stusb4531_handle_t handle,
                                    uint32_t *pdos,
                                    size_t capacity,
                                    size_t *out_count)
{
    if (handle == NULL || out_count == NULL || (capacity > 0 && pdos == NULL)) {
        return ESP_ERR_INVALID_ARG;
    }

    uint8_t num_pdo = 0;
    esp_err_t err = read_u8(handle, STUSB4531_REG_NUM_PDO, &num_pdo);
    if (err != ESP_OK) {
        return err;
    }

    size_t count = (size_t)((num_pdo & STUSB4531_NUM_SRC_PDO_MASK) >>
                            STUSB4531_NUM_SRC_PDO_SHIFT);
    if (count > STUSB4531_MAX_SOURCE_PDOS) {
        count = STUSB4531_MAX_SOURCE_PDOS;
    }

    *out_count = count;

    if (count == 0) {
        return ESP_OK;
    }

    if (capacity < count) {
        return ESP_ERR_INVALID_SIZE;
    }

    uint8_t raw[STUSB4531_MAX_SOURCE_PDOS * 4u];
    err = read_regs(handle, STUSB4531_REG_DPM_SRC_PDO1, raw, count * 4u);
    if (err != ESP_OK) {
        return err;
    }

    for (size_t i = 0; i < count; ++i) {
        pdos[i] = le32(&raw[i * 4u]);
    }

    return ESP_OK;
}


typedef struct {
    uint8_t device_pdp;
    uint8_t num_fixed_pdos;
    uint8_t snk_pdo_params_mask;
    uint8_t snk_pdo_params_value;
    uint16_t snk_pdo_capabilities;
    uint8_t algo;
    uint8_t pps_max_voltage;
    uint8_t pps_min_voltage;
    uint8_t pps_max_current;
    uint8_t appli_ctrl_value;
} stusb4531_encoded_sink_config_t;

static esp_err_t encode_sink_config(const stusb4531_sink_config_t *config,
                                    stusb4531_encoded_sink_config_t *encoded)
{
    if (config == NULL || encoded == NULL ||
        config->device_power_mw == 0u || config->device_power_mw > 100000u ||
        config->fixed_pdo_count > 2u ||
        config->pdo1_current > STUSB4531_PDO1_CURRENT_PDP_CLAMP_5A ||
        config->pdo2_voltage_mv < 5000u || config->pdo2_voltage_mv > 20000u ||
        (config->pdo2_voltage_mv % 50u) != 0u) {
        return ESP_ERR_INVALID_ARG;
    }

    /* DEVICE_PDP is encoded in 0.5 W units. Above 10 W the LSB is ignored. */
    if (config->device_power_mw <= 10000u) {
        if ((config->device_power_mw % 500u) != 0u) {
            return ESP_ERR_INVALID_ARG;
        }
    } else if ((config->device_power_mw % 1000u) != 0u) {
        return ESP_ERR_INVALID_ARG;
    }

    const uint32_t pdp_code = config->device_power_mw / 500u;
    if (pdp_code > UINT8_MAX) {
        return ESP_ERR_INVALID_ARG;
    }

    const uint32_t vsel_high = config->pdo2_voltage_mv / 200u;
    const uint32_t vsel_low = (config->pdo2_voltage_mv % 200u) / 50u;
    if (vsel_high > UINT8_MAX || vsel_low > 3u) {
        return ESP_ERR_INVALID_ARG;
    }

    uint16_t capabilities = (uint16_t)(vsel_high << STUSB4531_SNK_CAP_VSEL_HIGH_SHIFT) |
                            (uint16_t)(vsel_low << STUSB4531_SNK_CAP_VSEL_LOW_SHIFT);

    if (config->epr_capable) capabilities |= STUSB4531_SNK_CAP_EPR_CAPABLE;
    if (config->dual_role_data) capabilities |= STUSB4531_SNK_CAP_DRD_CAPABLE;
    if (config->usb_comm_capable) capabilities |= STUSB4531_SNK_CAP_USB_COMM_CAPABLE;
    if (config->unconstrained_power) capabilities |= STUSB4531_SNK_CAP_UNCONSTRAINED_POWER;
    if (config->higher_capability) capabilities |= STUSB4531_SNK_CAP_HIGHER_CAPABILITY;

    uint8_t algo = STUSB4531_ALGO_FIX_PDOS;
    uint8_t pps_max_voltage = 0u;
    uint8_t pps_min_voltage = 0u;
    uint8_t pps_max_current = 0u;

    if (config->pps_enabled) {
        if (config->pps_min_voltage_mv < 5000u ||
            config->pps_max_voltage_mv > 21000u ||
            config->pps_min_voltage_mv > config->pps_max_voltage_mv ||
            config->pps_target_voltage_mv < config->pps_min_voltage_mv ||
            config->pps_target_voltage_mv > config->pps_max_voltage_mv ||
            (config->pps_min_voltage_mv % 100u) != 0u ||
            (config->pps_max_voltage_mv % 100u) != 0u ||
            (config->pps_target_voltage_mv % 20u) != 0u ||
            config->pps_max_current_ma == 0u || config->pps_max_current_ma > 5000u ||
            (config->pps_max_current_ma % 50u) != 0u) {
            return ESP_ERR_INVALID_ARG;
        }

        const uint32_t max_v_code = config->pps_max_voltage_mv / 100u;
        const uint32_t min_v_code = config->pps_min_voltage_mv / 100u;
        const uint32_t max_i_code = config->pps_max_current_ma / 50u;
        if (max_v_code > UINT8_MAX || min_v_code > UINT8_MAX || max_i_code > 0x7Fu) {
            return ESP_ERR_INVALID_ARG;
        }

        pps_max_voltage = (uint8_t)max_v_code;
        pps_min_voltage = (uint8_t)min_v_code;
        pps_max_current = (uint8_t)max_i_code;
        algo = STUSB4531_ALGO_FIX_PPS_PDOS;

        if (config->pps_preferred) {
            algo |= STUSB4531_ALGO_PPS_PRIORITY;
        }

        /* Prefer VSEL when possible; it makes our custom fixed PDO2 and PPS
         * target share exactly the same nominal voltage. */
        if (config->pps_target_voltage_mv == config->pdo2_voltage_mv) {
            algo |= STUSB4531_ALGO_PPS_VOLTAGE_VSEL;
        } else if (config->pps_target_voltage_mv == config->pps_min_voltage_mv) {
            algo |= STUSB4531_ALGO_PPS_VOLTAGE_MIN;
        } else if (config->pps_target_voltage_mv == config->pps_max_voltage_mv) {
            algo |= STUSB4531_ALGO_PPS_VOLTAGE_MAX;
        } else if ((uint64_t)config->pps_target_voltage_mv * 2u ==
                   (uint64_t)config->pps_min_voltage_mv + config->pps_max_voltage_mv) {
            algo |= STUSB4531_ALGO_PPS_VOLTAGE_MID;
        } else {
            /* STUSB4531 exposes only MIN/MID/MAX/VSEL as autonomous PPS targets. */
            return ESP_ERR_NOT_SUPPORTED;
        }
    }

    uint8_t appli = 0u;
    if (!config->allow_5v_power_path) appli |= STUSB4531_APPLI_ABOVE_5V;
    if (config->require_5v_current_match) appli |= STUSB4531_APPLI_MISMATCH_5V;
    if (config->allow_pd_current_mismatch) appli |= STUSB4531_APPLI_MISMATCH_PD;
    if (config->use_source_current_in_rdo) appli |= STUSB4531_APPLI_OPERATING_CURRENT_SEL;

    *encoded = (stusb4531_encoded_sink_config_t) {
        .device_pdp = (uint8_t)pdp_code,
        .num_fixed_pdos = config->fixed_pdo_count ? config->fixed_pdo_count : 2u,
        .snk_pdo_params_mask = (uint8_t)(STUSB4531_SNK_VSAFE_5V_CURRENT_MASK |
                                          STUSB4531_SNK_PDO2_VSEL_MASK |
                                          STUSB4531_SNK_PDO2_CURRENT_5A),
        .snk_pdo_params_value = (uint8_t)(((uint8_t)config->pdo1_current << 6) |
                                           STUSB4531_SNK_PDO2_VSEL_VARIABLE |
                                           (config->pdo2_current_clamp_5a
                                                ? STUSB4531_SNK_PDO2_CURRENT_5A
                                                : 0u)),
        .snk_pdo_capabilities = capabilities,
        .algo = algo,
        .pps_max_voltage = pps_max_voltage,
        .pps_min_voltage = pps_min_voltage,
        .pps_max_current = pps_max_current,
        .appli_ctrl_value = appli,
    };

    return ESP_OK;
}

static esp_err_t verify_u8_mask(stusb4531_handle_t handle,
                                uint8_t reg,
                                uint8_t mask,
                                uint8_t expected)
{
    uint8_t value = 0u;
    esp_err_t err = read_u8(handle, reg, &value);
    if (err != ESP_OK) {
        return err;
    }

    if ((value & mask) != (expected & mask)) {
        ESP_LOGW("stusb4531", "Verify reg=%02x actual=%02x expected=%02x mask=%02x",
                 reg, value, expected, mask);
        return ESP_ERR_INVALID_RESPONSE;
    }
    return ESP_OK;
}

esp_err_t stusb4531_apply_volatile_sink_config(stusb4531_handle_t handle,
                                                const stusb4531_sink_config_t *config)
{
    if (handle == NULL || config == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    /* Runtime settings are not valid until the power-up NVM download finished. */
    uint8_t nvm_status = 0u;
    esp_err_t err = read_u8(handle, STUSB4531_REG_NVM_STATUS, &nvm_status);
    if (err != ESP_OK) {
        return err;
    }
    if ((nvm_status & STUSB4531_NVM_STATUS_LOADED) == 0u) {
        return ESP_ERR_INVALID_STATE;
    }

    stusb4531_encoded_sink_config_t e;
    err = encode_sink_config(config, &e);
    if (err != ESP_OK) {
        return err;
    }

    /*
     * Temporarily expose fixed PDOs only while updating the runtime profile.
     * The application must keep its high-power loads disabled during this
     * operation. ALGO is written with the final FIX+PPS configuration last.
     */
    err = write_u8(handle, STUSB4531_REG_ALGO, STUSB4531_ALGO_FIX_PDOS);
    if (err != ESP_OK) return err;

    err = update_u8_bits(handle,
                         STUSB4531_REG_APPLI_CTRL,
                         STUSB4531_APPLI_SINK_CONFIG_MASK,
                         e.appli_ctrl_value);
    if (err != ESP_OK) return err;

    err = write_u8(handle, STUSB4531_REG_DEVICE_PDP, e.device_pdp);
    if (err != ESP_OK) return err;

    err = update_u8_bits(handle,
                         STUSB4531_REG_NUM_PDO,
                         STUSB4531_NUM_SNK_FIX_PDO_MASK,
                         e.num_fixed_pdos);
    if (err != ESP_OK) return err;

    err = update_u8_bits(handle,
                         STUSB4531_REG_SNK_PDO_PARAMS,
                         e.snk_pdo_params_mask,
                         e.snk_pdo_params_value);
    if (err != ESP_OK) return err;

    err = write_u16_le(handle,
                       STUSB4531_REG_SNK_PDO_CAPABILITIES,
                       e.snk_pdo_capabilities);
    if (err != ESP_OK) return err;

    err = write_u8(handle, STUSB4531_REG_SNK_APDO_FILL_1, e.pps_max_voltage);
    if (err != ESP_OK) return err;
    err = write_u8(handle, STUSB4531_REG_SNK_APDO_FILL_2, e.pps_min_voltage);
    if (err != ESP_OK) return err;
    err = write_u8(handle, STUSB4531_REG_SNK_APDO_FILL_3, e.pps_max_current);
    if (err != ESP_OK) return err;

    /* 0 in all three fields means "use DEVICE_PDP" for Sink_Cap_Extended. */
    err = update_u8_bits(handle, STUSB4531_REG_REQUEST_SRC_PDP, 0x3Fu, 0u);
    if (err != ESP_OK) return err;

    err = write_u8(handle, STUSB4531_REG_ALGO, e.algo);
    if (err != ESP_OK) return err;

    return stusb4531_verify_sink_config(handle, config);
}

esp_err_t stusb4531_verify_sink_config(stusb4531_handle_t handle,
                                      const stusb4531_sink_config_t *config)
{
    if (!handle) return ESP_ERR_INVALID_ARG;
    stusb4531_encoded_sink_config_t e;
    esp_err_t err = encode_sink_config(config, &e);
    if (err != ESP_OK) return err;
    /* Read back every field we changed. This is especially useful while NVM
     * still contains factory settings because it proves that the running chip
     * is using our volatile profile. */
    err = verify_u8_mask(handle, STUSB4531_REG_APPLI_CTRL,
                         STUSB4531_APPLI_SINK_CONFIG_MASK, e.appli_ctrl_value);
    if (err != ESP_OK) return err;
    err = verify_u8_mask(handle, STUSB4531_REG_DEVICE_PDP, 0xFFu, e.device_pdp);
    if (err != ESP_OK) return err;
    err = verify_u8_mask(handle, STUSB4531_REG_NUM_PDO,
                         STUSB4531_NUM_SNK_FIX_PDO_MASK, e.num_fixed_pdos);
    if (err != ESP_OK) return err;
    err = verify_u8_mask(handle, STUSB4531_REG_SNK_PDO_PARAMS,
                         e.snk_pdo_params_mask, e.snk_pdo_params_value);
    if (err != ESP_OK) return err;

    uint16_t caps = 0u;
    err = read_u16_le(handle, STUSB4531_REG_SNK_PDO_CAPABILITIES, &caps);
    if (err != ESP_OK) return err;
    if (caps != e.snk_pdo_capabilities) return ESP_ERR_INVALID_RESPONSE;

    err = verify_u8_mask(handle, STUSB4531_REG_SNK_APDO_FILL_1, 0xFFu, e.pps_max_voltage);
    if (err != ESP_OK) return err;
    err = verify_u8_mask(handle, STUSB4531_REG_SNK_APDO_FILL_2, 0xFFu, e.pps_min_voltage);
    if (err != ESP_OK) return err;
    err = verify_u8_mask(handle, STUSB4531_REG_SNK_APDO_FILL_3, 0x7Fu, e.pps_max_current);
    if (err != ESP_OK) return err;
    err = verify_u8_mask(handle, STUSB4531_REG_REQUEST_SRC_PDP, 0x3Fu, 0u);
    if (err != ESP_OK) return err;
    return verify_u8_mask(handle, STUSB4531_REG_ALGO, 0xFCu, e.algo);
}

esp_err_t stusb4531_wait_pe_ready(stusb4531_handle_t handle, uint32_t timeout_ms)
{
    if (handle == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    TickType_t timeout_ticks = pdMS_TO_TICKS(timeout_ms);
    if (timeout_ticks == 0 && timeout_ms != 0) {
        timeout_ticks = 1;
    }

    const TickType_t start = xTaskGetTickCount();
    do {
        uint8_t pe = 0u;
        esp_err_t err = read_u8(handle, STUSB4531_REG_PE_FSM, &pe);
        if (err != ESP_OK) {
            return err;
        }
        if (pe == STUSB4531_PE_SNK_READY) {
            return ESP_OK;
        }
        if (timeout_ms == 0u) {
            break;
        }
        vTaskDelay(1);
    } while ((xTaskGetTickCount() - start) < timeout_ticks);

    return ESP_ERR_TIMEOUT;
}

esp_err_t stusb4531_request_source_capabilities(stusb4531_handle_t handle)
{
    if (handle == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    uint8_t cc = 0u;
    uint8_t pe = 0u;
    esp_err_t err = read_u8(handle, STUSB4531_REG_CC_STATUS, &cc);
    if (err != ESP_OK) return err;
    err = read_u8(handle, STUSB4531_REG_PE_FSM, &pe);
    if (err != ESP_OK) return err;

    if ((cc & STUSB4531_CC_STATUS_ATTACHED) == 0u || pe != STUSB4531_PE_SNK_READY) {
        return ESP_ERR_INVALID_STATE;
    }

    /* ST AN6501: specification revision comes from the last RX header after
     * the explicit contract; data role comes from PD_STATUS. MessageID is
     * managed by hardware. Get_Source_Cap is a control message (NDO=0). */
    uint16_t rx_header = 0u;
    uint8_t pd_status = 0u;
    err = read_u16_le(handle, STUSB4531_REG_RX_HEADER, &rx_header);
    if (err != ESP_OK) return err;
    err = read_u8(handle, STUSB4531_REG_PD_STATUS, &pd_status);
    if (err != ESP_OK) return err;

    uint16_t tx_header = (uint16_t)(rx_header & STUSB4531_PD_HEADER_SPEC_REV_MASK) |
                         STUSB4531_PD_CTRL_GET_SOURCE_CAP;
    if ((pd_status & STUSB4531_PD_STATUS_DATA_ROLE) != 0u) {
        tx_header |= STUSB4531_PD_HEADER_DATA_ROLE;
    }

    /* Explicitly select SOP for the partner-facing control message. Preserve
     * the retry-counter field in PRT_TX_CTRL. */
    err = update_u8_bits(handle, STUSB4531_REG_PRT_TX_CTRL, 0x07u, 0u);
    if (err != ESP_OK) return err;

    err = write_u8(handle, STUSB4531_REG_TX_BYTE_CNT, 2u);
    if (err != ESP_OK) return err;
    err = write_u16_le(handle, STUSB4531_REG_TX_HEADER, tx_header);
    if (err != ESP_OK) return err;

    return write_u8(handle, STUSB4531_REG_COMMAND, STUSB4531_COMMAND_TX_SEND_MSG);
}

esp_err_t stusb4531_get_power_status(stusb4531_handle_t handle,
                                     const stusb4531_power_requirement_t *requirement,
                                     stusb4531_power_status_t *power)
{
    if (handle == NULL || requirement == NULL || power == NULL ||
        requirement->required_voltage_mv == 0u || requirement->minimum_current_ma == 0u) {
        return ESP_ERR_INVALID_ARG;
    }

    memset(power, 0, sizeof(*power));

    stusb4531_status_t status;
    esp_err_t err = stusb4531_get_status(handle, &status);
    if (err != ESP_OK) {
        return err;
    }

    uint8_t monitoring = 0u;
    err = read_u8(handle, STUSB4531_REG_MONITORING_STATUS, &monitoring);
    if (err != ESP_OK) {
        return err;
    }

    power->attached = status.attached;
    power->vbus_sink_enabled = status.vbus_sink_enabled;
    power->vbus_high = (monitoring & STUSB4531_MON_STATUS_VBUS_HIGH) != 0u;
    power->vbus_low = (monitoring & STUSB4531_MON_STATUS_VBUS_LOW) != 0u;
    power->vbus_valid = (monitoring & STUSB4531_MON_STATUS_VBUS_VALID) != 0u;
    power->thermal_warning = status.thermal_warning;
    power->thermal_shutdown = status.thermal_shutdown;
    power->source_pdo_count = status.source_pdo_count;

    if (!status.attached) {
        power->state = STUSB4531_POWER_NO_SOURCE;
        return ESP_OK;
    }

    if (status.thermal_warning || status.thermal_shutdown) {
        power->state = STUSB4531_POWER_FAULT;
        return ESP_OK;
    }

    stusb4531_contract_t contract;
    err = stusb4531_get_contract(handle, &contract);
    if (err != ESP_OK) {
        return err;
    }

    if (!contract.valid) {
        power->state = (status.source_pdo_count == 0u)
            ? STUSB4531_POWER_USB_5V_ONLY
            : STUSB4531_POWER_PD_NEGOTIATING;
        return ESP_OK;
    }

    power->explicit_contract = true;
    power->capability_mismatch = contract.capability_mismatch;
    power->contract_type = contract.type;
    power->negotiated_voltage_mv = contract.voltage_mv;
    power->operating_current_ma = contract.operating_current_ma;

    if (!contract.decoded) {
        power->state = STUSB4531_POWER_CONTRACT_UNDECODABLE;
        return ESP_OK;
    }

    /* A capability-mismatch RDO explicitly says the sink would prefer another
     * voltage/current offer. Never declare the high-power load safe in that case. */
    if (contract.capability_mismatch) {
        power->state = STUSB4531_POWER_PD_CAPABILITY_MISMATCH;
        return ESP_OK;
    }

    const uint32_t actual_v = contract.voltage_mv;
    const uint32_t required_v = requirement->required_voltage_mv;
    const uint32_t delta_v = actual_v >= required_v ? actual_v - required_v : required_v - actual_v;

    if (delta_v > requirement->voltage_tolerance_mv) {
        power->state = STUSB4531_POWER_PD_WRONG_VOLTAGE;
        return ESP_OK;
    }

    if (contract.operating_current_ma < requirement->minimum_current_ma) {
        power->state = STUSB4531_POWER_PD_INSUFFICIENT_CURRENT;
        return ESP_OK;
    }

    if (!status.vbus_sink_enabled || !power->vbus_valid || power->vbus_high || power->vbus_low) {
        power->state = STUSB4531_POWER_VBUS_INVALID;
        return ESP_OK;
    }

    power->state = STUSB4531_POWER_READY;
    power->lamp_power_ok = true;
    return ESP_OK;
}


static uint8_t connection_enabled_bits(stusb4531_event_mask_t events)
{
    uint8_t bits = 0;
    if (events & STUSB4531_EVENT_NVM_DOWNLOADED) bits |= STUSB4531_CONNECTION_NVM_DOWNLOADED;
    if (events & STUSB4531_EVENT_CC_CHANGED) bits |= STUSB4531_CONNECTION_CC_STATUS;
    if (events & STUSB4531_EVENT_ATTACH_CHANGED) bits |= STUSB4531_CONNECTION_ATTACH_STATUS;
    return bits;
}

static uint8_t prl_enabled_bits(stusb4531_event_mask_t events)
{
    uint8_t bits = 0;
    if (events & STUSB4531_EVENT_PRL_TX_ERR) bits |= STUSB4531_PRL_TX_ERR;
    if (events & STUSB4531_EVENT_PRL_TX_DISCARD) bits |= STUSB4531_PRL_TX_DISCARD;
    if (events & STUSB4531_EVENT_PRL_MSG_SENT) bits |= STUSB4531_PRL_MSG_SENT;
    if (events & STUSB4531_EVENT_PRL_MSG_RECEIVED) bits |= STUSB4531_PRL_MSG_RECEIVED;
    if (events & STUSB4531_EVENT_PRL_HARD_RESET_DONE) bits |= STUSB4531_PRL_HR_DONE;
    if (events & STUSB4531_EVENT_PRL_HARD_RESET_RX) bits |= STUSB4531_PRL_HR_RECEIVED;
    return bits;
}

static uint8_t pd_enabled_bits(stusb4531_event_mask_t events)
{
    uint8_t bits = 0;
    if (events & STUSB4531_EVENT_PD_TX_BUFFER_READY) bits |= STUSB4531_PD_TX_BUFFER_READY;
    if (events & STUSB4531_EVENT_PD_AMS_STOPPED) bits |= STUSB4531_PD_AMS_STOPPED;
    if (events & STUSB4531_EVENT_PD_TRANSITION_END) bits |= STUSB4531_PD_TRANSITION_END;
    if (events & STUSB4531_EVENT_PD_TRANSITION_WINDOW) bits |= STUSB4531_PD_TRANSITION_WINDOW;
    return bits;
}

static uint8_t monitoring_enabled_bits(stusb4531_event_mask_t events)
{
    uint8_t bits = 0;
    if (events & STUSB4531_EVENT_VBUS_HIGH) bits |= STUSB4531_MON_VBUS_HIGH;
    if (events & STUSB4531_EVENT_VBUS_LOW) bits |= STUSB4531_MON_VBUS_LOW;
    if (events & STUSB4531_EVENT_VBUS_VALID) bits |= STUSB4531_MON_VBUS_VALID;
    if (events & STUSB4531_EVENT_VBUS_VSAFE0V) bits |= STUSB4531_MON_VBUS_VSAFE0V;
    return bits;
}

esp_err_t stusb4531_alert_set_enabled_events(stusb4531_handle_t handle,
                                              stusb4531_event_mask_t enabled_events)
{
    if (handle == NULL || (enabled_events & ~STUSB4531_EVENT_FUNCTIONAL_ALL) != 0) {
        return ESP_ERR_INVALID_ARG;
    }

    const uint8_t conn_enable = connection_enabled_bits(enabled_events);
    const uint8_t prl_enable = prl_enabled_bits(enabled_events);
    const uint8_t pd_enable = pd_enabled_bits(enabled_events);
    const uint8_t mon_enable = monitoring_enabled_bits(enabled_events);

    /*
     * First mask all functional groups. Event latches continue to capture
     * transitions while we update the per-event masks, so this does not lose
     * an event and prevents transient ALERT assertions during reconfiguration.
     * Hardware faults have no mask bit and are unaffected.
     */
    esp_err_t err = update_u8_bits(handle,
                                   STUSB4531_REG_ALERT_STATUS_MASK,
                                   STUSB4531_ALERT_MASK_FUNCTIONAL,
                                   STUSB4531_ALERT_MASK_FUNCTIONAL);
    if (err != ESP_OK) return err;

    err = update_u8_bits(handle,
                         STUSB4531_REG_CONNECTION_MASK,
                         STUSB4531_CONNECTION_EVENT_MASK,
                         (uint8_t)(~conn_enable) & STUSB4531_CONNECTION_EVENT_MASK);
    if (err != ESP_OK) return err;

    err = update_u8_bits(handle,
                         STUSB4531_REG_PRL_STATUS_MASK,
                         STUSB4531_PRL_EVENT_MASK,
                         (uint8_t)(~prl_enable) & STUSB4531_PRL_EVENT_MASK);
    if (err != ESP_OK) return err;

    err = update_u8_bits(handle,
                         STUSB4531_REG_PD_STATUS_EVENT_MASK,
                         STUSB4531_PD_EVENT_MASK,
                         (uint8_t)(~pd_enable) & STUSB4531_PD_EVENT_MASK);
    if (err != ESP_OK) return err;

    err = update_u8_bits(handle,
                         STUSB4531_REG_MONITORING_MASK,
                         STUSB4531_MON_EVENT_MASK,
                         (uint8_t)(~mon_enable) & STUSB4531_MON_EVENT_MASK);
    if (err != ESP_OK) return err;

    uint8_t group_masks = 0;
    if (conn_enable == 0) group_masks |= STUSB4531_ALERT_MASK_CONNECTION;
    if (pd_enable == 0) group_masks |= STUSB4531_ALERT_MASK_PD;
    if (prl_enable == 0) group_masks |= STUSB4531_ALERT_MASK_PRL;
    if (mon_enable == 0) group_masks |= STUSB4531_ALERT_MASK_MONITORING;

    return update_u8_bits(handle,
                          STUSB4531_REG_ALERT_STATUS_MASK,
                          STUSB4531_ALERT_MASK_FUNCTIONAL,
                          group_masks);
}

static void decode_cc_snapshot(stusb4531_alert_snapshot_t *alert)
{
    const uint8_t cc = alert->raw_cc_status;
    alert->attached = (cc & STUSB4531_CC_STATUS_ATTACHED) != 0;
    alert->orientation = (cc & STUSB4531_CC_STATUS_ORIENTATION)
        ? STUSB4531_ORIENTATION_REVERSE
        : STUSB4531_ORIENTATION_DIRECT;
    alert->cc1_state = (stusb4531_cc_state_t)(cc & STUSB4531_CC_STATUS_CC1_MASK);
    alert->cc2_state = (stusb4531_cc_state_t)((cc & STUSB4531_CC_STATUS_CC2_MASK) >>
                                               STUSB4531_CC_STATUS_CC2_SHIFT);
}

esp_err_t stusb4531_alert_read_and_clear(stusb4531_handle_t handle,
                                          stusb4531_alert_snapshot_t *alert)
{
    if (handle == NULL || alert == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    memset(alert, 0, sizeof(*alert));

    esp_err_t err = read_u8(handle, STUSB4531_REG_ALERT_STATUS, &alert->raw_alert_status);
    if (err != ESP_OK) {
        return err;
    }

    if ((alert->raw_alert_status & STUSB4531_ALERT_CONNECTION) != 0) {
        /* CONNECTION_TRANS is RC: store the byte before doing anything else. */
        err = read_u8(handle, STUSB4531_REG_CONNECTION_TRANS, &alert->raw_connection_trans);
        if (err != ESP_OK) return err;

        if (alert->raw_connection_trans & STUSB4531_CONNECTION_NVM_DOWNLOADED) {
            alert->events |= STUSB4531_EVENT_NVM_DOWNLOADED;
            err = read_u8(handle, STUSB4531_REG_NVM_STATUS, &alert->raw_nvm_status);
            if (err != ESP_OK) return err;
            alert->nvm_loaded = (alert->raw_nvm_status & STUSB4531_NVM_STATUS_LOADED) != 0;
        }

        if (alert->raw_connection_trans & STUSB4531_CONNECTION_CC_STATUS) {
            alert->events |= STUSB4531_EVENT_CC_CHANGED;
        }
        if (alert->raw_connection_trans & STUSB4531_CONNECTION_ATTACH_STATUS) {
            alert->events |= STUSB4531_EVENT_ATTACH_CHANGED;
        }

        if (alert->raw_connection_trans & (STUSB4531_CONNECTION_CC_STATUS |
                                            STUSB4531_CONNECTION_ATTACH_STATUS)) {
            err = read_u8(handle, STUSB4531_REG_CC_STATUS, &alert->raw_cc_status);
            if (err != ESP_OK) return err;
            decode_cc_snapshot(alert);
        }
    }

    if ((alert->raw_alert_status & STUSB4531_ALERT_PRL) != 0) {
        /* PRL_TRANS is RC. */
        err = read_u8(handle, STUSB4531_REG_PRL_TRANS, &alert->raw_prl_trans);
        if (err != ESP_OK) return err;

        if (alert->raw_prl_trans & STUSB4531_PRL_TX_ERR) alert->events |= STUSB4531_EVENT_PRL_TX_ERR;
        if (alert->raw_prl_trans & STUSB4531_PRL_TX_DISCARD) alert->events |= STUSB4531_EVENT_PRL_TX_DISCARD;
        if (alert->raw_prl_trans & STUSB4531_PRL_MSG_SENT) alert->events |= STUSB4531_EVENT_PRL_MSG_SENT;
        if (alert->raw_prl_trans & STUSB4531_PRL_MSG_RECEIVED) alert->events |= STUSB4531_EVENT_PRL_MSG_RECEIVED;
        if (alert->raw_prl_trans & STUSB4531_PRL_HR_DONE) alert->events |= STUSB4531_EVENT_PRL_HARD_RESET_DONE;
        if (alert->raw_prl_trans & STUSB4531_PRL_HR_RECEIVED) alert->events |= STUSB4531_EVENT_PRL_HARD_RESET_RX;
    }

    if ((alert->raw_alert_status & STUSB4531_ALERT_PD) != 0) {
        /* PD_STATUS_EVENT is RC. */
        err = read_u8(handle, STUSB4531_REG_PD_STATUS_EVENT, &alert->raw_pd_status_event);
        if (err != ESP_OK) return err;

        if (alert->raw_pd_status_event & STUSB4531_PD_TX_BUFFER_READY) alert->events |= STUSB4531_EVENT_PD_TX_BUFFER_READY;
        if (alert->raw_pd_status_event & STUSB4531_PD_AMS_STOPPED) alert->events |= STUSB4531_EVENT_PD_AMS_STOPPED;
        if (alert->raw_pd_status_event & STUSB4531_PD_TRANSITION_END) alert->events |= STUSB4531_EVENT_PD_TRANSITION_END;
        if (alert->raw_pd_status_event & STUSB4531_PD_TRANSITION_WINDOW) alert->events |= STUSB4531_EVENT_PD_TRANSITION_WINDOW;
    }

    if ((alert->raw_alert_status & STUSB4531_ALERT_MONITORING) != 0) {
        /* MONITORING_TRANS is RC. */
        err = read_u8(handle, STUSB4531_REG_MONITORING_TRANS, &alert->raw_monitoring_trans);
        if (err != ESP_OK) return err;

        if (alert->raw_monitoring_trans & STUSB4531_MON_VBUS_HIGH) alert->events |= STUSB4531_EVENT_VBUS_HIGH;
        if (alert->raw_monitoring_trans & STUSB4531_MON_VBUS_LOW) alert->events |= STUSB4531_EVENT_VBUS_LOW;
        if (alert->raw_monitoring_trans & STUSB4531_MON_VBUS_VALID) alert->events |= STUSB4531_EVENT_VBUS_VALID;
        if (alert->raw_monitoring_trans & STUSB4531_MON_VBUS_VSAFE0V) alert->events |= STUSB4531_EVENT_VBUS_VSAFE0V;

        err = read_u8(handle, STUSB4531_REG_MONITORING_STATUS, &alert->raw_monitoring_status);
        if (err != ESP_OK) return err;

        alert->vbus_high = (alert->raw_monitoring_status & STUSB4531_MON_VBUS_HIGH) != 0;
        alert->vbus_low = (alert->raw_monitoring_status & STUSB4531_MON_VBUS_LOW) != 0;
        alert->vbus_valid = (alert->raw_monitoring_status & STUSB4531_MON_VBUS_VALID) != 0;
        alert->vbus_vsafe0v = (alert->raw_monitoring_status & STUSB4531_MON_VBUS_VSAFE0V) != 0;
    }

    if ((alert->raw_alert_status & STUSB4531_ALERT_HW_FAULT) != 0) {
        /* HW_FAULT_TRANS is RC and hardware-fault alerts are non-maskable. */
        err = read_u8(handle, STUSB4531_REG_HW_FAULT_TRANS, &alert->raw_hw_fault_trans);
        if (err != ESP_OK) return err;

        if (alert->raw_hw_fault_trans & STUSB4531_HW_TRANS_I2C_WATCHDOG) alert->events |= STUSB4531_EVENT_HW_I2C_WATCHDOG;
        if (alert->raw_hw_fault_trans & STUSB4531_HW_TRANS_CC_OVP) alert->events |= STUSB4531_EVENT_HW_CC_OVP;
        if (alert->raw_hw_fault_trans & STUSB4531_HW_TRANS_TH_WARN) alert->events |= STUSB4531_EVENT_HW_THERMAL_WARNING;
        if (alert->raw_hw_fault_trans & STUSB4531_HW_TRANS_TH_SHUTDOWN) alert->events |= STUSB4531_EVENT_HW_THERMAL_SHUTDOWN;

        err = read_u8(handle, STUSB4531_REG_HW_FAULT_STATUS, &alert->raw_hw_fault_status);
        if (err != ESP_OK) return err;

        alert->thermal_warning = (alert->raw_hw_fault_status & STUSB4531_HW_FAULT_TH_WARN) != 0;
        alert->thermal_shutdown = (alert->raw_hw_fault_status & STUSB4531_HW_FAULT_TH_SHUTDOWN) != 0;
    }

    return ESP_OK;
}

static void IRAM_ATTR stusb4531_alert_gpio_isr(void *arg)
{
    stusb4531_handle_t handle = (stusb4531_handle_t)arg;
    if (handle == NULL || handle->alert_task == NULL) {
        return;
    }

    /* No I2C and no GPIO control here: only wake the worker task. */
    BaseType_t higher_priority_task_woken = pdFALSE;
    vTaskNotifyGiveFromISR(handle->alert_task, &higher_priority_task_woken);
    if (higher_priority_task_woken == pdTRUE) {
        portYIELD_FROM_ISR();
    }
}

static void stusb4531_alert_task_main(void *arg)
{
    stusb4531_handle_t handle = (stusb4531_handle_t)arg;

    for (;;) {
        (void)ulTaskNotifyTake(pdTRUE, portMAX_DELAY);

        if (handle->alert_stopping) {
            break;
        }

        /*
         * Drain until ALERT releases. If another event arrives while ALERT is
         * already low, there is no second falling edge, so the task must keep
         * reading the RC source registers while the line remains asserted.
         *
         * Once ALERT rises, any later event creates a fresh falling edge. If that
         * edge occurs while this task is still finishing the current pass, the
         * task notification remains pending and causes the next pass immediately.
         */
        for (unsigned pass = 0; pass < 16u && !handle->alert_stopping; ++pass) {
            stusb4531_alert_snapshot_t snapshot;
            esp_err_t err = stusb4531_alert_read_and_clear(handle, &snapshot);
            if (err != ESP_OK) {
                /* Avoid a hot retry loop on a temporarily unavailable I2C device. */
                vTaskDelay(pdMS_TO_TICKS(10));
                break;
            }

            if (snapshot.events != 0 && handle->alert_callback != NULL) {
                handle->alert_callback(handle, &snapshot, handle->alert_user_ctx);
            }

            if (gpio_get_level(handle->alert_gpio) != 0) {
                break;
            }

            if (snapshot.raw_alert_status == 0) {
                /* Allow ALERT deassertion/propagation to settle before re-reading. */
                vTaskDelay(1);
            }
        }

    }

    if (handle->alert_stopped_sem != NULL) {
        xSemaphoreGive(handle->alert_stopped_sem);
    }

    vTaskDelete(NULL);
}

static esp_err_t stop_created_alert_task(stusb4531_handle_t handle)
{
    if (handle->alert_task == NULL) {
        return ESP_OK;
    }

    handle->alert_stopping = true;
    xTaskNotifyGive(handle->alert_task);

    if (handle->alert_stopped_sem == NULL ||
        xSemaphoreTake(handle->alert_stopped_sem, pdMS_TO_TICKS(1000)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }

    handle->alert_task = NULL;
    handle->alert_stopping = false;
    return ESP_OK;
}

esp_err_t stusb4531_alert_start(stusb4531_handle_t handle,
                                 const stusb4531_alert_config_t *config)
{
    if (handle == NULL || config == NULL || config->callback == NULL ||
        config->task_stack_size == 0 ||
        (config->enabled_events & ~STUSB4531_EVENT_FUNCTIONAL_ALL) != 0) {
        return ESP_ERR_INVALID_ARG;
    }

    if (handle->alert_running || handle->alert_task != NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    if ((int)config->gpio_num < 0 || config->gpio_num >= GPIO_NUM_MAX) {
        return ESP_ERR_INVALID_ARG;
    }

    gpio_config_t gpio_cfg = {
        .pin_bit_mask = UINT64_C(1) << (unsigned)config->gpio_num,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = config->enable_internal_pullup ? GPIO_PULLUP_ENABLE : GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };

    esp_err_t err = gpio_config(&gpio_cfg);
    if (err != ESP_OK) {
        return err;
    }

    err = stusb4531_alert_set_enabled_events(handle, config->enabled_events);
    if (err != ESP_OK) {
        return err;
    }

    handle->alert_gpio = config->gpio_num;
    handle->alert_callback = config->callback;
    handle->alert_user_ctx = config->user_ctx;
    handle->alert_stopping = false;

    handle->alert_stopped_sem = xSemaphoreCreateBinary();
    if (handle->alert_stopped_sem == NULL) {
        return ESP_ERR_NO_MEM;
    }

    BaseType_t task_ok = xTaskCreate(stusb4531_alert_task_main,
                                     "stusb4531_alert",
                                     config->task_stack_size,
                                     handle,
                                     (UBaseType_t)config->task_priority,
                                     &handle->alert_task);
    if (task_ok != pdPASS) {
        vSemaphoreDelete(handle->alert_stopped_sem);
        handle->alert_stopped_sem = NULL;
        handle->alert_task = NULL;
        return ESP_ERR_NO_MEM;
    }

    /* The GPIO ISR service is global and remains installed across PD hot-plugs. */
    if (!s_gpio_isr_service_installed) {
        err = gpio_install_isr_service(0);
        if (err == ESP_OK || err == ESP_ERR_INVALID_STATE) {
            s_gpio_isr_service_installed = true;
        } else {
            esp_err_t stop_err = stop_created_alert_task(handle);
            if (stop_err == ESP_OK) {
                vSemaphoreDelete(handle->alert_stopped_sem);
                handle->alert_stopped_sem = NULL;
            }
            return err;
        }
    }

    err = gpio_isr_handler_add(handle->alert_gpio, stusb4531_alert_gpio_isr, handle);
    if (err != ESP_OK) {
        esp_err_t stop_err = stop_created_alert_task(handle);
        if (stop_err == ESP_OK) {
            vSemaphoreDelete(handle->alert_stopped_sem);
            handle->alert_stopped_sem = NULL;
        }
        return err;
    }

    err = gpio_set_intr_type(handle->alert_gpio, GPIO_INTR_NEGEDGE);
    if (err == ESP_OK) {
        err = gpio_intr_enable(handle->alert_gpio);
    }

    if (err != ESP_OK) {
        (void)gpio_isr_handler_remove(handle->alert_gpio);
        esp_err_t stop_err = stop_created_alert_task(handle);
        if (stop_err == ESP_OK) {
            vSemaphoreDelete(handle->alert_stopped_sem);
            handle->alert_stopped_sem = NULL;
        }
        return err;
    }

    handle->alert_running = true;

    /* Handle an ALERT that was already asserted before the GPIO ISR was armed. */
    if (gpio_get_level(handle->alert_gpio) == 0) {
        xTaskNotifyGive(handle->alert_task);
    }

    return ESP_OK;
}

esp_err_t stusb4531_alert_stop(stusb4531_handle_t handle)
{
    if (handle == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    if (!handle->alert_running) {
        return ESP_OK;
    }

    if (xTaskGetCurrentTaskHandle() == handle->alert_task) {
        /* The callback runs in alert_task; stopping from there would deadlock. */
        return ESP_ERR_INVALID_STATE;
    }

    (void)gpio_intr_disable(handle->alert_gpio);
    esp_err_t remove_err = gpio_isr_handler_remove(handle->alert_gpio);

    esp_err_t stop_err = stop_created_alert_task(handle);
    if (stop_err != ESP_OK) {
        return stop_err;
    }

    if (handle->alert_stopped_sem != NULL) {
        vSemaphoreDelete(handle->alert_stopped_sem);
        handle->alert_stopped_sem = NULL;
    }

    handle->alert_callback = NULL;
    handle->alert_user_ctx = NULL;
    handle->alert_running = false;

    return remove_err;
}

const char *stusb4531_contract_type_str(stusb4531_contract_type_t type)
{
    switch (type) {
    case STUSB4531_CONTRACT_FIXED: return "fixed";
    case STUSB4531_CONTRACT_PPS: return "PPS";
    case STUSB4531_CONTRACT_EPR_AVS: return "EPR AVS";
    case STUSB4531_CONTRACT_SPR_AVS: return "SPR AVS";
    default: return "unknown";
    }
}

const char *stusb4531_typec_state_str(stusb4531_typec_state_t state)
{
    switch (state) {
    case STUSB4531_TYPEC_UNATTACHED_SNK: return "UNATTACHED_SNK";
    case STUSB4531_TYPEC_ATTACHWAIT_SNK: return "ATTACHWAIT_SNK";
    case STUSB4531_TYPEC_UNATTACHEDWAIT: return "UNATTACHEDWAIT";
    case STUSB4531_TYPEC_ATTACHED_SNK: return "ATTACHED_SNK";
    case STUSB4531_TYPEC_DEB_ACC_SNK: return "DEB_ACC_SNK";
    case STUSB4531_TYPEC_ERRORRECOVERY: return "ERRORRECOVERY";
    case STUSB4531_TYPEC_UNATTACHED: return "UNATTACHED";
    default: return "UNKNOWN";
    }
}

const char *stusb4531_pe_state_str(stusb4531_pe_state_t state)
{
    switch (state) {
    case STUSB4531_PE_INIT: return "INIT";
    case STUSB4531_PE_SNK_STARTUP: return "SNK_STARTUP";
    case STUSB4531_PE_SNK_DISCOVERY: return "SNK_DISCOVERY";
    case STUSB4531_PE_SNK_WAIT_FOR_CAPABILITIES: return "SNK_WAIT_FOR_CAPABILITIES";
    case STUSB4531_PE_SNK_EVALUATE_CAPABILITIES: return "SNK_EVALUATE_CAPABILITIES";
    case STUSB4531_PE_SNK_SELECT_CAPABILITIES_1: return "SNK_SELECT_CAPABILITIES_1";
    case STUSB4531_PE_SNK_SELECT_CAPABILITIES_2: return "SNK_SELECT_CAPABILITIES_2";
    case STUSB4531_PE_SNK_TRANSITION_SINK: return "SNK_TRANSITION_SINK";
    case STUSB4531_PE_SNK_READY: return "SNK_READY";
    case STUSB4531_PE_SNK_GET_SOURCE_CAP: return "SNK_GET_SOURCE_CAP";
    case STUSB4531_PE_SNK_READY_SENDING: return "SNK_READY_SENDING";
    default: return "UNKNOWN";
    }
}

const char *stusb4531_power_state_str(stusb4531_power_state_t state)
{
    switch (state) {
    case STUSB4531_POWER_NO_SOURCE: return "NO_SOURCE";
    case STUSB4531_POWER_USB_5V_ONLY: return "USB_5V_ONLY";
    case STUSB4531_POWER_PD_NEGOTIATING: return "PD_NEGOTIATING";
    case STUSB4531_POWER_PD_CAPABILITY_MISMATCH: return "PD_CAPABILITY_MISMATCH";
    case STUSB4531_POWER_PD_WRONG_VOLTAGE: return "PD_WRONG_VOLTAGE";
    case STUSB4531_POWER_PD_INSUFFICIENT_CURRENT: return "PD_INSUFFICIENT_CURRENT";
    case STUSB4531_POWER_VBUS_INVALID: return "VBUS_INVALID";
    case STUSB4531_POWER_FAULT: return "FAULT";
    case STUSB4531_POWER_CONTRACT_UNDECODABLE: return "CONTRACT_UNDECODABLE";
    case STUSB4531_POWER_READY: return "READY";
    default: return "UNKNOWN";
    }
}

/* RM0562 RESET_CTRL.ERROR_RECOVERY_EN. The application must ensure an
 * independent MCU supply because the sink path can open during recovery. */
esp_err_t stusb4531_recover_connection(stusb4531_handle_t handle)
{
    if (!handle) return ESP_ERR_INVALID_ARG;
    esp_err_t err = update_u8_bits(handle, 0x33u, 0x02u, 0x02u);
    if (err != ESP_OK) return err;
    vTaskDelay(pdMS_TO_TICKS(30));
    return update_u8_bits(handle, 0x33u, 0x02u, 0u);
}

esp_err_t stusb4531_get_profile_snapshot(stusb4531_handle_t handle,
                                        stusb4531_profile_snapshot_t *snapshot)
{
    if (!handle || !snapshot) return ESP_ERR_INVALID_ARG;
    esp_err_t err = read_u8(handle, STUSB4531_REG_APPLI_CTRL, &snapshot->appli_ctrl);
    if (err != ESP_OK) return err;
    return read_regs(handle, STUSB4531_REG_DEVICE_PDP, snapshot->profile, sizeof(snapshot->profile));
}

/* AN6388 / RM0562. NVM buffer aliases the first two source PDOs. Preserve
 * those bytes while in NVM mode so diagnostics cannot corrupt offer selection. */
#define NVM_CTRL 0x41u
#define NVM_MODE 0x80u
#define NVM_ENDED 0x40u

static esp_err_t nvm_wait(stusb4531_handle_t pd, uint8_t *status)
{
    for (unsigned i = 0; i < 100; ++i) {
        esp_err_t err = read_u8(pd, STUSB4531_REG_NVM_STATUS, status);
        if (err != ESP_OK) return err;
        if ((*status & 0xc0u) == 0xc0u) return ESP_OK;
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    return ESP_ERR_TIMEOUT;
}

esp_err_t stusb4531_read_nvm(stusb4531_handle_t pd, uint8_t sectors[32])
{
    if (!pd || !sectors) return ESP_ERR_INVALID_ARG;
    uint8_t status, mode, saved[9] = {STUSB4531_REG_DPM_SRC_PDO1};
    esp_err_t err = nvm_wait(pd, &status);
    if (err != ESP_OK) return err;
    err = read_regs(pd, STUSB4531_REG_DPM_SRC_PDO1, &saved[1], 8);
    if (err != ESP_OK) return err;
    err = write_u8(pd, NVM_CTRL, NVM_MODE);
    if (err != ESP_OK) return err;
    err = read_u8(pd, NVM_CTRL, &mode);
    if (err != ESP_OK || !(mode & NVM_MODE)) {
        (void)write_u8(pd, NVM_CTRL, 0);
        return err != ESP_OK ? err : ESP_ERR_INVALID_STATE;
    }
    for (unsigned sector = 0; sector < 4 && err == ESP_OK; ++sector) {
        uint8_t select = NVM_MODE | (sector << 4);
        err = write_u8(pd, NVM_CTRL, select);
        if (err == ESP_OK) err = write_u8(pd, NVM_CTRL, select | 1u);
        if (err == ESP_OK) err = nvm_wait(pd, &status);
        if (err == ESP_OK) err = read_regs(pd, STUSB4531_REG_DPM_SRC_PDO1, sectors + sector * 8, 8);
        esp_err_t stop = write_u8(pd, NVM_CTRL, select);
        if (err == ESP_OK) err = stop;
    }
    /* This writes only the shared RAM buffer, not a WRITE_CUST command. */
    esp_err_t restore = i2c_master_transmit(pd->dev, saved, sizeof(saved), pd->timeout_ms);
    esp_err_t leave = write_u8(pd, NVM_CTRL, 0);
    if (err != ESP_OK) return err;
    return restore != ESP_OK ? restore : leave;
}

/* AN6388 WRITE_CUST, with readback of the complete image. The caller owns
 * the original backup and the board-specific interpretation of these bytes. */
esp_err_t stusb4531_write_nvm(stusb4531_handle_t pd, const uint8_t sectors[32])
{
    return stusb4531_write_nvm_checked(pd, NULL, sectors);
}

esp_err_t stusb4531_write_nvm_checked(stusb4531_handle_t pd, const uint8_t expected[32],
                                      const uint8_t sectors[32])
{
    if (!pd || !sectors) return ESP_ERR_INVALID_ARG;
    stusb4531_contract_t contract;
    esp_err_t err = stusb4531_get_contract(pd, &contract);
    if (err != ESP_OK) return err;
    if (!contract.valid || !contract.decoded || contract.voltage_mv != 5000)
        return ESP_ERR_INVALID_STATE;
    uint8_t before[32], after[32], status = 0, mode = 0;
    err = stusb4531_read_nvm(pd, before);
    if (err != ESP_OK) return err;
    if (expected && memcmp(before, expected, sizeof(before))) return ESP_ERR_INVALID_STATE;
    uint8_t saved[9] = {STUSB4531_REG_DPM_SRC_PDO1};
    err = read_regs(pd, STUSB4531_REG_DPM_SRC_PDO1, saved + 1, 8);
    if (err != ESP_OK) return err;
    err = write_u8(pd, NVM_CTRL, NVM_MODE);
    if (err != ESP_OK) return err;
    err = read_u8(pd, NVM_CTRL, &mode);
    if (err == ESP_OK && !(mode & NVM_MODE)) err = ESP_ERR_INVALID_STATE;
    for (unsigned sector = 0; sector < 4 && err == ESP_OK; ++sector) {
        if (!memcmp(before + sector * 8, sectors + sector * 8, 8)) continue;
        uint8_t select = NVM_MODE | (sector << 4);
        uint8_t data[9] = {STUSB4531_REG_DPM_SRC_PDO1};
        memcpy(data + 1, sectors + sector * 8, 8);
        err = write_u8(pd, NVM_CTRL, select);
        if (err == ESP_OK) err = i2c_master_transmit(pd->dev, data, sizeof(data), pd->timeout_ms);
        if (err == ESP_OK) err = write_u8(pd, NVM_CTRL, select | 2u);
        if (err == ESP_OK) vTaskDelay(pdMS_TO_TICKS(10));
        if (err == ESP_OK) err = nvm_wait(pd, &status);
        if (err == ESP_OK && !(status & (1u << sector))) err = ESP_ERR_INVALID_RESPONSE;
        ESP_LOGI("stusb4531", "NVM write sector=%u status=%02x result=%s",
                 sector, status, esp_err_to_name(err));
        esp_err_t stop = write_u8(pd, NVM_CTRL, select);
        if (err == ESP_OK) err = stop;
    }
    /* Restore the shared Source PDO RAM buffer after using it for NVM. */
    esp_err_t restore = i2c_master_transmit(pd->dev, saved, sizeof(saved), pd->timeout_ms);
    esp_err_t leave = write_u8(pd, NVM_CTRL, 0);
    if (err != ESP_OK) return err;
    if (restore != ESP_OK) return restore;
    if (leave != ESP_OK) return leave;
    err = stusb4531_read_nvm(pd, after);
    if (err != ESP_OK) return err;
    return memcmp(after, sectors, sizeof(after)) ? ESP_ERR_INVALID_RESPONSE : ESP_OK;
}

esp_err_t stusb4531_reload_nvm(stusb4531_handle_t pd)
{
    if (!pd) return ESP_ERR_INVALID_ARG;
    uint8_t status = 0, mode = 0;
    esp_err_t err = nvm_wait(pd, &status);
    if (err != ESP_OK) return err;
    err = write_u8(pd, NVM_CTRL, NVM_MODE);
    if (err != ESP_OK) return err;
    err = read_u8(pd, NVM_CTRL, &mode);
    if (err != ESP_OK || !(mode & NVM_MODE)) {
        /* No reload was issued. Release the shared buffer as on a failed read. */
        (void)write_u8(pd, NVM_CTRL, 0);
        return err != ESP_OK ? err : ESP_ERR_INVALID_STATE;
    }
    /* RM0562 opcode 4 restarts this controller. I2C and VBUS disappear
     * before END_OP can be polled; AUX must maintain MCU power. */
    err = write_u8(pd, NVM_CTRL, NVM_MODE | 4u);
    if (err != ESP_OK) return err;
    vTaskDelay(pdMS_TO_TICKS(3000));
    err = nvm_wait(pd, &status);
    if (err == ESP_OK) err = stusb4531_wait_pe_ready(pd, 5000);
    ESP_LOGI("stusb4531", "NVM reload settled: %s", esp_err_to_name(err));
    return err;
}
