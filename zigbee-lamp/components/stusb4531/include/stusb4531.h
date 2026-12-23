#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define STUSB4531_I2C_ADDR_0         0x28u
#define STUSB4531_I2C_ADDR_1         0x29u
#define STUSB4531_DEFAULT_FREQ_HZ     100000u
#define STUSB4531_DEFAULT_TIMEOUT_MS  100
#define STUSB4531_MAX_SOURCE_PDOS     7u

#define STUSB4531_EXPECTED_VID 0x0483u
#define STUSB4531_EXPECTED_PID 0x4531u

typedef struct stusb4531_t *stusb4531_handle_t;

typedef struct {
    uint8_t i2c_address;
    uint32_t scl_speed_hz;
    int timeout_ms;
} stusb4531_config_t;

#define STUSB4531_CONFIG_DEFAULT() \
    { \
        .i2c_address = STUSB4531_I2C_ADDR_0, \
        .scl_speed_hz = STUSB4531_DEFAULT_FREQ_HZ, \
        .timeout_ms = STUSB4531_DEFAULT_TIMEOUT_MS, \
    }

typedef enum {
    STUSB4531_ORIENTATION_DIRECT = 0,
    STUSB4531_ORIENTATION_REVERSE = 1,
} stusb4531_orientation_t;

typedef enum {
    STUSB4531_CC_OPEN = 0,
    STUSB4531_CC_DEFAULT = 1,
    STUSB4531_CC_1A5 = 2,
    STUSB4531_CC_3A0 = 3,
} stusb4531_cc_state_t;

typedef enum {
    STUSB4531_TYPEC_UNATTACHED_SNK = 0x00,
    STUSB4531_TYPEC_ATTACHWAIT_SNK = 0x01,
    STUSB4531_TYPEC_UNATTACHEDWAIT = 0x02,
    STUSB4531_TYPEC_ATTACHED_SNK = 0x03,
    STUSB4531_TYPEC_DEB_ACC_SNK = 0x04,
    STUSB4531_TYPEC_ERRORRECOVERY = 0x0D,
    STUSB4531_TYPEC_UNATTACHED = 0x0E,
} stusb4531_typec_state_t;

typedef enum {
    STUSB4531_PE_INIT = 0x00,
    STUSB4531_PE_SNK_STARTUP = 0x09,
    STUSB4531_PE_SNK_DISCOVERY = 0x0A,
    STUSB4531_PE_SNK_WAIT_FOR_CAPABILITIES = 0x0B,
    STUSB4531_PE_SNK_EVALUATE_CAPABILITIES = 0x0C,
    STUSB4531_PE_SNK_SELECT_CAPABILITIES_1 = 0x0D,
    STUSB4531_PE_SNK_SELECT_CAPABILITIES_2 = 0x0E,
    STUSB4531_PE_SNK_TRANSITION_SINK = 0x0F,
    STUSB4531_PE_SNK_READY = 0x10,
    STUSB4531_PE_SNK_GET_SOURCE_CAP = 0x11,
    STUSB4531_PE_SNK_READY_SENDING = 0x12,
} stusb4531_pe_state_t;

typedef enum {
    STUSB4531_CONTRACT_UNKNOWN = 0,
    STUSB4531_CONTRACT_FIXED,
    STUSB4531_CONTRACT_PPS,
    STUSB4531_CONTRACT_EPR_AVS,
    STUSB4531_CONTRACT_SPR_AVS,
} stusb4531_contract_type_t;

typedef struct {
    uint16_t vid;
    uint16_t pid;
    uint32_t xid;
    uint8_t fw_revision;
    uint8_t hw_revision;
    uint8_t pd_revision_major;
    uint8_t pd_revision_minor;
    uint8_t pd_version_major;
    uint8_t pd_version_minor;
} stusb4531_device_info_t;

