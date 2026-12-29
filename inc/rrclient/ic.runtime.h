// SPDX-License-Identifier: GPL-2.0-only
#ifndef RRCLIENT_IC_RUNTIME_H
#define RRCLIENT_IC_RUNTIME_H
/* Local IC subprocess host: only public pins and explicitly saved root
 * graph wires are eligible for audio, never a hidden microphone route. */
#include <stddef.h>
#include <stdint.h>
#include <librustyrig/audio.engine.h>
void rrclient_ic_runtime_start(void);
void rrclient_ic_runtime_stop(void);
/* Thread-safe worker PLAYING state, not proof of external cable activity. */
bool rrclient_ic_runtime_ready(const char *instance, unsigned page);
/* Core/reactor-thread only: dispatch one explicitly exposed numeric IC
 * control to the running instance. No implicit worker start, no raw native
 * element names accepted, and no controls from an obsolete definition. */
bool rrclient_ic_runtime_set_property(const char *instance, unsigned page,
                                      const char *public_property, double value);
/* Core/reactor-thread delivery through named, published INSIDE pins only.
 * NUMBER -> LV2 CVPort; MIDI -> LV2 Atom input. No raw worker IDs or
 * implicit graph wiring, sample-rate conversion, or TX permission. */
bool rrclient_ic_runtime_cv(const char *instance,unsigned page,
                            const char *public_pin,double value);
bool rrclient_ic_runtime_midi(const char *instance,unsigned page,
                              const char *public_pin,
                              const uint8_t *bytes,size_t count);
/* Core-thread-only typed source routing, automatically validated against
 * explicitly saved parent-graph rr-core:number/midi -> IC cables. */
void rrclient_ic_runtime_cv_tick(void);
void rrclient_ic_runtime_midi_source(const char *source,
                                     const uint8_t *bytes,size_t count);
void rrclient_ic_pcm_publish(const char *source, const void *samples,
                             size_t frames, const rr_pcm_stream_format_t *format);
/* Implemented by the local audio owner; invoked only for validated,
 * explicitly wired IC -> local mixer connections. No PTT authority. */
bool rrclient_ic_pcm_mixer_sink(const char *instance, const char *sink,
                               const void *samples, size_t frames,
                               unsigned rate_hz);
void rrclient_ic_pcm_mixer_disconnect(const char *instance,
                                      const char *sink,unsigned rate_hz);
#endif
