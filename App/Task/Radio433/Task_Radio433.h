#ifndef TASK_RADIO_433_H
#define TASK_RADIO_433_H

#include "../../Drivers/DmaIo.h"
#include "../../Protocol/Sx126x/Sx126x.h"

osStatus_t Task_Radio433_Init(void);
void Task_Radio433_Task(void *argument);
void Task_Radio433_Event(io_event_t event);
void Task_Radio433_BusyIrq(void);
void Task_Radio433_DioIrq(void);
void Task_Radio433_DmaIrq(void);
bool Task_Radio433_PostCommand(const sx126x_cmd_t *cmd);
bool Task_Radio433_Step(void);
io_status_t Task_Radio433_RunTransfer(io_request_t *request);
io_status_t Task_Radio433_Transfer(const uint8_t *tx, uint8_t *rx, uint16_t length, uint32_t timeout);
io_status_t Task_Radio433_SetPower(bool enable);
io_status_t Task_Radio433_SetRfSwitch(rf_switch_mode_t mode);
bool Task_Radio433_IsPowered(void);

#endif
