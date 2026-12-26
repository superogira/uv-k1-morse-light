#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "app_api.h"
#include "morse.h"
#include "lights.h"

void app_main(const app_api_t *api);

/* ---- Simulated PY32F071 registers ---- */
#define REG_RCC_IOPENR   0x40021034u
#define REG_TIM7_CR1     0x40001400u
#define REG_DMA1_CH7_CCR 0x40020080u
#define REG_GPIOC_ODR    0x50000814u
#define REG_GPIOC_BSRR   0x50000818u
#define REG_GPIOF_ODR    0x50001414u
#define REG_GPIOF_BSRR   0x50001418u

static struct {
    uint32_t rcc_iopenr;
    uint32_t tim7_cr1;
    uint32_t dma1_ch7_ccr;
    uint32_t gpioc_odr;
    uint32_t gpioc_bsrr;
    uint32_t gpiof_odr;
    uint32_t gpiof_bsrr;
} hw;

uint32_t lights_host_read32(uint32_t addr)
{
    switch (addr) {
    case REG_RCC_IOPENR:   return hw.rcc_iopenr;
    case REG_TIM7_CR1:     return hw.tim7_cr1;
    case REG_DMA1_CH7_CCR: return hw.dma1_ch7_ccr;
    case REG_GPIOC_ODR:    return hw.gpioc_odr;
    case REG_GPIOC_BSRR:   return hw.gpioc_bsrr;
    case REG_GPIOF_ODR:    return hw.gpiof_odr;
    case REG_GPIOF_BSRR:   return hw.gpiof_bsrr;
    default: assert(!"unexpected MMIO read"); return 0u;
    }
}

void lights_host_write32(uint32_t addr, uint32_t value)
{
    switch (addr) {
    case REG_TIM7_CR1:     hw.tim7_cr1 = value; break;
    case REG_DMA1_CH7_CCR: hw.dma1_ch7_ccr = value; break;
    case REG_GPIOC_BSRR:
        hw.gpioc_bsrr = value;
        if (value & (1u << 13)) hw.gpioc_odr |= (1u << 13);
        if (value & (1u << 29)) hw.gpioc_odr &= ~(1u << 13);
        break;
    case REG_GPIOF_BSRR:
        hw.gpiof_bsrr = value;
        if (value & (1u << 8))  hw.gpiof_odr |= (1u << 8);
        if (value & (1u << 24)) hw.gpiof_odr &= ~(1u << 8);
        break;
    default: assert(!"unexpected MMIO write");
    }
}

static void hw_reset(void)
{
    memset(&hw, 0, sizeof hw);
    hw.rcc_iopenr = (1u << 2) | (1u << 5);
    hw.gpiof_odr = (1u << 8);
}

/* ---- Simulated Fusion v8 API ---- */
#define MAX_EVENTS 2048u

typedef struct {
    uint64_t at_cycles;
    bool led;
    bool screen;
    bool torch;
} pulse_ev_t;

typedef struct {
    uint8_t key;
    unsigned polls;
    unsigned min_blits;
    unsigned settle_ms;
} key_ev_t;

static struct {
    uint64_t cycles;
    uint8_t fb[7][128];
    uint8_t saved_cfg[64];
    unsigned saved_cfg_len;
    unsigned save_count;
    bool led_on;
    unsigned led_calls;
    unsigned bl_on_calls;
    unsigned bl_update_calls;
    unsigned blit_full_calls;
    unsigned blit_line_calls;
    uint64_t last_blit_cyc;
    char last_normal[64];
    char last_title[64];
    char last_line4[64];
    char seen_rep[16][16];
    unsigned seen_rep_n;
    char last_tx_line4[64];
    char prev_tx_line4[64];

    key_ev_t keys[512];
    unsigned key_count;
    unsigned key_pos;
    unsigned key_poll_rem;
    uint8_t current_key;

    pulse_ev_t events[MAX_EVENTS];
    unsigned event_count;
    bool record_events;
    bool saw_wrap;
    uint32_t prev_cyc;
    bool has_prev_cyc;
} sim;

static void record_state(void)
{
    if (!sim.record_events || sim.event_count >= MAX_EVENTS)
        return;
    pulse_ev_t ev = {
        .at_cycles = sim.cycles,
        .led = sim.led_on,
        .screen = (hw.gpiof_odr & (1u << 8)) != 0u,
        .torch = (hw.gpioc_odr & (1u << 13)) != 0u,
    };
    sim.events[sim.event_count++] = ev;
}

static void push_key_after(uint8_t key, unsigned polls, unsigned min_blits, unsigned settle_ms)
{
    assert(sim.key_count < 512u);
    sim.keys[sim.key_count].key = key;
    sim.keys[sim.key_count].polls = polls;
    sim.keys[sim.key_count].min_blits = min_blits;
    sim.keys[sim.key_count].settle_ms = settle_ms;
    sim.key_count++;
}

