/* Build-only wrapper around the existing production startup. */
#define osKernelStart HwMain_KernelStart
#include "../../../Core/Src/main.c"
#undef osKernelStart
extern osStatus_t osKernelStart(void);

#include "Protocol/DebugUart/DebugUart.h"
#include "Protocol/Sx126x/Sx126x.h"
#include <string.h>

/* ============================================================================
 * Defines & local types
 * ========================================================================== */

enum { TIMEOUT_TICKS = 30, NORMAL_TICKS = 100, UART_RX = 1, DMA_DAMAGED = 2, DMA_VALID = 4 };
enum { NOT_RUN, PASS, FAIL };
enum { HW_CHECK_COUNT = 16, IRQ_GROUP_SIZE = 3, IRQ_GROUP_DMA = 0, IRQ_GROUP_UART = 3 };

typedef struct {
    unsigned verdict;
    io_status_t status;
    uint32_t elapsed;
} hw_check_t;

typedef struct {
    const char *cmd;
    bool expect_ok;
} ctrl_case_t;

typedef struct {
    osThreadId_t test_thread;
    unsigned rx_match;
} hw_main_ctx_t;

/* ============================================================================
 * Static variables
 * ========================================================================== */

volatile hw_check_t lora_hw_results[HW_CHECK_COUNT];
static hw_main_ctx_t s_hw;
static const uint8_t probe[] = {0xA7, 0x5C, 0xF1, 0x39};
static const IRQn_Type completion_irqs[] = {
    DMA1_Channel1_IRQn, DMA1_Channel2_3_IRQn, DMA1_Ch4_7_DMA2_Ch1_5_DMAMUX1_OVR_IRQn,
    USART1_IRQn, USART2_LPUART2_IRQn, USART3_4_5_6_LPUART1_IRQn
};

/* ============================================================================
 * Static function declarations
 * ========================================================================== */

static void HwMain_Record(unsigned index, io_status_t status, uint32_t elapsed, bool passed);
static void HwMain_RecordOk(unsigned index, bool passed);
static void HwMain_RecordTimeout(unsigned index, io_status_t status, uint32_t start);
static void HwMain_SetCompletionIrqs(unsigned base, bool enabled);
static bool HwMain_CtrlCheckList(const ctrl_case_t *cases, size_t count);
static void HwMain_TestRadio(unsigned index, sx126x_id_t radio);
static void HwMain_FinishProbe(unsigned index, io_status_t status, uint32_t start,
                         uint32_t mask, uint32_t expected);
static void HwMain_UartProbe(unsigned index);
static void HwMain_DmaRxProbe(unsigned index, const uint8_t *data, uint16_t length, uint32_t expected);
static void HwMain_RunTests(void *argument);

/* ============================================================================
 * Static functions
 * ========================================================================== */

static void HwMain_Record(unsigned index, io_status_t status, uint32_t elapsed, bool passed)
{
    lora_hw_results[index].status = status;
    lora_hw_results[index].elapsed = elapsed;
    lora_hw_results[index].verdict = passed ? PASS : FAIL;
}

static void HwMain_RecordOk(unsigned index, bool passed)
{
    HwMain_Record(index, passed ? IO_OK : IO_HARDWARE_ERROR, 0U, passed);
}

static void HwMain_RecordTimeout(unsigned index, io_status_t status, uint32_t start)
{
    uint32_t elapsed = osKernelGetTickCount() - start;
    bool ok = status == IO_TIMEOUT && elapsed >= TIMEOUT_TICKS - 1U &&
              elapsed <= TIMEOUT_TICKS + 10U;
    HwMain_Record(index, status, elapsed, ok);
}

static void HwMain_SetCompletionIrqs(unsigned base, bool enabled)
{
    for (unsigned i = 0U; i < IRQ_GROUP_SIZE; ++i) {
        if (enabled) {
            NVIC_EnableIRQ(completion_irqs[base + i]);
        } else {
            NVIC_DisableIRQ(completion_irqs[base + i]);
        }
    }
}

static bool HwMain_CtrlCheckList(const ctrl_case_t *cases, size_t count)
{
    for (size_t i = 0U; i < count; ++i) {
        const char *resp = Task_AtControl_Execute(cases[i].cmd);
        const char *expected = cases[i].expect_ok ? "OK\r\n" : "ERROR\r\n";
        if (resp == NULL || strcmp(resp, expected) != 0) {
            return false;
        }
    }
    return true;
}

static void HwMain_TestRadio(unsigned index, sx126x_id_t radio)
{
    sx126x_chip_status_t chip;
    sx126x_status_t rstat = Sx126x_SetPower(radio, true);
    if (rstat == SX126X_OK) {
        rstat = Sx126x_GetStatus(radio, &chip);
    }
    HwMain_RecordOk(index, rstat == SX126X_OK);
    if (rstat != SX126X_OK) {
        return;
    }

    const uint8_t tx[] = { SX126X_CMD_GET_STATUS, 0U };
    uint8_t rx[sizeof(tx)] = { 0U };
    HwMain_SetCompletionIrqs(IRQ_GROUP_DMA, false);
    uint32_t start = osKernelGetTickCount();
    io_status_t status = (radio == SX126X_433)
        ? Task_Radio433_Transfer(tx, rx, sizeof(tx), TIMEOUT_TICKS)
        : Task_Radio868_Transfer(tx, rx, sizeof(tx), TIMEOUT_TICKS);
    HwMain_SetCompletionIrqs(IRQ_GROUP_DMA, true);
    HwMain_RecordTimeout(index + 1U, status, start);

    HwMain_RecordOk(index + 2U, Sx126x_GetStatus(radio, &chip) == SX126X_OK);
}

