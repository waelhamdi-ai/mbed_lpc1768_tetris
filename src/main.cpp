#include "mbed.h"
#include "FlashIAP.h"
#include "Driver_GPIO.h"
#include "Driver_I2C.h"
#include "Driver_SPI.h"
#include "LPC1768_Pins.h"
#include "Lcd128x32.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {

// -----------------------------------------------------------------------------
// Mbed OS 5 / 6 timing helpers
// -----------------------------------------------------------------------------
inline void sleep_ms(uint32_t ms) {
#if MBED_MAJOR_VERSION >= 6
    ThisThread::sleep_for(std::chrono::milliseconds(ms));
#else
    wait_ms(ms);
#endif
}

inline uint32_t timer_ms(Timer &t) {
#if MBED_MAJOR_VERSION >= 6
    return static_cast<uint32_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(t.elapsed_time()).count());
#else
    return static_cast<uint32_t>(t.read_ms());
#endif
}

inline uint32_t timer_us(Timer &t) {
#if MBED_MAJOR_VERSION >= 6
    return static_cast<uint32_t>(t.elapsed_time().count());
#else
    return static_cast<uint32_t>(t.read_us());
#endif
}

// -----------------------------------------------------------------------------
// Hardware peripherals via ARM CMSIS-Driver (Driver_SPI1, Driver_I2C2, Driver_GPIO0)
// -----------------------------------------------------------------------------
ARM_DRIVER_GPIO *const drv_gpio = &Driver_GPIO0;
ARM_DRIVER_I2C  *const drv_i2c  = &Driver_I2C2;

Lcd128x32 lcd(&Driver_SPI1, drv_gpio, APP_PIN_LCD_RST, APP_PIN_LCD_A0, APP_PIN_LCD_CS);

AnalogIn pot1(p19); // Volume / mute knob
AnalogIn pot2(p20); // RNG entropy

PwmOut speaker(p26);

// MMA7660 3-axis accelerometer on Application Board (7-bit I2C address 0x4C)
constexpr uint32_t MMA7660_ADDR = 0x4Cu;
bool accel_available = false;

Timer sys_timer;

void init_gpio_drivers() {
    const ARM_GPIO_Pin_t joy_pins[5] = {
        APP_PIN_JOY_DOWN, APP_PIN_JOY_LEFT, APP_PIN_JOY_CENTER,
        APP_PIN_JOY_UP,   APP_PIN_JOY_RIGHT,
    };
    for (ARM_GPIO_Pin_t pin : joy_pins) {
        drv_gpio->Setup(pin, nullptr);
        drv_gpio->SetDirection(pin, ARM_GPIO_INPUT);
        drv_gpio->SetPullResistor(pin, ARM_GPIO_PULL_DOWN);
    }

    const ARM_GPIO_Pin_t led_pins[3] = {
        APP_PIN_LED_RED, APP_PIN_LED_GREEN, APP_PIN_LED_BLUE,
    };
    for (ARM_GPIO_Pin_t pin : led_pins) {
        drv_gpio->Setup(pin, nullptr);
        drv_gpio->SetDirection(pin, ARM_GPIO_OUTPUT);
        drv_gpio->SetOutputMode(pin, ARM_GPIO_PUSH_PULL);
        drv_gpio->SetOutput(pin, 1u); // Active-low OFF
    }
}

// -----------------------------------------------------------------------------
// Persistent high-score storage in top internal Flash sector (FlashIAP)
// -----------------------------------------------------------------------------
struct SaveData {
    uint32_t magic;
    uint32_t best_big;
    uint32_t best_std;
    uint32_t best_sprint_ms;
    uint32_t checksum;
};

constexpr uint32_t SAVE_MAGIC = 0x54455433u; // "TET3"

uint32_t calc_checksum(const SaveData &d) {
    return d.magic ^ (d.best_big * 2654435761u) ^ (d.best_std * 2246822519u) ^
           (d.best_sprint_ms * 3266489917u);
}

uint32_t best_big_score = 0;
uint32_t best_std_score = 0;
uint32_t best_sprint_ms = 0;

void load_high_scores() {
    FlashIAP flash;
    if (flash.init() != 0) {
        return;
    }
    const uint32_t flash_end = flash.get_flash_start() + flash.get_flash_size();
    const uint32_t sec_size = flash.get_sector_size(flash_end - 1);
    const uint32_t save_addr = flash_end - sec_size;

    SaveData data = {};
    if (save_addr >= FLASHIAP_APP_ROM_END_ADDR && flash.read(&data, save_addr, sizeof(data)) == 0) {
        if (data.magic == SAVE_MAGIC && data.checksum == calc_checksum(data)) {
            best_big_score = data.best_big;
            best_std_score = data.best_std;
            best_sprint_ms = data.best_sprint_ms;
        }
    }
    flash.deinit();
}

void save_high_scores() {
    FlashIAP flash;
    if (flash.init() != 0) {
        return;
    }
    const uint32_t flash_end = flash.get_flash_start() + flash.get_flash_size();
    const uint32_t sec_size = flash.get_sector_size(flash_end - 1);
    const uint32_t save_addr = flash_end - sec_size;
    const uint32_t page_size = flash.get_page_size();

    if (save_addr < FLASHIAP_APP_ROM_END_ADDR || page_size > 1024) {
        flash.deinit();
        return;
    }

    alignas(4) uint8_t buf[1024];
    std::memset(buf, 0xFF, sizeof(buf));

    SaveData data = {};
    data.magic = SAVE_MAGIC;
    data.best_big = best_big_score;
    data.best_std = best_std_score;
    data.best_sprint_ms = best_sprint_ms;
    data.checksum = calc_checksum(data);
    std::memcpy(buf, &data, sizeof(data));

    if (flash.erase(save_addr, sec_size) == 0) {
        flash.program(buf, save_addr, page_size);
    }
    flash.deinit();
}

// -----------------------------------------------------------------------------
// Toast banner helper
// -----------------------------------------------------------------------------
char toast_msg[14] = "";
uint32_t toast_until_ms = 0;

void show_toast(const char *msg, uint32_t dur_ms = 850) {
    std::strncpy(toast_msg, msg, sizeof(toast_msg) - 1);
    toast_msg[sizeof(toast_msg) - 1] = '\0';
    toast_until_ms = timer_ms(sys_timer) + dur_ms;
}

// -----------------------------------------------------------------------------
// RGB LED & Audio engine (Korobeiniki BGM + priority SFX + cubic volume curve)
// -----------------------------------------------------------------------------
struct ToneNote {
    uint16_t freq_hz;
    uint16_t dur_ms;
};

const ToneNote BGM_KOROBEINIKI[] = {
    {659, 360}, {494, 180}, {523, 180}, {587, 360}, {523, 180}, {494, 180},
    {440, 360}, {440, 180}, {523, 180}, {659, 360}, {587, 180}, {523, 180},
    {494, 540}, {523, 180}, {587, 360}, {659, 360},
    {523, 360}, {440, 360}, {440, 540}, {0, 180},

    {587, 540}, {698, 180}, {880, 360}, {784, 180}, {698, 180},
    {659, 540}, {523, 180}, {659, 360}, {587, 180}, {523, 180},
    {494, 360}, {494, 180}, {523, 180}, {587, 360}, {659, 360},
    {523, 360}, {440, 360}, {440, 540}, {0, 180},

    {659, 720}, {523, 720}, {587, 720}, {494, 720},
    {523, 720}, {440, 720}, {415, 720}, {494, 540}, {0, 180},
    {659, 720}, {523, 720}, {587, 720}, {494, 720},
    {523, 360}, {659, 360}, {880, 720}, {831, 720}, {0, 360},
};
constexpr int BGM_LEN = static_cast<int>(sizeof(BGM_KOROBEINIKI) / sizeof(BGM_KOROBEINIKI[0]));

