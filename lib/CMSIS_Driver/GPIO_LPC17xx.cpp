#include "Driver_GPIO.h"
#include "LPC17xx.h"

namespace {

inline bool decode_pin(ARM_GPIO_Pin_t pin, uint32_t &port, uint32_t &bit) {
    port = static_cast<uint32_t>(pin) >> 5;
    bit = static_cast<uint32_t>(pin) & 0x1Fu;
    return port <= 4u;
}

inline LPC_GPIO_TypeDef *gpio_regs(uint32_t port) {
    return reinterpret_cast<LPC_GPIO_TypeDef *>(LPC_GPIO0_BASE + (port << 5));
}

int32_t GPIO_Setup(ARM_GPIO_Pin_t pin, ARM_GPIO_SignalEvent_t cb_event) {
    (void)cb_event;
    uint32_t port = 0, bit = 0;
    if (!decode_pin(pin, port, bit)) {
        return ARM_GPIO_ERROR_PIN;
    }

    // Enable GPIO block power/clock
    LPC_SC->PCONP |= (1UL << 15);

    // Configure PINSEL = 00 (GPIO function)
    const uint32_t idx = port * 2u + (bit >> 4);
    const uint32_t shift = (bit & 0xFu) << 1;
    volatile uint32_t *pinsel = &LPC_PINCON->PINSEL0;
    pinsel[idx] &= ~(0x3UL << shift);

    return ARM_DRIVER_OK;
}

int32_t GPIO_SetDirection(ARM_GPIO_Pin_t pin, ARM_GPIO_DIRECTION direction) {
    uint32_t port = 0, bit = 0;
    if (!decode_pin(pin, port, bit)) {
        return ARM_GPIO_ERROR_PIN;
    }
    LPC_GPIO_TypeDef *reg = gpio_regs(port);
    if (direction == ARM_GPIO_OUTPUT) {
        reg->FIODIR |= (1UL << bit);
    } else {
        reg->FIODIR &= ~(1UL << bit);
    }
    return ARM_DRIVER_OK;
}

int32_t GPIO_SetOutputMode(ARM_GPIO_Pin_t pin, ARM_GPIO_OUTPUT_MODE mode) {
    uint32_t port = 0, bit = 0;
    if (!decode_pin(pin, port, bit)) {
        return ARM_GPIO_ERROR_PIN;
    }
    volatile uint32_t *pinmode_od = &LPC_PINCON->PINMODE_OD0;
    if (mode == ARM_GPIO_OPEN_DRAIN) {
        pinmode_od[port] |= (1UL << bit);
    } else {
        pinmode_od[port] &= ~(1UL << bit);
    }
    return ARM_DRIVER_OK;
}

int32_t GPIO_SetPullResistor(ARM_GPIO_Pin_t pin, ARM_GPIO_PULL_RESISTOR resistor) {
    uint32_t port = 0, bit = 0;
    if (!decode_pin(pin, port, bit)) {
        return ARM_GPIO_ERROR_PIN;
    }
    // LPC17xx PINMODE values: 00 = PullUp, 10 = PullNone, 11 = PullDown
    uint32_t val = 2u;
    switch (resistor) {
    case ARM_GPIO_PULL_UP:   val = 0u; break;
    case ARM_GPIO_PULL_NONE: val = 2u; break;
    case ARM_GPIO_PULL_DOWN: val = 3u; break;
    }

    const uint32_t idx = port * 2u + (bit >> 4);
    const uint32_t shift = (bit & 0xFu) << 1;
    volatile uint32_t *pinmode = &LPC_PINCON->PINMODE0;
    pinmode[idx] = (pinmode[idx] & ~(0x3UL << shift)) | (val << shift);
    return ARM_DRIVER_OK;
}

int32_t GPIO_SetEventTrigger(ARM_GPIO_Pin_t pin, ARM_GPIO_EVENT_TRIGGER trigger) {
    (void)pin;
    if (trigger != ARM_GPIO_TRIGGER_NONE) {
        return ARM_DRIVER_ERROR_UNSUPPORTED;
    }
    return ARM_DRIVER_OK;
}

void GPIO_SetOutput(ARM_GPIO_Pin_t pin, uint32_t val) {
    uint32_t port = 0, bit = 0;
    if (!decode_pin(pin, port, bit)) {
        return;
    }
    LPC_GPIO_TypeDef *reg = gpio_regs(port);
    if (val != 0u) {
        reg->FIOSET = (1UL << bit);
    } else {
        reg->FIOCLR = (1UL << bit);
    }
}

uint32_t GPIO_GetInput(ARM_GPIO_Pin_t pin) {
    uint32_t port = 0, bit = 0;
    if (!decode_pin(pin, port, bit)) {
        return 0u;
    }
    return (gpio_regs(port)->FIOPIN >> bit) & 1UL;
}

} // namespace

extern "C" {
extern ARM_DRIVER_GPIO Driver_GPIO0;
ARM_DRIVER_GPIO Driver_GPIO0 = {
    GPIO_Setup,
    GPIO_SetDirection,
    GPIO_SetOutputMode,
    GPIO_SetPullResistor,
    GPIO_SetEventTrigger,
    GPIO_SetOutput,
    GPIO_GetInput,
};
}
