/*
 * Copyright (c) 2023 ARM Limited. All rights reserved.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef DRIVER_GPIO_H_
#define DRIVER_GPIO_H_

#include "Driver_Common.h"

#ifdef __cplusplus
extern "C" {
#endif

#define ARM_GPIO_API_VERSION ARM_DRIVER_VERSION_MAJOR_MINOR(1, 0)

#define _ARM_Driver_GPIO_(n) Driver_GPIO##n
#define ARM_Driver_GPIO_(n)  _ARM_Driver_GPIO_(n)

typedef uint32_t ARM_GPIO_Pin_t;

typedef enum {
    ARM_GPIO_INPUT,
    ARM_GPIO_OUTPUT
} ARM_GPIO_DIRECTION;

typedef enum {
    ARM_GPIO_PUSH_PULL,
    ARM_GPIO_OPEN_DRAIN
} ARM_GPIO_OUTPUT_MODE;

typedef enum {
    ARM_GPIO_PULL_NONE,
    ARM_GPIO_PULL_UP,
    ARM_GPIO_PULL_DOWN
} ARM_GPIO_PULL_RESISTOR;

typedef enum {
    ARM_GPIO_TRIGGER_NONE,
    ARM_GPIO_TRIGGER_RISING_EDGE,
    ARM_GPIO_TRIGGER_FALLING_EDGE,
    ARM_GPIO_TRIGGER_EITHER_EDGE
} ARM_GPIO_EVENT_TRIGGER;

#define ARM_GPIO_EVENT_RISING_EDGE  (1UL << 0)
#define ARM_GPIO_EVENT_FALLING_EDGE (1UL << 1)
#define ARM_GPIO_EVENT_EITHER_EDGE  (1UL << 2)

#define ARM_GPIO_ERROR_PIN          (ARM_DRIVER_ERROR_SPECIFIC - 1)

typedef void (*ARM_GPIO_SignalEvent_t)(ARM_GPIO_Pin_t pin, uint32_t event);

typedef struct _ARM_DRIVER_GPIO {
    int32_t  (*Setup)           (ARM_GPIO_Pin_t pin, ARM_GPIO_SignalEvent_t cb_event);
    int32_t  (*SetDirection)    (ARM_GPIO_Pin_t pin, ARM_GPIO_DIRECTION direction);
    int32_t  (*SetOutputMode)   (ARM_GPIO_Pin_t pin, ARM_GPIO_OUTPUT_MODE mode);
    int32_t  (*SetPullResistor) (ARM_GPIO_Pin_t pin, ARM_GPIO_PULL_RESISTOR resistor);
    int32_t  (*SetEventTrigger) (ARM_GPIO_Pin_t pin, ARM_GPIO_EVENT_TRIGGER trigger);
    void     (*SetOutput)       (ARM_GPIO_Pin_t pin, uint32_t val);
    uint32_t (*GetInput)        (ARM_GPIO_Pin_t pin);
} const ARM_DRIVER_GPIO;

#ifdef __cplusplus
}
#endif

#endif /* DRIVER_GPIO_H_ */