constexpr int SFX_QUEUE_CAP = 10;
ToneNote sfx_queue[SFX_QUEUE_CAP];
int sfx_head = 0;
int sfx_tail = 0;
uint32_t sfx_note_end_ms = 0;
bool sfx_playing = false;

int bgm_index = 0;
uint32_t bgm_note_end_ms = 0;
uint32_t bgm_gap_until_ms = 0;
bool bgm_active = false;
bool bgm_enabled = true;

// Volume 0..10 (0 = Mute, 1 = whisper, 10 = max). Controllable by Pot 1 OR Menu!
int vol_level = 5;
float pot1_smooth = 0.0f;
float last_pot1 = 0.0f;

uint32_t led_off_ms = 0;
uint32_t invert_until_ms = 0;

void set_rgb(bool r, bool g, bool b, uint32_t duration_ms = 0) {
    drv_gpio->SetOutput(APP_PIN_LED_RED, r ? 0u : 1u);
    drv_gpio->SetOutput(APP_PIN_LED_GREEN, g ? 0u : 1u);
    drv_gpio->SetOutput(APP_PIN_LED_BLUE, b ? 0u : 1u);
    led_off_ms = (duration_ms > 0) ? (timer_ms(sys_timer) + duration_ms) : 0;
}

void init_volume_pot() {
    last_pot1 = pot1.read();
    pot1_smooth = last_pot1;
}

void poll_volume_pot() {
    pot1_smooth = pot1_smooth * 0.80f + pot1.read() * 0.20f;
    if (std::fabs(pot1_smooth - last_pot1) >= 0.045f) {
        last_pot1 = pot1_smooth;
        int new_lvl = (pot1_smooth < 0.05f) ? 0 : static_cast<int>(pot1_smooth * 10.0f + 0.5f);
        if (new_lvl < 0) new_lvl = 0;
        if (new_lvl > 10) new_lvl = 10;
        if (new_lvl != vol_level) {
            vol_level = new_lvl;
            if (vol_level == 0) {
                show_toast("MUTE", 800);
            } else {
                char msg[12];
                std::snprintf(msg, sizeof(msg), "VOL:%02d", vol_level);
                show_toast(msg, 800);
            }
        }
    }
}

// Cubic PWM duty curve gives perceptually smooth loudness steps on piezo/transistor speakers
float current_volume_duty() {
    if (vol_level <= 0) {
        return 0.0f;
    }
    const float t = static_cast<float>(vol_level) / 10.0f;
    return 0.002f + (t * t * t) * 0.35f;
}

void play_hw_freq(uint16_t freq_hz, float duty) {
    if (freq_hz > 0 && duty > 0.0f) {
        speaker.period_us(static_cast<int>(1000000u / freq_hz));
        speaker.write(duty);
    } else {
        speaker.write(0.0f);
    }
}

void sfx_clear() {
    sfx_head = 0;
    sfx_tail = 0;
    sfx_playing = false;
    speaker.write(0.0f);
}

void sfx_push(uint16_t freq_hz, uint16_t dur_ms) {
    int next = (sfx_tail + 1) % SFX_QUEUE_CAP;
    if (next == sfx_head) {
        return;
    }
    sfx_queue[sfx_tail] = {freq_hz, dur_ms};
    sfx_tail = next;
}

void sfx_play_tone(uint16_t freq_hz, uint16_t dur_ms) {
    sfx_clear();
    sfx_push(freq_hz, dur_ms);
}

void audio_update(uint32_t now_ms, bool allow_bgm, uint8_t game_level) {
    if (led_off_ms != 0 && now_ms >= led_off_ms) {
        set_rgb(false, false, false, 0);
    }
    if (invert_until_ms != 0 && now_ms >= invert_until_ms) {
        invert_until_ms = 0;
        lcd.set_inverted(false);
    }

    const float duty = current_volume_duty();
    if (duty <= 0.0f) {
        if (sfx_playing || bgm_active) {
            sfx_playing = false;
            bgm_active = false;
            speaker.write(0.0f);
        }
        sfx_head = 0;
        sfx_tail = 0;
        return;
    }

    // Priority 1: Sound Effects
    if (sfx_playing && now_ms >= sfx_note_end_ms) {
        sfx_playing = false;
        speaker.write(0.0f);
    }

    if (!sfx_playing && sfx_head != sfx_tail) {
        ToneNote n = sfx_queue[sfx_head];
        sfx_head = (sfx_head + 1) % SFX_QUEUE_CAP;
        play_hw_freq(n.freq_hz, duty);
        sfx_playing = true;
        sfx_note_end_ms = now_ms + n.dur_ms;
        return;
    }

    if (sfx_playing) {
        return;
    }

    // Priority 2: Background Music (Korobeiniki)
    if (!allow_bgm || !bgm_enabled) {
        if (bgm_active) {
            bgm_active = false;
            speaker.write(0.0f);
        }
        return;
    }

    if (!bgm_active) {
        bgm_active = true;
        bgm_note_end_ms = now_ms;
        bgm_gap_until_ms = now_ms;
    }

    if (now_ms >= bgm_note_end_ms && now_ms >= bgm_gap_until_ms) {
        const ToneNote n = BGM_KOROBEINIKI[bgm_index];
        bgm_index = (bgm_index + 1) % BGM_LEN;

        int pct = 100 - static_cast<int>(game_level - 1) * 3;
        if (pct < 72) pct = 72;
        uint32_t scaled_dur = (static_cast<uint32_t>(n.dur_ms) * pct) / 100u;
        uint32_t gap = (scaled_dur > 45) ? 20u : 0u;

        // Slightly quieter than SFX
        play_hw_freq(n.freq_hz, duty * 0.65f);
        bgm_note_end_ms = now_ms + (scaled_dur - gap);
        bgm_gap_until_ms = now_ms + scaled_dur;
    } else if (now_ms >= bgm_note_end_ms && now_ms < bgm_gap_until_ms) {
        speaker.write(0.0f);
    }
}

void sfx_move() { sfx_play_tone(540, 14); }
void sfx_rotate() { sfx_play_tone(820, 22); }
void sfx_hold() {
    sfx_clear();
    sfx_push(587, 25);
    sfx_push(880, 35);
}
void sfx_lock() { sfx_play_tone(210, 25); }
void sfx_hard_drop() {
    sfx_clear();
    sfx_push(340, 18);
    sfx_push(160, 30);
}
void sfx_line_clear(int count) {
    sfx_clear();
    if (count >= 4) {
        sfx_push(523, 55);
        sfx_push(659, 55);
        sfx_push(784, 55);
        sfx_push(1047, 120);
    } else {
        sfx_push(523, 45);
        sfx_push(659, 45);
        sfx_push(784, 65);
    }
}
void sfx_level_up() {
    sfx_clear();
    sfx_push(659, 50);
    sfx_push(784, 50);
    sfx_push(988, 50);
    sfx_push(1319, 100);
}
void sfx_victory() {
    sfx_clear();
    sfx_push(523, 70);
    sfx_push(659, 70);
    sfx_push(784, 70);
    sfx_push(1047, 160);
    sfx_push(784, 70);
    sfx_push(1047, 220);
}
void sfx_game_over() {
    sfx_clear();
    sfx_push(392, 100);
    sfx_push(349, 100);
    sfx_push(330, 100);
    sfx_push(262, 220);
}

