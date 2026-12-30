# GCVideo battery display for a Wii portable

Custom build of ikorb's GCVideo-DVI (v3.1) for a homemade Shuriken v3 style HDMI board
in a Wii portable. It shows battery level on screen in any game, with no Wii software.
A microcontroller measures the battery and sends the level to the FPGA over GCVideo's
IR remote input.

This file goes in the root of the gcvideo repo. Upstream base commit: `bd32ad0`.

## Status

| Part | State |
|---|---|
| Battery text (`BAT 74%` / `CHG 74%`) | **Works on real hardware** (tested with an Uno sending a fixed value) |
| Blink at 10% or less | **Works on real hardware** |
| Text clears about 10 s after the sender stops | **Works on real hardware** |
| Low battery beep (two at 10%, three at 5%) | **Works on real hardware** (user heard the beeps, tested with values from 0 to 100) |
| Settings kept across power cycles | **Works on real hardware** |
| `BATTERY_POPUP`, `BATTERY_NOBEEP` build options | Compile only |
| Real battery measurement (divider or MAX17048) | Not tested on hardware |
| BQ24292I over I2C | Not written |

## Hardware

- FPGA: XC3S200A-4VQ100, 3.3 V I/O. **Inputs are not 5 V tolerant** (4.6 V absolute max). It has no ADC.
- Build target: `shuriken-v3-wii`. IR receiver input: **P71**.
- SPI flash: M25P40 (512 KB, 256-byte pages).
- Sender: ATmega32U4 planned. An Uno was used for testing only.
- Charger planned: BQ24292I, single Li-ion cell (1S).
- Speakers: fed from the FPGA's HDMI audio, so the beep is audible. No separate buzzer needed.

### Wiring
- Sender pin 9 -> P71, plus common ground. The sketch only pulls low or floats, so a 5 V AVR is safe.
  **Never add a pull-up to 5 V, and never drive this pin high.**
- Battery -> 100k/100k divider -> A0, with 100 nF from A0 to ground.
- BQ24292I STAT -> pin 7, with a 10k pull-up to the AVR supply (low = charging).

## Message format

Standard NEC timing, 32 bits, MSB first, sent about once a second:

    0xB7  0x48  STATUS  ~STATUS

STATUS bit 7 = charging, bits 6-0 = percent (0-100). Frames with a bad complement are ignored.
A frame sent while GCVideo is starting up can be lost. That is normal; the next one gets through.

## Code map

- `Firmware/battery.c`, `battery.h`: receive, draw, blink, popup and beep logic.
- `Firmware/irrx.c`: `emit_data()` passes battery frames to `battery_receive_irq()`, main build only.
- `Firmware/screen_idle.c`: calls `battery_update()`. `battery_invalidate()` must follow any
  `osd_clrscr()` there. `battery_quiet()` stops a beep when the menu opens.
- `HDL/gcvideo_dvi/src/audio_spdif.vhd`: beep generator. It *replaces* the game audio with a
  1.5 kHz square wave to save logic.
- IR key config screen: removed from the main firmware to save memory (the flasher still has it).
  The board's IR button no longer opens anything there. The IR remote code and the saved settings
  format are unchanged.
- `VIDEOIF->audio_volume`: bits 7-0 = volume, bit 8 = beep enable.
- The sender sketch is `battery_sender.ino`.

All decisions about what to show are made on the FPGA side. The sender always sends.

### Thresholds (`battery.c`)
Blink <= 10%, popup <= 20%, two beeps <= 10%, three beeps <= 5%, warnings re-arm at >= 15% or
while charging. GCVideo's Mute also silences the beep.

### Options (add to the make command, e.g. `FWFLAGS=BATTERY_POPUP`)
- `BATTERY_POPUP`: show only when low, when charging starts or stops, or while Z + D-pad Up is held.
- `BATTERY_NOBEEP`: no beeps. The beep hardware stays in the FPGA.

## Patches

The source in git is the current version. **Do not apply the patches to it.**
`gcvideo-battery.patch` and `wii-battery-handoff/gcvideo-battery-beep.patch` are the original
versions, kept for history. They overflow the CPU's memory (see Resource limits) and no longer
match the code.

## Building

The build runs in AMD's ISE 14.7 VM (VirtualBox, old Linux, user `ise`), repo at
`~/Documents/gcvideo`.

    cd ~/Documents/gcvideo/HDL/gcvideo_dvi
    rm -f build/main-shuriken-v3-wii/gcvideo-sw-wii-dvi.mif
    make TARGET=shuriken-v3-wii

Output: `build/gcvideo-dvi-shuriken-v3-wii-3.1-spirom-complete.bin`

The repo is mounted over SSHFS from the VM. Edit files here, but run builds in the VM:

    ssh isevm 'bash -lc "cd ~/Documents/gcvideo/HDL/gcvideo_dvi && make TARGET=shuriken-v3-wii"'

