#include "ui_task.h"
#include "cmsis_os.h"
#include "lvgl.h"
#include "lv_port_disp.h"
#include "lv_port_indev.h"
#include "page.h"
#include "pages_declare.h"
#include "status_bar.h"
#include "drv_lcd.h"
#include "user_utils.h"
#include "user_msg.h"
#include "lv_theme_pocket.h"
#include "drv_timer.h"
#include "device_settings.h"
#include "snapshot.h"

#define BACKLIGHT_START_DELAY_MS    100


osThreadId_t g_uiTaskHandle;

static void UiTask(void *argument);


void CreateUiTask(void)
{
    const osThreadAttr_t testtTask_attributes = {
        .name = "UiTask",
        .stack_size = 1024 * 16,
        .priority = (osPriority_t) osPriorityHigh,
    };
    g_uiTaskHandle = osThreadNew(UiTask, NULL, &testtTask_attributes);
}

static void UiTask(void *argument)
{
    UNUSED(argument);
    Message_t rcvMsg;
    osStatus_t ret;
    uint32_t waitTime = 0;
    bool starting = true;
    lv_display_t *disp;
    lv_theme_t *theme;

    lv_init();
    lv_tick_set_cb(HAL_GetTick);
    lv_port_disp_init();
    lv_port_indev_init();
    disp = lv_display_get_default();
    bool displaySleeping = false;
    theme = lv_theme_pocket_init(disp);
    lv_display_set_theme(disp, theme);

    CreateStatusBar();
    EnterNewPage(&g_homePage);
    SetLcdBackLight(0);
    RegisterButtonSnapshot();
    uint32_t startTick = HAL_GetTick();

    while (1) {
        ret = osMessageQueueGet(g_uiQueue, &rcvMsg, NULL, waitTime);
        if (ret == osOK) {
            switch (rcvMsg.id) {
            case UI_MSG_USER_EVENT: {
                //printf("code=%lu,data_addr=%p,dataLen=%lu\n", rcvMsg.value, rcvMsg.buffer, rcvMsg.length);
                HandleCurrentPageMsg(rcvMsg.value, rcvMsg.buffer, rcvMsg.length);
                HandleStatusBarMsg(rcvMsg.value, rcvMsg.buffer, rcvMsg.length);
            }
            break;
            case UI_MSG_HOME: {
                BackToRootPage();
            }
            break;
            case UI_MSG_REFRESH: {
                if (displaySleeping) {
                    lv_display_enable_invalidation(disp, true);
                    displaySleeping = false;
                }
                lv_obj_invalidate(lv_screen_active());
                lv_refr_now(disp);
            }
            break;
            case UI_MSG_DISPLAY_SLEEP: {
                if (!displaySleeping) {
                    lv_display_enable_invalidation(disp, false);
                    displaySleeping = true;
                }
            }
            break;
            case UI_MSG_RELOAD_THEME: {
                printf("reload UI theme\n");
                theme = lv_theme_pocket_init(disp);
                lv_display_set_theme(disp, theme);
            }
            break;
            default:
                break;
            }
            if (rcvMsg.buffer != NULL) {
                SRAM_FREE(rcvMsg.buffer);
            }
        }
        waitTime = osWaitForever;
        if (!displaySleeping) {
            waitTime = lv_timer_handler();
        }
        if (starting) {
            uint32_t elapsed = HAL_GetTick() - startTick;
            if (elapsed >= BACKLIGHT_START_DELAY_MS) {
                starting = false;
                SetLcdBackLight(DeviceSettingsGetBrightness());
            } else if (waitTime > BACKLIGHT_START_DELAY_MS - elapsed) {
                waitTime = BACKLIGHT_START_DELAY_MS - elapsed;
            }
        }
    }
}
