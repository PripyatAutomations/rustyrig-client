# Graph editor consolidation — implementation handoff

Updated: 2026-12-18. Work directly on `main`; no PRs, new branches, or legacy compatibility paths. This is a **work-in-progress checklist**, not a claim of a finished editor.

## Original proposal / acceptance criteria

One graph-editor implementation and interaction model for `*LOCAL*` and any number of Remote host tabs. The only intended difference is the backend and displayed identity. Opening a host via `Remote…` creates/selects a host-owned editor; no reparenting. Each graph editor owns its document, revisions, history, selection, viewport, pending operations, controls, and active session. Server graph mutations are guarded by a server-authoritative exclusive lease with visible username, editing-session UUID, and hosting server. GStreamer/GNU Radio compound pages accept only their own block types; regular pages exclude those worker blocks until the subprocess boundary is fully defined. Remove Pipeline/SrvPipeline tabs and redundant enumeration when migrated.

## Implemented in recent main commits (still needs build/runtime verification)

- [x] Shared top-level Routing workspace with `*LOCAL*` and host-named Remote tabs opened using `Remote…`.
- [x] Host tabs have own graph document slots, bounded history, parked drafts, selected-block state, page/zoom/scroll snapshots, and lease metadata.
- [x] Server-exclusive renewable graph lease and PUT gate; details returned on reads; disconnect and expiry checks.
- [x] Tab dirtiness marker; conflicted parked drafts may be exported or explicitly discarded without writing server state.
- [x] **No more GTK widget reparenting:** each Remote host now constructs its own graph canvas, viewport, toolbar, footer, and clock overlay. `remote_host_editor_activate` currently rebinds legacy file-static controller/widget pointers to the active tab. Commits `0e3caf2`, `0d0ee2f`, `3cdd72b`, `31fbd45`, `a94e732`.
- [x] Per-host GTK focus/fullscreen attachment; activation before GET on host switch.
- [x] Basic per-host graph actions (Add, AUTO, Find Block, Splices, Export/Import, Refresh, Setup Wizard, Apply, lease, pages, History).
- [x] Guard inactive canvas, Undo/Redo, zoom, and main Remote toolbar callbacks by originating host (`bac9251`, `052171e`, `32e0d24`, `fab359d`). **Transitional safety only**; shared controller and callback ownership remain.
- [x] Remote history is now held in a host-owned `graph_editor_state_t` rather than moved to/from the file-static `audio_history` swap slot (`649b7bc`). A conflicted draft retains a separate archived history. The remaining active-history pointer is transitional until `GraphEditor` exists.
- [x] Remote graph documents, selected-node arrays, wire/drag targets, marquee, panning, patch viewport gestures, group-drag controllers, active page, zoom, keyboard-move mode and dirty flag now live in per-host `graph_editor_state_t` (`d7b7a09`, `c66eff1`, `57d909c`, `dfa00d1`, `69aac79`). The active pointer and GTK callbacks still need conversion to explicit instance arguments.
- [x] Remote block placement and rig-placement coordinates now belong to `graph_editor_state_t`; switching cancels an outgoing placement before rebinding, and no longer resets the incoming tab's dirty/page/drag fields (`fc308fb`). Still need explicit host-bound async operations and common Local/Remote controller.
- [x] Remote graph loaded/editable/persistent flags and server revision are now instance-owned (`10fd9c3`). Note that async GET/PUT correlation, pending submission and lease presentation are still not fully per-editor.
- [x] Per-editor GET timer/status and background snapshot storage (`3e3f2d7`, `a028884`). A response from a background host caches its model only, leaves it marked unloaded/read-only, and requires an active GET for inventory and lease verification. **PUT acknowledgments and broader event notifications are still shared** and require source-specific correlation.
- [x] Same-transport mesh-host snapshot dispatch now bypasses the selected-host event filter. Background snapshots are accepted only while that specific editor has a matching GET in flight (`b5c27ed`, `5770799`). PUT ack/rejection dispatch remains an independent P0 task.
- [x] Per-editor pending PUT snapshot, kind, auto-pause flag and timeout (`5f719d0`), with safe teardown on tab close. Pending PUT still intentionally prevents host switching; fully independent PUT acknowledgment correlation is **not complete**.
- [x] Added host-specific background PUT acknowledgement handling with signed owner, transport, pending kind and revision checks (`8039d86`, `a7b8e7b`). Preserves newer local drafts; an inactive editor remains read-only/unloaded until GET. **The pending-APPLY tab-switch gate is still enabled** and rejection events still require equivalent host-specific routing before the gate can be removed.
- [x] Reject events for inactive Remote tabs now match the submitting editor's pending routing PUT and signed mesh owner, and mark that tab's submitted history rather than the selected graph (`1e560d2`). Inactive ACK keeps a draft dirty when it differs from the submitted payload (`aafbe51`). Missing request UUID means this is still not proven under concurrent same-owner writes; retain tab-switch gate until verified.

## Remaining work — priority order

### P0: compile and correct event routing (do before declaring ready)

