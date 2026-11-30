#include "Sx126x.h"
#include "AppAssert.h"
#include <string.h>

/* ============================================================================
 * Defines & local types
 * ========================================================================== */

#define SX126X_MAX_FRAME_SIZE        (4U + 255U)
#define SX126X_COMMAND_TIMEOUT       100U
#define SX126X_TX_BASE_ADDR          0x00U
#define SX126X_RX_BASE_ADDR          0x80U

typedef struct {
    const sx126x_transport_t *transport[SX126X_COUNT];
    uint8_t tx_buf[SX126X_COUNT][SX126X_MAX_FRAME_SIZE];
    uint8_t rx_buf[SX126X_COUNT][SX126X_MAX_FRAME_SIZE];
    bool coex_enabled;
    bool peer_paused_for_tx[SX126X_COUNT];
    sx126x_mesh_route_t mesh_route;
    sx126x_data_mode_t data_mode[SX126X_COUNT];
    sx126x_state_t states[SX126X_COUNT];
} sx126x_ctx_t;

/* ============================================================================
 * Static variables
 * ========================================================================== */

static sx126x_ctx_t s_sx;

/* ============================================================================
 * Static function declarations
 * ========================================================================== */

static bool Sx126x_Valid(sx126x_id_t radio);
static sx126x_id_t Sx126x_Peer(sx126x_id_t radio);
static sx126x_status_t Sx126x_Exchange(sx126x_id_t radio, const uint8_t *header,
                                uint8_t header_size, const uint8_t *write_data,
                                uint8_t *read_data, uint8_t size);
static uint8_t Sx126x_BwToReg(uint16_t bw_khz, bool *valid);
static sx126x_status_t Sx126x_ApplyFrequency(sx126x_id_t radio, uint32_t freq_hz);
static sx126x_status_t Sx126x_ApplyModulation(sx126x_id_t radio, uint8_t sf, uint16_t bw_khz, uint8_t cr);
static sx126x_status_t Sx126x_ApplyPacketParams(sx126x_id_t radio, uint8_t payload_len);
static sx126x_status_t Sx126x_ApplySyncWord(sx126x_id_t radio, uint16_t sync_word);
static sx126x_status_t Sx126x_ApplyTxPower(sx126x_id_t radio, int8_t power_dbm);
static sx126x_status_t Sx126x_StartRxDirect(sx126x_id_t radio);

/* ============================================================================
 * Static functions
 * ========================================================================== */

static bool Sx126x_Valid(sx126x_id_t radio)
{
    return (radio == SX126X_433) || (radio == SX126X_868);
}

static sx126x_id_t Sx126x_Peer(sx126x_id_t radio)
{
    if (radio == SX126X_433) {
        return SX126X_868;
    }
    return SX126X_433;
}

static sx126x_status_t Sx126x_Exchange(sx126x_id_t radio, const uint8_t *header,
                                uint8_t header_size, const uint8_t *write_data,
                                uint8_t *read_data, uint8_t size)
{
    APP_ASSERT(Sx126x_Valid(radio));
    const sx126x_transport_t *tr = s_sx.transport[radio];
    APP_ASSERT((tr != NULL) && (tr->transfer != NULL));

    uint32_t idx = (uint32_t)radio;
    uint8_t *tx = s_sx.tx_buf[idx];
    uint8_t *rx = s_sx.rx_buf[idx];
    uint16_t total = (uint16_t)header_size + (uint16_t)size;
    (void)memcpy(tx, header, header_size);
    if (write_data != NULL) {
        (void)memcpy(&tx[header_size], write_data, size);
    } else if (size != 0U) {
        (void)memset(&tx[header_size], 0, size);
    } else {
        /* Header-only command. */
    }

    sx126x_status_t result = tr->transfer(radio, tx, rx, total, SX126X_COMMAND_TIMEOUT);
    if ((result == SX126X_OK) && (read_data != NULL) && (size != 0U)) {
        (void)memcpy(read_data, &rx[header_size], size);
    }
    return result;
}

static uint8_t Sx126x_BwToReg(uint16_t bw_khz, bool *valid)
{
    static const uint16_t table[4] = { 62U, 125U, 250U, 500U };
    for (uint8_t i = 0U; i < 4U; ++i) {
        if (bw_khz == table[i]) {
            *valid = true;
            return (uint8_t)(0x03U + i);
        }
    }
    *valid = false;
    return 0x04U;
}

