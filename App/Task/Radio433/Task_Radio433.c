#include "Task_Radio433.h"
#include "AppAssert.h"
#include "../AtControl/Task_AtControl.h"
#include "../Data433/Task_Data433.h"
#include "../Mesh/Task_Mesh.h"
#include "../../Drivers/SpiIo.h"

/* ============================================================================
 * Defines & local types
 * ========================================================================== */

#define RADIO_433_STACK_SIZE   1024U
#define RADIO_433_QUEUE_DEPTH  4U
#define RADIO_433_XFER_EVENTS  (IO_EVENT_RX_END | IO_EVENT_TX_END | IO_EVENT_ERROR)

typedef enum {
    RADIO433_CMD_SX126X = 0,
    RADIO433_CMD_IO_REQUEST
} radio433_cmd_t;

typedef union {
    io_request_t *io_req;
    sx126x_cmd_t cmd;
} radio433_payload_t;

typedef struct {
    radio433_cmd_t type;
    radio433_payload_t u;
} radio433_msg_t;

typedef struct {
    osMessageQueueId_t queue;
    osThreadId_t thread;
} task_radio433_ctx_t;

/* ============================================================================
 * Static function declarations
 * ========================================================================== */

static sx126x_status_t Task_Radio433_ToSxStatus(io_status_t st);
static sx126x_status_t Task_Radio433_SxTransfer(sx126x_id_t radio, const uint8_t *tx, uint8_t *rx,
                                                uint16_t length, uint32_t timeout);
static sx126x_status_t Task_Radio433_SxSetPower(sx126x_id_t radio, bool enable);
static sx126x_status_t Task_Radio433_SxSetRfSwitch(sx126x_id_t radio, sx126x_rf_mode_t mode);
static io_status_t Task_Radio433_WaitTransfer(const io_request_t *request, uint32_t start);
static bool Task_Radio433_InOwnThread(void);
static io_status_t Task_Radio433_SubmitIo(io_request_t *request);
static void Task_Radio433_ExecCmd(const sx126x_cmd_t *cmd);
static void Task_Radio433_HandleDio(void);

/* ============================================================================
 * Static variables
 * ========================================================================== */

static const sx126x_transport_t radio433_transport = {
    .transfer         = Task_Radio433_SxTransfer,
    .set_power        = Task_Radio433_SxSetPower,
    .set_rf_switch    = Task_Radio433_SxSetRfSwitch,
    .is_usb_suspended = Task_AtControl_IsUsbSuspended
};

static task_radio433_ctx_t s_radio433;

/* ============================================================================
 * Static functions
 * ========================================================================== */

static sx126x_status_t Task_Radio433_ToSxStatus(io_status_t st)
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

static sx126x_status_t Task_Radio433_SxTransfer(sx126x_id_t radio, const uint8_t *tx, uint8_t *rx,
                                                uint16_t length, uint32_t timeout)
{
    (void)radio;
    return Task_Radio433_ToSxStatus(Task_Radio433_Transfer(tx, rx, length, timeout));
}

static sx126x_status_t Task_Radio433_SxSetPower(sx126x_id_t radio, bool enable)
{
    (void)radio;
    return Task_Radio433_ToSxStatus(Task_Radio433_SetPower(enable));
}

static sx126x_status_t Task_Radio433_SxSetRfSwitch(sx126x_id_t radio, sx126x_rf_mode_t mode)
{
    (void)radio;
    return Task_Radio433_ToSxStatus(Task_Radio433_SetRfSwitch((rf_switch_mode_t)mode));
}

static io_status_t Task_Radio433_WaitTransfer(const io_request_t *request, uint32_t start)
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

static bool Task_Radio433_InOwnThread(void)
{
    return (s_radio433.thread != NULL) && (osThreadGetId() == s_radio433.thread);
}

static io_status_t Task_Radio433_SubmitIo(io_request_t *request)
{
    radio433_msg_t msg;
    msg.type = RADIO433_CMD_IO_REQUEST;
    msg.u.io_req = request;
    return SpiIo_Submit(s_radio433.queue, s_radio433.thread, &msg, request);
}