static void HwMain_FinishProbe(unsigned index, io_status_t status, uint32_t start,
                         uint32_t mask, uint32_t expected)
{
    if (status == IO_OK) {
        uint32_t flags = osThreadFlagsWait(mask, osFlagsWaitAny, NORMAL_TICKS);
        if (flags == osFlagsErrorTimeout) {
            status = IO_TIMEOUT;
        } else if (flags != expected) {
            status = IO_HARDWARE_ERROR;
        }
    }
    HwMain_Record(index, status, osKernelGetTickCount() - start, status == IO_OK);
}

static void HwMain_UartProbe(unsigned index)
{
    (void)osThreadFlagsClear(UART_RX);
    uint32_t start = osKernelGetTickCount();
    HwMain_FinishProbe(index, Task_DebugLog_Transfer(probe, NULL, sizeof(probe), NORMAL_TICKS),
                 start, UART_RX, UART_RX);
}

static void HwMain_DmaRxProbe(unsigned index, const uint8_t *data, uint16_t length, uint32_t expected)
{
    (void)osThreadFlagsClear(DMA_DAMAGED | DMA_VALID);
    uint32_t start = osKernelGetTickCount();
    HwMain_FinishProbe(index, Task_Data433_Transfer(data, NULL, length, NORMAL_TICKS),
                 start, DMA_DAMAGED | DMA_VALID, expected);
}

static void HwMain_RunTests(void *argument)
{
    (void)argument;
    (void)osDelay(100);
    HwMain_UartProbe(0);
    HwMain_SetCompletionIrqs(IRQ_GROUP_UART, false);
    uint32_t start = osKernelGetTickCount();
    io_status_t status = Task_DebugLog_Transfer(probe, NULL, sizeof(probe), TIMEOUT_TICKS);
    HwMain_SetCompletionIrqs(IRQ_GROUP_UART, true);
    HwMain_RecordTimeout(1, status, start);
    (void)osThreadFlagsClear(UART_RX);
    start = osKernelGetTickCount();
    uint32_t flags = osThreadFlagsWait(UART_RX, osFlagsWaitAny, TIMEOUT_TICKS);
    status = flags == osFlagsErrorTimeout ? IO_TIMEOUT : IO_HARDWARE_ERROR;
    HwMain_RecordTimeout(2, status, start);
    HwMain_UartProbe(3);

    HwMain_TestRadio(4, SX126X_433);
    HwMain_TestRadio(7, SX126X_868);

    uint8_t excess[UART_RX_DMA_CAPACITY + 16];
    memset(excess, 0x55, sizeof(excess));
    HwMain_DmaRxProbe(10, excess, sizeof(excess), DMA_DAMAGED);
    HwMain_DmaRxProbe(11, probe, sizeof(probe), DMA_VALID);

    /* PIL AT commands through CTRL exercising SYS, SX1268 (433), and SX1262 (868) */
    static const ctrl_case_t ctrl_cases[] = {
        { "AT", true },
        { "AT+LED=1", true },
        { "AT+LED=0", true },
        { "AT+433FREQ=433920000", true },
        { "AT+433SYNC=0x3444", true },
        { "AT+868FREQ=868300000", true },
        { "AT+868SYNC=0x3444", true },
        { "AT+UNKNOWN", false }
    };

    HwMain_RecordOk(12, HwMain_CtrlCheckList(ctrl_cases, 3U));
    HwMain_RecordOk(13, HwMain_CtrlCheckList(&ctrl_cases[3], 2U));
    HwMain_RecordOk(14, HwMain_CtrlCheckList(&ctrl_cases[5], 3U));

    char fmt_buf[16];
    HwMain_RecordOk(15, DebugUart_Format(fmt_buf, sizeof(fmt_buf), "D:%d,%X", -7, 0xABU) == 7 &&
              memcmp(fmt_buf, "D:-7,AB", 7U) == 0);

    for (unsigned i = 0U; i < HW_CHECK_COUNT; ++i) {
        (void)DebugUart_Printf("T%u %u %u %u\r\n", i, lora_hw_results[i].verdict,
                                (unsigned)lora_hw_results[i].status,
                                (unsigned)lora_hw_results[i].elapsed);
    }
}

/* ============================================================================
 * Extern functions
 * ========================================================================== */

void Task_DebugLog_OnRx(const uart_msg_t *message)
{
    if (message->damaged) {
        s_hw.rx_match = 0U;
        return;
    }
    for (uint16_t i = 0U; i < message->length; ++i) {
        uint8_t byte = message->data[i];
        if (byte == probe[s_hw.rx_match]) {
            if (++s_hw.rx_match == sizeof(probe)) {
                s_hw.rx_match = 0U;
                (void)osThreadFlagsSet(s_hw.test_thread, UART_RX);
            }
        } else {
            s_hw.rx_match = byte == probe[0] ? 1U : 0U;
        }
    }
}

void Task_Data433_OnRx(const uart_msg_t *message)
{
    if (message->damaged && message->length == 0U) {
        (void)osThreadFlagsSet(s_hw.test_thread, DMA_DAMAGED);
    } else if (!message->damaged && message->length == sizeof(probe) &&
               memcmp(message->data, probe, sizeof(probe)) == 0) {
        (void)osThreadFlagsSet(s_hw.test_thread, DMA_VALID);
    }
}

osStatus_t HwMain_KernelStart(void)
{
    const osThreadAttr_t attr = { .name = "LORA_HW_TEST", .stack_size = 2048 };
    s_hw.test_thread = osThreadNew(HwMain_RunTests, NULL, &attr);
    return s_hw.test_thread == NULL ? osErrorNoMemory : osKernelStart();
}