static void push_key(uint8_t key, unsigned polls)
{
    push_key_after(key, polls, 0u, 0u);
}

static void push_release(void)
{
    push_key(APP_KEY_INVALID, 1u);
}

static void push_tap(uint8_t key)
{
    push_key(key, 1u);
    push_release();
}

static void push_tap_after(uint8_t key, unsigned min_blits, unsigned settle_ms)
{
    push_key_after(key, 1u, min_blits, settle_ms);
    push_release();
}

static bool key_ready(const key_ev_t *e)
{
    if (sim.blit_line_calls < e->min_blits)
        return false;
    if (e->min_blits > 0u && sim.cycles < sim.last_blit_cyc + (uint64_t)e->settle_ms * 48000u)
        return false;
    return true;
}

static uint8_t mock_get_key(void)
{
    if (sim.current_key != APP_KEY_INVALID) {
        if (sim.key_poll_rem > 0u) {
            sim.key_poll_rem--;
            return sim.current_key;
        }
        sim.current_key = APP_KEY_INVALID;
    }
    while (sim.key_pos < sim.key_count) {
        if (!key_ready(&sim.keys[sim.key_pos]))
            return APP_KEY_INVALID;
        uint8_t k = sim.keys[sim.key_pos].key;
        unsigned p = sim.keys[sim.key_pos].polls;
        sim.key_pos++;
        sim.current_key = k;
        sim.key_poll_rem = p > 1u ? p - 1u : 0u;
        return k;
    }
    sim.current_key = APP_KEY_INVALID;
    return APP_KEY_INVALID;
}

static void mock_delay_ms(uint32_t ms)
{
    sim.cycles += (uint64_t)ms * 48000u;
    assert(sim.cycles < 20000000000ULL); /* guard against test hang */
}
static uint32_t mock_cycles(void)
{
    uint32_t v = (uint32_t)sim.cycles;
    if (sim.has_prev_cyc && v < sim.prev_cyc)
        sim.saw_wrap = true;
    sim.prev_cyc = v;
    sim.has_prev_cyc = true;
    sim.cycles += 500u;
    return v;
}
static int8_t mock_nav_dir(uint8_t key)
{
    if (key == APP_KEY_DOWN) return 1;
    if (key == APP_KEY_UP) return -1;
    return 0;
}
static void mock_display_clear(void) { memset(sim.fb, 0, sizeof sim.fb); }
static void mock_print_bold(const char *s, uint8_t x, uint8_t end, uint8_t line)
{
    (void)end;
    assert(line < 7u && x < 128u);
    assert((unsigned)x + strlen(s) * 7u <= 128u); /* never overflow 128px LCD row */
    for (const unsigned char *p = (const unsigned char *)s; *p; ++p)
        assert(*p >= 0x20u && *p < 0x7Fu); /* printable ASCII only */
    if (line == 0u && x == 0u) {
        strncpy(sim.last_title, s, sizeof sim.last_title - 1u);
        sim.last_title[sizeof sim.last_title - 1u] = '\0';
    } else if (line == 4u && x == 0u) {
        strncpy(sim.last_line4, s, sizeof sim.last_line4 - 1u);
        sim.last_line4[sizeof sim.last_line4 - 1u] = '\0';
    } else if (line == 4u && x == 64u && sim.record_events) {
        if (sim.seen_rep_n < 16u &&
            (sim.seen_rep_n == 0u || strcmp(sim.seen_rep[sim.seen_rep_n - 1u], s) != 0)) {
            strncpy(sim.seen_rep[sim.seen_rep_n], s, 15u);
            sim.seen_rep[sim.seen_rep_n][15] = '\0';
            sim.seen_rep_n++;
        }
    }
}
static void mock_print_normal(const char *s, uint8_t x, uint8_t end, uint8_t line)
{
    (void)end;
    assert(line < 7u && x < 128u);
    assert((unsigned)x + strlen(s) * 7u <= 128u); /* never overflow 128px LCD row */
    strncpy(sim.last_normal, s, sizeof sim.last_normal - 1u);
    sim.last_normal[sizeof sim.last_normal - 1u] = '\0';
}
static void mock_print_tiny(const char *s, uint8_t x, uint8_t y, bool status, bool fill)
{
    (void)s;
    assert(!status && fill && x < 128u && y + 6u <= 56u);
}
static void mock_blit_full(void) { sim.blit_full_calls++; }
static void mock_blit_line(unsigned line)
{
    assert(line < 7u);
    if (line == 4u) {
        strncpy(sim.prev_tx_line4, sim.last_tx_line4, sizeof sim.prev_tx_line4 - 1u);
        sim.prev_tx_line4[sizeof sim.prev_tx_line4 - 1u] = '\0';
        strncpy(sim.last_tx_line4, sim.last_line4, sizeof sim.last_tx_line4 - 1u);
        sim.last_tx_line4[sizeof sim.last_tx_line4 - 1u] = '\0';
    }
    sim.blit_line_calls++;
    sim.last_blit_cyc = sim.cycles;
}
static void mock_led(bool on)
{
    sim.led_on = on;
    sim.led_calls++;
    record_state();
}
static void mock_cfg_load(uint8_t *buf, uint8_t len)
{
    for (unsigned i = 0u; i < len; ++i)
        buf[i] = i < sim.saved_cfg_len ? sim.saved_cfg[i] : 0xFFu;
}
static void mock_cfg_save(const uint8_t *buf, uint8_t len)
{
    assert(len <= sizeof sim.saved_cfg);
    memcpy(sim.saved_cfg, buf, len);
    sim.saved_cfg_len = len;
    sim.save_count++;
}
static void mock_bl_on(void) { sim.bl_on_calls++; }
static void mock_bl_update(void) { sim.bl_update_calls++; }
static char *mock_append_u32(char *dst, uint32_t u)
{
    int n = sprintf(dst, "%u", u);
    return dst + n;
}

