# Portable typed DSP pages

Typed pages are *definitions*, not hidden routing backends. A GStreamer,
GNU Radio or LV2 page contains provider-native blocks and explicitly
connected pins. Ordinary PCM, PTT, CAT and sound-card blocks stay on Routing
pages. A pipeline never acquires hardware or TX permission merely by existing.

## Portable model

- Local and Remote use the same `librustyrig` compound catalog format,
  typed page enum and factory identity: `gst:<factory>`, `gr:<block>` or
  `lv2:<factory>`.
- Per-page graph definitions use `page.<page-id>` in the compound catalog.
  Local saves the catalog in the client database; Remote stages it in the
  server's revisioned PCM graph document. On transfer, the definition ID
  and its saved page binding must be reconciled with the destination page.
- A page's factory block coordinates, native provider, instance ID, ports,
  properties and explicit wires are the future pipeline generator input.
  A transferred definition cannot silently substitute missing plugins,
  routes, resamplers or converters.
- An element available on the client may be absent on the server. The
  destination must inventory and validate factories/pads before activation.
  The source definition remains editable even if a destination plugin is
  unavailable.

## Discovery and menus

The shared Add palette groups installed GStreamer element factories by
GStreamer class (Type / Subtype / Factory). GStreamer LV2 factories appear
on LV2 pages only. GNU Radio uses installed GNU Radio Companion
`*.block.yml` descriptors (with `GRC_BLOCKS_PATH` supported) and needs no
Python interpreter in the server process merely to display the catalog.
GRC definitions are metadata, not proof that their Python/C++ runtime
blocks are installed and loadable.

Remote discovery comes from the selected server via the authenticated
`audio-plugin-catalog` admin action. That catalog now includes the
server's own native GStreamer/LV2 PCM pad templates and statically typed
GNU Radio Companion stream pins. The Local editor obtains the equivalent
metadata from its own host, using the identical shared provider APIs and
`fwdsp --catalog-json`. Neither host initializes GStreamer in-process.
A remote page never silently uses the local machine's factory registry.

GStreamer pads declared `ALWAYS` become normal pins. `REQUEST` templates
such as `tee.src_%u` produce individually addressable `src_0` and
`src_1` pins; additional request pins can be discovered in the shared
Complex Block workbench. They are still only definitions: GStreamer must
request/validate concrete pads at worker activation. No hidden tee,
queue or resampler is inserted.

GNU Radio's native GRC YAML parser recognizes statically declared
complex/IQ and real stream ports. Dynamic multiplicity, unresolved
parameter-dependent data types, messages, non-audio GStreamer caps and
other uncertain provider descriptors remain unbound until explicitly
typed and validated on the host. A user cannot gain a working connection
merely by dropping a factory.

Both editors render the same block faceplates and independently stacked
left/input and right/output pins, with an outline/shadow from the page
tint. The typed page also shows **Complex Inputs** and **Complex Outputs**
connectors and explicitly exposed binding wires. Those public pins form
the page's reusable **Complex Block (IC)** interface.

## Stable canvas coordinates and IC boundary

On native GStreamer and LV2 pages, block positions are stored in absolute
canvas coordinates. Dragging a block does **not** recenter the other blocks,
rebase the page, or move the INSIDE connector. INSIDE sits at x=20; newly
added native elements begin at x>=300 to leave room for the connector.
Older saved positions are not rewritten implicitly, even if an older
element happens to overlap the INSIDE face; it can be moved deliberately.

The same positions are used for drawing, selection and drag hit tests on
Local and Remote pages. Movement changes the definition, not an existing
IC instance's runtime state; each outside placement continues to be
isolated and has only the explicitly exposed public pins.

## GStreamer compilation

`rr_gst_pipeline_generate()` accepts a compiled typed compound plan.
It produces deterministic launch syntax with stable generated aliases and
explicit named-pad links. It rejects foreign providers, invalid factory or
pad identifiers, unresolved endpoints, and multiple connections to a
single pad. It does not automatically insert a tee, mixer, caps filter,
queue, resampler or audio device.

The shared Complex Block editor offers **Preview Pipeline** and **Export**.
Exported launch text can be used with future fwdsp worker integration or
explicit static-configuration pipelines; no GUI is required for headless
servers to continue supporting handwritten configuration.

## Built-in codec pages