static sx126x_status_t Sx126x_ApplyFrequency(sx126x_id_t radio, uint32_t freq_hz)
{
    uint32_t q = freq_hz / 15625U;
    uint32_t r = freq_hz % 15625U;
    uint32_t reg = (q << 14U) + ((r << 14U) / 15625U);
    const uint8_t args[4] = {
        (uint8_t)((reg >> 24U) & 0xFFU),
        (uint8_t)((reg >> 16U) & 0xFFU),
        (uint8_t)((reg >> 8U) & 0xFFU),
        (uint8_t)(reg & 0xFFU)
    };
    return Sx126x_WriteCommand(radio, SX126X_CMD_SET_RF_FREQUENCY, args, (uint8_t)sizeof(args));
}

static sx126x_status_t Sx126x_ApplyModulation(sx126x_id_t radio, uint8_t sf,
                                        uint16_t bw_khz, uint8_t cr)
{
    bool bw_ok = false;
    uint8_t bw_reg = Sx126x_BwToReg(bw_khz, &bw_ok);
    if ((!bw_ok) || (sf < 5U) || (sf > 12U) || (cr < 5U) || (cr > 8U)) {
        return SX126X_INVALID;
    }
    uint8_t cr_reg = (uint8_t)(cr - 4U);
    uint8_t ldro = 0U;
    if (((sf >= 10U) && (bw_khz == 62U)) ||
        ((sf >= 11U) && (bw_khz == 125U)) ||
        ((sf == 12U) && (bw_khz == 250U))) {
        ldro = 1U;
    }
    const uint8_t args[4] = { sf, bw_reg, cr_reg, ldro };
    return Sx126x_WriteCommand(radio, SX126X_CMD_SET_MOD_PARAMS, args, (uint8_t)sizeof(args));
}

static sx126x_status_t Sx126x_ApplyPacketParams(sx126x_id_t radio, uint8_t payload_len)
{
    const sx126x_lora_cfg_t *cfg = &s_sx.states[radio].cfg;
    uint8_t crc_byte = 0x00U;
    if (cfg->crc_on) {
        crc_byte = 0x01U;
    }
    uint8_t iq_byte = 0x00U;
    if (cfg->iq_invert) {
        iq_byte = 0x01U;
    }
    const uint8_t args[6] = {
        (uint8_t)(cfg->preamble_len >> 8U),
        (uint8_t)(cfg->preamble_len & 0xFFU),
        0x00U,
        payload_len,
        crc_byte,
        iq_byte
    };
    return Sx126x_WriteCommand(radio, SX126X_CMD_SET_PKT_PARAMS, args, (uint8_t)sizeof(args));
}

static sx126x_status_t Sx126x_ApplySyncWord(sx126x_id_t radio, uint16_t sync_word)
{
    const uint8_t sw[2] = {
        (uint8_t)(sync_word >> 8U),
        (uint8_t)(sync_word & 0xFFU)
    };
    return Sx126x_WriteRegisters(radio, SX126X_REG_SYNC_WORD_MSB, sw, 2U);
}

static sx126x_status_t Sx126x_ApplyTxPower(sx126x_id_t radio, int8_t power_dbm)
{
    if ((power_dbm < -9) || (power_dbm > 22)) {
        return SX126X_INVALID;
    }
    const uint8_t pa_args[4] = { 0x04U, 0x07U, 0x00U, 0x01U };
    sx126x_status_t st = Sx126x_WriteCommand(radio, SX126X_CMD_SET_PA_CONFIG, pa_args,
                                          (uint8_t)sizeof(pa_args));
    if (st != SX126X_OK) {
        return st;
    }
    const uint8_t tx_args[2] = { (uint8_t)power_dbm, 0x04U };
    return Sx126x_WriteCommand(radio, SX126X_CMD_SET_TX_PARAMS, tx_args, (uint8_t)sizeof(tx_args));
}

static sx126x_status_t Sx126x_StartRxDirect(sx126x_id_t radio)
{
    const sx126x_transport_t *tr = s_sx.transport[radio];
    sx126x_status_t st = Sx126x_ApplyPacketParams(radio, SX126X_MAX_PAYLOAD);
    if (st == SX126X_OK) {
        st = Sx126x_ClearIrqStatus(radio, SX126X_IRQ_ALL_MASK);
    }
    if ((st == SX126X_OK) && (tr->set_rf_switch != NULL)) {
        st = tr->set_rf_switch(radio, SX126X_RF_RX);
    }
    if (st == SX126X_OK) {
        const uint8_t rx_cont[3] = { 0xFFU, 0xFFU, 0xFFU };
        st = Sx126x_WriteCommand(radio, SX126X_CMD_SET_RX, rx_cont, 3U);
    }
    if (st == SX126X_OK) {
        s_sx.states[radio].mode = SX126X_MODE_RX;
    }
    return st;
}

