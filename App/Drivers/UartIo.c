#include "UartIo.h"
#include "AppAssert.h"
#include <string.h>

/* ============================================================================
 * Defines & local types
 * ========================================================================== */

#define UART_ERROR_FLAGS (USART_ISR_ORE | USART_ISR_NE | USART_ISR_FE | USART_ISR_PE)
#define UART_ERROR_CLEAR (USART_ICR_ORECF | USART_ICR_NECF | USART_ICR_FECF | USART_ICR_PECF)
#define UART_RTO_BITS    116U
#define UART_DMA_COUNT   4U

typedef struct {
    USART_TypeDef *uart;
    dma_channel_t rx;
    dma_channel_t tx;
    uint16_t timeout_bits;
    int8_t dma_buf_idx;
} uart_io_hw_t;

typedef struct {
    uint8_t rx_dma_bufs[UART_DMA_COUNT][UART_RX_DMA_CAPACITY];
    uart_rx_stream_t streams[UART_DEV_COUNT];
    io_port_t ports[UART_DEV_COUNT];
} uart_io_ctx_t;

/* ============================================================================
 * Static variables
 * ========================================================================== */

static const uart_io_hw_t uart_io_hw[UART_DEV_COUNT] = {
    [UART_DEV_AT_CONTROL] = { USART1,  { DMA1, 5 }, { DMA1, 6 }, UART_RTO_BITS, 0 },
    [UART_DEV_DATA_433]   = { USART2,  { DMA1, 7 }, { DMA2, 1 }, UART_RTO_BITS, 1 },
    [UART_DEV_DATA_868]   = { USART3,  { DMA2, 2 }, { DMA2, 3 }, UART_RTO_BITS, 2 },
    [UART_DEV_MESH]       = { USART5,  { DMA2, 4 }, { DMA2, 5 }, 0U,            3 },
    [UART_DEV_DEBUG_LOG]  = { LPUART2, { NULL, 0 }, { NULL, 0 }, 0U,           -1 }
};

static uart_io_ctx_t s_uart;

/* ============================================================================
 * Static function declarations
 * ========================================================================== */

static io_port_t *UartIo_Port(uart_dev_t dev);
static void UartIo_PublishRx(io_port_t *port, uint16_t length, bool damaged);
static void UartIo_PublishDma(io_port_t *port);
static void UartIo_StreamIrq(io_port_t *port, uint32_t status);
static void UartIo_ArmRxDma(io_port_t *port);
static void UartIo_StartPort(io_port_t *port, const io_request_t *request);
static void UartIo_StopPort(io_port_t *port);

/* ============================================================================
 * Static functions
 * ========================================================================== */

static io_port_t *UartIo_Port(uart_dev_t dev)
{
    if ((uint32_t)dev < (uint32_t)UART_DEV_COUNT) {
        return &s_uart.ports[dev];
    }
    return NULL;
}

static void UartIo_PublishRx(io_port_t *port, uint16_t length, bool damaged)
{
    uart_rx_stream_t *stream = port->rx_stream;
    if (length == 0U && !damaged && !stream->overrun) {
        return;
    }
    stream->message.cmd = UART_CMD_RX;
    stream->message.length = length;
    stream->message.damaged = damaged || stream->overrun;
    bool queued = false;
    if (stream->publish != NULL) {
        queued = stream->publish(&stream->message);
    } else {
        osStatus_t put_st = osMessageQueuePut(stream->queue, &stream->message, 0U, 0U);
        queued = (put_st == osOK);
    }
    if (queued) {
        stream->overrun = false;
    } else {
        stream->overrun = true;
    }
}

static void UartIo_PublishDma(io_port_t *port)
{
    uart_rx_stream_t *stream = port->rx_stream;
    uint32_t end = DmaIo_RxPosition(port->rx, stream->wraps, UART_RX_DMA_CAPACITY);
    uint32_t length = end - stream->cursor;
    bool damaged = stream->damaged || length > UART_RX_MAX;
    if (!damaged) {
        for (uint32_t i = 0; i < length; ++i) {
            stream->message.data[i] =
                stream->dma_buffer[(stream->cursor + i) % UART_RX_DMA_CAPACITY];
        }
        uint32_t latest = DmaIo_RxPosition(port->rx, stream->wraps, UART_RX_DMA_CAPACITY);
        damaged = latest - stream->cursor > UART_RX_DMA_CAPACITY;
    }
    stream->cursor = end;
    stream->damaged = false;
    uint16_t out_len = (uint16_t)length;
    if (damaged) {
        out_len = 0U;
    }
    UartIo_PublishRx(port, out_len, damaged);
}

