# Shared patchbay renderer ownership

RustyRig uses a **single GTK3 graph renderer** maintained in
`librustyaxe/librustyui`. Do not add new renderer geometry, type colors,
socket label layout, cable paths, faceplates, hit testing or auto-layout
algorithms to `rrclient/gtk/gtk.audio-routing.c` or
`rrclient/gtk/gtk.server-routing.c`.

The shared implementation is in
`librustyui/gtk.patchbay.render-impl.h`, with public declarations in
`librustyui/gtk.patchbay.render.h`. `librustyui/patchbay.wire.h`
provides the same wire geometry to drawing and picking.

The legacy files `rrclient/gtk/gtk.graph.c`, `gtk.graph.h` and
`gtk.wire-sag.h` are **compatibility wrappers** for installed client code.
When adding a new faceplate, port presentation, Rackbay rendering feature,
or geometry fix, change `librustyaxe` first.

Client Routing and SrvRouting still adapt their own data models into
`rr_gtk_graph_node_t` / `rr_gtk_graph_edge_t`; these view snapshots
are rendered through the same shared painter. The hosts keep the
device/SDR inventory, access control, live/staged operation policy,
server selector, persisted graph state and script instance ownership.
Rendering must not implicitly transmit, instantiate hardware, or run
RustyScript inside DSP callbacks.

The renderer is configured explicitly through
`rr_gtk_graph_set_appearance(style, decoration)`, which avoids reading
a RustyRig configuration singleton in RustyUI. Script/graph pin-role IDs
are numeric-compatible, but the painter does not include RustyScript headers.

For another application, compile exactly one translation unit including
`<librustyui/gtk.patchbay.render-impl.h>` or link the optional
`librustyui-gtk` library, then call `rr_gtk_graph_draw(...)` on your
view objects. The implementation retains its GPL-2.0-only licensing.

## One editor, backend adapters

The target is **one RustyUI editor controller** (`gtk.patchbay.editor.h`,
`gtk/patchbay.editor.c`) backed by two graph authorities. There must not be
separate implementations of the same pointer gestures, hit testing, node/pin
presentation, menus, canvas layout or schematic rendering.

The existing `rrui_gtk_patch_backend_t` is the shared editor contract:
`nodes`, `draw`, `hit`, `move_group`, `command`, layout history and
view callbacks. A backend may **reject** a mutation, but must not redefine
its gesture. In particular, the GTK editor never calls PCM, CAT/PTT, mesh
authorization or an audio scheduler; those remain backend operations.

| Concern | Editor owner | Routing backend | SrvRouting backend |
| --- | --- | --- | --- |
| Canvas renderer, pin/wire geometry | RustyUI | Graph snapshot adapter | Server graph snapshot adapter |
| Wheel semantics, pointer anchor, shortcut vocabulary | RustyUI | Local viewport storage | Server scroll adjustments |
| Selection, marquee, drag, menus, pages, history UI | RustyUI (migration target) | Persist local presentation | Persist server presentation |
| Connect/disconnect and validation | Backend interface | Client graph transaction | Admin graph transaction |
| Live state, permissions, retries | Backend interface | Client PCM executor | Owner-scoped server revisions |
| Auto-plumb, signal/rate conversion | Graph authority | Client planner | Server planner |

**Compound hierarchy workbench (December 17, 2026):** the shared
`rrui_gtk_patch_editor_t` backend now exposes optional hierarchical
navigation, contextual **Open Internal Schematic**, **Edit Shared Definition**,
**Make Independent Copy**, and **Collapse Selection** commands.
`rr_gtk_graph_node_t.compound_symbol` renders an IC-like marker through
the shared RustyUI painter without replacing typed pins or geometry.
Both Routing and SrvRouting invoke the same
`rrclient/gtk/gtk.compound-editor.h` workbench via
**Add → Routing → Compound Library / Schematics…**. It renders the
core compound graph with two virtual glue blocks and normal wires.
The local catalog is stored in client preferences and the server catalog
is staged in the existing revisioned routing document. The workbench is
**definition editing, not yet live Routing graph instance plumbing**:
authority-specific parent-canvas block insertion, wire activation and
execution-provider scheduling are still outstanding. Server editing requires
the normal authenticated APPLY, and stale server/session saves are refused.

**Migration progress (December 2026):** both current canvases now call
`rrui_gtk_patch_viewport_scroll` and `rrui_gtk_patch_zoom_anchor` from
the common RustyUI editor header, with their backend-specific pan/zoom
application; the duplicate five-key shortcut tables now come from one
RustyUI definition. Schematic views already instantiate the shared editor.

**Still to migrate:** the non-schematic Routing and SrvRouting canvases
are still large, separate event handlers. Next move shared pointer
press/motion/release, hit-target handling, marquee selection, block
movement, wire actions and page switching to `rrui_gtk_patch_editor_t`.
Use per-authority `rrui_gtk_patch_backend_t` adapters; remove old handlers
when each feature is live, not before. Preserve graph transaction and
permission boundaries. Do not silently change the user's existing cables
or serialized layouts while converting either adapter.

A useful parity test constructs the same *view snapshot* for both
authorities and feeds it identical pointer/key events, checking that
hit targets, selection, viewport transforms, menus and visual output agree.
Graph mutation acceptance may differ only because the two backends have
different permissions and graph state.

Portability compilation is checked by
`librustyaxe/.github/workflows/gtk-patchbay-renderer.yml`.
RustyRig's existing graph shape, layout and server-routing tests remain
necessary before packaging or releasing.
