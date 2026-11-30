#include "Task_Radio868.h"
#include "AppAssert.h"
#include "../AtControl/Task_AtControl.h"
#include "../Data868/Task_Data868.h"
#include "../Mesh/Task_Mesh.h"
#include "../../Drivers/SpiIo.h"

/* ============================================================================
 * Defines & local types
 * ========================================================================== */

#define RADIO_868_STACK_SIZE   1024U
#define RADIO_868_QUEUE_DEPTH  4U
#define RADIO_868_XFER_EVENTS  (IO_EVENT_RX_END | IO_EVENT_TX_END | IO_EVENT_ERROR)

typedef enum {
    RADIO868_CMD_SX126X = 0,
    RADIO868_CMD_IO_REQUEST
} radio868_cmd_t;

typedef union {
    io_request_t *io_req;
    sx126x_cmd_t cmd;
} radio868_payload_t;

typedef struct {
    radio868_cmd_t type;
    radio868_payload_t u;
} radio868_msg_t;

typedef struct {
    osMessageQueueId_t queue;
    osThreadId_t thread;
} task_radio868_ctx_t;

/* ============================================================================
 * Static function declarations
 * ========================================================================== */

static sx126x_status_t Task_Radio868_ToSxStatus(io_status_t st);
static sx126x_status_t Task_Radio868_SxTransfer(sx126x_id_t radio, const uint8_t *tx, uint8_t *rx,
                                                uint16_t length, uint32_t timeout);
static sx126x_status_t Task_Radio868_SxSetPower(sx126x_id_t radio, bool enable);
static sx126x_status_t Task_Radio868_SxSetRfSwitch(sx126x_id_t radio, sx126x_rf_mode_t mode);
static io_status_t Task_Radio868_WaitTransfer(const io_request_t *request, uint32_t start);
static bool Task_Radio868_InOwnThread(void);
static io_status_t Task_Radio868_SubmitIo(io_request_t *request);
static void Task_Radio868_ExecCmd(const sx126x_cmd_t *cmd);
static void Task_Radio868_HandleDio(void);

/* ============================================================================
 * Static variables
 * ========================================================================== */

static const sx126x_transport_t radio868_transport = {
    .transfer         = Task_Radio868_SxTransfer,
    .set_power        = Task_Radio868_SxSetPower,
    .set_rf_switch    = Task_Radio868_SxSetRfSwitch,
    .is_usb_suspended = Task_AtControl_IsUsbSuspended
};

static task_radio868_ctx_t s_radio868;

/* ============================================================================
 * Static functions
 * ========================================================================== */

static sx126x_status_t Task_Radio868_ToSxStatus(io_status_t st)
{
    static const sx126x_status_t map[7] = {
        SX126X_OK, SX126X_INVALID, SX126X_NOT_READY, SX126X_TIMEOUT,
        SX126X_HW_ERROR, SX126X_HW_ERROR, SX126X_BUSY
    };
    if ((uint32_t)st < 7U) {
        return map[st];
    }
    return SX126X_HW_ERROR;
}

static sx126x_status_t Task_Radio868_SxTransfer(sx126x_id_t radio, const uint8_t *tx, uint8_t *rx,
                                                uint16_t length, uint32_t timeout)
{
    (void)radio;
    return Task_Radio868_ToSxStatus(Task_Radio868_Transfer(tx, rx, length, timeout));
}

static sx126x_status_t Task_Radio868_SxSetPower(sx126x_id_t radio, bool enable)
{
    (void)radio;
    return Task_Radio868_ToSxStatus(Task_Radio868_SetPower(enable));
}

static sx126x_status_t Task_Radio868_SxSetRfSwitch(sx126x_id_t radio, sx126x_rf_mode_t mode)
{
    (void)radio;
    return Task_Radio868_ToSxStatus(Task_Radio868_SetRfSwitch((rf_switch_mode_t)mode));
}

static io_status_t Task_Radio868_WaitTransfer(const io_request_t *request, uint32_t start)
{
    uint32_t pending = IO_EVENT_RX_END | IO_EVENT_TX_END;
    while (pending != 0U) {
        uint32_t elapsed = osKernelGetTickCount() - start;
        uint32_t remaining = 0U;
        if (elapsed < request->timeout) {
            remaining = request->timeout - elapsed;
        }
        uint32_t flags = osThreadFlagsWait(pending | IO_EVENT_ERROR, osFlagsWaitAny, remaining);
        if (flags == osFlagsErrorTimeout || flags == osFlagsErrorResource) {
            return IO_TIMEOUT;
        }
        if ((flags & (osFlagsError | IO_EVENT_ERROR)) != 0U) {
            return IO_HARDWARE_ERROR;
        }
        pending &= ~flags;
    }
    uint32_t cur_flags = osThreadFlagsGet();
    if ((cur_flags & IO_EVENT_ERROR) != 0U) {
        return IO_HARDWARE_ERROR;
    }
    return IO_OK;
}

