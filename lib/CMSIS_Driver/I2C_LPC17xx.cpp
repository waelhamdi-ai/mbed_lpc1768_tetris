#include "Driver_I2C.h"
#include "LPC17xx.h"

namespace {

#define ARM_I2C_DRV_VERSION ARM_DRIVER_VERSION_MAJOR_MINOR(2, 4)

const ARM_DRIVER_VERSION i2c_driver_version = {
    ARM_I2C_API_VERSION,
    ARM_I2C_DRV_VERSION,
};

const ARM_I2C_CAPABILITIES i2c_capabilities = {
    0u, // address_10_bit
    0u,
};

struct I2c2State {
    bool initialized;
    bool powered;
    bool busy;
    bool mode_master;
    bool dir_rx;
    int32_t data_count;
    ARM_I2C_SignalEvent_t cb_event;
} i2c2 = {};

constexpr uint32_t I2C_TIMEOUT = 100000u;

inline bool wait_si() {
    uint32_t t = 0u;
    while (!(LPC_I2C2->I2CONSET & (1UL << 3))) {
        if (++t > I2C_TIMEOUT) {
            return false;
        }
    }
    return true;
}

inline void i2c2_stop() {
    LPC_I2C2->I2CONSET = (1UL << 4); // STO
    LPC_I2C2->I2CONCLR = (1UL << 3); // Clear SI
    uint32_t t = 0u;
    while (LPC_I2C2->I2CONSET & (1UL << 4)) {
        if (++t > I2C_TIMEOUT) {
            break;
        }
    }
}

inline int32_t i2c2_start() {
    const bool was_si = (LPC_I2C2->I2CONSET & (1UL << 3)) != 0u;
    LPC_I2C2->I2CONCLR = (1UL << 5) | (1UL << 4) | (1UL << 2);
    LPC_I2C2->I2CONSET = (1UL << 5) | (1UL << 2); // STA | AA
    if (was_si) {
        LPC_I2C2->I2CONCLR = (1UL << 3);
    }
    if (!wait_si()) {
        return -1;
    }
    const uint32_t st = LPC_I2C2->I2STAT;
    LPC_I2C2->I2CONCLR = (1UL << 5); // Clear STA
    return static_cast<int32_t>(st);
}

inline int32_t i2c2_write_byte(uint8_t val) {
    LPC_I2C2->I2DAT = val;
    LPC_I2C2->I2CONCLR = (1UL << 3);
    if (!wait_si()) {
        return -1;
    }
    return static_cast<int32_t>(LPC_I2C2->I2STAT);
}

inline int32_t i2c2_read_byte(bool last, uint8_t &out_byte) {
    if (last) {
        LPC_I2C2->I2CONCLR = (1UL << 2); // NACK
    } else {
        LPC_I2C2->I2CONSET = (1UL << 2); // ACK
    }
    LPC_I2C2->I2CONCLR = (1UL << 3);
    if (!wait_si()) {
        return -1;
    }
    out_byte = static_cast<uint8_t>(LPC_I2C2->I2DAT & 0xFFu);
    return static_cast<int32_t>(LPC_I2C2->I2STAT);
}

ARM_DRIVER_VERSION I2C2_GetVersion(void) {
    return i2c_driver_version;
}

ARM_I2C_CAPABILITIES I2C2_GetCapabilities(void) {
    return i2c_capabilities;
}

int32_t I2C2_Initialize(ARM_I2C_SignalEvent_t cb_event) {
    if (i2c2.initialized) {
        return ARM_DRIVER_OK;
    }
    i2c2.cb_event = cb_event;

    // P0_10 (SDA2, p28) and P0_11 (SCL2, p27) -> function 2 (0b10), open-drain, PullNone
    LPC_PINCON->PINSEL0 = (LPC_PINCON->PINSEL0 & ~(0xFUL << 20)) | (0xAUL << 20);
    LPC_PINCON->PINMODE0 = (LPC_PINCON->PINMODE0 & ~(0xFUL << 20)) | (0xAUL << 20);
    LPC_PINCON->PINMODE_OD0 |= (1UL << 10) | (1UL << 11);

    i2c2.initialized = true;
    return ARM_DRIVER_OK;
}

int32_t I2C2_Uninitialize(void) {
    LPC_PINCON->PINSEL0 &= ~(0xFUL << 20);
    i2c2.initialized = false;
    i2c2.powered = false;
    return ARM_DRIVER_OK;
}

int32_t I2C2_PowerControl(ARM_POWER_STATE state) {
    switch (state) {
    case ARM_POWER_OFF:
        LPC_I2C2->I2CONCLR = 0x6C;
        LPC_SC->PCONP &= ~(1UL << 26);
        i2c2.powered = false;
        return ARM_DRIVER_OK;
    case ARM_POWER_LOW:
        return ARM_DRIVER_ERROR_UNSUPPORTED;
    case ARM_POWER_FULL:
        if (!i2c2.initialized) {
            return ARM_DRIVER_ERROR;
        }
        LPC_SC->PCONP |= (1UL << 26);          // Power I2C2
        LPC_SC->PCLKSEL1 &= ~(3UL << 20);      // PCLK_I2C2 = CCLK / 4 (24 MHz)
        const uint32_t pulse = (SystemCoreClock / 4u) / 200000u; // 100 kHz
        LPC_I2C2->I2SCLL = pulse;
        LPC_I2C2->I2SCLH = pulse;
        LPC_I2C2->I2CONCLR = 0x3C;
        LPC_I2C2->I2CONSET = (1UL << 6);       // I2EN
        i2c2.powered = true;
        return ARM_DRIVER_OK;
    }
    return ARM_DRIVER_ERROR_PARAMETER;
}

int32_t I2C2_Control(uint32_t control, uint32_t arg) {
    if (!i2c2.powered) {
        return ARM_DRIVER_ERROR;
    }
    switch (control) {
    case ARM_I2C_BUS_SPEED: {
        uint32_t hz = 100000u;
        if (arg == ARM_I2C_BUS_SPEED_STANDARD) {
            hz = 100000u;
        } else if (arg == ARM_I2C_BUS_SPEED_FAST) {
            hz = 400000u;
        } else {
            return ARM_DRIVER_ERROR_UNSUPPORTED;
        }
        const uint32_t pulse = (SystemCoreClock / 4u) / (hz * 2u);
        LPC_I2C2->I2SCLL = pulse;
        LPC_I2C2->I2SCLH = pulse;
        return ARM_DRIVER_OK;
    }
    case ARM_I2C_ABORT_TRANSFER:
        i2c2_stop();
        i2c2.busy = false;
        return ARM_DRIVER_OK;
    case ARM_I2C_BUS_CLEAR:
        i2c2_stop();
        return ARM_DRIVER_OK;
    default:
        return ARM_DRIVER_ERROR_UNSUPPORTED;
    }
}

int32_t I2C2_MasterTransmit(uint32_t addr, const uint8_t *data, uint32_t num, bool xfer_pending) {
    if (!i2c2.powered || (!data && num > 0u)) {
        return ARM_DRIVER_ERROR_PARAMETER;
    }
    if (i2c2.busy) {
        return ARM_DRIVER_ERROR_BUSY;
    }

    i2c2.busy = true;
    i2c2.mode_master = true;
    i2c2.dir_rx = false;
    i2c2.data_count = 0;

    int32_t st = i2c2_start();
    if (st != 0x08 && st != 0x10) {
        i2c2_stop();
        i2c2.busy = false;
        return ARM_DRIVER_ERROR_TIMEOUT;
    }

    st = i2c2_write_byte(static_cast<uint8_t>((addr & 0x7Fu) << 1));
    if (st != 0x18) {
        i2c2_stop();
        i2c2.busy = false;
        if (i2c2.cb_event) i2c2.cb_event(ARM_I2C_EVENT_ADDRESS_NACK);
        return ARM_DRIVER_ERROR;
    }

    for (uint32_t i = 0u; i < num; ++i) {
        st = i2c2_write_byte(data[i]);
        if (st != 0x28) {
            i2c2_stop();
            i2c2.busy = false;
            return ARM_DRIVER_ERROR;
        }
        ++i2c2.data_count;
    }

    if (!xfer_pending) {
        i2c2_stop();
    }
    i2c2.busy = false;
    if (i2c2.cb_event) i2c2.cb_event(ARM_I2C_EVENT_TRANSFER_DONE);
    return ARM_DRIVER_OK;
}

int32_t I2C2_MasterReceive(uint32_t addr, uint8_t *data, uint32_t num, bool xfer_pending) {
    if (!i2c2.powered || !data || num == 0u) {
        return ARM_DRIVER_ERROR_PARAMETER;
    }
    if (i2c2.busy) {
        return ARM_DRIVER_ERROR_BUSY;
    }

    i2c2.busy = true;
    i2c2.mode_master = true;
    i2c2.dir_rx = true;
    i2c2.data_count = 0;

    int32_t st = i2c2_start();
    if (st != 0x08 && st != 0x10) {
        i2c2_stop();
        i2c2.busy = false;
        return ARM_DRIVER_ERROR_TIMEOUT;
    }

    st = i2c2_write_byte(static_cast<uint8_t>(((addr & 0x7Fu) << 1) | 1u));
    if (st != 0x40) {
        i2c2_stop();
        i2c2.busy = false;
        if (i2c2.cb_event) i2c2.cb_event(ARM_I2C_EVENT_ADDRESS_NACK);
        return ARM_DRIVER_ERROR;
    }

    for (uint32_t i = 0u; i < num; ++i) {
        const bool last = (i == num - 1u);
        uint8_t b = 0u;
        st = i2c2_read_byte(last, b);
        if (st != (last ? 0x58 : 0x50)) {
            i2c2_stop();
            i2c2.busy = false;
            return ARM_DRIVER_ERROR;
        }
        data[i] = b;
        ++i2c2.data_count;
    }

    if (!xfer_pending) {
        i2c2_stop();
    }
    i2c2.busy = false;
    if (i2c2.cb_event) i2c2.cb_event(ARM_I2C_EVENT_TRANSFER_DONE);
    return ARM_DRIVER_OK;
}

int32_t I2C2_SlaveTransmit(const uint8_t *data, uint32_t num) {
    (void)data; (void)num;
    return ARM_DRIVER_ERROR_UNSUPPORTED;
}

int32_t I2C2_SlaveReceive(uint8_t *data, uint32_t num) {
    (void)data; (void)num;
    return ARM_DRIVER_ERROR_UNSUPPORTED;
}

int32_t I2C2_GetDataCount(void) {
    return i2c2.data_count;
}

ARM_I2C_STATUS I2C2_GetStatus(void) {
    ARM_I2C_STATUS s = {};
    s.busy = i2c2.busy ? 1u : 0u;
    s.mode = i2c2.mode_master ? 1u : 0u;
    s.direction = i2c2.dir_rx ? 1u : 0u;
    return s;
}

} // namespace

extern "C" {
extern ARM_DRIVER_I2C Driver_I2C2;
ARM_DRIVER_I2C Driver_I2C2 = {
    I2C2_GetVersion,
    I2C2_GetCapabilities,
    I2C2_Initialize,
    I2C2_Uninitialize,
    I2C2_PowerControl,
    I2C2_MasterTransmit,
    I2C2_MasterReceive,
    I2C2_SlaveTransmit,
    I2C2_SlaveReceive,
    I2C2_GetDataCount,
    I2C2_Control,
    I2C2_GetStatus,
};
}
