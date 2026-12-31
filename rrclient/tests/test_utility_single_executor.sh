#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
set -eu
cd "$(dirname "$0")/../.."
src=rrclient/audio.blocks.c
! grep -q 'util_feed_legacy' "$src"
grep -Fq 'unsigned rr_audio_utility_feed_format_collect(' "$src"
grep -Fq 'rr_audio_graph_rate_transition_convert(' "$src"
grep -Fq 'g_private_set(&utility_recursion_depth, GUINT_TO_POINTER(depth + 1))' "$src"
grep -Fq 'g_private_set(&utility_recursion_depth, GUINT_TO_POINTER(depth))' "$src"
# Generator rate replacement must use the same TX/PCM barrier as DSP
# hot-reload, and must not recreate the utility or its authored wires.
grep -Fq 'static bool util_generator_rate_set(' "$src"
grep -Fq 'util_generator_rate_set(slot,r->value)' "$src"
grep -Fq 'rrpb_lease *old_lease=pb_gen_lease[slot-1]' "$src"
grep -Fq 'pb_gen_instance[slot-1]=new_instance' "$src"
grep -Fq 'audio_pcm_source_epoch_begin();' "$src"
grep -Fq 'if (!pb_suspend(NULL))' "$src"
# An output switch owns nine stable PCM identities. Its clock must move
# as one batch; a failure must leave its old module and outlets intact.
grep -Fq 'static bool util_output_switch_rate_set(' "$src"
grep -Fq 'audio_local_rx_reclock_group(ids,RR_AUDIO_SWITCH_OUTPUT_MAX+1,rate)' "$src"
grep -Fq 'util_output_switch_rate_set(slot,r->value)' "$src"
grep -Fq 'rr_audio_engine_migrate_streams_formats(source, target, ids,' rrclient/audio.c
grep -Fq 'if (u->info.rate_auto && r->action==' "$src"
# Live mixer retunes must stage active input formats and atomically
# migrate the public L/R group; direct PCM ingress shares its epoch gate.
grep -Fq 'static bool util_mixer_rate_set(' "$src"
grep -Fq 'rr_audio_engine_stream_format(old,u->mix_sources[i],&fmt)' "$src"
grep -Fq 'audio_local_rx_reclock_group(outputs,count,rate)' "$src"
grep -Fq 'util_mixer_rate_set(slot,r->value)' "$src"
grep -Fq 'g_atomic_int_get(&u->mix_rate_swapping)' "$src"
grep -Fq 'if (ok && u->info.kind==' "$src"
grep -Fq "pb_switch_instance[slot-1]=module_instance" "$src"
grep -Fq 'strchr("MTEPJ",u->info.kind)' "$src"
grep -Fq 'audio_local_rx_reclock_group(outputs,count,rate)' "$src"
grep -Fq 'audio_pcm_source_epoch_begin();' "$src"
grep -Fq 'audio_pcm_source_epoch_end();' "$src"
# Auto mixers choose the highest native clock among connected inputs;
# they must preserve this setting across property edits and profile restore.
grep -Fq 'static unsigned util_mixer_auto_rate(' "$src"
grep -Fq 'rate=MAX(rate,offered)' "$src"
grep -Fq 'util_mixer_rate_set(slot,0.f)' "$src"
grep -Fq 'strchr("MTEPJ",kind[0])' "$src"
grep -Fq 'strchr("MTEPJ",u->info.kind)' "$src"
grep -Fq 'Auto (highest connected input clock)' rrclient/gtk/gtk.audio-routing.c
# A batch migration must not invoke downstream Auto-clock callbacks while
# the multiport/mixer owner still holds the module handoff barrier.
! sed -n '/^bool audio_local_rx_reclock_group(/,/^void audio_pcm_source_epoch_begin(/p' rrclient/audio.c |
   grep -q 'rr_audio_utility_source_format_changed('