static app_api_t make_api(void)
{
    app_api_t a;
    memset(&a, 0, sizeof a);
    a.abi_major = APP_ABI_MAJOR;
    a.api_level = 5;
    a.api_size = sizeof a;
    a.fb = sim.fb;
    a.display_clear = mock_display_clear;
    a.print_bold = mock_print_bold;
    a.print_normal = mock_print_normal;
    a.print_tiny = mock_print_tiny;
    a.blit_full = mock_blit_full;
    a.blit_line = mock_blit_line;
    a.get_key = mock_get_key;
    a.delay_ms = mock_delay_ms;
    a.led = mock_led;
    a.cfg_load = mock_cfg_load;
    a.cfg_save = mock_cfg_save;
    a.backlight_on = mock_bl_on;
    a.backlight_update = mock_bl_update;
    a.nav_dir = mock_nav_dir;
    a.cycles_48mhz = mock_cycles;
    a.append_u32 = mock_append_u32;
    return a;
}

static void sim_reset(bool keep_cfg)
{
    hw_reset();
    uint8_t cfg_bak[64];
    unsigned cfg_len = sim.saved_cfg_len;
    if (keep_cfg)
        memcpy(cfg_bak, sim.saved_cfg, sizeof cfg_bak);
    memset(&sim, 0, sizeof sim);
    sim.cycles = (uint64_t)(0xFFFFFFFFu - 48000000u); /* ~1 s before 32-bit wrap, mid-SOS */
    if (keep_cfg) {
        memcpy(sim.saved_cfg, cfg_bak, sizeof cfg_bak);
        sim.saved_cfg_len = cfg_len;
    }
}

/* Extract ON durations (ms) and OFF gaps between ON pulses (ms) from LED events,
 * verifying sub-millisecond precision with the 5 ms poll and 500-cycle clock mock. */
static void assert_exact_ms(uint64_t cycles, unsigned expected_ms)
{
    uint64_t target = (uint64_t)expected_ms * 48000u;
    uint64_t diff = cycles > target ? cycles - target : target - cycles;
    assert(diff <= 48000u); /* within +-1.0 ms (delay_ms(1) edge granularity) */
}

static unsigned extract_pulses(uint64_t *on_cyc, uint64_t *off_cyc, unsigned cap)
{
    unsigned on_n = 0u, off_n = 0u;
    bool in_pulse = false;
    uint64_t pulse_start = 0u, pulse_end = 0u;
    for (unsigned i = 0u; i < sim.event_count; ++i) {
        if (sim.events[i].led && !in_pulse) {
            assert(on_n < cap);
            pulse_start = sim.events[i].at_cycles;
            in_pulse = true;
        } else if (!sim.events[i].led && in_pulse) {
            pulse_end = sim.events[i].at_cycles;
            if (on_n < cap)
                on_cyc[on_n++] = pulse_end - pulse_start;
            in_pulse = false;
            for (unsigned j = i + 1u; j < sim.event_count; ++j) {
                if (sim.events[j].led) {
                    if (off_n < cap)
                        off_cyc[off_n++] = sim.events[j].at_cycles - pulse_end;
                    break;
                }
            }
        }
    }
    return on_n;
}

