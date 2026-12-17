# Page compounds: A/B hierarchical schematic interfaces

Status: local Routing and SrvRouting staging adapters implemented on
`main`. Native build and interactive GTK/server verification remain
required. The server editor stages compounds into its existing revisioned
audio-routing document; only authenticated APPLY activates and persists
that document. The separate Compound Library workbench does not execute
live server graph nodes.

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
**Compound Properties** and **Open Internal Schematic**. Normal trunks
retain their old Properties/Send to Page/Delete actions.

### Faceplate shape and controls

**Compound Properties…** lets you pick one of the shared schematic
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
menu also provides navigation and **Compound Properties…**. The server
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