static bool Task_Radio868_InOwnThread(void)
{
    return (s_radio868.thread != NULL) && (osThreadGetId() == s_radio868.thread);
}

static io_status_t Task_Radio868_SubmitIo(io_request_t *request)
{
    radio868_msg_t msg;
    msg.type = RADIO868_CMD_IO_REQUEST;
    msg.u.io_req = request;
    return SpiIo_Submit(s_radio868.queue, s_radio868.thread, &msg, request);
}

static void Task_Radio868_ExecCmd(const sx126x_cmd_t *cmd)
{
    sx126x_reply_t reply;
    Sx126x_ExecCmd(SX126X_868, cmd, &reply);
    if ((cmd->op == SX126X_OP_DATA) || (cmd->op == SX126X_OP_PWR)) {
        Task_Data868_SetMode(reply.data_mode);
    }
    if (cmd->notify_reply) {
        Task_AtControl_PostRadioReply(&reply);
    }
}

static void Task_Radio868_HandleDio(void)
{
    sx126x_packet_t pkt;
    bool rx_ready = false;
    sx126x_status_t st = Sx126x_ProcessIrq(SX126X_868, &pkt, &rx_ready);
    if ((st != SX126X_OK) || !rx_ready || (pkt.length == 0U)) {
        return;
    }
    (void)Task_Data868_Enqueue(pkt.data, pkt.length);
    sx126x_mesh_route_t route = Sx126x_GetMeshRoute();
    if ((route == SX126X_MESH_868) || (route == SX126X_MESH_DUAL)) {
        (void)Task_Mesh_Enqueue(pkt.data, pkt.length);
    }
}

/* ============================================================================
 * Extern functions
 * ========================================================================== */

osStatus_t Task_Radio868_Init(void)
{
    const osThreadAttr_t attributes = {
        .name = "RADIO_868",
        .stack_size = RADIO_868_STACK_SIZE
    };
    SpiIo_Init(SPI_RADIO_868, Task_Radio868_Event);
    Sx126x_BindRadio(SX126X_868, &radio868_transport);
    s_radio868.queue = osMessageQueueNew(RADIO_868_QUEUE_DEPTH, sizeof(radio868_msg_t), NULL);
    APP_ASSERT(s_radio868.queue != NULL);
    s_radio868.thread = osThreadNew(Task_Radio868_Task, NULL, &attributes);
    APP_ASSERT(s_radio868.thread != NULL);
    return osOK;
}

bool Task_Radio868_Step(void)
{
    APP_ASSERT(s_radio868.queue != NULL);
    radio868_msg_t msg;
    osStatus_t status = osMessageQueueGet(s_radio868.queue, &msg, NULL, 0U);
    if (status != osOK) {
        return false;
    }
    if (msg.type == RADIO868_CMD_SX126X) {
        Task_Radio868_ExecCmd(&msg.u.cmd);
        return true;
    }
    io_request_t *request = msg.u.io_req;
    if (request->operation == IO_OP_TRANSFER) {
        request->result = Task_Radio868_RunTransfer(request);
    } else if (request->operation == IO_OP_RF_SWITCH) {
        request->result = SpiIo_SetRfSwitch(SPI_RADIO_868, request->rf_switch);
    } else {
        spi_power_state_t pwr = SPI_POWER_OFF;
        if (request->power_enable) {
            pwr = SPI_POWER_ON;
        }
        request->result = SpiIo_SetPower(SPI_RADIO_868, pwr);
    }
    (void)osThreadFlagsSet(request->waiter, IO_EVENT_IO_DONE);
    return true;
}

void Task_Radio868_Task(void *argument)
{
    (void)argument;
    for (;;) {
        while (Task_Radio868_Step()) {
        }
        uint32_t flags = osThreadFlagsWait(
            IO_EVENT_QUEUE_READY | IO_EVENT_RADIO_IRQ | RADIO_868_XFER_EVENTS,
            osFlagsWaitAny, osWaitForever);
        if ((flags & (osFlagsError | IO_EVENT_RADIO_IRQ)) == IO_EVENT_RADIO_IRQ) {
            Task_Radio868_HandleDio();
        }
    }
}

