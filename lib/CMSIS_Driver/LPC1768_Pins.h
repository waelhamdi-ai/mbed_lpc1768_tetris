#pragma once

#include "Driver_GPIO.h"
#include "Driver_I2C.h"
#include "Driver_SPI.h"

#ifdef __cplusplus
extern "C" {
#endif

extern ARM_DRIVER_GPIO Driver_GPIO0;
extern ARM_DRIVER_SPI  Driver_SPI1;
extern ARM_DRIVER_I2C  Driver_I2C2;

#ifdef __cplusplus
}
#endif

// CMSIS GPIO pin encoding for NXP LPC1768: (port << 5) | bit
#define LPC_GPIO_PIN(port, bit) ((ARM_GPIO_Pin_t)(((uint32_t)(port) << 5) | ((uint32_t)(bit) & 0x1Fu)))

// mbed Application Board pin mappings (verified against LPC1768 PinNames.h)
#define APP_PIN_LCD_RST     LPC_GPIO_PIN(0, 8)   // p6
#define APP_PIN_LCD_A0      LPC_GPIO_PIN(0, 6)   // p8
#define APP_PIN_LCD_CS      LPC_GPIO_PIN(0, 18)  // p11

#define APP_PIN_JOY_DOWN    LPC_GPIO_PIN(0, 17)  // p12
#define APP_PIN_JOY_LEFT    LPC_GPIO_PIN(0, 15)  // p13
#define APP_PIN_JOY_CENTER  LPC_GPIO_PIN(0, 16)  // p14
#define APP_PIN_JOY_UP      LPC_GPIO_PIN(0, 23)  // p15
#define APP_PIN_JOY_RIGHT   LPC_GPIO_PIN(0, 24)  // p16

#define APP_PIN_LED_RED     LPC_GPIO_PIN(2, 3)   // p23 (active-low)
#define APP_PIN_LED_GREEN   LPC_GPIO_PIN(2, 2)   // p24 (active-low)
#define APP_PIN_LED_BLUE    LPC_GPIO_PIN(2, 1)   // p25 (active-low)
