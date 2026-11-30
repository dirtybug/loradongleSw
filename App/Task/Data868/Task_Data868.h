#ifndef TASK_DATA_868_H
#define TASK_DATA_868_H

#include "../../Drivers/UartIo.h"
#include "../../Protocol/Sx126x/Sx126x.h"

osStatus_t Task_Data868_Init(void);
void Task_Data868_Task(void *argument);
void Task_Data868_Event(io_event_t event);
void Task_Data868_UartIrq(void);
void Task_Data868_DmaIrq(void);
void Task_Data868_SetMode(sx126x_data_mode_t mode);
bool Task_Data868_Step(void);
io_status_t Task_Data868_Enqueue(const void *data, uint16_t length);
io_status_t Task_Data868_RunTx(io_request_t *request);
io_status_t Task_Data868_Transfer(const uint8_t *tx, uint8_t *rx, uint16_t length, uint32_t timeout);
void Task_Data868_OnRx(const uart_msg_t *message);

#endif
