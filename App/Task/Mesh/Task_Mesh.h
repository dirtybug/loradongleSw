#ifndef TASK_MESH_H
#define TASK_MESH_H

#include "../../Drivers/UartIo.h"

osStatus_t Task_Mesh_Init(void);
void Task_Mesh_Task(void *argument);
void Task_Mesh_Event(io_event_t event);
void Task_Mesh_UartIrq(void);
void Task_Mesh_DmaIrq(void);
io_status_t Task_Mesh_Enqueue(const void *data, uint16_t length);
io_status_t Task_Mesh_Transfer(const uint8_t *tx, uint8_t *rx, uint16_t length, uint32_t timeout);
void Task_Mesh_OnRx(const uart_msg_t *message);

#endif