/* ============================================================================
 * Extern functions
 * ========================================================================== */

void Sx126x_BindRadio(sx126x_id_t radio, const sx126x_transport_t *transport)
{
    APP_ASSERT(Sx126x_Valid(radio));
    s_sx.transport[radio] = transport;
    if (s_sx.states[SX126X_433].cfg.freq_hz == 0U) {
        Sx126x_ResetState();
    }
}

void Sx126x_ResetState(void)
{
    s_sx.coex_enabled = true;
    s_sx.mesh_route = SX126X_MESH_433;
    (void)memset(s_sx.peer_paused_for_tx, 0, sizeof(s_sx.peer_paused_for_tx));
    (void)memset(s_sx.data_mode, 0, sizeof(s_sx.data_mode));
    (void)memset(s_sx.states, 0, sizeof(s_sx.states));
    s_sx.states[SX126X_433].cfg.freq_hz = 433125000U;
    s_sx.states[SX126X_868].cfg.freq_hz = 868100000U;
    for (uint32_t i = 0U; i < (uint32_t)SX126X_COUNT; ++i) {
        s_sx.states[i].cfg.bw_khz = 125U;
        s_sx.states[i].cfg.preamble_len = 8U;
        s_sx.states[i].cfg.sync_word = 0x1424U;
        s_sx.states[i].cfg.sf = 7U;
        s_sx.states[i].cfg.cr = 5U;
        s_sx.states[i].cfg.tx_power_dbm = 14;
        s_sx.states[i].cfg.crc_on = true;
    }
}

sx126x_status_t Sx126x_WriteCommand(sx126x_id_t radio, uint8_t opcode,
                                 const uint8_t *parameters, uint8_t length)
{
    if (((parameters == NULL) && (length != 0U)) ||
        (opcode == SX126X_CMD_SET_SLEEP) || (opcode == SX126X_CMD_SET_RX_DUTY_CYCLE)) {
        return SX126X_INVALID;
    }
    return Sx126x_Exchange(radio, &opcode, 1U, parameters, NULL, length);
}

sx126x_status_t Sx126x_ReadCommand(sx126x_id_t radio, uint8_t opcode,
                                uint8_t *response, uint8_t length)
{
    if ((response == NULL) || (length == 0U) || (opcode == SX126X_CMD_GET_STATUS) ||
        (opcode == SX126X_CMD_SET_SLEEP) || (opcode == SX126X_CMD_SET_RX_DUTY_CYCLE)) {
        return SX126X_INVALID;
    }
    const uint8_t header[2] = { opcode, 0U };
    return Sx126x_Exchange(radio, header, (uint8_t)sizeof(header), NULL, response, length);
}

sx126x_status_t Sx126x_GetStatus(sx126x_id_t radio, sx126x_chip_status_t *status)
{
    APP_ASSERT(status != NULL);
    const uint8_t opcode = SX126X_CMD_GET_STATUS;
    uint8_t raw = 0U;
    sx126x_status_t result = Sx126x_Exchange(radio, &opcode, 1U, NULL, &raw, 1U);
    if (result == SX126X_OK) {
        if ((raw == 0U) || (raw == 0xFFU)) {
            return SX126X_HW_ERROR;
        }
        status->mode = (uint8_t)((raw >> 4U) & 7U);
        status->command = (uint8_t)((raw >> 1U) & 7U);
    }
    return result;
}

sx126x_status_t Sx126x_ReadRegisters(sx126x_id_t radio, uint16_t address,
                                  uint8_t *data, uint8_t length)
{
    APP_ASSERT((data != NULL) && (length > 0U) && (((uint32_t)address + (uint32_t)length) <= 65536U));
    const uint8_t header[4] = {
        SX126X_CMD_READ_REGISTER, (uint8_t)(address >> 8U), (uint8_t)(address & 0xFFU), 0U
    };
    return Sx126x_Exchange(radio, header, (uint8_t)sizeof(header), NULL, data, length);
}

sx126x_status_t Sx126x_WriteRegisters(sx126x_id_t radio, uint16_t address,
                                   const uint8_t *data, uint8_t length)
{
    APP_ASSERT((data != NULL) && (length > 0U) && (((uint32_t)address + (uint32_t)length) <= 65536U));
    const uint8_t header[3] = {
        SX126X_CMD_WRITE_REGISTER, (uint8_t)(address >> 8U), (uint8_t)(address & 0xFFU)
    };
    return Sx126x_Exchange(radio, header, (uint8_t)sizeof(header), data, NULL, length);
}