typedef struct {
    bool attached;
    stusb4531_orientation_t orientation;
    stusb4531_cc_state_t cc1_state;
    stusb4531_cc_state_t cc2_state;

    bool vbus_sink_enabled;
    bool nvm_loaded;
    bool thermal_warning;
    bool thermal_shutdown;

    uint8_t selected_sink_pdo;   /* 1..4 */
    uint8_t source_pdo_count;    /* 0..7 */

    stusb4531_typec_state_t typec_state;
    stusb4531_pe_state_t pe_state;

    uint8_t raw_vbus_status;
    uint8_t raw_cc_status;
    uint8_t raw_gpio_status;
    uint8_t raw_nvm_status;
    uint8_t raw_hw_fault_status;
} stusb4531_status_t;

typedef struct {
    bool valid;
    bool decoded;
    stusb4531_contract_type_t type;
    uint8_t object_position;       /* 1-based source PDO index */
    bool capability_mismatch;
    uint32_t voltage_mv;
    uint32_t operating_current_ma;
    uint32_t source_pdo_raw;
    uint32_t rdo_raw;
} stusb4531_contract_t;

/**
 * PDO1 (5 V) current policy supported by the STUSB4531 VSAFE_5V_CURRENT field.
 *
 * DEFAULT_500MA corresponds to the USB default-current clamp documented by ST.
 * PDP_CLAMP_5A uses DEVICE_PDP/5 V, clamped to 5 A.
 */
typedef enum {
    STUSB4531_PDO1_CURRENT_DEFAULT_500MA = 0,
    STUSB4531_PDO1_CURRENT_1A5 = 1,
    STUSB4531_PDO1_CURRENT_3A0 = 2,
    STUSB4531_PDO1_CURRENT_PDP_CLAMP_5A = 3,
} stusb4531_pdo1_current_t;

/**
 * Runtime sink profile.
 *
 * This API configures the volatile I2C register bank only. It never enters
 * STUSB4531 NVM programming mode and never writes NVM_CUST_CTRL.
 *
 * The current of custom fixed PDO2 is derived by STUSB4531 from DEVICE_PDP /
 * PDO2 voltage, then clamped to either 3 A or 5 A. For example 30 W / 12 V
 * yields exactly 2.5 A with the 3 A clamp selected.
 */
typedef struct {
    uint32_t device_power_mw;
    uint8_t fixed_pdo_count; /* 1 or 2; zero retains legacy two-PDO default. */

    stusb4531_pdo1_current_t pdo1_current;

    /* Custom fixed PDO2. Must be 5..20 V in 50 mV steps. */
    uint32_t pdo2_voltage_mv;
    bool pdo2_current_clamp_5a;

    /* Optional PPS APDO. Voltage range uses 100 mV steps, current 50 mA. */
    bool pps_enabled;
    uint32_t pps_min_voltage_mv;
    uint32_t pps_max_voltage_mv;
    uint32_t pps_target_voltage_mv;
    uint32_t pps_max_current_ma;
    bool pps_preferred;

    /* Sink capability bits reported over PD. */
    bool usb_comm_capable;
    bool dual_role_data;
    bool unconstrained_power;
    bool higher_capability;
    bool epr_capable;

    /* APPLI_CTRL policy. */
    bool allow_5v_power_path;       /* true -> ABOVE_5V = 0 */
    bool require_5v_current_match;  /* true -> MISMATCH_5V = 1 */
    bool allow_pd_current_mismatch; /* true -> MISMATCH_PD = 1 */
    bool use_source_current_in_rdo; /* true -> OPERATING_CURRENT_SEL = 1 */
} stusb4531_sink_config_t;

/* RGBW-board development profile: USB 5 V fallback + 12 V/2.5 A + PPS. */
#define STUSB4531_SINK_CONFIG_12V_2A5() \
    { \
        .device_power_mw = 30000u, \
        .pdo1_current = STUSB4531_PDO1_CURRENT_DEFAULT_500MA, \
        .pdo2_voltage_mv = 12000u, \
        .pdo2_current_clamp_5a = false, \
        .pps_enabled = true, \
        .pps_min_voltage_mv = 9000u, \
        .pps_max_voltage_mv = 15000u, \
        .pps_target_voltage_mv = 12000u, \
        .pps_max_current_ma = 2500u, \
        .pps_preferred = true, \
        .usb_comm_capable = true, \
        .dual_role_data = false, \
        .unconstrained_power = false, \
        .higher_capability = true, \
        .epr_capable = false, \
        .allow_5v_power_path = true, \
        .require_5v_current_match = false, \
        .allow_pd_current_mismatch = false, \
        .use_source_current_in_rdo = false, \
    }