static void Task_Radio433_ExecCmd(const sx126x_cmd_t *cmd)
{
    sx126x_reply_t reply;
    Sx126x_ExecCmd(SX126X_433, cmd, &reply);
    if ((cmd->op == SX126X_OP_DATA) || (cmd->op == SX126X_OP_PWR)) {
        Task_Data433_SetMode(reply.data_mode);
    }
    if (cmd->notify_reply) {
        Task_AtControl_PostRadioReply(&reply);
    }
}

static void Task_Radio433_HandleDio(void)
{
    sx126x_packet_t pkt;
    bool rx_ready = false;
    sx126x_status_t st = Sx126x_ProcessIrq(SX126X_433, &pkt, &rx_ready);
    if ((st != SX126X_OK) || !rx_ready || (pkt.length == 0U)) {
        return;
    }
    (void)Task_Data433_Enqueue(pkt.data, pkt.length);
    sx126x_mesh_route_t route = Sx126x_GetMeshRoute();
    if ((route == SX126X_MESH_433) || (route == SX126X_MESH_DUAL)) {
        (void)Task_Mesh_Enqueue(pkt.data, pkt.length);
    }
}

/* ============================================================================
 * Extern functions
 * ========================================================================== */

osStatus_t Task_Radio433_Init(void)
{
    const osThreadAttr_t attributes = {
        .name = "RADIO_433",
        .stack_size = RADIO_433_STACK_SIZE
    };
    SpiIo_Init(SPI_RADIO_433, Task_Radio433_Event);
    Sx126x_BindRadio(SX126X_433, &radio433_transport);
    s_radio433.queue = osMessageQueueNew(RADIO_433_QUEUE_DEPTH, sizeof(radio433_msg_t), NULL);
    APP_ASSERT(s_radio433.queue != NULL);
    s_radio433.thread = osThreadNew(Task_Radio433_Task, NULL, &attributes);
    APP_ASSERT(s_radio433.thread != NULL);
    return osOK;
}

bool Task_Radio433_Step(void)
{
    APP_ASSERT(s_radio433.queue != NULL);
    radio433_msg_t msg;
    osStatus_t status = osMessageQueueGet(s_radio433.queue, &msg, NULL, 0U);
    if (status != osOK) {
        return false;
    }
    if (msg.type == RADIO433_CMD_SX126X) {
        Task_Radio433_ExecCmd(&msg.u.cmd);
        return true;
    }
    io_request_t *request = msg.u.io_req;
    if (request->operation == IO_OP_TRANSFER) {
        request->result = Task_Radio433_RunTransfer(request);
    } else if (request->operation == IO_OP_RF_SWITCH) {
        request->result = SpiIo_SetRfSwitch(SPI_RADIO_433, request->rf_switch);
    } else {
        spi_power_state_t pwr = SPI_POWER_OFF;
        if (request->power_enable) {
            pwr = SPI_POWER_ON;
        }
        request->result = SpiIo_SetPower(SPI_RADIO_433, pwr);
    }
    (void)osThreadFlagsSet(request->waiter, IO_EVENT_IO_DONE);
    return true;
}

void Task_Radio433_Task(void *argument)
{
    (void)argument;
    for (;;) {
        while (Task_Radio433_Step()) {
        }
        uint32_t flags = osThreadFlagsWait(
            IO_EVENT_QUEUE_READY | IO_EVENT_RADIO_IRQ | RADIO_433_XFER_EVENTS,
            osFlagsWaitAny, osWaitForever);
        if ((flags & (osFlagsError | IO_EVENT_RADIO_IRQ)) == IO_EVENT_RADIO_IRQ) {
            Task_Radio433_HandleDio();
        }
    }
}

void Task_Radio433_Event(io_event_t event)
{
    APP_ASSERT(s_radio433.thread != NULL);
    (void)osThreadFlagsSet(s_radio433.thread, (uint32_t)event);
}

