# Complex Blocks (IC): shared definitions and INSIDE connector

## New IC contract — v1.2.1-pre

### Separate GStreamer and native LV2 execution pages

GStreamer and LV2 **remain different page execution types**. A GStreamer
page is compiled for the `fwdsp` subprocess and can deliberately contain
LV2 plugins exposed as GStreamer factories. A native LV2 page is compiled
for the new isolated **`rrlv2dsp`** subprocess using Lilv, and stores
**canonical LV2 plugin URIs**, not GStreamer factory names. Both page types
reuse the same public INSIDE connector, IC instances, PCM wiring and
worker-supervision lifecycle. GNU Radio remains its own execution domain.

### Selecting and moving typed-page blocks

The rendered GStreamer and native LV2 nodes are editable blocks, even though
they do not appear in the ordinary PCM worker snapshot. Left-click a
block body to select it (the border is highlighted) and drag to move it.
Local positions are stored in the corresponding IC page definition.
Remote page moves require the editor lock and remain staged until Apply.
The INSIDE interface is not a movable plugin; its position is derived
from the page's nodes. Moving a block does not create wires or start
a DSP worker.

On an actual **GStreamer graph page**, use **Add → LV2 → Browse / Search
Effects…** to pick an installed GStreamer-wrapped LV2 factory. The
GStreamer and LV2 categories remain separate in the page Add menu, but
both use the GStreamer factory catalog and worker for that page. The
separate **LV2** graph page offers the native LV2 browser and its
`rrlv2dsp` execution instead. The same typed Add menu implementation
is shared by Local and Remote; Remote uses the selected server's
authenticated factory catalog rather than substituting local plugins.

This is an intentional architecture refinement, **not** a compatibility
requirement. Small-scale prerelease development should refine the schema
rather than retain alternate legacy execution paths indefinitely.

**All supported patchbay wire types can exist inside these pages**, and
none can cross the page boundary except through the one public **INSIDE**
connector. An instance of an IC gets its own private block wiring, plugin
state and subprocess identity; two placements of the same definition do
not share running signals. The graph editor accepts BOOL, NUMBER/CV, PCM,
SERIAL, SPECTRUM, STRING, IQ, REAL, MIDI, MESSAGE/RPC and registered
additional signal IDs. It checks type and clocks rather than forcing
non-PCM signals into audio.

Native LV2 pages compile to one `rrlv2dsp` subprocess per placed IC.
The current **v4** native worker runs a bounded DAG of mono LV2 effects
with PCM fan-out, explicitly enabled joins, and internal type-safe CV
and MIDI wires. CV ports use `cv:<LV2 symbol>` and Atom MIDI ports use
`midi:<LV2 symbol>`, allowing MIDI inputs and outputs on the same effect.
Internal CV and MIDI edges are scheduled within the same private instance.
The compiler follows actual wires, not editor placement order, and
rejects execution cycles and unsupported plugin port contracts.

**Valid graph wiring is not the same as runtime backend support.**
Native LV2 execution now supports PCM/CV/MIDI internal edges, typed CV and
MIDI outputs across INSIDE to **other placed ICs**, and self-clocked
MIDI instruments with no PCM input. The standalone `rrlv2dsp` process
advertises standard LV2 host options, and the GTK Add LV2 dialog lists
installed plugins and imports numeric/CV/MIDI port symbols via the external
process. The user still decides which private pins to expose publicly.

The preview runtime remains mono with one public PCM output; native
stereo/multi-output taps, sample-accurate MIDI, SysEx, generic MESSAGE/RPC,
other non-LV2 typed execution adapters, and server-side LV2 activation
are still unfinished. Unsupported worker configurations fail explicitly,
without hidden conversions or shared state between IC placements.

### Connecting CV and MIDI to a placed native LV2 IC

The local core now consumes **saved parent-graph typed cables** for both
control domains. No unconnected controller, physical device, or raw worker
name may address a private LV2 effect.

