## Shared block properties and server routing

The shared property provider supplies typed descriptors to GTK and RustyScript.
There is no separate script-only property schema. A block may expose any
number of properties, and `properties(id)` returns the currently discovered
descriptors (including types, writable state, bounds, choices and values).

```javascript
var fields = routing.block.properties("tone.detector_1");
var hz = routing.block.get("tone.detector_1", "frequency_hz");
routing.block.configure("tone.detector_1", {
    frequency_hz: 3100,
    threshold_dbfs: -42,
    tolerance_hz: 50,
    purity: 0.8
});
routing.server.audio.apply();
```

`routing.block.set(id, name, value)` and
`routing.block.configure(id, dictionary)` use typed, provider-validated
configuration. A multi-property update requires a provider supporting an
atomic configuration operation; it is never implemented as a sequence of
partially committed writes. The native script call returns whether a change
was accepted for staging/dispatch, **not** confirmation of remote activation.

SrvRouting graph block properties address the currently loaded, editable
document through IDs such as `rig.<uuid>`, `tone.<id>`,
`modem.<index>`, `sink.<index>`, `capture.<index>`,
`sdr.<index>`, and `trunk.<index>`. These are document identities,
not the text shown on canvas. The provider does not invent missing blocks.
Editing one property marks that document dirty, and does not immediately
rewrite a live server or authorize PTT. To persist/activate, the selected
server must be writable and `routing.server.audio.apply()` uses the
existing owner/superadmin, revision-checked audio-routing PUT and rollback.
An active save or revision conflict must be resolved using the latest
authoritative snapshot before reapplying.

The server also exposes typed property descriptors through authenticated
`audio-routing-property-list` and `audio-routing-property-get`
administrative actions. A single `audio-routing-property-put` carries
the block ID in `talk.target`, property name/value as typed protocol
fields, and the expected document revision in `talk.revision`. The
server constructs a new document snapshot, then enters the normal
revisioned graph save/activation path. Scripts are not allowed to bypass
that path. Rig/VFO live hardware controls remain separate authoritative
properties, dispatched through the authenticated object-property protocol
and the existing `rr_rig_control()` handlers.

# RustyRig patchbay scripting contract

The routing graph belongs to the client core. GTK, TUI, and RustyScript
must submit changes to the same core APIs; none may maintain independent
wiring or bypass permission checks.

## Addressing individual mono PCM pins

Each audio cable carries one mono channel. The patchbay displays **AUDIO**
regardless of whether its endpoint belongs to the left or right side of a
stereo block; the endpoint ID retains that distinction.

Use the read-only `routing.graph.ports(id)` to inspect the PCM input/output
ports visible in the current graph snapshot. Each entry has `address`,
`node`, `pin`, `signal`, `direction`, and `channel`. For example:

```c
var ports = routing.graph.ports("rx.mix");
// rx.mix/input.left, rx.mix/input.right
// rx.mix/output.left, rx.mix/output.right
```

`routing.graph.links()`, `incoming()`, and `outgoing()` now include
`from_pins` and `to_pins` for PCM edges. These arrays preserve true
channel masks: an L/R link contains *two separate mono addresses*, not an
imaginary stereo cable. Mono nodes expose `input.mono` or `output.mono`.
This is discovery/inspection only: graph wiring permissions and the
existing utility-specific port identifiers (`IN_L`, `IN_R`, etc.) are
unchanged. Non-PCM and plugin-specific ports require their native
descriptors rather than fabricated audio endpoints.

## Graph block and pin selection (local PCM snapshot)

The script control plane can query the core-owned routing snapshot without
holding DSP pointers or GTK objects. Selectors accept exact IDs,
a `re:`-prefixed GLib regular expression, or arrays mixing them. Regexes
match substrings unless anchored with `^` and `$`. Other strings are literal
IDs, including dots. Invalid patterns raise a script error.

```javascript
var all_blocks = routing.graph.blocks();
var sound = routing.graph.blocks("re:^local\\.dsp");
var several = routing.graph.blocks(["rx.mix", "re:^local\\.dsp"]);
var mix = routing.graph.block("rx.mix");
var inputs = routing.graph.pins("rx.mix", "re:^input\\.");
var left = routing.graph.pin("rx.mix/input.left");
var outputs = routing.graph.pins("re:^local\\.dsp", "re:^output\\.");
```

`routing.graph.blocks([selector])` returns an array of node descriptors;
`routing.graph.block(id)` returns a descriptor or `null`.
`routing.graph.pins([block_selector[, pin_selector]])` returns a flattened
array of PCM pin descriptors in graph order, and `routing.graph.pin(address)`
returns a descriptor or `null`. Unmatched arrays are empty. Selector arrays
contain at most 256 patterns.

