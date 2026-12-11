# Ordinary-room voice transport

## Runtime state

The voice path is separate from rig CAT/PTT, private calls and SDR receivers.
Only an authenticated member of an ordinary (non-rig/non-SDR) room can join
room voice. The protocol is `msg.type=roomvoice`, with `join`, `joined`,
`leave`, `left`, `talk`, `status`, `changed`, and `speaker-left` operations.

`/roomvoice join|leave|on|off|status [#room]` exercises the core. In GTK,
hold the microphone button in an ordinary room and release to stop transmitting.
The active speaker count appears on the button. This PTT never asserts CAT/PTT.

A room uses a single compressed codec negotiated from its participating
clients and their declared usable voice bandwidth. PCM16 is never selected.
The presently implemented client-side room encoder/decoder is 16-kHz mono Opus,
using a 20-ms packet clock. Each server-authorized speaking participant
receives a distinct slot (1..128); the room owner forwards the original
compressed packet with the slot byte prefixed. Each listening client uses an
independent Opus decoder per speaker and sums the streams through its normal
speaker mixer. The sender does not receive its own track. On departure, the
server issues `speaker-left` and every listener closes that single decoder
and mixer input.

The microphone callback only submits PCM to a bounded core queue (12 × 20ms);
encoding and network writes run in the core domain, not the capture callback.
A single room has configurable concurrent-speaking and aggregate-bitrate
limits, and a configurable room PTT timeout.

## Server template

The server clones a three-node routing model for each live room:
`roomvoice.source → roomvoice.mixer → roomvoice.broadcast`.
The transparent compressed relay is admitted through that graph. PCM summing
currently occurs in listeners, rather than in a server DSP block. The graph
clone is destroyed after the last room-voice listener leaves.

Configure subsequent clones in `rrserver.media.cfg`:

- `roomvoice.template.max-speakers=4` (1–16)
- `roomvoice.template.frames-per-second=64` (10–100)
- `roomvoice.template.bandwidth-ceiling-kbps=8192` (24–8192)
- `roomvoice.max-ptt-seconds=180` (1–1800)

Changing template settings affects new clones; it does not silently rewire
running rooms. These settings are not yet an editable SrvRouting canvas
template with arbitrary audio/CV pins and server DSP execution.

## Mesh boundary

Only the authoritative owner of a room may instantiate its voice graph.
Joining voice on a known remote-owned room currently fails explicitly:
`Remote room voice requires a mesh media attachment`. **No cross-server
room-voice audio relay is implemented.** Do not bypass the admission check.
Mesh support needs authenticated owner-scoped stream grants, end-to-end
speaker-slot mapping and revocation, bounded transport forwarding, and
recipient room-membership enforcement at both ends. Radio media-channel
mapping and its rig PTT permission are not substitutes for room voice grants.

## Verification gates (not yet certified by a live two-client test)

1. Two local clients in an ordinary room: join, hold PTT, hear Opus,
   release; no rig PTT, KEY, CAT or modem TX state changes.
2. Two or more simultaneous talkers: separate decoded voices, no server
   reencode; pressing and releasing one key leaves other speakers playing.
3. Forced bandwidth renegotiation: codec/bitrate change disables microphones,
   announces the reason and requires explicit re-key.
4. Speaker disconnect, PART and reconnect: decoder stops, slot is safely
   reused and no orphan mixer inputs remain.
5. Rig/VFO and any SDR namespace: voice join denied even if receiver metadata
   has not yet arrived. Remote-owned rooms: denied until proper mesh grants.
6. Delayed/replayed/wrong-session/unauthenticated frame: no capture or playout.
7. Under load: bounded capture, server packet rate, bandwidth and WS queues;
   frame drops rather than stale audio playback.
8. GTK and TUI: microphone UI and command controls remain independent of rig
   TX; no unexpected microphone activation when joining a room.

The native package CI is not a substitute for tests with two running clients
and real (or loopback) audio devices.
