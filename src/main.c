/* Morse Light — optical Morse code transmitter for F4HWN Fusion v8.0.0.
 * Blinks the screen backlight (PF8), green status LED (api->led), and/or top
 * flashlight/torch LED (PC13), individually or together. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "app_api.h"
#include "morse.h"
#include "lights.h"

#define LOOP_MS          10u
#define REPEAT_DELAY_MS  320u
#define REPEAT_RATE_MS   80u
#define EDIT_HOLD_MS     500u
#define EDIT_COMMIT_MS   800u
#define POLL_TX_MS       5u

#define MSG_MAX          24u
#define PRESET_CUSTOM    6u
#define PRESET_COUNT     7u
#define REPEAT_COUNT     7u

enum {
    ROW_MSG = 0,
    ROW_LIGHT,
    ROW_SPEED,
    ROW_REPEAT,
    ROW_START,
    ROW_COUNT
};

enum {
    SCREEN_READY = 0,
    SCREEN_EDIT,
    SCREEN_TX
};

#define CFG_MAGIC    0x4D4C0100u /* "ML" + version 1 */

typedef struct {
    uint32_t magic;
    uint8_t preset;
    uint8_t light;
    uint8_t wpm;
    uint8_t repeat;
    char custom[MSG_MAX + 4u];
} app_cfg_t;

_Static_assert(sizeof(app_cfg_t) == 8u + MSG_MAX + 4u, "packed config layout");

static struct {
    const app_api_t *api;
    app_cfg_t cfg;
    uint8_t screen;
    uint8_t item;
    uint8_t prev_key;
    uint8_t pend_key;
    uint8_t pend_idx;
    uint8_t edit_len;
    uint8_t edit_cur;
    uint16_t held_ms;
    uint16_t pend_ms;
    bool editing;
    bool dirty;
    bool pend;
    bool hold_fired;
    bool empty_warn;
    char edit[MSG_MAX + 1u];
} g;

static const char k_presets[] = "SOS\0" "HELP\0" "CQ\0" "TEST\0" "OK\0" "73\0" "CUSTOM\0";
static const char k_repeats[] = "ONCE\0" "2s\0" "1m\0" "2m\0" "3m\0" "5m\0" "10m\0";
static const uint16_t k_repeat_sec[REPEAT_COUNT] = { 0u, 2u, 60u, 120u, 180u, 300u, 600u };
static const char k_keymap[] = " 0\0" ".,?/-1\0" "ABC2\0" "DEF3\0" "GHI4\0" "JKL5\0" "MNO6\0" "PQRS7\0" "TUV8\0" "WXYZ9\0";

#define preset_name(i) lights_str_at(k_presets, (i))
#define repeat_name(i) lights_str_at(k_repeats, (i))

static __attribute__((noinline)) uint8_t step_wrap(uint8_t v, int dir, uint8_t count)
{
    if (dir > 0)
        return (uint8_t)(++v >= count ? 0u : v);
    return (uint8_t)(v ? v - 1u : count - 1u);
}

static __attribute__((noinline)) void ui_bold(const char *s, uint8_t line)
{
    g.api->print_bold(s, 0u, 0u, line);
}

static __attribute__((noinline)) void ui_tiny(const char *s, uint8_t y)
{
    g.api->print_tiny(s, 0u, y, false, true);
}

static __attribute__((noinline)) int key_dir(uint8_t key)
{
    if (g.api->nav_dir)
        return g.api->nav_dir(key);
    if (key == APP_KEY_DOWN) return 1;
    if (key == APP_KEY_UP) return -1;
    return 0;
}

static const char *active_message(void)
{
    if (g.cfg.preset == PRESET_CUSTOM && g.cfg.custom[0])
        return g.cfg.custom;
    return preset_name(g.cfg.preset);
}

