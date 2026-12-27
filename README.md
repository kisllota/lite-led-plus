<div align="center">

# Lite-LED+

**Native Ultrahand Overlay & 500 Hz Software PWM Sysmodule for Nintendo Switch Lite HOME LED**

[![Version](https://img.shields.io/badge/version-2.0.0-00FFDD?style=for-the-badge)](https://github.com/kisllota/lite-led-plus/releases/latest)
[![Platform](https://img.shields.io/badge/Switch_Lite-Hoag-E60012?style=for-the-badge&logo=nintendoswitch&logoColor=white)](https://github.com/kisllota/lite-led-plus)
[![Ultrahand](https://img.shields.io/badge/libultrahand-Native-00B4D8?style=for-the-badge)](https://github.com/ppkantorski/Ultrahand-Overlay)
[![License](https://img.shields.io/github/license/kisllota/lite-led-plus?style=for-the-badge)](LICENSE)

<img src="led.jpeg" alt="Switch Lite HOME LED" width="460"/>

</div>

---

## Overview

**Lite-LED+** unlocks full control over the hidden blue HOME button LED on **Nintendo Switch Lite (Hoag)** using direct GPIO pin access (`0x35000065`) and a flicker-free **500 Hz Delta-Sigma PWM engine** with perceptual gamma correction.

Built natively on **`libultrahand`**, the overlay matches your active Ultrahand theme and gives you a live oscilloscope preview, real-time brightness/speed tuning, system event triggers, and per-game profiles.

---

## Features

### Lighting Engine & Effects
* **500 Hz Delta-Sigma PWM + Gamma LUT** — smooth transitions without low-brightness stepping or flicker.
* **7 Profile Modes:**

| Mode | Behavior |
| :--- | :--- |
| **Smart** | Event-driven automatic profile (adaptive charging, HOME pulse, screenshot flash, wake greeting, low battery, thermal guard). |
| **Solid** | Constant output at chosen brightness (`5%–100%`). |
| **Breathe** | Smooth raised-cosine breathing wave. |
| **Heartbeat** | Realistic double-beat cardiology pulse. |
| **Glitch** | Cyber neon glow with subtle random flickers and sparks. |
| **Comet** | Sharp flash followed by a smooth cubic decay tail. |
| **Off** | Completely disables LED output. |

### Smart Triggers & Automation
* **Adaptive Charging** — breathing speed scales with battery level (faster when low, slower near full, soft solid glow at 100%).
* **Screenshot Shutter Flash** — crisp flash every time you press Capture.
* **HOME Button Pulse & Wake Greeting** — tactile feedback on HOME press and double pulse on wake.
* **Low Battery Heartbeat** — gentle pulse at `≤15%`, faster urgent pulse at `≤5%`.
* **Thermal Guard** — triple-strobe overheat alert when SoC temperature exceeds your threshold (`50°C–75°C`).
* **Adaptive Backlight & Quiet Hours** — scales LED brightness to screen backlight and dims/mutes automatically at night.
* **Per-Game Profiles** — mute ambient LED inside games or assign custom effects per Title ID.

### Native Ultrahand Interface
* **Live Oscilloscope & Virtual LED** — real-time waveform preview synchronized with your effect, brightness, and speed.
* **Live Telemetry** — battery percentage, charging status, and SoC temperature (`ts` / `TMP451` fallback).
* **Instant Hardware Test (`X`)** — test any trigger directly on the physical HOME LED from the **Smart Triggers** submenu.
* **Auto Localization** — automatically switches between **English** and **Russian** based on console language.

---

## Installation

1. Download **`lite-led-plus-v2.0.0.zip`** from the [Releases](https://github.com/kisllota/lite-led-plus/releases/latest) page.
2. Extract the archive to the root of your Switch SD card:
   ```text
   sdmc:/
   ├── atmosphere/contents/0100000000000895/
   │   ├── exefs.nsp
   │   ├── toolbox.json
   │   └── flags/boot2.flag
   └── switch/.overlays/
       └── lite-led-plus.ovl
   ```
3. **Reboot** your Nintendo Switch Lite so Atmosphere loads the sysmodule.
4. Open **Ultrahand Menu** and launch **Lite-LED+**.

> **Upgrading from v1.x:** Replace both `exefs.nsp` and `lite-led-plus.ovl`, then reboot. Legacy `sdmc:/config/lite-led/type` configs are automatically migrated to `config.ini`.

---

## Controls

* **`◀` / `▶` or `A`** — cycle modes, adjust brightness (`5%` steps), speed (`0.25x` steps), thermal threshold, and quiet hours.
* **`X` (in Smart Triggers)** — immediately preview the selected trigger on the physical LED.
* **`B`** — go back / exit overlay.

---

## Configuration Files

Settings are stored on the SD card and hot-reloaded by the sysmodule:
* `sdmc:/config/lite-led/config.ini` — main profile, triggers, brightness, speed, and quiet hours.
* `sdmc:/config/lite-led/games.ini` — per-game overrides (`TITLE_ID=MODE`).
* `sdmc:/config/lite-led/daemon.log` — boot diagnostics log.

---

## Hardware Notes (Deep Sleep SC7)

Unlike Joy-Con controllers, the Switch Lite HOME LED is wired directly to a Tegra SoC GPIO pin without a standalone LED microcontroller. During true hardware deep sleep (**SC7**), CPU cores are powered down, so software PWM pauses automatically and cleanly re-initializes GPIO upon wake. Charging animations remain active while the screen is on or turned off via software backlight overlays.

---

## Building from Source

Requires [devkitPro](https://devkitpro.org/) (`devkitA64`, `libnx`) and [`libultrahand`](https://github.com/ppkantorski/libultrahand):

```bash
git clone --depth 1 [https://github.com/ppkantorski/libultrahand.git](https://github.com/ppkantorski/libultrahand.git) overlay/libs/libultrahand
make -C sysmodule
make -C overlay
```

CI builds are also automated via GitHub Actions on every push to `main`.

---

## License

Released under the [MIT License](LICENSE).