1. On the **native LV2 definition page**, use **Add LV2** to choose
   an installed plugin URI. The editor queries `rrlv2dsp --describe`
   to create its real NUMBER/CV and MIDI sockets (for example
   `cv:cutoff` or `midi:events`). Alternatively use **Add Pin** to
   create missing typed sockets manually. Use **Expose Pin** to publish
   only the desired inputs or outputs through INSIDE, such as `CUTOFF`
   and `NOTES`. Choose the instrument role for a synth with no PCM IN.
2. On the outer **Routing** page, place an IC instance of that definition.
   Use **Add → Routing → Numeric CV Source…** to name an **existing**
   numeric source (for example `control.myknob`). This creates the typed
   `value` output socket; it does **not** create a control device.
3. Alternatively use **Add → Routing → MIDI Event Source…** and supply
   `midi.<configured-alias>.ch<1-16>` (for example `midi.keys.ch1`).
   It creates a typed `midi` output socket, not a new MIDI device.
4. Connect `value → IC.CUTOFF` or `midi → IC.NOTES` with normal graph
   cables and **Save**. The shared graph validation rejects cross-typed
   MIDI/NUMBER connections.
5. Once the native worker is READY, numeric sources are polled on the
   existing core audio-control reactor; changes are dispatched to the
   exact mapped CVPort. The MIDI driver already queues normalized events
   onto the same core reactor; matching typed graph cables forward MIDI
   short messages into the worker's bounded Atom-event input.

The control path is rate independent of PCM: it does not make implicit audio
wires, change clocks, or grant TX/PTT. A missing CV producer sends a neutral
zero; deleting a saved CV/MIDI route releases the old value/notes when the
worker still exists, and disconnecting a MIDI device sends All Notes Off.
Events are **block-timed**, not sample-accurately timestamped.
Private inter-effect CV/MIDI wiring now executes within the worker;
publishing auxiliary outputs through INSIDE, instrument/synth pages without
PCM input, server-side execution and actual device/audio testing remain
open.

The exact shared DSP subprocess framing, modem fd contract and server
backend worker architecture are documented in
`librustyrig/doc/worker-subprocess-interfaces.md`.


### Native GStreamer/LV2 IC execution (development smoke test)

The local client already has an IC PCM runtime in `rrclient/ic.runtime.c`.
For *linear mono* S16LE definitions with exactly one public input and output,
it compiles the saved definition to a native-clock fwdsp worker. GStreamer
pages can contain both `gst:` elements and LV2 elements identified by their
**GStreamer factory names** (`lv2:`). Native LV2 pages compile
independently to `rrlv2dsp` using canonical LV2 URIs. GNU Radio,
multi-output/tap pipelines, and branched GStreamer pages are not executable
through this conservative fwdsp recipe yet. Only explicitly saved Routing cables become audio routes.

The worker receives one bounded silent 20 ms frame after startup, before
the READY check, to let a live appsrc complete asynchronous PLAYING.
Its output is discarded until that *instance* is acknowledged and reconciled.
That warm-up is not an audio wire, does not add resamplers, and grants no TX
or PTT access. Edits or retargeting that change the definition, rate, or
compiled pipeline retire the previous worker generation; pending PCM
frames from that generation are discarded.

When ready to run the full developer build/test pass, exercise:

1. Place two instances of the same linear LV2/Gst IC with independent PCM
   inputs and distinct outputs. Confirm two worker identities and actual
   audio passing through the explicitly wired RX path.
2. Confirm both 16 kHz LQ and native 44.1/48 kHz HQ contracts independently;
   an unresolved AUTO rate must **not** silently pick 16 or 48 kHz.
3. Observe READY without manually forcing the first input frame. Verify no
   silent warm-up frame appears at an external mixer or TX endpoint.
4. Retarget one instance to a different definition **at the same revision**
   and verify only its worker changes, wires remain safe, and stale queued
   output/controls cannot affect the new generation.
5. Change a published numeric property on one instance through the core
   IC runtime API. Confirm the other instance remains unchanged and an
   unexposed property is rejected.