grep -Fq 'rr_audio_utility_source_format_changed(ids[i],&output_format)' "$src"
grep -Fq 'rr_audio_utility_source_format_changed(outputs[i],&output_format)' "$src"
# All PCM module families, including A/B and the 1->8 switch, must
# reject mismatched input clocks instead of constructing hidden resamplers.
grep -Fq 'const bool deferred=pb_utility_module(u->info.kind)!=NULL' "$src"
grep -Fq 'if(pb_utility_module(u->info.kind))continue;' "$src"
grep -Fq 'if(pb_utility_module(u->info.kind) && needs_src)' "$src"
grep -Fq 'strchr("FGSLVCYlbhWDZ",info_a.kind)' rrclient/gtk/gtk.audio-routing.c
grep -Fq 'strchr("FGSLVCYlbhWDZ",info_b.kind)' rrclient/gtk/gtk.audio-routing.c
grep -Fq 'strchr("FGSLVCYlbhZ",info.kind)' rrclient/gtk/gtk.audio-routing.c
# Missing PCM meter modules are failed graph nodes; the host may not
# substitute its old scalar peak loop for the loadable meter implementation.
# Numeric utility pins publish authoritative bounds and suggested steps.
grep -Fq 'RR_UTILITY_SENSITIVITY ? .1' "$src"
grep -Fq 'p->has_range = pins[i].range' "$src"
grep -Fq 'p->minimum = pins[i].low' "$src"
grep -Fq 'p->maximum = u->info.kind' "$src"
grep -Fq 'bool rr_audio_utility_meter_available(void)' "$src"
grep -Fq 'meter->pcm && !rr_audio_utility_meter_available()' rrclient/audio.c
! grep -Fq 'volts=10.*peak/32768.' rrclient/audio.c
grep -Fq 'if (!rr_audio_utility_meter_pcm_peak(samples,frames,format->channels,' rrclient/audio.c
# A direct producer must hold the same source epoch while collecting and
# pushing a fanout batch, otherwise a mixer swap can free a queued pointer.
grep -Fq 'g_rec_mutex_lock(&rx_source_epoch_lock);' rrclient/audio.c
grep -Fq 'g_rec_mutex_unlock(&rx_source_epoch_lock);' rrclient/audio.c
grep -Fq 'Keep every collected utility mixer lease/pointer alive' rrclient/audio.c
# Failed detector providers must invalidate both the graph event and
# the polling/COS accessor. Explicit PCM bypass is not a valid detector.
grep -Fq 'u->speech_updated_us=processed ? g_get_monotonic_time() : 0;' "$src"
grep -Fq 'if (!util_detector_fresh(u->speech_updated_us,200000))' "$src"
grep -Fq 'if (!util_detector_fresh(u->notch_updated_us,200000)) return false;' "$src"
grep -Fq 'u->notch_updated_us = detector_valid ? u->notch_input_us : 0;' "$src"
grep -Fq 'rr_logic_signal(id,detector_valid,false);' "$src"
grep -Fq 'u->notch_updated_us=processed ? g_get_monotonic_time() : 0;' "$src"
# The client must delegate all utility single-PCM/multiport execution to
# the shared patchbay runtime, with the owner lock spanning readback.
grep -Fq 'return rrpb_pcm_process(p->lease,p->instance,in,out,frames,control,' "$src"
grep -Fq 'return rrpb_multiport_process(pb_switch_lease[slot-1],' "$src"
! sed -n '/^static bool pb_multiport_process_locked(/,/^static void pb_reset_tone(/p' "$src" |
   grep -Eq '(api|multi)->process\('
[ "$(sed -n '/^static bool pb_pcm_process_locked(/,/^static void pb_reset_tone(/p' "$src" | grep -Fc 'pb_pcm_process_slot(slot,')" -eq 4 ]
[ "$(sed -n '/^static bool pb_multiport_process_locked(/,/^static bool pb_pcm_process_locked(/p' "$src" | grep -Fc 'pb_multiport_process_locked(slot,')" -eq 3 ]
grep -Fq 'active==(splitter?3u:1u)' "$src"
grep -Fq '&active) || !(active&1u)' "$src"
python3 rrclient/tests/test_gtk_control_pin_hints.py
echo 'PASS: one native-rate utility executor with thread-local recursion'
