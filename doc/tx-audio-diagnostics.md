# IC → room TX → codec → rig TX diagnostics

This document describes the **executed PCM graph**, not an alternative audio
path. Nothing below implicitly connects a microphone, IC, PTT input, room
encoder, server decoder or physical playback device.

## Boundary order

1. Client IC worker emits S16LE PCM at its declared clock. Its saved public
   graph pin connects to `local.mix.tx.lq` (16 kHz) or
   `local.mix.tx.hq` (configured 44.1/48 kHz).
2. A separate saved PCM cable connects that mixer output to
   `room.audio.<rx-uuid>.transport.lq` or `.transport.hq`. Its Boolean
   `PTT IN` is a separate saved cable.
3. Only **asserted PTT IN + acknowledged server room TX grant + the chosen
   codec PCM lane** can supply the encoder. The stream UUID and codec are
   the server's current subscription, not the selected GTK tab.
4. The codec subprocess emits encoded packets and, when required, setup
   headers. The authenticated WSS stream carries them to the server.
5. Server media admission, decoder, typed transport output and the committed
   `transport → playback/aux/network` edges decide actual destinations.
   A working decoder does **not** prove a connected physical speaker.

## PCM contracts and handoff

| Codec | Declared PCM | Notes |
| --- | --- | --- |
| `opus` | 16 kHz mono | Narrowband voice. |
| `oggv` | 16 kHz mono | Ogg Vorbis; setup pages must reach the decoder. |
| `flac` | 16 kHz mono | Lossless; preserve stream setup on handoff. |
| `op48` | 48 kHz mono | HQ; 44.1→48 kHz SRC belongs at codec boundary. |
| `ops2` | 48 kHz stereo | Left/right signals remain separately wired. |

Codec contracts are in **librrprotocol**, not guessed by the client/server.
The shipped GStreamer recipes must match these contracts. A codec switch
invalidates queued packets from the previous generation. Reusing a paused
room encoder replays cached setup headers unless GStreamer starts a new
container and emits fresh setup. Unrecognized codecs fail closed.

## Triage by first broken boundary

| Log subsystem | What the log proves | Check next |
| --- | --- | --- |
| `ic.pcm` | IC worker/mixer delivery attempted and accepted/rejected | IC PLAYING, typed public-pin cables, mixer PCM clock |
| `audio.roomtx` | Room lane, PTT intent, grant, queue, encoded/send counters | `UNKNOWN_CODEC_PCM_FORMAT`, `PTT_LANE_UNWIRED`, `SOURCE_MISSING`, `PCM_ZERO`, `ENCODER_SILENT` |
| `fwdsp` | Pipeline spawn, IPC writes, cached setup or header replay | Exact `<codec>.tx` / `<codec>.rx` recipe, worker pid, GStreamer stderr |
| `media.decoder` | Server received a TX packet for the subscribed codec and attempted decoder IPC | Stream/codec mismatch, missing decoder, discontinuity or setup headers |
| `media.talker` | Decoder produced PCM, rig transport accepted it, mixer queued frames and output-device state | Server graph route, rate match, physical playback edge |
| `audio.graph.playback` (server) | Physical sink queued PCM; distinguishes silence from device readiness | Server playback device and explicit transport-to-playback cable |
| `audio.ic` (server) | Server IC subprocess readiness, PCM push and mixer acceptance | Instance, defined clock, execution graph generation, device cable |

A setup packet alone is **not audio**. Likewise, PTT HIGH / server grant
does not imply nonzero PCM, and a successfully sent network frame does not
imply server playback. Read the counters in stage order to locate the *first*
missing transition.

**Logging policy:** expected key-up, empty decoder drain and stale codec
generation are normal lifecycle events, not warnings. Failures provide
resource identity, relevant actual/expected values and a next action.
Repeated audio-frame faults are aggregated (typically five seconds);
normal healthy telemetry stays at DEBUG or in bounded health summaries.
Do not dump credentials, private keys or raw PCM in logs.

## End-of-session regression matrix (hardware/manual)

- Wire a real IC PCM OUT into the TX mixer and the room AUDIO IN. Confirm
  IC accepted PCM, then mixer delivery, then room encoder packets.
- With PTT LOW, verify **no encoded voice packets** are sent. Key up,
  obtain server grant and check nonzero PCM / encoded / network counters.
- Repeat with `opus`, `oggv`, `flac`; verify decoded server PCM and a
  committed speaker or auxiliary sink. Do not mistake encoder output for
  an audible signal.
- Change `opus → oggv → flac → opus` while authorized; check old packet
  generations are invalidated, new codec setup arrives, and no old codec
  frame reaches the new decoder.
- Key up/down repeatedly; verify Ogg/FLAC setup replay on warm reuse and
  confirm server PCM after the new grant.
- Test HQ at both 44.1 and 48 kHz, `op48` and stereo `ops2` separately;
  verify any 44.1→48 conversion happens at the explicit codec boundary.
- Repeat direct WSS and via the relay; compare room UUID, stream, codec,
  PCM rate, PTT state, decoder input and physical mixer counters.
- Intentionally remove PTT, audio or playback cable; confirm a specific
  actionable error and **no hidden fallback audio**.

The daily CI should run codec unit tests and the fwdsp roundtrip scripts;
the complete rig/PTT/WSS/relay playback test requires the actual test hosts.
