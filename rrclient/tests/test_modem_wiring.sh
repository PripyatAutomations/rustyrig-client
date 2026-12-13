#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
binary=$(mktemp)
trap 'rm -f "$binary"' EXIT
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror -Iinc rrclient/tests/modem_wiring.c -o "$binary"
"$binary"
# Guard against source picker and cable preview diverging from core contract.
grep -Fq 'rr_modem_pcm_rate_compatible(engine, audio_modem_capture_source_rate(actual))' rrclient/gtk/gtk.audio-routing.c
grep -Fq 'rr_modem_pcm_rate_compatible(decoders[req->slot-1].engine' rrclient/local.modem.c
grep -Fq 'routing_modem_source_compatible(routing_modem_engine[target_slot],origin_node->id)' rrclient/gtk/gtk.audio-routing.c
grep -Fq 'routing_modem_source_compatible(routing_modem_engine[slot], actual)' rrclient/gtk/gtk.audio-routing.c
if sed -n '/if (!strcmp(engine, "acars")) {/,/if (!strcmp(engine, "fmlink")) {/p' rrclient/local.modem.c | grep -q 'python3'; then
  echo 'ACARS still depends on Python' >&2; exit 1
fi
echo 'PASS: modem picker, cable snap and core request use one PCM rate contract'
