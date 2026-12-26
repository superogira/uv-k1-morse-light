#include <stddef.h>
#include "app_api.h"

#define OFF(field) (uint16_t)offsetof(app_api_t, field)

__attribute__((section(".abi_offsets"), used))
const uint16_t abi_offsets[] = {
    (uint16_t)sizeof(app_api_t),
    OFF(display_clear),
    OFF(print_bold),
    OFF(print_normal),
    OFF(print_tiny),
    OFF(blit_full),
    OFF(blit_line),
    OFF(get_key),
    OFF(delay_ms),
    OFF(led),
    OFF(cfg_load),
    OFF(cfg_save),
    OFF(backlight_on),
    OFF(backlight_update),
    OFF(nav_dir),
    OFF(cycles_48mhz),
    OFF(append_u32),
    OFF(sys_edition),
    OFF(sys_version),
};