sx126x_status_t Sx126x_ReadFifo(sx126x_id_t radio, uint8_t offset,
                             uint8_t *data, uint8_t length)
{
    APP_ASSERT((data != NULL) && (length > 0U));
    const uint8_t header[3] = { SX126X_CMD_READ_BUFFER, offset, 0U };
    return Sx126x_Exchange(radio, header, (uint8_t)sizeof(header), NULL, data, length);
}

sx126x_status_t Sx126x_WriteFifo(sx126x_id_t radio, uint8_t offset,
                              const uint8_t *data, uint8_t length)
{
    APP_ASSERT((data != NULL) && (length > 0U));
    const uint8_t header[2] = { SX126X_CMD_WRITE_BUFFER, offset };
    return Sx126x_Exchange(radio, header, (uint8_t)sizeof(header), data, NULL, length);
}

sx126x_status_t Sx126x_GetIrqStatus(sx126x_id_t radio, uint16_t *flags)
{
    APP_ASSERT(flags != NULL);
    uint8_t response[2] = { 0U, 0U };
    sx126x_status_t result = Sx126x_ReadCommand(radio, SX126X_CMD_GET_IRQ_STATUS, response,
                                             (uint8_t)sizeof(response));
    if (result == SX126X_OK) {
        *flags = (uint16_t)(((uint16_t)response[0] << 8U) | (uint16_t)response[1]);
    }
    return result;
}

sx126x_status_t Sx126x_ClearIrqStatus(sx126x_id_t radio, uint16_t flags)
{
    const uint8_t args[2] = { (uint8_t)(flags >> 8U), (uint8_t)(flags & 0xFFU) };
    return Sx126x_WriteCommand(radio, SX126X_CMD_CLEAR_IRQ, args, (uint8_t)sizeof(args));
}

sx126x_status_t Sx126x_SetPower(sx126x_id_t radio, bool enable)
{
    APP_ASSERT(Sx126x_Valid(radio));
    const sx126x_transport_t *tr = s_sx.transport[radio];
    APP_ASSERT((tr != NULL) && (tr->set_power != NULL));
    sx126x_status_t st = tr->set_power(radio, enable);
    if (st != SX126X_OK) {
        s_sx.states[radio].powered = false;
        s_sx.states[radio].mode = SX126X_MODE_OFF;
        return st;
    }
    if (!enable) {
        s_sx.states[radio].powered = false;
        s_sx.states[radio].mode = SX126X_MODE_OFF;
        s_sx.peer_paused_for_tx[radio] = false;
        s_sx.data_mode[radio] = SX126X_DATA_OFF;
        return SX126X_OK;
    }
    s_sx.states[radio].powered = true;
    s_sx.states[radio].mode = SX126X_MODE_STBY;
    return Sx126x_Configure(radio);
}

