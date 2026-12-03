#ifndef _DRV_I2C_H
#define _DRV_I2C_H

#include "stdint.h"
#include "stdbool.h"
#include "stm32f4xx_hal.h"

extern I2C_HandleTypeDef hi2c1;
extern I2C_HandleTypeDef hi2c2;

void I2cInit(void);
void I2cScan(void);
void I2c1SetEnabled(bool enabled);
bool I2c1IsEnabled(void);
bool GetFirstI2cDeviceAddr(I2C_HandleTypeDef *hi2c, uint8_t *addr);

#endif