6. Disconnect the input/output wire, delete an instance, and stop/restart
   the client. Confirm no hidden audio or PTT route appears.

These are acceptance criteria, **not** claims that manual tests have passed.
The automatic `make test` suite also includes the headless compound worker
recipe and mocked native-fwdsp lifecycle tests.


ICs are a new feature; there are no deployed IC definitions requiring
legacy migration. The target is one reusable `rr_compound_catalog` model
for Routing, GStreamer, GNU Radio, and LV2.

Each definition has exactly one logical **INSIDE** master connector
*within its schematic*. Its exposed typed pins and their internal bindings
determine the public interface. Every placement adds a distinct outside
**IC block**; any number of instances may reference the same definition.
Outside placements mirror the shared interface but have independent stable
IDs, runtime state, and user-editable labels. The old two-connector layout
referred only to separate virtual INSIDE-input and INSIDE-output blocks,
not to the number of outside IC instances. Changing the outside label does
not change the definition, its socket IDs, or any other placement.

The shared GTK compound workbench now paints a single INSIDE connector
instead of separate virtual inputs/outputs. Specialized typed pages also
label their single master interface **INSIDE**, with unbound SPARE controls
for creating public input and output pins. Local catalog placements and
server document add-on placements both persist independent labels.

**MESSAGE and RPC boundary:** the headless catalog accepts typed MESSAGE
bindings (including RPC REQUEST/REPLY) on INSIDE and lowers their outside
instances to explicit typed graph wires. Remote Routing's **Messages
(Advanced)** menu now stages RPC Client and RPC Service add-on blocks
with request/reply ports; their saved wiring projects into the shared
MESSAGE graph. The server now has a control-thread adapter to the preexisting
`rpc.services` method registry and `rpc.pending` replay ledger. The
adapter uses the exact authenticated mesh origin, expiry, and saved RPC
REQUEST/REPLY cables; replies to network callers must go toward that
same authenticated peer. An outbound RPC Client API also registers
correlation IDs before using its single saved Remote Trunk.

**Still required:** native compile/2-server interoperability verification,
wiring a user-facing RustyScript request action to the server API, UI
readiness and diagnostic subscriptions, and the larger native Routing-block
IC converter. The built-in server RPC methods are read-only and default
denied unless explicitly enabled. No graph wiring enables arbitrary
remote methods, script execution, TX/PTT or a new mesh capability. No remote call, TX/PTT or arbitrary script execution is granted
by adding or wiring these blocks.
The existing **Add → Special → Complex Block (IC)** menu is retained as
the way to insert published definitions.

**Integration boundary:** existing native Routing block instances must still
be captured into reusable Graph definitions with their real graph wiring
before retiring the old page-to-paired-trunk IC converter. Ordinary A/B
trunks are not obsolete. The old implementation below describes that
temporary path and should not be interpreted as the final IC runtime model.

---

# Page compounds: A/B hierarchical schematic interfaces

Status: local Routing and SrvRouting staging adapters implemented on
`main`. Native build and interactive GTK/server verification remain
required. The server editor stages compounds into its existing revisioned
audio-routing document; only authenticated APPLY activates and persists
that document. The separate Compound Library workbench does not execute
live server graph nodes.

The GUI labels the enhanced trunk interface **Complex Block (IC)**.
The internal C identifiers and persisted `compound` schema remain stable.
Each paired IC symbol carries **See pg N** in the schematic, including
print/export, regardless of whether its exposed terminals are wired.
The page number comes from its actual paired page ID.

GStreamer `tee` REQUEST pads are explicit named outputs (`src_0`,
`src_1`, etc.), never hidden fan-out. Local and Remote GStreamer/LV2
pages can discover host-native PCM pad templates, and GNU Radio pages
discover statically typed IQ/real stream ports from GRC YAML. All
three providers use the same Complex Block external binding model,
`rr_compound_graph_expose()`. The typed-page renderer now shows virtual
**Complex Inputs** and **Complex Outputs** connectors and their explicit
wires. This is editable schematic metadata; native provider workers
must validate and attach every boundary before data can flow.
Hand-written fwdsp configuration-file pipelines remain supported.

