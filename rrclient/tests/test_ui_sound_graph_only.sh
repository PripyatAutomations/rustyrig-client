#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
# UI-originated sounds must use the named graph PCM producer.
grep -Fq 'rrs_vm_register_native(vm, "ui.sound", native_ui_sound' rrclient/script.c
grep -Fq 'client.audio.ui.sound' rrclient/script.c
grep -Fq 'event_on_message_domain_token("client.audio.ui.sound", audio_ui_named_event' rrclient/audio.c
grep -Fq 'audio_ui_sounds_push(mono, produced)' rrclient/audio.c
grep -Fq 'audio_ui_sounds_push(pcm,FRAMES)' rrclient/audio.c
grep -Fq 'ui_message_bell();' rrclient/gtk/gtk.terminal.c
if grep -Eq 'gdk_display_beep[[:space:]]*\\(' rrclient/gtk/gtk.terminal.c rrclient/gtk/gtk.core.c; then
   echo 'FAIL: GTK desktop beep bypasses graph UI sounds' >&2
   exit 1
fi
echo 'PASS: script, terminal and bell requests use UI graph PCM'
