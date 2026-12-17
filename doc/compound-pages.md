# Page compounds: A/B hierarchical schematic interfaces

Status: local GTK Routing implementation on `main`; native build and
interactive GTK verification still required. SrvRouting's independent
revisioned page/trunk authority has **not** yet been converted to this
page-as-compound workflow. Do not treat catalog definition editing as
live server graph execution.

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

* **Live server parity**: SrvRouting's separate route-page model needs
  the corresponding page-conversion, shape/control properties and
  revisioned persistence adapter. Do not show client-owned metadata as
  confirmed server execution.
* **Multi-domain atomic undo**: the C trunk graph conversion is atomic.
  The GTK host also migrates logic pages, floating widget settings,
  annotations, and provider-specific page assignments. Those stores
  need a common multi-domain history transaction for one-click undo
  after a complex conversion.
* **Nested live trunk-to-trunk bridges**: the core patch graph supports
  hierarchical delivery, but the current GTK live PCM trunk adapter
  cannot resolve every nested B→A bridge. Routing refuses conversion
  when it would create an unsupported connected outer-B bridge rather
  than silently losing audio.
* **GNU Radio execution**: the optional `rrgnuradio` worker planner
  is not wired to page compounds yet. Compound pages do not force
  subprocess boundaries.
* **Verification**: native C regression source is committed in
  `librustyaxe/librustyui/tests/test_patchbay_trunk.c` and needs
  a host build/GTK test before considering the feature release-ready.
