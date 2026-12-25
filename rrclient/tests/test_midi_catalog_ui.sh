#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
set -eu
cd "$(dirname "$0")/../.."
# Catalog/admin smoke guard; MIDI behavior is separately tested.
grep -Fq '"MIDI Devices"' rrclient/gtk/gtk.catalog.view.c
grep -Fq '"MIDI Controller…"' rrclient/gtk/gtk.audio-routing.c
grep -Fq '"MIDI Controller…"' rrclient/gtk/gtk.server-routing.c
grep -Fq '"midi-bind"' rrclient/gtk/gtk.server-midi.inc
grep -Fq '"midi-remove"' rrclient/gtk/gtk.server-midi.inc
grep -Fq '"midi-list"' rrclient/gtk/gtk.server-midi.inc
grep -Fq '#include "audio.midi.inc"' rrclient/audio.c
! grep -Eq '(media_local_tx|set_ptt)' rrclient/audio.midi.inc
echo 'PASS: MIDI catalog and explicit graph adapter'
