#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "nvs_flash.h"
#include "esp_zigbee.h"
#include "ezbee/zha.h"
#include "driver/usb_serial_jtag.h"
#include "driver/usb_serial_jtag_vfs.h"
#include "board.h"
#include "board_identity.h"
#include "light_control.h"
#include "rs485.h"
#include "aux_psu.h"
#include "led_load.h"
#include "rail_calibration.h"
#include "pd_manager.h"
#include "zigbee_network.h"
#include "zigbee_lights.h"
#include "ota_update.h"
#include "zigbee_ota.h"

#define TEMP_ENDPOINT 12
#define ALL_CHANNELS 0x07FFF800U /* 11..26 */
/* Include channel 25 from the bring-up logs in the first, shorter scan.
 * The secondary scan still covers every other 2.4 GHz Zigbee channel. */
#define PRIMARY_CHANNELS ((1U << 11) | (1U << 15) | (1U << 20) | (1U << 25))
#define SECONDARY_CHANNELS (ALL_CHANNELS & ~PRIMARY_CHANNELS)
#define MANUFACTURER_NAME "\x06" "TPRGBW"
static const board_identity_t *identity;
/* Basic reports the release name. The OTA cluster reports the numeric counter. */
_Static_assert(sizeof(LAMP_VERSION) - 1 <= 16, "Basic SWBuildID is at most 16 bytes");
static const struct {
    uint8_t length;
    char value[sizeof(LAMP_VERSION)];
} build_id = {sizeof(LAMP_VERSION) - 1, LAMP_VERSION};

static const char *TAG = "zigbee_rgbw";

static void add_identity(ezb_af_ep_desc_t ep)
{
    ezb_zcl_cluster_desc_t basic = ezb_af_endpoint_get_cluster_desc(ep,
        EZB_ZCL_CLUSTER_ID_BASIC, EZB_ZCL_CLUSTER_SERVER);
    ESP_ERROR_CHECK(ezb_zcl_basic_cluster_desc_add_attr(basic,
        EZB_ZCL_ATTR_BASIC_MANUFACTURER_NAME_ID, (void *)MANUFACTURER_NAME));
    ESP_ERROR_CHECK(ezb_zcl_basic_cluster_desc_add_attr(basic,
        EZB_ZCL_ATTR_BASIC_MODEL_IDENTIFIER_ID, identity->zcl_model));
    ESP_ERROR_CHECK(ezb_zcl_basic_cluster_desc_add_attr(basic,
        EZB_ZCL_ATTR_BASIC_HW_VERSION_ID, &identity->hw_version));
    ESP_ERROR_CHECK(ezb_zcl_basic_cluster_desc_add_attr(basic,
        EZB_ZCL_ATTR_BASIC_SW_BUILD_ID_ID, (void *)&build_id));
}

static void zigbee_action_handler(ezb_zcl_core_action_callback_id_t id, void *message)
{
    if (id == EZB_ZCL_CORE_OTA_UPGRADE_CLIENT_PROGRESS_CB_ID ||
        id == EZB_ZCL_CORE_OTA_UPGRADE_QUERY_NEXT_IMAGE_RSP_CB_ID) {
        zigbee_ota_action(id, message);
        return;
    }
    if (id == EZB_ZCL_CORE_SET_ATTR_VALUE_CB_ID && message) {
        ezb_zcl_set_attr_value_message_t *m = message;
        m->out.result = m->info.status;
        const ezb_zcl_attribute_t *a = &m->in.attribute;
        if ((m->info.dst_ep == RGB_ENDPOINT || m->info.dst_ep == WHITE_ENDPOINT) &&
            (m->info.cluster_id == EZB_ZCL_CLUSTER_ID_ON_OFF || m->info.cluster_id == EZB_ZCL_CLUSTER_ID_LEVEL)) {
            uint8_t value = 0;
            if (a->data.value && a->data.size == 1) memcpy(&value, a->data.value, 1);
            ESP_LOGD(TAG, "ZCL ATTR ep=%u cluster=%04x attr=%04x value=%u status=%02x",
                     m->info.dst_ep, m->info.cluster_id, a->id, value, m->info.status);
        }
    }
}

