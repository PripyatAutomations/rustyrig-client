// SPDX-License-Identifier: GPL-2.0-only
#ifndef RRCLIENT_ROOMTX_H
#define RRCLIENT_ROOMTX_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <rrclient/audio.graph.h>
#include <rrclient/audio.engine.h>

/* Per-media-room TX executor, independent from UI focus and from rigN. */
void rr_roomtx_init(void);
void rr_roomtx_shutdown(void);
void rr_roomtx_seen(const char *rx_uuid, const char *profile, const char *room);
/* Let the configured sound-card reader clock only when a real room cable needs it. */
bool rr_roomtx_wants_source(const char *source);
/* True only if an explicitly wired room has asserted PTT and a server grant. */
bool rr_roomtx_source_active(const char *source);
bool rr_roomtx_has_any(void);
void rr_roomtx_publish_graph(rr_audio_graph_t *graph, const char *rx_uuid);
void rr_roomtx_publish_inactive_graph(rr_audio_graph_t *graph);
void rr_roomtx_graph_metadata(rr_ag_view_node_t *node);
void rr_roomtx_feed(const char *source, const void *pcm, size_t frames,
                    const rr_pcm_stream_format_t *format);
/* A mixer reports which of its output channels actually have PCM. */
void rr_roomtx_feed_channels(const char *source, const void *pcm, size_t frames,
                             const rr_pcm_stream_format_t *format, unsigned available);
void rr_roomtx_encoded(const char *identity, const char codec[5],
                       const void *data, size_t bytes, bool setup, bool *handled);
void rr_roomtx_request_bind(const char *transport_id, const char *source);
/* Connect/disconnect only the explicitly selected PCM channel(s). */
void rr_roomtx_request_bind_channels(const char *transport_id, const char *source, unsigned lanes);
/* Independently wire either destination input from either producer output. */
void rr_roomtx_request_bind_port(const char *transport_id, const char *source,
                                unsigned source_channel, unsigned destination_channel);
/* Boolean outputs on either room transport face. Each output has a stable
 * logic identity for persisted graph controls, independent of connection. */
#define RR_ROOMTX_TX_ACTIVE_SOCKET 0x7203u
#define RR_ROOMTX_PTT_ACTIVE_SOCKET 0x7204u
bool rr_roomtx_control_source(const char *transport_id, unsigned output_pin,
                              char *out, size_t capacity);
bool rr_roomtx_control_registered(const char *source);
bool rr_roomtx_control_graph_link(rr_audio_graph_t *graph, const char *source,
                                  const char *sink, unsigned sink_socket);
/* Boolean PTT cable is separate from the PCM transport input. */
void rr_roomtx_request_ptt_bind(const char *transport_id, const char *source);
/* Current explicitly wired Boolean PTT source for this room TX sink. */
bool rr_roomtx_ptt_binding(const char *transport_id, char *out, size_t capacity);
/* True when a graph-owned room transport currently has asserted PTT. */
bool rr_roomtx_any_ptt_asserted(void);
/* Negotiated encoder PCM clock; zero until a codec is known. */
unsigned rr_roomtx_codec_pcm_rate(const char *rx_uuid);
bool rr_roomtx_hq_wired(const char *rx_uuid);
/* Presentation name: site.rigN.rx / site.rigN.tx.lq / .tx.hq / .tx. */
bool rr_roomtx_display_title(const char *node_id, char *out, size_t capacity);
#endif
