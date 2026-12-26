# Morse Light (`MorseLight.app`) for F4HWN Fusion v8

Optical Morse code transmitter overlay app for the **Quansheng UV-K1** running **F4HWN Fusion v8.0.0** (Overlay ABI 1, API level >= 3, `required_caps = 0`).

Transmit Morse code visually using the radio's **screen backlight**, **green status LED**, and/or **top flashlight (torch) LED** — individually or combined — with built-in presets, custom multi-tap text entry, adjustable speed (**5–30 WPM**), and **ONCE / LOOP** transmission modes.

> **Safety & RF note:** Morse Light is an optical signaling app only. It does **not** key the transmitter or emit RF energy.

## Features

- **Selectable light outputs** (6 modes):
  - `SCREEN` — LCD backlight (`PF8`, temporarily pauses `TIM7` / `DMA1_Channel7` PWM while transmitting and restores it cleanly on stop/exit)
  - `LED` — green RX/TX status LED (`api->led`)
  - `TORCH` — top flashlight LED (`PC13`)
  - `SCR+LED` *(default)* — screen backlight + green status LED
  - `SCR+TRCH` — screen backlight + top flashlight
  - `ALL` — screen backlight + green status LED + top flashlight
- **Built-in presets + custom message**:
  - Presets: `SOS` *(default)*, `HELP`, `CQ`, `TEST`, `OK`, `73`, `CUSTOM`
  - Custom message up to **24 characters** (`A–Z`, `0–9`, space, and `. , ? / -`)
- **Adjustable speed**: **5–30 WPM** in 1 WPM steps (default **12 WPM** = 100 ms per dit; hold `UP`/`DOWN` for auto-repeat)
- **Repeat & delay interval**: `ONCE` (single shot), `2s` (continuous loop), `1m`, `2m`, `3m`, `5m`, or `10m` (repeats every 1, 2, 3, 5, or 10 minutes with a live `WAIT MM:SS` countdown on screen while normal backlight PWM runs between transmissions)
- **Standard ITU-R M.1677-1 (PARIS) timing**: 1u dit, 3u dah, 1u intra-character gap, 3u inter-character gap, 7u inter-word gap, anchored to wrap-safe 48 MHz `cycles_48mhz()` deadlines
- **Persistent settings**: saves selected message, custom text, light mode, speed (WPM), and repeat interval via Fusion v8 `cfg_load` / `cfg_save`
- **Community Apps compatible**: `required_caps = 0` (does not require `flashrw`), compact `.app` file under 4 KiB (`4,084 B` total: 64 B FAP1 header + 4,020 B code; 2 app-pool pages = 8 KiB installed)

## Controls

### Main Screen (`MORSE LIGHT`)

| Key | Action |
|---|---|
| `UP` / `DOWN` | Move selection cursor (`>`) across `Msg`, `Light`, `Speed`, `Repeat`, `Start TX` |
| `MENU` | Enter/exit value edit mode (`*`) on a setting row; **start transmitting** on `Start TX` |
| `UP` / `DOWN` *(while editing `*`)* | Adjust value (tap for 1 step, hold for auto-repeat on `Speed`) |
| `*` (STAR) | Open the custom message editor directly |
| `EXIT` | Exit edit mode, or exit back to Fusion v8 |

### Custom Message Editor (`EDIT MESSAGE`)

Multi-tap entry matching Fusion v8's `cwmemedit` layout:

| Key | Characters (multi-tap) | Hold (>= 500 ms) |
|---|---|---|
| `1` | `.` `,` `?` `/` `-` | `1` |
| `2`–`9` | `A–Z` (standard phone groups, e.g. `2`=ABC, `8`=TUV) | `2`–`9` |
| `0` | Space | `0` |
| `UP` / `DOWN` | Move cursor left / right | — |
| `F` | Delete character before cursor | — |
| `MENU` | Sanitize, save custom message, select `CUSTOM`, focus `Start TX` | — |
| `EXIT` | Cancel edits and return to main screen | — |

### While Transmitting (`SENDING MORSE`)

- Displays the active message, speed (`WPM`) and repeat interval (e.g. `12 WPM 5m`), active light mode, and the current character with its Morse pattern (`S ...`, `O ---`, etc.).
- Between repeat cycles (`2s`, `1m`, `2m`, `3m`, `5m`, `10m`), lights and backlight PWM are restored and line 4 displays a live `WAIT MM:SS` countdown until the next transmission.
- Press **`EXIT`** or **`MENU`** at any time (during transmission or during a `WAIT MM:SS` countdown) to stop immediately; all light outputs and backlight PWM are restored before returning to the main screen. Press `EXIT` again on the main screen to leave the app.

## Installing on UV-K1

1. Copy `MorseLight.app` (from `dist/0.1.1/` or `build/`) into your Fusion v8 overlay apps folder / UV Studio loader.
2. Load **Morse Light** from the Fusion v8 Apps menu on your Quansheng UV-K1.
3. Requires **F4HWN Fusion v8.0.0** (Overlay ABI 1, API level >= 3) with flashlight support enabled (`ENABLE_FLASHLIGHT`).

## Building & Testing

Requires `arm-none-eabi-gcc`, `arm-none-eabi-objcopy`, `arm-none-eabi-nm`, `arm-none-eabi-size`, host `cc`, and Python 3 (plus `unicorn` for `make test-thumb`).

```bash
make              # Build build/MorseLight.app
make test         # Build ARM binary, run native C tests, validate FAP1 package & symbols
make test-thumb   # Run packaged ARM Thumb binary on Cortex-M0+ (Unicorn)
make dist         # Package dist/0.1.1/ (MorseLight.app, MorseLight-install.zip, README.md, SHA256SUMS)
make clean        # Remove build artifacts
```

## Verification Status & Hardware Notes

- **Verified automatically (host & emulated Cortex-M0+)**:
  - ITU-R M.1677-1 Morse encoding/decoding for `A–Z`, `0–9`, space, and `. , ? / -`
  - Exact pulse/gap durations (`SOS`, `OK`, `E T` word gap) across 5–30 WPM, repeat intervals (`ONCE`, `2s`, `1m`–`10m` with `WAIT MM:SS` countdown), and 32-bit `cycles_48mhz()` wrap-around
  - Register-level `TIM7` / `DMA1_Channel7` PWM pause & restore, `RCC_IOPENR` gating, `PF8` / `PC13` / `api->led` state restoration on normal finish and mid-TX abort
  - Multi-tap editor (multi-tap, >= 500 ms digit hold, cursor movement, backspace, cancel/save) and `cfg_load` / `cfg_save` persistence
  - FAP1 v2 header, CRC32, zero unresolved symbols (`nm -u`), zero `libgcc` division helpers, `caps = 0x0`, total `.app` size <= 4,096 B (`4,084 B` total / `4,020 B` code), and exact ARM Thumb execution on Unicorn (observed stack 184 B)
- **Requires physical UV-K1 confirmation**:
  - Automated and Unicorn tests verify the logic and register writes, not physical optics. Visual brightness of the `PF8` backlight without PWM (full-on vs dimmed firmware setting), top torch (`PC13`) visibility, green LED (`api->led`) contrast, and real-world timing feel on a physical Quansheng UV-K1 should be confirmed on hardware.

## Third-Party Notice & License

- Application source code is licensed under the **Apache License 2.0** (see `LICENSE`).
- `sdk/` contains pinned F4HWN Fusion v8.0.0 overlay SDK files (commit `11dae87efcb748a23c468ea14e0f73c09c5c9395`); see `sdk/UPSTREAM.md`, `sdk/LICENSE`, and `sdk/NOTICE`.
