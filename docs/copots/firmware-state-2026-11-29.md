# CoPots firmware: state after 3edf0b0 / 2d5cc38 (2026-11-29)

## What the cube ships

- **Mascot bitmaps at every size the panels ask for**: 64, 96, 144 and 192 px, three
  frames each (Idle, Blink, Talk) — 12 bitmaps in `core/src/mascot_data.cpp`.
  `mascot::pick(max, frame)` answers the largest set that fits, so a panel never gets a
  stretched bitmap and never gets a blank hero:
  | panel | drawn |
  |---|---|
  | 320x240 (cube) | 144 |
  | 240x240 / 240x320 / 466x466 round | 192 |
  | 240x135 narrow band | 64 |
  | 128x128 | 64 |
- **Keys**: a quick UP opens the menu (agent grid, or Settings on the dash); holding UP
  brings the last reply back on the Ready screen; DOWN pages a long reply; on a turn a
  short CANCEL sends nothing and a hold stops it; a recording held for a missing link is
  dropped by a press instead of leaking into a later turn.
- **Language**: English and Russian only. `kLangCount = 2`, `kLangs = {en, ru}`; the
  Spanish tables and every `es` test case are gone. `language` accepts `en`, `ru`, `auto`.
- **Agent menu**: the roster comes from the app (`profiles` frame), the grid draws the
  current profile with a `Tone::Waiting` ring, and the cursor is drawn on button boards
  only — a touch board selects by tap, so a cursor there would hide the active agent.

## Numbers

- Tests: **788 cases, 0 failed** (`build/host/hg_core_tests`).
- Firmware (`pio run -e xiaozhi-cube-154`): Flash **73.9 %** (1 502 047 / 2 031 616),
  app image 1 467 KB in the 1 984 KB `ota_0` slot, **26 % free**.
  Adding the 64 and 192 px sets cost ~15 KB against the earlier 73.2 % build.
- RAM: 22.3 % (73 008 / 327 680).

## Flashing

`cd sdk/firmware/esp32 && pio run -e xiaozhi-cube-154 -t upload` with the cube on USB.
The build artifacts are `.pio/build/xiaozhi-cube-154/{bootloader,partitions,firmware}.bin`
if a manual `esptool` write is needed. OTA slot is `ota_0`; the app image must stay under
1 984 KB, which leaves ~500 KB of headroom for future sprite sets.