Blocks can also be selected using snapshot descriptors and structured filters:

```javascript
var sources = routing.graph.blocks({type: "source", health: "healthy"});
var devices = routing.graph.blocks("re:^local\\.dsp");
var outputs = routing.graph.pins(devices, "re:^output\\.");
var active_mixers = routing.graph.blocks({type: "mixer", pcm_output: true});
var forty_eight_k = routing.graph.blocks({rate_hz: 48000});
```

Supported block-filter keys are `id`, `type`, `health`, `rate_hz`,
`channels`, `pcm_output`, and `read_only`. The first three accept exact
strings, `re:` regular expressions, or arrays of them; the others are
exact integer or boolean comparisons. A descriptor returned by `blocks()`
can be passed to `pins()`, as can an array of descriptors. Results are
still snapshots in deterministic graph order, not live pointers.

`type` describes a graph role (`source`, `processor`, `mixer`, or `sink`),
not necessarily a device family. Selecting sound devices by their ID
namespace remains necessary until graph producers publish a stable
`device_class` descriptor; don't infer hardware from a generic `source`.


These calls inspect the local graph snapshot, including registered typed
sockets. A typed socket is addressed as `block.id/socket.N`, where N is its
stable module-local numeric socket ID. Its human-readable `label` is included
for display but is **not** an identity. Typed descriptors include `socket_id`,
`signal_type`, `rate_hz`, and `allow_mix`. PCM pins retain their familiar
`input.left`/`output.right` naming. Remote endpoints, authoritative device-family classification, and object-style
`block.pins()` are not yet covered.
Graph mutations and transmit permissions remain enforced by the core.

## Utility blocks

`routing.utility.create(kind, slot, rate_hz)` creates a utility using a
stable 1..16 slot and returns `proc.utility.N`. Supported kinds:

- `gate`, `squelch`, `limiter`, `speech`, `noise`, `comfort`
- `switch` (A/B input), `split` (A/B output)
- `mono-mixer`, `stereo-mixer`, `resampler`

`rate_hz` is 16000, 44100, or 48000. For a resampler, 0 selects the
active HQ device clock; the low-rate bus must not be resampled back and
forth. Fixed slots make replays reproducible; creating an identical
existing block is tolerated.

`routing.utility.list()` lists active utility IDs.
`routing.utility.state(id)` returns the runtime state, including rate,
routing, muted state, control sources, COS, and threshold.
`routing.utility.ports(id)` returns **the shared core descriptors** with
stable names, signal type, in/out direction, allowed cable multiplicity,
units, range, valid/live value, and PCM clock. This is not a separate
script-side model.

`routing.utility.wire(id, pin, source, connected)` patches a named input.
Use `IN_L`, `IN_R`, `CONTROL`, `THRESHOLD`, or `REDUCTION_DB` as published by the descriptor. The last is Beep Buster’s numeric suppression input. `connected=false` disconnects the specified source from
a mixer/resampler, or clears a single-source input. The core validates
supported utility pins and prevents cycles; PCM formats are validated as
sources begin feeding the utility. These RX utilities cannot key PTT. For stereo mixers, `IN_L`
and `IN_R` are independent L/R inputs.

`routing.utility.set(id, property, value)` accepts `route` and
`route_b` (L/R/S/M), `muted_pcm` (Boolean), and supported DSP properties
such as `threshold`, `level`, `ceiling`, `offset`, `mode`,
`adaptive`, `comfort`, and `select`.
`routing.utility.remove(id)` deletes a utility through the core.

**All mutations are queued** on the core event domain. A returned true
means submitted, not applied. Consecutive creation, property, and wiring
requests preserve event order, but a script must not read the immediately
following state as proof of completion.

## Export and replay

`routing.utility.export()` returns a RustyScript source string that
reconstructs the current utility blocks, rates, properties, PCM cables,
control input and output routes, including muted state. The generated
commands use stable utility slot IDs and are safe to run against a clean
initialized audio session. A script can save the returned string using
its normal file APIs.

Example:

```c
routing.utility.create("mono-mixer", 1, 16000);
routing.utility.create("resampler", 2, 0);
routing.utility.wire("proc.utility.1", "IN_L", "soundboard.1", true);
routing.utility.wire("proc.utility.2", "IN_L", "proc.utility.1", true);
routing.utility.set("proc.utility.2", "route", "S");
```

The exporter currently covers **utility blocks only**. It does not yet
capture SDR enrollment, modem instances, LV2 plugin state, virtual rigs,
logic graph layout, GPIO, serial ports, or server permissions. Full-session
replay needs stable identities and descriptors for those block families.