/* ---- Unit tests: Morse codec & timing ---- */
static void test_morse_codec(void)
{
    assert(morse_unit_ms(5) == 240u);
    assert(morse_unit_ms(12) == 100u);
    assert(morse_unit_ms(20) == 60u);
    assert(morse_unit_ms(30) == 40u);
    assert(morse_unit_ms(1) == 240u);
    assert(morse_unit_ms(99) == 40u);
    assert(morse_unit_cycles(12) == 4800000u);
    assert(morse_unit_cycles(30) == 1920000u);

    struct { char ch; const char *code; } cases[] = {
        {'A', ".-"}, {'B', "-..."}, {'C', "-.-."}, {'D', "-.."}, {'E', "."},
        {'F', "..-."}, {'G', "--."}, {'H', "...."}, {'I', ".."}, {'J', ".---"},
        {'K', "-.-"}, {'L', ".-.."}, {'M', "--"}, {'N', "-."}, {'O', "---"},
        {'P', ".--."}, {'Q', "--.-"}, {'R', ".-."}, {'S', "..."}, {'T', "-"},
        {'U', "..-"}, {'V', "...-"}, {'W', ".--"}, {'X', "-..-"}, {'Y', "-.--"},
        {'Z', "--.."},
        {'0', "-----"}, {'1', ".----"}, {'2', "..---"}, {'3', "...--"}, {'4', "....-"},
        {'5', "....."}, {'6', "-...."}, {'7', "--..."}, {'8', "---.."}, {'9', "----."},
        {'.', ".-.-.-"}, {',', "--..--"}, {'?', "..--.."}, {'/', "-..-."}, {'-', "-....-"},
        {'s', "..."}, {'o', "---"},
    };
    for (unsigned i = 0u; i < sizeof cases / sizeof *cases; ++i) {
        char buf[8];
        unsigned n = morse_format(cases[i].ch, buf, sizeof buf);
        assert(n == strlen(cases[i].code) && strcmp(buf, cases[i].code) == 0);
    }
    assert(morse_encode(' ') == 0u);
    assert(morse_encode('@') == 0xFFFFu);

    char out[25];
    unsigned len = morse_sanitize("  hi@@  there  73! ", out, 24u);
    assert(len == 11u && strcmp(out, "HI THERE 73") == 0);
}

/* ---- Unit tests: Hardware lights controller ---- */
static void test_lights_controller(void)
{
    app_api_t a = make_api();

    /* 1. SCREEN + LED with active TIM7/DMA7 PWM -> stops PWM, toggles, restores PWM. */
    sim_reset(false);
    hw.tim7_cr1 = 1u;
    hw.dma1_ch7_ccr = 1u;
    hw.gpioc_odr = (1u << 13);
    lights_session_t ls;
    lights_begin(&ls, &a, LIGHT_SCR_LED);
    assert(hw.tim7_cr1 == 0u && hw.dma1_ch7_ccr == 0u);
    assert(!sim.led_on && !(hw.gpiof_odr & (1u << 8)));
    assert(hw.gpioc_odr & (1u << 13));

    lights_set(&ls, true);
    assert(sim.led_on && (hw.gpiof_odr & (1u << 8)));
    /* Simulate stray backlight_on() from get_key(), then reassert OFF. */
    hw.gpiof_odr |= (1u << 8);
    lights_set(&ls, false);
    assert(!sim.led_on && !(hw.gpiof_odr & (1u << 8)));

    lights_end(&ls);
    assert(!sim.led_on && (hw.gpiof_odr & (1u << 8)));
    assert(hw.tim7_cr1 == 1u && hw.dma1_ch7_ccr == 1u && sim.bl_on_calls == 1u);

    /* 2. ALL mode with torch initially OFF, TIM7/DMA7 off -> restores torch OFF. */
    sim_reset(false);
    lights_begin(&ls, &a, LIGHT_ALL);
    lights_set(&ls, true);
    assert(sim.led_on && (hw.gpiof_odr & (1u << 8)) && (hw.gpioc_odr & (1u << 13)));
    lights_end(&ls);
    assert(!sim.led_on && (hw.gpiof_odr & (1u << 8)) && !(hw.gpioc_odr & (1u << 13)));
    assert(hw.tim7_cr1 == 0u && hw.dma1_ch7_ccr == 0u);

    /* 3. Missing GPIO clock in RCC_IOPENR skips absent port safely. */
    sim_reset(false);
    hw.rcc_iopenr = (1u << 5);
    lights_begin(&ls, &a, LIGHT_TORCH);
    lights_set(&ls, true);
    assert(!(hw.gpioc_odr & (1u << 13)));
    lights_end(&ls);
}

/* ---- End-to-end app_main tests ---- */
static void test_sos_transmission_and_wrap(void)
{
    /* Default launch: SOS at 12 WPM (100 ms/unit) in SCR+LED, crossing 32-bit wrap! */
    sim_reset(false);
    app_api_t a = make_api();
    push_release();                              /* initial get_key() */
    push_tap(APP_KEY_MENU);                      /* ROW_START focused -> TX SOS (ONCE, completes naturally) */
    push_key_after(APP_KEY_EXIT, 1u, 3u, 600u);  /* delivered on READY after SOS (500ms after blit 3) finishes */

    sim.record_events = true;
    app_main(&a);
    sim.record_events = false;

    assert(sim.key_pos == sim.key_count);
    assert(sim.saw_wrap); /* crossed 0xFFFFFFFF -> 0x00000000 cleanly! */
    assert(!sim.led_on && (hw.gpiof_odr & (1u << 8)));
    assert(sim.blit_full_calls >= 3u && sim.blit_line_calls == 3u);

    uint64_t on_cyc[16], off_cyc[16];
    unsigned n = extract_pulses(on_cyc, off_cyc, 16u);
    const unsigned want_on[9]  = {100, 100, 100, 300, 300, 300, 100, 100, 100};
    const unsigned want_off[8] = {100, 100, 300, 100, 100, 300, 100, 100};
    assert(n == 9u);
    for (unsigned i = 0u; i < 9u; ++i) assert_exact_ms(on_cyc[i], want_on[i]);
    for (unsigned i = 0u; i < 8u; ++i) assert_exact_ms(off_cyc[i], want_off[i]);
}

