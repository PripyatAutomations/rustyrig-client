// SPDX-License-Identifier: GPL-2.0-only
#ifndef RRCLIENT_MODEM_UI_H
#define RRCLIENT_MODEM_UI_H
#include <stdbool.h>
#include <stddef.h>
#include <string.h>
/* The UI consumes this declarative inventory. These are worker parameters,
 * not GTK widgets, and must be kept in sync with the worker option ABI.
 * TX authority is NOT granted by any of these settings. */
typedef struct {
   const char *engine, *display_name, *modes;
   unsigned default_value, min_value, max_value;
   const char *mode_label, *value_label, *rx_pin_label;
} rr_modem_ui_descriptor_t;
static const rr_modem_ui_descriptor_t rr_modem_ui_descriptors[] = {
   {"ft8", "FT8", "auto", 0, 0, 5000, "Mode", "Audio center (Hz)", "AUDIO IN (mono)"},
   {"ft4", "FT4", "auto", 0, 0, 5000, "Mode", "Audio center (Hz)", "AUDIO IN (mono)"},
   {"wspr", "WSPR", "auto", 0, 0, 5000, "Mode", "Audio center (Hz)", "AUDIO IN (mono)"},
   {"sstv", "sstv", "auto", 0, 0, 5000, "Mode", "Audio center (Hz)", "AUDIO IN (mono)"},
   {"wefax", "wefax", "576|288", 120, 0, 5000, "Image rate (LPM)", "Audio center (Hz)", "AUDIO IN (mono)"},
   {"psk", "psk", "BPSK31|QPSK31|BPSK63|BPSK125|QPSK63|QPSK125", 1500, 0, 5000, "Mode", "Audio center (Hz)", "AUDIO IN (mono)"},
   {"olivia", "olivia", "4|8|16|32|64", 500, 0, 5000, "Tones", "Bandwidth (Hz)", "AUDIO IN (mono)"},
   {"aprs", "aprs", "1200|300|1200-kiss|300-kiss", 0, 0, 5000, "Packet mode", "Audio center (Hz)", "AUDIO IN (mono)"},
   {"multimon", "multimon", "PAGERS|PACKET|POCSAG|POCSAG512|POCSAG1200|POCSAG2400|FLEX|FLEX_NEXT|EAS|AFSK1200|AFSK2400|AFSK2400_2|AFSK2400_3|HAPN4800|UFSK1200|CLIPFSK|FMSFSK|GSC|DTMF|TONES|ZVEI1|ZVEI2|ZVEI3|DZVEI|PZVEI|EEA|EIA|CCIR|MORSE_CW", 0, 0, 5000, "Decoder format", "Audio center (Hz)", "AUDIO IN (mono)"},
   {"rtty", "rtty", "45|45R|45-425|45-425R|45-850|45-850R|50|50R|50-425|50-425R|50-850|50-850R|75|75R|75-425|75-425R|75-850|75-850R|100|100R|100-425|100-425R|100-850|100-850R|110|110R|110-425|110-425R|110-850|110-850R|150|150R|150-425|150-425R|150-850|150-850R", 2125, 0, 5000, "Mode", "Audio center (Hz)", "AUDIO IN (mono)"},
   {"hell", "hell", "auto", 980, 0, 5000, "Mode", "Audio center (Hz)", "AUDIO IN (mono)"},
   {"mfsk", "mfsk", "MFSK16|MFSK32|MFSK64|MFSK16R|MFSK32R|MFSK64R", 1500, 0, 5000, "Mode", "Audio center (Hz)", "AUDIO IN (mono)"},
   {"navtex", "navtex", "SITOR-B|SITOR-BR", 1615, 0, 5000, "Mode", "Audio center (Hz)", "AUDIO IN (mono)"},
   {"amtor", "amtor", "AMTOR-B|AMTOR-BR", 1615, 0, 5000, "Mode", "Audio center (Hz)", "AUDIO IN (mono)"},
   {"contestia", "contestia", "4|8|16|32|64", 250, 0, 5000, "Tones", "Bandwidth (Hz)", "AUDIO IN (mono)"},
   {"domino", "domino", "DOMINOEX5|DOMINOEX5R|DOMINOEX11|DOMINOEX11R|DOMINOEX16|DOMINOEX16R|DOMINOEX22|DOMINOEX22R", 1500, 0, 5000, "Mode", "Audio center (Hz)", "AUDIO IN (mono)"},
   {"thor", "thor", "THOR4|THOR4R|THOR5|THOR5R|THOR8|THOR8R|THOR11|THOR11R|THOR16|THOR16R|THOR22|THOR22R", 1500, 0, 5000, "Mode", "Audio center (Hz)", "AUDIO IN (mono)"},
   {"cw", "cw", "20|10|15|25|30|40", 700, 0, 5000, "Speed (WPM)", "Tone center (Hz)", "AUDIO IN (mono)"},
   {"time", "WWV / WWVH (Radio time)", "WWV|WWVH", 0, 0, 5000, "Time signal", "Audio center (Hz)", "AUDIO IN (mono)"},
   {"throb", "throb", "THROB1|THROB1R|THROB2|THROB2R|THROB4|THROB4R|THROBX1|THROBX1R|THROBX2|THROBX2R|THROBX4|THROBX4R", 1500, 0, 5000, "Mode", "Audio center (Hz)", "AUDIO IN (mono)"},
   {"ifkp", "ifkp", "IFKP05|IFKP1|IFKP2", 1500, 0, 5000, "Mode", "Audio center (Hz)", "AUDIO IN (mono)"},
   {"fsq", "fsq", "FSQ15|FSQ2|FSQ3|FSQ45|FSQ6", 1500, 0, 5000, "Mode", "Audio center (Hz)", "AUDIO IN (mono)"},
   {"rsid", "rsid", "auto", 1500, 0, 5000, "Mode", "Audio center (Hz)", "AUDIO IN (mono)"},
   {"pi4", "pi4", "OZ7IGY", 800, 0, 5000, "Beacon", "Audio center (Hz)", "AUDIO IN (mono)"},
   {"acars", "acars", "auto", 0, 0, 5000, "Mode", "Audio center (Hz)", "AUDIO IN (48 kHz mono)"},
   {"modem73", "modem73", "auto", 0, 0, 5000, "Mode", "Audio center (Hz)", "AUDIO IN (mono)"},
   {"mercury", "mercury", "auto", 0, 0, 5000, "Mode", "Audio center (Hz)", "AUDIO IN (mono)"},
   {"data2g", "data2g", "auto", 0, 0, 5000, "Mode", "Audio center (Hz)", "AUDIO IN (mono)"},
};
static inline const rr_modem_ui_descriptor_t *rr_modem_ui_find(const char *engine) {
   if (!engine) return NULL;
   for (size_t i=0; i<sizeof(rr_modem_ui_descriptors)/sizeof(rr_modem_ui_descriptors[0]); ++i)
      if (!strcmp(rr_modem_ui_descriptors[i].engine, engine))
         return &rr_modem_ui_descriptors[i];
   return NULL;
}
static inline bool rr_modem_ui_has_parameter(const rr_modem_ui_descriptor_t *d) {
   return d && d->default_value != 0;
}
static inline bool rr_modem_ui_has_mode_choice(const rr_modem_ui_descriptor_t *d) {
   return d && d->modes && strchr(d->modes, '|') != NULL;
}
#endif
