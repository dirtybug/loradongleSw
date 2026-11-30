#ifndef SX126X_H
#define SX126X_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Semtech SX126x (SX1268 433 MHz / SX1262 868 MHz) LoRa SPI protocol */

typedef enum {
    SX126X_433 = 0,
    SX126X_868 = 1,
    SX126X_COUNT = 2
} sx126x_id_t;

typedef enum {
    SX126X_OK = 0,
    SX126X_INVALID,
    SX126X_NOT_READY,
    SX126X_TIMEOUT,
    SX126X_HW_ERROR,
    SX126X_BUSY
} sx126x_status_t;

typedef enum {
    SX126X_RF_OFF = 0,
    SX126X_RF_RX,
    SX126X_RF_TX
} sx126x_rf_mode_t;

typedef enum {
    SX126X_MODE_OFF = 0,
    SX126X_MODE_STBY,
    SX126X_MODE_RX,
    SX126X_MODE_TX
} sx126x_mode_t;

typedef enum {
    SX126X_MESH_OFF = 0,
    SX126X_MESH_433,
    SX126X_MESH_868,
    SX126X_MESH_DUAL
} sx126x_mesh_route_t;

typedef enum {
    SX126X_DATA_OFF = 0,
    SX126X_DATA_SOCKET,
    SX126X_DATA_AT
} sx126x_data_mode_t;

typedef struct {
    uint8_t mode;
    uint8_t command;
} sx126x_chip_status_t;

typedef struct {
    uint32_t freq_hz;
    uint16_t bw_khz;
    uint16_t preamble_len;
    uint16_t sync_word;
    uint8_t sf;
    uint8_t cr;
    int8_t tx_power_dbm;
    bool crc_on;
    bool iq_invert;
} sx126x_lora_cfg_t;

typedef struct {
    bool powered;
    sx126x_mode_t mode;
    sx126x_lora_cfg_t cfg;
    int16_t last_rssi_dbm;
    int8_t last_snr_db;
    uint32_t tx_count;
    uint32_t rx_count;
    uint32_t crc_err_count;
    uint16_t last_irq;
} sx126x_state_t;

#define SX126X_MAX_PAYLOAD     128U
#define SX126X_CMD_MAX_PAYLOAD 40U

typedef enum {
    SX126X_OP_NONE = 0,
    SX126X_OP_PWR,
    SX126X_OP_RST,
    SX126X_OP_MODE,
    SX126X_OP_DATA,
    SX126X_OP_FREQ,
    SX126X_OP_CFG,
    SX126X_OP_PKT,
    SX126X_OP_SYNC,
    SX126X_OP_TXP,
    SX126X_OP_SEND,
    SX126X_OP_STAT,
    SX126X_OP_REG,
    SX126X_OP_COUNT
} sx126x_cmd_op_t;

typedef struct {
    uint8_t sf;
    uint8_t cr;
    uint16_t bw_khz;
} sx126x_cmd_cfg_t;

typedef struct {
    uint16_t preamble_len;
    bool crc_on;
    bool iq_invert;
} sx126x_cmd_pkt_t;

typedef struct {
    uint16_t addr;
    uint8_t val;
} sx126x_cmd_reg_t;

typedef struct {
    uint8_t length;
    uint8_t data[SX126X_CMD_MAX_PAYLOAD];
} sx126x_cmd_send_t;

typedef union {
    bool enable;
    bool set_rx;
    sx126x_data_mode_t data_mode;
    uint32_t freq_hz;
    uint16_t sync_word;
    int8_t tx_power_dbm;
    sx126x_cmd_cfg_t cfg;
    sx126x_cmd_pkt_t pkt;
    sx126x_cmd_reg_t reg;
    sx126x_cmd_send_t send;
} sx126x_cmd_data_t;

typedef struct {
    sx126x_cmd_op_t op;
    uint8_t argc;
    bool notify_reply;
    sx126x_cmd_data_t arg;
} sx126x_cmd_t;

typedef union {
    sx126x_cmd_reg_t reg;
    sx126x_state_t state;
} sx126x_reply_data_t;

typedef struct {
    sx126x_id_t radio;
    sx126x_cmd_op_t op;
    uint8_t argc;
    bool ok;
    sx126x_data_mode_t data_mode;
    sx126x_reply_data_t data;
} sx126x_reply_t;

typedef struct {
    uint8_t length;
    int16_t rssi_dbm;
    int8_t snr_db;
    uint8_t data[SX126X_MAX_PAYLOAD];
} sx126x_packet_t;

typedef struct {
    sx126x_status_t (*transfer)(sx126x_id_t radio, const uint8_t *tx, uint8_t *rx,
                             uint16_t length, uint32_t timeout);
    sx126x_status_t (*set_power)(sx126x_id_t radio, bool enable);
    sx126x_status_t (*set_rf_switch)(sx126x_id_t radio, sx126x_rf_mode_t mode);
    bool (*is_usb_suspended)(void);
} sx126x_transport_t;

/* SX126x IRQ bit definitions */
#define SX126X_IRQ_TX_DONE           0x0001U
#define SX126X_IRQ_RX_DONE           0x0002U
#define SX126X_IRQ_CRC_ERR           0x0040U
#define SX126X_IRQ_TIMEOUT           0x0200U
#define SX126X_IRQ_ALL_MASK          (SX126X_IRQ_TX_DONE | SX126X_IRQ_RX_DONE | \
                                      SX126X_IRQ_CRC_ERR | SX126X_IRQ_TIMEOUT)

