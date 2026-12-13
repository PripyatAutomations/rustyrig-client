// SPDX-License-Identifier: GPL-2.0-only
#ifndef RRCLIENT_MODEM_SERIAL_PINS_H
#define RRCLIENT_MODEM_SERIAL_PINS_H
#include <stdbool.h>
#include <string.h>
#include <rrclient/modem.capabilities.h>

/* On the visible modem block: 2 = DATA IN from ttyMODEM (possible TX),
 * 3 = DATA OUT to ttyMODEM (received KISS or PSK text).
 * Neither a normal text decoder nor a RX-only packet worker should
 * advertise an input that silently rejects all traffic at runtime. */
static inline bool rr_modem_serial_pin_visible(const char *engine,
    const char *mode, bool tx_enabled, unsigned pin) {
   if (!engine || !*engine) return false;
   if (pin == 2)
      return tx_enabled && !strcmp(engine, "psk");
   if (pin != 3) return false;
   if (!strcmp(engine, "psk")) return true;
   if (!strcmp(engine, "aprs"))
      return mode && (strstr(mode, "-kiss") != NULL);
   return rr_modem_has_cap(engine, RR_MODEM_CAP_PACKET);
}
static inline const char *rr_modem_serial_pin_label(const char *engine,
    const char *mode, unsigned pin) {
   if (pin == 2) return "DATA IN";
   if (pin != 3) return "";
   if (rr_modem_has_cap(engine, RR_MODEM_CAP_PACKET) ||
       (!strcmp(engine,"aprs") && mode && strstr(mode,"-kiss")))
      return "KISS OUT";
   if (!strcmp(engine,"psk")) return "TEXT OUT";
   return "";
}
#endif
