# Ordinary-room voice transport

## Room-owned graph endpoints (December 2026)

Each joined ordinary voice room creates one stable pair in Local Routing:
`room.audio.v<32-hex-room-hash>.rx` and
`room.audio.v<32-hex-room-hash>.tx`. The hash is derived from the
case-insensitive room name and **not** a server-advertised catalog UUID.
It deliberately excludes the connection profile, relay and ephemeral stream
number. Radio/SDR rooms retain their owner-issued media UUID identities.

The RX endpoint is an actual 48-kHz stereo PCM producer. Individual 16/48-kHz
Opus speaker tracks are decoded and mixed in an isolated per-room engine,
then published only through that room's one saved RX graph route. A second
direct/relay subscription to the same room remains standby and does not
double the audio. Disconnect leaves a stopped block and its saved cables.

The TX endpoint is an independent, mono PCM sink. Its saved producer cable is
the only source of encoder samples, subject also to the selected room's
local mute, requested PTT, Boolean PTT wire and authoritative voice grant.
Changing or removing TX wiring cannot assert radio PTT. On first discovery
with patchbay Auto-plumb enabled, RX is wired to the selected playback
device's mixer and TX to the primary mono microphone when compatible.
Those are visible, persisted cables: disconnecting one saves an explicit
empty route and automatic discovery will not restore it.

Multiple rooms may receive simultaneously. The current GTK microphone/PTT
controls still select **one active room for transmission**; simultaneous
multi-room TX and a per-room Boolean PTT pin are not yet implemented.
The former shared chat.capture PCM selector no longer feeds the voice
encoder. PTT/TALKING controls remain separate from the PCM transport.

## Runtime state

The voice path is separate from rig CAT/PTT, private calls and SDR receivers.
Only an authenticated member of an ordinary (non-rig/non-SDR) room can join
room voice. The protocol is `msg.type=roomvoice`, with `join`, `joined`,
`leave`, `left`, `talk`, `status`, `changed`, `speaker-left` and mesh `frame` operations.

`/roomvoice join|leave|on|off|status [#room]` exercises the core. In GTK,
use the speaker button to join listening without transmitting. A floating
**Mic muted / Mic ready** control at the top-right of the chat transcript is
a **local hard mute**: it closes microphone capture immediately, discards
queued speech, and never touches rig PTT. It starts muted in GTK. Click it
to permit room voice, then hold the room microphone button (or press
Alt+Enter / Ctrl+Space in an ordinary chat tab) to speak; release to stop.
A room-voice tab intercepts these shortcuts even when muted, so no radio
is accidentally keyed. Rig/SDR tabs retain their radio PTT bindings.
The speaker count appears on the room microphone button.
The native client package depends on `libopus0` for the 16 kHz Opus codec.

A room uses a single compressed codec negotiated from its participating
clients and their declared usable voice bandwidth. PCM16 is never selected.
The client-side room encoder/decoder uses mono Opus with a 20-ms packet clock.
Normal rooms run at 16 kHz. If the room owner enables `/mode #room +H`,
all participating clients advertise HQ support, and their shared voice
bandwidth is at least 96 kbps, the room negotiates **48 kHz Opus** (20 ms,
960 samples per packet). This uses an independent native-rate microphone
capture pipeline and routes decoded speakers directly to the HQ playback
mixer. The server does not transcode. A legacy/limited listener triggers
a safe room-wide fallback to 16 kHz, with a codec/rate-change announcement
and microphone re-key required. Native 44.1 kHz capture currently falls
back to 16 kHz until the 44.1→48 kHz microphone resampler is integrated;
Opus itself has no 44.1 kHz mode.
For rigs and SDRs, `+H` is already persistent and announced as an HQ
*requested* media policy. Their existing 16 kHz encoding paths are not
yet upgraded to an automatically switching 44.1/48 kHz transport. Each server-authorized speaking participant
receives a distinct slot (1..128); the room owner forwards the original
compressed packet with the slot byte prefixed. Each listening client uses an
independent Opus decoder per speaker and sums the streams through its normal
speaker mixer. The sender does not receive its own track. On microphone release or participant departure, the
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
When a room is owned by a different mesh node, the home server forwards
`roomvoice.join|leave|talk|status` through the existing signed relay to
the authoritative owner. The owner independently verifies the authenticated
user@home-site resource grant, JOIN membership and room PTT before accepting
audio. A successful `joined` reply binds the owner-provided stream to that
client session and room. This grant is revoked on leave/PART/disconnect.

Opus packets use `roomvoice.frame` over signed owner-scoped mesh application
messages. The owner validates every encoded frame, then forwards it only to
current listeners using distinct speaker slots; the home server verifies
the signed owner's response and forwards it to the client. The client accepts
the frame only for its currently joined room. A bounded per-client home-side
rate limiter prevents arbitrary mesh-signature work.

The mesh forwarding path currently uses base64 in signed application
messages. It is functional in the control-plane design but **not the final
low-overhead binary mesh data plane**: the extra signing, database nonce
checks and base64 overhead should be profiled over LTE under simultaneous
speaker load. Native mesh media transport optimization remains to be done.
Radio media/PTT grants are never reused for room voice.

## Verification gates

1. Two local clients in an ordinary room: join, hold PTT, hear Opus,
   release; no rig PTT, KEY, CAT or modem TX state changes.
2. Two or more simultaneous talkers: separate decoded voices, no server
   reencode; pressing and releasing one key leaves other speakers playing.
3. Forced bandwidth renegotiation: codec/bitrate change disables microphones,
   announces the reason and requires explicit re-key.
4. Speaker disconnect, PART and reconnect: decoder stops, slot is safely
   reused and no orphan mixer inputs remain.
5. Rig/VFO and any SDR namespace: voice join denied even if receiver metadata
   has not yet arrived. Remote-owned rooms: denied without explicit owner-side mesh grants.
6. Delayed/replayed/wrong-session/unauthenticated frame: no capture or playout.
7. Under load: bounded capture, server packet rate, bandwidth and WS queues;
   frame drops rather than stale audio playback.
8. GTK and TUI: microphone UI and command controls remain independent of rig
   TX; no unexpected microphone activation when joining a room.

The native suite now includes a two-WebSocket local-room encoded-frame test
and a two-node pinned-mesh relay test. These do not prove that physical
microphone devices, continuous Opus speech, all platforms or LTE load behave
correctly. A real two-client microphone/playback test remains required.
