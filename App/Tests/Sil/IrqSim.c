#include "unity_config.h"
#include "unity.h"
#include "../../Drivers/DmaIo.h"
#include "../../Drivers/SpiIo.h"
#include "../../Drivers/UartIo.h"
#include "../../Task/Data433/Task_Data433.h"
#include "../../Task/Data868/Task_Data868.h"
#include "../../Task/Radio433/Task_Radio433.h"
#include "../../Task/Radio868/Task_Radio868.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* ============================================================================
 * Defines & local types
 * ========================================================================== */

#define IRQ_SIM_MAX_QUEUES  8U
#define IRQ_SIM_QUEUE_SLOTS 8U
#define IRQ_SIM_MAX_MSG     160U

typedef struct {
    uint32_t capacity;
    uint32_t msg_size;
    uint32_t head;
    uint32_t tail;
    uint32_t count;
    uint8_t storage[IRQ_SIM_QUEUE_SLOTS][IRQ_SIM_MAX_MSG];
} sim_queue_t;

typedef struct {
    uint32_t tick;
    uint32_t events[2];
    uint32_t delays[2];
    unsigned next_event;
    unsigned starts;
    unsigned stops;
    bool bad_wait;
    spi_radio_id_t last_radio;
    uart_dev_t last_uart;
    spi_power_state_t last_power_state;
    rf_switch_mode_t last_rf_switch;
    unsigned power_calls;
    unsigned rf_switch_calls;
    io_status_t prepare_status;
    uint32_t queue_used;
    uint32_t thread_used;
    sim_queue_t queues[IRQ_SIM_MAX_QUEUES];
    uint32_t thread_flags[IRQ_SIM_MAX_QUEUES];
} irq_sim_ctx_t;

/* ============================================================================
 * Static variables
 * ========================================================================== */

static irq_sim_ctx_t s_irq;

/* ============================================================================
 * Static function declarations
 * ========================================================================== */

static void IrqSim_Reset(void);
static void IrqSim_TestSpiCompletion(void);
static void IrqSim_TestUartCompletion(void);
static void IrqSim_TestSpiEnumControls(void);

/* ============================================================================
 * Static functions
 * ========================================================================== */

static void IrqSim_Reset(void)
{
    s_irq.tick = 0U;
    s_irq.starts = 0U;
    s_irq.stops = 0U;
    s_irq.bad_wait = false;
    s_irq.last_radio = SPI_RADIO_COUNT;
    s_irq.last_uart = UART_DEV_COUNT;
    s_irq.last_power_state = SPI_POWER_OFF;
    s_irq.last_rf_switch = RF_SWITCH_OFF;
    s_irq.power_calls = 0U;
    s_irq.rf_switch_calls = 0U;
    s_irq.prepare_status = IO_OK;
}