Run every build with `V=1` and send the output to `HDL/gcvideo_dvi/build/build.log`, so the user can
watch it with `tail -f`.

**Always delete that `.mif` after changing C code or FWFLAGS.** Make does not track the C sources,
so old firmware gets baked in silently. To check that the battery code is in a build, this should
print 1 (it is the text "BAT " in binary):

    grep -c 01000010010000010101010000100000 build/main-shuriken-v3-wii/gcvideo-sw-wii-dvi.mif

The `main-` and `flasher-` folders each hold a `.mif` with the same name. Do not mix them up.

### Resource limits
- Current build, with the beep: 3,561 of 3,584 LUTs (99%), 1,791 of 1,792 slices, 15 of 16
  multipliers, timing met. Keep HDL changes tiny and prefer C.
- The soft CPU has 16 KB of RAM for code, data and stack. The stack starts at `0x3FF8` and grows down
  towards `__bss_end__`. **The linker does not warn when it is too small.** Check after every C change:

      zpu-elf-nm Firmware/obj-wii-dvi-main/*.elf | grep __bss_end__

  Stack space is `0x3FF8` minus that address. The simulated worst case is 636 bytes (menus plus an
  interrupt), so keep at least 700 free, which means `__bss_end__` at or below `0x3D3C`.

  | Version | Stack space |
  |---|---|
  | Original GCVideo 3.1 | 712 |
  | Original patch 1 (`gc3.1-custom.bin`) | 292, overflows, can crash in the menus |
  | Original patches 1 and 2 | 96, hangs in simulation |
  | Current, with beep | 920 |
  | Current, `BATTERY_NOBEEP` | 1,104 |

- Avoid division in code that runs often, it is emulated.
- `make` stops if timing is not met.

### Problems already solved
- **Licence error (`Security:9c`, invalid host):** the VM's MAC address must be `08002768C935`, set in
  VirtualBox > Settings > Network. The `Hostid` in that error is what the licence expects, not the
  VM's current address.
- **`GLIBC_2.xx not found` from `zpu-elf-gcc`:** the compiler was built on a newer system. It was
  rebuilt inside the VM (GCC 3.4.2, `~/Documents/zpugcc/toolchain`). If it has to be rebuilt, use
  `--enable-languages=c`, since the C++ library build hung in testing. Do not upgrade the VM's glibc.

## Flashing

1. Power off, short JP1 (holds the FPGA in reset), connect the programmer.
2. Windows: `fpga_flash2.exe COM4 test`, then `fpga_flash2.exe COM4 flash <file>.bin`
   Linux: `sudo ./fpga_flash2_linux /dev/ttyACM0 flash <file>.bin`
3. Only `RESULT: SUCCESS` counts as success.
4. Remove the JP1 short and power-cycle. The FPGA will not start with JP1 shorted.

`fpga_flash2` replaces `new_fpga_flash`, which refuses to run unless the status byte is 0x00. This
board reports a steady 0x80 and flashes fine anyway, so the new tool ignores the status and verifies
by reading the chip back.

Known good image: `gc3.1-battery-slim-beep.bin` (battery text and beep, tested on hardware).
Older fallback: `gc3.1-custom.bin` (battery text, no beep), which has the memory overflow.
Both are in `~/Downloads/fpga_flash2/fpga_flash2/`. **Never overwrite either of them.**

## Sender notes

- Uno: its internal reference is 1.1 V, not the 32U4's 2.56 V, so real measurements would read 100%.
- Calibrate `VREF_MV` against a multimeter.
- The BQ24292I stops charging at 4.112 V by default, but `percentFromMillivolts()` treats 4150 mV as
  full. Change `4150` to `4100`, or 100% may never show.
- Voltage reads high while charging, so a MAX17048 is preferred (`USE_MAX17048 1`, address 0x36).
- BQ24292I: address 0x6B, no battery voltage register, 40 s watchdog that resets its settings.
  REG08 bits 5:4 are the charge status.
- For display tests, replace `readPercent()` in `loop()` with a constant such as 74, 7 or 4.
  Each beep warning plays once, so power-cycle the FPGA to hear it again.

## Next steps

1. Choose how to measure the battery: divider (simpler) or MAX17048 (more accurate while charging).
2. Move the sender to the ATmega32U4, wire up the real battery and calibrate.
3. Optional: sketch version for BQ24292I + MAX17048 over I2C (status, faults, charge settings, watchdog).

## Safety

- **Ask the user before writing any charge current or voltage to the charger.** They must give the
  cell's capacity, maximum charge current and maximum charge voltage. Do not guess.
- Do not bypass the charger's temperature (TS) inputs.
- Ask before flashing, and keep the known good image.
