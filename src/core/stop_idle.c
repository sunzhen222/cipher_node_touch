#include "stm32f4xx_hal.h"
#include "cmsis_os2.h"
#include "FreeRTOS.h"
#include "task.h"
#include "lock_screen.h"
#include "rtos_expand.h"

#define RTC_SUBSECOND_COUNTS    16384
#define RTC_COUNTS_PER_MINUTE   (60 * RTC_SUBSECOND_COUNTS)
#define RTC_WAKEUP_FAST         3
#define RTC_WAKEUP_CALENDAR     4
#define STOP_MIN_TICKS          8
#define STOP_MAX_TICKS          250
#define STOP_MARGIN_TICKS       4
#define STOP_IDLE_RTC_SECONDS   16

static uint32_t g_rtcHz;
volatile uint32_t g_stopCount;
extern void vPortSuppressTicksAndSleep(TickType_t expectedIdle);

static bool WaitBits(volatile uint32_t *reg, uint32_t mask, uint32_t value)
{
    uint32_t start = HAL_GetTick();
    while ((*reg & mask) != value) {
        uint32_t elapsed = HAL_GetTick() - start;
        if (elapsed >= 20) {
            return false;
        }
    }
    return true;
}

static uint32_t ReadRtcCount(void)
{
    uint32_t seconds;
    uint32_t fraction;
    uint32_t nextSeconds;
    uint32_t nextFraction;
    do {
        seconds = RTC->TR & (RTC_TR_ST | RTC_TR_SU);
        fraction = RTC->SSR;
        nextSeconds = RTC->TR & (RTC_TR_ST | RTC_TR_SU);
        nextFraction = RTC->SSR;
    } while (seconds != nextSeconds || fraction != nextFraction);
    seconds = (seconds >> 4) * 10 + (seconds & 15);
    return seconds * RTC_SUBSECOND_COUNTS + RTC_SUBSECOND_COUNTS - 1 - fraction;
}

static uint32_t RtcElapsed(uint32_t before)
{
    uint32_t after = ReadRtcCount();
    if (after < before) {
        after += RTC_COUNTS_PER_MINUTE;
    }
    return after - before;
}

void PrepareStopClock(void)
{
    DBGMCU->CR &= ~(DBGMCU_CR_DBG_SLEEP | DBGMCU_CR_DBG_STOP);
    if (g_rtcHz != 0) {
        return;
    }
    uint32_t prescalers = (1 << RTC_PRER_PREDIV_A_Pos) | (RTC_SUBSECOND_COUNTS - 1);
    uint32_t source = RCC->BDCR & RCC_BDCR_RTCSEL;
    if (source != 0 && (source != RCC_BDCR_RTCSEL_1 || RTC->PRER != prescalers)) {
        return;
    }
    HAL_PWR_EnableBkUpAccess();
    RCC->CSR |= RCC_CSR_LSION;
    bool ready = WaitBits(&RCC->CSR, RCC_CSR_LSIRDY, RCC_CSR_LSIRDY);
    if (!ready) {
        return;
    }
    RCC->BDCR |= RCC_BDCR_RTCSEL_1 | RCC_BDCR_RTCEN;
    RTC->WPR = 0xca;
    RTC->WPR = 0x53;
    RTC->ISR |= RTC_ISR_INIT;
    ready = WaitBits(&RTC->ISR, RTC_ISR_INITF, RTC_ISR_INITF);
    if (ready) {
        RTC->PRER = prescalers;
        /* Both SSR and the wake timer count LSI/2. Bypass calendar shadows. */
        RTC->CR = RTC_CR_BYPSHAD | RTC_CR_WUTIE | RTC_WAKEUP_FAST;
    }
    RTC->ISR &= ~RTC_ISR_INIT;
    RTC->WPR = 0xff;
    if (!ready) {
        return;
    }
    osDelay(2);
    uint32_t before = ReadRtcCount();
    uint32_t startUs = GetMicroSecCount();
    osDelay(200);
    uint32_t elapsedUs = GetMicroSecCount() - startUs;
    uint32_t counts = RtcElapsed(before);
    uint32_t hz = ((uint64_t)counts * 1000000 + elapsedUs / 2) / elapsedUs;
    if (hz < 8000 || hz > 25000) {
        return;
    }
    EXTI->PR = EXTI_PR_PR22;
    EXTI->RTSR |= EXTI_RTSR_TR22;
    EXTI->IMR |= EXTI_IMR_MR22;
    HAL_NVIC_SetPriority(RTC_WKUP_IRQn, 5, 0);
    HAL_NVIC_EnableIRQ(RTC_WKUP_IRQn);
    g_rtcHz = hz;
}

static void ClearWakeTimer(void)
{
    RTC->CR &= ~RTC_CR_WUTE;
    RTC->ISR &= ~RTC_ISR_WUTF;
    EXTI->PR = EXTI_PR_PR22;
    NVIC_ClearPendingIRQ(RTC_WKUP_IRQn);
}

void RTC_WKUP_IRQHandler(void)
{
    RTC->WPR = 0xca;
    RTC->WPR = 0x53;
    ClearWakeTimer();
    RTC->WPR = 0xff;
}