// -----------------------------------------------------------------------------
// MMA7660 Accelerometer helper
// -----------------------------------------------------------------------------
void init_accel() {
    drv_i2c->Initialize(nullptr);
    drv_i2c->PowerControl(ARM_POWER_FULL);
    drv_i2c->Control(ARM_I2C_BUS_SPEED, ARM_I2C_BUS_SPEED_STANDARD);

    const uint8_t cmd[2] = {0x07u, 0x01u};
    accel_available = (drv_i2c->MasterTransmit(MMA7660_ADDR, cmd, 2u, false) == ARM_DRIVER_OK);
}

bool read_accel_xy(int8_t &ax, int8_t &ay) {
    if (!accel_available) {
        return false;
    }
    const uint8_t reg = 0x00u;
    uint8_t raw[3] = {0u, 0u, 0u};
    if (drv_i2c->MasterTransmit(MMA7660_ADDR, &reg, 1u, true) != ARM_DRIVER_OK) {
        return false;
    }
    if (drv_i2c->MasterReceive(MMA7660_ADDR, raw, 3u, false) != ARM_DRIVER_OK) {
        return false;
    }
    if ((raw[0] & 0x40u) || (raw[1] & 0x40u)) {
        return false;
    }
    auto to_signed6 = [](uint8_t v) -> int8_t {
        v &= 0x3Fu;
        return (v & 0x20u) ? static_cast<int8_t>(v - 64) : static_cast<int8_t>(v);
    };
    ax = to_signed6(raw[0]);
    ay = to_signed6(raw[1]);
    return true;
}

// -----------------------------------------------------------------------------
// Tetromino definitions
// -----------------------------------------------------------------------------
constexpr int MAX_BOARD_W = 10;
constexpr int MAX_BOARD_H = 28;
constexpr int SPRINT_TARGET_LINES = 40;

const uint16_t TETROMINO[7][4] = {
    {0x0F00, 0x2222, 0x00F0, 0x4444}, // I
    {0x6600, 0x6600, 0x6600, 0x6600}, // O
    {0x4E00, 0x4640, 0x0E40, 0x4C40}, // T
    {0x6C00, 0x4620, 0x06C0, 0x8C40}, // S
    {0xC600, 0x2640, 0x0C60, 0x4C80}, // Z
    {0x8E00, 0x6440, 0x0E20, 0x44C0}, // J
    {0x2E00, 0x4460, 0x0E80, 0xC440}, // L
};

const char PIECE_LETTERS[7] = {'I', 'O', 'T', 'S', 'Z', 'J', 'L'};

inline bool piece_cell(uint8_t type, uint8_t rot, int r, int c) {
    const uint16_t mask = TETROMINO[type][rot & 3];
    const int bit = (3 - r) * 4 + (3 - c);
    return (mask & (1u << bit)) != 0;
}

// -----------------------------------------------------------------------------
// Game settings & state
// -----------------------------------------------------------------------------
enum class BlockSize {
    Big4x4,   // 7x28 (Portrait, 114px) or 7x25 (Flat, 102px)
    Classic   // 10x22 (Portrait 3x5, 112px) or 10x20 (Flat 5x3, 102px)
};

enum class GameMode {
    Marathon,
    Sprint40
};

enum class GameScreen {
    Title,
    Playing,
    ClearingLines,
    Paused,
    Curtain,
    GameOver,
    Victory
};

enum class CellStyle {
    Locked,
    Active,
    Ghost
};

BlockSize block_size = BlockSize::Big4x4;
GameMode game_mode = GameMode::Marathon;
bool tilt_enabled = false;

inline int board_w() {
    return (block_size == BlockSize::Big4x4) ? 7 : 10;
}

inline int board_h() {
    const bool portrait = (lcd.orientation() == Lcd128x32::Orientation::PortraitCW);
    if (block_size == BlockSize::Big4x4) {
        return portrait ? 28 : 25;
    }
    return portrait ? 22 : 20;
}

uint8_t board[MAX_BOARD_H][MAX_BOARD_W];
uint8_t cur_type = 0;
uint8_t cur_rot = 0;
int cur_x = 0;
int cur_y = 0;
uint8_t next_type = 0;
int8_t hold_type = -1;
bool hold_used = false;

uint8_t bag[7];
int bag_idx = 7;

uint32_t score = 0;
uint16_t lines_cleared = 0;
uint8_t level = 1;
uint32_t sprint_start_ms = 0;
uint32_t sprint_final_ms = 0;
bool new_record = false;

GameScreen screen_state = GameScreen::Title;
uint32_t last_fall_ms = 0;

// Line clear animation
int clear_rows[4];
int clear_count = 0;
uint32_t clear_start_ms = 0;

// Curtain sweep
int curtain_row = 0;
uint32_t curtain_step_ms = 0;

// Title & Pause menu state
constexpr int TITLE_ITEMS = 7; // PLAY, SIZE, VIEW, MODE, AUDIO, VOL, TILT
int title_cursor = 0;
constexpr int PAUSE_ITEMS = 4; // RESUME, RESTART, VOL, TITLE
int pause_cursor = 0;

// Input handling
struct Controls {
    bool left;
    bool right;
    bool rotate;
    bool soft_drop;
    bool hard_drop;
};

struct MenuInput {
    bool up;
    bool down;
    bool left;
    bool right;
    bool ok;
};

Controls prev_ctrl = {};
MenuInput prev_menu = {};

uint32_t left_hold_ms = 0;
uint32_t right_hold_ms = 0;
uint32_t left_rep_ms = 0;
uint32_t right_rep_ms = 0;
uint32_t soft_drop_rep_ms = 0;
uint32_t up_hold_ms = 0;
bool up_hold_triggered = false;
uint32_t center_hold_ms = 0;
bool center_hold_triggered = false;
uint32_t tilt_rep_ms = 0;

constexpr uint32_t DAS_MS = 170;
constexpr uint32_t ARR_MS = 60;
constexpr uint32_t SOFT_DROP_MS = 45;
constexpr uint32_t HOLD_SWAP_MS = 420;
constexpr uint32_t PAUSE_HOLD_MS = 600;
constexpr uint32_t TILT_REP_MS = 185;
constexpr uint32_t FRAME_MS = 20;

void seed_rng() {
    uint32_t seed = timer_us(sys_timer) ^
                    (static_cast<uint32_t>(pot1.read_u16()) << 16) ^
                    static_cast<uint32_t>(pot2.read_u16());
    std::srand(seed);
}

