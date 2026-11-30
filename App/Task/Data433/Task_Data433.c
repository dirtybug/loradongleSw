#include "Task_Data433.h"
#include "AppAssert.h"
#include "../AtControl/Task_AtControl.h"
#include "../Radio433/Task_Radio433.h"
#include "../../Drivers/UartIo.h"

/* ============================================================================
 * Defines & local types
 * ========================================================================== */

#define DATA_433_STACK_SIZE    768U
#define DATA_433_TX_TIMEOUT    1000U
#define DATA_433_XFER_EVENTS   (IO_EVENT_RX_END | IO_EVENT_TX_END | IO_EVENT_ERROR)

typedef struct {
    osMessageQueueId_t queue;
    osThreadId_t thread;
    sx126x_data_mode_t mode;
} task_data433_ctx_t;

/* ============================================================================
 * Static variables
 * ========================================================================== */

static task_data433_ctx_t s_data433;

/* ============================================================================
 * Static function declarations
 * ========================================================================== */

static void Task_Data433_HandleMsg(const uart_msg_t *msg);

/* ============================================================================
 * Static functions
 * ========================================================================== */

static void Task_Data433_HandleMsg(const uart_msg_t *msg)
{
    switch (msg->cmd) {
    case UART_CMD_RX:
        Task_Data433_OnRx(msg);
        break;
    case UART_CMD_SET_MODE:
        s_data433.mode = (sx126x_data_mode_t)msg->mode;
        break;
    case UART_CMD_TX:
    case UART_CMD_TX_SYNC:
        UartIo_HandleTxMsg(UART_DEV_DATA_433, msg, DATA_433_TX_TIMEOUT);
        break;
    default:
        break;
    }
}

/* ============================================================================
 * Extern functions
 * ========================================================================== */

__WEAK void Task_Data433_OnRx(const uart_msg_t *message)
{
    APP_ASSERT(message != NULL);
    if (s_data433.mode == SX126X_DATA_OFF) {
        return;
    }
    if (s_data433.mode == SX126X_DATA_SOCKET) {
        if (!message->damaged && (message->length > 0U)) {
            sx126x_cmd_t cmd;
            Sx126x_BuildSendCmd(&cmd, message->data, message->length);
            (void)Task_Radio433_PostCommand(&cmd);
        }
        return;
    }
    Task_AtControl_HandleDataAt(SX126X_433, UART_DEV_DATA_433, message);
}

osStatus_t Task_Data433_Init(void)
{
    const osThreadAttr_t attributes = {
        .name = "DATA_433",
        .stack_size = DATA_433_STACK_SIZE
    };
    s_data433.mode = SX126X_DATA_OFF;
    s_data433.queue = osMessageQueueNew(UART_QUEUE_DEPTH, sizeof(uart_msg_t), NULL);
    APP_ASSERT(s_data433.queue != NULL);
    s_data433.thread = osThreadNew(Task_Data433_Task, NULL, &attributes);
    APP_ASSERT(s_data433.thread != NULL);
    UartIo_Init(UART_DEV_DATA_433, s_data433.queue, s_data433.thread, Task_Data433_Event);
    return osOK;
}

bool Task_Data433_Step(void)
{
    APP_ASSERT(s_data433.queue != NULL);
    uart_msg_t msg;
    osStatus_t status = osMessageQueueGet(s_data433.queue, &msg, NULL, 0U);
    if (status != osOK) {
        return false;
    }
    Task_Data433_HandleMsg(&msg);
    return true;
}

void Task_Data433_Task(void *argument)
{
    (void)argument;
    UartIo_StartStream(UART_DEV_DATA_433);
    for (;;) {
        uart_msg_t msg;
        osStatus_t status = osMessageQueueGet(s_data433.queue, &msg, NULL, osWaitForever);
        if (status == osOK) {
            Task_Data433_HandleMsg(&msg);
        }
    }
}

void Task_Data433_Event(io_event_t event)
{
    APP_ASSERT(s_data433.thread != NULL);
    (void)osThreadFlagsSet(s_data433.thread, (uint32_t)event);
}

void Task_Data433_UartIrq(void) { UartIo_Irq(UART_DEV_DATA_433); }
void Task_Data433_DmaIrq(void)  { UartIo_DmaIrq(UART_DEV_DATA_433); }

void Task_Data433_SetMode(sx126x_data_mode_t mode)
{
    APP_ASSERT(s_data433.queue != NULL);
    uart_msg_t msg;
    msg.cmd = UART_CMD_SET_MODE;
    msg.mode = (uint8_t)mode;
    (void)osMessageQueuePut(s_data433.queue, &msg, 0U, 0U);
}

io_status_t Task_Data433_RunTx(io_request_t *request)
{
    APP_ASSERT((request != NULL) && (request->tx != NULL) &&
               (request->length > 0U) && (request->timeout > 0U));
    if ((request == NULL) || (request->tx == NULL) ||
        (request->length == 0U) || (request->timeout == 0U)) {
        return IO_INVALID;
    }
    uint32_t start = osKernelGetTickCount();
    (void)osThreadFlagsClear(DATA_433_XFER_EVENTS);
    uint32_t irq = __get_PRIMASK();
    __disable_irq();
    UartIo_Start(UART_DEV_DATA_433, request);
    __set_PRIMASK(irq);

    io_status_t result = IO_OK;
    for (;;) {
        uint32_t elapsed = osKernelGetTickCount() - start;
        uint32_t rem = 0U;
        if (elapsed < request->timeout) {
            rem = request->timeout - elapsed;
        }
        uint32_t flags = osThreadFlagsWait(IO_EVENT_TX_END | IO_EVENT_ERROR, osFlagsWaitAny, rem);
        if (flags == osFlagsErrorTimeout || flags == osFlagsErrorResource) {
            result = IO_TIMEOUT;
            break;
        }
        if ((flags & (osFlagsError | IO_EVENT_ERROR)) != 0U) {
            result = IO_HARDWARE_ERROR;
            break;
        }
        if ((flags & IO_EVENT_TX_END) != 0U) {
            uint32_t cur_flags = osThreadFlagsGet();
            if ((cur_flags & IO_EVENT_ERROR) != 0U) {
                result = IO_HARDWARE_ERROR;
            } else {
                result = IO_OK;
            }
            break;
        }
    }

    irq = __get_PRIMASK();
    __disable_irq();
    UartIo_Stop(UART_DEV_DATA_433);
    __set_PRIMASK(irq);
    return result;
}

io_status_t Task_Data433_Enqueue(const void *data, uint16_t length)
{
    return UartIo_Enqueue(UART_DEV_DATA_433, data, length);
}

io_status_t Task_Data433_Transfer(const uint8_t *tx, uint8_t *rx_buf, uint16_t length, uint32_t timeout)
{
    return UartIo_Transfer(UART_DEV_DATA_433, tx, rx_buf, length, timeout);
}
