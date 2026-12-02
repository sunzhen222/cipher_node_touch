#include "touch_task.h"
#include "stdio.h"
#include "string.h"
#include "cmsis_os2.h"
#include "user_utils.h"
#include "lock_screen.h"
#include "user_msg.h"
#include "device_settings.h"

osThreadId_t g_touchTaskHandle;
osSemaphoreId_t g_touchSem = NULL;
TouchStatus_t g_touchStatus = {0};

static void TouchTask(void *argument);
static void TouchIntHandler(void);


void CreateTouchTask(void)
{
    const osThreadAttr_t touchTaskAttributes = {
        .name = "TouchTask",
        .stack_size = 1024 * 1,
        .priority = (osPriority_t) osPriorityHigh7,
    };
    g_touchTaskHandle = osThreadNew(TouchTask, NULL, &touchTaskAttributes);
}


TouchStatus_t *GetTouchStatus(void)
{
    return &g_touchStatus;
}


static void TouchTask(void *argument)
{
    uint32_t waitTime;
    UNUSED(argument);
    g_touchSem = osSemaphoreNew(20, 0, NULL);
    TouchInit(TouchIntHandler);
    osDelay(50);

    while (1) {
        bool locked = IsScreenLocked();
        bool touchWake = DeviceSettingsGetTouchWakeupEnabled();
        waitTime = (!locked || touchWake) && g_touchStatus.touch ? 1000 : osWaitForever;
        ClearLockScreenTime();
        if (locked && touchWake) {
            PubValueMsg(BACKGROUND_MSG_UNLOCK_SCREEN, 0);
        }
        osSemaphoreAcquire(g_touchSem, waitTime);
        osKernelLock();
        locked = IsScreenLocked();
        if (!locked || touchWake) {
            TouchGetStatus(&g_touchStatus);
        } else {
            g_touchStatus = (TouchStatus_t) {
                0
            };
        }
        osKernelUnlock();
    }
}

static void TouchIntHandler(void)
{
    osSemaphoreRelease(g_touchSem);
}