## Recording infrastructure

Successfully applied utility edits now emit the value-copied
`client.audio.utility.applied` event with a
`rr_audio_utility_request_t` payload. A future macro recorder should
subscribe to *applied core edits*, not GUI clicks, so GTK/TUI/scripts all
record the same operations and failed edits are excluded.

A full recorder still needs change events for all other block families,
ordered transaction/acknowledgment IDs, secret scrubbing, and permission
revalidation on playback. PTT state must **not** be implicitly keyed
by replaying a saved graph.

## SrvRouting rig-group names

The green SrvRouting rig ownership frames have three client-local properties:
a **name** (normalized automatically to `[a-z_][a-z0-9_]*`), a
**display label**, and a free-form **description**. Open **Properties…**
from the green background's context menu or double-click its border or
title strip. The label and description appear together at the top of each
green frame. Long descriptions are visually abbreviated, but remain
complete in Properties and the scripting API.

A group name is unique within the selected server profile and is **not**
the physical rig's alias or UUID. Visual group metadata is stored locally,
keyed by server profile and stable rig UUID. It changes no server-owned
graph edges, CAT settings, or PTT privileges.

Read-only RustyScript lookups for groups configured in Properties:

```c
routing.server.rig_group.list("station_profile");
routing.server.rig_group.get("station_profile", "main_rx");
```

`list` returns an array of dictionaries and `get` returns a dictionary
(or `null` when absent). Each has `name`, `label`, `description`,
and the underlying `uuid`. Other applications can safely use the
normalized name without parsing the display text. These are **client-local**
visual names, not global server aliases.

## Remote server audio graph from client RustyScript

The client script API now supports:
- `routing.server.audio.refresh(profile)`: request the server's graph
  snapshot and port/rig catalog via the **same core admin command transport**
  used by `Srv Routing`
- `routing.server.audio.default()`: return the shared canonical RX graph
  bootstrap snapshot as a string, suitable for editing or saving as a macro
- `routing.server.audio.save(profile, expected_revision, snapshot)`:
  validate a snapshot locally and queue a revision-checked, authenticated
  server update. Only an owner or superadmin can apply it on rrserver.

These methods are asynchronous. `true` means the request was queued
locally; it is **not** a server acknowledgement or a successful save.
The caller must inspect subsequent admin results and refreshed revisions.
Do not assume an expected revision of zero on an existing server.

Neither client scripts nor the GTK editor can create remote TX/PTT
connections through this v2 RX graph. The new rig blocks are descriptive
until the underlying per-rig DSP graph and safety policy support them.
This interface is deliberately not a replacement for server authorization.

## Undo History and semantic action migration

Both Routing and SrvRouting provide a History toolbar button. The shared
librustyui browser displays retained graph snapshots and their capture
times, marks the current state and restores a selected revision. It
rejects a selection if the underlying history changed while the window
was open. Routing now captures a committed empty logic graph as a valid
initial state, even when no database record exists.

Local history presently covers logic graph snapshots, not the live PCM
graph or physical audio devices. Annotation history remains separate.
SrvRouting restores an editable staged graph; normal Apply, revision
checks and server authorization are still required. An in-flight Apply
or active drag prevents history restoration.

The companion librustyaxe semantic-actions branch introduces the
toolkit-independent action registry, RustyScript bindings, macro recording,
a generic numeric-socket patchbay adapter and remote-pin receiver.
See librustyui/SEMANTIC-ACTIONS.md in that branch for the library contract.
Those natives require an application-owned registry; their presence in
the library does not imply every existing RustyRig native is migrated.

Remaining integration work includes:
- Move all existing UI and native mutation paths onto shared model actions.
- Record successful asynchronous PCM/server acknowledgments, with exact
  inverses and transaction boundaries for multi-block operations.
- Expose a single chronological history and macro recorder to both editors
  and to headless/TUI hosts, including an inspector of live block objects.
- Register published endpoints and negotiate remote-pin payload types via
  rrprotocol; enforce subscriptions, leases, authorization and fail-safe
  invalidation. Never replay PTT authority.

## Confirmed utility property actions (macro recorder)

The shared semantic action registry also supports `routing.utility.property.set`
with GVariant signature `(usd)`: 1-based utility slot, property name, and
numeric value. For example, RustyScript can call:

```c
action.invoke("routing.utility.property.set", "(1, 'threshold', 0.45)");
```

