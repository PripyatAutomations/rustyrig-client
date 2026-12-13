#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
binary=$(mktemp)
trap 'rm -f "$binary"' EXIT
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror -Iinc rrclient/tests/modem_serial_pins.c -o "$binary"
"$binary"
grep -Fq 'rr_modem_serial_pin_visible(routing_modem_engine[n->modem]' rrclient/gtk/gtk.audio-routing.c
grep -Fq 'rr_modem_serial_pin_label(' rrclient/gtk/gtk.audio-routing.c
echo 'PASS: routing draws only supported modem serial pins'
