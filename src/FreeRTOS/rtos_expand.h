/**************************************************************************************************
 * Copyright (c) Larrie studio. 2020-2023. All rights reserved.
 * Description: rtos extends functionality
 * Author: leon sun
 * Create: 2022-6-24
 ************************************************************************************************/


#ifndef _RTOS_EXPAND_H
#define _RTOS_EXPAND_H

#define TASKS_FIRE_WATER_TICK       100

#include "stdint.h"

extern volatile uint32_t g_suppressedTicks;
extern volatile uint32_t g_stopCount;

void PrepareStopClock(void);
void SuppressIdleTicks(uint32_t expectedIdle);
void AdvanceTimebaseUs(uint32_t elapsed);

void PrintTasksStatus(void);
void ClrRunTimeStats(void);
uint32_t GetRunTimeCounter(void);
void ConfigureTimerForRunTimeStats(void);
uint32_t GetMicroSecCount(void);
void PrintTasksFireWaterData(void);

#endif
