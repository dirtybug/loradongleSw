#include "At.h"
#include "unity_config.h"
#include "unity.h"
#include "DebugUart.h"
#include "DmaIo.h"
#include "GpioIo.h"
#include "SpiIo.h"
#include "Sx126x.h"
#include "UartIo.h"
#include "AtControl/Task_AtControl.h"
#include "Data433/Task_Data433.h"
#include "Data868/Task_Data868.h"
#include "Radio433/Task_Radio433.h"
#include "Radio868/Task_Radio868.h"
#include <stdbool.h>
#include <string.h>

/* ============================================================================
 * Defines & local types
 * ========================================================================== */

typedef struct {
    bool powered;
    sx126x_rf_mode_t rf_mode;
    uint8_t status_byte;
    uint16_t irq_flags;
    uint8_t regs_0740[2];
    uint16_t last_reg_addr;
    uint8_t last_reg_val;
    uint8_t fifo[256];
    uint8_t rx_len;
    uint8_t rx_ptr;
    uint8_t pkt_rssi_raw;
    uint8_t pkt_snr_raw;
    uint8_t last_cmd[16];
    uint16_t last_cmd_len;
    uint8_t last_mod[4];
    uint8_t last_pkt[6];
    uint8_t last_freq[4];
} virtual_sx126x_t;

typedef struct {
    volatile uintptr_t halt_anchor;
    bool gpio_in[GPIO_PIN_COUNT];
    bool gpio_out[GPIO_PIN_COUNT];
    bool gpio_irq[GPIO_PIN_COUNT];
    virtual_sx126x_t sx[SX126X_COUNT];
    uart_rx_publish_fn_t uart_rx_publish[UART_DEV_COUNT];
    char debug_capture[DEBUG_UART_MAX_LINE + 1U];
    uint16_t debug_capture_len;
    bool debug_sink_ok;
} sim_ctx_t;

/* ============================================================================
 * Static function declarations (for const transport table)
 * ========================================================================== */

extern void IrqSim_ResetRtos(void);

static sx126x_status_t Sim_SpiTransfer(sx126x_id_t radio, const uint8_t *tx, uint8_t *rx,
                                     uint16_t length, uint32_t timeout);
static sx126x_status_t Sim_SpiSetPower(sx126x_id_t radio, bool enable);
static sx126x_status_t Sim_SpiSetRfSwitch(sx126x_id_t radio, sx126x_rf_mode_t mode);
static bool Sim_DebugSink(const char *data, uint16_t length);
static void Sim_PumpTasks(void);
static void Sim_Reset(void);
static bool Sim_CtrlExchange(const char *request, const char *expected);
static bool Sim_AtExchange(const char *request, const char *expected);
static void Sim_TestGpioHalStubs(void);
static void Sim_TestDebugUartProtocol(void);
static void Sim_TestSx126xProtocol(void);
static void Sim_TestAtProtocolViaCtrl(void);

/* ============================================================================
 * Static variables
 * ========================================================================== */

static const sx126x_transport_t sim_sx126x_transport = {
    .transfer         = Sim_SpiTransfer,
    .set_power        = Sim_SpiSetPower,
    .set_rf_switch    = Sim_SpiSetRfSwitch,
    .is_usb_suspended = Task_AtControl_IsUsbSuspended
};

volatile int sil_test_result;
volatile char simUnityOutput[2048];
volatile uint32_t simUnityOutputLen;
static sim_ctx_t s_sim;

/* ============================================================================
 * Static functions
 * ========================================================================== */