static bool observe_command(const ezb_zcl_raw_frame_t *frame)
{
    if (frame) light_control_command(frame->header);
    return zigbee_network_observe_zcl(frame);
}

static void create_endpoints(void)
{
    ezb_af_device_desc_t device = ezb_af_create_device_desc();
    ezb_zha_color_dimmable_light_config_t rgb = EZB_ZHA_COLOR_DIMMABLE_LIGHT_CONFIG();
    rgb.basic_cfg.power_source = 4; /* DC supply; router's receiver always on. */
    rgb.on_off_cfg.on_off = false;
    rgb.level_cfg.current_level = 254;
    rgb.color_cfg.current_x = 21167; /* HA neutral white, x=0.323, y=0.329. */
    rgb.color_cfg.current_y = 21561;
    rgb.color_cfg.color_mode = EZB_ZCL_COLOR_CONTROL_COLOR_MODE_CURRENT_X_AND_CURRENT_Y;
    rgb.color_cfg.enhanced_color_mode = EZB_ZCL_COLOR_CONTROL_ENHANCED_COLOR_MODE_CURRENT_X_AND_CURRENT_Y;
    rgb.color_cfg.color_capabilities = EZB_ZCL_COLOR_CONTROL_COLOR_CAPABILITIES_XY_SUPPORTED;
    ezb_af_ep_desc_t rgb_ep = ezb_zha_create_color_dimmable_light(RGB_ENDPOINT, &rgb);
    ezb_zha_dimmable_light_config_t white = EZB_ZHA_DIMMABLE_LIGHT_CONFIG();
    white.basic_cfg.power_source = 4;
    white.on_off_cfg.on_off = false;
    white.level_cfg.current_level = 254;
    ezb_af_ep_desc_t white_ep = ezb_zha_create_dimmable_light(WHITE_ENDPOINT, &white);
    ezb_zha_temperature_sensor_config_t temp = EZB_ZHA_TEMPERATURE_SENSOR_CONFIG();
    temp.basic_cfg.power_source = 4;
    temp.temp_meas_cfg.measured_value = INT16_MIN;
    temp.temp_meas_cfg.min_measured_value = -4000;
    temp.temp_meas_cfg.max_measured_value = 12500;
    ezb_af_ep_desc_t temp_ep = ezb_zha_create_temperature_sensor(TEMP_ENDPOINT, &temp);
    if (!device || !rgb_ep || !white_ep || !temp_ep) ESP_ERROR_CHECK(ESP_ERR_NO_MEM);
    add_identity(rgb_ep);
    add_identity(white_ep);
    add_identity(temp_ep);
    zigbee_ota_add_client(rgb_ep);
    ESP_ERROR_CHECK(ezb_af_device_add_endpoint_desc(device, rgb_ep));
    ESP_ERROR_CHECK(ezb_af_device_add_endpoint_desc(device, white_ep));
    ESP_ERROR_CHECK(ezb_af_device_add_endpoint_desc(device, temp_ep));
    ESP_ERROR_CHECK(ezb_af_device_desc_register(device));
    zigbee_ota_configure();
    ezb_zcl_reporting_info_t reporting = ezb_zcl_reporting_info_find(TEMP_ENDPOINT,
        EZB_ZCL_CLUSTER_ID_TEMPERATURE_MEASUREMENT, EZB_ZCL_CLUSTER_SERVER,
        EZB_ZCL_ATTR_TEMPERATURE_MEASUREMENT_MEASURED_VALUE_ID, EZB_ZCL_STD_MANUF_CODE);
    if (reporting) {
        ezb_zcl_attr_variable_t delta = {.s16 = 50}; /* 0.5 C, 10..300 s; ZHA may override. */
        ESP_ERROR_CHECK(ezb_zcl_reporting_info_update(reporting, 10, 300, &delta));
        ESP_ERROR_CHECK(ezb_zcl_reporting_info_update_default_interval(reporting, 10, 300));
    }
    ezb_zcl_raw_command_handler_register(observe_command);
    ezb_zcl_core_action_handler_register(zigbee_action_handler);
}

