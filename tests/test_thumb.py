#!/usr/bin/env python3
"""Execute the real packaged ARM Thumb MorseLight.app binary on Cortex-M0+ (Unicorn)."""
import argparse
import struct
from collections import deque
from pathlib import Path
from unicorn import (
    Uc, UC_ARCH_ARM, UC_MODE_THUMB, UC_MODE_MCLASS,
    UC_HOOK_CODE, UC_HOOK_MEM_WRITE, UC_HOOK_MEM_READ,
)
from unicorn.arm_const import (
    UC_CPU_ARM_CORTEX_M0, UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2,
    UC_ARM_REG_R3, UC_ARM_REG_R12, UC_ARM_REG_LR, UC_ARM_REG_SP,
)

FB = 0x20005000
VMA, STACK, API, STUB, STOP = 0x20000280, 0x20004000, 0x08001000, 0x08000000, 0x08000800
SERVICES = (
    'display_clear', 'print_bold', 'print_normal', 'print_tiny',
    'blit_full', 'blit_line', 'get_key', 'delay_ms', 'led',
    'cfg_load', 'cfg_save', 'backlight_on', 'backlight_update',
    'nav_dir', 'cycles_48mhz', 'append_u32',
)

NONE, MENU, EXIT, UP, DOWN, STAR, F = 19, 10, 13, 11, 12, 14, 15

RCC_IOPENR   = 0x40021034
TIM7_CR1     = 0x40001400
DMA1_CH7_CCR = 0x40020080
GPIOC_ODR    = 0x50000814
GPIOC_BSRR   = 0x50000818
GPIOF_BSRR   = 0x50001418


def cstring(uc, addr):
    data = bytearray()
    for i in range(100):
        b = uc.mem_read(addr + i, 1)[0]
        if not b:
            return data.decode()
        data.append(b)
    raise AssertionError('unterminated string')


