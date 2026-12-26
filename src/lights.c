#include "lights.h"

/* PY32F071 hardware registers (verified against pinned Fusion v8.0.0):
 *   driver/backlight.c owns TIM7 + DMA1_Channel7 driving PF8 (screen backlight).
 *   driver/gpio.h defines GPIO_PIN_BACKLIGHT = PF8 and GPIO_PIN_FLASHLIGHT = PC13.
 *   Official apps scan406/epirb406 drive PC13 via GPIOC directly. */
#define GPIOC_BASE       0x50000800u
#define GPIOF_BASE       0x50001400u
#define GPIO_ODR_OFF     0x14u
#define GPIO_BSRR_OFF    0x18u
#define RCC_IOPENR       0x40021034u
#define RCC_GPIOCEN      (1u << 2)
#define RCC_GPIOFEN      (1u << 5)
#define TIM7_CR1         0x40001400u
#define TIM_CR1_CEN      (1u << 0)
#define DMA1_CH7_CCR     0x40020080u
#define DMA_CCR_EN       (1u << 0)
#define TORCH_BIT        (1u << 13)
#define BL_BIT           (1u << 8)

#ifndef HOST_TEST
static __attribute__((noinline)) uint32_t reg_rd(uint32_t addr)
{
    return *(volatile uint32_t *)(uintptr_t)addr;
}

static __attribute__((noinline)) void reg_wr(uint32_t addr, uint32_t value)
{
    *(volatile uint32_t *)(uintptr_t)addr = value;
}
#else
extern uint32_t lights_host_read32(uint32_t addr);
extern void lights_host_write32(uint32_t addr, uint32_t value);
#define reg_rd  lights_host_read32
#define reg_wr  lights_host_write32
#endif

static __attribute__((noinline)) void gpio_bsrr(uint32_t base, bool on, uint32_t bit)
{
    reg_wr(base + GPIO_BSRR_OFF, on ? bit : (bit << 16));
}

const char *lights_str_at(const char *packed, unsigned idx)
{
    while (idx > 0u && *packed) {
        while (*packed)
            ++packed;
        ++packed;
        --idx;
    }
    return packed;
}

const char *lights_mode_name(unsigned mode)
{
    static const char k_names[] = "SCREEN\0LED\0TORCH\0SCR+LED\0SCR+TRCH\0ALL\0";
    return lights_str_at(k_names, mode < LIGHT_MODE_COUNT ? mode : LIGHT_SCR_LED);
}

void lights_begin(lights_session_t *ls, const app_api_t *api, unsigned mode)
{
    static const uint8_t k_masks[LIGHT_MODE_COUNT] = {
        0x1u, 0x2u, 0x4u, 0x3u, 0x5u, 0x7u
    };
    ls->api = api;
    ls->mask = k_masks[mode < LIGHT_MODE_COUNT ? mode : LIGHT_SCR_LED];
    ls->active = true;
    ls->has_bl = false;
    ls->has_torch = false;
    ls->saved_torch = false;
    ls->saved_pwm = false;
    ls->current_on = 2u;

    uint32_t iopenr = reg_rd(RCC_IOPENR);
    if ((ls->mask & 0x4u) && (iopenr & RCC_GPIOCEN)) {
        ls->saved_torch = (reg_rd(GPIOC_BASE + GPIO_ODR_OFF) & TORCH_BIT) != 0u;
        ls->has_torch = true;
    }
    if ((ls->mask & 0x1u) && (iopenr & RCC_GPIOFEN)) {
        ls->saved_pwm = ((reg_rd(TIM7_CR1) & TIM_CR1_CEN) != 0u) &&
                        ((reg_rd(DMA1_CH7_CCR) & DMA_CCR_EN) != 0u);
        ls->has_bl = true;
        reg_wr(TIM7_CR1, 0u);
        reg_wr(DMA1_CH7_CCR, 0u);
    }
    lights_set(ls, false);
}

void lights_set(lights_session_t *ls, bool on)
{
    if (!ls || !ls->active)
        return;
    uint8_t next = on ? 1u : 0u;
    bool changed = ls->current_on != next;
    ls->current_on = next;
    if (changed && (ls->mask & 0x2u) && ls->api && ls->api->led)
        ls->api->led(on);
    if (ls->has_torch)
        gpio_bsrr(GPIOC_BASE, on, TORCH_BIT);
    if (ls->has_bl)
        gpio_bsrr(GPIOF_BASE, on, BL_BIT);
}

void lights_end(lights_session_t *ls)
{
    if (!ls || !ls->active)
        return;
    if ((ls->mask & 0x2u) && ls->api && ls->api->led)
        ls->api->led(false);
    if (ls->has_torch)
        gpio_bsrr(GPIOC_BASE, ls->saved_torch, TORCH_BIT);
    if (ls->has_bl) {
        gpio_bsrr(GPIOF_BASE, true, BL_BIT);
        if (ls->api && ls->api->backlight_on)
            ls->api->backlight_on();
        if (ls->saved_pwm) {
            reg_wr(DMA1_CH7_CCR, DMA_CCR_EN);
            reg_wr(TIM7_CR1, TIM_CR1_CEN);
        }
    }
    ls->active = false;
}