static void IrqSim_TestSpiCompletion(void)
{
    IrqSim_Reset();
    uint8_t tx = 0x5AU;
    uint8_t rx = 0U;
    io_request_t spi_req = { .operation = IO_OP_TRANSFER, .tx = &tx, .rx = &rx,
                             .length = 1U, .timeout = 30U };

    /* SPI task full-duplex completion (TX then RX) */
    s_irq.events[0] = IO_EVENT_TX_END;
    s_irq.events[1] = IO_EVENT_RX_END;
    s_irq.delays[0] = 8U;
    s_irq.delays[1] = 7U;
    TEST_ASSERT_EQUAL(IO_OK, Task_Radio433_RunTransfer(&spi_req));
    TEST_ASSERT_EQUAL_UINT32(15U, s_irq.tick);
    TEST_ASSERT_EQUAL(SPI_RADIO_433, s_irq.last_radio);

    /* SPI task RX timeout */
    s_irq.delays[1] = 25U;
    TEST_ASSERT_EQUAL(IO_TIMEOUT, Task_Radio433_RunTransfer(&spi_req));
    TEST_ASSERT_EQUAL_UINT32(45U, s_irq.tick);
    TEST_ASSERT_EQUAL_UINT32(2U, s_irq.stops);

    /* SPI task completion in reverse order (RX then TX) */
    s_irq.events[0] = IO_EVENT_RX_END;
    s_irq.events[1] = IO_EVENT_TX_END;
    s_irq.delays[1] = 7U;
    TEST_ASSERT_EQUAL(IO_OK, Task_Radio433_RunTransfer(&spi_req));
    TEST_ASSERT_EQUAL_UINT32(60U, s_irq.tick);

    /* SPI task hardware error & prepare timeout (433) */
    s_irq.events[0] = IO_EVENT_ERROR;
    s_irq.delays[0] = 4U;
    TEST_ASSERT_EQUAL(IO_HARDWARE_ERROR, Task_Radio433_RunTransfer(&spi_req));
    s_irq.prepare_status = IO_TIMEOUT;
    TEST_ASSERT_EQUAL(IO_TIMEOUT, Task_Radio433_RunTransfer(&spi_req));
    s_irq.prepare_status = IO_OK;
    TEST_ASSERT_FALSE(s_irq.bad_wait);
    TEST_ASSERT_EQUAL_UINT32(4U, s_irq.starts);
    TEST_ASSERT_EQUAL_UINT32(4U, s_irq.stops);

    /* Symmetric SPI task completion & error handling (868) */
    IrqSim_Reset();
    s_irq.events[0] = IO_EVENT_TX_END;
    s_irq.events[1] = IO_EVENT_RX_END;
    s_irq.delays[0] = 8U;
    s_irq.delays[1] = 7U;
    TEST_ASSERT_EQUAL(IO_OK, Task_Radio868_RunTransfer(&spi_req));
    TEST_ASSERT_EQUAL_UINT32(15U, s_irq.tick);
    TEST_ASSERT_EQUAL(SPI_RADIO_868, s_irq.last_radio);
    s_irq.delays[1] = 25U;
    TEST_ASSERT_EQUAL(IO_TIMEOUT, Task_Radio868_RunTransfer(&spi_req));
    s_irq.events[0] = IO_EVENT_ERROR;
    s_irq.delays[0] = 4U;
    TEST_ASSERT_EQUAL(IO_HARDWARE_ERROR, Task_Radio868_RunTransfer(&spi_req));
    s_irq.prepare_status = IO_TIMEOUT;
    TEST_ASSERT_EQUAL(IO_TIMEOUT, Task_Radio868_RunTransfer(&spi_req));
    s_irq.prepare_status = IO_OK;
    TEST_ASSERT_FALSE(s_irq.bad_wait);
}

static void IrqSim_TestUartCompletion(void)
{
    IrqSim_Reset();
    uint8_t tx = 0x5AU;
    io_request_t uart_req = { .operation = IO_OP_TRANSFER, .tx = &tx,
                              .length = 1U, .timeout = 30U };
    s_irq.events[0] = 0U;
    s_irq.delays[0] = 8U;
    TEST_ASSERT_EQUAL(IO_TIMEOUT, Task_Data433_RunTx(&uart_req));
    TEST_ASSERT_EQUAL_UINT32(30U, s_irq.tick);
    TEST_ASSERT_EQUAL(UART_DEV_DATA_433, s_irq.last_uart);
    s_irq.events[0] = IO_EVENT_ERROR;
    TEST_ASSERT_EQUAL(IO_HARDWARE_ERROR, Task_Data433_RunTx(&uart_req));
    s_irq.events[0] = IO_EVENT_TX_END;
    TEST_ASSERT_EQUAL(IO_OK, Task_Data433_RunTx(&uart_req));
    TEST_ASSERT_FALSE(s_irq.bad_wait);
    TEST_ASSERT_EQUAL_UINT32(3U, s_irq.starts);
    TEST_ASSERT_EQUAL_UINT32(3U, s_irq.stops);

    /* Symmetric UART TX completion (868) */
    IrqSim_Reset();
    s_irq.events[0] = 0U;
    s_irq.delays[0] = 8U;
    TEST_ASSERT_EQUAL(IO_TIMEOUT, Task_Data868_RunTx(&uart_req));
    TEST_ASSERT_EQUAL(UART_DEV_DATA_868, s_irq.last_uart);
    s_irq.events[0] = IO_EVENT_ERROR;
    TEST_ASSERT_EQUAL(IO_HARDWARE_ERROR, Task_Data868_RunTx(&uart_req));
    s_irq.events[0] = IO_EVENT_TX_END;
    TEST_ASSERT_EQUAL(IO_OK, Task_Data868_RunTx(&uart_req));
    TEST_ASSERT_FALSE(s_irq.bad_wait);
}

