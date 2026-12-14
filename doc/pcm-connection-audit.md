# PCM patch connections: restrictions and executor support

Audit: 2026-12-09. This is a policy for Routing and SrvRouting, not a
second list of port names or a GTK-only source of truth.

## Rules that must remain

- Connect typed **output -> input** only. No output-output or input-input
  connections, no feedback cycles, no duplicate identical edge.
- Respect the sink's declared input multiplicity: a single-input processor
  cannot accept an additional source; a mixer can. This is a **destination**
  limit, never a limit on an output's fan-out.
- Reject unsupported signal types and incompatible formats at the executing
  backend. An unresolved/disabled endpoint may retain a **pending** wire, but
  must not claim live audio flow.
- No implicit RX-to-TX route. Permission checks and TX/PPT gating remain
  authoritative at the server or local executor.
- A sample-rate conversion is a real DSP operation, not a visual wire alias.
  Do not label an ordinary wire as resampling, or accidentally insert a
  second converter in the main RX -> HQ signal path.

## Restrictions removed in this pass

- The AF Waterfall is a *passive* analyzer, not a 16 kHz-only processing
  filter. Its input accepts 16/44.1/48 kHz S16LE mono or stereo.
- RX (16 kHz) and HQ (44.1/48 kHz) mixer outputs are PCM producer taps,
  allowing multiple analyzer/recorder/speaker consumers concurrently.
- A passive view does not replace the existing mixer-to-speaker connection.

## Conversion budget and routing policy

The default is **zero conversions**: use the source's native rate when
the destination supports it. Fan out one PCM bus to multiple consumers;
do not add one resampler per viewer, recorder, or other passive tap.

A single rate-domain crossing is legitimate at a real boundary: the
shared RX 16 kHz bus enters the HQ speaker domain through the existing
`rx16.resample`. Multiple HQ consumers should tap `hq.mix` (or an
existing shared HQ bus) rather than individually resample `rx.mix`.

A requested 16 kHz analysis/modem feed from HQ audio is a *separate*
legitimate downsample branch, not a reason to reduce the main HQ playback
path. Preserve the full-rate branch. Where multiple 16 kHz consumers
listen to that same HQ source, share the converted output.

- A mixer input has an unconstrained/negotiated PCM rate, but its output
  runs on the mixer clock. Inline filters require matching input and
  output clocks unless they explicitly implement conversion.
- AF Waterfall accepts source-native PCM; its analysis-only reduction
  must not change the audio path or create a new routing bus.
- Never claim a wire performs conversion. Display explicit rate
  adapters in the graph, with source/destination rate and conversion
  counters. Do not hide an HQ -> 16 kHz -> HQ loop as two innocent wires.
- In the future graph planner, prefer a matching-clock route, then
  a shared converter, and only then a new converter. Detect and flag
  avoidable return trips instead of silently accepting them.
- No blanket prohibition on downsampling: modem decoders and low-rate
  DSP consumers genuinely need it. The restriction is against
  *unnecessary or repeated* conversion, not valid user flexibility.

## Implemented: producer-scoped shared FIR fan-out

The client PCM engine now provides `rr_audio_engine_push_pcm_fanout()`.
Every producer event groups subscribed **utility mixers and secondary physical
speaker mixers** by output clock and source PCM format. Each conversion
group performs the FIR once, then copies output-clock PCM into each sink's
independent queue. Gain and L/R route selection remain per sink.

This is deliberately an event-scoped registry keyed by source identity,
input sample rate/channel/format, and output clock. It is not a global
long-lived converter cache: there is no shared queue lifetime to
invalidate when a panel or sound card disconnects. The temporary FIR
leader is an ordinary destination stream; if it disconnects, the next
source push selects a surviving destination without retaining pointers
to the removed one. Followers also mirror the FIR history and fractional
sample position (but not the convolution), so taking over the leader
does not reset the conversion clock. A source burst that resets the
leader's queue also resets the receiving queues. Conversion capture is
atomic under the producer engine lock, with thread-local scratch storage.

`rr_audio_engine_stats_t` exposes `shared_fir_batches` (actual
multi-subscriber FIR computations) and `shared_fir_reuses` (FIR results
consumed by a destination without reconverting). Run
`make test-audio-fanout` for a headless regression covering two 48 kHz
sinks, one 44.1 kHz sink, independent input trims, burst resets and
disconnects.

Limitations: the default 16 kHz-to-HQ resampler already shared by the
main RX/HQ bus is unchanged. Passive AF analyzer reductions and
independently created explicit Resampler blocks are not yet deduplicated
across unrelated producer events. A future graph-wide conversion planner
can share those only when source epoch, channel mapping and requested
latency agree.

## Restrictions still awaiting executor work