In a writable **Local** Complex Block library, **Codec Defaults** creates
inert draft GStreamer definitions using the exact familiar configuration names:
`pc16.rx`, `pc16.tx`, `opus.rx`, `opus.tx`, `oggv.rx`, `oggv.tx`,
`flac.rx`, and `flac.tx`.
The shared codec-default inventory uses the **same** fwdsp built-in launch
strings as the headless runtime, so the GUI does not maintain divergent
encoding recipes. **Codec Defaults** is also available for existing libraries
and Remote workbenches. Existing published definitions are never replaced.

When `fwdsp --parse-pipeline-json` can resolve a built-in pipeline, the page
contains discovered elements and actual concrete pad cables, including tee
request pads. Dynamic links (such as the Ogg demuxer's stream-dependent pad)
may be unresolved without flowing media: such pages remain explicitly
*partial* source-backed graph drafts. Missing plugin dependencies yield an
inert reference-only page with the complete original launch string. **Neither
case activates a worker or claims to recreate an executable codec path.**
The preview/export action displays the original configuration, not a lossy
reconstructed launch string. All eight names are available as catalog
definitions on all platforms, but the completeness of their
rendered graphs depends on installed plugins and pads. Remote defaults
remain source-only pending owner-side pipeline inspection RPC.

Click **Save** to persist draft definitions. Import Saved Codecs… can
separately read a hand-authored `[pipelines]` config, but only accepts
representable complete links; replacing an existing definition requires
explicit confirmation. Remote import awaits selected-server validation.
Static configuration and headless fwdsp codec pipelines remain supported
until equivalent IC pin execution is built and validated.

## Saved codec pipeline import and reusable instances

The operator-facing **Codec ID** (for example `opus` / a four-character
on-wire identifier) belongs to a *codec binding*, not to the GStreamer
element's factory or the IC definition's runtime name. A saved GStreamer
RX/TX launch string can be imported into a typed page definition, then
assigned an explicit codec identity and direction by the codec catalog.
Do not confuse codec identity with page number, display title or worker
identity.

**Import contract:** parse existing config-file pipelines into explicit
factory blocks, properties, caps, requested tee pads and cables; preserve
existing appsrc/appsink identities and record/transport output branches.
Never silently flatten a tee into a linear chain or infer a resampler,
queue, sink, source or hardware endpoint. If a syntax feature, dynamic
pad or caps constraint cannot be faithfully represented, show an import
error and retain the original source text unchanged. A preview/round-trip
comparison must precede activation. Static, headless pipelines remain
valid indefinitely.

A published IC definition is a reusable, versioned template. Dropping it
twice creates **two independent instance paths**, with separate fwdsp
worker identities, codec state, buffers, failure/retry accounting and
lifecycle. A definition change may update both *after* each instance
passes its own validation; editing one instance's parameters must not
mutate the other. Worker keys use the full instance path, never just the
shared definition ID or the codec identifier.

The user should be able to begin with **Import Saved Codec…** rather than
editing GStreamer launch strings. The resulting page is ordinary editable
graph data with per-element Add menus and discovered pins. The source
configuration remains inspectable, exportable and usable on systems that
never run the graphical editor.

## Current limits (do not report these as working runtime features)

- The typed Add menu and page rendering persist **descriptors**, not
  running GStreamer/GNU Radio/LV2 pipelines.
- PCM GStreamer/LV2 and statically typed GNU Radio stream pins are
  discoverable. Other native pad types, parameter-dependent pins,
  arbitrary request-pad multiplicities and live property schemas still
  need provider-aware validation. Use explicit workbench ports and wires
  for types not safely discoverable; never guess a caps conversion.
- The compiled launch description has **not** been validated against
  `gst_parse_launch()` on a destination host, nor hooked into fwdsp's
  prepare/activate/rollback process supervisor.
- No live hot-swap, cross-host execution migration, or run/stop controls
  are claimed yet. Those require explicit worker authorization, the
  destination's plugin/pad/caps validation, and a zero-fallback graph
  transaction. Client and server must share the same execution semantics.
- Static config-file pipelines remain permanently supported. The GUI
  generator must not replace or disable them.

## Planned execution transaction

1. Compile a saved page/compound to a provider-neutral, versioned
   worker plan and (for GStreamer) a validated launch description.
2. Validate the exact factory versions, pads, caps and required resources
   on the execution host; return errors pinned to offending graph nodes.
3. Prepare an isolated fwdsp subprocess without opening an unauthorized
   physical device or activating PTT.
4. Attach only explicitly wired external graph pins; atomically activate
   the prepared worker at a 20-ms graph epoch boundary.
5. Drain/retire the previous worker on success or roll back without
   changing the live graph on failure. Preserve configuration-file
   pipelines through the same worker lifecycle.