static void IrqSim_TestSpiEnumControls(void)
{
    IrqSim_Reset();
    uint8_t tx = 0x5AU;
    uint8_t rx = 0U;

    /* Enum-indexed SPI power & RF switch driver hooks */
    TEST_ASSERT_EQUAL(IO_OK, SpiIo_SetPower(SPI_RADIO_433, SPI_POWER_ON));
    TEST_ASSERT_EQUAL(SPI_RADIO_433, s_irq.last_radio);
    TEST_ASSERT_EQUAL(SPI_POWER_ON, s_irq.last_power_state);
    TEST_ASSERT_EQUAL_UINT32(1U, s_irq.power_calls);

    TEST_ASSERT_EQUAL(IO_OK, SpiIo_SetRfSwitch(SPI_RADIO_868, RF_SWITCH_RX));
    TEST_ASSERT_EQUAL(SPI_RADIO_868, s_irq.last_radio);
    TEST_ASSERT_EQUAL(RF_SWITCH_RX, s_irq.last_rf_switch);

    TEST_ASSERT_EQUAL(IO_OK, SpiIo_SetRfSwitch(SPI_RADIO_433, RF_SWITCH_TX));
    TEST_ASSERT_EQUAL(SPI_RADIO_433, s_irq.last_radio);
    TEST_ASSERT_EQUAL(RF_SWITCH_TX, s_irq.last_rf_switch);

    TEST_ASSERT_EQUAL(IO_OK, SpiIo_SetPower(SPI_RADIO_868, SPI_POWER_OFF));
    TEST_ASSERT_EQUAL(SPI_RADIO_868, s_irq.last_radio);
    TEST_ASSERT_EQUAL(SPI_POWER_OFF, s_irq.last_power_state);
    TEST_ASSERT_EQUAL_UINT32(2U, s_irq.power_calls);
    TEST_ASSERT_EQUAL_UINT32(2U, s_irq.rf_switch_calls);

    TEST_ASSERT_EQUAL(IO_INVALID, SpiIo_SetPower(SPI_RADIO_COUNT, SPI_POWER_ON));
    TEST_ASSERT_EQUAL(IO_INVALID, SpiIo_SetRfSwitch(SPI_RADIO_COUNT, RF_SWITCH_OFF));

    /* Per-task parameter validation (433 & 868) */
    TEST_ASSERT_EQUAL(IO_INVALID, Task_Radio433_RunTransfer(NULL));
    TEST_ASSERT_EQUAL(IO_INVALID, Task_Radio433_Transfer(&tx, NULL, 1U, 10U));
    TEST_ASSERT_EQUAL(IO_INVALID, Task_Radio433_Transfer(NULL, &rx, 1U, 10U));
    TEST_ASSERT_EQUAL(IO_INVALID, Task_Data433_RunTx(NULL));
    TEST_ASSERT_EQUAL(IO_INVALID, Task_Data433_Transfer(NULL, NULL, 1U, 10U));
    TEST_ASSERT_EQUAL(IO_INVALID, Task_Data433_Transfer(&tx, &rx, 1U, 10U));
    TEST_ASSERT_EQUAL(IO_INVALID, Task_Data433_Enqueue(NULL, 1U));
    TEST_ASSERT_EQUAL(IO_INVALID, Task_Data433_Enqueue(&tx, 0U));
    TEST_ASSERT_EQUAL(IO_INVALID, Task_Radio868_RunTransfer(NULL));
    TEST_ASSERT_EQUAL(IO_INVALID, Task_Radio868_Transfer(&tx, NULL, 1U, 10U));
    TEST_ASSERT_EQUAL(IO_INVALID, Task_Radio868_Transfer(NULL, &rx, 1U, 10U));
    TEST_ASSERT_EQUAL(IO_INVALID, Task_Data868_RunTx(NULL));
    TEST_ASSERT_EQUAL(IO_INVALID, Task_Data868_Transfer(NULL, NULL, 1U, 10U));
    TEST_ASSERT_EQUAL(IO_INVALID, Task_Data868_Transfer(&tx, &rx, 1U, 10U));
    TEST_ASSERT_EQUAL(IO_INVALID, Task_Data868_Enqueue(NULL, 1U));
    TEST_ASSERT_EQUAL(IO_INVALID, Task_Data868_Enqueue(&tx, 0U));
}

