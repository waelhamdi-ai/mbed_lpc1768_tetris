#include "Lcd128x32.h"
#include "mbed.h"
#include <cctype>
#include <cstring>

namespace {

// Compact 3x5 pixel font (5 rows, bits 2..0)
struct Glyph3x5 {
    char ch;
    uint8_t rows[5];
};

const Glyph3x5 FONT_3X5[] = {
    {' ', {0, 0, 0, 0, 0}},
    {'0', {7, 5, 5, 5, 7}},
    {'1', {2, 6, 2, 2, 7}},
    {'2', {7, 1, 7, 4, 7}},
    {'3', {7, 1, 7, 1, 7}},
    {'4', {5, 5, 7, 1, 1}},
    {'5', {7, 4, 7, 1, 7}},
    {'6', {7, 4, 7, 5, 7}},
    {'7', {7, 1, 1, 1, 1}},
    {'8', {7, 5, 7, 5, 7}},
    {'9', {7, 5, 7, 1, 7}},
    {'A', {2, 5, 7, 5, 5}},
    {'B', {6, 5, 6, 5, 6}},
    {'C', {7, 4, 4, 4, 7}},
    {'D', {6, 5, 5, 5, 6}},
    {'E', {7, 4, 6, 4, 7}},
    {'F', {7, 4, 6, 4, 4}},
    {'G', {7, 4, 5, 5, 7}},
    {'H', {5, 5, 7, 5, 5}},
    {'I', {7, 2, 2, 2, 7}},
    {'J', {1, 1, 1, 5, 7}},
    {'K', {5, 5, 6, 5, 5}},
    {'L', {4, 4, 4, 4, 7}},
    {'M', {5, 7, 5, 5, 5}},
    {'N', {6, 5, 5, 5, 5}},
    {'O', {7, 5, 5, 5, 7}},
    {'P', {7, 5, 7, 4, 4}},
    {'Q', {7, 5, 5, 7, 1}},
    {'R', {6, 5, 6, 5, 5}},
    {'S', {7, 4, 7, 1, 7}},
    {'T', {7, 2, 2, 2, 2}},
    {'U', {5, 5, 5, 5, 7}},
    {'V', {5, 5, 5, 5, 2}},
    {'W', {5, 5, 5, 7, 5}},
    {'X', {5, 5, 2, 5, 5}},
    {'Y', {5, 5, 2, 2, 2}},
    {'Z', {7, 1, 2, 4, 7}},
    {':', {0, 2, 0, 2, 0}},
    {'-', {0, 0, 7, 0, 0}},
    {'!', {2, 2, 2, 0, 2}},
    {'<', {1, 2, 4, 2, 1}},
    {'>', {4, 2, 1, 2, 4}},
    {'/', {1, 1, 2, 4, 4}},
    {'.', {0, 0, 0, 0, 2}},
    {'+', {0, 2, 7, 2, 0}},
};

// Bold 4x6 pixel font (6 rows, bits 3..0)
struct Glyph4x6 {
    char ch;
    uint8_t rows[6];
};

const Glyph4x6 FONT_4X6[] = {
    {' ', {0x0, 0x0, 0x0, 0x0, 0x0, 0x0}},
    {'0', {0x6, 0x9, 0x9, 0x9, 0x9, 0x6}},
    {'1', {0x2, 0x6, 0x2, 0x2, 0x2, 0x7}},
    {'2', {0x6, 0x9, 0x2, 0x4, 0x8, 0xF}},
    {'3', {0xE, 0x1, 0x6, 0x1, 0x1, 0xE}},
    {'4', {0x9, 0x9, 0x9, 0xF, 0x1, 0x1}},
    {'5', {0xF, 0x8, 0xE, 0x1, 0x1, 0xE}},
    {'6', {0x7, 0x8, 0xE, 0x9, 0x9, 0x6}},
    {'7', {0xF, 0x1, 0x2, 0x4, 0x4, 0x4}},
    {'8', {0x6, 0x9, 0x6, 0x9, 0x9, 0x6}},
    {'9', {0x6, 0x9, 0x9, 0x7, 0x1, 0xE}},
    {'A', {0x6, 0x9, 0x9, 0xF, 0x9, 0x9}},
    {'B', {0xE, 0x9, 0xE, 0x9, 0x9, 0xE}},
    {'C', {0x7, 0x8, 0x8, 0x8, 0x8, 0x7}},
    {'D', {0xE, 0x9, 0x9, 0x9, 0x9, 0xE}},
    {'E', {0xF, 0x8, 0xE, 0x8, 0x8, 0xF}},
    {'F', {0xF, 0x8, 0xE, 0x8, 0x8, 0x8}},
    {'G', {0x7, 0x8, 0xB, 0x9, 0x9, 0x7}},
    {'H', {0x9, 0x9, 0xF, 0x9, 0x9, 0x9}},
    {'I', {0xE, 0x4, 0x4, 0x4, 0x4, 0xE}},
    {'J', {0x1, 0x1, 0x1, 0x9, 0x9, 0x6}},
    {'K', {0x9, 0xA, 0xC, 0xA, 0x9, 0x9}},
    {'L', {0x8, 0x8, 0x8, 0x8, 0x8, 0xF}},
    {'M', {0x9, 0xF, 0xF, 0x9, 0x9, 0x9}},
    {'N', {0x9, 0xD, 0xB, 0x9, 0x9, 0x9}},
    {'O', {0x6, 0x9, 0x9, 0x9, 0x9, 0x6}},
    {'P', {0xE, 0x9, 0x9, 0xE, 0x8, 0x8}},
    {'Q', {0x6, 0x9, 0x9, 0xB, 0x6, 0x1}},
    {'R', {0xE, 0x9, 0x9, 0xE, 0xA, 0x9}},
    {'S', {0x7, 0x8, 0x6, 0x1, 0x1, 0xE}},
    {'T', {0xF, 0x6, 0x6, 0x6, 0x6, 0x6}},
    {'U', {0x9, 0x9, 0x9, 0x9, 0x9, 0x6}},
    {'V', {0x9, 0x9, 0x9, 0x9, 0x6, 0x6}},
    {'W', {0x9, 0x9, 0x9, 0xF, 0xF, 0x9}},
    {'X', {0x9, 0x9, 0x6, 0x6, 0x9, 0x9}},
    {'Y', {0x9, 0x9, 0x6, 0x6, 0x6, 0x6}},
    {'Z', {0xF, 0x1, 0x2, 0x4, 0x8, 0xF}},
    {':', {0x0, 0x4, 0x0, 0x0, 0x4, 0x0}},
    {'.', {0x0, 0x0, 0x0, 0x0, 0x0, 0x4}},
    {'!', {0x4, 0x4, 0x4, 0x4, 0x0, 0x4}},
    {'-', {0x0, 0x0, 0xF, 0x0, 0x0, 0x0}},
};

const uint8_t *find_glyph_3x5(char c) {
    char uc = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    for (const auto &g : FONT_3X5) {
        if (g.ch == uc) {
            return g.rows;
        }
    }
    return FONT_3X5[0].rows;
}

const uint8_t *find_glyph_4x6(char c) {
    char uc = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    for (const auto &g : FONT_4X6) {
        if (g.ch == uc) {
            return g.rows;
        }
    }
    return FONT_4X6[0].rows;
}

} // namespace

