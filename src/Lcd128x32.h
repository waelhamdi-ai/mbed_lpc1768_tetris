#pragma once

#include "Driver_GPIO.h"
#include "Driver_SPI.h"
#include "LPC1768_Pins.h"
#include <cstdint>

/**
 * ST7565R driver for the Newhaven NHD-C12832A1Z 128x32 LCD on the
 * mbed Application Board, built directly on ARM CMSIS-Driver APIs
 * (ARM_DRIVER_SPI + ARM_DRIVER_GPIO).
 */
class Lcd128x32 {
public:
    enum class Orientation {
        PortraitCW, // Held 90 deg clockwise (32x128 vertical, joystick bottom-left)
        Landscape   // Held flat as labeled (128x32 horizontal, joystick bottom-right)
    };

    static constexpr int PHYS_W = 128;
    static constexpr int PHYS_H = 32;

    Lcd128x32(ARM_DRIVER_SPI *spi = &Driver_SPI1,
              ARM_DRIVER_GPIO *gpio = &Driver_GPIO0,
              ARM_GPIO_Pin_t rst_pin = APP_PIN_LCD_RST,
              ARM_GPIO_Pin_t a0_pin  = APP_PIN_LCD_A0,
              ARM_GPIO_Pin_t cs_pin  = APP_PIN_LCD_CS);

    void init(uint8_t contrast = 0x17);
    void set_contrast(uint8_t contrast);
    void set_inverted(bool inverted);
    void set_orientation(Orientation orient);
    Orientation orientation() const { return _orient; }

    int width() const;
    int height() const;

    void clear();
    void flush();

    void pixel(int x, int y, bool on = true);
    void fill_rect(int x, int y, int w, int h, bool on = true);
    void rect(int x, int y, int w, int h, bool on = true);
    void hline(int x, int y, int w, bool on = true);
    void vline(int x, int y, int h, bool on = true);

    void draw_char(int x, int y, char c, bool on = true);
    void draw_text(int x, int y, const char *str, bool on = true);

    void draw_char_bold(int x, int y, char c, bool on = true);
    void draw_text_bold(int x, int y, const char *str, bool on = true);

private:
    void wr_cmd(uint8_t cmd);

    ARM_DRIVER_SPI *_spi;
    ARM_DRIVER_GPIO *_gpio;
    ARM_GPIO_Pin_t _rst;
    ARM_GPIO_Pin_t _a0;
    ARM_GPIO_Pin_t _cs;
    Orientation _orient;
    uint8_t _contrast;
    bool _inverted;
    uint8_t _buffer[PHYS_W * (PHYS_H / 8)];
};
