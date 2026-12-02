#include "drv_power_switch.h"
#include "drv_gpio.h"
#include "stdio.h"
#include "hardware_version.h"

#define POWER_LCD_GPIO                  GPIOA
#define POWER_LCD_PIN                   GPIO_PIN_4

#define POWER_WIFI_LOW_VERSION_GPIO     GPIOB
#define POWER_WIFI_LOW_VERSION_PIN      GPIO_PIN_2
#define POWER_WIFI_GPIO                 GPIOC
#define POWER_WIFI_PIN                  GPIO_PIN_8


void PowerSwitchInit(void)
{
    SetGpioOutput(POWER_LCD_GPIO, POWER_LCD_PIN, GPIO_PIN_SET);
    uint32_t version = GetHardwareVersion();
    if (version <= HW_VER_1_2) {
        SetGpioOutput(POWER_WIFI_LOW_VERSION_GPIO, POWER_WIFI_LOW_VERSION_PIN, GPIO_PIN_RESET);
    } else {
        SetGpioOutput(POWER_WIFI_GPIO, POWER_WIFI_PIN, GPIO_PIN_RESET);
    }
}

void PowerSwitchSetSource(PowerSource_t source, bool on)
{
    GPIO_PinState pinState = on ? GPIO_PIN_SET : GPIO_PIN_RESET;
    switch (source) {
    case POWER_SOURCE_LCD:
        if (on) {
            SetGpioOutput(POWER_LCD_GPIO, POWER_LCD_PIN, GPIO_PIN_SET);
        } else {
            SetGpioInput(POWER_LCD_GPIO, POWER_LCD_PIN, GPIO_PULLDOWN);
        }
        break;
    case POWER_SOURCE_WIFI: {
        uint32_t version = GetHardwareVersion();
        if (version <= HW_VER_1_2) {
            HAL_GPIO_WritePin(POWER_WIFI_LOW_VERSION_GPIO, POWER_WIFI_LOW_VERSION_PIN, pinState);
        } else {
            HAL_GPIO_WritePin(POWER_WIFI_GPIO, POWER_WIFI_PIN, pinState);
        }
        break;
    }
    default:
        break;
    }
}