sx126x_status_t Sx126x_Configure(sx126x_id_t radio)
{
    bool valid = Sx126x_Valid(radio);
    if (!valid) {
        return SX126X_INVALID;
    }
    const sx126x_transport_t *tr = s_sx.transport[radio];
    if (!s_sx.states[radio].powered || (tr == NULL)) {
        return SX126X_NOT_READY;
    }

    static const uint8_t init_cmds[] = {
        SX126X_CMD_SET_STANDBY,       1U, 0x00U,
        SX126X_CMD_SET_DIO3_TCXO,     4U, 0x02U, 0x00U, 0x01U, 0x40U,
        SX126X_CMD_SET_REGULATOR,     1U, 0x01U,
        SX126X_CMD_CALIBRATE,         1U, 0x7FU,
        SX126X_CMD_SET_PACKET_TYPE,   1U, 0x01U,
        SX126X_CMD_SET_BUF_BASE_ADDR, 2U, SX126X_TX_BASE_ADDR, SX126X_RX_BASE_ADDR,
        SX126X_CMD_SET_DIO_IRQ,       8U,
        (uint8_t)(SX126X_IRQ_ALL_MASK >> 8U), (uint8_t)(SX126X_IRQ_ALL_MASK & 0xFFU),
        (uint8_t)(SX126X_IRQ_ALL_MASK >> 8U), (uint8_t)(SX126X_IRQ_ALL_MASK & 0xFFU),
        0x00U, 0x00U, 0x00U, 0x00U
    };
    static const uint8_t cal_img[2][2] = { { 0x6BU, 0x6FU }, { 0xD7U, 0xDBU } };

    sx126x_status_t st = SX126X_OK;
    if (tr->set_rf_switch != NULL) {
        st = tr->set_rf_switch(radio, SX126X_RF_OFF);
    }
    for (uint32_t pos = 0U; (st == SX126X_OK) && (pos < (uint32_t)sizeof(init_cmds)); ) {
        uint8_t op = init_cmds[pos++];
        uint8_t len = init_cmds[pos++];
        st = Sx126x_WriteCommand(radio, op, &init_cmds[pos], len);
        pos += len;
    }
    if (st == SX126X_OK) {
        st = Sx126x_WriteCommand(radio, SX126X_CMD_CALIBRATE_IMAGE, cal_img[radio], 2U);
    }
    if (st == SX126X_OK) {
        st = Sx126x_ApplyFrequency(radio, s_sx.states[radio].cfg.freq_hz);
    }
    if (st == SX126X_OK) {
        st = Sx126x_ApplyTxPower(radio, s_sx.states[radio].cfg.tx_power_dbm);
    }
    if (st == SX126X_OK) {
        st = Sx126x_ApplyModulation(radio, s_sx.states[radio].cfg.sf,
                                 s_sx.states[radio].cfg.bw_khz,
                                 s_sx.states[radio].cfg.cr);
    }
    if (st == SX126X_OK) {
        st = Sx126x_ApplyPacketParams(radio, SX126X_MAX_PAYLOAD);
    }
    if (st == SX126X_OK) {
        st = Sx126x_ApplySyncWord(radio, s_sx.states[radio].cfg.sync_word);
    }
    if (st == SX126X_OK) {
        st = Sx126x_ClearIrqStatus(radio, 0xFFFFU);
    }
    if (st == SX126X_OK) {
        s_sx.states[radio].mode = SX126X_MODE_STBY;
    }
    return st;
}

sx126x_status_t Sx126x_SetFrequency(sx126x_id_t radio, uint32_t freq_hz)
{
    bool valid = Sx126x_Valid(radio);
    if (!valid) {
        return SX126X_INVALID;
    }
    if ((radio == SX126X_433) && ((freq_hz < 410000000U) || (freq_hz > 493000000U))) {
        return SX126X_INVALID;
    }
    if ((radio == SX126X_868) && ((freq_hz < 850000000U) || (freq_hz > 930000000U))) {
        return SX126X_INVALID;
    }
    if (s_sx.states[radio].powered && (s_sx.states[radio].mode == SX126X_MODE_TX)) {
        return SX126X_BUSY;
    }
    s_sx.states[radio].cfg.freq_hz = freq_hz;
    if (!s_sx.states[radio].powered) {
        return SX126X_OK;
    }
    bool was_rx = (s_sx.states[radio].mode == SX126X_MODE_RX);
    if (was_rx) {
        sx126x_status_t stby = Sx126x_SetStandby(radio);
        if (stby != SX126X_OK) {
            return stby;
        }
    }
    sx126x_status_t st = Sx126x_ApplyFrequency(radio, freq_hz);
    if ((st == SX126X_OK) && was_rx) {
        st = Sx126x_StartRx(radio);
    }
    return st;
}

sx126x_status_t Sx126x_SetModulation(sx126x_id_t radio, uint8_t sf,
                                  uint16_t bw_khz, uint8_t cr)
{
    bool valid = Sx126x_Valid(radio);
    if (!valid) {
        return SX126X_INVALID;
    }
    bool bw_ok = false;
    (void)Sx126x_BwToReg(bw_khz, &bw_ok);
    if ((!bw_ok) || (sf < 5U) || (sf > 12U) || (cr < 5U) || (cr > 8U)) {
        return SX126X_INVALID;
    }
    s_sx.states[radio].cfg.sf = sf;
    s_sx.states[radio].cfg.bw_khz = bw_khz;
    s_sx.states[radio].cfg.cr = cr;
    if (!s_sx.states[radio].powered) {
        return SX126X_OK;
    }
    return Sx126x_ApplyModulation(radio, sf, bw_khz, cr);
}

sx126x_status_t Sx126x_SetPacketConfig(sx126x_id_t radio, uint16_t preamble_len,
                                    bool crc_on, bool iq_invert)
{
    bool valid = Sx126x_Valid(radio);
    if ((!valid) || (preamble_len < 4U)) {
        return SX126X_INVALID;
    }
    s_sx.states[radio].cfg.preamble_len = preamble_len;
    s_sx.states[radio].cfg.crc_on = crc_on;
    s_sx.states[radio].cfg.iq_invert = iq_invert;
    if (!s_sx.states[radio].powered) {
        return SX126X_OK;
    }
    return Sx126x_ApplyPacketParams(radio, SX126X_MAX_PAYLOAD);
}

