#pragma once

#include <stdint.h>

/* Identification */
#define STUSB4531_REG_VID_LOW                     0x00u
#define STUSB4531_REG_VID_HIGH                    0x01u
#define STUSB4531_REG_PID_LOW                     0x02u
#define STUSB4531_REG_PID_HIGH                    0x03u
#define STUSB4531_REG_XID_0                       0x04u
#define STUSB4531_REG_FW_REVISION                 0x08u
#define STUSB4531_REG_HW_REVISION                 0x09u
#define STUSB4531_REG_PD_REVISION                 0x0Au
#define STUSB4531_REG_PD_VERSION                  0x0Bu

/* ALERT / event registers */
#define STUSB4531_REG_ALERT_STATUS                 0x10u
#define STUSB4531_REG_ALERT_STATUS_MASK            0x11u
#define STUSB4531_REG_PD_STATUS_EVENT              0x12u /* RC */
#define STUSB4531_REG_PD_STATUS_EVENT_MASK         0x13u
#define STUSB4531_REG_MONITORING_TRANS             0x14u /* RC */
#define STUSB4531_REG_MONITORING_MASK              0x15u
#define STUSB4531_REG_MONITORING_STATUS            0x16u
#define STUSB4531_REG_PRL_TRANS                    0x17u /* RC */
#define STUSB4531_REG_PRL_STATUS_MASK              0x18u

/* Runtime status */
#define STUSB4531_REG_VBUS_STATUS                  0x19u
#define STUSB4531_REG_CC_STATUS                    0x1Au
#define STUSB4531_REG_PD_STATUS                    0x1Bu
#define STUSB4531_REG_HW_FAULT_TRANS               0x1Cu /* RC */
#define STUSB4531_REG_HW_FAULT_STATUS              0x1Du
#define STUSB4531_REG_GPIO_STATUS                  0x1Eu
#define STUSB4531_REG_NVM_STATUS                   0x1Fu
#define STUSB4531_REG_TYPEC_FSM                    0x20u
#define STUSB4531_REG_PE_FSM                       0x21u
#define STUSB4531_REG_CONNECTION_TRANS             0x27u /* RC */
#define STUSB4531_REG_CONNECTION_MASK              0x28u

/* PD policy/control */
#define STUSB4531_REG_COMMAND                      0x31u
#define STUSB4531_REG_APPLI_CTRL                   0x3Eu

/* PD configuration/status (runtime register bank; values are loaded from NVM at power-up) */
#define STUSB4531_REG_DEVICE_PDP                   0x51u
#define STUSB4531_REG_NUM_PDO                      0x52u
#define STUSB4531_REG_SNK_PDO_PARAMS               0x53u
#define STUSB4531_REG_SNK_PDO_CAPABILITIES         0x54u /* 16-bit LE */
#define STUSB4531_REG_ALGO                         0x56u
#define STUSB4531_REG_SNK_APDO_FILL_1              0x57u
#define STUSB4531_REG_SNK_APDO_FILL_2              0x58u
#define STUSB4531_REG_SNK_APDO_FILL_3              0x59u
#define STUSB4531_REG_REQUEST_SRC_PDP              0x5Cu
#define STUSB4531_REG_RX_HEADER                    0x62u /* 16-bit LE */
#define STUSB4531_REG_PRT_TX_CTRL                  0x80u
#define STUSB4531_REG_TX_BYTE_CNT                  0x81u
#define STUSB4531_REG_TX_HEADER                    0x82u /* 16-bit LE */
#define STUSB4531_REG_DPM_SRC_PDO1                0xA0u
#define STUSB4531_REG_DPM_RDO                     0xBCu
#define STUSB4531_REG_DPM_ALGO_RESULT             0xC0u
#define STUSB4531_REG_DPM_SRC_PDO_NEGOTIATED      0xC4u

/* ALERT_STATUS */
#define STUSB4531_ALERT_CONNECTION                 (1u << 4)
#define STUSB4531_ALERT_HW_FAULT                   (1u << 3)
#define STUSB4531_ALERT_PD                         (1u << 2)
#define STUSB4531_ALERT_PRL                        (1u << 1)
#define STUSB4531_ALERT_MONITORING                 (1u << 0)

/* ALERT_STATUS_MASK -- bit=1 means masked. There is no HW-fault mask bit. */
#define STUSB4531_ALERT_MASK_CONNECTION            (1u << 4)
#define STUSB4531_ALERT_MASK_PD                    (1u << 2)
#define STUSB4531_ALERT_MASK_PRL                   (1u << 1)
#define STUSB4531_ALERT_MASK_MONITORING            (1u << 0)
#define STUSB4531_ALERT_MASK_FUNCTIONAL            (STUSB4531_ALERT_MASK_CONNECTION | \
                                                     STUSB4531_ALERT_MASK_PD | \
                                                     STUSB4531_ALERT_MASK_PRL | \
                                                     STUSB4531_ALERT_MASK_MONITORING)