static sx126x_status_t Sim_SpiTransfer(sx126x_id_t radio, const uint8_t *tx, uint8_t *rx,
                                     uint16_t length, uint32_t timeout)
{
    (void)timeout;
    if ((radio >= SX126X_COUNT) || (tx == NULL) || (rx == NULL) || (length == 0U)) {
        return SX126X_INVALID;
    }
    virtual_sx126x_t *chip = &s_sim.sx[radio];
    if (!chip->powered) {
        return SX126X_NOT_READY;
    }

    (void)memset(rx, 0, length);
    uint16_t copy_len = length < sizeof(chip->last_cmd) ? length : (uint16_t)sizeof(chip->last_cmd);
    (void)memcpy(chip->last_cmd, tx, copy_len);
    chip->last_cmd_len = length;

    uint8_t op = tx[0];
    switch (op) {
    case SX126X_CMD_GET_STATUS:
        if (length >= 2U) {
            rx[1] = chip->status_byte;
        }
        break;
    case SX126X_CMD_SET_RF_FREQUENCY:
        if (length == 5U) {
            (void)memcpy(chip->last_freq, &tx[1], 4U);
        }
        break;
    case SX126X_CMD_SET_MOD_PARAMS:
        if (length == 5U) {
            (void)memcpy(chip->last_mod, &tx[1], 4U);
        }
        break;
    case SX126X_CMD_SET_PKT_PARAMS:
        if (length == 7U) {
            (void)memcpy(chip->last_pkt, &tx[1], 6U);
        }
        break;
    case SX126X_CMD_WRITE_REGISTER:
        if (length >= 4U) {
            uint16_t addr = (uint16_t)(((uint16_t)tx[1] << 8U) | tx[2]);
            for (uint16_t i = 0U; (3U + i) < length; ++i) {
                uint16_t a = (uint16_t)(addr + i);
                if (a == 0x0740U) chip->regs_0740[0] = tx[3U + i];
                else if (a == 0x0741U) chip->regs_0740[1] = tx[3U + i];
                chip->last_reg_addr = a;
                chip->last_reg_val = tx[3U + i];
            }
        }
        break;
    case SX126X_CMD_READ_REGISTER:
        if (length >= 5U) {
            uint16_t addr = (uint16_t)(((uint16_t)tx[1] << 8U) | tx[2]);
            for (uint16_t i = 0U; (4U + i) < length; ++i) {
                uint16_t a = (uint16_t)(addr + i);
                if (a == 0x0740U) rx[4U + i] = chip->regs_0740[0];
                else if (a == 0x0741U) rx[4U + i] = chip->regs_0740[1];
                else rx[4U + i] = (a == chip->last_reg_addr) ? chip->last_reg_val : 0xA5U;
            }
        }
        break;
    case SX126X_CMD_WRITE_BUFFER:
        if (length >= 3U) {
            uint8_t off = tx[1];
            for (uint16_t i = 0U; (2U + i) < length; ++i) {
                chip->fifo[(uint8_t)(off + i)] = tx[2U + i];
            }
        }
        break;
    case SX126X_CMD_READ_BUFFER:
        if (length >= 4U) {
            uint8_t off = tx[1];
            for (uint16_t i = 0U; (3U + i) < length; ++i) {
                rx[3U + i] = chip->fifo[(uint8_t)(off + i)];
            }
        }
        break;
    case SX126X_CMD_GET_IRQ_STATUS:
        if (length >= 4U) {
            rx[2] = (uint8_t)(chip->irq_flags >> 8U);
            rx[3] = (uint8_t)(chip->irq_flags & 0xFFU);
        }
        break;
    case SX126X_CMD_CLEAR_IRQ:
        if (length >= 3U) {
            uint16_t mask = (uint16_t)(((uint16_t)tx[1] << 8U) | tx[2]);
            chip->irq_flags &= (uint16_t)(~mask);
        }
        break;
    case SX126X_CMD_GET_RX_BUF_STATUS:
        if (length >= 4U) {
            rx[2] = chip->rx_len;
            rx[3] = chip->rx_ptr;
        }
        break;
    case SX126X_CMD_GET_PKT_STATUS:
        if (length >= 5U) {
            rx[2] = chip->pkt_rssi_raw;
            rx[3] = chip->pkt_snr_raw;
            rx[4] = 0U;
        }
        break;
    default:
        break;
    }
    return SX126X_OK;
}

static sx126x_status_t Sim_SpiSetPower(sx126x_id_t radio, bool enable)
{
    if (radio >= SX126X_COUNT) {
        return SX126X_INVALID;
    }
    s_sim.sx[radio].powered = enable;
    s_sim.sx[radio].rf_mode = SX126X_RF_OFF;
    s_sim.sx[radio].status_byte = enable ? 0x22U : 0x00U;
    return SX126X_OK;
}

static sx126x_status_t Sim_SpiSetRfSwitch(sx126x_id_t radio, sx126x_rf_mode_t mode)
{
    if ((radio >= SX126X_COUNT) || !s_sim.sx[radio].powered) {
        return SX126X_NOT_READY;
    }
    s_sim.sx[radio].rf_mode = mode;
    return SX126X_OK;
}

static bool Sim_DebugSink(const char *data, uint16_t length)
{
    if (!s_sim.debug_sink_ok) {
        return false;
    }
    uint16_t n = length < DEBUG_UART_MAX_LINE ? length : DEBUG_UART_MAX_LINE;
    (void)memcpy(s_sim.debug_capture, data, n);
    s_sim.debug_capture[n] = '\0';
    s_sim.debug_capture_len = n;
    return true;
}

static void Sim_PumpTasks(void)
{
    for (unsigned pass = 0U; pass < 16U; ++pass) {
        bool work = Task_Radio433_Step();
        work = Task_Radio868_Step() || work;
        work = Task_Data433_Step() || work;
        work = Task_Data868_Step() || work;
        work = Task_AtControl_Step() || work;
        if (!work) {
            break;
        }
    }
}