The action invokes the existing core utility-property validator synchronously
on the client core context; a rejected edit is not recorded. Regular UI and
RustyScript utility requests are captured only upon the
`client.audio.utility.applied` success event, never upon enqueue. Replayed
action requests carry an internal origin marker so they are not recorded a
second time. Only property edits are implemented in this initial bridge;
other utility mutations invalidate an unpaused recording as incomplete, not
silently omit changes. This is an irreversible action for history purposes,
not a claim that arbitrary utility edits support undo.

This does not cover live PCM/sample data, PTT, hardware TX state or remote
server actions. Replay rechecks current permissions and block availability,
and does not recreate missing utility blocks. Existing UI actions must be
migrated into this shared registry with authoritative commit confirmations
before the recorder can reproduce them safely.

## Semantic action recorder — client control-layout integration

The shared RustyUI registry is now bound into the client RustyScript host
(`action.list()`, `action.invoke(id, tuple)`, `action.history.*`, and
`action.macro.*`). The first registered production action is:

| Action ID | Typed GVariant arguments | Result |
| --- | --- | --- |
| `routing.logic.layout.set` | `(a(sdddd))` | Atomic batch of existing control-block IDs, x, y, width, height |

Coordinates use graph units. Width and height are zero for non-note blocks.
For notes the supported dimensions are 120–1200 by 90–900. A batch rejects
duplicate or missing IDs, invalid geometry and unfinished drag previews; a
failed database commit rolls back every changed member.

In GTK, open **Debug → Macro Recorder**. Start recording, move existing control
blocks (including a group), resize an existing note, and stop. Copy the
generated RustyScript or save it to the user script root (not autoload).
The recorded source defines `/recorded-macro`; rename that command before
loading multiple recordings at once. Replay requires the original stable
block IDs to exist. Saving a file does not execute it.

The same registry is accessible headlessly, for example:

```c
action.macro.start();
action.invoke("routing.logic.layout.set",
              "([('gate.1', 100.0, 200.0, 0.0, 0.0)],)");
string source = action.macro.stop();
```

Real GTK/TUI/control-model saves are compared to the preceding committed
state. Only geometry-only transactions are adopted by the registry; a drag
preview is not a recording event. No note text, timer parameters, secrets,
signal values or full graph snapshots are included. Unsupported control
topology or text edits invalidate unpaused recordings rather than silently
omitting them. Paused changes intentionally do not enter the macro.
Other application domains (PCM, server routing, configuration, pages,
physical devices and annotations outside the shared control model) are
not captured by this first recorder.

The semantic layout history is independent of the existing Routing snapshot
history while the latter is being migrated. Imports/restores invalidate
semantic history; never assume the two histories have matching cursors.
The experimental split GTK/core mode disables the action registry until
its legacy shared-model ownership is resolved.

The headless `rrclient/tests/logic_macro.c` regression exercises actual
model commits, grouped layout transactions, RustyScript replay, validation,
persistence rollback, privacy and incomplete recordings.

## Read-only PCM provenance and associated VFO

RustyScript can query a PCM stream using the published, immutable core graph
snapshot. These helpers never rewire the graph or authorize a transmitter:

```c
void show_pcm_origin() {
    string source = "proc.utility.7.N2"; // exact stream ID
    dict path = pcm.provenance(source);
    if (path.status == "unique") {
        auto vfo_id = pcm.vfo(source);        // stable VFO identity
        auto dial_hz = pcm.frequency(source); // null if unknown
    }
}
```

- `pcm.provenance(stream_id)` returns `requested`, `status`, `vfo`,
  `frequency_hz`, `origins_found`, `visited`, `unresolved_leaves`,
  `complete`, and `ptt_authorized=false`.
- `pcm.vfo(stream_id)` returns the uniquely associated VFO identity, or
  `null` for unresolved, mixed, cyclic, unavailable, or unknown sources.
- `pcm.frequency(stream_id)` returns the uniquely associated VFO dial
  frequency in Hz, or `null` if unknown. This is not a demodulator offset,
  FFT-bin frequency, nor permission to transmit.

Statuses include `unique`, `ambiguous`, `unresolved`, `cycle`,
`limit`, and `unknown`. Multiple active PCM origins never silently choose
the first VFO. Source identities and snapshots are read-only; a missing
connection means unknown even if a similarly named rig is currently selected.

**Current integration boundary:** client-local core PCM snapshot edges and
source-associated VFO metadata. The shared `rrpb_provenance_trace` engine
supports arbitrary typed and boundary edges, but host publication of every
Remote Trunk / Complex Block boundary and remote VFO association is not yet
complete. Queries crossing unrepresented host boundaries must not claim a
verified VFO. Scripts run against the current snapshot, not an historical
routing profile. Call `routing.graph.ready()` before these queries.