static void test_wpm_speed_and_persistence(void)
{
    /* Navigate from ROW_START (4) -> ROW_MSG (0) -> ROW_LIGHT (1) -> ROW_SPEED (2).
     * Set speed to 20 WPM (60 ms/unit) using UP/DOWN + hold auto-repeat, switch to
     * LOOP, start SOS, then abort mid-second-loop with EXIT! Reload cfg on next launch. */
    sim_reset(false);
    app_api_t a = make_api();
    push_release();            /* initial get_key() -> ROW_START */
    push_tap(APP_KEY_DOWN);    /* -> ROW_MSG (0) */
    push_tap(APP_KEY_DOWN);    /* -> ROW_LIGHT (1) */
    push_tap(APP_KEY_DOWN);    /* -> ROW_SPEED (2) */
    push_tap(APP_KEY_MENU);    /* enter editing Speed (12 WPM) */
    /* 12 -> 20 WPM: 1 tap DOWN (13) + held DOWN (1st step -> 14, +6 repeats @ 320+80*k ms -> 20 WPM) */
    push_tap(APP_KEY_DOWN);    /* 13 */
    push_key(APP_KEY_DOWN, 80u); /* 14..20 WPM */
    push_release();
    push_tap(APP_KEY_MENU);    /* finish editing Speed */
    push_tap(APP_KEY_DOWN);    /* -> ROW_REPEAT (3) */
    push_tap(APP_KEY_MENU);    /* edit Repeat -> LOOP */
    push_tap(APP_KEY_DOWN);
    push_tap(APP_KEY_MENU);    /* done Repeat */
    push_tap(APP_KEY_DOWN);    /* -> ROW_START (4) */
    push_tap(APP_KEY_MENU);                    /* start TX (SOS at 20 WPM, LOOP) */
    push_tap_after(APP_KEY_EXIT, 3u, 500u);    /* abort during 2s loop pause after 1st full SOS (300ms)! */
    push_key(APP_KEY_EXIT, 1u);                /* exit app cleanly */

    sim.record_events = true;
    app_main(&a);
    sim.record_events = false;

    assert(sim.key_pos == sim.key_count);
    assert(sim.save_count >= 9u);
    uint64_t on_cyc[16], off_cyc[16];
    unsigned n = extract_pulses(on_cyc, off_cyc, 16u);
    const unsigned want_on[9] = {60, 60, 60, 180, 180, 180, 60, 60, 60};
    assert(n == 9u);
    for (unsigned i = 0u; i < 9u; ++i) assert_exact_ms(on_cyc[i], want_on[i]);

    /* Relaunch with saved config: Speed=20 WPM & Repeat=LOOP must persist! */
    sim_reset(true);
    a = make_api();
    push_release();
    push_tap(APP_KEY_MENU);                 /* immediately starts TX with persisted 20 WPM + LOOP */
    push_tap_after(APP_KEY_MENU, 3u, 500u); /* abort TX with MENU after 1st SOS (must NOT exit app!) */
    push_key(APP_KEY_EXIT, 1u);             /* exit app cleanly */
    sim.record_events = true;
    app_main(&a);
    sim.record_events = false;
    assert(sim.key_pos == sim.key_count);
    assert(extract_pulses(on_cyc, off_cyc, 16u) == 9u);
    assert_exact_ms(on_cyc[0], 60u);
    assert(strcmp(sim.last_title, "MORSE LIGHT") == 0);

    /* Lower clamp 5 WPM and upper clamp 30 WPM via held UP/DOWN. */
    sim_reset(true);
    a = make_api();
    push_release();
    push_tap(APP_KEY_DOWN);    /* ROW_MSG */
    push_tap(APP_KEY_DOWN);    /* ROW_LIGHT */
    push_tap(APP_KEY_DOWN);    /* ROW_SPEED (20) */
    push_tap(APP_KEY_MENU);
    push_key(APP_KEY_UP, 160u); /* clamp at 5 WPM */
    push_release();
    push_tap(APP_KEY_MENU);
    push_tap(APP_KEY_UP);      /* ROW_LIGHT */
    push_tap(APP_KEY_UP);      /* ROW_MSG */
    push_tap(APP_KEY_UP);      /* ROW_START */
    push_tap(APP_KEY_MENU);                        /* send SOS at 5 WPM (240 ms/unit), Repeat=2s */
    push_tap_after(APP_KEY_EXIT, 4u, 0u);          /* blits 1..3=SOS, 4=WAIT 00:02 -> abort during wait! */
    push_key(APP_KEY_EXIT, 1u);                    /* exit app cleanly */
    sim.record_events = true;
    app_main(&a);
    sim.record_events = false;
    assert(extract_pulses(on_cyc, off_cyc, 16u) == 9u);
    assert_exact_ms(on_cyc[0], 240u);
}