static void Sim_Reset(void)
{
    (void)memset(s_sim.gpio_in, 0, sizeof(s_sim.gpio_in));
    (void)memset(s_sim.gpio_out, 0, sizeof(s_sim.gpio_out));
    (void)memset(s_sim.gpio_irq, 0, sizeof(s_sim.gpio_irq));
    s_sim.gpio_in[GPIO_USB_PWREN_N] = false;
    s_sim.gpio_in[GPIO_USB_SUSP] = false;
    s_sim.debug_sink_ok = true;
    s_sim.debug_capture_len = 0U;
    s_sim.debug_capture[0] = '\0';
    (void)memset(s_sim.sx, 0, sizeof(s_sim.sx));
    IrqSim_ResetRtos();
    (void)Task_Radio433_Init();
    (void)Task_Radio868_Init();
    (void)Task_Data433_Init();
    (void)Task_Data868_Init();
    (void)Task_AtControl_Init();
    Sx126x_ResetState();
    Sx126x_BindRadio(SX126X_433, &sim_sx126x_transport);
    Sx126x_BindRadio(SX126X_868, &sim_sx126x_transport);
}

static bool Sim_CtrlExchange(const char *request, const char *expected)
{
    char buf[AT_MAX_REPLY];
    size_t len = At_Process((const uint8_t *)request, strlen(request), AT_SRC_DIRECT,
                            buf, sizeof(buf));
    if (len > 0U) {
        return strcmp(buf, expected) == 0;
    }
    Sim_PumpTasks();
    const char *response = Task_AtControl_LastReply();
    return response != NULL && strcmp(response, expected) == 0;
}

static bool Sim_AtExchange(const char *request, const char *expected)
{
    char buf[AT_MAX_REPLY];
    size_t got = At_Process((const uint8_t *)request, strlen(request), AT_SRC_CTRL, buf, sizeof(buf));
    return expected == NULL ? got == 0U :
           got > 0U && strcmp(buf, expected) == 0;
}

static void Sim_TestGpioHalStubs(void)
{
    Sim_Reset();
    Task_AtControl_SetLed(true);
    TEST_ASSERT_TRUE(Task_AtControl_GetLed());
    TEST_ASSERT_TRUE(s_sim.gpio_out[GPIO_MCU_LED]);
    Task_AtControl_SetLed(false);
    TEST_ASSERT_FALSE(Task_AtControl_GetLed());
    TEST_ASSERT_FALSE(s_sim.gpio_out[GPIO_MCU_LED]);

    TEST_ASSERT_TRUE(Task_AtControl_IsUsbPowerEnabled());
    TEST_ASSERT_FALSE(Task_AtControl_IsUsbSuspended());
    s_sim.gpio_in[GPIO_USB_PWREN_N] = true;
    s_sim.gpio_in[GPIO_USB_SUSP] = true;
    TEST_ASSERT_FALSE(Task_AtControl_IsUsbPowerEnabled());
    TEST_ASSERT_TRUE(Task_AtControl_IsUsbSuspended());
    s_sim.gpio_in[GPIO_USB_PWREN_N] = false;
    s_sim.gpio_in[GPIO_USB_SUSP] = false;

    GpioIo_Write(GPIO_PIN_COUNT, true);
    TEST_ASSERT_FALSE(GpioIo_Read(GPIO_PIN_COUNT));
    TEST_ASSERT_FALSE(GpioIo_ReadOutput(GPIO_PIN_COUNT));
}

static void Sim_TestDebugUartProtocol(void)
{
    Sim_Reset();
    char buf[64];
    int n = DebugUart_Format(buf, sizeof(buf), "Hi %s %c %d %u %x %X %lu %%",
                              "LoRa", 'A', -42, 123U, 0x2aU, 0xBEEFU, 999UL);
    TEST_ASSERT_TRUE(n > 0 && (size_t)n < sizeof(buf));
    buf[n] = '\0';
    TEST_ASSERT_EQUAL_STRING("Hi LoRa A -42 123 2a BEEF 999 %", buf);

    n = DebugUart_Format(buf, sizeof(buf), "%d", (int)INT32_MIN);
    TEST_ASSERT_TRUE(n > 0 && (size_t)n < sizeof(buf));
    TEST_ASSERT_EQUAL_STRING("-2147483648", buf);

    char tiny[4] = {0};
    TEST_ASSERT_EQUAL_INT(6, DebugUart_Format(tiny, sizeof(tiny), "ABCDEF"));
    TEST_ASSERT_EQUAL_STRING("ABC", tiny);
    TEST_ASSERT_EQUAL_INT(-1, DebugUart_Format(NULL, 4U, "X"));

    DebugUart_SetSink(NULL);
    TEST_ASSERT_EQUAL_INT(-1, DebugUart_Printf("no sink"));
    DebugUart_SetSink(Sim_DebugSink);
    TEST_ASSERT_EQUAL_INT(14, DebugUart_Printf("RX %uB RSSI=%d", 5U, -75));
    TEST_ASSERT_EQUAL_UINT16(14U, s_sim.debug_capture_len);
    TEST_ASSERT_EQUAL_STRING("RX 5B RSSI=-75", s_sim.debug_capture);
    s_sim.debug_sink_ok = false;
    TEST_ASSERT_EQUAL_INT(-1, DebugUart_Printf("fail"));
    s_sim.debug_sink_ok = true;
}

