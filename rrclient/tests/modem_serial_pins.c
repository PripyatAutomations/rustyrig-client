// SPDX-License-Identifier: GPL-2.0-only
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <rrclient/modem.serial.pins.h>
int main(void) {
   assert(rr_modem_serial_pin_visible("fmlink","0",false,3));
   assert(!rr_modem_serial_pin_visible("fmlink","0",false,2));
   assert(!rr_modem_serial_pin_visible("acars","auto",false,2));
   assert(!rr_modem_serial_pin_visible("acars","auto",false,3));
   assert(!rr_modem_serial_pin_visible("mt63","1000S",false,3));
   assert(!rr_modem_serial_pin_visible("pskr","PSK125R",false,2));
   assert(!rr_modem_serial_pin_visible("psk8","8PSK125",false,3));
   assert(!rr_modem_serial_pin_visible("aprs","1200",false,3));
   assert(rr_modem_serial_pin_visible("aprs","1200-kiss",false,3));
   assert(!rr_modem_serial_pin_visible("aprs","1200-kiss",false,2));
   assert(rr_modem_serial_pin_visible("psk","BPSK31",false,3));
   assert(!rr_modem_serial_pin_visible("psk","BPSK31",false,2));
   assert(rr_modem_serial_pin_visible("psk","BPSK31",true,2));
   assert(!rr_modem_serial_pin_visible("olivia","8",true,2));
   assert(!rr_modem_serial_pin_visible("fmlink","0",false,0));
   assert(!rr_modem_serial_pin_visible("",NULL,true,3));
   assert(!strcmp(rr_modem_serial_pin_label("fmlink","0",3),"KISS OUT"));
   assert(!strcmp(rr_modem_serial_pin_label("aprs","1200-kiss",3),"KISS OUT"));
   assert(!strcmp(rr_modem_serial_pin_label("psk","BPSK31",3),"TEXT OUT"));
   puts("PASS: modem serial pins expose only supported DATA IN / KISS OUT");
   return 0;
}