static __attribute__((noinline)) void load_cfg(void)
{
    if (g.api->cfg_load) {
        g.api->cfg_load((uint8_t *)&g.cfg, (uint8_t)sizeof g.cfg);
        if (g.cfg.magic == CFG_MAGIC &&
            g.cfg.preset < PRESET_COUNT && g.cfg.light < LIGHT_MODE_COUNT &&
            (unsigned)(g.cfg.wpm - MORSE_WPM_MIN) <= (MORSE_WPM_MAX - MORSE_WPM_MIN) &&
            g.cfg.repeat < REPEAT_COUNT) {
            g.cfg.custom[MSG_MAX] = '\0';
            if (morse_sanitize(g.cfg.custom, g.cfg.custom, MSG_MAX) > 0u)
                return;
        }
    }

    g.cfg.preset = 0u;
    g.cfg.light = LIGHT_SCR_LED;
    g.cfg.wpm = MORSE_WPM_DEFAULT;
    g.cfg.repeat = 0u;
    morse_sanitize("CQ CQ", g.cfg.custom, MSG_MAX);
}

static __attribute__((noinline)) void save_cfg(void)
{
    if (!g.api->cfg_save)
        return;
    g.cfg.magic = CFG_MAGIC;
    g.api->cfg_save((const uint8_t *)&g.cfg, (uint8_t)sizeof g.cfg);
}

static __attribute__((noinline)) char *fmt_wpm(char *dst)
{
    char *p = g.api->append_u32(dst, g.cfg.wpm);
    *p++ = ' '; *p++ = 'W'; *p++ = 'P'; *p++ = 'M'; *p = '\0';
    return p;
}

static __attribute__((noinline)) void draw_ready(void)
{
    const app_api_t *a = g.api;
    char val[16];
    a->display_clear();
    ui_bold("MORSE LIGHT", 0u);

    static const char k_labels[] = "Msg:\0" "Light:\0" "Speed:\0" "Repeat:\0" "Start TX\0";

    for (unsigned i = 0u; i < ROW_COUNT; ++i) {
        val[0] = (g.item != i) ? ' ' : (g.editing ? '*' : '>');
        val[1] = '\0';
        uint8_t row = (uint8_t)(1u + i);
        a->print_bold(val, 0u, 0u, row);
        a->print_bold(lights_str_at(k_labels, i), 8u, 0u, row);

        char *p = val;
        if (i == ROW_MSG) {
            p = (char *)preset_name(g.cfg.preset);
        } else if (i == ROW_LIGHT) {
            p = (char *)lights_mode_name(g.cfg.light);
        } else if (i == ROW_SPEED) {
            fmt_wpm(val);
        } else if (i == ROW_REPEAT) {
            p = (char *)repeat_name(g.cfg.repeat);
        } else {
            continue;
        }
        a->print_bold(p, 64u, 0u, row);
    }

    ui_tiny(g.editing ? "UP/DN Adj  MENU Done" : "UP/DN Sel M Set/Go * Edit", 50u);
    a->blit_full();
}

static __attribute__((noinline)) void adjust_item(int dir)
{
    if (g.item == ROW_MSG)
        g.cfg.preset = step_wrap(g.cfg.preset, dir, PRESET_COUNT);
    else if (g.item == ROW_LIGHT)
        g.cfg.light = step_wrap(g.cfg.light, dir, LIGHT_MODE_COUNT);
    else if (g.item == ROW_REPEAT)
        g.cfg.repeat = step_wrap(g.cfg.repeat, dir, REPEAT_COUNT);
    else if (g.item == ROW_SPEED) {
        int next = (int)g.cfg.wpm + dir;
        if (next < (int)MORSE_WPM_MIN) next = (int)MORSE_WPM_MIN;
        else if (next > (int)MORSE_WPM_MAX) next = (int)MORSE_WPM_MAX;
        g.cfg.wpm = (uint8_t)next;
    }
    save_cfg();
    g.dirty = true;
}

/* ---- Editor helpers ---- */

static __attribute__((noinline)) bool edit_replace(char ch)
{
    if (g.pend && g.edit_cur > 0u) {
        g.edit[g.edit_cur - 1u] = ch;
        return true;
    }
    if (g.edit_len >= MSG_MAX)
        return false;
    for (unsigned i = g.edit_len; i > g.edit_cur; --i)
        g.edit[i] = g.edit[i - 1u];
    g.edit[g.edit_cur++] = ch;
    g.edit[++g.edit_len] = '\0';
    return true;
}