static void Sim_TestSx126xProtocol(void)
{
    Sim_Reset();
    sx126x_chip_status_t chip = {0};
    TEST_ASSERT_EQUAL(SX126X_NOT_READY, Sx126x_Configure(SX126X_433));
    TEST_ASSERT_EQUAL(SX126X_NOT_READY, Sx126x_StartRx(SX126X_433));
    TEST_ASSERT_EQUAL(SX126X_INVALID, Sx126x_WriteCommand(SX126X_433, SX126X_CMD_SET_SLEEP, NULL, 0U));
    TEST_ASSERT_EQUAL(SX126X_INVALID, Sx126x_ReadCommand(SX126X_433, SX126X_CMD_GET_STATUS, &chip.mode, 1U));

    TEST_ASSERT_EQUAL(SX126X_OK, Sx126x_SetPower(SX126X_433, true));
    TEST_ASSERT_EQUAL(SX126X_OK, Sx126x_SetPower(SX126X_868, true));
    TEST_ASSERT_EQUAL_UINT8(0x14U, s_sim.sx[SX126X_433].regs_0740[0]);
    TEST_ASSERT_EQUAL_UINT8(0x24U, s_sim.sx[SX126X_433].regs_0740[1]);
    TEST_ASSERT_EQUAL(SX126X_OK, Sx126x_GetStatus(SX126X_433, &chip));
    TEST_ASSERT_EQUAL_UINT8(2U, chip.mode);
    TEST_ASSERT_EQUAL_UINT8(1U, chip.command);

    TEST_ASSERT_EQUAL(SX126X_OK, Sx126x_SetFrequency(SX126X_433, 433125000U));
    TEST_ASSERT_EQUAL_UINT8(0x1BU, s_sim.sx[SX126X_433].last_freq[0]);
    TEST_ASSERT_EQUAL_UINT8(0x12U, s_sim.sx[SX126X_433].last_freq[1]);
    TEST_ASSERT_EQUAL_UINT8(0x00U, s_sim.sx[SX126X_433].last_freq[2]);
    TEST_ASSERT_EQUAL_UINT8(0x00U, s_sim.sx[SX126X_433].last_freq[3]);
    TEST_ASSERT_EQUAL(SX126X_INVALID, Sx126x_SetFrequency(SX126X_433, 868100000U));
    TEST_ASSERT_EQUAL(SX126X_INVALID, Sx126x_SetFrequency(SX126X_868, 433125000U));

    TEST_ASSERT_EQUAL(SX126X_OK, Sx126x_SetModulation(SX126X_433, 11U, 125U, 6U));
    TEST_ASSERT_EQUAL_UINT8(11U, s_sim.sx[SX126X_433].last_mod[0]);
    TEST_ASSERT_EQUAL_UINT8(0x04U, s_sim.sx[SX126X_433].last_mod[1]);
    TEST_ASSERT_EQUAL_UINT8(2U, s_sim.sx[SX126X_433].last_mod[2]);
    TEST_ASSERT_EQUAL_UINT8(1U, s_sim.sx[SX126X_433].last_mod[3]);
    TEST_ASSERT_EQUAL(SX126X_OK, Sx126x_SetModulation(SX126X_433, 7U, 250U, 5U));
    TEST_ASSERT_EQUAL_UINT8(0x05U, s_sim.sx[SX126X_433].last_mod[1]);
    TEST_ASSERT_EQUAL_UINT8(0U, s_sim.sx[SX126X_433].last_mod[3]);
    TEST_ASSERT_EQUAL(SX126X_INVALID, Sx126x_SetModulation(SX126X_433, 7U, 300U, 5U));

    TEST_ASSERT_EQUAL(SX126X_OK, Sx126x_SetPacketConfig(SX126X_433, 12U, false, true));
    TEST_ASSERT_EQUAL_UINT8(0x00U, s_sim.sx[SX126X_433].last_pkt[0]);
    TEST_ASSERT_EQUAL_UINT8(12U, s_sim.sx[SX126X_433].last_pkt[1]);
    TEST_ASSERT_EQUAL_UINT8(0x00U, s_sim.sx[SX126X_433].last_pkt[4]);
    TEST_ASSERT_EQUAL_UINT8(0x01U, s_sim.sx[SX126X_433].last_pkt[5]);
    TEST_ASSERT_EQUAL(SX126X_INVALID, Sx126x_SetPacketConfig(SX126X_433, 3U, true, false));
    TEST_ASSERT_EQUAL(SX126X_OK, Sx126x_SetSyncWord(SX126X_433, 0x3444U));
    uint8_t sw_back[2] = {0};
    TEST_ASSERT_EQUAL(SX126X_OK, Sx126x_ReadRegisters(SX126X_433, SX126X_REG_SYNC_WORD_MSB, sw_back, 2U));
    TEST_ASSERT_EQUAL_UINT8(0x34U, sw_back[0]);
    TEST_ASSERT_EQUAL_UINT8(0x44U, sw_back[1]);

    TEST_ASSERT_EQUAL(SX126X_OK, Sx126x_SetTxPower(SX126X_433, -9));
    TEST_ASSERT_EQUAL(SX126X_OK, Sx126x_SetTxPower(SX126X_433, 22));
    TEST_ASSERT_EQUAL(SX126X_INVALID, Sx126x_SetTxPower(SX126X_433, 23));

    TEST_ASSERT_EQUAL(SX126X_OK, Sx126x_StartRx(SX126X_433));
    TEST_ASSERT_EQUAL(SX126X_RF_RX, s_sim.sx[SX126X_433].rf_mode);
    TEST_ASSERT_EQUAL(SX126X_OK, Sx126x_StartRx(SX126X_868));
    TEST_ASSERT_EQUAL(SX126X_RF_RX, s_sim.sx[SX126X_868].rf_mode);

    /* Retune while in RX cleanly returns to RX */
    TEST_ASSERT_EQUAL(SX126X_OK, Sx126x_SetFrequency(SX126X_433, 433920000U));
    TEST_ASSERT_EQUAL(SX126X_RF_RX, s_sim.sx[SX126X_433].rf_mode);

    const uint8_t frame[4] = { 0xDE, 0xAD, 0xBE, 0xEF };
    TEST_ASSERT_EQUAL(SX126X_OK, Sx126x_StartTx(SX126X_433, frame, 4U));
    TEST_ASSERT_EQUAL(SX126X_RF_TX, s_sim.sx[SX126X_433].rf_mode);
    TEST_ASSERT_EQUAL(SX126X_RF_OFF, s_sim.sx[SX126X_868].rf_mode);
    TEST_ASSERT_EQUAL_MEMORY(frame, s_sim.sx[SX126X_433].fifo, 4U);
    TEST_ASSERT_EQUAL(SX126X_BUSY, Sx126x_SetFrequency(SX126X_433, 433125000U));
    TEST_ASSERT_EQUAL(SX126X_BUSY, Sx126x_StartTx(SX126X_868, frame, 4U));
    TEST_ASSERT_EQUAL(SX126X_BUSY, Sx126x_StartRx(SX126X_868));

    bool rx_ready = false;
    sx126x_packet_t pkt = {0};
    s_sim.sx[SX126X_433].irq_flags = SX126X_IRQ_TX_DONE;
    TEST_ASSERT_EQUAL(SX126X_OK, Sx126x_ProcessIrq(SX126X_433, &pkt, &rx_ready));
    TEST_ASSERT_FALSE(rx_ready);
    TEST_ASSERT_EQUAL(SX126X_RF_RX, s_sim.sx[SX126X_433].rf_mode);
    TEST_ASSERT_EQUAL(SX126X_RF_RX, s_sim.sx[SX126X_868].rf_mode);

    s_sim.sx[SX126X_433].rx_ptr = 0x80U;
    s_sim.sx[SX126X_433].rx_len = 3U;
    s_sim.sx[SX126X_433].fifo[0x80U] = 0x11U;
    s_sim.sx[SX126X_433].fifo[0x81U] = 0x22U;
    s_sim.sx[SX126X_433].fifo[0x82U] = 0x33U;
    s_sim.sx[SX126X_433].pkt_rssi_raw = 144U;
    s_sim.sx[SX126X_433].pkt_snr_raw = 36U;
    s_sim.sx[SX126X_433].irq_flags = SX126X_IRQ_RX_DONE;
    TEST_ASSERT_EQUAL(SX126X_OK, Sx126x_ProcessIrq(SX126X_433, &pkt, &rx_ready));
    TEST_ASSERT_TRUE(rx_ready);
    TEST_ASSERT_EQUAL_UINT8(3U, pkt.length);
    TEST_ASSERT_EQUAL_UINT8(0x11U, pkt.data[0]);
    TEST_ASSERT_EQUAL_UINT8(0x33U, pkt.data[2]);
    TEST_ASSERT_EQUAL_INT16(-72, pkt.rssi_dbm);
    TEST_ASSERT_EQUAL_INT8(9, pkt.snr_db);

    s_sim.gpio_in[GPIO_USB_SUSP] = true;
    TEST_ASSERT_EQUAL(SX126X_NOT_READY, Sx126x_StartTx(SX126X_433, frame, 4U));
    s_sim.gpio_in[GPIO_USB_SUSP] = false;

    TEST_ASSERT_EQUAL(SX126X_OK, Sx126x_SetPower(SX126X_433, false));
    TEST_ASSERT_EQUAL(SX126X_OK, Sx126x_SetPower(SX126X_868, false));
}

