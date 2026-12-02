#include "Driver_SPI.h"
#include "LPC17xx.h"
#include <cmath>

namespace {

#define ARM_SPI_DRV_VERSION ARM_DRIVER_VERSION_MAJOR_MINOR(2, 3)

const ARM_DRIVER_VERSION spi_driver_version = {
    ARM_SPI_API_VERSION,
    ARM_SPI_DRV_VERSION,
};

const ARM_SPI_CAPABILITIES spi_capabilities = {
    0u, // simplex
    0u, // ti_ssi
    0u, // microwire
    0u, // event_mode_fault
    0u,
};

struct Ssp1State {
    bool initialized;
    bool powered;
    bool busy;
    uint32_t bus_speed;
    uint32_t data_count;
    uint8_t default_tx;
    ARM_SPI_SignalEvent_t cb_event;
} ssp1 = {};

ARM_DRIVER_VERSION SPI1_GetVersion(void) {
    return spi_driver_version;
}

ARM_SPI_CAPABILITIES SPI1_GetCapabilities(void) {
    return spi_capabilities;
}

int32_t SPI1_Initialize(ARM_SPI_SignalEvent_t cb_event) {
    if (ssp1.initialized) {
        return ARM_DRIVER_OK;
    }
    ssp1.cb_event = cb_event;
    ssp1.default_tx = 0xFFu;
    ssp1.bus_speed = 1000000u;

    // Configure P0_7 (SCK1) and P0_9 (MOSI1) -> function 2 (0b10) in PINSEL0
    // Keep P0_6 (p8, LCD A0) and P0_8 (p6, LCD RST) untouched as GPIO.
    LPC_PINCON->PINSEL0 = (LPC_PINCON->PINSEL0 & ~((3UL << 14) | (3UL << 18))) |
                          ((2UL << 14) | (2UL << 18));

    ssp1.initialized = true;
    return ARM_DRIVER_OK;
}

int32_t SPI1_Uninitialize(void) {
    LPC_PINCON->PINSEL0 &= ~((3UL << 14) | (3UL << 18));
    ssp1.initialized = false;
    ssp1.powered = false;
    return ARM_DRIVER_OK;
}

int32_t SPI1_PowerControl(ARM_POWER_STATE state) {
    switch (state) {
    case ARM_POWER_OFF:
        LPC_SSP1->CR1 &= ~(1UL << 1);
        LPC_SC->PCONP &= ~(1UL << 10);
        ssp1.powered = false;
        return ARM_DRIVER_OK;
    case ARM_POWER_LOW:
        return ARM_DRIVER_ERROR_UNSUPPORTED;
    case ARM_POWER_FULL:
        if (!ssp1.initialized) {
            return ARM_DRIVER_ERROR;
        }
        // Enable SSP1 power/clock and set PCLK_SSP1 = CCLK
        LPC_SC->PCONP |= (1UL << 10);
        LPC_SC->PCLKSEL0 = (LPC_SC->PCLKSEL0 & ~(3UL << 20)) | (1UL << 20);
        LPC_SSP1->CR1 &= ~(1UL << 1);
        ssp1.powered = true;
        return ARM_DRIVER_OK;
    }
    return ARM_DRIVER_ERROR_PARAMETER;
}

int32_t set_ssp1_speed(uint32_t hz) {
    if (hz == 0u) {
        return ARM_DRIVER_ERROR_PARAMETER;
    }
    const uint32_t pclk = SystemCoreClock;
    for (uint32_t prescaler = 2u; prescaler <= 254u; prescaler += 2u) {
        const float prescale_hz = static_cast<float>(pclk / prescaler);
        int32_t divider = static_cast<int32_t>(std::floor((prescale_hz / static_cast<float>(hz)) + 0.5f));
        if (divider < 1) {
            divider = 1;
        }
        if (divider <= 256) {
            LPC_SSP1->CPSR = prescaler;
            LPC_SSP1->CR0 = (LPC_SSP1->CR0 & ~0xFF00UL) | (static_cast<uint32_t>(divider - 1) << 8);
            ssp1.bus_speed = (pclk / prescaler) / static_cast<uint32_t>(divider);
            return ARM_DRIVER_OK;
        }
    }
    return ARM_DRIVER_ERROR_PARAMETER;
}

int32_t SPI1_Control(uint32_t control, uint32_t arg) {
    if (!ssp1.powered) {
        return ARM_DRIVER_ERROR;
    }

    const uint32_t cmd = control & ARM_SPI_CONTROL_Msk;
    if (cmd == ARM_SPI_SET_BUS_SPEED) {
        const bool was_en = (LPC_SSP1->CR1 & (1UL << 1)) != 0u;
        LPC_SSP1->CR1 &= ~(1UL << 1);
        const int32_t rc = set_ssp1_speed(arg);
        if (was_en) LPC_SSP1->CR1 |= (1UL << 1);
        return rc;
    }
    if (cmd == ARM_SPI_GET_BUS_SPEED) {
        return static_cast<int32_t>(ssp1.bus_speed);
    }
    if (cmd == ARM_SPI_SET_DEFAULT_TX_VALUE) {
        ssp1.default_tx = static_cast<uint8_t>(arg & 0xFFu);
        return ARM_DRIVER_OK;
    }
    if (cmd == ARM_SPI_ABORT_TRANSFER) {
        ssp1.busy = false;
        return ARM_DRIVER_OK;
    }
    if (cmd == ARM_SPI_MODE_INACTIVE) {
        LPC_SSP1->CR1 &= ~(1UL << 1);
        return ARM_DRIVER_OK;
    }
    if (cmd != ARM_SPI_MODE_MASTER) {
        return ARM_SPI_ERROR_MODE;
    }

    const uint32_t fmt = control & ARM_SPI_FRAME_FORMAT_Msk;
    uint32_t spo = 0u, sph = 0u;
    switch (fmt) {
    case ARM_SPI_CPOL0_CPHA0: spo = 0u; sph = 0u; break;
    case ARM_SPI_CPOL0_CPHA1: spo = 0u; sph = 1u; break;
    case ARM_SPI_CPOL1_CPHA0: spo = 1u; sph = 0u; break;
    case ARM_SPI_CPOL1_CPHA1: spo = 1u; sph = 1u; break;
    default: return ARM_SPI_ERROR_FRAME_FORMAT;
    }

    const uint32_t bits = (control & ARM_SPI_DATA_BITS_Msk) >> ARM_SPI_DATA_BITS_Pos;
    if (bits < 4u || bits > 16u) {
        return ARM_SPI_ERROR_DATA_BITS;
    }
    if ((control & ARM_SPI_BIT_ORDER_Msk) != ARM_SPI_MSB_LSB) {
        return ARM_SPI_ERROR_BIT_ORDER;
    }

    LPC_SSP1->CR1 &= ~(1UL << 1); // Disable SSP1 during config
    LPC_SSP1->CR0 = (LPC_SSP1->CR0 & ~0x00FFUL) | ((bits - 1u) & 0x0Fu) | (spo << 6) | (sph << 7);
    LPC_SSP1->CR1 = 0u; // Master mode

    if (arg != 0u) {
        const int32_t rc = set_ssp1_speed(arg);
        if (rc != ARM_DRIVER_OK) {
            return rc;
        }
    }

    LPC_SSP1->CR1 |= (1UL << 1); // Enable SSP1
    return ARM_DRIVER_OK;
}

int32_t SPI1_Transfer(const void *data_out, void *data_in, uint32_t num) {
    if (!ssp1.powered) {
        return ARM_DRIVER_ERROR;
    }
    if (num == 0u) {
        return ARM_DRIVER_OK;
    }
    if (ssp1.busy) {
        return ARM_DRIVER_ERROR_BUSY;
    }

    ssp1.busy = true;
    ssp1.data_count = 0u;

    // Drain stale RX FIFO
    while (LPC_SSP1->SR & (1UL << 2)) {
        (void)LPC_SSP1->DR;
    }

    const uint8_t *tx = static_cast<const uint8_t *>(data_out);
    uint8_t *rx = static_cast<uint8_t *>(data_in);

    for (uint32_t i = 0u; i < num; ++i) {
        while (!(LPC_SSP1->SR & (1UL << 1))) {} // TNF
        LPC_SSP1->DR = tx ? tx[i] : ssp1.default_tx;
        while (!(LPC_SSP1->SR & (1UL << 2))) {} // RNE
        const uint8_t in_byte = static_cast<uint8_t>(LPC_SSP1->DR & 0xFFu);
        if (rx) {
            rx[i] = in_byte;
        }
        ++ssp1.data_count;
    }

    while (LPC_SSP1->SR & (1UL << 4)) {} // BSY
    ssp1.busy = false;

    if (ssp1.cb_event) {
        ssp1.cb_event(ARM_SPI_EVENT_TRANSFER_COMPLETE);
    }
    return ARM_DRIVER_OK;
}

int32_t SPI1_Send(const void *data, uint32_t num) {
    if (!data) {
        return ARM_DRIVER_ERROR_PARAMETER;
    }
    return SPI1_Transfer(data, nullptr, num);
}

int32_t SPI1_Receive(void *data, uint32_t num) {
    if (!data) {
        return ARM_DRIVER_ERROR_PARAMETER;
    }
    return SPI1_Transfer(nullptr, data, num);
}

uint32_t SPI1_GetDataCount(void) {
    return ssp1.data_count;
}

ARM_SPI_STATUS SPI1_GetStatus(void) {
    ARM_SPI_STATUS s = {};
    s.busy = ssp1.busy ? 1u : 0u;
    return s;
}

} // namespace

extern "C" {
extern ARM_DRIVER_SPI Driver_SPI1;
ARM_DRIVER_SPI Driver_SPI1 = {
    SPI1_GetVersion,
    SPI1_GetCapabilities,
    SPI1_Initialize,
    SPI1_Uninitialize,
    SPI1_PowerControl,
    SPI1_Send,
    SPI1_Receive,
    SPI1_Transfer,
    SPI1_GetDataCount,
    SPI1_Control,
    SPI1_GetStatus,
};
}