static void test_all_light_modes_and_word_gap(void)
{
    /* Cycle Light from SCR+LED (3) -> SCR+TRCH (4) -> ALL (5), send OK (O ---, 3u gap, K -.-) */
    sim_reset(false);
    app_api_t a = make_api();
    push_release();
    push_tap(APP_KEY_DOWN); /* ROW_MSG (0: SOS) */
    push_tap(APP_KEY_MENU);
    push_tap(APP_KEY_UP);
    push_tap(APP_KEY_UP);
    push_tap(APP_KEY_UP);   /* SOS -> 73 -> OK (4) */
    push_tap(APP_KEY_MENU);
    push_tap(APP_KEY_DOWN); /* ROW_LIGHT (1: SCR+LED = 3) */
    push_tap(APP_KEY_MENU);
    push_tap(APP_KEY_DOWN); /* 4: SCR+TRCH */
    push_tap(APP_KEY_DOWN); /* 5: ALL */
    push_tap(APP_KEY_MENU);
    push_tap(APP_KEY_UP);   /* ROW_MSG */
    push_tap(APP_KEY_UP);   /* ROW_START */
    push_tap(APP_KEY_MENU); /* TX "OK" at 12 WPM in ALL mode (ONCE, completes naturally) */
    push_key_after(APP_KEY_EXIT, 1u, 2u, 1200u); /* delivered on READY after OK (1100ms after blit 2) finishes */

    sim.record_events = true;
    app_main(&a);
    sim.record_events = false;

    uint64_t on_cyc[16], off_cyc[16];
    /* O = 300,300,300; gap = 300; K = 300,100,300 */
    const unsigned want_on[6]  = {300, 300, 300, 300, 100, 300};
    const unsigned want_off[5] = {100, 100, 300, 100, 100};
    assert(extract_pulses(on_cyc, off_cyc, 16u) == 6u);
    for (unsigned i = 0u; i < 6u; ++i) assert_exact_ms(on_cyc[i], want_on[i]);
    for (unsigned i = 0u; i < 5u; ++i) assert_exact_ms(off_cyc[i], want_off[i]);
    /* Verify screen and torch ALSO toggled in lockstep with LED during ALL mode. */
    unsigned scr_edges = 0u, torch_edges = 0u;
    bool ps = false, pt = false;
    for (unsigned i = 0u; i < sim.event_count; ++i) {
        if (sim.events[i].screen != ps) { scr_edges++; ps = sim.events[i].screen; }
        if (sim.events[i].torch != pt)  { torch_edges++; pt = sim.events[i].torch; }
    }
    assert(scr_edges >= 12u && torch_edges >= 12u);
}