static void Sim_TestAtProtocolViaCtrl(void)
{
    Sim_Reset();
    TEST_ASSERT_TRUE(Sim_AtExchange("\r\n", NULL));
    TEST_ASSERT_TRUE(Sim_AtExchange("at\r\n", "OK\r\n"));
    TEST_ASSERT_TRUE(Sim_AtExchange("AT\x01\r", "ERROR\r\n"));
    TEST_ASSERT_TRUE(Sim_AtExchange("AT\r", "OK\r\n"));

    TEST_ASSERT_TRUE(Sim_CtrlExchange("at", "OK\r\n"));
    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+VER", "+VER:LoRa_DualBand_R2,STM32G0B1,433+868\r\nOK\r\n"));
    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+HELP", "+HELP:GROUPS=SYS,433,868,ALL (AT+HELP=<GROUP>)\r\nOK\r\n"));
    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+HELP=SYS",
                                     "+HELP:AT,AT+VER,AT+HELP,AT+SYS,AT+COEX,AT+MESH,AT+LED\r\nOK\r\n"));
    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+HELP=ALL",
                                     "+HELP:AT+FREQ,AT+ALLPWR,AT+ALLRST,AT+ALLMODE,AT+ALLDATA,AT+ALLSTAT\r\nOK\r\n"));
    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+HELP=BAD", "ERROR\r\n"));
    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+433DATA=SOCK", "ERROR\r\n"));

    /* Generic AT+FREQ works before power-on and auto-routes by band */
    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+FREQ?", "+FREQ:433=433125000,868=868100000\r\nOK\r\n"));
    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+FREQ=433500000", "OK\r\n"));
    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+FREQ=868500000", "OK\r\n"));
    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+FREQ=433,433125000", "OK\r\n"));
    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+FREQ=868,868100000", "OK\r\n"));
    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+FREQ=600000000", "ERROR\r\n"));
    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+FREQ=915,868100000", "ERROR\r\n"));

    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+SYS", "+SYS:USB=1,SUSP=0,COEX=1,MESH=433,433=OFF,868=OFF\r\nOK\r\n"));
    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+COEX=0", "OK\r\n"));
    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+COEX?", "+COEX:0\r\nOK\r\n"));
    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+LED=1", "OK\r\n"));
    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+LED", "+LED:1\r\nOK\r\n"));
    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+MESH=DUAL", "OK\r\n"));
    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+MESH?", "+MESH:DUAL\r\nOK\r\n"));
    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+MESH=NOPE", "ERROR\r\n"));

    /* 433 MHz SX1268 via CTRL */
    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+433PWR=1", "OK\r\n"));
    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+433PWR?", "+433PWR:1\r\nOK\r\n"));
    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+433MODE?", "+433MODE:RX\r\nOK\r\n"));
    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+433MODE=STBY", "OK\r\n"));
    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+433MODE", "+433MODE:STBY\r\nOK\r\n"));
    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+433RST", "OK\r\n"));
    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+433MODE?", "+433MODE:RX\r\nOK\r\n"));

    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+433FREQ?", "+433FREQ:433125000\r\nOK\r\n"));
    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+433FREQ=433920000", "OK\r\n"));
    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+433FREQ", "+433FREQ:433920000\r\nOK\r\n"));
    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+433FREQ=868100000", "ERROR\r\n"));

    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+433CFG=9,250,6", "OK\r\n"));
    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+433CFG?", "+433CFG:SF=9,BW=250,CR=6\r\nOK\r\n"));
    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+433CFG=9,250", "ERROR\r\n"));
    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+433CFG=4,125,5", "ERROR\r\n"));

    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+433PKT=12,0,1", "OK\r\n"));
    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+433PKT?", "+433PKT:PRE=12,CRC=0,IQ=1\r\nOK\r\n"));
    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+433PKT=3,1,0", "ERROR\r\n"));

    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+433SYNC=0x3444", "OK\r\n"));
    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+433SYNC?", "+433SYNC:0x3444\r\nOK\r\n"));
    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+433SYNC=10000", "ERROR\r\n"));

    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+433TXP=-9", "OK\r\n"));
    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+433TXP?", "+433TXP:-9\r\nOK\r\n"));
    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+433TXP=22", "OK\r\n"));
    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+433TXP=23", "ERROR\r\n"));

    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+433REG=0x0740,0x34", "OK\r\n"));
    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+433REG=0x0740", "+433REG:0x0740,0x34\r\nOK\r\n"));

    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+433SEND=DEADBEEF", "OK\r\n"));
    TEST_ASSERT_EQUAL_UINT8(0xDEU, s_sim.sx[SX126X_433].fifo[0]);
    TEST_ASSERT_EQUAL_UINT8(0xEFU, s_sim.sx[SX126X_433].fifo[3]);
    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+433SEND=ABC", "ERROR\r\n"));
    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+433STAT",
                                     "+433STAT:TX,F=433920000,SF=9,BW=250,P=22,RSSI=0,SNR=0,TX=0,RX=0\r\nOK\r\n"));

    /* 868 MHz SX1262 mirror via CTRL */
    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+868PWR=1", "OK\r\n"));
    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+868FREQ=868300000", "OK\r\n"));
    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+868FREQ?", "+868FREQ:868300000\r\nOK\r\n"));
    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+868FREQ=433125000", "ERROR\r\n"));
    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+868CFG=8,62,8", "OK\r\n"));
    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+868CFG?", "+868CFG:SF=8,BW=62,CR=8\r\nOK\r\n"));
    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+868PKT=10,1,0", "OK\r\n"));
    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+868SYNC=1424", "OK\r\n"));
    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+868SEND=0102", "OK\r\n"));

    /* Combined ALL commands & Data433/868 socket/AT routing via CTRL */
    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+ALLPWR?", "+ALLPWR:1,1\r\nOK\r\n"));
    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+ALLMODE=STBY", "OK\r\n"));
    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+ALLMODE?", "+ALLMODE:STBY,STBY\r\nOK\r\n"));
    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+433DATA=SOCK", "OK\r\n"));
    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+433DATA?", "+433DATA:SOCK\r\nOK\r\n"));
    uart_msg_t sock_msg = { .cmd = UART_CMD_RX, .length = 2U, .damaged = false, .data = { 0xCA, 0xFE } };
    Task_Data433_OnRx(&sock_msg);
    Sim_PumpTasks();
    TEST_ASSERT_EQUAL_UINT8(0xCAU, s_sim.sx[SX126X_433].fifo[0]);
    TEST_ASSERT_EQUAL_UINT8(0xFEU, s_sim.sx[SX126X_433].fifo[1]);
    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+868DATA=SOCK", "OK\r\n"));
    uart_msg_t sock_msg868 = { .cmd = UART_CMD_RX, .length = 2U, .damaged = false, .data = { 0xBAU, 0xBEU } };
    Task_Data868_OnRx(&sock_msg868);
    Sim_PumpTasks();
    TEST_ASSERT_EQUAL_UINT8(0xBAU, s_sim.sx[SX126X_868].fifo[0]);
    TEST_ASSERT_EQUAL_UINT8(0xBEU, s_sim.sx[SX126X_868].fifo[1]);
    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+ALLDATA=AT", "OK\r\n"));
    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+ALLDATA?", "+ALLDATA:AT,AT\r\nOK\r\n"));
    uart_msg_t at_msg = { .cmd = UART_CMD_RX, .length = 9U, .damaged = false, .data = "AT+LED=0\r" };
    Task_Data433_OnRx(&at_msg);
    Sim_PumpTasks();
    TEST_ASSERT_FALSE(Task_AtControl_GetLed());
    uart_msg_t at_msg868 = { .cmd = UART_CMD_RX, .length = 9U, .damaged = false, .data = "AT+LED=1\r" };
    Task_Data868_OnRx(&at_msg868);
    Sim_PumpTasks();
    TEST_ASSERT_TRUE(Task_AtControl_GetLed());
    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+ALLRST", "OK\r\n"));
    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+ALLSTAT",
                                     "+ALLSTAT:433=RX(TX=0,RX=0),868=RX(TX=0,RX=0)\r\nOK\r\n"));
    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+ALLPWR=0", "OK\r\n"));
    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+ALLDATA?", "+ALLDATA:OFF,OFF\r\nOK\r\n"));
    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+ALLPWR?", "+ALLPWR:0,0\r\nOK\r\n"));
    TEST_ASSERT_TRUE(Sim_CtrlExchange("AT+UNKNOWN", "ERROR\r\n"));

    /* Verify unified AT_CONTROL queue with UART RX ISR -> Radio Reply (433 & 868) */
    TEST_ASSERT_NOT_NULL(s_sim.uart_rx_publish[UART_DEV_AT_CONTROL]);
    uart_msg_t ctrl_rx = { .cmd = UART_CMD_RX, .length = 11U, .damaged = false, .data = "AT+433PWR?\r" };
    TEST_ASSERT_TRUE(s_sim.uart_rx_publish[UART_DEV_AT_CONTROL](&ctrl_rx));
    Sim_PumpTasks();
    TEST_ASSERT_EQUAL_STRING("+433PWR:0\r\nOK\r\n", Task_AtControl_LastReply());
    uart_msg_t ctrl_rx868 = { .cmd = UART_CMD_RX, .length = 11U, .damaged = false, .data = "AT+868PWR?\r" };
    TEST_ASSERT_TRUE(s_sim.uart_rx_publish[UART_DEV_AT_CONTROL](&ctrl_rx868));
    Sim_PumpTasks();
    TEST_ASSERT_EQUAL_STRING("+868PWR:0\r\nOK\r\n", Task_AtControl_LastReply());
}

