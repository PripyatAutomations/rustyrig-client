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
metadata from its own host, using the identical shared provider APIs.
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