/* CONNECTION_TRANS / CONNECTION_MASK */
#define STUSB4531_CONNECTION_NVM_DOWNLOADED        (1u << 2)
#define STUSB4531_CONNECTION_CC_STATUS             (1u << 1)
#define STUSB4531_CONNECTION_ATTACH_STATUS         (1u << 0)
#define STUSB4531_CONNECTION_EVENT_MASK            0x07u

/* PRL_TRANS / PRL_STATUS_MASK */
#define STUSB4531_PRL_TX_ERR                       (1u << 7)
#define STUSB4531_PRL_TX_DISCARD                   (1u << 6)
#define STUSB4531_PRL_MSG_SENT                     (1u << 3)
#define STUSB4531_PRL_MSG_RECEIVED                 (1u << 2)
#define STUSB4531_PRL_HR_DONE                      (1u << 1)
#define STUSB4531_PRL_HR_RECEIVED                  (1u << 0)
#define STUSB4531_PRL_EVENT_MASK                   (STUSB4531_PRL_TX_ERR | \
                                                     STUSB4531_PRL_TX_DISCARD | \
                                                     STUSB4531_PRL_MSG_SENT | \
                                                     STUSB4531_PRL_MSG_RECEIVED | \
                                                     STUSB4531_PRL_HR_DONE | \
                                                     STUSB4531_PRL_HR_RECEIVED)

/* PD_STATUS_EVENT / PD_STATUS_EVENT_MASK */
#define STUSB4531_PD_TX_BUFFER_READY               (1u << 7)
#define STUSB4531_PD_AMS_STOPPED                   (1u << 2)
#define STUSB4531_PD_TRANSITION_END                (1u << 1)
#define STUSB4531_PD_TRANSITION_WINDOW             (1u << 0)
#define STUSB4531_PD_EVENT_MASK                    (STUSB4531_PD_TX_BUFFER_READY | \
                                                     STUSB4531_PD_AMS_STOPPED | \
                                                     STUSB4531_PD_TRANSITION_END | \
                                                     STUSB4531_PD_TRANSITION_WINDOW)

/* MONITORING_TRANS / MONITORING_MASK / MONITORING_STATUS */
#define STUSB4531_MON_VBUS_HIGH                    (1u << 4)
#define STUSB4531_MON_VBUS_LOW                     (1u << 3)
#define STUSB4531_MON_VBUS_VALID                   (1u << 1)
#define STUSB4531_MON_VBUS_VSAFE0V                 (1u << 0)
#define STUSB4531_MON_EVENT_MASK                   (STUSB4531_MON_VBUS_HIGH | \
                                                     STUSB4531_MON_VBUS_LOW | \
                                                     STUSB4531_MON_VBUS_VALID | \
                                                     STUSB4531_MON_VBUS_VSAFE0V)

/* HW_FAULT_TRANS -- non-maskable alert source */
#define STUSB4531_HW_TRANS_I2C_WATCHDOG            (1u << 7)
#define STUSB4531_HW_TRANS_CC_OVP                  (1u << 6)
#define STUSB4531_HW_TRANS_TH_WARN                 (1u << 1)
#define STUSB4531_HW_TRANS_TH_SHUTDOWN             (1u << 0)

#define STUSB4531_VBUS_STATUS_EN_SNK               (1u << 1)

#define STUSB4531_CC_STATUS_ORIENTATION            (1u << 7)
#define STUSB4531_CC_STATUS_ATTACHED               (1u << 6)
#define STUSB4531_CC_STATUS_CC2_MASK               (0x3u << 2)
#define STUSB4531_CC_STATUS_CC2_SHIFT              2u
#define STUSB4531_CC_STATUS_CC1_MASK               0x3u

#define STUSB4531_HW_FAULT_TH_WARN                 (1u << 1)
#define STUSB4531_HW_FAULT_TH_SHUTDOWN             (1u << 0)

#define STUSB4531_GPIO_POWER_OK_MASK               0x3u
#define STUSB4531_NVM_STATUS_LOADED                (1u << 7)
#define STUSB4531_TYPEC_STATE_MASK                 0x0Fu

#define STUSB4531_NUM_SRC_PDO_MASK                 (0x7u << 4)
#define STUSB4531_NUM_SRC_PDO_SHIFT                4u
#define STUSB4531_NUM_SNK_FIX_PDO_MASK             0x03u