/* ============================================================================
 * Extern functions (GPIO HAL stubs, driver stubs & Unity SIL entry point)
 * ========================================================================== */

void GpioIo_Write(gpio_id_t pin, bool high)
{
    if (pin < GPIO_PIN_COUNT) {
        s_sim.gpio_out[pin] = high;
    }
}

bool GpioIo_Read(gpio_id_t pin)
{
    return pin < GPIO_PIN_COUNT ? s_sim.gpio_in[pin] : false;
}

bool GpioIo_ReadOutput(gpio_id_t pin)
{
    return pin < GPIO_PIN_COUNT ? s_sim.gpio_out[pin] : false;
}

void GpioIo_SetAnalog(gpio_id_t pin)
{
    (void)pin;
}

void GpioIo_SetOutput(gpio_id_t pin, bool high_speed)
{
    (void)pin;
    (void)high_speed;
}

void GpioIo_SetAltFunc(gpio_id_t pin, uint32_t af)
{
    (void)pin;
    (void)af;
}

void GpioIo_EnableFallingIrq(gpio_id_t pin)
{
    if (pin < GPIO_PIN_COUNT) {
        s_sim.gpio_irq[pin] = true;
    }
}

bool GpioIo_ClearFallingIrq(gpio_id_t pin)
{
    if (pin < GPIO_PIN_COUNT && s_sim.gpio_irq[pin]) {
        s_sim.gpio_irq[pin] = false;
        return true;
    }
    return false;
}

