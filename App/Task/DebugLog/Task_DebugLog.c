#include "Task_DebugLog.h"
#include "AppAssert.h"
#include "../../Drivers/UartIo.h"
#include "../../Protocol/DebugUart/DebugUart.h"

/* ============================================================================
 * Defines & local types
 * ========================================================================== */

#define DEBUG_LOG_STACK_SIZE    1536U
#define DEBUG_LOG_TX_TIMEOUT    1000U

typedef struct {
    osMessageQueueId_t queue;
    osThreadId_t thread;
} task_debug_log_ctx_t;

/* ============================================================================
 * Static variables
 * ========================================================================== */

static task_debug_log_ctx_t s_debug_log;

/* ============================================================================
 * Static function declarations
 * ========================================================================== */

static bool Task_DebugLog_Sink(const char *data, uint16_t length);
#if defined(LORA_DEBUG)
static bool Task_DebugLog_PanicSink(const char *data, uint16_t length);
#endif

/* ============================================================================
 * Static functions
 * ========================================================================== */

static bool Task_DebugLog_Sink(const char *data, uint16_t length)
{
    uint32_t ipsr = __get_IPSR();
    uint32_t primask = __get_PRIMASK();
    osKernelState_t state = osKernelGetState();
    if ((ipsr != 0U) || (primask != 0U) || (state != osKernelRunning)) {
        return false;
    }
    return Task_DebugLog_Enqueue(data, length) == IO_OK;
}

#if defined(LORA_DEBUG)
static bool Task_DebugLog_PanicSink(const char *data, uint16_t length)
{
    UartIo_WriteBlocking(UART_DEV_DEBUG_LOG, data, length);
    return true;
}
#endif

/* ============================================================================
 * Extern functions
 * ========================================================================== */

__WEAK void Task_DebugLog_OnRx(const uart_msg_t *message)
{
    (void)message;
}

osStatus_t Task_DebugLog_Init(void)
{
    const osThreadAttr_t attributes = {
        .name = "DEBUG_LOG",
        .stack_size = DEBUG_LOG_STACK_SIZE
    };
    DebugUart_SetSink(Task_DebugLog_Sink);
#if defined(LORA_DEBUG)
    DebugUart_SetPanicSink(Task_DebugLog_PanicSink);
#endif
    s_debug_log.queue = osMessageQueueNew(UART_QUEUE_DEPTH, sizeof(uart_msg_t), NULL);
    APP_ASSERT(s_debug_log.queue != NULL);
    s_debug_log.thread = osThreadNew(Task_DebugLog_Task, NULL, &attributes);
    APP_ASSERT(s_debug_log.thread != NULL);
    UartIo_Init(UART_DEV_DEBUG_LOG, s_debug_log.queue, s_debug_log.thread, Task_DebugLog_Event);
    return osOK;
}

void Task_DebugLog_Task(void *argument)
{
    (void)argument;
    UartIo_StartStream(UART_DEV_DEBUG_LOG);
    (void)DebugUart_Printf("LoRa_DualBand RTX ready\r\n");
    for (;;) {
        uart_msg_t msg;
        osStatus_t status = osMessageQueueGet(s_debug_log.queue, &msg, NULL, osWaitForever);
        if (status == osOK) {
            if (msg.cmd == UART_CMD_RX) {
                Task_DebugLog_OnRx(&msg);
            } else if ((msg.cmd == UART_CMD_TX) || (msg.cmd == UART_CMD_TX_SYNC)) {
                UartIo_HandleTxMsg(UART_DEV_DEBUG_LOG, &msg, DEBUG_LOG_TX_TIMEOUT);
            }
        }
    }
}

void Task_DebugLog_Event(io_event_t event)
{
    APP_ASSERT(s_debug_log.thread != NULL);
    (void)osThreadFlagsSet(s_debug_log.thread, (uint32_t)event);
}

void Task_DebugLog_UartIrq(void) { UartIo_Irq(UART_DEV_DEBUG_LOG); }

io_status_t Task_DebugLog_Enqueue(const void *data, uint16_t length)
{
    return UartIo_Enqueue(UART_DEV_DEBUG_LOG, data, length);
}

io_status_t Task_DebugLog_Transfer(const uint8_t *tx, uint8_t *rx_buf, uint16_t length, uint32_t timeout)
{
    return UartIo_Transfer(UART_DEV_DEBUG_LOG, tx, rx_buf, length, timeout);
}