- [ ] **Native build** of `rustyrig-client`, `rustyrig-rrserver`, `librustyaxe/librustyui`, and `librrprotocol` on Devuan/Debian trixie. No native build was run for these recent commits. Resolve compiler/linker warnings, missing forward declarations, and GTK assertions.
- [ ] Test `*LOCAL*` + two Remote tabs, direct and mesh-relayed. Verify opening, closing, reordering, switching, dragging, save/autoapply, page navigation, tooltips, fullscreen, clock and bottom tabs, and chat layout after fullscreen.
- [ ] Audit remaining **page menus, timers**, event bus notifications, responses, and async replies for their originating host. Main toolbar and canvas callbacks now have inactive-host guards, not independent controllers.
- [ ] Audit **every** GTK callback, timer, event bus notification, response, and async reply for its originating host. Handlers in `gtk.server-routing.c` still mostly read global `audio_*` pointers. Ensure inactive canvases cannot draw/mutate the active graph, and stale replies cannot attach to the wrong document.
- [ ] Fix active-host `map`/`unmap` ordering, device/rig list callbacks, subscription ownership, and lazy first-load. Remove duplicate GETs when switches and mappings overlap.
- [ ] Audit graph-wide actions that bypass `audio-routing-put` (rig provisioning, wizard, configuration, script mutations, graph reconciliation). Ensure all user-originated mutations respect exclusive lease; reconcile/system operations must still be safe and authenticated.
- [ ] Test lease status/acquire/renew/release over mesh. Inactive-tab lease updates, disconnect/expiry, session UUID semantics, and multi-host locking must remain correct. Add automated tests for contention and rejection.

### P1: actual editor instance extraction (architectural requirement)

- [ ] Define a reusable, GTK-independent `GraphEditorState` (document, page, revision, history, selection, dragging, wiring, viewport, pending submissions, lock, backend target). Use ownership/lifetime methods instead of moving values between file-static globals.
- [ ] Move **remaining** canvas gesture and drawing state from file-scope `gtk.server-routing.c` variables into the tab/editor instance. Attach instance to widgets via `g_object_set_data_full` or signal user-data. No active-global pointer rebinding in normal callbacks.
- [ ] Move async GET/PUT, backend property requests and inventory into per-editor backend objects, with explicit target (transport profile + signed mesh owner) and generation/revision/request correlation. Pending operations must survive switching tabs.
- [ ] Migrate the remaining GTK toolbar, geometry, page operations, annotation controls, schematic/rackbay views, selection and context menus into **one shared** editor widget/control contract consumed by both Local and Remote.
- [ ] Remove the hidden original `routing_page_widget` singleton/staging dependency once all host instances are independently constructed. Also eliminate `server_entry` as the global source of host identity; use target from each editor's backend.
- [ ] Eliminate all remaining differences in toolbar organization, pin behavior, block creation, wires, snapping, keyboard shortcuts, selection and the fullscreen contract. Ensure one `Remote…` launcher in the top notebook.
- [ ] Move per-tab lock ownership into a real backend/session instance; treat lock loss while editing as read-only immediately, protect draft, and surface holder identity. Avoid lease reuse after reconnection with different authenticated session.

### P2: typed graph pages and subprocess integration

- [ ] Finish compound page conversion: name prompt, create page, move selected graph, create paired trunk/compound connector; persist outer symbol shape and bundled controls/positions.
- [ ] Enforce per-page block families in both model/validation and GTK menus: native Graph, GStreamer-only, GNU Radio-only. A worker subprocess page cannot depend directly on native graph pins until its host boundary is explicit.
- [ ] Migrate Pipeline/SrvPipeline enumeration functions to typed page/block management, then retire those tabs without parallel legacy pathways.
- [ ] Finish GNU Radio/GStreamer subprocess launch, endpoint wiring, lifecycle, error reporting and safe hot swap. Do this only after editor ownership and graph validation are stable.
- [ ] Test graph revision rollback/conflict, rejected syntax, physical sound-card changes, rig delete, worker crash, and recovery (no live graph modified by UI-only operations).

## Specific source hotspots

- `rrclient/gtk/gtk.server-routing.c`: `remote_host_editor_build`, `remote_host_editor_activate`, `remote_host_tabs_sync`, `server_changed`, `audio_result`, `gtk_server_routing_result`, and all `audio_canvas_*` callbacks. **Currently separate widgets, but not separate controllers.**
- `rrclient/gtk/gtk.audio-routing.c`: shared top-level notebook and Local editor; `gtk_server_routing_bind_host_tabs` caller, fullscreen/focus behavior and `Remote…` launcher.
- `rrserver/events.admin.c`: exclusive lease, `admin_routing_config`, rig backend and deletion; audit other mutators.
- `librustyaxe/librustyui/`: patchbay document/history/renderer/GTK controls, shared owner and schematic helpers.

## Runtime acceptance smoke test

1. Open Local and Remote host A and host B; confirm distinct live `GtkDrawingArea` objects and no reparenting.
2. Edit A, leave its draft and selected blocks, switch B and edit; switch A and verify document, Undo/Redo, viewport and selection are not B's.
3. Two accounts contend for A: one owns lock; the other sees username/session/server and can view, but cannot modify. Disconnect holder; lock becomes available, without stale ownership.
4. Open A over signed mesh; open B on the same transport; ensure replies and releases apply to the correct immutable mesh owner.
5. Introduce external graph revision while A is inactive: conflict preserves parked draft; export works; discard leaves server graph unmodified.
6. Verify Local and Remote toolbar/menus/keyboard/drag/auto-place/compound behavior match.
7. Leave Remote fullscreen, return to Chat: input, bottom tabs, clock, and layout remain intact.
8. GNU Radio/GStreamer page type guards reject invalid block families both before display and on server validation.

## Rules

- The editor currently has separate host GTK widgets, **not** fully independent editor/controller instances.
- Do not mask missing capabilities by calling them finished or retain legacy duplicate pathways just to avoid changing beta APIs.
- Keep commits on `main`; build/test before further large-scale file-static migration.