/* ============================================================================
 * Extern functions (RTOS/driver stubs & Unity test runner)
 * ========================================================================== */

uint32_t osKernelGetTickCount(void) { return s_irq.tick; }

uint32_t osThreadFlagsClear(uint32_t flags)
{
    (void)flags;
    s_irq.next_event = 0U;
    return 0U;
}

uint32_t osThreadFlagsGet(void) { return 0U; }

uint32_t osThreadFlagsWait(uint32_t flags, uint32_t options, uint32_t timeout)
{
    if (options != osFlagsWaitAny || s_irq.next_event >= 2U ||
        (flags & IO_EVENT_ERROR) == 0U) {
        s_irq.bad_wait = true;
        return osFlagsErrorParameter;
    }
    unsigned event = s_irq.next_event++;
    if (s_irq.events[event] == 0U || s_irq.delays[event] > timeout) {
        s_irq.tick += timeout;
        return osFlagsErrorTimeout;
    }
    if ((s_irq.events[event] & flags) != s_irq.events[event]) {
        s_irq.bad_wait = true;
    }
    s_irq.tick += s_irq.delays[event];
    return s_irq.events[event];
}

void UartIo_Start(uart_dev_t dev, const io_request_t *request)
{
    (void)request;
    s_irq.last_uart = dev;
    ++s_irq.starts;
}

void UartIo_Stop(uart_dev_t dev)
{
    s_irq.last_uart = dev;
    ++s_irq.stops;
}

void DmaIo_Stop(dma_channel_t channel) { (void)channel; }

void SpiIo_Start(spi_radio_id_t radio, const uint8_t *tx, uint8_t *rx, uint16_t length)
{
    (void)tx;
    (void)rx;
    (void)length;
    s_irq.last_radio = radio;
    ++s_irq.starts;
}

void SpiIo_Stop(spi_radio_id_t radio)
{
    s_irq.last_radio = radio;
    ++s_irq.stops;
}

io_status_t SpiIo_Prepare(spi_radio_id_t radio, uint32_t start, uint32_t timeout)
{
    (void)start;
    (void)timeout;
    if (radio >= SPI_RADIO_COUNT) {
        return IO_INVALID;
    }
    s_irq.last_radio = radio;
    return s_irq.prepare_status;
}

io_status_t SpiIo_WaitReadyAfterFrame(spi_radio_id_t radio, uint32_t start, uint32_t timeout)
{
    return SpiIo_Prepare(radio, start, timeout);
}

io_status_t SpiIo_SetPower(spi_radio_id_t radio, spi_power_state_t state)
{
    if (radio >= SPI_RADIO_COUNT) {
        return IO_INVALID;
    }
    s_irq.last_radio = radio;
    s_irq.last_power_state = state;
    ++s_irq.power_calls;
    return IO_OK;
}