void refill_bag() {
    for (int i = 0; i < 7; ++i) {
        bag[i] = static_cast<uint8_t>(i);
    }
    for (int i = 6; i > 0; --i) {
        int j = std::rand() % (i + 1);
        std::swap(bag[i], bag[j]);
    }
    bag_idx = 0;
}

uint8_t pull_from_bag() {
    if (bag_idx >= 7) {
        refill_bag();
    }
    return bag[bag_idx++];
}

bool collides(uint8_t type, uint8_t rot, int px, int py) {
    const int bw = board_w();
    const int bh = board_h();
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            if (!piece_cell(type, rot, r, c)) {
                continue;
            }
            const int bx = px + c;
            const int by = py + r;
            if (bx < 0 || bx >= bw || by >= bh) {
                return true;
            }
            if (by >= 0 && board[by][bx] != 0) {
                return true;
            }
        }
    }
    return false;
}

int compute_ghost_y() {
    int gy = cur_y;
    while (!collides(cur_type, cur_rot, cur_x, gy + 1)) {
        ++gy;
    }
    return gy;
}

uint32_t gravity_interval_ms() {
    int interval = 620 - (static_cast<int>(level) - 1) * 48;
    return static_cast<uint32_t>(interval < 95 ? 95 : interval);
}

int spawn_x_for(uint8_t type) {
    if (board_w() == 7) {
        return (type == 0 || type == 1) ? 1 : 2;
    }
    return 3;
}

bool spawn_specific(uint8_t type) {
    cur_type = type;
    cur_rot = 0;
    cur_x = spawn_x_for(type);
    cur_y = (cur_type == 0) ? -1 : 0;

    if (collides(cur_type, cur_rot, cur_x, cur_y)) {
        return false;
    }
    last_fall_ms = timer_ms(sys_timer);
    return true;
}

bool spawn_next_piece() {
    uint8_t t = next_type;
    next_type = pull_from_bag();
    hold_used = false;
    return spawn_specific(t);
}

void update_best_if_needed() {
    if (game_mode == GameMode::Sprint40) {
        return;
    }
    uint32_t &best = (block_size == BlockSize::Big4x4) ? best_big_score : best_std_score;
    if (score > best) {
        best = score;
        new_record = true;
    }
}

void start_new_game() {
    seed_rng();
    std::memset(board, 0, sizeof(board));
    score = 0;
    lines_cleared = 0;
    level = 1;
    clear_count = 0;
    hold_type = -1;
    hold_used = false;
    new_record = false;
    toast_until_ms = 0;
    bag_idx = 7;
    next_type = pull_from_bag();
    bgm_index = 0;
    bgm_active = false;

    const uint32_t now_ms = timer_ms(sys_timer);
    last_fall_ms = now_ms;
    sprint_start_ms = now_ms;
    sprint_final_ms = 0;
    left_hold_ms = now_ms;
    right_hold_ms = now_ms;
    left_rep_ms = now_ms;
    right_rep_ms = now_ms;
    soft_drop_rep_ms = now_ms;
    up_hold_triggered = true;
    center_hold_triggered = true;
    set_rgb(false, false, false, 0);
    lcd.set_inverted(false);

    if (!spawn_next_piece()) {
        screen_state = GameScreen::GameOver;
    } else {
        screen_state = GameScreen::Playing;
    }
}

void trigger_game_over() {
    update_best_if_needed();
    if (new_record) {
        save_high_scores();
    }
    curtain_row = board_h() - 1;
    curtain_step_ms = timer_ms(sys_timer);
    screen_state = GameScreen::Curtain;
    set_rgb(true, false, false, 1000);
    sfx_game_over();
}

void trigger_sprint_victory(uint32_t now_ms) {
    sprint_final_ms = now_ms - sprint_start_ms;
    if (best_sprint_ms == 0 || sprint_final_ms < best_sprint_ms) {
        best_sprint_ms = sprint_final_ms;
        new_record = true;
        save_high_scores();
    }
    screen_state = GameScreen::Victory;
    set_rgb(false, true, true, 1400);
    sfx_victory();
}

void try_hold_swap() {
    if (hold_used) {
        return;
    }
    hold_used = true;
    sfx_hold();
    show_toast("HOLD!", 700);
    if (hold_type < 0) {
        hold_type = static_cast<int8_t>(cur_type);
        if (!spawn_next_piece()) {
            trigger_game_over();
        }
    } else {
        uint8_t swapped = static_cast<uint8_t>(hold_type);
        hold_type = static_cast<int8_t>(cur_type);
        if (!spawn_specific(swapped)) {
            trigger_game_over();
        }
    }
}

void lock_current_piece() {
    const int bw = board_w();
    const int bh = board_h();
    bool topped_out = false;

    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            if (!piece_cell(cur_type, cur_rot, r, c)) {
                continue;
            }
            const int bx = cur_x + c;
            const int by = cur_y + r;
            if (by < 0) {
                topped_out = true;
            } else if (by < bh && bx >= 0 && bx < bw) {
                board[by][bx] = static_cast<uint8_t>(cur_type + 1);
            }
        }
    }

    if (topped_out) {
        trigger_game_over();
        return;
    }

    clear_count = 0;
    for (int r = 0; r < bh; ++r) {
        bool full = true;
        for (int c = 0; c < bw; ++c) {
            if (board[r][c] == 0) {
                full = false;
                break;
            }
        }
        if (full && clear_count < 4) {
            clear_rows[clear_count++] = r;
        }
    }

    if (clear_count > 0) {
        static const uint16_t LINE_PTS[5] = {0, 100, 300, 500, 800};
        score += static_cast<uint32_t>(LINE_PTS[clear_count]) * level;
        update_best_if_needed();

        const uint8_t old_level = level;
        lines_cleared = static_cast<uint16_t>(lines_cleared + clear_count);
        level = static_cast<uint8_t>(1 + lines_cleared / 10);

        if (clear_count >= 4) {
            show_toast("TETRIS!", 1000);
            set_rgb(false, true, true, 500);
            lcd.set_inverted(true);
            invert_until_ms = timer_ms(sys_timer) + 120;
            sfx_line_clear(clear_count);
        } else {
            static const char *NAMES[4] = {"", "SINGLE", "DOUBLE", "TRIPLE"};
            show_toast(NAMES[clear_count], 800);
            set_rgb(false, true, false, 260);
            if (level > old_level && game_mode == GameMode::Marathon) {
                show_toast("LVL UP", 900);
                sfx_level_up();
            } else {
                sfx_line_clear(clear_count);
            }
        }

        clear_start_ms = timer_ms(sys_timer);
        screen_state = GameScreen::ClearingLines;
    } else {
        if (!spawn_next_piece()) {
            trigger_game_over();
        }
    }
}

void finish_line_clear(uint32_t now_ms) {
    const int bw = board_w();
    for (int i = 0; i < clear_count; ++i) {
        const int target_row = clear_rows[i];
        for (int r = target_row; r > 0; --r) {
            std::memcpy(board[r], board[r - 1], bw);
        }
        std::memset(board[0], 0, bw);
    }
    clear_count = 0;

    if (game_mode == GameMode::Sprint40 && lines_cleared >= SPRINT_TARGET_LINES) {
        trigger_sprint_victory(now_ms);
        return;
    }

    if (!spawn_next_piece()) {
        trigger_game_over();
    } else {
        screen_state = GameScreen::Playing;
    }
}