/* APPLI_CTRL */
#define STUSB4531_APPLI_DRS_AUTO_ACCEPT            (1u << 7)
#define STUSB4531_APPLI_PDO_0MA_MISMATCH           (1u << 5)
#define STUSB4531_APPLI_MISMATCH_5V                (1u << 4)
#define STUSB4531_APPLI_MISMATCH_PD                (1u << 3)
#define STUSB4531_APPLI_OPERATING_CURRENT_SEL      (1u << 1)
#define STUSB4531_APPLI_ABOVE_5V                   (1u << 0)
#define STUSB4531_APPLI_SINK_CONFIG_MASK           (STUSB4531_APPLI_MISMATCH_5V | \
                                                     STUSB4531_APPLI_MISMATCH_PD | \
                                                     STUSB4531_APPLI_OPERATING_CURRENT_SEL | \
                                                     STUSB4531_APPLI_ABOVE_5V)

/* SNK_PDO_PARAMS */
#define STUSB4531_SNK_VSAFE_5V_CURRENT_MASK        (0x3u << 6)
#define STUSB4531_SNK_PDO3_VSEL_MASK               (0x3u << 4)
#define STUSB4531_SNK_PDO2_VSEL_MASK               (0x3u << 2)
#define STUSB4531_SNK_PDO3_CURRENT_5A              (1u << 1)
#define STUSB4531_SNK_PDO2_CURRENT_5A              (1u << 0)
#define STUSB4531_SNK_PDO2_VSEL_VARIABLE           (0u << 2)

/* SNK_PDO_CAPABILITIES (16-bit) */
#define STUSB4531_SNK_CAP_VSEL_HIGH_SHIFT          8u
#define STUSB4531_SNK_CAP_VSEL_LOW_SHIFT           6u
#define STUSB4531_SNK_CAP_EPR_CAPABLE              (UINT16_C(1) << 5)
#define STUSB4531_SNK_CAP_DRD_CAPABLE              (UINT16_C(1) << 4)
#define STUSB4531_SNK_CAP_USB_COMM_CAPABLE         (UINT16_C(1) << 2)
#define STUSB4531_SNK_CAP_UNCONSTRAINED_POWER      (UINT16_C(1) << 1)
#define STUSB4531_SNK_CAP_HIGHER_CAPABILITY        (UINT16_C(1) << 0)

/* ALGO */
#define STUSB4531_ALGO_SINK_FEATURE_SHIFT          6u
#define STUSB4531_ALGO_SINK_FEATURE_MASK           (0x3u << 6)
#define STUSB4531_ALGO_FIX_PDOS                    (0x0u << 6)
#define STUSB4531_ALGO_FIX_VAR_PDOS                (0x1u << 6)
#define STUSB4531_ALGO_FIX_PPS_PDOS                (0x2u << 6)
#define STUSB4531_ALGO_FIX_VAR_PPS_PDOS            (0x3u << 6)
#define STUSB4531_ALGO_PPS_PRIORITY                (1u << 4)
#define STUSB4531_ALGO_PPS_VOLTAGE_SEL_SHIFT      2u
#define STUSB4531_ALGO_PPS_VOLTAGE_SEL_MASK       (0x3u << 2)
#define STUSB4531_ALGO_PPS_VOLTAGE_MIN             (0x0u << 2)
#define STUSB4531_ALGO_PPS_VOLTAGE_MID             (0x1u << 2)
#define STUSB4531_ALGO_PPS_VOLTAGE_MAX             (0x2u << 2)
#define STUSB4531_ALGO_PPS_VOLTAGE_VSEL            (0x3u << 2)

/* COMMAND */
#define STUSB4531_COMMAND_TX_SEND_MSG              0x01u
#define STUSB4531_COMMAND_IGNORE_RX_MSG            0x02u
#define STUSB4531_COMMAND_BYPASS_AMS               0x09u

/* PD_STATUS */
#define STUSB4531_PD_STATUS_DATA_ROLE              (1u << 0)

/* PD message header fields used for Get_Source_Cap. */
#define STUSB4531_PD_HEADER_SPEC_REV_MASK          (0x3u << 6)
#define STUSB4531_PD_HEADER_DATA_ROLE              (1u << 5)
#define STUSB4531_PD_CTRL_GET_SOURCE_CAP           0x07u

/* MONITORING_STATUS */
#define STUSB4531_MON_STATUS_VBUS_HIGH             (1u << 4)
#define STUSB4531_MON_STATUS_VBUS_LOW              (1u << 3)
#define STUSB4531_MON_STATUS_VBUS_VALID             (1u << 1)
#define STUSB4531_MON_STATUS_VBUS_VSAFE0V           (1u << 0)

#define STUSB4531_PDO_TYPE_MASK                    (0x3u << 30)
#define STUSB4531_PDO_TYPE_SHIFT                   30u
#define STUSB4531_APDO_TYPE_MASK                   (0x3u << 28)
#define STUSB4531_APDO_TYPE_SHIFT                  28u

#define STUSB4531_RDO_OBJECT_POSITION_MASK         (0x7u << 28)
#define STUSB4531_RDO_OBJECT_POSITION_SHIFT        28u
#define STUSB4531_RDO_CAPABILITY_MISMATCH           (UINT32_C(1) << 26)