def run_thumb(build_dir, offsets):
    blob = (build_dir / 'MorseLight.app').read_bytes()
    assert blob[:4] == b'FAP1'
    code_size, code_crc = struct.unpack_from('<II', blob, 8)
    code = blob[64:64 + code_size]
    assert len(code) == code_size

    uc = Uc(UC_ARCH_ARM, UC_MODE_THUMB | UC_MODE_MCLASS)
    uc.ctl_set_cpu_model(UC_CPU_ARM_CORTEX_M0)
    uc.mem_map(0x20000000, 0x4000)
    uc.mem_write(VMA, code)
    uc.mem_map(STUB, 0x2000)

    table = bytearray(offsets[0])
    struct.pack_into('<BBH', table, 0, 1, 5, offsets[0])
    uc.mem_map(FB, 4096)
    struct.pack_into('<I', table, 4, FB)

    callbacks = {STUB + 4 * i: name for i, name in enumerate(SERVICES)}
    for (addr, _name), off in zip(callbacks.items(), offsets[1:17]):
        uc.mem_write(addr, b'\x70\x47')
        struct.pack_into('<I', table, off, addr | 1)

    for off, text in zip(offsets[17:19], ('Fusion', 'F4HWN v8.0.0')):
        at = API + 0x400 + 0x40 * offsets[17:19].index(off)
        uc.mem_write(at, text.encode() + b'\0')
        struct.pack_into('<I', table, off, at)

    uc.mem_write(API, bytes(table))
    uc.mem_write(STOP, b'\x70\x47')
    uc.reg_write(UC_ARM_REG_R0, API)
    uc.reg_write(UC_ARM_REG_SP, STACK)
    uc.reg_write(UC_ARM_REG_LR, STOP | 1)

    regs = {
        RCC_IOPENR: (1 << 2) | (1 << 5),
        TIM7_CR1: 1,
        DMA1_CH7_CCR: 1,
        GPIOC_ODR: 0,
        GPIOC_BSRR: 0,
        GPIOF_BSRR: 0,
    }
    pages = {a & ~4095 for a in regs}
    for page in pages:
        uc.mem_map(page, 4096)

    # Start 1.0 s before 32-bit wrap so SOS crosses 0xFFFFFFFF -> 0 mid-message!
    now = 0xFFFFFFFF - 48_000_000
    saw_wrap = False
    prev_cyc = None
    low_sp = STACK
    returned = False
    led_on = False
    screen_on = True
    saved_cfg = bytearray([0xFF] * 64)
    saved_len = 0
    events = []
    titles = []
    all_bold = []
    normal_texts = []
    pwm_stopped = False
    pwm_restored = False

    # Script:
    # 1. Default launch: ROW_START focused -> MENU sends SOS at 12 WPM in SCR+LED.
    # 2. Navigate to Speed (DOWN x3), MENU edit, DOWN (13 WPM), MENU done.
    # 3. Navigate to Repeat (DOWN), MENU edit, DOWN x2 (2s -> 1m), MENU done.
    # 4. Press STAR -> Edit Custom -> clear 5 chars ("CQ CQ") with F x5 -> tap 8 ('T') -> MENU save.
    # 5. MENU sends Custom "T" (single 3u dash at 13 WPM = 276 ms), then enters WAIT 01:00!
    # 6. EXIT aborts WAIT 01:00, EXIT quits cleanly!
    script = deque([
        (NONE, 0),              # initial get_key()
        (MENU, 0), (NONE, 0),   # TX SOS (12 WPM = 100 ms/unit)
        (DOWN, 9), (NONE, 0),   # ROW_MSG (after 9 SOS pulses)
        (DOWN, 0), (NONE, 0),   # ROW_LIGHT
        (DOWN, 0), (NONE, 0),   # ROW_SPEED
        (MENU, 0), (NONE, 0),   # edit speed (12 -> 13)
        (DOWN, 0), (NONE, 0),
        (MENU, 0), (NONE, 0),   # done editing speed
        (DOWN, 0), (NONE, 0),   # ROW_REPEAT
        (MENU, 0), (NONE, 0),   # edit repeat (ONCE -> 2s -> 1m)
        (DOWN, 0), (NONE, 0),
        (DOWN, 0), (NONE, 0),
        (MENU, 0), (NONE, 0),   # done editing repeat
        (STAR, 0), (NONE, 0),   # open editor ("CQ CQ", cur=5)
        (F, 0), (NONE, 0),      # del Q
        (F, 0), (NONE, 0),      # del ' '
        (F, 0), (NONE, 0),      # del C
        (F, 0), (NONE, 0),      # del Q
        (F, 0), (NONE, 0),      # del C -> empty
        (8, 0), (NONE, 0),      # 'T'
        (MENU, 0), (NONE, 0),   # save "T", preset=CUSTOM, focus ROW_START
        (MENU, 0), (NONE, 0),   # TX "T" (13 WPM -> 276 ms dash) -> enters WAIT 01:00
        (EXIT, 10), (NONE, 0),  # abort during WAIT 01:00 -> READY
        (EXIT, 0),              # quit app cleanly!
    ])

    def on_mem_write(machine, _access, address, size, value, _data):
        nonlocal screen_on, pwm_stopped
        if FB <= address and address + size <= FB + 896:
            return
        if 0x20000000 <= address < STACK:
            return
        assert address in regs, f'forbidden MMIO write {address:#x}'
        if address == TIM7_CR1:
            if value == 0 and regs[TIM7_CR1] == 1:
                pwm_stopped = True
            if value == 1 and regs[TIM7_CR1] == 0:
                nonlocal pwm_restored
                pwm_restored = True
        elif address == GPIOF_BSRR:
            if value & (1 << 8):
                screen_on = True
            elif value & (1 << 24):
                screen_on = False
            events.append((now, 'screen', screen_on))
        elif address == GPIOC_BSRR:
            if value & (1 << 13):
                regs[GPIOC_ODR] |= (1 << 13)
            elif value & (1 << 29):
                regs[GPIOC_ODR] &= ~(1 << 13)
        regs[address] = value

    def on_mem_read(machine, _access, address, _size, _value, _data):
        assert address in regs, f'forbidden MMIO read {address:#x}'
        machine.mem_write(address, struct.pack('<I', regs[address]))

    def on_code(machine, address, _size, _data):
        nonlocal now, saw_wrap, prev_cyc, low_sp, returned, led_on, saved_len
        sp = machine.reg_read(UC_ARM_REG_SP)
        assert sp >= STACK - 1280, f'stack exceeded 1280 B: {STACK - sp}'
        low_sp = min(low_sp, sp)
        if address == STOP:
            returned = True
            machine.emu_stop()
            return
        name = callbacks[address]
        a, b, c, d = [machine.reg_read(r) for r in (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3)]
        ret = 0
        if name == 'display_clear':
            machine.mem_write(FB, bytes(896))
        elif name == 'print_bold':
            text = cstring(machine, a)
            all_bold.append(text)
            if b == 0 and d == 0:
                titles.append(text)
        elif name == 'print_normal':
            normal_texts.append(cstring(machine, a))
        elif name in ('print_tiny', 'blit_full', 'blit_line', 'backlight_on', 'backlight_update'):
            pass
        elif name == 'get_key':
            if script:
                ons = sum(1 for e in events if e[1] == 'led' and e[2])
                if ons < script[0][1] or (script[0][1] > 0 and led_on):
                    ret = NONE
                else:
                    ret = script.popleft()[0]
            else:
                raise AssertionError('unexpected extra get_key() call')
        elif name == 'delay_ms':
            now += a * 48000
        elif name == 'led':
            led_on = bool(a)
            events.append((now, 'led', led_on))
        elif name == 'cfg_load':
            machine.mem_write(a, bytes(saved_cfg[:b]))
        elif name == 'cfg_save':
            saved_cfg[:b] = machine.mem_read(a, b)
            saved_len = b
        elif name == 'nav_dir':
            ret = 1 if a == DOWN else (-1 if a == UP else 0)
        elif name == 'cycles_48mhz':
            ret = now & 0xFFFFFFFF
            if prev_cyc is not None and ret < prev_cyc:
                saw_wrap = True
            prev_cyc = ret
            now += 500
        elif name == 'append_u32':
            s = str(b).encode()
            machine.mem_write(a, s)
            ret = a + len(s)
        else:
            raise AssertionError(name)

        machine.reg_write(UC_ARM_REG_R0, ret & 0xFFFFFFFF)
        for reg in (UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3, UC_ARM_REG_R12):
            machine.reg_write(reg, 0xA5A5A5A5)

    uc.hook_add(UC_HOOK_CODE, on_code, begin=STUB, end=STOP)
    uc.hook_add(UC_HOOK_MEM_WRITE, on_mem_write, begin=0x20000000, end=STACK - 1)
    uc.hook_add(UC_HOOK_MEM_WRITE, on_mem_write, begin=FB, end=FB + 895)
    uc.hook_add(UC_HOOK_MEM_WRITE, on_mem_write, begin=0x40000000, end=0x50001000)
    uc.hook_add(UC_HOOK_MEM_READ, on_mem_read, begin=0x40000000, end=0x50001000)

    uc.emu_start(VMA | 1, 0, count=50_000_000)

    assert returned and not script
    assert not led_on and screen_on
    assert pwm_stopped and pwm_restored
    assert saw_wrap
    assert saved_len > 0
    assert 'MORSE LIGHT' in titles and 'SENDING MORSE' in titles and 'EDIT MESSAGE' in titles
    assert all(s in all_bold for s in ('ONCE', '2s', '1m', 'WAIT 01:00', '13 WPM 1m')), all_bold
    assert normal_texts and normal_texts[-1] == 'T'

    # Verify exact LED ON pulses for SOS (9 pulses at 100/300 ms) + Custom "T" (3u dash at 13 WPM = 276 ms)
    led_on_ms = []
    want_ms = [100, 100, 100, 300, 300, 300, 100, 100, 100, 276]
    pulse_start = None
    for ts, kind, state in events:
        if kind != 'led':
            continue
        if state and pulse_start is None:
            pulse_start = ts
        elif not state and pulse_start is not None:
            dt = ts - pulse_start
            idx = len(led_on_ms)
            assert idx < len(want_ms), led_on_ms
            assert abs(dt - want_ms[idx] * 48000) <= 96000, (idx, dt, want_ms[idx] * 48000)
            led_on_ms.append(dt / 48000)
            pulse_start = None
    assert len(led_on_ms) == len(want_ms) and pulse_start is None, (led_on_ms, pulse_start)
    print(f'MorseLight exact Thumb passed: SOS (12 WPM) + Custom "T" (13 WPM, 276 ms dash) across 32-bit wrap, '
          f'PWM stop/restore verified, observed stack={STACK - low_sp} B, code={code_size} B')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('build', type=Path)
    args = parser.parse_args()
    raw = (args.build / 'abi.bin').read_bytes()
    run_thumb(args.build, struct.unpack('<' + 'H' * (len(raw) // 2), raw))