static void update_temperature(void)
{
    static int64_t last_update;
    const int64_t now = esp_timer_get_time();
    if (now - last_update < 5000000) return;
    last_update = now;
    int16_t temperature = board_temperature_centi_c();
    ezb_zcl_status_t status = ezb_zcl_set_attr_value(TEMP_ENDPOINT,
        EZB_ZCL_CLUSTER_ID_TEMPERATURE_MEASUREMENT, EZB_ZCL_CLUSTER_SERVER,
        EZB_ZCL_ATTR_TEMPERATURE_MEASUREMENT_MEASURED_VALUE_ID,
        EZB_ZCL_STD_MANUF_CODE, &temperature, false);
    if (status != EZB_ZCL_STATUS_SUCCESS)
        ESP_LOGW(TAG, "Temperature attribute update failed: %d", status);
}

static void control_task(void *arg)
{
    (void)arg;
    for (;;) {
        if (esp_zigbee_lock_acquire(pdMS_TO_TICKS(20))) {
            const bool ready = zigbee_network_tick();
            const bool restart = ready && zigbee_ota_tick();
            if (ready) {
                /* Transitions and scene recalls need not emit a callback for each step. */
                light_control_sync();
                update_temperature();
            }
            esp_zigbee_lock_release();
            if (restart) esp_restart();
        }
        vTaskDelay(pdMS_TO_TICKS(40));
    }
}

static void zigbee_task(void *arg)
{
    (void)arg;
    esp_zigbee_config_t config = {
        .device_config = {.device_type = EZB_NWK_DEVICE_TYPE_ROUTER,
            .install_code_policy = false, .zczr_config = {.max_children = 10}},
        .platform_config = {.storage_partition_name = "nvs",
            .radio_config = {.radio_mode = ESP_ZIGBEE_RADIO_MODE_NATIVE}},
    };
    ESP_ERROR_CHECK(esp_zigbee_init(&config));
    ezb_aps_secur_enable_distributed_security(false);
    ESP_ERROR_CHECK(ezb_bdb_set_primary_channel_set(PRIMARY_CHANNELS));
    ESP_ERROR_CHECK(ezb_bdb_set_secondary_channel_set(SECONDARY_CHANNELS));
    ESP_ERROR_CHECK(ezb_app_signal_add_handler(zigbee_network_signal));
    create_endpoints();
    ESP_ERROR_CHECK(esp_zigbee_start(false));
    if (xTaskCreate(control_task, "zb_control", 6144, NULL, 4, NULL) != pdPASS) ESP_ERROR_CHECK(ESP_ERR_NO_MEM);
    esp_zigbee_launch_mainloop();
    ESP_ERROR_CHECK(ESP_FAIL); /* Unexpected stack exit: reboot with outputs off. */
}

void app_main(void)
{
    /* Buffer the secondary USB console; direct FIFO writes lose long lines. */
    usb_serial_jtag_driver_config_t usb = {.tx_buffer_size = 4096, .rx_buffer_size = 256};
    const esp_err_t usb_status = usb_serial_jtag_driver_install(&usb);
    if (usb_status == ESP_OK) usb_serial_jtag_vfs_use_driver();
    else ESP_LOGW(TAG, "USB log buffering unavailable: %s", esp_err_to_name(usb_status));
    board_init();
    const esp_reset_reason_t reset = esp_reset_reason();
    identity = board_identity_read();
    ESP_LOGI(TAG, "%s firmware=" LAMP_VERSION " reset=%d RGB ep10, white ep11, temperature ep12",
             identity->zcl_model + 1, reset);
    if (reset == ESP_RST_BROWNOUT || reset == ESP_RST_PWR_GLITCH)
        ESP_LOGW(TAG, "Power-related reset, check the supply and LED load");
    /* A damaged partition also contains the PD backup. Leave it intact and
     * keep the board task running with both power budgets at zero. */
    esp_err_t err = nvs_flash_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "NVS init failed: %s. Zigbee, PD and lamp outputs disabled", esp_err_to_name(err));
        ota_check_boot(false);
        return;
    }
    rail_calibration_load();
    led_load_init();
    ESP_ERROR_CHECK(aux_psu_init());
    pd_manager_start();
    if (xTaskCreate(zigbee_task, "zigbee_main", 10240, NULL, 5, NULL) != pdPASS) ESP_ERROR_CHECK(ESP_ERR_NO_MEM);
    rs485_start();
    if (usb_status == ESP_OK) rail_usb_start();
    ota_check_boot(true);
}