Lcd128x32::Lcd128x32(ARM_DRIVER_SPI *spi,
                     ARM_DRIVER_GPIO *gpio,
                     ARM_GPIO_Pin_t rst_pin,
                     ARM_GPIO_Pin_t a0_pin,
                     ARM_GPIO_Pin_t cs_pin)
    : _spi(spi),
      _gpio(gpio),
      _rst(rst_pin),
      _a0(a0_pin),
      _cs(cs_pin),
      _orient(Orientation::PortraitCW),
      _contrast(0x17),
      _inverted(false) {
    std::memset(_buffer, 0, sizeof(_buffer));
}

void Lcd128x32::wr_cmd(uint8_t cmd) {
    _gpio->SetOutput(_a0, 0u);
    _gpio->SetOutput(_cs, 0u);
    _spi->Send(&cmd, 1u);
    _gpio->SetOutput(_cs, 1u);
}

void Lcd128x32::init(uint8_t contrast) {
    // Configure LCD control pins via CMSIS-Driver GPIO
    _gpio->Setup(_rst, nullptr);
    _gpio->SetDirection(_rst, ARM_GPIO_OUTPUT);
    _gpio->SetOutputMode(_rst, ARM_GPIO_PUSH_PULL);

    _gpio->Setup(_a0, nullptr);
    _gpio->SetDirection(_a0, ARM_GPIO_OUTPUT);
    _gpio->SetOutputMode(_a0, ARM_GPIO_PUSH_PULL);

    _gpio->Setup(_cs, nullptr);
    _gpio->SetDirection(_cs, ARM_GPIO_OUTPUT);
    _gpio->SetOutputMode(_cs, ARM_GPIO_PUSH_PULL);

    _gpio->SetOutput(_cs, 1u);
    _gpio->SetOutput(_a0, 0u);

    // Initialize SSP1 SPI controller via CMSIS-Driver SPI (Mode 3, 8-bit, 10 MHz)
    _spi->Initialize(nullptr);
    _spi->PowerControl(ARM_POWER_FULL);
    _spi->Control(ARM_SPI_MODE_MASTER |
                      ARM_SPI_CPOL1_CPHA1 |
                      ARM_SPI_MSB_LSB |
                      ARM_SPI_DATA_BITS(8) |
                      ARM_SPI_SS_MASTER_UNUSED,
                  10000000u);

    _gpio->SetOutput(_rst, 0u);
    wait_us(50000);
    _gpio->SetOutput(_rst, 1u);
    wait_us(50000);

    wr_cmd(0xAE); // Display OFF
    wr_cmd(0xA2); // LCD bias 1/9
    wr_cmd(0xA0); // ADC select: normal
    wr_cmd(0xC8); // COM output scan direction: reverse
    wr_cmd(0x22); // Voltage regulator internal resistor ratio
    wr_cmd(0x2F); // Power control: booster, regulator, follower ON
    wr_cmd(0x40); // Display start line = 0
    wr_cmd(0xA4); // Normal display
    wr_cmd(0xA6); // Non-inverted
    _contrast = 0xFF;
    set_contrast(contrast);
    wr_cmd(0xAF); // Display ON

    clear();
    flush();
}

