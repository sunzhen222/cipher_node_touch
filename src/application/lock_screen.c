#include "lock_screen.h"
#include "drv_lcd.h"
#include "drv_uart.h"
#include "drv_button.h"
#include "drv_touch.h"
#include "user_msg.h"
#include "user_utils.h"
#include "device_settings.h"
#include "at_command.h"
#include "lora.h"
#include "background_task.h"
#include "battery.h"
#include "mqtt.h"
#include "ui_msg.h"

#define LOCK_SCREEN_TICK                                    1000
#define LOCK_SCREEN_TIME_MAX_SECONDS                        3600

static void ReleaseHandler(void);
static void LockScreenTimerFunc(void *argument);

static osTimerId_t g_lockScreenTimer;
static volatile uint32_t g_lockScreenTick;
static volatile bool g_screenLocked;
static bool g_touchSuspended;


void LockScreenInit(void)
{
    RegisterButtonEvent(BUTTON_EVENT_RELEASE, ReleaseHandler);
    g_lockScreenTimer = osTimerNew(LockScreenTimerFunc, osTimerPeriodic, NULL, NULL);
    g_lockScreenTick = 0;
    g_screenLocked = false;
    osTimerStart(g_lockScreenTimer, LOCK_SCREEN_TICK);
}

void ClearLockScreenTime(void)
{
    g_lockScreenTick = 0;
}

void LockScreen(void)
{
    if (g_screenLocked) {
        return;
    }
    AtCommandLock();
    WifiRadioSuspend();
    ResetMqttConnection();
    AtCommandUnlock();
    g_screenLocked = true;
    LoraSuspend();
    bool touchWake = DeviceSettingsGetTouchWakeupEnabled();
    g_touchSuspended = !touchWake;
    if (g_touchSuspended) {
        TouchOnOff(false);
    }
    osTimerStop(g_lockScreenTimer);
    ClearLockScreenTime();
    SetLcdBackLight(0);
    LcdClose(g_touchSuspended);
    PubValueMsg(UI_MSG_DISPLAY_SLEEP, 0);
    UiMsgWifiStatus_t wifiStatus = {0};
    SendUiMsg(UI_MSG_CODE_WIFI, &wifiStatus, sizeof(wifiStatus));
    Uart1Suspend();
    BatteryStatus battery = GetBatteryStatus();
    BackgroundSetPeriodicEnabled(battery != BATTERY_NORMAL);
}

void UnlockScreen(void)
{
    if (!g_screenLocked) {
        return;
    }
    g_screenLocked = false;
    Uart1Init();
    Uart1Start();
    LoraResume();
    BackgroundSetPeriodicEnabled(true);
    osTimerStart(g_lockScreenTimer, LOCK_SCREEN_TICK);
    ClearLockScreenTime();
    LcdOpen();
    if (g_touchSuspended) {
        TouchOnOff(true);
        g_touchSuspended = false;
    }
    PubValueMsg(UI_MSG_REFRESH, 0);
    osDelay(50);
    SetLcdBackLight(DeviceSettingsGetBrightness());
    AtCommandLock();
    WifiRadioResume();
    AtCommandUnlock();
}

bool IsScreenLocked(void)
{
    return g_screenLocked;
}

static void ReleaseHandler(void)
{
    if (g_screenLocked) {
        PubValueMsg(BACKGROUND_MSG_UNLOCK_SCREEN, 0);
    } else {
        PubValueMsg(BACKGROUND_MSG_LOCK_SCREEN, 0);
    }
}

static void LockScreenTimerFunc(void *argument)
{
    uint32_t lockScreenTime;
    uint32_t lockScreenTimeout;

    UNUSED(argument);
    lockScreenTime = DeviceSettingsGetLockScreenTime();
    if (lockScreenTime > LOCK_SCREEN_TIME_MAX_SECONDS) {
        ClearLockScreenTime();
        return;
    }

    g_lockScreenTick += LOCK_SCREEN_TICK;
    lockScreenTimeout = lockScreenTime * LOCK_SCREEN_TICK;
    if (g_lockScreenTick >= lockScreenTimeout) {
        g_lockScreenTick = 0;
        PubValueMsg(BACKGROUND_MSG_LOCK_SCREEN, 0);
    }
}
