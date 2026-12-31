# Remaining implicit audio routing: eviction audit (v1.2.1-pre)

Status: **audit / migration required**. Do not delete mixer engines or change RX/TX routing blindly: several are the current execution backends for graph blocks.

## Finding

The client has graph-visible mixer blocks and typed ports, but *also* a parallel **route-selection state model** (single characters L/R/S/M) stored by source. This is not proof of a second audio callback path outside the graph. It **is** a second authority for mixer subscriptions, and is responsible for SDR status disagreeing with actual patchbay audio.

### SDR route state and synthetic edges

- `rrclient/audio.c:audio_local_sdr_route_for_rate()` reads `audio.graph.local-sdr.<source>.route` and `.route-hq` with implicit `M` fallback.
- `audio_local_rx_start_format_locked()` applies that state using `rr_audio_engine_route()` on stream registration/migration.
- `audio_set_output()` persists L/R/S/M and changes the engine's source-to-mixer subscription.
- `audio_graph_publish()` (SDR source inventory) constructs mixer channel links from the same saved route; `audio_local_sdr_publish_saved()` creates offline source/link placeholders from LQ settings.
- `audio_graph_deferred_sdr_snapshot()` adds inactive, visual-only LQ links for HQ sources and greys out downstream paths.
- `audio_streams()` assigns `stream->output` from route state; GTK translates `M` to a mute-like status, which incorrectly suggests the source's typed MUTE pin is asserted even when an explicit graph connection carries PCM.

### Other remaining source-to-mixer selectors (separate migrations)

- Room/remote RX route fields and `rr_audio_engine_route()` calls.
- Voice speaker/direct monitor route assignments.
- Decoder/UI sounds, recording playback, soundboard, script PCM, audio gates, output switch and utility PCM route assignments.
- Primary/secondary microphone/TX route assignments. **PTT and transmit interlocks must be preserved.**
- The named `HQ_BUS_LEGACY_ID` bridge remains as an actual graph-controlled converter edge. Its name alone is not evidence of a bypass.

## Target contract

1. Audio source blocks publish PCM regardless of whether they are connected to a listening sink. A source's MUTE status represents its *actual Boolean MUTE control only*, not the absence of a mixer subscription.
2. Only explicit persisted graph wires (including channel mask / pin, signal type and rate) determine who receives PCM. Mixer blocks remain valid graph processors/sinks.
3. GUI shortcuts/dropdowns for L/R/S/M, if retained, **edit those wires** transactionally; they do not write a second source route key or call a separate routing selector.
4. Disconnected sources keep stable block/port identity and wiring; no automatic LQ/HQ resampling; show invalid clock edges dashed red.
5. Offline wires remain visible, but visual-only synthetic links cannot be mistaken for executable connections.
6. Modem taps, FX, recording, chat, TUI and headless hosts share the same graph semantics.

## Safe migration order

1. **SDR:** inventory every reader/writer of `audio.graph.local-sdr.*.route*`. Define graph-edge persistence for former direct monitor L/R/S subscriptions. Import existing saved preferences **once**, without overwriting already-edited graph wires. Do not force defaults to 'S' or silently create listening paths.
2. Reconcile engine mixer subscriptions from the committed graph wire set on connect, disconnect, source clock change and restart; do not drive them from route letters. Keep subscriptions present for downstream explicit taps regardless of monitor routing.
3. Remove the SDR route keys, `audio_local_sdr_save_route`, `audio_local_sdr_route_for_rate`, `audio_local_sdr_publish_saved`, and the synthetic inactive-LQ snapshot logic once the graph reconciler handles active/offline wires.
4. Make node status reflect actual MUTE control plus source health; display `Unconnected` separately when no outbound wire exists.
5. Repeat by functional group for remote RX, microphones, chat/playback, and utility source routes. Do not remove `rr_audio_engine_route()` wholesale before moving its mixer execution semantics into the graph executor.

## Tester checklist (user performs builds)

- SDR produces at HQ 44.1/48k, source reads Unmuted while PCM reaches graph sink; changing output switch selection changes sound without changing source mute state.
- Graph source routed simultaneously to L+R speaker pins and modem/AF waterfall; disconnect a single wire without affecting other consumers.
- Restart and disconnect/reconnect SDR: same block UUID and exact links; saved LQ and HQ links handled independently.
- Actual MUTE Boolean input gates audio with visible correct state.
- Deliberate 48k-to-16k explicit resampler works; mismatched direct connection remains visible/inactive.
- Room TX/PTT stays de-keyed on teardown, reload, invalid clock and wiring transitions.