typedef enum {
    STUSB4531_POWER_NO_SOURCE = 0,
    STUSB4531_POWER_USB_5V_ONLY,
    STUSB4531_POWER_PD_NEGOTIATING,
    STUSB4531_POWER_PD_CAPABILITY_MISMATCH,
    STUSB4531_POWER_PD_WRONG_VOLTAGE,
    STUSB4531_POWER_PD_INSUFFICIENT_CURRENT,
    STUSB4531_POWER_VBUS_INVALID,
    STUSB4531_POWER_FAULT,
    STUSB4531_POWER_CONTRACT_UNDECODABLE,
    STUSB4531_POWER_READY,
} stusb4531_power_state_t;

typedef struct {
    uint32_t required_voltage_mv;
    uint32_t minimum_current_ma;

    /* 0 means the negotiated nominal voltage must match exactly. */
    uint32_t voltage_tolerance_mv;
} stusb4531_power_requirement_t;

#define STUSB4531_POWER_REQUIREMENT_12V_2A5() \
    { \
        .required_voltage_mv = 12000u, \
        .minimum_current_ma = 2500u, \
        .voltage_tolerance_mv = 0u, \
    }

typedef struct {
    stusb4531_power_state_t state;
    bool lamp_power_ok;
    bool attached;
    bool explicit_contract;
    bool capability_mismatch;
    bool vbus_sink_enabled;
    bool vbus_valid;
    bool vbus_high;
    bool vbus_low;
    bool thermal_warning;
    bool thermal_shutdown;

    uint32_t negotiated_voltage_mv;
    uint32_t operating_current_ma;
    stusb4531_contract_type_t contract_type;
    uint8_t source_pdo_count;
} stusb4531_power_status_t;

/*
 * Normalized interrupt/event flags.
 *
 * Functional events are maskable in the STUSB4531. Hardware-fault events are
 * deliberately included in the same callback bitmask even though ST states
 * that they are non-maskable.
 */
typedef uint32_t stusb4531_event_mask_t;

#define STUSB4531_EVENT_NVM_DOWNLOADED       (UINT32_C(1) << 0)
#define STUSB4531_EVENT_CC_CHANGED           (UINT32_C(1) << 1)
#define STUSB4531_EVENT_ATTACH_CHANGED       (UINT32_C(1) << 2)

#define STUSB4531_EVENT_PRL_TX_ERR            (UINT32_C(1) << 3)
#define STUSB4531_EVENT_PRL_TX_DISCARD        (UINT32_C(1) << 4)
#define STUSB4531_EVENT_PRL_MSG_SENT          (UINT32_C(1) << 5)
#define STUSB4531_EVENT_PRL_MSG_RECEIVED      (UINT32_C(1) << 6)
#define STUSB4531_EVENT_PRL_HARD_RESET_DONE   (UINT32_C(1) << 7)
#define STUSB4531_EVENT_PRL_HARD_RESET_RX     (UINT32_C(1) << 8)

#define STUSB4531_EVENT_PD_TX_BUFFER_READY    (UINT32_C(1) << 9)
#define STUSB4531_EVENT_PD_AMS_STOPPED        (UINT32_C(1) << 10)
#define STUSB4531_EVENT_PD_TRANSITION_END     (UINT32_C(1) << 11)
#define STUSB4531_EVENT_PD_TRANSITION_WINDOW  (UINT32_C(1) << 12)

#define STUSB4531_EVENT_VBUS_HIGH             (UINT32_C(1) << 13)
#define STUSB4531_EVENT_VBUS_LOW              (UINT32_C(1) << 14)
#define STUSB4531_EVENT_VBUS_VALID            (UINT32_C(1) << 15)
#define STUSB4531_EVENT_VBUS_VSAFE0V          (UINT32_C(1) << 16)