## User workflow

In **Routing → Add → Routing**, choose **Convert Current Page to
Compound…**. Enter **one name**. A new internal page is created and given
that title. The existing page becomes its parent, holding the compound's
A-side trunk/IC symbol. Existing visible block layouts, logic blocks,
PCM and serial block page assignments, LV2 effect layouts, floating
control widgets, annotations, background and viewport move to the new
page. The B-side trunk interface is created on the new page.

A and B use the normal trunk pair. The B/inside side retains the
connectable unassigned **SPARE** socket. The A/outside side hides only
that unassigned spare: every assigned real channel is shown, with its
existing type/direction/role. The outside title reflects the *current*
internal page title; it is not permanently set to "Trunk A".

Double-click the **body** of the outside block to enter its page.
Double-click the inside B body to return to its parent. Pins remain
connectable, not navigation targets. Right-click the compound for
**Complex Block Properties** and **Open Internal Schematic**. Normal trunks
retain their old Properties/Send to Page/Delete actions.

### Faceplate shape and controls

**Complex Block Properties…** lets you pick one of the shared schematic
silhouettes (rectangle/IC, logic-gate shapes, utility, capsule, modem)
and mount existing child-page controls: knobs, sliders, toggles,
meters, LEDs, numeric text. Each mounted control is a **reference to
the same control UUID**, NOT a new generator or data path. The existing
provider's GtkRange/toggle handles live value changes and permission
gates. The renderer uses the provider's observed value and shows an
unbound control as unknown, not as a confirmed zero.

The properties grid manages mounted controls' local X/Y coordinates.
Controls can also be **Shift-dragged** directly on the parent IC face.
Ordinary dragging operates the control; momentary toggles release on
button-up. Double-click a mounted control to present its original
control panel. Mounted face references that have lost their original
controls remain visible and can be unmounted from Properties.

The face's height expands when a mounted control is placed below the
trunk's pin rows. Stable IDs are not derived from display order,
geometry, labels, or UI zoom.

### Server SrvRouting adapter

**SrvRouting → Add → Routing → Convert Current Page to Compound…** asks
for a name, then stages one new internal PCM route page, moves the
page's original server-owned nodes (including saved offline placements)
and their existing trunk ends, and creates a paired A/B trunk. The A
symbol remains on the parent page; its title follows the internal page
name. The B interface lives on the child and has the SPARE connector.

Double-click A to enter the new schematic, or B to return; the context
menu also provides navigation and **Complex Block Properties…**. The server
faceplate supports the same shapes and up to 16 named, typed mounted
control references with saved X/Y positions. Double-click a mounted
control to open the **original** provider's typed Properties dialog,
including its normal permissions. A missing provider appears unbound
rather than producing a synthetic value or authorization.

The operation stages **one complete** `rr_audio_route_document_t`
change: pages, block placements, paired trunk metadata, shape and
face references are serialized together. Undo and redo restore those
same fields as a single server graph snapshot. They are never saved to
client-owned separate trunk settings, and a normal trunk delete/move
cannot orphan the compound. APPLY still uses the existing server
revision/conflict and activation path; there is no special compound
network command.

This conversion currently moves the server-owned PCM document, **not**
client-local GPIO state or the separately stored per-page annotations,
background and viewport. Do not treat those unrelated stores as
converted or included in server graph undo. The server faceplate
delegates adjustments to existing provider dialogs, whereas the local
Routing face supports direct knob/slider manipulation and Shift-drag.

### Persistence and transactions

The authoritative logic graph supplies page IDs. The shared trunk
model's `rrs_patch_page_ensure_id()` mirrors exact IDs, including
deletion gaps; it never invents placeholder pages. Conversion uses
`rrui_trunk_compound_into_page()` on a graph candidate and commits
through a single `rrs_patch_graph_restore()` after validating all
connections and nested ownership. The model has an independent
`rrui_trunk_compound_selection()` operation for creating a new page
from an arbitrary subset of patch-graph nodes. Boundary wires become
A/B circuits, preserving signal delivery in the C model.