void UartIo_Init(uart_dev_t dev, osMessageQueueId_t queue,
                  osThreadId_t thread, void (*on_event)(io_event_t event))
{
    (void)dev; (void)queue; (void)thread; (void)on_event;
}
void UartIo_SetRxPublish(uart_dev_t dev, uart_rx_publish_fn_t publish)
{
    if (dev < UART_DEV_COUNT) {
        s_sim.uart_rx_publish[dev] = publish;
    }
}
void UartIo_StartStream(uart_dev_t dev) { (void)dev; }
void UartIo_Irq(uart_dev_t dev) { (void)dev; }
void UartIo_DmaIrq(uart_dev_t dev) { (void)dev; }
io_status_t UartIo_RunTx(uart_dev_t dev, io_request_t *request)
{
    return (dev < UART_DEV_COUNT && request != NULL) ? IO_OK : IO_INVALID;
}
void UartIo_HandleTxMsg(uart_dev_t dev, const uart_msg_t *msg, uint32_t timeout)
{
    (void)dev; (void)msg; (void)timeout;
}
io_status_t UartIo_Enqueue(uart_dev_t dev, const void *data, uint16_t length)
{
    if (dev >= UART_DEV_COUNT || data == NULL || length == 0U || length > IO_UART_MAX_MESSAGE) {
        return IO_INVALID;
    }
    return IO_NOT_READY;
}
io_status_t UartIo_Transfer(uart_dev_t dev, const uint8_t *tx, uint8_t *rx_buf,
                             uint16_t length, uint32_t timeout)
{
    if (dev >= UART_DEV_COUNT || tx == NULL || rx_buf != NULL || length == 0U ||
        timeout == 0U || timeout == osWaitForever) {
        return IO_INVALID;
    }
    return IO_NOT_READY;
}
void UartIo_WriteBlocking(uart_dev_t dev, const void *data, uint16_t length)
{
    (void)dev; (void)data; (void)length;
}
void DmaIo_Irq(io_port_t *port) { (void)port; }
void SpiIo_BusyIrq(spi_radio_id_t radio) { (void)radio; }
void SpiIo_DmaIrq(spi_radio_id_t radio) { (void)radio; }
bool SpiIo_IsPowered(spi_radio_id_t radio) { (void)radio; return false; }
io_status_t SpiIo_Submit(osMessageQueueId_t queue, osThreadId_t thread,
                          const void *message, io_request_t *request)
{
    (void)queue;
    (void)thread;
    (void)message;
    (void)request;
    return IO_NOT_READY;
}