bool try_move(int dx, int dy) {
    if (!collides(cur_type, cur_rot, cur_x + dx, cur_y + dy)) {
        cur_x += dx;
        cur_y += dy;
        return true;
    }
    return false;
}

bool try_rotate() {
    const uint8_t next_rot = static_cast<uint8_t>((cur_rot + 1) & 3);
    static const int KICKS[5] = {0, -1, 1, -2, 2};
    for (int k : KICKS) {
        if (!collides(cur_type, next_rot, cur_x + k, cur_y)) {
            cur_rot = next_rot;
            cur_x += k;
            return true;
        }
    }
    return false;
}

// -----------------------------------------------------------------------------
// Controls
// -----------------------------------------------------------------------------
Controls read_controls() {
    Controls c = {};
    if (lcd.orientation() == Lcd128x32::Orientation::PortraitCW) {
        c.left = (drv_gpio->GetInput(APP_PIN_JOY_DOWN) != 0u);
        c.right = (drv_gpio->GetInput(APP_PIN_JOY_UP) != 0u);
        c.rotate = (drv_gpio->GetInput(APP_PIN_JOY_LEFT) != 0u);
        c.soft_drop = (drv_gpio->GetInput(APP_PIN_JOY_RIGHT) != 0u);
        c.hard_drop = (drv_gpio->GetInput(APP_PIN_JOY_CENTER) != 0u);
    } else {
        c.left = (drv_gpio->GetInput(APP_PIN_JOY_UP) != 0u);
        c.right = (drv_gpio->GetInput(APP_PIN_JOY_DOWN) != 0u);
        c.rotate = (drv_gpio->GetInput(APP_PIN_JOY_LEFT) != 0u);
        c.soft_drop = (drv_gpio->GetInput(APP_PIN_JOY_RIGHT) != 0u);
        c.hard_drop = (drv_gpio->GetInput(APP_PIN_JOY_CENTER) != 0u);
    }
    return c;
}

MenuInput read_menu_input() {
    MenuInput m = {};
    if (lcd.orientation() == Lcd128x32::Orientation::PortraitCW) {
        m.up = (drv_gpio->GetInput(APP_PIN_JOY_LEFT) != 0u);
        m.down = (drv_gpio->GetInput(APP_PIN_JOY_RIGHT) != 0u);
        m.left = (drv_gpio->GetInput(APP_PIN_JOY_DOWN) != 0u);
        m.right = (drv_gpio->GetInput(APP_PIN_JOY_UP) != 0u);
    } else {
        m.up = (drv_gpio->GetInput(APP_PIN_JOY_UP) != 0u);
        m.down = (drv_gpio->GetInput(APP_PIN_JOY_DOWN) != 0u);
        m.left = (drv_gpio->GetInput(APP_PIN_JOY_LEFT) != 0u);
        m.right = (drv_gpio->GetInput(APP_PIN_JOY_RIGHT) != 0u);
    }
    m.ok = (drv_gpio->GetInput(APP_PIN_JOY_CENTER) != 0u);
    return m;
}

void update_playing_input(uint32_t now_ms, const Controls &c) {
    if (tilt_enabled && accel_available && (now_ms - tilt_rep_ms) >= TILT_REP_MS) {
        int8_t ax = 0, ay = 0;
        if (read_accel_xy(ax, ay)) {
            int8_t lateral = (lcd.orientation() == Lcd128x32::Orientation::PortraitCW) ? ay : ax;
            if (lateral > 7) {
                if (try_move(1, 0)) sfx_move();
                tilt_rep_ms = now_ms;
            } else if (lateral < -7) {
                if (try_move(-1, 0)) sfx_move();
                tilt_rep_ms = now_ms;
            }
        }
    }

    if (c.left && !prev_ctrl.left) {
        if (try_move(-1, 0)) sfx_move();
        left_hold_ms = now_ms;
        left_rep_ms = now_ms;
    } else if (c.left && (now_ms - left_hold_ms) >= DAS_MS && (now_ms - left_rep_ms) >= ARR_MS) {
        if (try_move(-1, 0)) sfx_move();
        left_rep_ms = now_ms;
    }

    if (c.right && !prev_ctrl.right) {
        if (try_move(1, 0)) sfx_move();
        right_hold_ms = now_ms;
        right_rep_ms = now_ms;
    } else if (c.right && (now_ms - right_hold_ms) >= DAS_MS && (now_ms - right_rep_ms) >= ARR_MS) {
        if (try_move(1, 0)) sfx_move();
        right_rep_ms = now_ms;
    }

    if (c.rotate && !prev_ctrl.rotate) {
        up_hold_ms = now_ms;
        up_hold_triggered = false;
        if (try_rotate()) sfx_rotate();
    } else if (c.rotate && !up_hold_triggered && (now_ms - up_hold_ms) >= HOLD_SWAP_MS) {
        up_hold_triggered = true;
        try_hold_swap();
        if (screen_state != GameScreen::Playing) return;
    }

    if (c.hard_drop && !prev_ctrl.hard_drop) {
        center_hold_ms = now_ms;
        center_hold_triggered = false;
        int dropped = 0;
        while (try_move(0, 1)) ++dropped;
        score += static_cast<uint32_t>(dropped * 2);
        update_best_if_needed();
        sfx_hard_drop();
        lock_current_piece();
        return;
    } else if (c.hard_drop && !center_hold_triggered && (now_ms - center_hold_ms) >= PAUSE_HOLD_MS) {
        center_hold_triggered = true;
        pause_cursor = 0;
        screen_state = GameScreen::Paused;
        sfx_hold();
        return;
    }

    if (c.soft_drop && (!prev_ctrl.soft_drop || (now_ms - soft_drop_rep_ms) >= SOFT_DROP_MS)) {
        soft_drop_rep_ms = now_ms;
        if (try_move(0, 1)) {
            score += 1;
            update_best_if_needed();
            last_fall_ms = now_ms;
        } else {
            sfx_lock();
            lock_current_piece();
            return;
        }
    }

    if (now_ms - last_fall_ms >= gravity_interval_ms()) {
        last_fall_ms = now_ms;
        if (!try_move(0, 1)) {
            sfx_lock();
            lock_current_piece();
        }
    }
}

// -----------------------------------------------------------------------------
// Full-screen Rendering
// -----------------------------------------------------------------------------
void format_time_short(uint32_t ms, char *out, size_t cap) {
    uint32_t total_s = ms / 1000u;
    uint32_t mins = total_s / 60u;
    uint32_t secs = total_s % 60u;
    if (mins > 99) mins = 99;
    std::snprintf(out, cap, "%02lu:%02lu", static_cast<unsigned long>(mins), static_cast<unsigned long>(secs));
}