io_status_t SpiIo_SetRfSwitch(spi_radio_id_t radio, rf_switch_mode_t mode)
{
    if (radio >= SPI_RADIO_COUNT) {
        return IO_INVALID;
    }
    s_irq.last_radio = radio;
    s_irq.last_rf_switch = mode;
    ++s_irq.rf_switch_calls;
    return IO_OK;
}

void IrqSim_ResetRtos(void)
{
    s_irq.queue_used = 0U;
    s_irq.thread_used = 0U;
    (void)memset(s_irq.queues, 0, sizeof(s_irq.queues));
    (void)memset(s_irq.thread_flags, 0, sizeof(s_irq.thread_flags));
}

void IrqSim_RunTests(void)
{
    UnitySetTestFile(__FILE__);
    RUN_TEST(IrqSim_TestSpiCompletion);
    RUN_TEST(IrqSim_TestUartCompletion);
    RUN_TEST(IrqSim_TestSpiEnumControls);
}

uint32_t osThreadFlagsSet(osThreadId_t id, uint32_t flags)
{
    uintptr_t idx = (uintptr_t)id;
    if ((idx == 0U) || (idx > IRQ_SIM_MAX_QUEUES)) {
        return osFlagsErrorParameter;
    }
    s_irq.thread_flags[idx - 1U] |= flags;
    return s_irq.thread_flags[idx - 1U];
}

osMessageQueueId_t osMessageQueueNew(uint32_t count, uint32_t size,
                                     const osMessageQueueAttr_t *attr)
{
    (void)attr;
    if ((s_irq.queue_used >= IRQ_SIM_MAX_QUEUES) ||
        (count == 0U) || (count > IRQ_SIM_QUEUE_SLOTS) || (size > IRQ_SIM_MAX_MSG)) {
        return NULL;
    }
    sim_queue_t *q = &s_irq.queues[s_irq.queue_used++];
    (void)memset(q, 0, sizeof(*q));
    q->capacity = count;
    q->msg_size = size;
    return (osMessageQueueId_t)q;
}

osStatus_t osMessageQueuePut(osMessageQueueId_t id, const void *message, uint8_t priority,
                             uint32_t timeout)
{
    (void)priority;
    (void)timeout;
    sim_queue_t *q = (sim_queue_t *)id;
    if ((q == NULL) || (message == NULL) || (q->count >= q->capacity)) {
        return osErrorResource;
    }
    (void)memcpy(q->storage[q->tail], message, q->msg_size);
    q->tail = (q->tail + 1U) % q->capacity;
    q->count++;
    return osOK;
}

osStatus_t osMessageQueueGet(osMessageQueueId_t id, void *message, uint8_t *priority,
                             uint32_t timeout)
{
    (void)priority;
    (void)timeout;
    sim_queue_t *q = (sim_queue_t *)id;
    if ((q == NULL) || (message == NULL) || (q->count == 0U)) {
        return osErrorResource;
    }
    (void)memcpy(message, q->storage[q->head], q->msg_size);
    q->head = (q->head + 1U) % q->capacity;
    q->count--;
    return osOK;
}

uint32_t osMessageQueueGetCount(osMessageQueueId_t id)
{
    sim_queue_t *q = (sim_queue_t *)id;
    if (q != NULL) {
        return q->count;
    }
    return 0U;
}

osStatus_t osMessageQueueDelete(osMessageQueueId_t id)
{
    (void)id;
    return osOK;
}

osThreadId_t osThreadGetId(void) { return NULL; }

osThreadId_t osThreadNew(osThreadFunc_t fn, void *argument,
                         const osThreadAttr_t *attr)
{
    (void)fn;
    (void)argument;
    (void)attr;
    if (s_irq.thread_used >= IRQ_SIM_MAX_QUEUES) {
        return NULL;
    }
    return (osThreadId_t)(uintptr_t)(++s_irq.thread_used);
}

osKernelState_t osKernelGetState(void) { return osKernelInactive; }
void SpiIo_Init(spi_radio_id_t radio, void (*on_event)(io_event_t event)) { (void)radio; (void)on_event; }
