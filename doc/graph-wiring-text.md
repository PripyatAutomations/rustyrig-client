# Text representation of audio graph wiring (migration target)

Status: **proposed serialization / display syntax**, not yet an implemented importer or
replacement for typed graph persistence.

Each line describes one directed, typed graph edge:

```text
<owner-qualified-block-id>/<output-pin> > <owner-qualified-block-id>/<input-pin>
```

Example: mono microphone feeding the left TX mixer input, then the network TX
transport. These are **canonical target IDs**, not the current runtime's
`local.src.dsp0`, `tx.mix`, and `tx.transport` identifiers:

```text
local.audio.dsp0/output.mic > local.audio.resampler0/input.audio
local.audio.resampler0/output.audio > local.audio.mix.tx16/input.left
local.audio.mix.tx16/output.mono > local.transport.tx/input.audio
```

The 44.1/48 kHz native capture rate must be converted to the TX mixer's
16 kHz domain using a graph-owned resampler. The graph planner may insert
that processor automatically, but the compiled/executable wiring export
must display the conversion; no hidden capture-worker 16 kHz detour.

Monitoring is a separate edge, not a serial detour through the HQ playback
mixer:

```text
local.audio.dsp0/output.mic > local.audio.mix.hq/input.left  # when sample rates match
```

The server-owned rig TX graph has its own site-prefixed blocks, for example
`rplywv00.rig0.audio.mix.tx16` and `rplywv00.rig0.transport.tx`.
Do not pretend a client PCM wire directly joins server-owned blocks; the
network transport is an explicit boundary.

For presentation, a chain may be printed as
`source/output.x > processor/input.y > processor/output.z > sink/input.w`,
but an importer **must not** infer implicit pass-through, guess a port, or
connect a processor's input directly to another input. Resolve every pair
of ports through the descriptor registry. A more readable tree for splits
can repeat the producer on separate lines.

- IDs are lowercase, owner-qualified graph resources. Audio backends (ALSA,
  Pulse, WASAPI, CoreAudio) are device **properties**, not block-ID prefixes.
- A physical microphone is the device's PCM `output.mic` pin; a physical
  speaker is a PCM `input.speaker` pin. Pin direction always follows graph
  signal flow.
- Pin names are for human-readable export and scripting. Serialized executable
  cables carry immutable block identity, numeric port ID, signal type, and
  format. Pin labels are not used for executable compatibility.
- Logical audio devices are `local.audio.dsp0`, `local.audio.dsp1`, etc.
  Allocate the lowest **unreserved** index on addition; release an index only
  when the device and all graph/preset references to its identity are removed.
  Removing `dsp1` must never rename `dsp2` or silently reconnect an old
  `dsp1` cable to different hardware. Backend enumeration order must not
  change the assignments.
- Missing blocks, unknown pins, incompatible formats, cross-owner endpoint
  misuse, or dangling references must produce a diagnostic and remain
  disconnected. No automatic fallback routes, especially into TX.
- Export should be deterministic (graph ID, source port ID, destination block
  and port). Store a graph revision and device identity mapping separately.
- The future importer should validate the entire set and publish atomically;
  a partial import must never activate transmit paths.

Related: [routing namespaces](routing-namespaces.md),
[naming and typed ports](NAMING-AND-PORT-REWORK.md), and
[routing script API](routing-script-api.md).