static __attribute__((noinline)) void draw_edit(void)
{
    const app_api_t *a = g.api;
    a->display_clear();
    ui_bold("EDIT MESSAGE", 0u);

    if (g.empty_warn)
        ui_bold("ENTER 1+ CHARS", 1u);
    else if (g.pend && g.pend_key < 10u)
        ui_bold(lights_str_at(k_keymap, g.pend_key), 1u);
    else
        ui_bold("HOLD 0-9 = DIGIT", 1u);

    unsigned win = g.edit_cur >= 18u ? (unsigned)g.edit_cur - 17u : 0u;
    a->print_normal(g.edit + win, 1u, 127u, 3u);

    unsigned cur_x = 1u + (unsigned)(g.edit_cur - win) * 7u;
    if (cur_x < 124u)
        a->print_tiny("^", (uint8_t)cur_x, 25u, false, true);

    ui_tiny("0-9 Type  UP/DN Move", 44u);
    ui_tiny("F Del    MENU Save", 50u);
    a->blit_full();
}

static void open_editor(void)
{
    unsigned n = 0u;
    while (n < MSG_MAX && g.cfg.custom[n]) {
        g.edit[n] = g.cfg.custom[n];
        ++n;
    }
    g.edit[n] = '\0';
    g.edit_len = (uint8_t)n;
    g.edit_cur = (uint8_t)n;
    g.editing = g.pend = g.hold_fired = g.empty_warn = false;
    g.dirty = true;
    g.screen = SCREEN_EDIT;
}

/* ---- Transmitter ---- */

static __attribute__((noinline)) void set_line4(const char *s)
{
    const app_api_t *a = g.api;
    if (a->fb) {
        volatile uint8_t *row = a->fb[4];
        for (unsigned x = 0u; x < 128u; ++x)
            row[x] = 0u;
    }
    ui_bold(s, 4u);
    a->blit_line(4u);
}

static __attribute__((noinline)) bool tx_wait(lights_session_t *ls, uint32_t due)
{
    const app_api_t *a = g.api;
    for (;;) {
        uint8_t k = a->get_key();
        if (k == APP_KEY_EXIT || k == APP_KEY_MENU) {
            g.prev_key = k;
            return false;
        }
        if (ls) {
            lights_set(ls, ls->current_on != 0u);
        } else if (a->backlight_update) {
            a->backlight_update();
        }
        uint32_t now = a->cycles_48mhz();
        if (app_cycles_reached(now, due))
            return true;
        uint32_t rem = due - now;
        a->delay_ms(ls ? (rem < (uint32_t)POLL_TX_MS * 48000u ? 1u : POLL_TX_MS) : LOOP_MS);
    }
}

static __attribute__((noinline)) void wait_release(void)
{
    const app_api_t *a = g.api;
    while (a->get_key() != APP_KEY_INVALID)
        a->delay_ms(LOOP_MS);
}

