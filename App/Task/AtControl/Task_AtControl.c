#include "Task_AtControl.h"
#include "AppAssert.h"
#include "../Radio433/Task_Radio433.h"
#include "../Radio868/Task_Radio868.h"
#include "../../Drivers/GpioIo.h"
#include "../../Drivers/UartIo.h"
#include <string.h>

/* ============================================================================
 * Defines & local types
 * ========================================================================== */

#define AT_CONTROL_STACK_SIZE    1024U
#define AT_CONTROL_QUEUE_DEPTH   6U
#define AT_CONTROL_TX_TIMEOUT    1000U
#define AT_EVENT_DIRECT_DONE     (1U << 8)

typedef enum {
    AT_CTRL_MSG_UART_RX = 0,
    AT_CTRL_MSG_RADIO_REPLY
} at_ctrl_msg_type_t;

typedef union {
    uart_msg_t uart;
    sx126x_reply_t radio_reply;
} at_ctrl_msg_data_t;

typedef struct {
    at_ctrl_msg_type_t type;
    at_ctrl_msg_data_t data;
} at_ctrl_msg_t;

typedef struct {
    osMessageQueueId_t queue;
    osThreadId_t thread;
    volatile osThreadId_t direct_waiter;
    at_target_t pending_target;
    at_reply_src_t pending_source;
    uint32_t pending_start;
    uint8_t expected_mask;
    uint8_t received_mask;
    at_ctrl_msg_t isr_msg;
    sx126x_reply_t replies[SX126X_COUNT];
    char reply[AT_MAX_REPLY];
} task_at_control_ctx_t;

/* ============================================================================
 * Static variables
 * ========================================================================== */

static task_at_control_ctx_t s_at;

/* ============================================================================
 * Static function declarations
 * ========================================================================== */

static bool Task_AtControl_PublishUartRx(const uart_msg_t *message);
static void Task_AtControl_SendUart(const char *data, size_t len);
static void Task_AtControl_DeliverReply(at_reply_src_t source, const char *data, size_t len);
static void Task_AtControl_HandleRadioReply(const sx126x_reply_t *reply);
static void Task_AtControl_HandleUartRx(const uart_msg_t *rx_msg);
static void Task_AtControl_HandleMsg(const at_ctrl_msg_t *msg);

/* ============================================================================
 * Static functions
 * ========================================================================== */

static bool Task_AtControl_PublishUartRx(const uart_msg_t *message)
{
    APP_ASSERT((message != NULL) && (s_at.queue != NULL));
    s_at.isr_msg.type = AT_CTRL_MSG_UART_RX;
    s_at.isr_msg.data.uart = *message;
    osStatus_t st = osMessageQueuePut(s_at.queue, &s_at.isr_msg, 0U, 0U);
    return (st == osOK);
}

static void Task_AtControl_SendUart(const char *data, size_t len)
{
    io_request_t tx_req = {
        .operation = IO_OP_TRANSFER,
        .tx = (const uint8_t *)data,
        .length = (uint16_t)len,
        .timeout = AT_CONTROL_TX_TIMEOUT
    };
    (void)UartIo_RunTx(UART_DEV_AT_CONTROL, &tx_req);
}

static void Task_AtControl_DeliverReply(at_reply_src_t source, const char *data, size_t len)
{
    if (source == AT_SRC_DIRECT) {
        osThreadId_t waiter = s_at.direct_waiter;
        if (waiter != NULL) {
            (void)osThreadFlagsSet(waiter, AT_EVENT_DIRECT_DONE);
        }
        return;
    }
    if (len == 0U) {
        return;
    }
    if (source == AT_SRC_CTRL) {
        Task_AtControl_SendUart(data, len);
    } else {
        uart_dev_t dev = UART_DEV_DATA_433;
        if (source == AT_SRC_DATA_868) {
            dev = UART_DEV_DATA_868;
        }
        (void)UartIo_Enqueue(dev, data, (uint16_t)len);
    }
}