static void UartIo_StreamIrq(io_port_t *port, uint32_t status)
{
    USART_TypeDef *uart = port->uart;
    uart_rx_stream_t *stream = port->rx_stream;
    if ((status & UART_ERROR_FLAGS) != 0U) {
        uart->ICR = UART_ERROR_CLEAR;
        stream->damaged = true;
    }

    uint32_t boundary = USART_ISR_IDLE;
    uint32_t clear_flag = USART_ICR_IDLECF;
    if (stream->timeout_bits != 0U) {
        boundary = USART_ISR_RTOF;
        clear_flag = USART_ICR_RTOCF;
    }
    if (stream->dma_buffer == NULL && (status & USART_ISR_RXNE_RXFNE) != 0U) {
        uint8_t byte = (uint8_t)uart->RDR;
        if (stream->cursor < UART_RX_MAX) {
            stream->message.data[stream->cursor++] = byte;
        } else {
            stream->damaged = true;
        }
    }
    if ((status & boundary) == 0U) {
        return;
    }

    uart->ICR = clear_flag;
    if (stream->dma_buffer != NULL) {
        UartIo_PublishDma(port);
    } else {
        uint16_t out_len = (uint16_t)stream->cursor;
        if (stream->damaged) {
            out_len = 0U;
        }
        UartIo_PublishRx(port, out_len, stream->damaged);
        stream->cursor = 0;
        stream->damaged = false;
    }
}

static void UartIo_ArmRxDma(io_port_t *port)
{
    uart_rx_stream_t *stream = port->rx_stream;
    stream->cursor = 0;
    stream->wraps = 0;
    DmaIo_Start(port->rx, (uintptr_t)&port->uart->RDR, stream->dma_buffer,
                 UART_RX_DMA_CAPACITY);
    SET_BIT(port->uart->CR3, USART_CR3_DMAR);
}

static void UartIo_StartPort(io_port_t *port, const io_request_t *request)
{
    USART_TypeDef *uart = port->uart;
    if (request->tx != NULL) {
        uart->ICR = USART_ICR_TCCF;
        if (port->tx.unit != NULL) {
            DmaIo_Start(port->tx, (uintptr_t)&uart->TDR, request->tx, request->length);
            SET_BIT(uart->CR3, USART_CR3_DMAT);
        } else {
            SET_BIT(uart->CR1, USART_CR1_TXEIE_TXFNFIE);
        }
    }
}

static void UartIo_StopPort(io_port_t *port)
{
    CLEAR_BIT(port->uart->CR1, USART_CR1_TXEIE_TXFNFIE | USART_CR1_TCIE);
    CLEAR_BIT(port->uart->CR3, USART_CR3_DMAT);
}

/* ============================================================================
 * Extern functions
 * ========================================================================== */

void UartIo_Init(uart_dev_t dev, osMessageQueueId_t queue,
                  osThreadId_t thread, void (*on_event)(io_event_t event))
{
    io_port_t *port = UartIo_Port(dev);
    APP_ASSERT(port != NULL);
    const uart_io_hw_t *hw = &uart_io_hw[dev];
    uart_rx_stream_t *stream = &s_uart.streams[dev];
    (void)memset(stream, 0, sizeof(*stream));
    stream->queue = queue;
    stream->timeout_bits = hw->timeout_bits;
    if (hw->dma_buf_idx >= 0) {
        stream->dma_buffer = s_uart.rx_dma_bufs[hw->dma_buf_idx];
    } else {
        stream->dma_buffer = NULL;
    }

    (void)memset(port, 0, sizeof(*port));
    port->event = on_event;
    port->rx_stream = stream;
    port->uart = hw->uart;
    port->rx = hw->rx;
    port->tx = hw->tx;
    port->queue = queue;
    port->thread = thread;
}

void UartIo_SetRxPublish(uart_dev_t dev, uart_rx_publish_fn_t publish)
{
    io_port_t *port = UartIo_Port(dev);
    APP_ASSERT((port != NULL) && (port->rx_stream != NULL));
    port->rx_stream->publish = publish;
}

