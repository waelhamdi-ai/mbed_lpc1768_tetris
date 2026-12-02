# Tetris for mbed NXP LPC1768 + Application Board (CMSIS-Driver + PlatformIO)

Full-screen Tetris for the **mbed LPC1768** mounted on the **mbed Application Board** (`C12832` 128×32 LCD, 5-way joystick, speaker, Pot 1, RGB LED, and MMA7660 accelerometer), using **ARM CMSIS-Driver** APIs directly against LPC1768 hardware registers (`LPC17xx.h`).

## CMSIS-Driver Architecture (`lib/CMSIS_Driver/`)
- **`Driver_SPI.h` / `SPI_LPC17xx.cpp` (`Driver_SPI1`):** Drives `LPC_SSP1` (`P0_7` SCK1, `P0_9` MOSI1, Mode 3, 10 MHz) via `LPC_SC->PCONP`, `PCLKSEL0`, `LPC_PINCON->PINSEL0`, and `LPC_SSP1` registers for the ST7565R LCD.
- **`Driver_GPIO.h` / `GPIO_LPC17xx.cpp` (`Driver_GPIO0`):** Drives `LPC_GPIO0`/`LPC_GPIO2` (`FIODIR`, `FIOSET`, `FIOCLR`, `FIOPIN`) and `LPC_PINCON` (`PINSEL`, `PINMODE`, `PINMODE_OD`) for the 5-way joystick (`p12`–`p16`), LCD control lines (`RST`, `A0`, `CS`), and RGB LED (`p23`–`p25`).
- **`Driver_I2C.h` / `I2C_LPC17xx.cpp` (`Driver_I2C2`):** Drives `LPC_I2C2` (`P0_10` SDA2, `P0_11` SCL2) at 100 kHz for the onboard **MMA7660** accelerometer (`0x4C`).

## Gameplay Features
- **Full-Screen Playfield:** `BIG 4×4` (`7×28` Portrait / `7×25` Flat) or `STD` (`10×22` Portrait `3×5` / `10×20` Flat `5×3`).
- **Speaker Volume Control (`0..10` / `MUTE`):** Twist **Pot 1 (`p19`)** anytime or adjust `VL:` in the Title/Pause menu (`cubic` PWM duty curve on `p26`).
- **Korobeiniki Theme + Priority SFX**, **Hold Piece** (hold Up `0.42s`), **Pause Menu** (hold Center `0.6s`), **Marathon & Sprint 40**, **Optional Tilt Mode**, and **Flash High-Score Saving** (`FlashIAP`).
