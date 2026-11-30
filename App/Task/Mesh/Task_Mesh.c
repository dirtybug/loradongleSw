#include "Task_Mesh.h"
#include "AppAssert.h"
#include "../../Drivers/UartIo.h"

/* ============================================================================
 * Defines & local types
 * ========================================================================== */

#define MESH_STACK_SIZE    768U
#define MESH_TX_TIMEOUT    1000U

typedef struct {
    osMessageQueueId_t queue;
    osThreadId_t thread;
} task_mesh_ctx_t;

/* ============================================================================
 * Static variables
 * ========================================================================== */

static task_mesh_ctx_t s_mesh;

/* ============================================================================
 * Static function declarations
 * ========================================================================== */

/* None */

/* ============================================================================
 * Static functions
 * ========================================================================== */

/* None */

/* ============================================================================
 * Extern functions
 * ========================================================================== */

__WEAK void Task_Mesh_OnRx(const uart_msg_t *message)
{
    (void)message;
}

osStatus_t Task_Mesh_Init(void)
{
    const osThreadAttr_t attributes = {
        .name = "MESH",
        .stack_size = MESH_STACK_SIZE
    };
    s_mesh.queue = osMessageQueueNew(UART_QUEUE_DEPTH, sizeof(uart_msg_t), NULL);
    APP_ASSERT(s_mesh.queue != NULL);
    s_mesh.thread = osThreadNew(Task_Mesh_Task, NULL, &attributes);
    APP_ASSERT(s_mesh.thread != NULL);
    UartIo_Init(UART_DEV_MESH, s_mesh.queue, s_mesh.thread, Task_Mesh_Event);
    return osOK;
}

void Task_Mesh_Task(void *argument)
{
    (void)argument;
    UartIo_StartStream(UART_DEV_MESH);
    for (;;) {
        uart_msg_t msg;
        osStatus_t status = osMessageQueueGet(s_mesh.queue, &msg, NULL, osWaitForever);
        if (status == osOK) {
            if (msg.cmd == UART_CMD_RX) {
                Task_Mesh_OnRx(&msg);
            } else if ((msg.cmd == UART_CMD_TX) || (msg.cmd == UART_CMD_TX_SYNC)) {
                UartIo_HandleTxMsg(UART_DEV_MESH, &msg, MESH_TX_TIMEOUT);
            }
        }
    }
}

void Task_Mesh_Event(io_event_t event)
{
    APP_ASSERT(s_mesh.thread != NULL);
    (void)osThreadFlagsSet(s_mesh.thread, (uint32_t)event);
}

void Task_Mesh_UartIrq(void) { UartIo_Irq(UART_DEV_MESH); }
void Task_Mesh_DmaIrq(void)  { UartIo_DmaIrq(UART_DEV_MESH); }

io_status_t Task_Mesh_Enqueue(const void *data, uint16_t length)
{
    return UartIo_Enqueue(UART_DEV_MESH, data, length);
}

io_status_t Task_Mesh_Transfer(const uint8_t *tx, uint8_t *rx_buf, uint16_t length, uint32_t timeout)
{
    return UartIo_Transfer(UART_DEV_MESH, tx, rx_buf, length, timeout);
}