void UartIo_RxDmaProgress(io_port_t *port)
{
    uart_rx_stream_t *stream = port->rx_stream;
    uint32_t end = DmaIo_RxPosition(port->rx, stream->wraps, UART_RX_DMA_CAPACITY);
    if (end - stream->cursor > UART_RX_MAX) {
        stream->damaged = true;
    }
}

void UartIo_RxDmaError(io_port_t *port)
{
    port->rx_stream->damaged = true;
    UartIo_ArmRxDma(port);
}

void UartIo_StartStream(uart_dev_t dev)
{
    io_port_t *port = UartIo_Port(dev);
    APP_ASSERT(port != NULL);
    APP_ASSERT(port->uart != NULL);
    USART_TypeDef *uart = port->uart;
    uart_rx_stream_t *stream = port->rx_stream;
    uart->ICR = USART_ICR_IDLECF | UART_ERROR_CLEAR;
    if (stream->dma_buffer != NULL) {
        UartIo_ArmRxDma(port);
    } else {
        SET_BIT(uart->CR1, USART_CR1_RXNEIE_RXFNEIE);
    }
    if (stream->timeout_bits != 0U) {
        LL_USART_SetRxTimeout(uart, stream->timeout_bits);
        LL_USART_ClearFlag_RTO(uart);
        LL_USART_EnableRxTimeout(uart);
        LL_USART_EnableIT_RTO(uart);
    } else {
        SET_BIT(uart->CR1, USART_CR1_IDLEIE);
    }
    SET_BIT(uart->CR3, USART_CR3_EIE);
}

void UartIo_Irq(uart_dev_t dev)
{
    io_port_t *port = UartIo_Port(dev);
    APP_ASSERT(port != NULL);
    APP_ASSERT(port->uart != NULL);
    USART_TypeDef *uart = port->uart;
    io_request_t *request = port->active;
    uint32_t status = uart->ISR;

    if ((uart->CR1 & (USART_CR1_RTOIE | USART_CR1_IDLEIE)) != 0U) {
        UartIo_StreamIrq(port, status);
    }
    if (request == NULL) {
        return;
    }
    if ((status & USART_ISR_TXE_TXFNF) != 0U &&
        (uart->CR1 & USART_CR1_TXEIE_TXFNFIE) != 0U) {
        uart->TDR = request->tx[port->tx_pos++];
        if (port->tx_pos == request->length) {
            CLEAR_BIT(uart->CR1, USART_CR1_TXEIE_TXFNFIE);
            SET_BIT(uart->CR1, USART_CR1_TCIE);
        }
    }
    if ((status & USART_ISR_TC) != 0U && (uart->CR1 & USART_CR1_TCIE) != 0U) {
        CLEAR_BIT(uart->CR1, USART_CR1_TCIE);
        port->event(IO_EVENT_TX_END);
    }
}

void UartIo_DmaIrq(uart_dev_t dev)
{
    io_port_t *port = UartIo_Port(dev);
    APP_ASSERT(port != NULL);
    DmaIo_Irq(port);
}

void UartIo_Start(uart_dev_t dev, const io_request_t *request)
{
    io_port_t *port = UartIo_Port(dev);
    APP_ASSERT(port != NULL);
    APP_ASSERT(request != NULL);
    port->tx_pos = 0U;
    port->active = (io_request_t *)request;
    UartIo_StartPort(port, request);
}

void UartIo_Stop(uart_dev_t dev)
{
    io_port_t *port = UartIo_Port(dev);
    APP_ASSERT(port != NULL);
    UartIo_StopPort(port);
    DmaIo_Stop(port->tx);
    port->active = NULL;
}

void UartIo_DmaComplete(io_port_t *port, io_event_t event)
{
    (void)event;
    CLEAR_BIT(port->uart->CR3, USART_CR3_DMAT);
    SET_BIT(port->uart->CR1, USART_CR1_TCIE);
}

io_status_t UartIo_RunTx(uart_dev_t dev, io_request_t *request)
{
    io_port_t *port = UartIo_Port(dev);
    APP_ASSERT((port != NULL) && (request != NULL) && (request->tx != NULL) &&
               (request->length > 0U) && (request->timeout > 0U));
    uint32_t start = osKernelGetTickCount();
    (void)osThreadFlagsClear(IO_EVENT_RX_END | IO_EVENT_TX_END | IO_EVENT_ERROR);
    uint32_t irq = __get_PRIMASK();
    __disable_irq();
    UartIo_Start(dev, request);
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
            uint32_t current = osThreadFlagsGet();
            if ((current & IO_EVENT_ERROR) != 0U) {
                result = IO_HARDWARE_ERROR;
            } else {
                result = IO_OK;
            }
            break;
        }
    }

    irq = __get_PRIMASK();
    __disable_irq();
    UartIo_Stop(dev);
    __set_PRIMASK(irq);
    return result;
}

