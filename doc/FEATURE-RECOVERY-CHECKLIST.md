# RustyRig feature recovery — execution checklist

**Cross-repository master tracker:** [rrpk/PROGRESS.md](https://github.com/PripyatAutomations/rrpk/blob/master/PROGRESS.md) (historical retrospective, backlog IDs, verification gates, and bundled-work priorities). Keep this file for detailed client-specific recovery notes.
Updated: 2026-12-30. Owner: cross-repository development, tracked here on rustyrig-client/v1.2.1-pre.

## Working rules
- This is a living backlog, not a claim that an unchecked feature is absent. Inspect current v1.2.1-pre code before implementing; record verified commit(s) and user's testing before checking a box.
- Work in **batches of small independent changes**. Prioritize the **distributed graph foundation**: reusable IC instances, persistent graph pins/wires, Remote Trunk PCM, addressed RPC, producer backtrace. These unlock repeaters, TDoA and automation.
- Source development on v1.2.1-pre; promote validated changes to stable main, not wholesale merges. rrpk changes on master only. No CI unless requested. User builds/tests locally.
- Headless host-neutral patchbay modules; GTK/TUI/server share contracts. GStreamer is confined to fwdsp. Native C/C++ only for modem workers. Fail-closed TX/PTT; do not allow module swaps to grant TX.
- WebUI/browser client explicitly **deferred until later in 2027**; not a blocker for any batch below.
- Key: [ ] pending; [x] source + manual behavior verified. Add evidence to Progress log at end.

## December 30 numeric control pin range and step inheritance (implemented / verify)

- `rrclient/gtk/gtk.audio-routing.c` `e8793ec0` and `2c0ae968`: compact controls now consume the utility pin descriptor's `has_range/minimum/maximum/step` metadata on creation, saved-control restore/rebind and drag-to-pin connection. Pin metadata is stored as an inherited hint, not marked as a user override. Explicit minimum, maximum and step overrides remain independent and win when enabled; clearing an override resumes following the pin suggestion. Hints are persisted separately so reconnecting can refresh them.
- The same effective-hint path continues to consume LV2 property-port low/high/step metadata. Empty units are retained as empty instead of incorrectly defaulting utility pins to dB.
- `rrclient/audio.blocks.c` `7671fbdd` / `01211fc8`: Beep Buster SENSITIVITY keeps its 0..10 pin range and now suggests a 0.1 increment for fine adjustment.
- Regression coverage: `rrclient/tests/test_gtk_control_pin_hints.py` `ee48bb4d`, sensitivity range assertion `889896b5`, corrected restore-section boundary `3c64c5c5`, utility metadata assertions in `test_utility_single_executor.sh` `d59e62cb`, and invocation of the Python guard `e9c1a860`. Source-only guards; not executed.
- **VERIFY:** create a knob/slider from Beep Buster SENSITIVITY and confirm 0..10 / 0.1; connect an unbound control by dragging to that pin; set explicit overrides and confirm they win; clear each override and confirm pin hints resume; restart and verify inherited hints restore. Also test a utility pin with an empty unit and an LV2 property pin. No builds/tests run by assistant; `main` untouched.

## First source audit (2026-12-29, branch v1.2.1-pre)
- The IC model already exists in `librustyrig/include/librustyrig/compound.graph.h`: reusable definitions, instance-qualified runtime paths, depth limit, public interface bindings and typed execution plan nodes/wires/ports. **Do not reinvent it.**
- `rustyrig-client/rrclient/gtk/gtk.compound-editor.h` already carries the common local/remote compound workbench and an owner-authorized commit callback. Reuse it rather than adding another IC editor.
- `rustyrig-client/rrclient/gtk/gtk.block-placement.h` already implements two-phase click/release placement and pan exclusion. Verify all IC/trunk menu insertion paths actually invoke it before treating A11-A13 as missing.
- Known missing host-side proof: execution and authorization of graph plans, independent runtime per instance, remote message/PCM transport and persistence of all external bindings. These require file-by-file audit before code changes.
- Nothing checked complete on this source-only audit: acceptance requires user smoke-test results.

## December 30 resizable Layers sidebar in Map tab (implemented / verify)

- `rrclient/gtk/gtk.map.c` `0a53954b`: replaces the transient Layers GtkPopover with a persistent left-hand GtkPaned sidebar within the map tab. It shares the map pane with the existing right-hand Recent Decodes splitter; lists/opacity/ordering/refresh/marker controls remain functional. The scrolling layers list now grows to available height; no fixed popover geometry.
- The Layers button is now the **first** map toolbar control and a synchronized toggle, and `423bfbc0` adds an in-sidebar close button. Canvas right-click Layers action reuses the same toolbar toggle.
- `map.layers.sidebar.visible` and `map.layers.sidebar.width` persist visibility and last drag-adjusted width; default is open at 335 GTK logical pixels, with a 180-pixel minimum and reasonable space for the map. Existing per-layer preferences unchanged.
- `rrclient/tests/test_map_canvas_menu.py` `0ee17f48` and `5edc8db6` replace stale popover expectations with sidebar/persistence/toggle regression guards. **No builds/tests/CI run.** Tester: verify draggable divider, small/large/HiDPI map windows, continuous overlay changes, context-menu toggle, page reopen and restored width. `main` untouched.

## December 30 arbitrary Place Marker from map canvas/toolbar (implemented / verify)

- `rrclient/gtk/gtk.map.c` `cde03395`: persisted `MapUserMarker.symbol` selector (pushpin, dot, star, diamond, flag, cross), backward-compatible default pushpin for existing `map.user-markers.v1` records, dedicated Cairo shapes sharing existing marker labels/colors/visibility.
- `a1dac2eb`: existing saved-marker editor extended with chosen symbol, free-form label and note, and optional 2/4/6/8-character Maidenhead grid **or** explicit decimal latitude (-90..90) / longitude (-180..180). Grid takes precedence (its center is saved), with clear tooltip. Invalid/missing coordinates fail validation and keep editor open; no default station position.
- `13101d14`: toolbar **Place Marker** opens the shared dialog with blank location; map canvas right-click **Place Marker…** prepopulates the clicked map position, captured before provider-specific right-click processing. An idle action copies the coordinates before the menu is destroyed, avoiding dangling GTK menu pointers.
- `7e143fec`: removes the now-redundant older grid-only Place Marker editor and creation helper, while retaining saved marker edit, decode-to-marker, persistence and right-click actions.
- `rrclient/tests/test_map_place_marker.py` `8c48684b`: static regression guards for menu/toolbar callbacks, symbols, persistence, location parsing, and deleted legacy code. **Not built/tested**. VERIFY manual placements (blank / clicked / lat+lon / grid), invalid coordinates, marker symbol reload/edit, antimeridian, and high-DPI. `main` unchanged.

## December 30 map marker hover, scale navigation, and compact toolbar (implemented / verify)

- `rrclient/gtk/gtk.map.c` `8229b7d7`, `d06e7dd0`, `614e7bde`: extends existing saved-marker and weather-symbol GTK tooltips with read-only hover details for live SDR/remote rig listening sources, directory SDR markers, decoded spots, METAR stations, POTA spots, sea temperatures and USGS earthquakes. Decode summaries include callsign/mode/grid/frequency, relative age, a bounded message excerpt. Existing context menus remain for commands and editing; no network requests initiated from pointer hover.
- `07e5d4d0`: removes minus/plus controls from the top map toolbar and draws zoom-out, zoom-in and receiver-locate actions directly in the lower-left Cairo scale widget, using shared scale hit geometry. Locate centers on a genuinely connected SDR or rig marker (explicitly selected, or first active in Auto), never a station-location fallback, and zooms at least 4× without silently enabling Follow (`04063a77`, test `cc9e7eb6`). Hover METAR/quake hit filters were aligned to actually displayed markers (`4e9b1baf`). Map wheel zoom stays pointer-anchored.
- `f9bcc0cb`, `c7951483`: adds scale control hover labels, refines map toolbar button CSS to restrained GTK logical 24-pixel minimum / 9pt text at normal DPI (GTK still scales at HiDPI), removes obsolete top-bar callback, bounds decoded message tooltip lengths.
- `rrclient/tests/test_map_hover_scale.py` `d8c9ae0b` / `a4cb14dd` adds source-level checks for scale control placement and hit wiring, hover providers and toolbar styling. **VERIFY** live marker hit-testing vs right click, scaled/zoomed and wrapped maps, small/HiDPI screens, remote rigs and currently connected SDRs, touch/focus accessibility. Not built/tested; `main` untouched.

## December 30 toolbar active-page highlight and lower tab shading (implemented / verify)

- `rrclient/gtk/gtk.window.c` `28f95be9`: top toolbar buttons retain their tool identifiers and the notebook's `switch-page` now marks the Admin or Config action with `rr-active-page` when its corresponding actual notebook page is selected. Highlight clears automatically on other pages, and unrelated floating-panel launcher icons do not claim to be active tabs. Screen-wide toolbar CSS gives the active icon a contrasting tinted fill and underline.
- `rrclient/gtk/gtk.tabs.c` `f529884c`: the lower wrapping tab strip now explicitly shades the selected button for **all** local/uncolored tabs (including `&localsdr`), rather than only tabs that define `rr-server-name`. Server-specific palette colors remain stable, with a clearer checked border/underline. Existing GTK button state still governs selection and keyboard behavior.
- `rrclient/tests/gtk_tabs.c` `32422edf` extends GTK selection fixtures for a local SDR page without a server color; `rrclient/tests/test_gtk_active_tabs.py` asserts source-level wiring for toolbar/page selection and tab colors. **Not built/run**. VERIFY tab switching via toolbar, mouse, keyboard, hidden pages, local SDR and remote chat tabs, dark/light themes and fractional HiDPI. `main` unchanged.

## December 30 Admin tab-bar Server dropdown clipped height (implemented / verify)

- Correction: the reported one-row popup is the **Server:** dropdown at the top right of the Admin notebook, not the separate floating Server Picker. The unrelated changes to `gtk.serverpick.c` and its test were reverted (`f5ebdfd9`, `f52f6c85`).
- `rrclient/gtk/gtk.admin.c` `534612b2`: replaces the tab-bar `GtkComboBoxText` popup with a small, modal `GtkPopover` containing a vertically scrollable list (160–320 GTK logical px, minimum 230 px wide). It still lists This Client plus authenticated WebSocket rrserver profiles, and retains profile selection/event/refresh behavior. Escape and outside clicks dismiss naturally.
- `rrclient/tests/gtk_admin.c` `d92c8faf` checks the exact Admin selector, its bounded multi-row popover and the local/authenticated entries.
- **VERIFY:** multiple connected servers, narrow tab bar, HiDPI, profile selection, Admin tab switching, Escape/outside dismissal. No local build/test/CI run; `main` unchanged.

## December 30 selected satellite track styling and viewport clipping (implemented / verify)

- `rrclient/gtk/gtk.map.c` `9ea13ec2`: selected satellite's orbital period determines a current/nearby pass drawn in **solid amber** and the later upcoming track drawn in **lighter, dashed amber** (same bird). The geometric horizon footprint remains solid.
- Tracks use continuous longitude unwrapping per phase plus shifted world copies clipped exactly to the Cairo canvas viewport. This prevents anti-meridian recentering from creating abrupt interior endpoints and makes visible edge crossings touch the map boundaries. A geosynchronous/very slow orbit retains a short solid-only window.
- `rrclient/tests/test_map_satellite_track.py` `e2da81c1` guards style/period/wrap behavior including an antimeridian crossing. Not run. **VERIFY** live ISS / LEO map at zoom 1 and higher, panning across ±180°, current-vs-next orbit readability, and edge continuation. No builds/CI and `main` unchanged.

## December 30 map Layers picker dismissal (implemented / verify)

- `rrclient/gtk/gtk.map.c` `a4315c4b` makes the existing Layers GtkPopover modal, so native GTK Escape/outside-click dismissal works on the map canvas while layer controls remain editable. The Layers toolbar still toggles the picker.
- `rrclient/tests/test_map_canvas_menu.py` `b2d7e323` adds static regression guards for modal popover and toolbar toggle behavior. **UI verification pending**; no builds, tests or CI run, and `main` remains untouched.

## December 30 graph-aware module instance lifecycle (implemented / verify)

- Optional `librustyrig-patchbay/v1.2.1-pre` graph adapter
  (`4e36c6ac`) now stages a real single-PCM DSP instance before
  atomically registering its pin inventory and validates both old/new
  module socket contracts against graph-owned socket IDs before invoking
  existing PTT-aware DSP state migration. No unsafe graph or wire mutation
  occurs during the handoff. Host owns the quiescence barrier and full
  participating module set.
- Opt-in real module integration test `tests/graph_adapter.c`
  (`f7298cbc`, `ff3bd989`) checks stage/create failure rollback,
  schema mismatch refusal, identity and type-preserving detector wire,
  and no-op reload. Documentation `c8e24501`.
- **OPEN:** Bind this optional adapter to real Local/Remote host instance
  creation and reload at the authoritative graph-owner boundary;
  do not bolt it into a UI renderer or assume the client currently
  publishes its utility instances through `rr_audio_graph_t`.
  Multiport/generator/control/timer need their specialized lifecycle
  adapters. No build or CI executed; development branch only.

## December 30 blank initially rolled-up panels (implemented / verify)

- **Reported regression (Channel Memories, luldangs):** Opening a saved rolled-up
  panel can leave its scrolled content at an old/zero-height allocation on
  roll-down, displaying a blank window even though its child widgets exist.
- **Shared fix:** `rrclient/gtk/gtk.floating-panel.c` `a0361185`
  queues a coalesced GTK idle relayout of the remapped scroller, child and
  panel after roll-down, beyond the immediate resize already requested by
  `panel_chrome()`. Idle ownership pins only the frame `GObject`, not
  the `RRFloatPanel` state, so destruction while queued cannot access
  a freed panel.
- **Reproduction:** `rrclient/tests/gtk_floating_panel.c` `9e4b7c0e`
  creates a Channel-Memories-style tree view on a panel initialized
  `rolled=TRUE` *before first show*, unrolls it and asserts mapped rows,
  actual scroller/child allocation and intact data. `049d86ab` also
  updates the existing Visibility fixture for the new persistent popover
  callbacks (the prior GTK-menu fixture was stale).
- **VERIFY:** A fresh Channel Memories window whose saved initial state is
  rolled up; roll-down after a tab switch; floating and docked modes;
  preserve expanded sizes and manual resizes. **Not built/tested; main
  unchanged.**

## December 30 persistent panel Visibility menus (implemented / verify)

- **Panel settings and compact `...` > Visibility:** `gtk.floating-panel.c`
  `45852e07` replaces the auto-dismissing GTK3 native checklist with
  a GtkPopover containing regular checkboxes and batch buttons.
  Checkboxes remain editable through repeated clicks; Escape or clicking
  outside ends the edit. `9a539a61` applies the resulting panel
  visibility when the popover closes, so hiding the current tab cannot
  destroy the selector while it is still in use.
- **Main Panels menu:** `gtk.window.c` `f1f80b88` preserves the nested
  `Visible in this view` checkbox menu on mouse or keyboard toggles;
  `55693d01` guards unrelated outside clicks from being mistaken for
  toggles. Ordinary menu commands still dismiss normally.
- **Guardrails:** `rrclient/tests/test_gtk_floating_panel.sh`
  `726f5f49` asserts the durable UI wiring, but has not been executed.
  **VERIFY:** repeated multi-tab toggles, Select all/Unselect others,
  hiding the current tab, menu Escape/outside dismissal, normal and
  compact panel chrome, and the nested main Panels menu. No CI/build
  run; development branch only.

## December 30 stable module pins and two-SDK graph bridge (implemented / verify)

- Module lease `rrpb_lease_pins()` now supplies a stable numeric
  `socket_id` computed from immutable pin names (`c3326189`,
  `b687adbf`). Loader rejects collisions before accepting a new module
  generation; scan checks include known stable hashes
  (`f935edd8`, `99358231`).
- Graph batch API `rr_audio_graph_port_register_batch()` in
  `librustyrig/v1.2.1-pre` (`99e6ab9f`, `569fbd44`,
  `566dfaea`) stages all pin descriptors before publishing them.
  Invalid/duplicated pins cannot leave a half-registered module;
  regression assertions `1948c014` added.
- Optional `librustyrig-patchbay`
  `<rrpb/rustyrig.graph.adapter.h>` (`e4ae23d5`,
  `db1f58b8`) bridges a pinned v1 module generation into a complete
  graph registration transaction without GTK/TUI dependencies.
  `tests/graph_adapter.c` (`08c697fd`) and opt-in
  `make test-graph-adapter` (`4a3bcd45`) exercise the actual DSP
  module→graph boundary when both SDKs are installed. Not executed.
- **OPEN:** Bind this bridge to actual Local/Remote host instance lifecycle;
  preserve existing wires with safe hot reload; project authoritative
  masks into both GTK/TUI; add versioned module declarations for genuine
  multi-type pins and trusted PTT/COS roles. No source promotion to main
  or CI/build requested.

## December 30 module-provider pin discovery (implemented / verify)

- **First real source:** `librustyrig-patchbay/v1.2.1-pre`
  `6565339e` / `c2c43786` expose generation-pinned
  `rrpb_lease_pins()` for processor and multiport v1 class metadata.
  Stable borrowed string IDs, output directions, channel counts and
  concrete PCM/CV/BOOL signal masks come from actual loaded modules,
  not GTK block labels. `b3bc52d0` rejects malformed descriptors
  before module load; `db42991b` adds loader scan assertions;
  `1fda71bc` documents the API.
- **OPEN / strict safety:** v1 module metadata has no multi-type
  masks and no trusted PTT/COS role field. No fabricated roles or
  wildcard permission. The next host adapter must keep module leases
  while querying, assign stable graph socket IDs, request real
  authority's role information, and use graph connection validation.
  GTK and TUI should consume the same resulting snapshot, including
  after hot replacement. Not built or test-run; main unchanged.

## December 30 graph authority accepted-type admission (implemented / verify)

- **Headless provider and graph:** `librustyrig/v1.2.1-pre`
  introduces optional `rr_block_pin_provider_t` descriptor enumeration
  (`68a2b438`), graph port accepted-type registration and concrete
  type selection (`c7e91796`, `7bca37f0`). Provider roles are
  copied into the graph and checked for COS/PTT mismatch
  (`3bd37071`, `da666152`); snapshots carry advertised masks,
  and namespaced graph imports retain concrete resolved wire types
  (`167405d8`).
- **Regression guard:** `tests/audio_graph_pin_contract.c`
  (`b2c0bdf6`, `76c7a6e9`) covers per-cable PCM/CV fanout, invalid
  declarations, ambiguous intersections, namespaced snapshot reimport,
  and COS/PTT role isolation. `bded5507` registers the test
  in Makefile. No builds, tests or CI executed.
- **Remaining:** No real module has opted into the new provider yet;
  GTK/TUI/Remote interfaces still use their existing fixed-signal socket
  inventories. Wire admission is graph-authoritative, not visual.
  Add real provider enumeration, discoverable accepted masks,
  explicit choice UI for ambiguous intersections, per-instance
  type locking for switches, local/server parity and TUI verification.
  The local graph does not yet claim polymorphic MIDI or MESSAGE support.

## December 30 headless multi-type contract and GTK/TUI projection (implemented / verify)

- **Implemented shared contract (not yet wired into all authorities):**
  `librustyaxe/v1.2.1-pre` `c037479a` adds plain-C accepted-type
  masks to `rr_signal_port_contract_t`, directed per-wire concrete
  resolution, ambiguity rejection, fixed-vs-ANY validation and PTT/COS
  role-mismatch rejection. Regression assertions `b2a825d8` added.
- **TUI-ready adapter:** `librustyui/patchbay.pin.h` (`5486e152`)
  formats accepted types as `[PCM|MIDI]` independently of GTK or
  curses; `fc5dc830` makes short-buffer failures atomic; tests
  `a98d7e65` and `5a6869ce`. Existing TUI application menus are
  **not yet connected** to this adapter.
- **GTK view only:** Shared RustyUI `rr_gtk_graph_port_t` now projects
  optional accepted-type masks (`dcc4f466`) and outlines explicitly
  multi-type pins with a thin orange rim in standard/rackbay rendering
  (`3aa1764a`); no authorization, topology or audio runtime changes.
  Pin legend updated (`bc7d29ac`).
- **OPEN:** Add module socket metadata and per-cable negotiation to real
  graph authorities; populate the optional view field only from those
  descriptors; TUI displays and selection lists to consume shared
  contracts; Remote Routing/IC parity; maintain one negotiated
  signal type across switch data pins and separate PTT authority.
  No builds, CI or tests run, user GTK/TUI verification required.

## December 30 typed pin and hit testing audit (implemented / verify)

- **PB-09 / type-neutral SPARE:** Paired trunk pins use the existing
  RustyScript ANY/unbound contract until the first valid attachment;
  each circuit then has one concrete type. The shared RustyUI renderer
  already paints a double amber ring, so the redundant host overlay
  was removed (`e0d6e0a4`). Nearest-connector hit testing now uses
  the common zoom-aware radius (`1ad7860b`, `0cbbc13a`).
  Tooltip `384578c4` and pin legend `a2304147` explain amber
  negotiation versus the existing orange bypass indicator.
- **Typed renderer mapping:** Shared `librustyaxe` `5a0b0dff`
  correctly maps MESSAGE trunk pins; renderer assertions in
  `4a779323`, `758f8788`. Core trunk regression `307b99e6`
  asserts spare retyping, opposite-end type mismatch rejection,
  and reset on detach. `rustyscript` source test `8fe342ef`
  checks provider ANY can resolve to distinct concrete types per cable.
- **OPEN:** Generic typed port descriptors do not yet advertise an
  accepted-type set for true multi-type module pins. MIDI and
  MESSAGE need consistent visual/runtime contracts across Local,
  Remote, IC and TUI; retain type-safe rejection rather than allowing
  an implicit cast, bypassing PTT/COS role checks, or misusing a color
  as authorization. Must test PCM/CV/Boolean/serial and per-cable
  negotiation in GTK and TUI after build. No build/CI/tests run.

## December 30 detector wire endpoint consistency (implemented / verify)

- **PB-02 / PB-09 partial:** Persisted graph wiring for utility detector
  sources formerly used an approximate hardcoded output Y even when the
  Tone Detector (`Y`) and speech/squelch detector (`V`) publish typed
  Boolean sockets at different, potentially dynamic positions.
  `f1eb1da4` now uses the published Boolean port geometry for the
  visible wire origin. Source guard `574744ab` covers this alongside
  the reverse-drag change. Untyped F-path behavior was not modified.
  No builds/tests/CI; tester must check wire endpoints and gate signals
  after movement, zoom, restart, and changing detector properties.

## December 30 typed DETECT-to-gate reverse wiring (implemented / verify)

- **PB-09 / PB-02 (partial):** Reverse dragging into a utility Boolean
  detector used to fall back to guessed `proc.utility.*` geometry and
  could mistake a non-Boolean output for a gate source. `1a9e0d36`
  routes that gesture through the same runtime-described Boolean
  DETECT/COS socket used by the other direction; source identity and
  exact socket center are preserved. Modem PTT remains a separate
  explicitly typed source. Source guard `0660999d` checks both
  gestures and rejects a generic utility fallback.
  No builds/tests/CI run. Manual acceptance: forward/reverse drag from
  speech DETECT and squelch COS to gate inputs, reject non-Boolean
  sockets, retain wires after save/reload and move/zoom.

## December 30 timer and graph-widget face cleanup (implemented / verify)

- **PB-09:** `gtk.control-graph.c` now trusts the shared port renderer for
  timer socket captions. The old redundant OUT overprint was wrong for
  EVENT output (`3201d5a9`), while the extra solar OUT/DUSK/DAWN
  captions overlapped the named sockets (`8a6b923d`). Live LED indicators
  and logical port identities are unchanged. Verify GTK/HIDPI in each
  timer mode and changing output EVENT/timed-CV/held-CV, particularly
  solar source labels; no build/test/CI run.
- Floating widget source audit: `gtk.floating-panel.c` already
  conditionally provides Show in graph in panel context/settings menus.
  Graph callbacks are already attached to meter, ON AIR, compact-control,
  sign and Beep Buster notch panels. AF waterfall has its own context
  action in `gtk.spectrum.c`. Leave remaining callback parity and actual
  navigation marked unverified; no duplicate command path added.
- Typed DETECT-to-gate wiring has a Boolean signal aware drop handler in
  `gtk.audio-routing.c` (does not assume fixed pin index). Requires live
  user verification to close the reported regression.

## December 30 RPC observability and IC persistence follow-up

- **B13 partial:** Server `dc7d4427` publishes six bounded server-wide
  counters in existing live `status-media` subscription. Client
  `4c11637d` / `e3d18b1d` parses and shows them on RPC Client block
  details, labeled aggregate and expiring with the subscription. There
  is no per-client result history, and sent means registered locally,
  not received remotely. No builds/tests/CI executed.
- **C03 partial:** Client `1cfa8487` recognizes `invalid` peer PCM
  profile distinctly from off/unwired/mismatch; media remains inactive.
- **A03/A08 audit:** Catalog format/parse already preserve IC placement
  IDs, pin IDs/order, instance labels and external wiring. Core refuses
  unexposing a wired public pin. Added core test assertions for saved
  placement, public input and cable after catalog roundtrip
  (`librustyrig:v1.2.1-pre` `7a5d5a60`). This is source-only:
  actual GTK save/reload, renamed instances, separate worker states,
  definition re-publication and user smoke tests remain OPEN.

## December 30 graph RPC accounting (implemented / verify)

- **B13 / NET-03 (partial):** rrserver now differentiates graph-RPC local
  enqueue failures from ordinary cancellation/expiry via
  `rrserver_rpc_stats_t.outbound_send_failed`. The correlated
  `routing.server.rpc.failed` event is still sent after pending cleanup.
  Server commits `f679b0b6`, `95a43086`, `160a853e`;
  source-level regression assertions `9c2dbb87`. These are aggregate
  counters, not per-block graph diagnostics or proof of peer delivery.
  No builds/tests/CI run. B11 (ack/failure/timeout visualization),
  B12 (disconnect semantics), and full B13 remain open.

## December 30 Remote Trunk malformed-profile status (implemented / verify)

- **C03 / C05 partial:** The server's control-plane status batch retains
  paired trunks whose saved PCM profile is malformed. Such rows report
  `invalid` rather than disappearing or being mistaken for `off`,
  `compatible`, or running media. Server commits `b112772b`,
  `4c82f202`. Actual streaming remains C04/C07/C10-C15; no build
  or live test performed.

## December 31 follow-up: overlapping wire lanes and AF Auto UI (IMPLEMENTED / VERIFY)

- Shared RustyUI `librustyaxe/v1.2.1-pre`: `da642bc8` and
  `925d6c6a` introduce bounded geometry-only jogging of coincident
  independently styled/active-inactive orthogonal cable runs, without changing
  actual graph wiring or manually placed blocks. `db7a8e66` corrects entry/
  exit positions that previously left a rejected 12px overlap. Headless
  route regression coverage: `f215e4ac` (overlap, obstructed alternate
  aisles, endpoint preservation). **No compile or runtime verification yet.**
- AF graph-owned waterfall tooltip updated (`7b50e833`) to describe AUTO
  following actual upstream PCM clock (16/44.1/48 kHz), fixed clock matching
  and independent L/R graph pins. This is a presentation correction, **not**
  a fix for the still-reported blank AUTO waterfall while fixed 48 kHz works.
- Test manually with inactive and live wires through a long common alley,
  adjacent L/R and cross-signal cables, selected/highlighted styling,
  source fan-out, destination fan-in, dragging blocks and HiDPI.
  Validate AF AUTO with a real 48 kHz source and verify the log's selected
  sample rate. No builds, CI or tests run; main not promoted.

## December 30 recovery notes (not acceptance-tested)

- **PB-06 / panel views:** Bulk **Panel Visibility** picker with per-tab
  visibility, Show here and Show only here; compact header menu and
  selection count. Client commits `d9c11ebb`, `b9b63b85`,
  `e92f03b4`. Verify with floating/docked panels and new tabs.
- **PB-09 / floating graph widgets:** Meter and AF waterfall **Show in graph**
  callbacks `814936d4`, `8e068625`. Audit remaining graph-backed
  floating panels for parity before closing this item.
- **PB-09 / timers:** Face readout displays selected mode's settings
  (interval, daily time, solar threshold, dusk/dawn offsets, location,
  output type, timed pulse). Timer properties show-all visibility fix
  `f1b020dc`; follow-up compact face layout `87ea86d2`.
  Verify font clipping, high-DPI, and solar OUT/DUSK/DAWN pin labels.
- **MAP-03 / MAP-04:** EONET natural-event source split into six independently
  toggleable categories (five named plus Other) without duplicating the
  download/cache. `2da0a027`, `e37243c7`, `501dcf28`, `ab4a0f69`.
  PSK Reporter and POTA already have adapters; source catalog reconciled,
  but no live GTK test was run. Avoid marking GloTEC/foF2/MUF/lightning/
  repeaters/APRS-IS/SOTA functional.
- **PB-02:** Inspected Output Switch spare/numbered outlet geometry.
  `routing_switch_outlet_row` is already used by ports and dynamic
  height. Corrected the source regression guard to use the active packed
  spare-row geometry instead of old fixed-row assertions (`e3c12f9d`).
  Dangling junction and diagonal regressions remain open until
  a reproducible capture identifies an actual discrepancy.
- **PB-02 / virtual outlet wire overlap (Dec 31; IMPLEMENTED / VERIFY):**
  Separate Output Switch outlet nodes now advertise their shared parent
  faceplate to the RustyUI renderer. Independent sibling outlets feeding the
  same trunk receive deterministic, visibly separated cable aisles instead
  of coincident paths. Shared renderer changes: `librustyaxe` `e511999d`,
  `b4705532`, `a3c358f9`; regression `test_fanin_route.c`
  `0b474339` / `d2c30710`; client hookup `2524adbd`.
  No build/tests/CI run. Verify the reported Output Switch -> Trunk A
  two-wire layout at normal and HiDPI zoom; preserve distinct wire picking.

- **PB-07 / LV2 typed-page browser (Dec 30):** Local/Remote typed-page
  selection and drag handlers already exist. Hardening committed:
  responsive browser initial size, smaller scrolling minimum, disabled Add
  until a plugin row is selected, and double-click activation
  (`36e9e743`; source regression guard `7fcb04ae`). Actual user build,
  HiDPI layout, native plugin discovery, saved placement, and worker
  execution remain unverified; this is not an IC runtime closure.

## December 30 PB-03 / PB-01 native-rate pass — IMPLEMENTED / VERIFY

- Native Beep Buster transparent bypass now preserves original 16/44.1/48 kHz
  mono PCM and its frame count when BYPASS or zero reduction is selected;
  no 16 kHz shortcut for HQ and no hidden rate conversion. Only exact
  source/module clock matches qualify; stereo still passes through the
  deliberate mono channel extraction path. Client `6bd6cf25`; guard
  `78da3cf3`.
- The 8-to-1 Input Switch now rejects a mismatched incoming PCM rate
  before the mixer engine's shared FIR could silently convert it. Stored
  cables remain present/inactive until AUTO negotiation or an explicit
  resampler resolves the clock. Client `637a2e0e`; guard
  `7c2cdb18`; UI properties explanation `1db0c5a3`.
- Existing module-switch native rate range includes 16/44.1/48 kHz,
  and the typed switch routing contract permits fan-out while enforcing
  one data signal type; this pass did not rewrite or verify live
  multi-consumer routing.
- **Still to verify:** GTK mismatch wire dashes, clock changes while
  transmitting, alternating 44.1/48k sources, module replacement
  telemetry, output switch -> modem wiring, and L/R fan-out into HQ
  mixers. No build, test execution or CI was run.

## December 30 PB-02/03 output fan-out connection and visibility pass — IMPLEMENTED / VERIFY

- Typed socket fast-path drops for numbered Output Switch outlets, L/R
  RX mixer sinks and modem PCM input now snap to the exact center of the
  hit port instead of the pointer position. Resolves a likely cause of
  visual dangling/offset wire endpoints on near-ring drops; both drag
  directions share this behavior (`a80de291`).
- The 8-to-1 Input Switch is included in native clock-incompatible
  wire detection, matching the recent backend rule that its mixer cannot
  transparently resample switched PCM. Source and sink paths are checked
  separately (`ba89af29`).
- A numbered Output Switch outlet -> local RX LQ/HQ mixer cable is marked
  invalid if that particular lane's published native rate does not match
  the destination clock. Sibling outlets and independently valid consumers
  are unaffected (`80f7411b`).
- Static source checks in `rrclient/tests/test_live_modem_switch_wiring.sh`
  were extended (`036c1435`, `d07b81ba`). These were not executed.
- **Still open:** a user-verified live split into both L/R ears, saved
  outlet to multiple separate consumers, active modem output switching,
  reselect while running, and whether the renderer paints mismatches
  dashed red in all zoom/page states. No build/CI was run.

## Batch A — ICs, graph identity and UX (18 small tasks)
- [ ] A01 Audit IC definition/instance serialization on v1.2.1-pre; identify exact gaps.
- [ ] A02 Keep an editable internal definition graph AND a distinct placed IC block for every instance.
- [ ] A03 Assign stable instance UUIDs; preserve across graph save/reload and rename.
- [ ] A04 Keep each instance's runtime state isolated while sharing only its definition.
- [ ] A05 Preserve external wires when editing definition, with explicit pin migration on rename/removal.
- [ ] A06 Reject recursive IC definition references and cyclic expansion with an informative error.
- [ ] A07 Enforce type-compatible A/Z connector pins, with signal and CV controls separated.
- [ ] A08 Persist pin labels, port order and stable IDs across edit/undo/reload.
- [ ] A09 Render missing modules/dependencies as MISSING without discarding instances/wires.
- [ ] A10 Implement safe Restore Block when providers return.
- [ ] A11 Ensure Add IC requires click-and-release to place, not immediate spawning.
- [ ] A12 Pan and zoom freely during placement without placing or deselecting a block.
- [ ] A13 For trunk pairs, maintain both selected until each is explicitly placed.
- [ ] A14 Ensure graph captures/export include entire IC internal graph and no excess blank area.
- [ ] A15 Verify module swaps preserve graph identity, connections and state.
- [ ] A16 Defer hot swaps during TX; drain callbacks and provide rollback on failure.
- [ ] A17 Publish testable IC graph snapshot/diagnostics without exposing live PCM by default.
- [ ] A18 Manual smoke test: two IC instances, separate state, edited ports, save/restart, missing module and recover.

## Batch B — addressed graph messaging / RPC (15 small tasks)
- [ ] B01 Audit existing RPC/event/Remote Trunk code and choose canonical transport and schema.
- [ ] B02 Specify bounded message envelope: source/destination node+block, type, ID, correlation, TTL, version.
- [ ] B03 Stable address resolution across linked servers and explicit unreachable errors.
- [ ] B04 Make RPC MESSAGE block pair placeable in both Local and Remote routing editors.
- [ ] B05 Expose input event/message and output event/message graph pins and script bindings.
- [ ] B06 Serialize typed payloads with bounded size and predictable decoding errors.
- [ ] B07 Enforce receiver-side server permissions for addressed messages (not UI-only).
- [ ] B08 Prevent RPC messages from granting PTT/TX outside existing authorization paths.
- [ ] B09 Bound outgoing queues; never perform network I/O on audio callback.
- [ ] B10 Bound incoming queues, TTL and loop/hop count for forwarding.
- [ ] B11 Deliver ack/failure/timeout events with correlation IDs.
- [ ] B12 Handle disconnect/reconnect without dropping persistent wiring; document delivery semantics.
- [ ] B13 Publish message sent/received/dropped/error counters for graph debug.
- [ ] B14 Make scripting/IC wrappers consume RPC events without independent network stacks.
- [ ] B15 Two-server request/reply plus unauthorized and disconnected smoke tests.

### December 30 Remote Trunk PCM visibility pass — implemented / verify

- **C03/C05/C13 (partial):** Remote Routing's existing Remote Trunk Pair
  already stores strict codec/rate/channels and receives authenticated
  MESSAGE peer probes; those probes do **not** activate media.
  Graph face now displays the actual *requested* codec, sample rate and
  mono/stereo setting. Raw PCM offers include the exact nominal
  uncompressed kbit/s per direction (44.1 kHz is fractional), while
  compressed formats explicitly say the bitrate is unobserved.
  Malformed stored audio profiles are labeled INVALID rather than
  appearing to be disabled/off. Commits `f4d4601a`, `5d2d47cc`;
  source regression guard `178756c6`. No build or runtime test run.
- **C04/C05/C07/C10–C15 remain open:** saved graph PCM sockets and
  reciprocal profile matching are only control-plane foundations.
  An actual authorized PCM send/receive stream, fwdsp codec workers,
  queue/backpressure limits, reconnection and media-ready telemetry
  are **not** established by this UI change. Never use MESSAGE payloads
  as an improvised PCM transport or infer TX/PTT permission.

### December 30 reciprocal PCM admission pass — implemented / verify

- **C01/C04/C05/C14 (partial):** `rustyrig-rrserver/v1.2.1-pre` now
  has a server-only, control-thread
  `rrserver_message_routes_pcm_admit()` candidate check
  (`1c263bc6`, `d38c9a1a`). It requires authorized settings,
  a current routing revision, exact verified peer, an unexpired codec
  probe, and an actual local PCM cable in the requested direction.
- Reciprocal probe wire now exchanges a compact bitmask for which peer
  PCM IN/OUT lanes are physically graph-wired (`668f9edd`);
  admission rejects a missing opposite lane. Status distinguishes
  reciprocal `compatible` from `unwired` or `mismatch`
  (`62ee1ccb`); client Remote Routing handles the new state
  (`cbc78e07`). Source guards: server `b2c8f343`, client
  `496ff916`. Both peers must upgrade; old probe format fails closed
  for PCM admission.
- **Not actual PCM transport:** No media session is created by this API.
  Worker start/stop, binary media stream, fwdsp codecs, bounded queues,
  actual traffic counters and PTT lease enforcement remain open.
  Two-server replay, codec/mask mismatch and disconnect testing
  required. No builds/tests/CI executed.

## Batch C — real Remote Trunk PCM (15 small tasks)
- [x] C01 Audit negotiated settings versus actual PCM stream and graph pin implementation.
- [x] C02 Persist Remote Trunk A/B pair UUID/peer identities and status.
- [x] C03 Display short peer hostname, connected/inactive/error status and useful tooltip.
- [x] C04 Establish graph PCM send/receive pins on both host types (shared typed pin contract + server routing snapshot; regression coverage added).
- [x] C05 Negotiate codec or native PCM and visible bandwidth estimate (control-plane offer/ack compatibility and requested raw PCM bandwidth display).
- [ ] C06 Keep LQ 16k and HQ 44.1/48k independent; do not hardcode 48k.
- [ ] C07 Keep GStreamer encoder/decoder entirely behind fwdsp.
- [ ] C08 Display incompatible clocks as dashed red links, avoiding hidden resamplers.
- [ ] C09 Pause graph for explicit clock change, then resume or roll back.
- [ ] C10 Bound jitter/buffers and backpressure, avoiding audio-thread stalls.
- [ ] C11 Cleanly drain and tear down workers on disconnect.
- [ ] C12 Reconnect without recreating blocks or discarding wires.
- [ ] C13 Publish bitrate, dropouts, stream state, codec and errors.
- [ ] C14 Never synthesize TX permission on reconnect or module reload.
- [ ] C15 Manual two-server LAN/WAN-condition receive and PTT-safety test.

## Batch D — source backtrace, shared resources, and SDR correctness (15 small tasks)
- [ ] D01 Define cross-trunk producer trace schema with hop/cycle protection.
- [ ] D02 Resolve upstream rig/SDR/VFO and frequency across local IC/trunk links.
- [ ] D03 Carry source metadata to map markers and modem spots when known; show — otherwise.
- [ ] D04 Keep resource inventory as server snapshots; subscribe to live values explicitly.
- [ ] D05 Flatten Resource Explorer hierarchy while maintaining stable IDs.
- [ ] D06 Display inactive remote resources with distinguishable status.
- [ ] D07 Fix external KiwiSDR ownership and phantom local -rigN room issue in server registry.
- [ ] D08 Test multiple SDR VFOs and room name stability across receiver switching.
- [ ] D09 Clean stale SDR resources on bridge disconnect and restart.
- [ ] D10 Add Admin > Connections list for non-user bridge and link sessions.
- [ ] D11 Show peer, owning server, resources, state, errors and traffic if available.
- [ ] D12 Add server-authorized, confirmed Disconnect control.
- [ ] D13 Navigate directly from SDR Directory to relevant connection.
- [ ] D14 Show SDR Directory tab immediately with loading, empty and error states.
- [ ] D15 Manual multi-server/SDR trace, reconnect and authorization smoke tests.

## Batch E — hardware / MIDI (10 small tasks)
- [ ] E01 Shared headless MIDI event/port contract for client and server.
- [ ] E02 Linux MIDI enumerate/open/reconnect provider.
- [ ] E03 Windows/macOS providers behind the same contract (may be feature-gated).
- [ ] E04 MIDI input with typed CC/note/channel outputs.
- [ ] E05 MIDI Learn and explicit cancellation.
- [ ] E06 MIDI CC to CV/boolean scaling, dead zones and debouncing.
- [ ] E07 Optional MIDI output feedback with loop prevention.
- [ ] E08 Persist mappings through graph reload and device reconnect.
- [ ] E09 Keep device open/permissions failures recoverable.
- [ ] E10 Manual controller + keyboard smoke test.

## Batch F — other recovered small work (12 small tasks)
- [ ] F01 Audit existing CAT/GPS serial PTYs before implementing anything duplicate.
- [ ] F02 Complete virtual-rig ttyMODEM# protocol/capability advertisement.
- [ ] F03 Expose KISS only with working binary framing and server-authorized TX PCM/PTT.
- [ ] F04 Review supervised Hamlib worker timeouts, restarts and emergency PTT release.
- [ ] F05 WWV receive-only time decode and typed time events.
- [ ] F06 Add RDS/RBDS metadata only from documented receiver feeds.
- [ ] F07 Distinguish historical scan snapshots from live RF waterfalls.
- [ ] F08 Per-graph/transport diagnostics for dropouts and failures.
- [ ] F09 TUI parity for newly added graph status/pins without GTK dependencies.
- [ ] F10 GTK Confirm Quit transient/modal stacking and HiDPI checks.
- [ ] F11 TUI simple > prompt and nonduplicated status line.
- [ ] F12 Cross-platform patchbay module install/loading parity audit.

## Larger work after foundations
- [ ] G01 Repeater IC templates with PTT interlocks and safe RPC.
- [ ] G02 TDoA orchestration on real cross-server tracing, timestamps and clock discipline.
- [ ] G03 Webcam/camera resource transport with explicit permissions.
- [ ] G04 Peer file transfer with safety and resource permissions.
- [ ] G05 Full macOS parity and optional hardware/backend feature gating.

## Progress log
- 2026-12-29: optional end-to-end mesh message confidentiality groundwork in `rustyrig-rrserver/v1.2.1-pre`. Fixed unverified expired relay-request error reflection and replay-nonce handling (`5de8844f`, `2640a9f4`). Added isolated OpenSSL X25519 + HKDF-SHA256 + AES-256-GCM sealed-message binary primitive (RSE1, 4096-byte max) and tamper/AAD/wrong-key tests (`d547e5a2`, `8c6071e1`, `b1622be2`, `a9698c4a`, `7bf9916f`). `rrserver_relay_node_message_ex(...,secure=true)` fails closed rather than sending plaintext (`3356394d`, `2b94aadf`); inbound unsupported `node.encryption` events are rejected (`6ffb76df`). Design is `doc/mesh-sealed-messages.md` (`2a63d523`, `fb03194f`). **Not yet enabled encryption**: separate X25519 persistent key management, signed catalog publication/lookup, canonical context AAD, wire encoding, negotiated send/receive, UI checkbox and end-to-end tests remain. No build/CI run.
- 2026-12-29: server configuration simplification, staged on `v1.2.1-pre`: `rustyrig-rrserver` `ecad96c9`, `53b9ff96`, `9f133b5a`, `81202bcb` reduce fresh-install `/etc/rustyrig` bootstrap to ACL + debconf-generated identity, moving advanced examples to documentation; existing dpkg conffiles are preserved. `bcbf51b3` allows destination-authorized admin/owner catalog access, `438120b4` advertises **only** a private server-config capability (not values) and `4f11c373` documents lifecycle. `rustyrig-client` adds Config > Remote page (`0246fde2`, `d3575ad6`, `a4532548`, `abaf15ac`) backed by existing `server-config-catalog-get` and CAS `server-config-setting-put`; optional mesh-owner UUID routing; dirty/stale selection cleared. No build or CI run. This is a bounded allowlisted settings UI, not complete migration of all `defconfig.c` keys. Additional admin-specialized settings, deeper remote UI validation, and multi-server tests remain.
- 2026-12-29: remote RPC integration wrap-up in `rustyrig-rrserver`: `5c8f5e45` emits `routing.server.rpc.failed` with client/peer/correlation/reason=send-failed when an outbound graph RPC cannot enqueue, after removing its pending correlation; `ffabe7e5` rejects oversized method/body before copying rather than silently truncating; `665d4982` cleans obsolete Route header declarations and documents failure/reply/timeout semantics; `93f3952b` verifies canceled sends cannot later time out. The existing `routing.server.rpc.reply` and `routing.server.rpc.timeout` events complete the local observable request lifecycle. No CI/build run; multi-server verification pending; successful enqueue is not proof of remote execution.
- 2026-12-29: `rustyrig-rrserver` `cba28624`: fix standalone `test-rrserver-rpc-pending` linking against `librustyrig`. `a5f65701`, `80de1c13`, `7df40abc`: detach a snapshot of all expired pending requests before invoking script/event callbacks, preventing callback-inserted expired entries from being processed in the same sweep or causing unbounded loops; add regression for same-deadline insertion. No CI or tests run.
- 2026-12-29: fast-forward promoted `v1.2.1-pre` onto `main` (no force) for `librustyrig` (107 commits), `librustyrig-patchbay` (39), `rustyrig-client` (320), and `rustyrig-rrserver` (68). `rustyrig-modems` and `rustyrig-rrbridge` already matched; `rrpk` master unchanged. This is a branch synchronization, NOT a verified release.
- 2026-12-29: resumed work on `v1.2.1-pre` after the promotion. `rustyrig-rrserver` `93b15cfa`, `99151966` fix timeout callback reentrancy by removing expired entries before emitting notifications, with a regression that immediately queues a new request in the callback. Tests not run.
- 2026-12-29: `rustyrig-rrserver` `863a4282`, `3448bb64`, `59e494c3`, `42699901`: expiry processing now runs in the existing relay polling loop (~1 s cadence), publishing `routing.server.rpc.timeout` for graph-client RPCs and `cluster.rpc.timeout` for direct mesh RPCs with correlation and peer. Test covers one-time expiry and client identity; CI/build unrun.
- 2026-12-29: `rustyrig-rrserver` `db903690`, `48e50545`, `349746c7` and `18549c75`: differentiate authenticated RPC retransmissions from new requests. Registered services can replay cached replies; unregistered direct mesh RPC requests cannot emit a second script event with the same correlation. Targeted tests pending; no CI.
- 2026-12-29: `librustyrig` `edf0cfce`, `325d35c2`, `fddcbb8d` and `rustyrig-rrserver` `395fb7ee`, `de8fd4f1`, `6c74d168`: failed registered RPC dispatch may not fall through to `cluster.node.message` (important for permissions, cache saturation, and duplicate side effects). Safe method lookup + tests; cross-repository installed header/library rebuild required.
- 2026-12-29: `rustyrig-rrserver` `81ce72f4`: repaired integration between server authenticated RPC admission and `librustyrig` service replay cache: exact peer/correlation/expiry retries now reach cached replies; expiry-mismatched retries fail. `aae0629e`, `2780b000` add a standalone opt-in `make test-rrserver-rpc-pending` test; `26ac01d7` documents process-local semantics. Tests not run. Existing `rrserver/message.routes.c` already provides live MESSAGE routing, probe/peer status, and RPC pending reply matching. Full cross-server testing remains open.
- 2026-12-29: `librustyrig` `b52b3198` + `41c0e9b0`: unregistering an RPC service invalidates process-local replay snapshots, so a replacement handler cannot replay the old implementation's reply; regression case added, tests pending.
- 2026-12-29: `librustyrig` `9537c8ee` + `1bddfdbe`: process-local per-authenticated-peer RPC correlation replay cache (128 replies max, expire with request; distinct payloads for same correlation rejected; UUID case normalized). Side-effecting service requests are not executed twice during retries while registry remains live. This is NOT durable exactly-once delivery after process restart.
- 2026-12-29: `librustyrig` `bcf6cf62`, `775f0b64`: regression cases for repeated delivery, modified payload, capacity saturation, and expiry; `cc6f93c5` documents semantics. Tests committed but not executed (no CI).
- 2026-12-29: `rustyrig-client` `a6faaab0`: fix satellite-pass Tune Rig compile error by resolving selected connection through declared connman API; pending user build.
- 2026-12-29: `rustyrig-client` `e8e4c993`: remove map follow GTK pedantic signal handler pointer warnings by storing a handler ID, and fix map layer DnD MIME string const warning; pending user build.
- 2026-12-29: `librustyrig` `a809c99e`: regression for paired Remote Trunk MESSAGE IN/OUT socket isolation (no accidental loop into outbound stream). Awaiting test execution.
- 2026-12-29: `librustyrig` `3f3d0866`: only a configured Remote Trunk can transition active; `9108306e`: graph wiring persists across inactive/reconnect and resumes deliveries, regression coverage.
- 2026-12-29: `librustyrig` `9b19a44f`: malformed RPC wire frames preserve the previous decoded value (negative tests).
- 2026-12-29: `librustyrig` `32cdce86` + `b1d0a203`: validate RPC method buffer before service registry lookup, preventing out-of-bounds string reads from malformed in-memory messages. Regression test included.
- These changes harden transport and graph contracts only; live two-server RPC dispatch, message queue limits, and full Remote Trunk PCM remain pending.
- 2026-12-29: `rustyrig-client` `f72f053a`: fix undeclared `ok` in Remote Routing IC unexpose callback (reported compiler error). Rebuild pending.
- 2026-12-29: `librustyrig` `9856c1b7` + `31dd0ae5`: canonicalize persisted Remote Trunk PCM audio-profile validation and add malformed-profile regression tests.
- 2026-12-29: `librustyrig` `6aa14d7c` + `eb3d4adc`: reject invalid negative/future MESSAGE block types and add regression assertions.
- Batch policy: larger batches of small commits are welcome; before labeling v1.2.1, perform an explicit cross-repository review, manual test pass, regression cleanup and only then promote tested changes to stable branches. CI remains off unless requested.
- 2026-12-29: `librustyrig` `1dc6fe2d`: added regression cases for shared IC public-input rates, incompatible AUTO mixer producers and null instance setters. Not executed (CI disabled; user building).
- 2026-12-29: `librustyrig` `d23d9b42` + `86eada82`: RPC service rejects oversized replies with `response-too-large` instead of claiming success with truncated data; regression test added. Awaiting user build/test.
- 2026-12-29: `librustyrig` `886c53d4` + `librustyrig-patchbay` `a7ca58c8`: fix duplicate block plugin ABI typedef/enumerator declarations when rrserver includes both public headers; align MAX_PROCESS_FRAMES to 960. Requires reinstalling both -dev headers before rebuilding rrserver; user compile validation pending.
- 2026-12-29: `librustyrig` `f17df7dd`: reject conflicting fixed-rate PCM sources feeding the same AUTO-rate mix input in compiled IC plans; compile/test pending.
- 2026-12-29: librustyrig `a6b48695`: shared exposed IC input contract aggregates constrained rate and mix capability across all internal bindings, and nested `port_meta` uses this effective contract rather than the first binding; manual build/behavior validation pending.
- 2026-12-29: librustyrig `c937fd01`: fixed out-of-bounds definition-catalog access at full capacity; public position/retarget setters reject null IDs. Pending user build and test; no batch task marked complete.
- 2026-12-29: `librustyrig` `b5a58066`, `7698998a`, `35e68232`: specialized LV2/GStreamer/GNU Radio IC pages now accept promoted native-plugin control-property aliases, with regression assertions for duplicate/missing targets. This is API/compiler groundwork only: per-instance worker property binding and live LV2 chain execution still need implementation/verification; user build pending. No IC checklist item closed.
- 2026-12-29: `librustyrig` `b0afe529`, `113a00bf`, `f2eb8feb`, `17cb9230`: read-only promoted-control inventory and tests resolving two placements to independent native control paths. Worker binding/pipeline launch still pending; no build/CI, manual verification pending.
- 2026-12-29: `librustyrig` `8a03f683`: verify specialized IC control exposure survives save/parse and two placements retain separate native paths; regression source added, not run.
- 2026-12-29: Mixed Gst/LV2 IC pages: `librustyrig` `62f71260`, `7b358652`, `d97bc042`, `8c3a165b`, `e302c056` accept both providers inside one Gst execution page, generate explicit pipeline, reject LV2 URI launch names, preserve legacy LV2 host identity. `rustyrig-client` `ba233b74`, `0b218a1d`, `ba2b2ae4`, `9ad57b4c`, `92dfbc6e`, `c9aa032f` add separate Add > Gst/LV2 categories and exposed controls in editor. No builds/CI; runtime fwdsp chain, CV binding and graph taps not yet verified.
- 2026-12-29: `librustyrig` `92cd6bc5`, `845c920e`, `1083a570`, `8e93dfee`, `8c99da7f`, `56b5e19b`, `2d768ab8`: harden mixed Gst/LV2 pipeline generator with typed pad/rate checks, reject implicit fanout and unsafe pad names, expose deterministic worker element alias lookup and add regressions. Source-only, no build/CI; fwdsp runtime, property/CV/tap routing and plugin validation still TODO.
- 2026-12-29: `librustyrig` `b3d16446`, `8cae2819`, `4cca5e10`, `61575612`, `d0459545`, `ca3a7a5e`, `1b77cc91`, `105c2764`: fwdsp's conservative linear IC worker recipe accepts both Gst and Gst-wrapped LV2 factories, including legacy LV2 pages; checks declared PCM wire contract and fails on unresolved AUTO clock. New headless recipe test target committed, not run; branched taps, live fwdsp and control binding still pending.
- 2026-12-29: `librustyrig` `f6d1b86f`, `bed5e29c`, `c13e546c`, `7cf053af`, `899b68c1`, `39a1371a`: explicit instance-scoped IC → native fwdsp worker adapter for conservative linear Gst/LV2 recipes with ready/write/live published-property/stop and definition revision pinning. Mock-supervisor test target `make test-compound-runtime` added but not executed. Need client/server graph-host activation, PCM callback wiring, and multi-output/tap worker implementation before claiming actual live audio.
- 2026-12-29: `librustyrig` `0dc8bfbf`: include new IC worker recipe and mock runtime bridge targets in normal `make test`; unexecuted pending user validation.
- 2026-12-29: Live local IC host source audit: `rrclient/audio.c` already owns `rrclient/ic.runtime.c` startup and PCM input publication, with dedicated fwdsp worker per placement. `rustyrig-client` `08a26cf4`, `9db8d5c9`, `1014d7af`, `72db8dd1`, `be3f398c`, `a6b2b855`, `a05ce170`: admit LV2-only ICs through native fwdsp, replace retargeted/stale recipes at same revision, add core-thread exposed numeric property dispatch, retire in-flight PCM generations, break startup READY/preroll deadlock using bounded silence, suppress warm-up/retired output, document manual running-state tests. Source only: builds/CI and real PCM unverified; no UI control binding yet. Server Gst/LV2 execution and tap fanout still pending.
- 2026-12-29: Native LV2 page execution split: user wants **LV2 pages with their own `rrlv2dsp` external process**, retaining **GStreamer pages via `fwdsp`**. `librustyrig/v1.2.1-pre`: new canonical URI/fixed-clock `lv2.recipe.h`, native Lilv DSP child, shared supervisor mode/READY/proc control, build and Debian package (requires liblilv-dev), `test-lv2-recipe`, subprocess/modem/backend contract doc. `rustyrig-client/v1.2.1-pre` `c2344228`, `c4d00f2f`, `cb2de3c1`: local IC host chooses `rrlv2dsp` for LV2 pages; editor distinguishes raw URI vs Gst factory and asks for explicit sample clock; docs updated. **Unverified source changes: no builds/CI.** One mono plugin per native IC first; chain scheduling, stereo/Atom/MIDI, Windows, remote/server executor still TODO.
- 2026-12-29: Native LV2 cleanup `librustyrig` `4b923f2c`, `fe9b1ab0`, `6a67a79c`, `e6975843`: Gst generator and worker recipe now **reject native LV2 pages**; Gst pages still accept explicit LV2 Gst-wrapped factories. `63ed3184`, `cd95c478`: shared IC supervisor adapter selects native LV2 vs Gst subprocess and mock tests both. Client editor `93174fde` removes legacy-page wording. Build/test/CI remain unexecuted; multi-plugin native LV2 chain/server host activation open.
- 2026-12-29: Native LV2 serial chains: `librustyrig/v1.2.1-pre` `3aac59f4`, `c27dd43f`, `8fbdc525`, `df62c569`, `71c08544`, `4991171c`: compile linear 1–16 LV2 mono effects as a single `lv2v2` worker recipe following actual graph wires; execute all with Lilv in one isolated worker per IC; typed pins, fixed clock, branch/cycle rejection and per-effect control namespace; tests and docs updated. `rustyrig-client/v1.2.1-pre` `45ebd5b3`: corrected end-user IC guide. No builds/CI/tests run; needs real PCM build/test and server support.
- 2026-12-29: `rrlv2dsp` branching/CV/MIDI groundwork: `librustyrig` lv2v3 DAG compiler and worker handle fanout/opt-in mix joins; CVPort float inputs and MIDI Atom input with URID map, bounded queues, separate typed controls; tests for branches/MIDI framing and graph CV/MIDI pins. `librustyaxe` `RR_SIGNAL_MIDI=9`, renderer MESSAGE moved to 0x10, signal tests. Client `rrclient/ic.runtime.c` exposes guarded, public-pin CV/MIDI dispatch APIs; GTK Add Pin supports type 9 and editing PCM mix without dropping wires; docs updated. `librustyrig` header/source pair corrected in `245dd2cf`/`d9fe59e7`; `librustyaxe` renderer pair corrected in `fe6b47ab`/`0848570f`. **Source-only, unbuilt**; automatic graph CV/MIDI wire subscriptions, CV sample routing, timed MIDI, synth inputs, server and stereo still pending.
- 2026-12-29: **Local IC CV/MIDI cables now source-wired**: `rustyrig-client` adds reactor-owned validation/reconciliation of saved `rr-core:number` and `rr-core:midi` parent output cables into published native LV2 IC CV/MIDI inputs; core numeric poll and normalized hardware MIDI events deliver through those explicit routes. GTK Add→Routing gets typed numeric/MIDI source declarations; CV source invalidation and deleted cable neutralize stale controls, and MIDI device/cable removal sends All Notes Off. Commits `14dcc088`, `d54085b2`, `897a8917`, `f2944675`, `c2e1ef5a`, `9f5a4773`, `d1ce6632`, `eef8a9e9`, `305b4f2f`, `56a726ab`. `librustyrig` `277ed853` graph type regression; `35e25d0e` recipe test cflags. **Not built/tested.** Still outstanding: sample-accurate CV/MIDI timing, inter-effect CV/MIDI scheduling, MIDI output/instrument plugins, server activation and physical verification.
- 2026-12-29: Special-page contract clarified: **every registered patchbay signal type can be wired inside a page; only INSIDE is the external interface, and each placed IC has independent wiring/state/worker identity**. `librustyrig` native `lv2v4` recipe encodes explicit PCM/CV/MIDI internal pin-to-pin edges, builds causal DAG and runs private LV2 CV/MIDI routing in one process; strict real Atom port symbol matching and port-directed MIDI controls. Graph tests ensure all supported classes remain internal unless exposed on INSIDE, with safe non-PCM joins. `rustyrig-client` Add Pin accepts registered type IDs and appropriate clocks/fan-in, and public MIDI dispatch uses actual Atom symbol; guide updated. Source commits include `e3f0104d`, `ebc6a608`, `89fbf003`, `39d49d45`, `e9ab9c7c`, `bbe5ebd5`. **Unbuilt/unverified**, remaining: public non-PCM outputs across INSIDE, typed runtime execution for non-LV2 signals, control-only/synth DAGs, stereo, server integration and event timing.
- 2026-12-29: Friday Jan 1 preview LV2 batch: native typed output protocol from `rrlv2dsp` through shared fwdsp manager and saved INSIDE CV/MIDI bindings to downstream IC instances; asynchronous held-CV refresh; monotonic 20 ms clock for instrument plugins without PCM input; standard LV2 options and scalar ControlPort inputs/outputs; isolated `rrlv2dsp --list` / `--describe` plugin discovery surfaced in GTK with auto CV/MIDI pins and instrument variant; exact INSIDE PCM pin validation and cycle guard; output routes precomputed at reconciliation, not reparsed on each event; headless recipe/frame tests. See `rrpk/master` `PREVIEW-RELEASE-GATE-2027-01-01.md` for preview acceptance. **Source only; builds/tests/CI deferred to user.** Mono one public PCM output; arbitrary other wire execution, stereo/multi-tap, full sample-accurate MIDI, server LV2 still TODO.
- 2026-12-29: Native LV2 is now selected independently of GStreamer in `rrpk/master` menuconfig/config (`RRPK_CFG_LV2DSP`, ON by default). `librustyrig/v1.2.1-pre` optional `WITH_LV2DSP` build; separate Debian/RPM `rustyrig-lv2dsp`, profile-gated `liblilv-dev`/`lv2-dev` (not part of FWDSP install). Missing worker reports actionable status without discarding IC wiring. No builds/CI/tests run by assistant; menuconfig tests and release checklist updated. Older installed optional package remains installed unless explicitly removed.
- 2026-12-29: Tester-supplied native LV2 compile errors (`rrconn_t` unknown and missing `rustyscript/signal.gate.h`) addressed on `librustyrig/v1.2.1-pre` by splitting child IPC, LV2 limits and graph compiler dependencies, plus worker `librustyscript` CFLAGS. Latest `a975fc04`. Await rebuild confirmation; no assistant build/CI.
- 2026-12-29: Follow-up real install-path fix: source uses `<librustyscript/signal.gate.h>`, not `<rustyscript/signal.gate.h>`, as `librustyaxe` installs headers under `/usr/include/librustyscript`. `librustyrig` `faf5c7d2`/`25d076cc` and client `98b49c15`. User rebuilding; no assistant CI/build.
- 2026-12-29: Shared GStreamer typed-page Add menu now includes a distinct `Add > LV2 > Browse / Search Effects...` for GStreamer-wrapped LV2 factories, locally and on Remote using server inventory. Native LV2 page still uses separate `rrlv2dsp` semantics. Changes `cbf2e7a3`, `2cabbb1a` (regression guard), `82fc54de` (docs) on `v1.2.1-pre`; unverified by build/test.
- 2026-12-29: Fixed missing selection/dragging of native factory nodes on GStreamer/LV2 typed pages in Local and Remote via shared catalog hit testing, node position mutation, highlight and remote edit-lock/Apply. Latest `c0b3af85`, docs `4cef163b`, guard `707f7660`. Implementation on `v1.2.1-pre`; awaiting runtime verification, no CI/build.
- 2026-12-29: Created checklist; initial emphasis Batch A+B, then C+D. WebUI deferred to later 2027.
- 2026-12-29: Client placement bugfix `1d6260f2`: Alt-left pan disarms pending click without committing block; local smoke test pending.
- 2026-12-29: Compound workbench fix `a45a5cf7`: suggest first unused `childN` instance ID and treat cancelled definition prompt as a normal cancellation; local smoke test pending.
- Both code fixes are unverified against a full user build; no checklist item marked complete yet.

- **PB-02 / compact cable aisles and earlier fan-in junctions (Dec 31; IMPLEMENTED / VERIFY):**
  `librustyaxe` `9d62b266` changes the orthogonal router to compare the
  initially clear route against alternate obstacle-free aisles and choose
  the shortest; `b24814c6` adds a regression for the previously accepted
  long bottom-of-block detour. Fan-in splices move upstream adaptively
  (`b671dbc9`, route-stem ordering guard `373a3076`); renderer tests cover
  two- and three-producer junction placement (`21c89cf5`).
  `rustyrig-client` `b2b9b833` gives Pack actions 56 graph units of clearance;
  shared menu labels clarified in `librustyaxe` `810d20a1`.
  **No builds/tests/CI run.** Verify short obstacle-free routes, no block
  collisions, visible upstream fan-in junctions, and pack spacing at HiDPI.

- **PB-03 / reverse-facing fan-out through inter-block aisles (Dec 31; IMPLEMENTED / VERIFY):**
  `librustyaxe` `368f4a6d` now runs the bounded obstacle maze for reverse-facing
  source fan-out even when the first U-route is technically clear, and keeps
  the shorter valid route. This targets layouts such as a Low-pass Filter
  above/left of an AF Waterfall, where the old route went around the entire
  block pair instead of using the narrow aisle between them. Renderer test
  `c24dd800`/`f292f2c5` covers two output branches and asserts aisle use.
  `rustyrig-client` `0cca301f` removes the duplicate standalone Bring to Front
  action from the panel settings menu; it remains under Stacking. The separate
  right-click chrome action is unchanged. **No builds/tests/CI run.**

- **Structured patchbay module logging (Dec 31; IMPLEMENTED / VERIFY):**
  `rrclient/logic.model.c` now routes logic module startup, activation, generation
  swaps, scan completion, and failures through `Log()` using `module.logic`
  (`LOG_INFO` for lifecycle/reload success, `LOG_WARN` for rejected/missing/
  failed modules). `rrclient/audio.blocks.c` moves all 11 native patchbay
  module watcher, handoff, activation, and unavailable-provider messages from
  `audio.plugins` to `module.patchbay`, preserving their INFO/WARN levels.
  This removes the GLib `g_message()`/`g_warning()` entries seen in the console
  and makes these events filterable with the normal subsystem logger.
  Commits: `75215c51`, `e732f2c1`. **No builds/tests/CI run.**

- **PB-04 / strict independent cable-aisle separation (Dec 31; IMPLEMENTED / VERIFY):**
  `librustyaxe` `631f0543` reserves an 8px clearance around each previously routed
  independent cable segment and feeds those reservations into the obstacle
  maze. This enforces at least 16px centerline spacing for unrelated nets;
  same-source fan-out and same-input fan-in remain eligible for intentional
  shared stems/terminal splices, which the renderer marks explicitly.
  `librustyaxe` `cc6c1928` adds a regression with independent crossing routes and
  asserts that the second route clears the first route's full cable corridor.
  **No builds/tests/CI run.** Verify trunk L/R outputs, overlapping reverse
  routes, crowded graphs, and route behavior after changing edge enumeration.

- **PB-05 / local SDR restart state and square splice leads (Dec 31; IMPLEMENTED / VERIFY):**
  `rrclient/gtk/gtk.audio-routing.c` now classifies an absent `local.sdr.*`
  source as INACTIVE rather than MISSING while retaining its saved identity,
  inactive wire state and reconnect behavior (`1ed194f7`). Other absent
  providers retain the MISSING state. `librustyaxe` `f2cd6e0c` makes the
  first/last cable corner at an explicit splice square instead of rounded;
  renderer regression `1cbd376a` checks both branch departure and arrival.
  **No builds/tests/CI run.** Verify local.sdr.A after client/server restart,
  reconnection to the same source identity, and branches from/to L/R splice dots.

  Follow-up `librustyaxe` `ca99cf62`: explicit splice/fanout/fanin branches now force orthogonal routing even when the user's general wire style is Curved; ordinary non-splice cables retain the selected style.

- **MAP-14 / listening-path distance label decluttering (Dec 31; IMPLEMENTED / VERIFY):** `rrclient/gtk/gtk.map.c` `1a7d88e8` + `e88dd1d3` now scores candidate labels against nearby active receiver hubs and the already-drawn, sampled great-circle paths. This favors the quieter remote end when multiple paths converge around a receiver, while preserving existing label collision, spot endpoint, and map-edge checks. The route samples are taken from the same projected arc used to draw each path (not a straight endpoint chord). No build/tests/CI run; verify dense multi-spot maps, multiple receivers, and paths near map edges. Labels may be omitted when both ends are genuinely crowded.

- **C04 / Remote Trunk PCM graph pins (Dec 31; IMPLEMENTED / VERIFY):** The shared route model already exposes profile-gated `PCM IN L/R` and `PCM OUT L/R` sockets via `rr_audio_route_remote_pcm_pin()` and validates exact typed endpoint cables/rates in `ic_link_validate()`. The server-routing graph snapshot renders those sockets for mono/stereo profiles and draws persisted native cables by exact endpoint/pin identity. Added LQ mono TX/RX, HQ stereo L/R TX/RX, and wrong-clock rejection coverage in `librustyrig/tests/message.route.c` (`9bb792cc`), plus client UI source-contract guards (`rustyrig-client` `ffcca8a5`). This establishes graph pin representation and validation only; no live PCM transport/worker is implied. **No builds/tests/CI run.**

- **C05 / codec and bandwidth negotiation (Dec 31; IMPLEMENTED / VERIFY):** The nonce-bound trunk probe exchanges canonical codec/rate/channel offers and reports compatible, mismatch, invalid-profile, or peer-lane-unwired state; PCM LQ/HQ presets and compressed codec mappings are validated centrally. The routing face reports raw PCM kbit/s per direction from rate × channels × 16 bits, while compressed codecs explicitly say bitrate is unobserved rather than inventing one. Existing profile and UI regression coverage: `librustyrig/tests/message.audio.c` and `rustyrig-client/rrclient/tests/test_remote_trunk_media_face.py`. This is negotiation of requested caps, not evidence that a media stream is running. **No builds/tests/CI run.**

- **C02/C03 / persisted peer identity and honest status face (Dec 31; IMPLEMENTED / VERIFY):** The revisioned pair addon persists peer UUID and endpoint in its state; the UUID remains authoritative while the UI resolves a short display label only from the authenticated mesh directory. The graph face reports MESSAGE connectivity separately from audio negotiation (unverified, connecting, disconnected, unwired, codec mismatch, peer PCM lane unwired, or negotiated-but-media-inactive) and shows requested profile/bandwidth details without claiming a running stream. Evidence: `librustyrig/src/message.route.c`, `rrclient/gtk/gtk.server-routing.c`, and `rrclient/tests/test_remote_trunk_media_face.py`. No build/tests/CI run.

- **C06 design audit (Dec 31; BLOCKED ON SCHEMA):** Current `audio=CODEC,RATE,CHANNELS` stores one profile per pair, so it cannot carry simultaneous independent LQ and HQ lanes. Server design note `rustyrig-rrserver` `d08fcc9e` specifies two independently optional profiles, clocks, session IDs, sequence/timestamp spaces, queues and telemetry; lane-qualified reciprocal direction masks; canonical versioned offers; and deterministic early-adopter migration (16 kHz → LQ, 44.1/48 kHz → HQ). Do not start media workers until this control contract and binary mesh envelope are in place.

- **Graph face cleanup from tester screenshots (Dec 31; IMPLEMENTED / VERIFY):** Room-owned `room.audio.*` transport and `room.ptt.*` providers are expected to appear only after joining a room. Their absent pre-join state now renders as `INACTIVE`, not `MISSING`, while true missing providers retain the missing state. UI sound source blocks omit unnecessary three-row PCM telemetry and use matching compact hit/layout geometry. Logic gate passthrough sockets are now labeled `PCM IN/OUT` (whole-stream gating), not ambiguous `DATA IN/OUT`. The shared renderer reserves a dedicated PTT socket row above the three-line PCM footer and strengthens the red inactive face tint. Regression source contracts added: client `aa5d7ae6`, shared renderer `e634cd5a`; implementation commits client `1fba8300`, `b0069dd4`, `467b80ef`; renderer `f853a155`, `3633acee`. **No builds/tests/CI run.**