static void test_custom_text_editor(void)
{
    /* Open editor with '*', type "E T" (tests 7u word gap!):
     *   key 3 twice -> E
     *   key 0 once  -> space
     *   key 8 once  -> T
     *   MENU        -> save & select CUSTOM & focus Start TX
     *   MENU        -> transmit "E T" at 12 WPM (100 ms ON, 700 ms word gap, 300 ms ON!) */
    sim_reset(false);
    app_api_t a = make_api();
    push_release();
    push_tap(APP_KEY_STAR);    /* open editor preloaded with "CQ CQ" (len=5) */
    for (unsigned i = 0u; i < 5u; ++i) push_tap(APP_KEY_F); /* delete "CQ CQ" */
    push_tap(APP_KEY_3);       /* D */
    push_tap(APP_KEY_3);       /* E */
    push_tap(APP_KEY_0);       /* ' ' */
    push_tap(APP_KEY_8);       /* T */
    push_tap(APP_KEY_MENU);    /* save custom "E T" -> ROW_START */
    push_tap(APP_KEY_MENU);    /* transmit "E T" (ONCE, completes naturally) */
    push_key_after(APP_KEY_EXIT, 1u, 2u, 600u); /* delivered on READY after "E T" (300ms) finishes */

    sim.record_events = true;
    app_main(&a);
    sim.record_events = false;

    assert(strcmp(sim.last_normal, "E T") == 0);
    uint64_t on_cyc[16], off_cyc[16];
    assert(extract_pulses(on_cyc, off_cyc, 16u) == 2u);
    assert_exact_ms(on_cyc[0], 100u);
    assert_exact_ms(off_cyc[0], 700u);
    assert_exact_ms(on_cyc[1], 300u);

    /* Test long-press digit ('7' held 52 loops -> '7': --...), cursor move, backspace, cancel. */
    sim_reset(true);
    a = make_api();
    push_release();
    push_tap(APP_KEY_STAR);    /* open editor preloaded with "E T", cursor=3 */
    push_tap(APP_KEY_F);       /* del 'T' -> "E " */
    push_tap(APP_KEY_F);       /* del ' ' -> "E" */
    push_key(APP_KEY_7, 52u);  /* hold 7 >= 500ms -> inserts '7' (not P) */
    push_release();
    push_tap(APP_KEY_UP);      /* cursor left before '7' */
    push_tap(APP_KEY_3);       /* insert 'D' before '7' -> "D7" */
    push_tap(APP_KEY_EXIT);    /* CANCEL -> must keep previous custom "E T"! */
    push_key(APP_KEY_EXIT, 1u); /* exit app cleanly */
    app_main(&a);
    assert(sim.key_pos == sim.key_count);

    /* Verify saved custom message is still "E T" by transmitting it again. */
    sim_reset(true);
    a = make_api();
    push_release();
    push_tap(APP_KEY_MENU);    /* ROW_START -> TX "E T" (ONCE, completes naturally) */
    push_key_after(APP_KEY_EXIT, 1u, 2u, 600u); /* delivered on READY after "E T" (500ms) finishes */
    sim.record_events = true;
    app_main(&a);
    sim.record_events = false;
    assert(sim.key_pos == sim.key_count);
    assert(extract_pulses(on_cyc, off_cyc, 16u) == 2u);
    assert_exact_ms(off_cyc[0], 700u);
    /* Verify mid-TX abort by pressing EXIT after the first character ('S'). */
    sim_reset(false);
    a = make_api();
    hw.tim7_cr1 = 1u;
    hw.dma1_ch7_ccr = 1u;
    push_release();
    push_tap(APP_KEY_MENU);
    push_tap_after(APP_KEY_EXIT, 1u, 600u);     /* abort after 1st 'S' (500ms), during 300ms gap before 'O' */
    push_key(APP_KEY_EXIT, 1u);                 /* exit app cleanly */
    sim.record_events = true;
    app_main(&a);
    sim.record_events = false;
    assert(sim.key_pos == sim.key_count);
    assert(extract_pulses(on_cyc, off_cyc, 16u) == 3u);
    assert(!sim.led_on && (hw.gpiof_odr & (1u << 8)) && hw.tim7_cr1 == 1u && hw.dma1_ch7_ccr == 1u);
}

static void test_launch_key_safety(void)
{
    /* Held EXIT at launch returns immediately without drawing or modifying hardware. */
    sim_reset(false);
    app_api_t a = make_api();
    push_key(APP_KEY_EXIT, 1u);
    app_main(&a);
    assert(sim.blit_full_calls == 0u && !sim.led_on);

    /* Held MENU at launch must NOT start TX; user must release and press MENU freshly. */
    sim_reset(false);
    a = make_api();
    push_key(APP_KEY_MENU, 3u);
    push_tap(APP_KEY_EXIT);
    app_main(&a);
    assert(sim.blit_line_calls == 0u);
}