#define STUSB4531_EVENT_HW_I2C_WATCHDOG       (UINT32_C(1) << 17)
#define STUSB4531_EVENT_HW_CC_OVP             (UINT32_C(1) << 18)
#define STUSB4531_EVENT_HW_THERMAL_WARNING    (UINT32_C(1) << 19)
#define STUSB4531_EVENT_HW_THERMAL_SHUTDOWN   (UINT32_C(1) << 20)

#define STUSB4531_EVENT_FUNCTIONAL_ALL ( \
    STUSB4531_EVENT_NVM_DOWNLOADED | \
    STUSB4531_EVENT_CC_CHANGED | \
    STUSB4531_EVENT_ATTACH_CHANGED | \
    STUSB4531_EVENT_PRL_TX_ERR | \
    STUSB4531_EVENT_PRL_TX_DISCARD | \
    STUSB4531_EVENT_PRL_MSG_SENT | \
    STUSB4531_EVENT_PRL_MSG_RECEIVED | \
    STUSB4531_EVENT_PRL_HARD_RESET_DONE | \
    STUSB4531_EVENT_PRL_HARD_RESET_RX | \
    STUSB4531_EVENT_PD_TX_BUFFER_READY | \
    STUSB4531_EVENT_PD_AMS_STOPPED | \
    STUSB4531_EVENT_PD_TRANSITION_END | \
    STUSB4531_EVENT_PD_TRANSITION_WINDOW | \
    STUSB4531_EVENT_VBUS_HIGH | \
    STUSB4531_EVENT_VBUS_LOW | \
    STUSB4531_EVENT_VBUS_VALID | \
    STUSB4531_EVENT_VBUS_VSAFE0V)

#define STUSB4531_EVENT_HARDWARE_ALL ( \
    STUSB4531_EVENT_HW_I2C_WATCHDOG | \
    STUSB4531_EVENT_HW_CC_OVP | \
    STUSB4531_EVENT_HW_THERMAL_WARNING | \
    STUSB4531_EVENT_HW_THERMAL_SHUTDOWN)

/* Useful low-noise set for normal sink operation. Hardware faults are always active. */
#define STUSB4531_ALERT_EVENTS_DEFAULT ( \
    STUSB4531_EVENT_CC_CHANGED | \
    STUSB4531_EVENT_ATTACH_CHANGED | \
    STUSB4531_EVENT_PD_TRANSITION_END | \
    STUSB4531_EVENT_VBUS_HIGH | \
    STUSB4531_EVENT_VBUS_LOW | \
    STUSB4531_EVENT_VBUS_VALID | \
    STUSB4531_EVENT_VBUS_VSAFE0V)

typedef struct {
    stusb4531_event_mask_t events;

    /* Top-level ALERT_STATUS value sampled before clearing source events. */
    uint8_t raw_alert_status;

    /* Read-to-clear event registers. Preserve these if exact chip events matter. */
    uint8_t raw_connection_trans;
    uint8_t raw_prl_trans;
    uint8_t raw_pd_status_event;
    uint8_t raw_monitoring_trans;
    uint8_t raw_hw_fault_trans;

    /* Associated real-time status snapshots read after their event register. */
    uint8_t raw_cc_status;
    uint8_t raw_nvm_status;
    uint8_t raw_monitoring_status;
    uint8_t raw_hw_fault_status;

    bool attached;
    stusb4531_orientation_t orientation;
    stusb4531_cc_state_t cc1_state;
    stusb4531_cc_state_t cc2_state;
    bool nvm_loaded;

    bool vbus_high;
    bool vbus_low;
    bool vbus_valid;
    bool vbus_vsafe0v;

    bool thermal_warning;
    bool thermal_shutdown;
} stusb4531_alert_snapshot_t;

typedef void (*stusb4531_alert_callback_t)(stusb4531_handle_t handle,
                                            const stusb4531_alert_snapshot_t *alert,
                                            void *user_ctx);