void Task_Radio433_BusyIrq(void) { SpiIo_BusyIrq(SPI_RADIO_433); }
void Task_Radio433_DioIrq(void)
{
    if (s_radio433.thread != NULL) {
        Task_Radio433_Event(IO_EVENT_RADIO_IRQ);
    }
}
void Task_Radio433_DmaIrq(void)  { SpiIo_DmaIrq(SPI_RADIO_433); }

bool Task_Radio433_PostCommand(const sx126x_cmd_t *cmd)
{
    APP_ASSERT((cmd != NULL) && (s_radio433.queue != NULL) && (s_radio433.thread != NULL));
    radio433_msg_t msg;
    msg.type = RADIO433_CMD_SX126X;
    msg.u.cmd = *cmd;
    osStatus_t status = osMessageQueuePut(s_radio433.queue, &msg, 0U, 0U);
    if (status != osOK) {
        return false;
    }
    (void)osThreadFlagsSet(s_radio433.thread, IO_EVENT_QUEUE_READY);
    return true;
}

io_status_t Task_Radio433_RunTransfer(io_request_t *request)
{
    APP_ASSERT((request != NULL) && (request->tx != NULL) && (request->rx != NULL) &&
               (request->length > 0U) && (request->timeout > 0U));
    if ((request == NULL) || (request->tx == NULL) || (request->rx == NULL) ||
        (request->length == 0U) || (request->timeout == 0U)) {
        return IO_INVALID;
    }
    uint32_t start = osKernelGetTickCount();
    io_status_t ready = SpiIo_Prepare(SPI_RADIO_433, start, request->timeout);
    if (ready != IO_OK) {
        return ready;
    }

    (void)osThreadFlagsClear(RADIO_433_XFER_EVENTS);
    uint32_t irq = __get_PRIMASK();
    __disable_irq();
    SpiIo_Start(SPI_RADIO_433, request->tx, request->rx, request->length);
    __set_PRIMASK(irq);

    io_status_t result = Task_Radio433_WaitTransfer(request, start);
    irq = __get_PRIMASK();
    __disable_irq();
    SpiIo_Stop(SPI_RADIO_433);
    __set_PRIMASK(irq);

    if (result == IO_OK) {
        result = SpiIo_WaitReadyAfterFrame(SPI_RADIO_433, start, request->timeout);
    }
    return result;
}

io_status_t Task_Radio433_Transfer(const uint8_t *tx, uint8_t *rx, uint16_t length, uint32_t timeout)
{
    APP_ASSERT((tx != NULL) && (rx != NULL) && (length > 0U) &&
               (timeout > 0U) && (timeout != osWaitForever));
    if ((tx == NULL) || (rx == NULL) || (length == 0U) ||
        (timeout == 0U) || (timeout == osWaitForever)) {
        return IO_INVALID;
    }
    io_request_t request = { .operation = IO_OP_TRANSFER, .tx = tx, .rx = rx,
                             .length = length, .timeout = timeout };
    bool in_own = Task_Radio433_InOwnThread();
    if (in_own) {
        return Task_Radio433_RunTransfer(&request);
    }
    return Task_Radio433_SubmitIo(&request);
}

io_status_t Task_Radio433_SetPower(bool enable)
{
    bool in_own = Task_Radio433_InOwnThread();
    if (in_own) {
        spi_power_state_t pwr = SPI_POWER_OFF;
        if (enable) {
            pwr = SPI_POWER_ON;
        }
        return SpiIo_SetPower(SPI_RADIO_433, pwr);
    }
    io_request_t request = { .operation = IO_OP_SET_POWER, .power_enable = enable };
    return Task_Radio433_SubmitIo(&request);
}

io_status_t Task_Radio433_SetRfSwitch(rf_switch_mode_t mode)
{
    bool in_own = Task_Radio433_InOwnThread();
    if (in_own) {
        return SpiIo_SetRfSwitch(SPI_RADIO_433, mode);
    }
    io_request_t request = { .operation = IO_OP_RF_SWITCH, .rf_switch = mode };
    return Task_Radio433_SubmitIo(&request);
}

bool Task_Radio433_IsPowered(void)
{
    return SpiIo_IsPowered(SPI_RADIO_433);
}
