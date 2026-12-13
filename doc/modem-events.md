# Remote modem decoder event subscriptions

Server-owned external modem workers produce complete LF-terminated decode
records on their existing stdout channel (also available as serial bytes).
The decoder subscription protocol uses authenticated RustyRig WebSocket JSON
messages with `msg.type = "modem"`; it does **not** open a serial port,
attach a PTY, allow worker commands, or create TX/PTT permissions.

## Commands

A client sends `{"msg.type":"modem","modem.cmd":"list"}`.
The server responds with one `available` record per permitted modem
(`modem.port`, `modem.rig`, `modem.engine`) and a final `list-end`.
To receive a specific worker, send `modem.cmd=subscribe` and
`modem.port=ttyMODEM0`; successful subscription responds with
`modem.cmd=subscribed`. Unsubscribe uses `modem.cmd=unsubscribe` and
receives `unsubscribed`.

Permission checks reuse the server's `serial` or
`serial.<export-name>` privilege, including password-expiration checks.
Unauthorized workers are omitted from lists and denied subscriptions.
Subscription rights are rechecked on each emitted event; disconnect
releases all listener references. Each worker has up to 16 concurrent
subscribers. The serial tunnel retains its own exclusive owner independently.

## Event envelope

An event message includes:

- `modem.cmd = "event"`
- `modem.port`: worker export identity on this server
- `modem.rig`: associated rig alias
- `modem.engine`: `wefax`, `sstv`, `hell`, `ft8`, `psk`, `olivia`, `aprs`, `multimon`, `rtty`, `mfsk`, `navtex`, `amtor`, `contestia`, `domino`, or `unknown`
- `modem.seq`: monotonic per-worker event sequence (uint32)
- `modem.line`: one complete worker output record, without CR/LF

The client keys each subscribed stream by its **connection and port**,
not merely by a potentially duplicated `ttyMODEM0` name. Remote UI
slots are separate from the eight local modem worker slots, with up to 32
simultaneous remote decoder slots in the native GTK client. On login, the
native client lists and automatically subscribes to its permitted workers;
a tab is created on first decode. Remote tabs are RX-only and show their
server/worker source. Disconnect removes their state and closes the tabs.

WEFAX records (`WEFAX_BEGIN`, `WEFAX_LINE`, `WEFAX_END`) and SSTV RGB
records (`SSTV_BEGIN`, `SSTV_LINE`, `SSTV_END`) render through the shared
GTK image row/scrollback component. SSTV emits up to 32 RGB pixels in each
bounded packet (192 hex digits), with no need for a shared filesystem.
Both formats reset the current incomplete image on sequence gaps. A sequence
gap aborts the current chart; subsequent `WEFAX_LINE` fragments are
ignored until a new `WEFAX_BEGIN`. RTTY output uses bounded JSON records (`rtty.decode`) with ITA2 text,
`mode`, `baud`, `mark_hz`, `shift_hz`, and `reverse`; only RX audio is
accepted, and RTTY has no PTT or TX audio pins. The client publishes these
records through its normal `modem.decode` event and local/remote Terminal.

FeldHell emits `HELL_BEGIN id 700 14 center_hz`, then individual
`HELL_COLUMN id x 28-hex-digits` records containing grayscale top-to-bottom
pixels. `HELL_END id` closes the ticker page. The GTK decoder renders those
events in the same image scrollback used by SSTV/WEFAX; it does **not**
fabricate OCR text, callsigns, or `modem.decode` messages from raw pixels.
The event stream fits the server's bounded newline transport and works for
remote subscriptions without shared image files.

MFSK16 text events use bounded JSON records (`mfsk.decode`) with
`mode=MFSK16`, selected audio `center_hz`, `reverse`, and recovered
MFSK Varicode `text`. The worker also reports the actual tracking
state in `locked` (boolean), `afc_hz` (signed correction in Hz),
`tuned_center_hz`, and `timing_adjust_samples` (the previous
early/late symbol-boundary adjustment, in input-clock samples).
These keys are copied into local/remote `modem.decode` and watched
callsign events without altering worker JSON. GTK displays AFC and
timing correction alongside decoded text; the TUI shows decoded text
without dumping raw JSON. Neither output grants TX or PTT privileges.

The worker now acquires known MFSK16 preambles within ±60 Hz and
tracks modest clock and frequency drift; this is verified by synthetic
audio and burst reacquisition tests at 16/44.1/48 kHz. It is **not**
yet validated on live RF or on fldigi-captured external signals,
and cannot acquire arbitrary message text without a preamble.

