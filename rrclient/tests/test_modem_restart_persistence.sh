#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Regression guards for modem worker restoration from stable client slot
# configuration. Integration tests must still verify actual worker startup.
set -eu
cd "$(dirname "$0")/../.."
src=rrclient/local.modem.c
ui=rrclient/gtk/gtk.audio-routing.c
grep -Fq '"audio.modem.%u.%s"' "$src"
grep -Fq 'static gboolean modem_restore_saved(gpointer unused)' "$src"
grep -Fq '.action = RR_LOCAL_MODEM_START, .slot = slot, .tx_enabled = false' "$src"
grep -Fq 'if (start_one(&request))' "$src"
grep -Fq 'modem_save_slot(index + 1);' "$src"
grep -Fq 'modem_forget_slot(req->slot);' "$src"
grep -Fq 'modem_forget_slot(id);' "$src"
grep -Fq 'g_timeout_source_new_seconds(5)' "$src"
grep -Fq 'rr_local_modem_worker_available(engine)' "$src"
grep -Fq 'awaiting executable/dependency' "$src"
grep -Fq 'awaiting PCM source' "$src"
grep -Fq 'failed to start:' "$src"
grep -Fq 'Recommends: librustyrig-patchbay-dsp, librustyaxe-http-curl, rustyrig-modems' debian/control
grep -Fq 'g_main_context_find_source_by_id(rrclient_core_context(), restore_id)' "$src"
grep -Fq 'Double-click to label' "$ui"
grep -Fq 'routing_switch_outlet_row(slot, output, NULL, NULL)' "$ui"
echo 'PASS: modem configuration restores RX-only and switch labels retain their own tape'
