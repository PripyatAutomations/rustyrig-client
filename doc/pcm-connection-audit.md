# PCM patch connections: restrictions and executor support

Audit: 2026-12-09. This is a policy for Routing and SrvRouting, not a
second list of port names or a GTK-only source of truth.

## Rules that must remain

- Connect typed **output -> input** only. No output-output or input-input
  connections, no feedback cycles, no duplicate identical edge.
- Respect the sink's declared input multiplicity: a single-input processor
  cannot accept an additional source; a mixer can. This is a **destination**
  limit, never a limit on an output's fan-out.
- Reject unsupported signal types and incompatible formats at the executing
  backend. An unresolved/disabled endpoint may retain a **pending** wire, but
  must not claim live audio flow.
- No implicit RX-to-TX route. Permission checks and TX/PPT gating remain
  authoritative at the server or local executor.
- A sample-rate conversion is a real DSP operation, not a visual wire alias.
  Do not label an ordinary wire as resampling, or accidentally insert a
  second converter in the main RX -> HQ signal path.

## Restrictions removed in this pass

- The AF Waterfall is a *passive* analyzer, not a 16 kHz-only processing
  filter. Its input accepts 16/44.1/48 kHz S16LE mono or stereo.
- RX (16 kHz) and HQ (44.1/48 kHz) mixer outputs are PCM producer taps,
  allowing multiple analyzer/recorder/speaker consumers concurrently.
- A passive view does not replace the existing mixer-to-speaker connection.

## Restrictions still awaiting executor work

| Area | Existing limitation | Direction |
| --- | --- | --- |
| Non-mixer utility effects | Legacy processing loop receives 16 kHz mono | Add a rate/channel-aware processor callback and reusable format conversion, then accept negotiated formats. |
| Mono utility from stereo mixers | Current inline utility requests resolve a single source ID and assume mono | Define channel selection (L/R/mono fold-down) as typed connection metadata. Avoid implicit downmix unless the consumer declares it. |
| GTK drag rules | `routing_drag_target` contains kind-specific and source-ID checks | Derive candidates from typed-port descriptors and executor capabilities; keep only UX hit testing in GTK. |
| Typed PCM ports | Two fixed nonzero rate fields must currently match exactly | Represent accepted rate sets/negotiated PCM caps; unknown rate must stay pending instead of silently accepted as runnable. |
| Legacy source routes | `routing_source_can_feed_mix` still uses node role and names | Replace with published output type/rate/channel and destination capabilities after all executors use typed ports. |
| Server parity | Client utility model and SrvRouting execute via different engines | Share port compatibility and validation in librustyrig; delegate actual DSP adaptation to each executor. |

## Tests that should gate the next refactor

- Connect an AF viewer to either `rx.mix` or `hq.mix`, and preserve
  the existing speaker/recorder/resampler wires.
- Feed 16k mono, 16k stereo, 44.1k stereo, and 48k stereo S16LE to the
  viewer and verify one stable 16k analysis clock.
- Fan out one mixer output to two viewers; removing one should not affect
  the other or the mixer.
- Reject incompatible scalar/PCM connections, duplicate destination feeds
  to single-input processors, cycles, and unpermitted TX connections.
- Compare client and server port rules, including disabled and pending edges.