void UartIo_HandleTxMsg(uart_dev_t dev, const uart_msg_t *msg, uint32_t timeout)
{
    APP_ASSERT(msg != NULL);
    io_request_t queued = { .operation = IO_OP_TRANSFER, .tx = msg->data,
                            .length = msg->length, .timeout = timeout };
    io_request_t *req = &queued;
    if (msg->cmd == UART_CMD_TX_SYNC) {
        req = msg->sync;
    }
    req->result = UartIo_RunTx(dev, req);
    if (msg->cmd == UART_CMD_TX_SYNC) {
        (void)osThreadFlagsSet(msg->sync->waiter, IO_EVENT_IO_DONE);
    }
}

io_status_t UartIo_Enqueue(uart_dev_t dev, const void *data, uint16_t length)
{
    io_port_t *port = UartIo_Port(dev);
    APP_ASSERT((port != NULL) && (data != NULL) && (length > 0U) && (length <= IO_UART_MAX_MESSAGE));
    uint32_t ipsr = __get_IPSR();
    uint32_t primask = __get_PRIMASK();
    osKernelState_t state = osKernelGetState();
    if ((port->queue == NULL) || (ipsr != 0U) || (primask != 0U) || (state != osKernelRunning)) {
        return IO_NOT_READY;
    }
    uart_msg_t msg;
    msg.cmd = UART_CMD_TX;
    msg.length = length;
    (void)memcpy(msg.data, data, length);
    osStatus_t st = osMessageQueuePut(port->queue, &msg, 0U, 0U);
    if (st == osOK) {
        return IO_OK;
    }
    if (st == osErrorResource) {
        return IO_QUEUE_FULL;
    }
    return IO_NOT_READY;
}

io_status_t UartIo_Transfer(uart_dev_t dev, const uint8_t *tx, uint8_t *rx_buf,
                             uint16_t length, uint32_t timeout)
{
    io_port_t *port = UartIo_Port(dev);
    APP_ASSERT((port != NULL) && (tx != NULL) && (rx_buf == NULL) &&
               (length > 0U) && (timeout > 0U) && (timeout != osWaitForever));
    uint32_t ipsr = __get_IPSR();
    uint32_t primask = __get_PRIMASK();
    osKernelState_t state = osKernelGetState();
    if ((port->queue == NULL) || (ipsr != 0U) || (primask != 0U) || (state != osKernelRunning)) {
        return IO_NOT_READY;
    }
    io_request_t req = { .operation = IO_OP_TRANSFER, .tx = tx, .length = length,
                         .timeout = timeout, .waiter = osThreadGetId() };
    APP_ASSERT(req.waiter != NULL);
    (void)osThreadFlagsClear(IO_EVENT_IO_DONE);
    io_status_t res = IO_NOT_READY;
    uart_msg_t msg;
    msg.cmd = UART_CMD_TX_SYNC;
    msg.sync = &req;
    osStatus_t put_st = osMessageQueuePut(port->queue, &msg, 0U, 0U);
    if (put_st == osOK) {
        uint32_t flags = osThreadFlagsWait(IO_EVENT_IO_DONE, osFlagsWaitAny, timeout + 200U);
        if ((flags & osFlagsError) == 0U) {
            res = req.result;
        } else {
            res = IO_TIMEOUT;
        }
    }
    return res;
}

void UartIo_WriteBlocking(uart_dev_t dev, const void *data, uint16_t length)
{
    io_port_t *port = UartIo_Port(dev);
    if ((port == NULL) || (port->uart == NULL) || (data == NULL) || (length == 0U)) {
        return;
    }
    USART_TypeDef *uart = port->uart;
    const uint8_t *bytes = (const uint8_t *)data;
    for (uint16_t i = 0U; i < length; ++i) {
        uint32_t guard = 200000U;
        while (((uart->ISR & USART_ISR_TXE_TXFNF) == 0U) && (guard > 0U)) {
            --guard;
        }
        uart->TDR = bytes[i];
    }
    uint32_t tc_guard = 200000U;
    while (((uart->ISR & USART_ISR_TC) == 0U) && (tc_guard > 0U)) {
        --tc_guard;
    }
}
