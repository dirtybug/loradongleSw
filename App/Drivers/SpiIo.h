#ifndef SPI_IO_H
#define SPI_IO_H

#include "DmaIo.h"

typedef enum {
    SPI_RADIO_433 = 0,
    SPI_RADIO_868 = 1,
    SPI_RADIO_COUNT = 2
} spi_radio_id_t;

typedef enum {
    SPI_POWER_OFF = 0,
    SPI_POWER_ON  = 1
} spi_power_state_t;

/* STM32 LL SPI + DMA + SX126x power/reset/busy/RF-switch driver indexed by spi_radio_id_t enum. */
void SpiIo_Init(spi_radio_id_t radio, void (*on_event)(io_event_t event));
void SpiIo_BusyIrq(spi_radio_id_t radio);
void SpiIo_DmaIrq(spi_radio_id_t radio);
void SpiIo_Start(spi_radio_id_t radio, const uint8_t *tx, uint8_t *rx, uint16_t length);
void SpiIo_Stop(spi_radio_id_t radio);
io_status_t SpiIo_SetPower(spi_radio_id_t radio, spi_power_state_t state);
io_status_t SpiIo_SetRfSwitch(spi_radio_id_t radio, rf_switch_mode_t mode);
bool SpiIo_IsPowered(spi_radio_id_t radio);
io_status_t SpiIo_Prepare(spi_radio_id_t radio, uint32_t start, uint32_t timeout);
io_status_t SpiIo_WaitReadyAfterFrame(spi_radio_id_t radio, uint32_t start, uint32_t timeout);
io_status_t SpiIo_Submit(osMessageQueueId_t queue, osThreadId_t thread,
                          const void *message, io_request_t *request);

#endif
