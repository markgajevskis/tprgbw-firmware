#pragma once

#include <stdbool.h>
#include <stdint.h>

/* TPRGBW v0.2 and v0.3 share the same ESP GPIO assignments. */
#define BOARD_PWM_R 20
#define BOARD_PWM_G 21
#define BOARD_PWM_B 22
#define BOARD_PWM_W 23
#define BOARD_PAIR 6
#define BOARD_STAT 15 /* D5; confirm against PCB silkscreen. */
#define BOARD_CONN 14 /* D4 */
#define BOARD_MUX_ST 5 /* High = AUX/IN1 or Hi-Z; low = USB/IN2. */
#define BOARD_PD_SDA 3
#define BOARD_PD_SCL 4
#define BOARD_PD_ALERT 2
#define BOARD_RS485_TX 18
#define BOARD_RS485_RX 19
#define BOARD_RS485_DE 7 /* U3 DE and active-low RE share this pin. */
#define BOARD_PWM_MAX 4095

typedef enum { BOARD_ZB_STARTING, BOARD_ZB_IDLE, BOARD_ZB_JOINING, BOARD_ZB_JOINED } board_zb_state_t;
typedef enum { BOARD_PD_NONE, BOARD_PD_NEGOTIATING, BOARD_PD_SUCCESS, BOARD_PD_FAILURE } board_pd_event_t;
void board_pd_notify(board_pd_event_t event);

typedef enum { BOARD_PAIR_NONE, BOARD_PAIR_JOIN, BOARD_PAIR_RESET } board_pair_event_t;

void board_init(void);
void board_set_light(const uint16_t pwm[4], bool identify);
void board_set_power_profile(uint32_t led_mw, uint32_t aux_mw);
void board_set_aux_limit_off(bool off);
/* Only the local USB setup may request a timed all-channel test. */
#define BOARD_LOAD_TEST_MS 8000u
const char *board_load_start(void);
const char *board_load_poll(unsigned *remaining_ms);
void board_load_cancel(void);
void board_set_network(board_zb_state_t state);
/* The Zigbee task owns transfer state. app_main owns trial boot state. */
void board_set_ota_transfer(bool active);
void board_set_ota_trial(bool pending);
/* True when the board loop is running and the coordinator has replied. */
bool board_online(void);
void board_set_pd(bool ready, bool fault, uint32_t voltage_mv, uint32_t power_mw);
int16_t board_temperature_centi_c(void);
typedef struct {
    int64_t time_us;
    /* Latest regular ADC values for read-only telemetry. */
    uint16_t rail_adc, temp_adc, rail_mv;
    /* USB burst results. Zero when no probe is running or a reading failed. */
    int uncorrected_mv;
    int adc_code;
    int check_pin_mv;
    uint32_t gain_ppm;
    uint32_t source_epoch;
    bool voltage_override;
    bool aux_limit_off; /* Saved preference. Voltage override suspends it. */
    bool aux;
    bool lights_off;
} board_rail_t;

board_rail_t board_read_rail(void);
void board_set_rail_probe(bool enabled);
void board_set_rail_gain(uint32_t ppm);
bool board_override_ready(uint32_t source_epoch);
void board_set_voltage_override(bool enabled);
board_pair_event_t board_take_pair_event(void);
bool board_aux_power_good(void);
/* Serialize PD NVM work, calibration, Zigbee resets and OTA reboots. */
bool board_try_begin_maintenance(void);
bool board_maintenance_ready(void);
void board_end_maintenance(void);