static void Task_AtControl_HandleRadioReply(const sx126x_reply_t *reply)
{
    if ((reply->radio >= SX126X_COUNT) || (s_at.expected_mask == 0U)) {
        return;
    }
    s_at.replies[reply->radio] = *reply;
    s_at.received_mask |= (uint8_t)(1U << (uint8_t)reply->radio);
    if ((s_at.received_mask & s_at.expected_mask) != s_at.expected_mask) {
        return;
    }
    at_target_t target = s_at.pending_target;
    at_reply_src_t source = s_at.pending_source;
    s_at.expected_mask = 0U;
    s_at.received_mask = 0U;

    size_t len = At_FormatRadioReply(target, s_at.replies, s_at.reply, sizeof(s_at.reply));
    Task_AtControl_DeliverReply(source, s_at.reply, len);
}

static void Task_AtControl_HandleUartRx(const uart_msg_t *rx_msg)
{
    if (rx_msg->damaged) {
        Task_AtControl_SendUart("ERROR\r\n", 7U);
        return;
    }
    size_t len = At_Process(rx_msg->data, rx_msg->length, AT_SRC_CTRL,
                            s_at.reply, sizeof(s_at.reply));
    if (len > 0U) {
        Task_AtControl_SendUart(s_at.reply, len);
    }
}

static void Task_AtControl_HandleMsg(const at_ctrl_msg_t *msg)
{
    if (msg->type == AT_CTRL_MSG_RADIO_REPLY) {
        Task_AtControl_HandleRadioReply(&msg->data.radio_reply);
    } else if (msg->type == AT_CTRL_MSG_UART_RX) {
        Task_AtControl_HandleUartRx(&msg->data.uart);
    }
}

/* ============================================================================
 * Extern functions
 * ========================================================================== */

osStatus_t Task_AtControl_Init(void)
{
    const osThreadAttr_t attributes = {
        .name = "AT_CONTROL",
        .stack_size = AT_CONTROL_STACK_SIZE
    };
    (void)memset(&s_at, 0, sizeof(s_at));
    s_at.queue = osMessageQueueNew(AT_CONTROL_QUEUE_DEPTH, sizeof(at_ctrl_msg_t), NULL);
    APP_ASSERT(s_at.queue != NULL);
    s_at.thread = osThreadNew(Task_AtControl_Task, NULL, &attributes);
    APP_ASSERT(s_at.thread != NULL);
    UartIo_Init(UART_DEV_AT_CONTROL, NULL, s_at.thread, Task_AtControl_Event);
    UartIo_SetRxPublish(UART_DEV_AT_CONTROL, Task_AtControl_PublishUartRx);
    return osOK;
}

bool Task_AtControl_Step(void)
{
    APP_ASSERT(s_at.queue != NULL);
    at_ctrl_msg_t msg;
    osStatus_t get_st = osMessageQueueGet(s_at.queue, &msg, NULL, 0U);
    if (get_st != osOK) {
        return false;
    }
    Task_AtControl_HandleMsg(&msg);
    return true;
}

const char *Task_AtControl_LastReply(void)
{
    if (s_at.reply[0] != '\0') {
        return s_at.reply;
    }
    return NULL;
}

void Task_AtControl_Task(void *argument)
{
    (void)argument;
    UartIo_StartStream(UART_DEV_AT_CONTROL);
    for (;;) {
        uint32_t wait_ms = osWaitForever;
        if (s_at.expected_mask != 0U) {
            uint32_t elapsed = osKernelGetTickCount() - s_at.pending_start;
            if (elapsed < AT_CONTROL_TX_TIMEOUT) {
                wait_ms = AT_CONTROL_TX_TIMEOUT - elapsed;
            } else {
                wait_ms = 0U;
            }
        }
        at_ctrl_msg_t msg;
        osStatus_t get_st = osMessageQueueGet(s_at.queue, &msg, NULL, wait_ms);
        if (get_st == osOK) {
            Task_AtControl_HandleMsg(&msg);
        }
        if (s_at.expected_mask != 0U) {
            uint32_t elapsed = osKernelGetTickCount() - s_at.pending_start;
            if (elapsed >= AT_CONTROL_TX_TIMEOUT) {
                s_at.expected_mask = 0U;
                s_at.received_mask = 0U;
                Task_AtControl_DeliverReply(s_at.pending_source, "ERROR\r\n", 7U);
            }
        }
    }
}

void Task_AtControl_Event(io_event_t event)
{
    APP_ASSERT(s_at.thread != NULL);
    (void)osThreadFlagsSet(s_at.thread, (uint32_t)event);
}

void Task_AtControl_UartIrq(void) { UartIo_Irq(UART_DEV_AT_CONTROL); }
void Task_AtControl_DmaIrq(void)  { UartIo_DmaIrq(UART_DEV_AT_CONTROL); }