void Lcd128x32::set_contrast(uint8_t contrast) {
    contrast &= 0x3F;
    if (contrast == _contrast) {
        return;
    }
    _contrast = contrast;
    wr_cmd(0x81);
    wr_cmd(_contrast);
}

void Lcd128x32::set_inverted(bool inverted) {
    if (inverted == _inverted) {
        return;
    }
    _inverted = inverted;
    wr_cmd(_inverted ? 0xA7 : 0xA6);
}

void Lcd128x32::set_orientation(Orientation orient) {
    _orient = orient;
}

int Lcd128x32::width() const {
    return (_orient == Orientation::PortraitCW) ? PHYS_H : PHYS_W;
}

int Lcd128x32::height() const {
    return (_orient == Orientation::PortraitCW) ? PHYS_W : PHYS_H;
}

void Lcd128x32::clear() {
    std::memset(_buffer, 0, sizeof(_buffer));
}

void Lcd128x32::flush() {
    for (uint8_t page = 0; page < 4; ++page) {
        wr_cmd(static_cast<uint8_t>(0xB0 | page));
        wr_cmd(0x10);
        wr_cmd(0x00);

        _gpio->SetOutput(_a0, 1u);
        _gpio->SetOutput(_cs, 0u);
        _spi->Send(&_buffer[page * PHYS_W], PHYS_W);
        _gpio->SetOutput(_cs, 1u);
    }
}

void Lcd128x32::pixel(int x, int y, bool on) {
    int lx = 0;
    int ly = 0;
    if (_orient == Orientation::PortraitCW) {
        if (x < 0 || x >= PHYS_H || y < 0 || y >= PHYS_W) {
            return;
        }
        lx = y;
        ly = (PHYS_H - 1) - x;
    } else {
        if (x < 0 || x >= PHYS_W || y < 0 || y >= PHYS_H) {
            return;
        }
        lx = x;
        ly = y;
    }

    uint8_t &cell = _buffer[(ly >> 3) * PHYS_W + lx];
    const uint8_t mask = static_cast<uint8_t>(1u << (ly & 7));
    if (on) {
        cell |= mask;
    } else {
        cell &= static_cast<uint8_t>(~mask);
    }
}

void Lcd128x32::fill_rect(int x, int y, int w, int h, bool on) {
    for (int dy = 0; dy < h; ++dy) {
        for (int dx = 0; dx < w; ++dx) {
            pixel(x + dx, y + dy, on);
        }
    }
}

void Lcd128x32::hline(int x, int y, int w, bool on) {
    for (int dx = 0; dx < w; ++dx) {
        pixel(x + dx, y, on);
    }
}

void Lcd128x32::vline(int x, int y, int h, bool on) {
    for (int dy = 0; dy < h; ++dy) {
        pixel(x, y + dy, on);
    }
}

void Lcd128x32::rect(int x, int y, int w, int h, bool on) {
    if (w <= 0 || h <= 0) {
        return;
    }
    hline(x, y, w, on);
    hline(x, y + h - 1, w, on);
    vline(x, y, h, on);
    vline(x + w - 1, y, h, on);
}

void Lcd128x32::draw_char(int x, int y, char c, bool on) {
    const uint8_t *rows = find_glyph_3x5(c);
    for (int r = 0; r < 5; ++r) {
        const uint8_t bits = rows[r];
        for (int col = 0; col < 3; ++col) {
            if (bits & (1u << (2 - col))) {
                pixel(x + col, y + r, on);
            }
        }
    }
}

void Lcd128x32::draw_text(int x, int y, const char *str, bool on) {
    int cursor = x;
    while (*str) {
        draw_char(cursor, y, *str, on);
        cursor += 4;
        ++str;
    }
}

void Lcd128x32::draw_char_bold(int x, int y, char c, bool on) {
    const uint8_t *rows = find_glyph_4x6(c);
    for (int r = 0; r < 6; ++r) {
        const uint8_t bits = rows[r];
        for (int col = 0; col < 4; ++col) {
            if (bits & (1u << (3 - col))) {
                pixel(x + col, y + r, on);
            }
        }
    }
}

void Lcd128x32::draw_text_bold(int x, int y, const char *str, bool on) {
    int cursor = x;
    while (*str) {
        draw_char_bold(cursor, y, *str, on);
        cursor += 5;
        ++str;
    }
}