sx126x_status_t Sx126x_SetSyncWord(sx126x_id_t radio, uint16_t sync_word)
{
    bool valid = Sx126x_Valid(radio);
    if (!valid) {
        return SX126X_INVALID;
    }
    s_sx.states[radio].cfg.sync_word = sync_word;
    if (!s_sx.states[radio].powered) {
        return SX126X_OK;
    }
    return Sx126x_ApplySyncWord(radio, sync_word);
}

sx126x_status_t Sx126x_SetTxPower(sx126x_id_t radio, int8_t power_dbm)
{
    bool valid = Sx126x_Valid(radio);
    if ((!valid) || (power_dbm < -9) || (power_dbm > 22)) {
        return SX126X_INVALID;
    }
    s_sx.states[radio].cfg.tx_power_dbm = power_dbm;
    if (!s_sx.states[radio].powered) {
        return SX126X_OK;
    }
    return Sx126x_ApplyTxPower(radio, power_dbm);
}

sx126x_status_t Sx126x_SetStandby(sx126x_id_t radio)
{
    bool valid = Sx126x_Valid(radio);
    if (!valid) {
        return SX126X_INVALID;
    }
    const sx126x_transport_t *tr = s_sx.transport[radio];
    if (!s_sx.states[radio].powered || (tr == NULL)) {
        return SX126X_NOT_READY;
    }
    const uint8_t stby_rc[1] = { 0x00U };
    sx126x_status_t st = SX126X_OK;
    if (tr->set_rf_switch != NULL) {
        st = tr->set_rf_switch(radio, SX126X_RF_OFF);
    }
    if (st == SX126X_OK) {
        st = Sx126x_WriteCommand(radio, SX126X_CMD_SET_STANDBY, stby_rc, 1U);
    }
    if (st == SX126X_OK) {
        s_sx.states[radio].mode = SX126X_MODE_STBY;
    }
    return st;
}

sx126x_status_t Sx126x_StartRx(sx126x_id_t radio)
{
    bool valid = Sx126x_Valid(radio);
    if (!valid) {
        return SX126X_INVALID;
    }
    if (!s_sx.states[radio].powered || (s_sx.transport[radio] == NULL)) {
        return SX126X_NOT_READY;
    }
    sx126x_id_t peer = Sx126x_Peer(radio);
    if (s_sx.coex_enabled && (s_sx.states[peer].mode == SX126X_MODE_TX)) {
        s_sx.peer_paused_for_tx[peer] = true;
        return SX126X_BUSY;
    }
    return Sx126x_StartRxDirect(radio);
}

sx126x_status_t Sx126x_StartTx(sx126x_id_t radio, const uint8_t *data, uint8_t length)
{
    APP_ASSERT((data != NULL) && Sx126x_Valid(radio) && (length > 0U) && (length <= SX126X_MAX_PAYLOAD));
    const sx126x_transport_t *tr = s_sx.transport[radio];
    if (!s_sx.states[radio].powered || (tr == NULL)) {
        return SX126X_NOT_READY;
    }
    if (tr->is_usb_suspended != NULL) {
        bool suspended = tr->is_usb_suspended();
        if (suspended) {
            return SX126X_NOT_READY;
        }
    }

    sx126x_id_t peer = Sx126x_Peer(radio);
    if (s_sx.coex_enabled && (s_sx.states[peer].mode == SX126X_MODE_TX)) {
        return SX126X_BUSY;
    }
    if (s_sx.coex_enabled && s_sx.states[peer].powered && (s_sx.states[peer].mode == SX126X_MODE_RX)) {
        (void)Sx126x_SetStandby(peer);
        s_sx.peer_paused_for_tx[radio] = true;
    }

    sx126x_status_t st = Sx126x_ApplyPacketParams(radio, length);
    if (st == SX126X_OK) {
        st = Sx126x_WriteFifo(radio, SX126X_TX_BASE_ADDR, data, length);
    }
    if (st == SX126X_OK) {
        st = Sx126x_ClearIrqStatus(radio, SX126X_IRQ_ALL_MASK);
    }
    if ((st == SX126X_OK) && (tr->set_rf_switch != NULL)) {
        st = tr->set_rf_switch(radio, SX126X_RF_TX);
    }
    if (st == SX126X_OK) {
        const uint8_t tx_timeout[3] = { 0x01U, 0xF4U, 0x00U };
        st = Sx126x_WriteCommand(radio, SX126X_CMD_SET_TX, tx_timeout, 3U);
    }
    if (st == SX126X_OK) {
        s_sx.states[radio].mode = SX126X_MODE_TX;
    } else if (s_sx.peer_paused_for_tx[radio]) {
        s_sx.peer_paused_for_tx[radio] = false;
        (void)Sx126x_StartRxDirect(peer);
    } else {
        /* Leave peer unchanged on TX start error. */
    }
    return st;
}