void Task_Radio868_Event(io_event_t event)
{
    APP_ASSERT(s_radio868.thread != NULL);
    (void)osThreadFlagsSet(s_radio868.thread, (uint32_t)event);
}

void Task_Radio868_BusyIrq(void) { SpiIo_BusyIrq(SPI_RADIO_868); }
void Task_Radio868_DioIrq(void)
{
    if (s_radio868.thread != NULL) {
        Task_Radio868_Event(IO_EVENT_RADIO_IRQ);
    }
}
void Task_Radio868_DmaIrq(void)  { SpiIo_DmaIrq(SPI_RADIO_868); }

bool Task_Radio868_PostCommand(const sx126x_cmd_t *cmd)
{
    APP_ASSERT((cmd != NULL) && (s_radio868.queue != NULL) && (s_radio868.thread != NULL));
    radio868_msg_t msg;
    msg.type = RADIO868_CMD_SX126X;
    msg.u.cmd = *cmd;
    osStatus_t status = osMessageQueuePut(s_radio868.queue, &msg, 0U, 0U);
    if (status != osOK) {
        return false;
    }
    (void)osThreadFlagsSet(s_radio868.thread, IO_EVENT_QUEUE_READY);
    return true;
}

io_status_t Task_Radio868_RunTransfer(io_request_t *request)
{
    APP_ASSERT((request != NULL) && (request->tx != NULL) && (request->rx != NULL) &&
               (request->length > 0U) && (request->timeout > 0U));
    if ((request == NULL) || (request->tx == NULL) || (request->rx == NULL) ||
        (request->length == 0U) || (request->timeout == 0U)) {
        return IO_INVALID;
    }
    uint32_t start = osKernelGetTickCount();
    io_status_t ready = SpiIo_Prepare(SPI_RADIO_868, start, request->timeout);
    if (ready != IO_OK) {
        return ready;
    }

    (void)osThreadFlagsClear(RADIO_868_XFER_EVENTS);
    uint32_t irq = __get_PRIMASK();
    __disable_irq();
    SpiIo_Start(SPI_RADIO_868, request->tx, request->rx, request->length);
    __set_PRIMASK(irq);

    io_status_t result = Task_Radio868_WaitTransfer(request, start);
    irq = __get_PRIMASK();
    __disable_irq();
    SpiIo_Stop(SPI_RADIO_868);
    __set_PRIMASK(irq);

    if (result == IO_OK) {
        result = SpiIo_WaitReadyAfterFrame(SPI_RADIO_868, start, request->timeout);
    }
    return result;
}

io_status_t Task_Radio868_Transfer(const uint8_t *tx, uint8_t *rx, uint16_t length, uint32_t timeout)
{
    APP_ASSERT((tx != NULL) && (rx != NULL) && (length > 0U) &&
               (timeout > 0U) && (timeout != osWaitForever));
    if ((tx == NULL) || (rx == NULL) || (length == 0U) ||
        (timeout == 0U) || (timeout == osWaitForever)) {
        return IO_INVALID;
    }
    io_request_t request = { .operation = IO_OP_TRANSFER, .tx = tx, .rx = rx,
                             .length = length, .timeout = timeout };
    bool in_own = Task_Radio868_InOwnThread();
    if (in_own) {
        return Task_Radio868_RunTransfer(&request);
    }
    return Task_Radio868_SubmitIo(&request);
}

io_status_t Task_Radio868_SetPower(bool enable)
{
    bool in_own = Task_Radio868_InOwnThread();
    if (in_own) {
        spi_power_state_t pwr = SPI_POWER_OFF;
        if (enable) {
            pwr = SPI_POWER_ON;
        }
        return SpiIo_SetPower(SPI_RADIO_868, pwr);
    }
    io_request_t request = { .operation = IO_OP_SET_POWER, .power_enable = enable };
    return Task_Radio868_SubmitIo(&request);
}

io_status_t Task_Radio868_SetRfSwitch(rf_switch_mode_t mode)
{
    bool in_own = Task_Radio868_InOwnThread();
    if (in_own) {
        return SpiIo_SetRfSwitch(SPI_RADIO_868, mode);
    }
    io_request_t request = { .operation = IO_OP_RF_SWITCH, .rf_switch = mode };
    return Task_Radio868_SubmitIo(&request);
}

bool Task_Radio868_IsPowered(void)
{
    return SpiIo_IsPowered(SPI_RADIO_868);
}
