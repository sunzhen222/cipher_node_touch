/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file    stm32f4xx_hal_timebase_tim.c
  * @brief   HAL time base based on the hardware TIM.
  ******************************************************************************
  * @attention
  *
  * Copyright (c) 2024 STMicroelectronics.
  * All rights reserved.
  *
  * This software is licensed under terms that can be found in the LICENSE file
  * in the root directory of this software component.
  * If no LICENSE file comes with this software, it is provided AS-IS.
  *
  ******************************************************************************
  */
/* USER CODE END Header */

#include "stm32f4xx_hal.h"
#include "stm32f4xx_it.h"
#include "rtos_expand.h"

#define TIMEBASE_HZ     1000000

/* Called with interrupts masked so a rollover and its fractional count agree. */
static uint32_t ReadTimebaseUs(void)
{
    uint32_t fraction = TIM2->CNT;
    if ((TIM2->SR & TIM_SR_UIF) != 0) {
        TIM2->SR = 0;
        uwTick += 1000;
        fraction = TIM2->CNT;
    }
    return fraction;
}

HAL_StatusTypeDef HAL_InitTick(uint32_t tickPriority)
{
    if (tickPriority >= (1 << __NVIC_PRIO_BITS)) {
        return HAL_ERROR;
    }
    uint32_t timerClock = HAL_RCC_GetPCLK1Freq();
    if ((RCC->CFGR & RCC_CFGR_PPRE1) != 0) {
        timerClock *= 2;
    }

    __HAL_RCC_TIM2_CLK_ENABLE();
    uint32_t irqMask = __get_PRIMASK();
    __disable_irq();
    TIM2->CR1 = 0;
    uint32_t fraction = ReadTimebaseUs();
    TIM2->PSC = timerClock / TIMEBASE_HZ - 1;
    TIM2->ARR = TIMEBASE_HZ - 1;
    TIM2->EGR = TIM_EGR_UG;
    TIM2->SR = 0;
    TIM2->CNT = fraction;
    TIM2->DIER = TIM_DIER_UIE;
    HAL_NVIC_SetPriority(TIM2_IRQn, tickPriority, 0);
    HAL_NVIC_EnableIRQ(TIM2_IRQn);
    uwTickPrio = tickPriority;
    TIM2->CR1 = TIM_CR1_CEN;
    __set_PRIMASK(irqMask);
    return HAL_OK;
}

void TIM2_IRQHandler(void)
{
    uint32_t irqMask = __get_PRIMASK();
    __disable_irq();
    ReadTimebaseUs();
    __set_PRIMASK(irqMask);
}

uint32_t HAL_GetTick(void)
{
    uint32_t irqMask = __get_PRIMASK();
    __disable_irq();
    uint32_t fraction = ReadTimebaseUs();
    uint32_t milliseconds = uwTick + fraction / 1000;
    __set_PRIMASK(irqMask);
    return milliseconds;
}

uint32_t GetMicroSecCount(void)
{
    uint32_t irqMask = __get_PRIMASK();
    __disable_irq();
    uint32_t fraction = ReadTimebaseUs();
    uint32_t microseconds = uwTick * 1000 + fraction;
    __set_PRIMASK(irqMask);
    return microseconds;
}

void HAL_SuspendTick(void)
{
    CLEAR_BIT(TIM2->CR1, TIM_CR1_CEN);
}

/* The caller masks interrupts while restoring time TIM2 missed in Stop. */
void AdvanceTimebaseUs(uint32_t elapsed)
{
    uint32_t fraction = ReadTimebaseUs() + elapsed;
    uwTick += (fraction / TIMEBASE_HZ) * 1000;
    TIM2->CNT = fraction % TIMEBASE_HZ;
}

void HAL_ResumeTick(void)
{
    SET_BIT(TIM2->CR1, TIM_CR1_CEN);
}