| Area | Existing limitation | Direction |
| --- | --- | --- |
| Non-mixer utility effects | Legacy processing loop receives 16 kHz mono | Add a rate/channel-aware processor callback and reusable format conversion, then accept negotiated formats. |
| Mono utility from stereo mixers | Current inline utility requests resolve a single source ID and assume mono | Define channel selection (L/R/mono fold-down) as typed connection metadata. Avoid implicit downmix unless the consumer declares it. |
| GTK drag rules | `routing_drag_target` contains kind-specific and source-ID checks | Derive candidates from typed-port descriptors and executor capabilities; keep only UX hit testing in GTK. |
| Typed PCM ports | Two fixed nonzero rate fields must currently match exactly | Represent accepted rate sets/negotiated PCM caps; unknown rate must stay pending instead of silently accepted as runnable. |
| Legacy source routes | `routing_source_can_feed_mix` still uses node role and names | Replace with published output type/rate/channel and destination capabilities after all executors use typed ports. |
| Server parity | Client utility model and SrvRouting execute via different engines | Share port compatibility and validation in librustyrig; delegate actual DSP adaptation to each executor. |

## Tests that should gate the next refactor

- Connect an AF viewer to either `rx.mix` or `hq.mix`, and preserve
  the existing speaker/recorder/resampler wires.
- Feed 16k mono, 16k stereo, 44.1k stereo, and 48k stereo S16LE to the
  viewer and verify one stable 16k analysis clock.
- Fan out one mixer output to two viewers; removing one should not affect
  the other or the mixer.
- Reject incompatible scalar/PCM connections, duplicate destination feeds
  to single-input processors, cycles, and unpermitted TX connections.
- Compare client and server port rules, including disabled and pending edges.

## Legacy executable-path audit — 2026-12-13

This section records code-inspected paths, rather than claiming runtime certification.

| Producer / sink | Current executor and decision point | Finding |
| --- | --- | --- |
| GTK/UI bell and RustyScript named sounds | `rrclient/ui.bell.c`, `rrclient/audio.c:audio_ui_sounds_push` | Graph source; no direct desktop beep fallback. |
| DCC peer RX | `rrclient/audio.c:dcc_pcm` -> `dcc.voice.N` -> `audio_local_rx_push_pcm` | Removed hidden `sink.client.dcc.*` workers. New sessions start muted and require graph wiring. |
| Decoder/network RX | `client_channel_pcm`, `client_rx_pcm` -> named streams in RX engine | Graph-owned ingress; no separate speaker callback. |
| Chat/room voice | `audio_local_rx_push_pcm_locked` -> `chat_engine` -> optional `chat.mix` edge | Separate chat mixer; primary speaker not implicitly selected for individual sources. |
| Script PCM, LV2, modem and soundboard | Producer IDs, engine/subscriber publication | Routing must be checked against typed graph edges, with TX/PTT authority remaining separate. |
| Main client speaker | `rx_sink_output` -> native/fwdsp device | Executable HQ sink callback. Graph snapshot currently synthesizes `hq.mix -> sink.client.dsp0` from device selection rather than an independently mutable sink-edge object. |
| Client 16k/HQ bridge | `rx_low_bus_output` -> `bus.rx16` in HQ engine | Single explicit graph-displayed SRC boundary, but executor callback is still hardwired. |
| Server physical capture / playback | `rrserver/media.c` host engines and `graph_sinks_submit` | Graph executor now mandatory; TX HQ output checks `execution_bound` and `playback_to_device`. |
| Server absent routing document | `librustyrig/audio.route.model.c:rr_audio_route_document_state` | Null document no longer enables legacy PCM routes. |
| Server configured custom hardware pipeline | `rrserver/media.c` rig-local fwdsp endpoints | Must still be reconciled into independent graph device blocks; legacy configuration handling remains. |

### Follow-up required before claiming complete removal

1. Replace the fixed client `rx_low_bus_output -> bus.rx16` handoff with an edge resolved from an executable graph snapshot; permit the UI to edit/tap its output without hidden conversion.
2. Make `hq.mix -> sink.client.dsp0` and secondary sink selection true graph edges instead of deriving an always-on primary edge from the configured playback device; disconnecting the last sink must produce silence.
3. Finish replacing server rig-local custom `fwdsp_audio_capture_start`/`fwdsp_audio_playback_start` compatibility recipes with graph-owned physical source/sink blocks. An engine-enabled process is not by itself proof of a fully graph-owned hardware endpoint.
4. Exercise graph deletion during active PCM, disconnected/default UI sounds, DCC connect/disconnect, server host-reconfiguration rollback, 16/HQ SRC fan-out and TX/PTT authorization in runtime tests.

Audit scope: inspected the core client audio engine and DCC, voice, soundboard and media files; server media, routing, direct-media and relay executors; and shared graph routing state. This is a source audit, not a completed headless compile or on-hardware audio validation.


### 2026-12-13 RX16/HQ bridge follow-up

The `rx.mix → rx16.resample → hq.mix` conversion is a real required
16k/HQ rate boundary. Its executable converter stream and the two visible
graph links now share the persisted `audio.graph.rx16.resample.connected`
state. The output callback checks the published connection before sending
samples to `bus.rx16`. Removing the connection flushes its prepared FIR
and queued PCM, and bridge traffic counters stop incrementing for an
unconnected path.

New graphs start with this initial connection auto-wired. Disconnecting
it is a deliberate graph operation exposed as a route change on
`rx16.resample` (`M` disconnect, `S` connect); normal device playback
selection is not permission to recreate it. Its input/output clocks
remain explicit, and no additional sample-rate conversion is hidden.

The HQ mixer-to-device/transport sink boundary remains a clocked sink
stage rather than a raw callback to an arbitrary device. This is
intentional, provided its sink membership is represented faithfully in
the graph.