void Task_AtControl_SetLed(bool on)         { GpioIo_Write(GPIO_MCU_LED, on); }
bool Task_AtControl_GetLed(void)            { return GpioIo_ReadOutput(GPIO_MCU_LED); }
bool Task_AtControl_IsUsbSuspended(void)    { return GpioIo_Read(GPIO_USB_SUSP); }
bool Task_AtControl_IsUsbPowerEnabled(void) { return !GpioIo_Read(GPIO_USB_PWREN_N); }

bool Task_AtControl_SendRadioCmd(at_target_t target, at_reply_src_t source,
                                 const sx126x_cmd_t *cmd)
{
    APP_ASSERT(cmd != NULL);
    if (s_at.expected_mask != 0U) {
        return false;
    }
    uint8_t mask = 0U;
    if ((target == AT_TARGET_433) || (target == AT_TARGET_ALL)) {
        mask |= (uint8_t)(1U << (uint8_t)SX126X_433);
    }
    if ((target == AT_TARGET_868) || (target == AT_TARGET_ALL)) {
        mask |= (uint8_t)(1U << (uint8_t)SX126X_868);
    }
    s_at.pending_target = target;
    s_at.pending_source = source;
    s_at.pending_start = 0U;
    if (s_at.thread != NULL) {
        s_at.pending_start = osKernelGetTickCount();
    }
    s_at.received_mask = 0U;
    s_at.expected_mask = mask;

    bool ok = true;
    if ((mask & (uint8_t)(1U << (uint8_t)SX126X_433)) != 0U) {
        ok = Task_Radio433_PostCommand(cmd);
    }
    if (ok && ((mask & (uint8_t)(1U << (uint8_t)SX126X_868)) != 0U)) {
        ok = Task_Radio868_PostCommand(cmd);
    }
    if (!ok) {
        s_at.expected_mask = 0U;
        s_at.received_mask = 0U;
    }
    return ok;
}

void Task_AtControl_PostRadioReply(const sx126x_reply_t *reply)
{
    APP_ASSERT((reply != NULL) && (reply->radio < SX126X_COUNT) && (s_at.queue != NULL));
    at_ctrl_msg_t msg;
    msg.type = AT_CTRL_MSG_RADIO_REPLY;
    msg.data.radio_reply = *reply;
    (void)osMessageQueuePut(s_at.queue, &msg, 0U, 0U);
}

const char *Task_AtControl_Execute(const char *command)
{
    APP_ASSERT(command != NULL);
    s_at.reply[0] = '\0';
    if (s_at.thread != NULL) {
        (void)osThreadFlagsClear(AT_EVENT_DIRECT_DONE);
        s_at.direct_waiter = osThreadGetId();
    }
    size_t len = At_Process((const uint8_t *)command, strlen(command), AT_SRC_DIRECT,
                            s_at.reply, sizeof(s_at.reply));
    if ((len == 0U) && (s_at.thread != NULL) &&
        ((s_at.expected_mask != 0U) || (s_at.reply[0] != '\0'))) {
        uint32_t flags = osThreadFlagsWait(AT_EVENT_DIRECT_DONE, osFlagsWaitAny,
                                           AT_CONTROL_TX_TIMEOUT);
        s_at.direct_waiter = NULL;
        if ((flags & osFlagsError) != 0U) {
            return NULL;
        }
    } else {
        s_at.direct_waiter = NULL;
    }
    if (s_at.reply[0] != '\0') {
        return s_at.reply;
    }
    return NULL;
}

void Task_AtControl_HandleDataAt(sx126x_id_t radio, uart_dev_t dev, const uart_msg_t *message)
{
    APP_ASSERT((radio < SX126X_COUNT) && (message != NULL));
    if (message->damaged) {
        (void)UartIo_Enqueue(dev, "ERROR\r\n", 7U);
        return;
    }
    char data_reply[AT_MAX_REPLY];
    at_reply_src_t src = AT_SRC_DATA_433;
    if (radio == SX126X_868) {
        src = AT_SRC_DATA_868;
    }
    size_t len = At_Process(message->data, message->length, src, data_reply, sizeof(data_reply));
    if (len > 0U) {
        (void)UartIo_Enqueue(dev, data_reply, (uint16_t)len);
    }
}