static void RestorePll(void)
{
    RCC->CR |= RCC_CR_HSEON;
    bool ready = WaitBits(&RCC->CR, RCC_CR_HSERDY, RCC_CR_HSERDY);
    if (ready) {
        RCC->CR |= RCC_CR_PLLON;
        ready = WaitBits(&RCC->CR, RCC_CR_PLLRDY, RCC_CR_PLLRDY);
    }
    if (ready) {
        MODIFY_REG(RCC->CFGR, RCC_CFGR_SW, RCC_CFGR_SW_PLL);
        ready = WaitBits(&RCC->CFGR, RCC_CFGR_SWS, RCC_CFGR_SWS_PLL);
    }
    if (!ready) {
        NVIC_SystemReset();
    }
}

void SuppressIdleTicks(uint32_t expectedIdle)
{
    bool locked = IsScreenLocked();
    uint32_t serial = (RCC->APB1ENR & RCC_APB1ENR_USART2EN) | (RCC->APB2ENR & RCC_APB2ENR_USART1EN);
    uint32_t dma = DMA1_Stream5->CR | DMA2_Stream1->CR | DMA2_Stream3->CR;
    if (!locked || g_rtcHz == 0 || expectedIdle < STOP_MIN_TICKS || serial != 0 || (dma & DMA_SxCR_EN) != 0 ||
            (RCC->AHB2ENR & RCC_AHB2ENR_OTGFSEN) != 0 || (TIM3->CR1 & TIM_CR1_CEN) != 0 || TIM1->CCR1 != 0) {
        vPortSuppressTicksAndSleep(expectedIdle);
        return;
    }

    __disable_irq();
    eSleepModeStatus status = eTaskConfirmSleepModeStatus();
    if (status == eAbortSleep || (RTC->ISR & RTC_ISR_WUTWF) == 0) {
        __enable_irq();
        return;
    }
    uint32_t countsPerTick = SystemCoreClock / 1000;
    uint32_t control = SysTick->CTRL;
    SysTick->CTRL = control & ~SysTick_CTRL_ENABLE_Msk;
    uint32_t remaining = SysTick->VAL;
    if (remaining == 0 || (SCB->ICSR & SCB_ICSR_PENDSTSET_Msk) != 0) {
        SysTick->CTRL = control;
        __enable_irq();
        return;
    }
    uint32_t before = ReadRtcCount();
    uint32_t startUs = GetMicroSecCount();
    uint32_t duration = expectedIdle < STOP_MAX_TICKS ? expectedIdle : STOP_MAX_TICKS;
    uint32_t wakeClock = RTC_WAKEUP_FAST;
    uint32_t wakeReload = (duration - STOP_MARGIN_TICKS) * g_rtcHz / 1000 - 1;
    uint32_t deepSleepTicks = (STOP_IDLE_RTC_SECONDS * RTC_SUBSECOND_COUNTS * 1000) / g_rtcHz;
    if (status == eNoTasksWaitingTimeout && expectedIdle > deepSleepTicks + STOP_MARGIN_TICKS) {
        wakeClock = RTC_WAKEUP_CALENDAR;
        wakeReload = STOP_IDLE_RTC_SECONDS - 1;
    }
    RTC->WPR = 0xca;
    RTC->WPR = 0x53;
    MODIFY_REG(RTC->CR, RTC_CR_WUCKSEL, wakeClock);
    RTC->WUTR = wakeReload;
    RTC->CR |= RTC_CR_WUTE;
    uint32_t rngControl = RNG->CR;
    RNG->CR = rngControl & ~RNG_CR_RNGEN;
    MODIFY_REG(PWR->CR, PWR_CR_PDDS | PWR_CR_LPDS, PWR_CR_LPDS | PWR_CR_FPDS);
    SCB->SCR |= SCB_SCR_SLEEPDEEP_Msk;
    __DSB();
    __WFI();
    __ISB();
    SCB->SCR &= ~SCB_SCR_SLEEPDEEP_Msk;
    ClearWakeTimer();
    RTC->WPR = 0xff;
    bool enteredStop = (RCC->CFGR & RCC_CFGR_SWS) != RCC_CFGR_SWS_PLL;
    if (enteredStop) {
        RestorePll();
        g_stopCount++;
    }
    RNG->CR = rngControl;
    uint32_t counts = RtcElapsed(before);
    uint32_t elapsedUs = ((uint64_t)counts * 1000000 + g_rtcHz / 2) / g_rtcHz;
    uint32_t runningUs = GetMicroSecCount() - startUs;
    if (elapsedUs > runningUs) {
        AdvanceTimebaseUs(elapsedUs - runningUs);
    } else {
        elapsedUs = runningUs;
    }
    uint32_t cycles = elapsedUs * (countsPerTick / 1000) + countsPerTick - remaining;
    uint32_t ticks = cycles / countsPerTick;
    uint32_t step = ticks < expectedIdle ? ticks : expectedIdle - 1;
    vTaskStepTick(step);
    /* If the oscillator restart straddled a deadline, let the normal tick path
     * unblock every due task when the scheduler resumes. */
    for (uint32_t i = step; i < ticks; i++) {
        xTaskIncrementTick();
    }
    uint32_t reload = countsPerTick - cycles % countsPerTick - 1;
    SysTick->LOAD = reload > 0 ? reload : 1;
    SysTick->VAL = 0;
    SysTick->CTRL = control;
    __DSB();
    SysTick->LOAD = countsPerTick - 1;
    __enable_irq();
}