MFSK32 and MFSK64 use the same `mfsk.decode` JSON field schema
as MFSK16, but report `mode=MFSK32` or `mode=MFSK64`.
These higher baud modes are validated on independently generated
audio; their dedicated live AFC/timing recovery remains unfinished.

DominoEX `domino.decode` records expose mode (`DOMINOEX5/11/16/22`),
`center_hz`, `reverse`, `locked`, `sync_quality` and real
decoded `text`. The native RX worker is GPL-3+-isolated due to
the fldigi nibble Varicode reference table; TX/PTT is unavailable.

AMTOR-B `amtor.decode` records contain real generic CCIR 476
FEC-decoded `text`, `mode=AMTOR-B`, and cumulative
`repaired` count. Unlike NAVTEX, this engine does not require
`ZCZC`/station or `NNNN` message markers. It uses the same
binary `rrmodem-navtex` but appears separately as `amtor`
in the server inventory and Router/Modem Manager; only RX is
supported. AMTOR-A ARQ is not yet implemented.

NAVTEX `navtex.decode` records contain `mode=SITOR-B`,
`station` (station ID), `subject` (message class), two-digit
`serial`, `complete` (end marker observed), `repaired` (count of
repeated-code FEC repairs), and recovered bulletin `text`. They are
sent to the Terminal and `modem.decode` scripts but never used to
fabricate amateur callsign/geographic spots. The initial worker's
phasing search requires ALPHA/REP preambles and aligned bit timing.

Contestia `contestia.decode` records include actual six-bit
Contestia-decoded `text`, selected `mode` (such as `8/250`),
`tones`, `bandwidth_hz`, `snr`, and `frequency_offset_hz`.
Both new engines are RX-only and have no FD5/PTT permission. Contestia
uses the isolated GPL-3+ Jalocha DSP module.

multimon-ng output uses bounded JSON records (`multimon.decode`) with a
`mode` field naming the demodulator and a sanitized `text` field. The
client's `modem.decode` event includes this mode without granting TX.
Other decoder text is retained across
gaps and the client logs the discontinuity. Source process restarts do
not implicitly authorize a transmission.

Worker output is assembled across separate worker IPC/serial reads before
network delivery. Bounded buffers drop malformed or overlong lines.
A congested subscriber is skipped when its outgoing queue exceeds 2 MiB,
so a slow client cannot stall the RF/worker loop. There is currently no
replay or backfill after a sequence gap.

## Limitations

This is a **generic decoded-record transport**, not yet a typed binary image
protocol. WEFAX grayscale and SSTV RGB pixels remain hex-encoded in bounded text
records rather than using a typed binary pixel payload. The former
`SSTV_IMAGE` local-file output has been replaced by transportable RGB
scanline records. A local PPM is optional (`RR_SSTV_ARCHIVE=1`). The current
SSTV DSP still decodes a full image before publishing rows; incremental
transport is implemented, but true scanline-live DSP and over-the-air
verification are outstanding.
Remote FT8/Olivia/PSK text may use the same envelope, without granting a
local TX composer. No automatic media-route or rig-room access is created:
workers still require configured PCM inputs.

Test commands (after building the project):

```sh
bash rrserver/tests/test_serial_tunnel.sh
bash rrclient/tests/test_sercom.sh
make -C modems test-wefax
make -C modems test-hell
make -C modems test-navtex
make -C modems test-contestia
make -C modems WITH_SSTV=yes test-sstv
```

The server serial tunnel test includes synthetic split-line WEFAX events,
permission denial/revocation and re-subscription. The client serial test
covers remote decoder slot separation across simultaneous server
connections, SSTV/WFAX event gaps, and decoder cleanup on disconnect.
The optional SSTV roundtrip test verifies reconstructed RGB pixels against
an optional PPM archive. These tests are not a
substitute for a live receiver-to-GTK integration test.

## RSID-assisted decoder selection

Add an RX-only `rsid` modem block in Routing and patch its FD4 input from
the desired radio/SDR source. Its `rsid.detect` records identify an advertised
mode, *not* an authenticated or verified signal identity. In the native GTK
Decoder tab a supported, installed matching worker gets a
**Start matching decoder (RX)** action. The action is operator-confirmed,
retains the RSID monitor, and requests a new decoder slot on the same PCM
source. Repeated suggestions for the same mode are throttled to one per
30 seconds. If all eight slots are occupied, the core refuses the new launch.