`routing_trunks_save()` writes the child page's stable ID,
outside shape and each face-mounted control (UUID, label, kind,
X/Y) in the existing local trunk settings. Page titles/descriptions
remain in the logic page registry. Control widget state remains in its
original provider's settings. The original page's annotations,
background and viewport are transferred to the new page; the parent
returns to a blank/default presentation.

There is no base64 representation and no second live DSP graph.
Server graph edits still require their authenticated, revisioned APPLY
path. Compound metadata cannot authorize PTT, TX, devices or workers.

### Present limitations

* **Native verification**: the added standalone server routing
  regression `make test-audio-route-compounds` covers create/undo
  snapshot, nesting, face controls and parser round trips. Neither it
  nor a native GTK build has yet been run in this environment.
* **Full multi-domain undo**: the revisioned SrvRouting graph has atomic
  compound undo/redo, but local client-side annotation, background,
  viewport, floating widget placement, and separate GPIO state still
  lack one cross-provider transaction. Routing's compound graph
  conversion uses rollback on failure but its ancillary settings are
  not one unified history object.
* **Direct SrvRouting face manipulation**: the server face displays
  mounted controls and opens the bound original property provider;
  live gesture adjustment and Shift-drag positions on A remain local
  Routing-only. Server placement is edited from Compound Properties.
* **Nested live trunk-to-trunk bridges**: the core patch graph
  supports hierarchical delivery, but local GTK's live PCM adapter
  still rejects an already-wired outer B it cannot safely bridge.
* **GNU Radio execution**: optional `rrgnuradio` scheduling has not
  been integrated with compound pages. Compound boundaries do not
  imply subprocess boundaries.

## Backend-typed compound pages: Graph, GStreamer, GNU Radio

The long-term editor model is **one compound page format** with a declared
execution backend, not three separately implemented canvas editors.

* **Graph** (default): ordinary RustyRig PCM/control routing. Nested compounds
  flatten into backend islands as before.
* **GStreamer**: typed GStreamer factory elements, property descriptors, named
  ports, tees and taps. A completed compound becomes *one supervised fwdsp
  pipeline*, with externally exposed PCM/control pins on its A side.
* **GNU Radio**: typed GNU Radio blocks and connections compiled into a
  supervised flowgraph with the same public compound interface rules.

A page's backend is an execution *constraint*, not a visual skin. A compound
may contain nested pages; connections crossing backend boundaries require an
explicit adapter/transport block. No implicit PCM format changes, PTT
authorization, or worker spawning should follow from a drag gesture.

### Compilation and activation lifecycle

1. Snapshot the compound definition and expand nested references into a
   deterministic, versioned, typed plan. Stable instance IDs become named
   GStreamer elements so metrics, properties and faults map back to the same
   patchbay blocks.
2. Resolve block providers, property values and clock/format contracts.
   Produce a pipeline recipe with explicit input/output sockets and named
   monitoring taps. Validate without touching the currently active worker.
3. Compile a launch description and validate it against the target host's
   **installed** GStreamer registry (not GTK's local plugin registry when
   compiling a remote server graph). Reject cycles, missing plugins, invalid
   pads, missing queue boundaries, incompatible caps or unauthorized sinks.
4. Start a **candidate** fwdsp worker and wait for its real PLAYING/READY
   acknowledgment plus agreed PCM caps. Retain the old worker during staging.
5. Under an atomic graph activation revision, move PCM endpoints to the new
   worker, invalidate pending old-generation buffers, then retire the former
   worker. If the candidate fails, keep the original path running and report
   errors against the exact component/connection.
6. Persist the compound definition and selected compiled revision together.
   Preview, undo/redo and authentication must use the existing graph revision
   machinery rather than a parallel text-pipeline control path.

### Current implementation boundary