sx126x_status_t Sx126x_ProcessIrq(sx126x_id_t radio, sx126x_packet_t *rx_out, bool *rx_ready)
{
    APP_ASSERT((rx_ready != NULL) && Sx126x_Valid(radio));
    *rx_ready = false;
    const sx126x_transport_t *tr = s_sx.transport[radio];
    if (!s_sx.states[radio].powered || (tr == NULL)) {
        return SX126X_NOT_READY;
    }

    uint16_t flags = 0U;
    sx126x_status_t st = Sx126x_GetIrqStatus(radio, &flags);
    if (st != SX126X_OK) {
        return st;
    }
    s_sx.states[radio].last_irq = flags;
    if (flags == 0U) {
        return SX126X_OK;
    }
    (void)Sx126x_ClearIrqStatus(radio, flags);

    if ((flags & SX126X_IRQ_CRC_ERR) != 0U) {
        s_sx.states[radio].crc_err_count++;
    }

    if (((flags & SX126X_IRQ_RX_DONE) != 0U) && ((flags & SX126X_IRQ_CRC_ERR) == 0U)) {
        uint8_t buf_stat[2] = { 0U, 0U };
        uint8_t pkt_stat[3] = { 0U, 0U, 0U };
        sx126x_status_t rstat = Sx126x_ReadCommand(radio, SX126X_CMD_GET_RX_BUF_STATUS, buf_stat, 2U);
        if (rstat == SX126X_OK) {
            uint8_t len = buf_stat[0];
            uint8_t start_ptr = buf_stat[1];
            if ((len > 0U) && (len <= SX126X_MAX_PAYLOAD) && (rx_out != NULL)) {
                sx126x_status_t fstat = Sx126x_ReadFifo(radio, start_ptr, rx_out->data, len);
                if (fstat == SX126X_OK) {
                    rx_out->length = len;
                    sx126x_status_t pstat = Sx126x_ReadCommand(radio, SX126X_CMD_GET_PKT_STATUS, pkt_stat, 3U);
                    if (pstat == SX126X_OK) {
                        rx_out->rssi_dbm = (int16_t)(-((int16_t)pkt_stat[0] / 2));
                        rx_out->snr_db = (int8_t)((int8_t)pkt_stat[1] / 4);
                        s_sx.states[radio].last_rssi_dbm = rx_out->rssi_dbm;
                        s_sx.states[radio].last_snr_db = rx_out->snr_db;
                    }
                    s_sx.states[radio].rx_count++;
                    *rx_ready = true;
                }
            }
        }
    }

    if ((flags & (SX126X_IRQ_TX_DONE | SX126X_IRQ_TIMEOUT)) != 0U) {
        if ((flags & SX126X_IRQ_TX_DONE) != 0U) {
            s_sx.states[radio].tx_count++;
        }
        if (tr->set_rf_switch != NULL) {
            (void)tr->set_rf_switch(radio, SX126X_RF_OFF);
        }
        s_sx.states[radio].mode = SX126X_MODE_STBY;
        if (s_sx.peer_paused_for_tx[radio]) {
            s_sx.peer_paused_for_tx[radio] = false;
            (void)Sx126x_StartRx(Sx126x_Peer(radio));
        }
        (void)Sx126x_StartRx(radio);
    }

    return SX126X_OK;
}

void Sx126x_GetState(sx126x_id_t radio, sx126x_state_t *out)
{
    APP_ASSERT((out != NULL) && Sx126x_Valid(radio));
    *out = s_sx.states[radio];
}

void Sx126x_SetCoex(bool enable) { s_sx.coex_enabled = enable; }
bool Sx126x_GetCoex(void) { return s_sx.coex_enabled; }
void Sx126x_SetMeshRoute(sx126x_mesh_route_t route) { s_sx.mesh_route = route; }
sx126x_mesh_route_t Sx126x_GetMeshRoute(void) { return s_sx.mesh_route; }

sx126x_status_t Sx126x_SetDataMode(sx126x_id_t radio, sx126x_data_mode_t mode)
{
    APP_ASSERT(Sx126x_Valid(radio) && (mode <= SX126X_DATA_AT));
    if (mode != SX126X_DATA_OFF && !s_sx.states[radio].powered) {
        return SX126X_NOT_READY;
    }
    s_sx.data_mode[radio] = mode;
    return SX126X_OK;
}