void draw_cell(int col, int row, CellStyle style) {
    const int bw = board_w();
    const int bh = board_h();
    if (col < 0 || col >= bw || row < 0 || row >= bh) {
        return;
    }

    const bool portrait = (lcd.orientation() == Lcd128x32::Orientation::PortraitCW);

    if (block_size == BlockSize::Big4x4) {
        // Portrait: 7x28 at (2, 15) -> 28x112 px inside border (1, 14, 30, 114)
        // Flat:     7x25 at (1, 2)  -> 100x28 px inside border (0, 1, 102, 30)
        const int px = portrait ? (2 + col * 4) : (1 + row * 4);
        const int py = portrait ? (15 + row * 4) : (2 + col * 4);

        switch (style) {
        case CellStyle::Locked:
            lcd.fill_rect(px, py, 3, 3, true);
            break;
        case CellStyle::Active:
            lcd.fill_rect(px, py, 4, 4, true);
            lcd.pixel(px + 1, py + 1, false);
            break;
        case CellStyle::Ghost:
            lcd.rect(px, py, 3, 3, true);
            lcd.pixel(px + 1, py + 1, false);
            break;
        }
    } else {
        // Classic 10-col full screen:
        // Portrait: 10x22 with 3x5 blocks at (1, 17) -> 30x110 px inside border (0, 16, 32, 112)
        // Flat:     10x20 with 5x3 blocks at (1, 1)  -> 100x30 px inside border (0, 0, 102, 32)
        if (portrait) {
            const int px = 1 + col * 3;
            const int py = 17 + row * 5;
            switch (style) {
            case CellStyle::Locked:
                lcd.fill_rect(px, py, 2, 4, true);
                break;
            case CellStyle::Active:
                lcd.fill_rect(px, py, 3, 5, true);
                break;
            case CellStyle::Ghost:
                lcd.pixel(px + 1, py + 1, true);
                lcd.pixel(px + 1, py + 3, true);
                break;
            }
        } else {
            const int px = 1 + row * 5;
            const int py = 1 + col * 3;
            switch (style) {
            case CellStyle::Locked:
                lcd.fill_rect(px, py, 4, 2, true);
                break;
            case CellStyle::Active:
                lcd.fill_rect(px, py, 5, 3, true);
                break;
            case CellStyle::Ghost:
                lcd.pixel(px + 1, py + 1, true);
                lcd.pixel(px + 3, py + 1, true);
                break;
            }
        }
    }
}

void draw_compact_next(int x, int y, uint8_t type) {
    // 2x2 px cells -> max 8x8 px preview
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            if (piece_cell(type, 0, r, c)) {
                lcd.fill_rect(x + c * 2, y + r * 2, 2, 2, true);
            }
        }
    }
}

void render_title(uint32_t now_ms) {
    lcd.clear();
    char buf[24];
    const bool blink = ((now_ms / 400u) % 2u) == 0;
    const uint8_t demo_type = static_cast<uint8_t>((now_ms / 1800u) % 7u);
    const uint8_t demo_rot = static_cast<uint8_t>((now_ms / 450u) & 3u);

    const char *sz_label = (block_size == BlockSize::Big4x4) ? "BIG4" : "STD ";
    const char *vw_label = (lcd.orientation() == Lcd128x32::Orientation::PortraitCW) ? "PORT" : "FLAT";
    const char *md_label = (game_mode == GameMode::Marathon) ? "MARA" : "SPRT";
    const char *mu_label = bgm_enabled ? "BGM " : "SFX ";
    const char *tl_label = tilt_enabled ? "ON  " : "OFF ";

    if (lcd.orientation() == Lcd128x32::Orientation::PortraitCW) {
        lcd.draw_text_bold(2, 1, "TETRIS");
        lcd.hline(0, 8, 32);
        lcd.draw_text(8, 10, "WAEL");
        lcd.draw_text(6, 16, "HAMDI");
        lcd.hline(0, 22, 32);

        char row_bufs[TITLE_ITEMS][12];
        std::snprintf(row_bufs[0], sizeof(row_bufs[0]), " PLAY!");
        std::snprintf(row_bufs[1], sizeof(row_bufs[1]), "SZ:%s", sz_label);
        std::snprintf(row_bufs[2], sizeof(row_bufs[2]), "VW:%s", vw_label);
        std::snprintf(row_bufs[3], sizeof(row_bufs[3]), "MD:%s", md_label);
        std::snprintf(row_bufs[4], sizeof(row_bufs[4]), "AU:%s", mu_label);
        std::snprintf(row_bufs[5], sizeof(row_bufs[5]), "VL:%02d", vol_level);
        std::snprintf(row_bufs[6], sizeof(row_bufs[6]), "TL:%s", tl_label);

        for (int i = 0; i < TITLE_ITEMS; ++i) {
            const int y = 25 + i * 9;
            const bool sel = (i == title_cursor);
            if (sel) {
                lcd.fill_rect(0, y - 1, 32, 7, true);
            }
            lcd.draw_text(2, y, row_bufs[i], !sel);
        }

        lcd.hline(0, 87, 32);
        lcd.draw_text(8, 89, "BEST");
        if (game_mode == GameMode::Sprint40) {
            if (best_sprint_ms > 0) {
                format_time_short(best_sprint_ms, buf, sizeof(buf));
                lcd.draw_text_bold(4, 95, buf);
            } else {
                lcd.draw_text_bold(4, 95, "--:--");
            }
        } else {
            uint32_t b = (block_size == BlockSize::Big4x4) ? best_big_score : best_std_score;
            std::snprintf(buf, sizeof(buf), "%06lu", static_cast<unsigned long>(b));
            lcd.draw_text_bold(2, 95, buf);
        }

        for (int r = 0; r < 4; ++r) {
            for (int c = 0; c < 4; ++c) {
                if (piece_cell(demo_type, demo_rot, r, c)) {
                    lcd.fill_rect(12 + c * 2, 104 + r * 2, 2, 2, true);
                }
            }
        }

        if (blink) {
            lcd.draw_text(4, 119, "C:PLAY");
        }
    } else {
        lcd.draw_text_bold(2, 1, "TETRIS");
        lcd.draw_text(2, 9, "WAEL HAMDI");

        if (game_mode == GameMode::Sprint40) {
            if (best_sprint_ms > 0) {
                format_time_short(best_sprint_ms, buf, sizeof(buf));
            } else {
                std::snprintf(buf, sizeof(buf), "--:--");
            }
            char line[32];
            std::snprintf(line, sizeof(line), "BEST %s", buf);
            lcd.draw_text(2, 16, line);
        } else {
            uint32_t b = (block_size == BlockSize::Big4x4) ? best_big_score : best_std_score;
            std::snprintf(buf, sizeof(buf), "HI:%06lu", static_cast<unsigned long>(b));
            lcd.draw_text(2, 16, buf);
        }

        for (int r = 0; r < 4; ++r) {
            for (int c = 0; c < 4; ++c) {
                if (piece_cell(demo_type, demo_rot, r, c)) {
                    lcd.fill_rect(44 + c * 2, 16 + r * 2, 2, 2, true);
                }
            }
        }
        if (blink) {
            lcd.draw_text(2, 24, "CTR:PLAY");
        }

        char menu_rows[TITLE_ITEMS][20];
        std::snprintf(menu_rows[0], sizeof(menu_rows[0]), "PLAY GAME!");
        std::snprintf(menu_rows[1], sizeof(menu_rows[1]), "SIZE: %s",
                      (block_size == BlockSize::Big4x4) ? "BIG 4X4" : "STD 5X3");
        std::snprintf(menu_rows[2], sizeof(menu_rows[2]), "VIEW: %s", vw_label);
        std::snprintf(menu_rows[3], sizeof(menu_rows[3]), "MODE: %s",
                      (game_mode == GameMode::Marathon) ? "MARATHON" : "SPRINT40");
        std::snprintf(menu_rows[4], sizeof(menu_rows[4]), "AUDIO: %s", bgm_enabled ? "BGM+SFX" : "SFX");
        std::snprintf(menu_rows[5], sizeof(menu_rows[5]), "VOL: %02d/10", vol_level);
        std::snprintf(menu_rows[6], sizeof(menu_rows[6]), "TILT: %s", tl_label);

        int top_idx = title_cursor - 1;
        if (top_idx < 0) top_idx = 0;
        if (top_idx > TITLE_ITEMS - 3) top_idx = TITLE_ITEMS - 3;

        lcd.vline(58, 0, 32);
        for (int slot = 0; slot < 3; ++slot) {
            const int idx = top_idx + slot;
            const int y = 2 + slot * 10;
            const bool sel = (idx == title_cursor);
            if (sel) {
                lcd.fill_rect(60, y - 1, 68, 7, true);
            }
            lcd.draw_text(62, y, menu_rows[idx], !sel);
        }
    }

    lcd.flush();
}

