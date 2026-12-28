#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
src=rrclient/gtk/gtk.spectrum.c
# Both AF presentations must use the same full-area input surface.
grep -Fq 'gtk_container_add(GTK_CONTAINER(window), af_input_new(drawing, p));' "$src"
grep -Fq 'GtkWidget *input = af_input_new(p->drawing, p);' "$src"
grep -Fq 'gtk_event_box_set_above_child(GTK_EVENT_BOX(input), TRUE);' "$src"
grep -Fq 'g_signal_connect(input, "motion-notify-event", G_CALLBACK(af_motion), p);' "$src"
grep -Fq 'g_signal_connect(input, "button-press-event", G_CALLBACK(af_click), p);' "$src"
grep -Fq 'g_signal_connect(input, "leave-notify-event", G_CALLBACK(af_leave), p);' "$src"
grep -Fq 'g_snprintf(label, sizeof(label), "%u Hz", af_x_to_hz(p, x, g.width));' "$src"
[ "$(grep -Fc 'spectrum_hover_label(cr, &g, x, label);' "$src")" -eq 2 ]
echo 'PASS: common AF input surface and AF/RF cursor frequency readout'
