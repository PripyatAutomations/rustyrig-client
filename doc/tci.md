# TCI integration (development)

TCI (Expert Electronics/ExpertSDR) rides WebSocket. RustyRig has two
separate roles; neither gets an independent audio graph or transmit
permission merely because a socket is connected.

## TCI client / rig backend (rrserver)

Select **tci** under **Remote Routing → Rig → backend** (or configure the
server directly):

```ini
[rig:rig1]
backend=tci
vfos=A B
tci.url=ws://127.0.0.1:50001
tci.receiver=0
tci.tx-enabled=true
```

Use `wss://` with verified TLS for non-local connections. Optional
`tci.pin-sha256` pins the endpoint's TLS SPKI fingerprint. Nonlocal
plaintext WebSocket is refused unless explicitly permitted with
`tci.allow-insecure-remote=true` (strongly discouraged).

Current backend capabilities:
- Exposes announced VFO frequency, modulation and PTT status through
  the existing per-rig backend worker; outgoing tuning and mode requests
  use the same authorization as all other rig backends.
- RX 16-kHz mono S16 TCI audio is accepted **only when** the server's
  existing backend RX PCM graph edge is connected. It sends a request
  for 16-kHz audio on connect. A peer that refuses this format does not
  silently feed a different rate into the graph.
- Parses incoming IQ frames but does **not yet** provide a live IQ or
  waterfall graph source. No fabricated waterfall or implicit DSP route.
- TCI TX audio and TX_CHRONO scheduling are not yet implemented.
  `tci.tx-enabled` defaults to true unless disabled in the backend block; all normal
  RustyRig PTT permissions and watchdogs remain in force.

## Local TCI listener for client virtual rigs

Create or restore a numbered virtual rig, bind its CAT pin to an explicit
server profile/rig, then use the **client's** command bar:

```
/tci on 0
/tci on 1 50002
/tci status
/tci off 0
```

Slot 0 listens on `ws://127.0.0.1:50001/` by default; slot N uses
port `50001+N`. Only one connected client is accepted per slot.
The listener does not start automatically. The exposed VFO and modulation
commands are marshalled through that slot's existing `ttyCATN` binding,
so they cannot retune a different server by following UI focus.

**Current listener supports CAT and PTT requests, not network PCM or IQ.**
A TCI TRX request enters the same numbered virtual-rig CAT/PTT control path
as a local CAT application. The **Allow TCI transmit requests** setting in
Virtual Rig Properties can disable it. Otherwise, the bound server backend's
TX setting, PTT grant and watchdog remain authoritative. No TCI command
implicitly creates an audio cable or grants TX. Audio input/output, IQ subscriptions, true waterfall
production, virtual rig state broadcasts, and configurable external
network/TLS exposure require separate graph-backed work and testing.
Do not enable an external proxy or claim full TCI application
compatibility yet.

The pure protocol implementation lives in `librustyrig/tci.h` and
`librustyrig/tci.session.h`, with `make test-tci` regression tests.