void render_board_and_hud(uint32_t now_ms) {
    lcd.clear();
    char buf[24];
    const bool portrait = (lcd.orientation() == Lcd128x32::Orientation::PortraitCW);
    const bool toast_active = (toast_until_ms != 0 && now_ms < toast_until_ms);

    if (portrait) {
        // Ultra-compact 13px top header -> playfield fills vy = 14..127 (114px tall!)
        if (toast_active) {
            lcd.fill_rect(0, 0, 22, 12, true);
            lcd.draw_text(1, 3, toast_msg, false);
        } else if (game_mode == GameMode::Sprint40) {
            uint32_t elapsed = (screen_state == GameScreen::Victory) ? sprint_final_ms
                                                                     : (now_ms - sprint_start_ms);
            format_time_short(elapsed, buf, sizeof(buf));
            lcd.draw_text(1, 1, buf);

            int rem = SPRINT_TARGET_LINES - static_cast<int>(lines_cleared);
            if (rem < 0) rem = 0;
            std::snprintf(buf, sizeof(buf), "R%02d", rem);
            lcd.draw_text(1, 7, buf);
        } else {
            std::snprintf(buf, sizeof(buf), "%06lu", static_cast<unsigned long>(score));
            lcd.draw_text(0, 1, buf);

            std::snprintf(buf, sizeof(buf), "L%02u", static_cast<unsigned>(level));
            lcd.draw_text(0, 7, buf);

            const char hc = (hold_type >= 0) ? PIECE_LETTERS[hold_type] : '-';
            std::snprintf(buf, sizeof(buf), "H:%c", hc);
            lcd.draw_text(13, 7, buf);
        }

        // Next piece compact icon in top-right corner
        draw_compact_next(24, 1, next_type);

        // Full-height playfield border
        if (block_size == BlockSize::Big4x4) {
            lcd.rect(1, 14, 30, 114);
        } else {
            lcd.rect(0, 16, 32, 112);
        }
    } else {
        // Landscape (128x32) -> playfield fills vx = 0..101 (102x32 px!)
        if (block_size == BlockSize::Big4x4) {
            lcd.rect(0, 1, 102, 30);
        } else {
            lcd.rect(0, 0, 102, 32);
        }

        // Compact 25px-wide HUD on the right (vx = 103..127)
        if (toast_active) {
            lcd.fill_rect(103, 0, 25, 7, true);
            lcd.draw_text(104, 1, toast_msg, false);
        } else if (game_mode == GameMode::Sprint40) {
            uint32_t elapsed = (screen_state == GameScreen::Victory) ? sprint_final_ms
                                                                     : (now_ms - sprint_start_ms);
            format_time_short(elapsed, buf, sizeof(buf));
            lcd.draw_text(104, 1, buf);
        } else {
            std::snprintf(buf, sizeof(buf), "%06lu", static_cast<unsigned long>(score));
            lcd.draw_text(104, 1, buf);
        }

        if (game_mode == GameMode::Sprint40) {
            int rem = SPRINT_TARGET_LINES - static_cast<int>(lines_cleared);
            if (rem < 0) rem = 0;
            std::snprintf(buf, sizeof(buf), "R%02d", rem);
            lcd.draw_text(104, 8, buf);
        } else {
            std::snprintf(buf, sizeof(buf), "LV%02u", static_cast<unsigned>(level));
            lcd.draw_text(104, 8, buf);
        }

        const char hc = (hold_type >= 0) ? PIECE_LETTERS[hold_type] : '-';
        std::snprintf(buf, sizeof(buf), "H:%c", hc);
        lcd.draw_text(104, 14, buf);

        lcd.rect(116, 14, 11, 11);
        draw_compact_next(118, 16, next_type);

        // Volume meter bar at bottom-right (vx = 104..126, vy = 27..30)
        lcd.draw_char(104, 26, 'V');
        lcd.rect(109, 27, 17, 4);
        const int fill_w = (vol_level * 15) / 10;
        if (fill_w > 0) {
            lcd.fill_rect(110, 28, fill_w, 2, true);
        }
    }

    // Draw locked blocks
    const int bw = board_w();
    const int bh = board_h();
    const bool flash_hide =
        (screen_state == GameScreen::ClearingLines) && (((now_ms - clear_start_ms) / 45u) % 2u == 0);

    for (int r = 0; r < bh; ++r) {
        bool is_clearing_row = false;
        if (screen_state == GameScreen::ClearingLines) {
            for (int i = 0; i < clear_count; ++i) {
                if (clear_rows[i] == r) {
                    is_clearing_row = true;
                    break;
                }
            }
        }
        if (is_clearing_row && flash_hide) {
            continue;
        }
        for (int c = 0; c < bw; ++c) {
            if (board[r][c] != 0) {
                draw_cell(c, r, CellStyle::Locked);
            }
        }
    }

    // Draw ghost + active piece
    if (screen_state == GameScreen::Playing) {
        const int gy = compute_ghost_y();
        for (int r = 0; r < 4; ++r) {
            for (int c = 0; c < 4; ++c) {
                if (piece_cell(cur_type, cur_rot, r, c)) {
                    draw_cell(cur_x + c, gy + r, CellStyle::Ghost);
                }
            }
        }
        for (int r = 0; r < 4; ++r) {
            for (int c = 0; c < 4; ++c) {
                if (piece_cell(cur_type, cur_rot, r, c)) {
                    draw_cell(cur_x + c, cur_y + r, CellStyle::Active);
                }
            }
        }
    }

    // Pause Overlay
    if (screen_state == GameScreen::Paused) {
        char p_opts[PAUSE_ITEMS][12];
        std::snprintf(p_opts[0], sizeof(p_opts[0]), "RESUME");
        std::snprintf(p_opts[1], sizeof(p_opts[1]), "RESTART");
        std::snprintf(p_opts[2], sizeof(p_opts[2]), "VOL:%02d", vol_level);
        std::snprintf(p_opts[3], sizeof(p_opts[3]), "TITLE");

        if (portrait) {
            lcd.fill_rect(1, 36, 30, 56, false);
            lcd.rect(1, 36, 30, 56, true);
            lcd.draw_text_bold(4, 39, "PAUSE");
            for (int i = 0; i < PAUSE_ITEMS; ++i) {
                const int y = 50 + i * 10;
                const bool sel = (i == pause_cursor);
                if (sel) lcd.fill_rect(2, y - 1, 28, 7, true);
                lcd.draw_text(3, y, p_opts[i], !sel);
            }
        } else {
            lcd.fill_rect(14, 1, 74, 30, false);
            lcd.rect(14, 1, 74, 30, true);
            for (int i = 0; i < PAUSE_ITEMS; ++i) {
                const int y = 3 + i * 7;
                const bool sel = (i == pause_cursor);
                if (sel) lcd.fill_rect(16, y - 1, 70, 7, true);
                lcd.draw_text(22, y, p_opts[i], !sel);
            }
        }
    }

    // Game Over / Victory Overlay
    if (screen_state == GameScreen::GameOver || screen_state == GameScreen::Victory) {
        const bool win = (screen_state == GameScreen::Victory);
        if (portrait) {
            lcd.fill_rect(1, 44, 30, 56, false);
            lcd.rect(1, 44, 30, 56, true);
            if (win) {
                lcd.draw_text_bold(6, 48, "40L!");
                lcd.draw_text_bold(6, 56, "WIN!");
            } else {
                lcd.draw_text_bold(6, 48, "GAME");
                lcd.draw_text_bold(6, 56, "OVER");
            }
            if (new_record) {
                lcd.draw_text(2, 66, "NEW HI!");
            }
            lcd.draw_text(2, 77, "C:RETRY");
            lcd.draw_text(4, 86, "L:MENU");
        } else {
            lcd.fill_rect(10, 3, 82, 26, false);
            lcd.rect(10, 3, 82, 26, true);
            lcd.draw_text_bold(18, 5, win ? "40L WIN!" : "GAME OVER");
            if (new_record) {
                lcd.draw_text(30, 13, "NEW BEST!");
            }
            lcd.draw_text(16, 21, "C:RETRY L:MENU");
        }
    }

    lcd.flush();
}

} // namespace