static void test_repeat_delays(void)
{
    /* 1. Cycle Repeat through ONCE -> 2s -> 1m -> 2m -> 3m -> 5m -> 10m -> ONCE -> 2s,
     *    then run 2s repeat past the full 2s countdown into a 2nd SOS TX! */
    sim_reset(false);
    hw.tim7_cr1 = 1u;
    hw.dma1_ch7_ccr = 1u;
    app_api_t a = make_api();
    push_release();            /* ROW_START */
    push_tap(APP_KEY_DOWN);    /* ROW_MSG */
    push_tap(APP_KEY_DOWN);    /* ROW_LIGHT */
    push_tap(APP_KEY_DOWN);    /* ROW_SPEED */
    push_tap(APP_KEY_DOWN);    /* ROW_REPEAT */
    push_tap(APP_KEY_MENU);    /* edit Repeat (0: ONCE) */
    for (unsigned i = 0u; i < 7u; ++i)
        push_tap(APP_KEY_DOWN); /* wrap through 1..6 -> 0 (ONCE) */
    push_tap(APP_KEY_DOWN);    /* 1: 2s */
    push_tap(APP_KEY_MENU);    /* done Repeat */
    push_tap(APP_KEY_DOWN);    /* ROW_START */
    push_tap(APP_KEY_MENU);    /* TX SOS at 12 WPM (0.9s after blit 3) + 2s WAIT -> 2nd SOS! */
    /* After 1st SOS (3 blits) + 2.2s wait, 2nd SOS has started (blit_line >= 4); abort during 2nd SOS! */
    push_tap_after(APP_KEY_EXIT, 6u, 0u);
    push_key(APP_KEY_EXIT, 1u);

    sim.record_events = true;
    app_main(&a);
    sim.record_events = false;

    assert(sim.key_pos == sim.key_count);
    static const char *const k_want_rep[9] = { "ONCE", "2s", "1m", "2m", "3m", "5m", "10m", "ONCE", "2s" };
    assert(sim.seen_rep_n == 9u);
    for (unsigned i = 0u; i < 9u; ++i)
        assert(strcmp(sim.seen_rep[i], k_want_rep[i]) == 0);
    assert(sim.blit_line_calls >= 6u); /* 3 chars of SOS #1 + 2s WAIT + SOS #2 started! */
    assert(!sim.led_on && hw.tim7_cr1 == 1u && hw.dma1_ch7_ccr == 1u);
    uint64_t on_cyc[32], off_cyc[32];
    unsigned n = extract_pulses(on_cyc, off_cyc, 32u);
    assert(n >= 9u && n <= 18u);

    /* 2. Select 1m (60s), let countdown tick 1:00 -> 0:59 -> 0:58 -> 0:57 (verifies PWM restored
     *    during wait, backlight_update active, and multi-minute wrap-safe slicing), then abort! */
    sim_reset(true); /* persisted Repeat = 2s */
    hw.tim7_cr1 = 1u;
    hw.dma1_ch7_ccr = 1u;
    a = make_api();
    push_release();            /* ROW_START */
    push_tap(APP_KEY_DOWN);    /* ROW_MSG */
    push_tap(APP_KEY_DOWN);    /* ROW_LIGHT */
    push_tap(APP_KEY_DOWN);    /* ROW_SPEED */
    push_tap(APP_KEY_DOWN);    /* ROW_REPEAT */
    push_tap(APP_KEY_MENU);    /* edit Repeat (2s -> 1m) */
    push_tap(APP_KEY_DOWN);    /* 2: 1m */
    push_tap(APP_KEY_MENU);    /* done Repeat */
    push_tap(APP_KEY_DOWN);    /* ROW_START */
    push_tap(APP_KEY_MENU);    /* TX SOS -> enters WAIT 01:00 */
    push_tap_after(APP_KEY_EXIT, 6u, 0u); /* blits 1..3=SOS, 4=WAIT 01:00, 5=WAIT 00:59, 6=WAIT 00:58 -> abort! */
    push_key(APP_KEY_EXIT, 1u);

    sim.record_events = true;
    app_main(&a);
    sim.record_events = false;

    assert(sim.key_pos == sim.key_count);
    assert(sim.blit_line_calls == 6u); /* 3 SOS chars + 3 countdown ticks (01:00, 00:59, 00:58)! */
    assert(strcmp(sim.prev_tx_line4, "WAIT 00:59") == 0);
    assert(strcmp(sim.last_tx_line4, "WAIT 00:58") == 0);
    assert(sim.saw_wrap); /* 3+ seconds from 1s before wrap MUST cross 0xFFFFFFFF! */
    assert(sim.bl_update_calls > 50u); /* normal backlight_update ran during wait */
    assert(!sim.led_on && hw.tim7_cr1 == 1u && hw.dma1_ch7_ccr == 1u);
    assert(sim.saved_cfg_len >= 8u && sim.saved_cfg[7] == 2u); /* repeat=2 (1m) persisted */

    /* 3. Select 10m (6 steps from 1m: 2m,3m,5m,10m -> 4 steps), verify WAIT 10:00 on line 4! */
    sim_reset(true);
    a = make_api();
    push_release();
    push_tap(APP_KEY_DOWN);    /* ROW_MSG */
    push_tap(APP_KEY_DOWN);    /* ROW_LIGHT */
    push_tap(APP_KEY_DOWN);    /* ROW_SPEED */
    push_tap(APP_KEY_DOWN);    /* ROW_REPEAT */
    push_tap(APP_KEY_MENU);    /* edit Repeat (1m -> 2m -> 3m -> 5m -> 10m) */
    for (unsigned i = 0u; i < 4u; ++i)
        push_tap(APP_KEY_DOWN);
    push_tap(APP_KEY_MENU);
    push_tap(APP_KEY_DOWN);    /* ROW_START */
    push_tap(APP_KEY_MENU);    /* TX SOS -> WAIT 10:00 */
    push_tap_after(APP_KEY_EXIT, 4u, 0u); /* blits 1..3=SOS, 4=WAIT 10:00 -> abort! */
    push_key(APP_KEY_EXIT, 1u);

    app_main(&a);
    assert(sim.key_pos == sim.key_count);
    assert(strcmp(sim.last_tx_line4, "WAIT 10:00") == 0);
    assert(sim.saved_cfg_len >= 8u && sim.saved_cfg[7] == 6u); /* repeat=6 (10m) persisted */
}

int main(void)
{
    test_morse_codec();
    test_lights_controller();
    test_sos_transmission_and_wrap();
    test_wpm_speed_and_persistence();
    test_all_light_modes_and_word_gap();
    test_custom_text_editor();
    test_launch_key_safety();
    test_repeat_delays();
    puts("morse-light native: codec, lights/TIM7/DMA7 restore, SOS/OK/E T exact timing, 32-bit wrap, 5-30 WPM speed/repeat/cfg, ALL light modes, custom multi-tap editor and launch safety passed");
    return 0;
}