static __attribute__((noinline)) void run_transmit(void)
{
    const app_api_t *a = g.api;
    char msg[MSG_MAX + 1u];
    unsigned len = morse_sanitize(active_message(), msg, MSG_MAX);
    if (len == 0u) {
        g.screen = SCREEN_READY;
        g.dirty = true;
        return;
    }

    char wbuf[16];
    char *p = fmt_wpm(wbuf);
    if (g.cfg.repeat) {
        *p++ = ' ';
        const char *r = repeat_name(g.cfg.repeat);
        while (*r) *p++ = *r++;
        *p = '\0';
    }

    a->display_clear();
    ui_bold("SENDING MORSE", 0u);
    char ch18 = len > 18u ? msg[18] : '\0';
    msg[18] = '\0';
    ui_bold(msg, 1u);
    msg[18] = ch18;
    ui_bold(wbuf, 2u);
    ui_bold(lights_mode_name(g.cfg.light), 3u);
    a->blit_full();

    wait_release();
    g.prev_key = APP_KEY_INVALID;

    uint32_t unit = morse_unit_cycles(g.cfg.wpm);
    bool active = true;
    while (active) {
        lights_session_t ls;
        lights_begin(&ls, a, g.cfg.light);

        uint32_t due = 0u;
        bool anchored = false;
        for (unsigned i = 0u; i < len && active; ++i) {
            uint16_t code = morse_encode(msg[i]);
            if (code == 0u || code == 0xFFFFu)
                continue;

            wbuf[0] = msg[i];
            wbuf[1] = ' ';
            morse_format(msg[i], wbuf + 2u, sizeof wbuf - 2u);
            set_line4(wbuf);

            unsigned clen = (unsigned)(code >> 6);
            unsigned bits = (unsigned)(code & 0x3Fu);
            if (!anchored) {
                due = a->cycles_48mhz();
                anchored = true;
            }

            for (unsigned m = 0u; m < clen; ++m) {
                lights_set(&ls, true);
                due += ((bits >> m) & 1u) ? (3u * unit) : unit;
                if (!tx_wait(&ls, due)) {
                    active = false;
                    break;
                }
                lights_set(&ls, false);
                if (m + 1u < clen) {
                    due += unit;
                } else if (i + 1u < len) {
                    due += (msg[i + 1u] == ' ' ? 7u : 3u) * unit;
                } else {
                    break;
                }
                if (!tx_wait(&ls, due)) {
                    active = false;
                    break;
                }
            }
        }

        lights_end(&ls);
        if (!active || !g.cfg.repeat)
            break;

        /* Wait repeat delay in wrap-safe 1-second slices while backlight PWM runs normally. */
        uint16_t rem_s = k_repeat_sec[g.cfg.repeat];
        uint16_t mins = 0u;
        while (rem_s >= 60u) {
            rem_s = (uint16_t)(rem_s - 60u);
            ++mins;
        }
        while (rem_s > 0u || mins > 0u) {
            char *q = wbuf;
            *q++ = 'W'; *q++ = 'A'; *q++ = 'I'; *q++ = 'T'; *q++ = ' ';
            if (mins < 10u) *q++ = '0';
            q = a->append_u32(q, mins);
            *q++ = ':';
            if (rem_s < 10u) *q++ = '0';
            q = a->append_u32(q, rem_s);
            *q = '\0';
            set_line4(wbuf);

            uint32_t sec_due = a->cycles_48mhz() + 48000000u;
            if (!tx_wait(NULL, sec_due)) {
                active = false;
                break;
            }
            if (rem_s > 0u) {
                --rem_s;
            } else {
                --mins;
                rem_s = 59u;
            }
        }
    }

    if (g.prev_key == APP_KEY_EXIT || g.prev_key == APP_KEY_MENU) {
        a->backlight_on();
        wait_release();
        g.prev_key = APP_KEY_INVALID;
    }
    g.screen = SCREEN_READY;
    g.dirty = true;
}

/* ---- Entry ---- */