void IrqSim_RunTests(void);

void Sim_UnityPutchar(int ch)
{
    if (simUnityOutputLen + 1U < sizeof(simUnityOutput)) {
        simUnityOutput[simUnityOutputLen++] = (char)ch;
        simUnityOutput[simUnityOutputLen] = '\0';
    }
}

void setUp(void)
{
    Sim_Reset();
}

void tearDown(void)
{
}

void Sim_Halt(void);
int Sim_RunTests(void);
void Sim_ResetHandler(void);

__attribute__((section(".vectors"), used))
const uintptr_t sim_vectors[16] = {
    (uintptr_t)0x20020000UL,
    (uintptr_t)Sim_ResetHandler,
    (uintptr_t)Sim_Halt,
    (uintptr_t)Sim_Halt,
    0U, 0U, 0U, 0U, 0U, 0U, 0U,
    (uintptr_t)Sim_Halt,
    0U, 0U,
    (uintptr_t)Sim_Halt,
    (uintptr_t)Sim_Halt
};

void Sim_Halt(void)
{
    for (;;) {
        __NOP();
    }
}

void Sim_ResetHandler(void)
{
    (void)Sim_RunTests();
    Sim_Halt();
}

int Sim_RunTests(void)
{
    s_sim.halt_anchor = (uintptr_t)sim_vectors;
    simUnityOutputLen = 0U;
    simUnityOutput[0] = '\0';

    UNITY_BEGIN();
    RUN_TEST(Sim_TestGpioHalStubs);
    RUN_TEST(Sim_TestDebugUartProtocol);
    RUN_TEST(Sim_TestSx126xProtocol);
    RUN_TEST(Sim_TestAtProtocolViaCtrl);
    IrqSim_RunTests();
    int failures = UNITY_END();

    sil_test_result = failures;
    return failures;
}