int main() {
    sys_timer.start();
    speaker.write(0.0f);

    init_gpio_drivers();
    load_high_scores();
    init_accel();
    init_volume_pot();

    lcd.set_orientation(Lcd128x32::Orientation::PortraitCW);
    lcd.init(0x17);

    // Boot chime
    sfx_push(523, 55);
    sfx_push(659, 55);
    sfx_push(784, 55);
    sfx_push(1047, 90);

    while (true) {
        const uint32_t frame_start = timer_ms(sys_timer);
        const Controls c = read_controls();
        const MenuInput m = read_menu_input();

        // Pot 1 live volume adjustment (works in any screen)
        poll_volume_pot();

        switch (screen_state) {
        case GameScreen::Title: {
            if (m.up && !prev_menu.up) {
                title_cursor = (title_cursor + TITLE_ITEMS - 1) % TITLE_ITEMS;
                sfx_move();
            } else if (m.down && !prev_menu.down) {
                title_cursor = (title_cursor + 1) % TITLE_ITEMS;
                sfx_move();
            } else if ((m.left && !prev_menu.left) || (m.right && !prev_menu.right)) {
                const int dir = (m.right && !prev_menu.right) ? 1 : -1;
                switch (title_cursor) {
                case 0:
                    start_new_game();
                    break;
                case 1:
                    block_size = (block_size == BlockSize::Big4x4) ? BlockSize::Classic : BlockSize::Big4x4;
                    break;
                case 2:
                    lcd.set_orientation(
                        (lcd.orientation() == Lcd128x32::Orientation::PortraitCW)
                            ? Lcd128x32::Orientation::Landscape
                            : Lcd128x32::Orientation::PortraitCW);
                    break;
                case 3:
                    game_mode = (game_mode == GameMode::Marathon) ? GameMode::Sprint40 : GameMode::Marathon;
                    break;
                case 4:
                    bgm_enabled = !bgm_enabled;
                    break;
                case 5:
                    vol_level += dir;
                    if (vol_level < 0) vol_level = 0;
                    if (vol_level > 10) vol_level = 10;
                    break;
                case 6:
                    if (accel_available) {
                        tilt_enabled = !tilt_enabled;
                    }
                    break;
                }
                if (screen_state == GameScreen::Title) {
                    sfx_rotate();
                }
            } else if (m.ok && !prev_menu.ok) {
                sfx_rotate();
                start_new_game();
            }

            if (screen_state == GameScreen::Title) {
                render_title(frame_start);
            }
            break;
        }

        case GameScreen::Playing:
            update_playing_input(frame_start, c);
            render_board_and_hud(frame_start);
            break;

        case GameScreen::ClearingLines:
            if (frame_start - clear_start_ms >= 180) {
                finish_line_clear(frame_start);
            }
            render_board_and_hud(frame_start);
            break;

        case GameScreen::Paused:
            if (m.up && !prev_menu.up) {
                pause_cursor = (pause_cursor + PAUSE_ITEMS - 1) % PAUSE_ITEMS;
                sfx_move();
            } else if (m.down && !prev_menu.down) {
                pause_cursor = (pause_cursor + 1) % PAUSE_ITEMS;
                sfx_move();
            } else if ((m.left && !prev_menu.left) || (m.right && !prev_menu.right)) {
                if (pause_cursor == 2) {
                    const int dir = (m.right && !prev_menu.right) ? 1 : -1;
                    vol_level += dir;
                    if (vol_level < 0) vol_level = 0;
                    if (vol_level > 10) vol_level = 10;
                    sfx_rotate();
                }
            } else if (m.ok && !prev_menu.ok) {
                sfx_rotate();
                if (pause_cursor == 0) {
                    last_fall_ms = frame_start;
                    center_hold_triggered = true;
                    screen_state = GameScreen::Playing;
                } else if (pause_cursor == 1) {
                    start_new_game();
                } else if (pause_cursor == 2) {
                    vol_level = (vol_level == 0) ? 5 : 0;
                } else {
                    screen_state = GameScreen::Title;
                }
            }
            render_board_and_hud(frame_start);
            break;

        case GameScreen::Curtain:
            if (frame_start - curtain_step_ms >= 15) {
                curtain_step_ms = frame_start;
                if (curtain_row >= 0) {
                    const int bw = board_w();
                    for (int col = 0; col < bw; ++col) {
                        board[curtain_row][col] = 1;
                    }
                    --curtain_row;
                } else {
                    screen_state = GameScreen::GameOver;
                }
            }
            render_board_and_hud(frame_start);
            break;

        case GameScreen::GameOver:
        case GameScreen::Victory:
            if (m.ok && !prev_menu.ok) {
                sfx_rotate();
                start_new_game();
            } else if (m.left && !prev_menu.left) {
                sfx_move();
                screen_state = GameScreen::Title;
            } else {
                render_board_and_hud(frame_start);
            }
            break;
        }

        prev_ctrl = c;
        prev_menu = m;
        audio_update(frame_start, screen_state == GameScreen::Playing, level);

        const uint32_t elapsed = timer_ms(sys_timer) - frame_start;
        if (elapsed < FRAME_MS) {
            sleep_ms(FRAME_MS - elapsed);
        }
    }
}