Only exact, currently implemented modes are mapped (selected PSK, Olivia,
Contestia, RTTY, MFSK, DominoEX, THOR, Throb and AMTOR-FEC variants).
Unsupported variants, absent workers and remote decoder announcements do
not launch local processes. The UI never executes an RSID name as an arbitrary
command or changes rig frequency/mode in response to telemetry.

Every RSID-assisted decoder starts with `tx_enabled=false`. The existing
experimental PSK/Olivia TX paths must still be enabled *separately*, patched
to both TX audio and PTT, and approved by the rig/server's PTT confirmation
and lease checks. RSID itself never keys or transmits.

## Broad receive-mode selection

The Routing Add Modem dialogue exposes the **full currently supported**
multimon-ng demodulator allowlist rather than only a few examples. This
includes POCSAG 512/1200/2400 (or combined POCSAG), FLEX/FLEX_NEXT,
EAS, GSC, UFSK1200, CLIPFSK, FMSFSK, AFSK1200/2400 variants,
HAPN4800, DTMF, selective calling ZVEI/EEA/EIA/CCIR tone systems,
and multimon MORSE_CW. These are **real multimon-ng receive decoders**,
not distinct new waveforms implemented by RustyRig; the external
`multimon-ng` program must be installed and the input must be real PCM
at its declared capture rate.

RSID suggestions now also accept exact `CW` (initial 20 WPM estimate)
and `FELD_HELL` announcements, using the existing CW and Hell workers.
Each is operator-confirmed, RX-only and source-preserving.

There are still important gaps: MT63, advanced PSKR/8PSK, HFDL, ACARS,
ARDOP, FreeDATA, and various high-speed packet modes **do not**
automatically become decodable merely because RSID recognizes their
identifier. They need reviewed workers and test vectors. Future
encoders can reuse the FD5 TX PCM and host PTT gate but must gain an
explicit, per-mode TX capability only after testing. No decoder
announcement may turn on a transmitter.

For unidentified signals, `PAGERS` runs POCSAG512/1200/2400 and
FLEX/FLEX_NEXT concurrently; `PACKET` runs AFSK1200/2400 variants,
HAPN4800, and UFSK1200 concurrently. Both are bounded, RX-only
multimon-ng group presets in a *single* worker process, not distinct
transmitter protocols. Neither accepts outbound KISS packets or requests PTT.

## FMlink optional AX.25 KISS receiver

The `fmlink` modem block is an **optional** 48 kHz native S16LE RX worker.
Its FD4 input must be a *real* 48 kHz PCM capture source (not a fake 16 kHz
upsample). FMlink decodes BPSK/QPSK modes 0–3 at 600–2400 sym/s, with the
upstream FMlink FEC and matched-filter receiver; FD1 emits binary KISS frames
for successfully decoded AX.25 payloads. The receiver never keys a radio,
opens network connections or launches FMlink's separate radio-control CLI.

The worker is packaged only when selected through `rrpk menuconfig` and
requires the separately installed MIT FMlink Python source modules and
`python3-numpy` / `python3-scipy`:

```sh
# Obtain and review upstream FMlink separately before installation.
sudo install -d /usr/share/rustyrig/fmlink
# Copy the upstream Python module tree into that directory, or point
# RR_FMLINK_PATH at an existing local checkout.
```

Only register the worker as available if Python and the configured upstream
source exist. TX waveform synthesis is implemented in the worker as an
**offline, non-radio encoder** for test vectors. It is not connected to FD5,
is not granted RR_MODEM_CAP_TX_AUDIO and cannot request PTT. Future TX must
reuse the common server-authorized route/PTT lease and confirmation gate;
the worker must never reach a physical radio backend directly.

## Optional ACARS receiver

`acars` is a separate, RX-only external `acarsdec` (GPLv2) worker. It
accepts 48 kHz mono S16LE on FD4 and emits bounded `acars.decode` JSON
events on FD1. The Python adapter always invokes `acarsdec` with a fixed
stdin raw-audio input and local one-line output; no SDR backend, network
destination, ALSA device, radio or PTT is available to the child. A
separately installed `acarsdec` with libsndfile support and Python 3
are required, and this worker remains deselected by default in rrpk.

ACARS is broadcast receive only: it has no TX waveform encoder or
host-granted transmit capability. An SDR must supply an appropriate
AM-demodulated voice/data audio stream at a *real* 48 kHz sample rate.
This is not VDL2 or HFDL decoding; those need their own workers.