sx126x_data_mode_t Sx126x_GetDataMode(sx126x_id_t radio)
{
    bool valid = Sx126x_Valid(radio);
    if (valid) {
        return s_sx.data_mode[radio];
    }
    return SX126X_DATA_OFF;
}

void Sx126x_ExecCmd(sx126x_id_t radio, const sx126x_cmd_t *cmd, sx126x_reply_t *reply)
{
    APP_ASSERT(Sx126x_Valid(radio) && (cmd != NULL) && (reply != NULL));
    (void)memset(reply, 0, sizeof(*reply));
    reply->radio = radio;
    reply->op = cmd->op;
    reply->argc = cmd->argc;

    sx126x_status_t st = SX126X_OK;
    switch (cmd->op) {
    case SX126X_OP_PWR:
        if (cmd->argc > 0U) {
            st = Sx126x_SetPower(radio, cmd->arg.enable);
            if ((st == SX126X_OK) && cmd->arg.enable) {
                st = Sx126x_StartRx(radio);
            }
        }
        break;
    case SX126X_OP_RST:
        st = Sx126x_Configure(radio);
        if (st == SX126X_OK) {
            st = Sx126x_StartRx(radio);
        }
        break;
    case SX126X_OP_MODE:
        if (cmd->argc > 0U) {
            if (cmd->arg.set_rx) {
                st = Sx126x_StartRx(radio);
            } else {
                st = Sx126x_SetStandby(radio);
            }
        }
        break;
    case SX126X_OP_DATA:
        if (cmd->argc > 0U) {
            st = Sx126x_SetDataMode(radio, cmd->arg.data_mode);
        }
        break;
    case SX126X_OP_FREQ:
        if (cmd->argc > 0U) {
            st = Sx126x_SetFrequency(radio, cmd->arg.freq_hz);
        }
        break;
    case SX126X_OP_CFG:
        if (cmd->argc > 0U) {
            st = Sx126x_SetModulation(radio, cmd->arg.cfg.sf,
                                      cmd->arg.cfg.bw_khz, cmd->arg.cfg.cr);
        }
        break;
    case SX126X_OP_PKT:
        if (cmd->argc > 0U) {
            st = Sx126x_SetPacketConfig(radio, cmd->arg.pkt.preamble_len,
                                        cmd->arg.pkt.crc_on, cmd->arg.pkt.iq_invert);
        }
        break;
    case SX126X_OP_SYNC:
        if (cmd->argc > 0U) {
            st = Sx126x_SetSyncWord(radio, cmd->arg.sync_word);
        }
        break;
    case SX126X_OP_TXP:
        if (cmd->argc > 0U) {
            st = Sx126x_SetTxPower(radio, cmd->arg.tx_power_dbm);
        }
        break;
    case SX126X_OP_SEND:
        st = Sx126x_StartTx(radio, cmd->arg.send.data, cmd->arg.send.length);
        break;
    case SX126X_OP_REG:
        reply->data.reg.addr = cmd->arg.reg.addr;
        if (cmd->argc == 1U) {
            st = Sx126x_ReadRegisters(radio, cmd->arg.reg.addr, &reply->data.reg.val, 1U);
        } else {
            uint8_t val = cmd->arg.reg.val;
            st = Sx126x_WriteRegisters(radio, cmd->arg.reg.addr, &val, 1U);
        }
        break;
    case SX126X_OP_STAT:
    case SX126X_OP_NONE:
    case SX126X_OP_COUNT:
    default:
        break;
    }
    reply->ok = (st == SX126X_OK);
    reply->data_mode = Sx126x_GetDataMode(radio);
    if (cmd->op != SX126X_OP_REG) {
        Sx126x_GetState(radio, &reply->data.state);
    }
}

void Sx126x_BuildSendCmd(sx126x_cmd_t *cmd, const uint8_t *data, uint16_t length)
{
    APP_ASSERT((cmd != NULL) && (data != NULL));
    uint8_t len = (uint8_t)length;
    if (length > SX126X_CMD_MAX_PAYLOAD) {
        len = (uint8_t)SX126X_CMD_MAX_PAYLOAD;
    }
    cmd->op = SX126X_OP_SEND;
    cmd->argc = 1U;
    cmd->notify_reply = false;
    cmd->arg.send.length = len;
    (void)memcpy(cmd->arg.send.data, data, len);
}