/* SX126x opcodes & register addresses */
#define SX126X_CMD_SET_STANDBY       0x80U
#define SX126X_CMD_SET_RX            0x82U
#define SX126X_CMD_SET_TX            0x83U
#define SX126X_CMD_SET_SLEEP         0x84U
#define SX126X_CMD_SET_RF_FREQUENCY  0x86U
#define SX126X_CMD_CALIBRATE         0x89U
#define SX126X_CMD_SET_PACKET_TYPE   0x8AU
#define SX126X_CMD_SET_MOD_PARAMS    0x8BU
#define SX126X_CMD_SET_PKT_PARAMS    0x8CU
#define SX126X_CMD_SET_TX_PARAMS     0x8EU
#define SX126X_CMD_SET_BUF_BASE_ADDR 0x8FU
#define SX126X_CMD_SET_RX_DUTY_CYCLE 0x94U
#define SX126X_CMD_SET_PA_CONFIG     0x95U
#define SX126X_CMD_SET_REGULATOR     0x96U
#define SX126X_CMD_SET_DIO3_TCXO     0x97U
#define SX126X_CMD_CALIBRATE_IMAGE   0x98U
#define SX126X_CMD_SET_DIO_IRQ       0x08U
#define SX126X_CMD_CLEAR_IRQ         0x02U
#define SX126X_CMD_WRITE_REGISTER    0x0DU
#define SX126X_CMD_WRITE_BUFFER      0x0EU
#define SX126X_CMD_GET_IRQ_STATUS    0x12U
#define SX126X_CMD_GET_RX_BUF_STATUS 0x13U
#define SX126X_CMD_GET_PKT_STATUS    0x14U
#define SX126X_CMD_READ_REGISTER     0x1DU
#define SX126X_CMD_READ_BUFFER       0x1EU
#define SX126X_CMD_GET_STATUS        0xC0U
#define SX126X_REG_SYNC_WORD_MSB     0x0740U

void Sx126x_BindRadio(sx126x_id_t radio, const sx126x_transport_t *transport);
void Sx126x_ResetState(void);

sx126x_status_t Sx126x_SetPower(sx126x_id_t radio, bool enable);
sx126x_status_t Sx126x_WriteCommand(sx126x_id_t radio, uint8_t opcode,
                                 const uint8_t *parameters, uint8_t length);
sx126x_status_t Sx126x_ReadCommand(sx126x_id_t radio, uint8_t opcode,
                                uint8_t *response, uint8_t length);
sx126x_status_t Sx126x_GetStatus(sx126x_id_t radio, sx126x_chip_status_t *status);
sx126x_status_t Sx126x_ReadRegisters(sx126x_id_t radio, uint16_t address,
                                  uint8_t *data, uint8_t length);
sx126x_status_t Sx126x_WriteRegisters(sx126x_id_t radio, uint16_t address,
                                   const uint8_t *data, uint8_t length);
sx126x_status_t Sx126x_ReadFifo(sx126x_id_t radio, uint8_t offset,
                             uint8_t *data, uint8_t length);
sx126x_status_t Sx126x_WriteFifo(sx126x_id_t radio, uint8_t offset,
                              const uint8_t *data, uint8_t length);
sx126x_status_t Sx126x_GetIrqStatus(sx126x_id_t radio, uint16_t *flags);
sx126x_status_t Sx126x_ClearIrqStatus(sx126x_id_t radio, uint16_t flags);

sx126x_status_t Sx126x_Configure(sx126x_id_t radio);
sx126x_status_t Sx126x_SetFrequency(sx126x_id_t radio, uint32_t freq_hz);
sx126x_status_t Sx126x_SetModulation(sx126x_id_t radio, uint8_t sf,
                                  uint16_t bw_khz, uint8_t cr);
sx126x_status_t Sx126x_SetPacketConfig(sx126x_id_t radio, uint16_t preamble_len,
                                    bool crc_on, bool iq_invert);
sx126x_status_t Sx126x_SetSyncWord(sx126x_id_t radio, uint16_t sync_word);
sx126x_status_t Sx126x_SetTxPower(sx126x_id_t radio, int8_t power_dbm);
sx126x_status_t Sx126x_SetStandby(sx126x_id_t radio);
sx126x_status_t Sx126x_StartRx(sx126x_id_t radio);
sx126x_status_t Sx126x_StartTx(sx126x_id_t radio, const uint8_t *data, uint8_t length);
sx126x_status_t Sx126x_ProcessIrq(sx126x_id_t radio, sx126x_packet_t *rx_out, bool *rx_ready);

void Sx126x_GetState(sx126x_id_t radio, sx126x_state_t *out);
void Sx126x_SetCoex(bool enable);
bool Sx126x_GetCoex(void);
void Sx126x_SetMeshRoute(sx126x_mesh_route_t route);
sx126x_mesh_route_t Sx126x_GetMeshRoute(void);
sx126x_status_t Sx126x_SetDataMode(sx126x_id_t radio, sx126x_data_mode_t mode);
sx126x_data_mode_t Sx126x_GetDataMode(sx126x_id_t radio);
void Sx126x_ExecCmd(sx126x_id_t radio, const sx126x_cmd_t *cmd, sx126x_reply_t *reply);
void Sx126x_BuildSendCmd(sx126x_cmd_t *cmd, const uint8_t *data, uint16_t length);

#endif