__attribute__((section(".text.entry"), used))
void app_main(const app_api_t *api)
{
    if (!api || api->abi_major != APP_ABI_MAJOR || api->api_level < 3u ||
        api->api_size < offsetof(app_api_t, append_u32) + sizeof(api->append_u32))
        return;

    g.api = api;
    g.screen = SCREEN_READY;
    g.item = ROW_START;
    g.prev_key = api->get_key();
    if (g.prev_key == APP_KEY_EXIT)
        return;
    g.dirty = true;
    load_cfg();

    bool running = true;
    while (running) {
        if (g.screen == SCREEN_TX) {
            run_transmit();
            continue;
        }

        if (g.dirty) {
            if (g.screen == SCREEN_READY)
                draw_ready();
            else
                draw_edit();
            g.dirty = false;
        }

        uint8_t key = api->get_key();
        if (api->backlight_update)
            api->backlight_update();

        if (g.screen == SCREEN_READY) {
            if (key != g.prev_key) {
                g.prev_key = key;
                g.held_ms = 0u;
                if (key == APP_KEY_EXIT) {
                    if (g.editing) {
                        g.editing = false;
                        g.dirty = true;
                    } else {
                        running = false;
                    }
                } else if (key == APP_KEY_STAR) {
                    open_editor();
                } else if (key == APP_KEY_MENU) {
                    if (g.item == ROW_START) {
                        g.editing = false;
                        g.screen = SCREEN_TX;
                    } else {
                        g.editing = !g.editing;
                        g.dirty = true;
                    }
                } else {
                    int dir = key_dir(key);
                    if (dir != 0) {
                        if (g.editing) {
                            adjust_item(dir);
                        } else {
                            g.item = step_wrap(g.item, dir, ROW_COUNT);
                            g.dirty = true;
                        }
                    }
                }
            } else if (g.editing && key != APP_KEY_INVALID) {
                g.held_ms = (uint16_t)(g.held_ms + LOOP_MS);
                if (g.held_ms >= REPEAT_DELAY_MS) {
                    g.held_ms = (uint16_t)(REPEAT_DELAY_MS - REPEAT_RATE_MS);
                    int dir = key_dir(key);
                    if (dir != 0)
                        adjust_item(dir);
                }
            }
        } else {
            if (g.pend && key != g.pend_key) {
                g.pend_ms = (uint16_t)(g.pend_ms + LOOP_MS);
                if (g.pend_ms >= EDIT_COMMIT_MS)
                    g.pend = false;
            }

            if (key != g.prev_key) {
                g.prev_key = key;
                g.held_ms = 0u;
                g.hold_fired = false;
                if (key == APP_KEY_EXIT) {
                    g.screen = SCREEN_READY;
                    g.dirty = true;
                } else if (key == APP_KEY_MENU) {
                    g.pend = false;
                    g.edit[g.edit_len] = '\0';
                    if (morse_sanitize(g.edit, g.cfg.custom, MSG_MAX) > 0u) {
                        g.cfg.preset = PRESET_CUSTOM;
                        g.item = ROW_START;
                        save_cfg();
                        g.screen = SCREEN_READY;
                    } else {
                        g.empty_warn = true;
                    }
                    g.dirty = true;
                } else if (key == APP_KEY_F) {
                    g.pend = false;
                    g.empty_warn = false;
                    if (g.edit_cur > 0u && g.edit_len > 0u) {
                        --g.edit_cur;
                        for (unsigned i = g.edit_cur; i + 1u < g.edit_len; ++i)
                            g.edit[i] = g.edit[i + 1u];
                        g.edit[--g.edit_len] = '\0';
                    }
                    g.dirty = true;
                } else if (key == APP_KEY_UP || key == APP_KEY_DOWN) {
                    g.pend = false;
                    if (key == APP_KEY_UP && g.edit_cur > 0u) --g.edit_cur;
                    else if (key == APP_KEY_DOWN && g.edit_cur < g.edit_len) ++g.edit_cur;
                    g.dirty = true;
                } else if (key <= APP_KEY_9) {
                    g.empty_warn = false;
                    const char *map = lights_str_at(k_keymap, key);
                    if (g.pend && g.pend_key == key) {
                        if (map[++g.pend_idx] == '\0')
                            g.pend_idx = 0u;
                    } else {
                        g.pend = false;
                        g.pend_key = key;
                        g.pend_idx = 0u;
                    }
                    g.pend = edit_replace(map[g.pend_idx]);
                    g.pend_ms = 0u;
                    g.dirty = true;
                }
            } else if (key <= APP_KEY_9 && !g.hold_fired) {
                g.held_ms = (uint16_t)(g.held_ms + LOOP_MS);
                if (g.held_ms >= EDIT_HOLD_MS) {
                    g.hold_fired = true;
                    if (edit_replace((char)('0' + key)))
                        g.pend = false;
                    g.dirty = true;
                }
            }
        }

        api->delay_ms(LOOP_MS);
    }

    api->led(false);
}
