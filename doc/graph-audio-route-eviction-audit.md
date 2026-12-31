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
- **Implemented (unbuilt):** Removed the `audio.graph.room-transport.<uuid>.rx.route` reader/writer. The core derives direct L/R mixer subscriptions from persisted `audio.graph.saved-topology.v1` typed PCM wire intents for the stable room RX ID and the actual LQ/HQ mixer clock. On reconnect, the core applies that graph-derived mask without the Routing tab opening.
- **Implemented (unbuilt):** Room RX and SDR GUI mixer edits persist actual source-to-bus typed wire intents; source status is the Boolean MUTE gate rather than a source-route selector. Voice room mixers also consult the same wire topology.
- **Still outstanding:** The persisted graph-wire schema is currently saved by GTK; migrate its serialization/editing ownership into the headless/shared graph host so TUI and server have identical edit APIs. Graph-derived mixer subscriptions cover only *direct* source-to-mixer edges; downstream processor/switch paths must remain independent, not be shortcut by a synthetic direct mixer edge. Do not confuse transport attachment selection (which chooses an actual decoder feeding a UUID source) with user wire routing.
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

## TUI recovery batch (unbuilt)

- Core now exports `audio_graph_monitor_wire_set(source,bus,mask)`, editing only that pair of typed PCM wire intents in `audio.graph.saved-topology.v1`; no independent L/R/S/M setting is written.
- TUI graphical patchbay connects and disconnects SDR/room RX directly to LQ/HQ listening mixers through this shared API. L/R/Both/Mute keyboard shortcuts and Routing form actions use the same path (Mute here means *disconnect monitoring wires*, **not** assert the source MUTE pin).
- TUI Details now shows graph-derived mixer connectivity and independent Boolean source MUTE state.
- Mixer subscriptions on source registration and room reconnect are reconstructed in the audio core from saved typed wires even when GTK has not opened.
- The **full wire store/editor remains partly GTK-owned** for other signal families. TUI parity still needs typed pin/connection support for arbitrary processor chains, remote trunks, TUI offline ghost wires and server-owned routing graphs.
- Test: create SDR/room RX L and R connections in TUI, disconnect each lane, restart without GTK, open GTK and check connections persisted without duplication; verify actual source MUTE pin doesn't remove patch cables.

## Remaining eviction work

1. Move graph-wire serialization/editing ownership out of GTK into the shared graph host; core reconnection now uses persisted source-to-mixer typed wire intents, but other graph edge families still have GTK-specific reactivation paths.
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
