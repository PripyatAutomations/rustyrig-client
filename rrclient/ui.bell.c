//
// rrclient/ui.bell.c: Support for bells/sounds in the GUI
//    This is part of rustyrig-fw.
// https://github.com/pripyatautomations/rustyrig-fw
//
// SPDX-License-Identifier: GPL-2.0-only
//
#include <stddef.h>
#include <stdarg.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <unistd.h>
#include <string.h>
#include <time.h>
#include <librustyaxe/core.h>
#include <librrprotocol/rrprotocol.h>
#include <rrclient/ui.h>
#include <rrclient/audio.h>

/* All UI audio follows the same graph as radios and sound cards. Produce
 * a short band-limited-by-envelope 800 Hz cue at 16 kHz; no direct GTK,
 * terminal or sound-server bell may bypass the unconnected UI source. */
void ui_message_bell(void) {
   enum { RATE=16000, FRAMES=1600 };
   int16_t pcm[FRAMES];
   for (int i=0;i<FRAMES;i++) {
      int phase=(i*800)%RATE;
      int triangle=phase<8000 ? phase-4000 : 12000-phase;
      int sample=triangle*3000/4000;
      int attack=i<80 ? i : 80;
      int release=FRAMES-i<240 ? FRAMES-i : 240;
      sample=sample*attack/80;
      sample=sample*release/240;
      pcm[i]=(int16_t)sample;
   }
   (void)audio_ui_sounds_push(pcm,FRAMES);
}