typedef struct {
    gpio_num_t gpio_num;

    /* Controls maskable functional events only. Hardware faults cannot be masked. */
    stusb4531_event_mask_t enabled_events;

    stusb4531_alert_callback_t callback;
    void *user_ctx;

    uint32_t task_stack_size;
    uint32_t task_priority;

    /* Your board has an external 4.7k pull-up, so leave this false. */
    bool enable_internal_pullup;
} stusb4531_alert_config_t;

#define STUSB4531_ALERT_CONFIG_DEFAULT(gpio_) \
    { \
        .gpio_num = (gpio_), \
        .enabled_events = STUSB4531_ALERT_EVENTS_DEFAULT, \
        .callback = NULL, \
        .user_ctx = NULL, \
        .task_stack_size = 3072u, \
        .task_priority = 5u, \
        .enable_internal_pullup = false, \
    }

/**
 * @brief Create an STUSB4531 device instance on an existing ESP-IDF I2C bus.
 *
 * This does not probe the chip and therefore also succeeds while the STUSB4531
 * is unpowered. This is useful on systems where the MCU can boot from another
 * supply before a USB-C source is attached.
 */
esp_err_t stusb4531_new(i2c_master_bus_handle_t bus,
                        const stusb4531_config_t *config,
                        stusb4531_handle_t *out_handle);

esp_err_t stusb4531_del(stusb4531_handle_t handle);

/** Probe the configured I2C address. */
esp_err_t stusb4531_probe(stusb4531_handle_t handle);

/** Wait until NVM has been copied into the runtime register bank. */
esp_err_t stusb4531_wait_nvm_loaded(stusb4531_handle_t handle, uint32_t timeout_ms);

esp_err_t stusb4531_get_device_info(stusb4531_handle_t handle,
                                    stusb4531_device_info_t *info);

/** Verify ST VID 0x0483 and PID 0x4531. */
esp_err_t stusb4531_verify_identity(stusb4531_handle_t handle);

esp_err_t stusb4531_get_status(stusb4531_handle_t handle,
                               stusb4531_status_t *status);

/**
 * Read and decode the current explicit contract.
 *
 * Returns ESP_OK when the I2C accesses succeeded. If no stable explicit
 * contract is present, contract->valid is false.
 */
esp_err_t stusb4531_get_contract(stusb4531_handle_t handle,
                                 stusb4531_contract_t *contract);

/** Read raw Source PDOs reported by the connected source. */
esp_err_t stusb4531_get_source_pdos(stusb4531_handle_t handle,
                                    uint32_t *pdos,
                                    size_t capacity,
                                    size_t *out_count);

/**
 * Apply a sink profile to the volatile runtime registers only.
 *
 * No NVM erase/program/write operation is performed. A later STUSB4531 power
 * cycle reloads the previous NVM configuration and discards these settings.
 * The function reads the affected registers back and returns
 * ESP_ERR_INVALID_RESPONSE if verification fails.
 */
esp_err_t stusb4531_apply_volatile_sink_config(stusb4531_handle_t handle,
                                                const stusb4531_sink_config_t *config);

/** Read back the runtime profile without writes; detects independent PD resets. */
esp_err_t stusb4531_verify_sink_config(stusb4531_handle_t handle,
                                      const stusb4531_sink_config_t *config);

/** Wait for the STUSB4531 policy engine to reach PE_SNK_READY. */
esp_err_t stusb4531_wait_pe_ready(stusb4531_handle_t handle, uint32_t timeout_ms);

/**
 * Send a USB-PD Get_Source_Cap control message through STUSB4531 hybrid mode.
 *
 * The chip must already have a stable explicit contract (PE_SNK_READY). When
 * Source_Capabilities arrives, STUSB4531 evaluates it autonomously using the
 * current volatile sink configuration and can renegotiate the contract.
 */
esp_err_t stusb4531_request_source_capabilities(stusb4531_handle_t handle);

/** Evaluate whether the current contract is safe/adequate for the application. */
esp_err_t stusb4531_get_power_status(stusb4531_handle_t handle,
                                     const stusb4531_power_requirement_t *requirement,
                                     stusb4531_power_status_t *power);