The **headless typed linear pipeline compiler** lives in librustyrig's
`libfwdspmgr/pipeline.recipe.{h,c}` as
`rr_pipeline_graph_recipe_compile()`. It validates named nodes,
factory identifiers, typed PCM rates, properties, unique edges, connection
order and complete topology without needing GTK/GStreamer in the host
process. It refuses branched graphs, feedback and implicit resampling;
branch/tee queue placement, real pad descriptors, registry validation,
worker hot-swap and graph-page UI are **not implemented by this stage**.

The pre-existing Pipelines tab and its model remain available while those
pieces are integrated. Do not remove it before the compound editor provides
equivalent import/export and an audited activation route.

## Remote host tabs

The embedded routing notebook uses **Local** for client-owned PCM and **Remote**
for server-owned revisioned routing. The redundant Pipelines/Srv Pipelines
notebooks are no longer constructed; GStreamer factories are available from
the shared compound workbench's searchable **GStreamer Element** picker.

Remote includes a host tab strip. Selecting an authenticated server from its
dropdown or using **+** opens one tab per (transport profile, signed mesh owner).
Revisiting that identity selects its existing tab. Tabs may use the verified
server name for presentation, but identities never derive from the label.
Switching tabs selects the same host through the existing authenticated server
selector, so all revision checks and authorized APPLY behavior remain intact.
Unreachable hosts cannot be switched to, and declining to discard a dirty
draft returns to the original host tab.

**Current boundary:** this first host-tab layer is a per-host navigation
workspace over the existing single Remote editor instance. It does not yet
retain separate uncommitted graphs or undo stacks simultaneously. Those fields,
including pending admin requests, document revision and mesh owner, currently
live in file-global GTK state and must be moved to a `RemoteSession` per host
before independent concurrent staging is safe. Do not duplicate
`gtk_server_routing_page()` while it still uses those globals.

## Strict backend page domains

A compound definition now persists its execution page type in the shared
`librustyrig` catalog:

* **Graph** accepts ordinary routing primitives and compound host instances;
  it rejects direct `gst` and `gr` primitives.
* **GStreamer** accepts only `gst` primitives; a normal routing page may
  reference the specialized definition solely as a subprocess compound
  through explicit public pins.
* **GNU Radio** accepts only `gr` primitives under the same restriction.

The model enforces this during block addition, page-type changes and catalog
parsing, not merely from GTK menus. The compound workbench asks for type on
creation and shows it in the breadcrumb. GStreamer registry enumeration is
available only on GStreamer pages. An ordinary Graph page cannot reference
internal GStreamer/GNU Radio blocks by direct block ID.

**Execution boundary:** the existing flattening compiler still needs an
opaque subprocess-island activation adapter before these typed pages are
executed. The initial page domain and rejection rules are in place; live
subprocess hosting, dynamic shared-memory/audio pins, and isolated per-host
worker replacement are not yet implemented.

## Opaque subprocess plans (implemented model boundary)

The shared compound compiler now deliberately emits **one opaque host node**
for any nested GStreamer or GNU Radio definition rather than flattening its
internal elements into the parent PCM graph. Each host records the definition
ID, immutable revision, execution domain, and stable instance path. Ordinary
routing cables resolve only to public host pins, with no internal element IDs.

`rr_compound_subprocess_plan_build(catalog, definition, error, capacity)`
compiles the private typed graph separately for the future worker manager.
Publication and catalog loading validate this private plan *as well as* the
outer graph, avoiding a validation bypass caused by opaque host lowering.
Internal properties are not exported yet; specialized definitions reject
property promotion. The outer host does **not** run until the worker
activation layer is implemented.

The regression test `tests/compound_graph.c` now verifies the host boundary,
private DSP plan, versioned identity, and rejection of foreign page blocks.

**Not yet wired:** launching the candidate fwdsp process, installing
explicit PCM tap sockets from published host pins, READY acknowledgment,
transactional cutover, and rollback. These must be added as a host provider,
not special-cased in each editor.
