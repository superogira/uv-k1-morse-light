#ifndef LIGHTS_H
#define LIGHTS_H

#include <stdbool.h>
#include <stdint.h>
#include "app_api.h"

enum lights_mode {
    LIGHT_SCREEN = 0,
    LIGHT_LED,
    LIGHT_TORCH,
    LIGHT_SCR_LED,
    LIGHT_SCR_TRCH,
    LIGHT_ALL,
    LIGHT_MODE_COUNT
};

typedef struct {
    const app_api_t *api;
    uint8_t mask;       /* bit 0: screen, bit 1: green LED, bit 2: torch PC13 */
    uint8_t current_on; /* 0=off, 1=on, 2=unset */
    bool active;
    bool has_bl;
    bool has_torch;
    bool saved_torch;
    bool saved_pwm;
} lights_session_t;

const char *lights_str_at(const char *packed, unsigned idx);
const char *lights_mode_name(unsigned mode);
void lights_begin(lights_session_t *ls, const app_api_t *api, unsigned mode);
void lights_set(lights_session_t *ls, bool on);
void lights_end(lights_session_t *ls);

#endif
