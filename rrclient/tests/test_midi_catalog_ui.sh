#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
# The same signed catalog powers Explorer and Remote Routing MIDI pickers.
grep -Fq '"midi-device"' rrclient/gtk/gtk.catalog.inventory.c
grep -Fq '"MIDI Devices"' rrclient/gtk/gtk.catalog.view.c
grep -Fq 'gtk_resources_foreach_midi_device(' rrclient/gtk/gtk.catalog.c
grep -Fq 'resource_local_midi_update();' rrclient/gtk/gtk.catalog.local.c
# Both Local Routing and SrvRouting expose the device administration dialog.
grep -Fq '"MIDI Controller…"' rrclient/gtk/gtk.audio-routing.c
grep -Fq '"MIDI Controller…"' rrclient/gtk/gtk.server-routing.c
grep -Fq '"midi-bind"' rrclient/gtk/gtk.server-midi.inc
grep -Fq '"midi-remove"' rrclient/gtk/gtk.server-midi.inc
grep -Fq '"midi-list"' rrclient/gtk/gtk.server-midi.inc
grep -Fq 'rr_gtk_mdi_dialog_run' rrclient/gtk/gtk.server-midi.inc
grep -Fq 'rrclient_database_setting_foreach_prefix("midi.device."' rrclient/gtk/gtk.audio-routing.c
# No MIDI device mapping may create a PTT or hidden graph route.
! grep -Eq '(media_local_tx|rr_audio_graph_port_connect|set_ptt)' rrclient/gtk/gtk.server-midi.inc
echo 'PASS: rrclient catalog-driven local/server MIDI administration'
