# Remaining implicit audio routing: eviction audit (v1.2.1-pre)

Status: **SDR duplicate route state and profile-name room route cache evicted on v1.2.1-pre; other sources pending**. This is an active implementation checklist, not a claim that all legacy route machinery is gone. Mixer engines remain graph execution backends.

## Finding

The client has graph-visible mixer blocks and typed ports, but *also* a parallel **route-selection state model** (single characters L/R/S/M) stored by source. This is not proof of a second audio callback path outside the graph. It **is** a second authority for mixer subscriptions, and is responsible for SDR status disagreeing with actual patchbay audio.

### SDR cleanup implemented (unbuilt / tester verification pending)

- Removed the `audio.graph.local-sdr.*.route` and `.route-hq` readers/writers and the `audio_local_sdr_route_for_rate`, `audio_local_sdr_save_route`, and `audio_local_sdr_publish_saved` helpers. Existing user graph wiring was **not** migrated or overwritten because it is already graph wiring.
- Removed implicit SDR mixer edges generated from route settings and phantom offline LQ wires. Real incompatible PCM links can still be marked inactive.
- Graph-wire intent editing now stores the actual SDR→mixer edge, deriving L/R from the connected wire instead of treating source MUTE as a channel route.
- The SDR engine mixer subscribes to L/R only as an executor for the graph's explicit wire intent. Live execution subscriptions are published back as *observed* graph edges; they are not separate persistent route preferences.
- SDR source MUTE status now reflects its Boolean graph mute control, not which mixer lane is connected. Clock-domain migration drops the old mixer subscription until compatible graph wires are reactivated.

**Critical follow-up:** Verify offline SDR slots preserve graph wiring, GUI reconnects the correct lane/mixer after restart, and reconnect works without opening the Routing tab. The current saved-wire reconciling code lives in the GTK editor; graph persistence and execution should ultimately be host-neutral for GTK/TUI/headless.

### Room RX follow-on (unbuilt / verification pending)

- Removed the obsolete **server-profile + room-name** `audio.graph.room-route.*` settings and process-local `room_routes` list. These were redundant with stable room UUID identity; existing graph wire records were not touched.
- Room control lookups now report the actually executing logical UUID transport route, not an offline profile-name preference.
- Connection-private `client-rx-N` decoder inputs cannot be directly connected to listening mixers by the old source route command. Only the selected logical `room.audio.<uuid>.rx` transport should be graph-routable; alternate decoders remain isolated.
- **Still outstanding:** The `audio.graph.room-transport.<uuid>.rx.route` persisted L/R/S/M setting and the GTK-owned wire reactivation must be replaced with host-neutral persisted typed graph edges before removing that final logical-room route preference. Do not confuse transport attachment selection (which chooses an actual decoder feeding a UUID source) with user wire routing.
- Regression checks: direct vs relayed connection, offline saved room wires, RX codec switch, 16 kHz/HQ buses, talkback opt-out, and private decoder isolation.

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

## Remaining eviction work

1. Move any outstanding graph-wire reconciliation owned by GTK into the shared graph host so the TUI, headless client and server activate the same saved edges.
2. Remove independent route preferences and execution decisions for room RX, microphone/TX, chat, playback, soundboard, utility source and device mixer families, replacing them with persisted typed wires. Do so in coherent source-specific groups, preserving PTT interlocks.
3. Eliminate legacy L/R/S/M *as a separate persisted source property* everywhere; it may remain an internal representation of a stereo mixer subscription **derived from wires**, never a second source of truth.
4. Confirm graph-only MUTE and monitor-gate semantics are consistent for all sources, including a disconnected source with an active PCM publisher.
5. Remove compatibility route command paths after all their GUI and script callers have been converted to graph wire operations.

## Tester checklist (user performs builds)

- SDR produces at HQ 44.1/48k, source reads Unmuted while PCM reaches graph sink; changing output switch selection changes sound without changing source mute state.
- Graph source routed simultaneously to L+R speaker pins and modem/AF waterfall; disconnect a single wire without affecting other consumers.
- Restart and disconnect/reconnect SDR: same block UUID and exact links; saved LQ and HQ links handled independently.
- Actual MUTE Boolean input gates audio with visible correct state.
- Deliberate 48k-to-16k explicit resampler works; mismatched direct connection remains visible/inactive.
- Room TX/PTT stays de-keyed on teardown, reload, invalid clock and wiring transitions.
