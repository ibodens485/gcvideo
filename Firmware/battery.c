/* GCVideo DVI Firmware

   Copyright (C) 2015-2021, Ingo Korb <ingo@akana.de>
   All rights reserved.

   Redistribution and use in source and binary forms, with or without
   modification, are permitted provided that the following conditions are met:

   1. Redistributions of source code must retain the above copyright notice,
      this list of conditions and the following disclaimer.
   2. Redistributions in binary form must reproduce the above copyright notice,
      this list of conditions and the following disclaimer in the documentation
      and/or other materials provided with the distribution.

   THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
   AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
   IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
   ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE
   LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
   CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
   SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
   INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
   CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
   ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF
   THE POSSIBILITY OF SUCH DAMAGE.

   battery.c: battery level indicator, fed through the IR receiver pin

   A microcontroller sends a normal NEC-format frame (32 bits, MSB first):

     0xB7 0x48  STATUS  ~STATUS

   STATUS bit 7   : 1 = charging
   STATUS bits 6-0: charge in percent, 0-100

   Build options (FEATURE_FLAGS):
     BATTERY_NOBEEP: no low battery beeps
     BATTERY_POPUP: hide the indicator unless the battery is low, the charge
                    state has just changed or Z + D-pad up is held
*/

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include "battery.h"
#include "osd.h"
#include "pad.h"
#include "portdefs.h"
#include "settings.h"
#include "vsync.h"

#define BATTERY_MAGIC   0xb748
#define BATTERY_CHARGE  0x80
#define BATTERY_NONE    0xff       // not a valid status, 127 percent

#define BATTERY_X       36
#define BATTERY_Y       1
#define BATTERY_LEN     8          // "BAT 100%"

#define BATTERY_LOW     20         // forces the popup version to be visible
#define BATTERY_BLINK   10         // starts to blink
#define BATTERY_TIMEOUT (10 * HZ)  // hide if the microcontroller goes silent
#define POPUP_TIME      (5 * HZ)

#define BATTERY_WARN1   10         // two beeps
#define BATTERY_WARN2   5          // three beeps
#define BATTERY_REARM   15         // warn again after rising to this level
#ifndef BEEP_TIME
#define BEEP_TIME       (HZ * 15 / 100)  // length of each beep and each pause
#endif
#define BEEP_ENABLE     0x100      // in VIDEOIF->audio_volume

static volatile uint32_t battery_status = BATTERY_NONE;
static volatile tick_t  battery_tick;

/* full words, the soft CPU emulates byte accesses */
static uint32_t drawn_status = BATTERY_NONE;
static uint32_t drawn_dim;

#ifndef BATTERY_NOBEEP
static uint32_t warned;             // number of warnings given so far
static uint32_t beep_phases;        // remaining beeps and pauses, odd = beep
static tick_t  beep_tick;
#endif

bool battery_receive_irq(uint32_t data) {
  if ((data >> 16) != BATTERY_MAGIC)
    return false;

  uint32_t status = (data >> 8) & 0xff;
  if (((status ^ data) & 0xff) == 0xff && (status & 0x7f) <= 100) {
    battery_status = status;
    battery_tick   = getticks();
  }

  return true;
}

void battery_invalidate(void) {
  drawn_status = BATTERY_NONE;
}

#ifndef BATTERY_NOBEEP
static void set_beep(uint32_t beep) {
  /* the mute setting also silences the beep */
  VIDEOIF->audio_volume = audio_mute ? 0 : (audio_volume | beep);
}

void battery_quiet(void) {
  if (beep_phases) {
    beep_phases = 0;
    set_beep(0);
  }
}

static void battery_beep(uint32_t status, tick_t now) {
  uint32_t level = 0;

  if (status != BATTERY_NONE) {
    if (status >= BATTERY_REARM)   // also true for every charging status
      warned = 0;
    else if (status <= BATTERY_WARN2)
      level = 2;
    else if (status <= BATTERY_WARN1)
      level = 1;
  }

  if (level > warned) {
    warned      = level;
    beep_phases = 2 * level + 1;   // 2 or 3 beeps with pauses between them
  } else if (beep_phases && time_after(now, beep_tick + BEEP_TIME)) {
    beep_phases--;
  } else
    return;

  beep_tick = now;
  set_beep((beep_phases & 1) ? BEEP_ENABLE : 0);
}
#else
void battery_quiet(void) {}
#endif

void battery_update(void) {
  uint32_t status  = battery_status;
  uint32_t percent = status & 0x7f;
  uint32_t dim     = 0;
  tick_t   now     = getticks();

  if (status != BATTERY_NONE && time_after(now, battery_tick + BATTERY_TIMEOUT)) {
    battery_status = BATTERY_NONE;
    status         = BATTERY_NONE;
  }

#ifndef BATTERY_NOBEEP
  battery_beep(status, now);
#endif

#ifdef BATTERY_POPUP
  static uint8_t prev_charge = BATTERY_NONE;
  static tick_t  popup_start;
  static bool    popup;

  if (status != BATTERY_NONE) {
    if ((status & BATTERY_CHARGE) != prev_charge ||
        (pad_buttons & PAD_ALL_GC) == (PAD_Z | PAD_UP)) {
      prev_charge = status & BATTERY_CHARGE;
      popup_start = now;
      popup       = true;
    }

    if (popup && time_after(now, popup_start + POPUP_TIME))
      popup = false;

    if (!popup && ((status & BATTERY_CHARGE) || percent > BATTERY_LOW))
      status = BATTERY_NONE;
  }
#endif

  /* blink by switching between the bright and dim text colors */
  if (percent <= BATTERY_BLINK && !(status & BATTERY_CHARGE))
    dim = (now & 0x80) != 0;

  if (status == drawn_status && dim == drawn_dim)
    return;

  drawn_status = status;
  drawn_dim    = dim;

  if (status == BATTERY_NONE) {
    osd_fillbox(BATTERY_X, BATTERY_Y, BATTERY_LEN, 1, ' ');
    return;
  }

  osd_setattr(true, dim);
  osd_gotoxy(BATTERY_X, BATTERY_Y);
  printf("%s%3d%%", (status & BATTERY_CHARGE) ? "CHG " : "BAT ", percent);
}