/**
 * Configure the STUSB4531 functional interrupt masks.
 *
 * A bit in enabled_events means "generate ALERT for this event". Hardware-fault
 * events are not accepted here because STUSB4531 hardware faults are non-maskable.
 *
 * The function first masks all functional groups, updates the per-event masks,
 * then unmasks only the groups that contain enabled events. This avoids transient
 * ALERT assertions while the mask registers are being changed.
 */
esp_err_t stusb4531_alert_set_enabled_events(stusb4531_handle_t handle,
                                              stusb4531_event_mask_t enabled_events);

/**
 * Read one ALERT snapshot and clear the corresponding event latches.
 *
 * IMPORTANT: CONNECTION_TRANS, PRL_TRANS, PD_STATUS_EVENT, MONITORING_TRANS and
 * HW_FAULT_TRANS are read-to-clear registers. This function reads each asserted
 * group exactly once and stores the value in the returned snapshot before it is
 * cleared by the chip.
 *
 * This API is usable without the GPIO/task helper, e.g. with a board-specific ISR.
 */
esp_err_t stusb4531_alert_read_and_clear(stusb4531_handle_t handle,
                                          stusb4531_alert_snapshot_t *alert);

/**
 * Start ESP-IDF GPIO based ALERT handling.
 *
 * STUSB4531 ALERT is active-low/open-drain. The driver uses a falling-edge GPIO
 * interrupt only to wake a FreeRTOS task; all I2C work is performed in that task.
 * The task drains read-to-clear event registers while ALERT remains low. Thus, a
 * second event that occurs while ALERT is already asserted is not lost even
 * though it cannot create a second falling edge.
 *
 * The callback runs in the driver's FreeRTOS task, never in ISR context. Keep it
 * reasonably short and do not call stusb4531_alert_stop() or stusb4531_del()
 * from inside the callback.
 */
esp_err_t stusb4531_alert_start(stusb4531_handle_t handle,
                                 const stusb4531_alert_config_t *config);

esp_err_t stusb4531_alert_stop(stusb4531_handle_t handle);

const char *stusb4531_contract_type_str(stusb4531_contract_type_t type);
const char *stusb4531_typec_state_str(stusb4531_typec_state_t state);
const char *stusb4531_pe_state_str(stusb4531_pe_state_t state);
const char *stusb4531_power_state_str(stusb4531_power_state_t state);

/* Read-only snapshot of the current functional profile. On USB power-up it
 * reflects NVM until firmware changes it; an MCU-only reset does not reload NVM. */
typedef struct {
    uint8_t appli_ctrl;
    uint8_t profile[9]; /* DEVICE_PDP..SNK_APDO_FILL_3, addresses 0x51..0x59. */
} stusb4531_profile_snapshot_t;
esp_err_t stusb4531_get_profile_snapshot(stusb4531_handle_t handle,
                                        stusb4531_profile_snapshot_t *snapshot);

/* AN6388: four customer NVM sectors, eight bytes each. Reads temporarily
 * enter NVM mode; no persistent writes. Call with the PD task's sole ownership. */
esp_err_t stusb4531_read_nvm(stusb4531_handle_t handle, uint8_t sectors[32]);

/* Persistent programming: AN6388 WRITE_CUST, changed sectors only, readback
 * verified. Requires a backup, stable 5 V VBUS and independent MCU supply.
 * Caller must reload before resuming normal PD management. No retries. */
esp_err_t stusb4531_write_nvm(stusb4531_handle_t handle, const uint8_t sectors[32]);
/* Same operation, aborting if the pre-write read differs from expected. */
esp_err_t stusb4531_write_nvm_checked(stusb4531_handle_t handle, const uint8_t expected[32],
                                      const uint8_t sectors[32]);
/* RM0562 opcode 4. Restarts PD controller and interrupts USB power. */
esp_err_t stusb4531_reload_nvm(stusb4531_handle_t handle);

/* Forces Type-C error recovery for 30 ms; interrupts USB power. Use only
 * when the MCU has an independent supply. Does not write NVM. */
esp_err_t stusb4531_recover_connection(stusb4531_handle_t handle);

#ifdef __cplusplus
}
#endif
