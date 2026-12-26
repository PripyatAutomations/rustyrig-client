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

Explicit `ws://` URLs work on localhost, trusted LANs and VPNs. Use verified
`wss://` for untrusted networks. Optional `tci.pin-sha256` pins the TLS SPKI;
`tci.allow-insecure-remote=false` can enforce TLS for non-loopback server
backend connections. Do not expose unauthenticated TCI endpoints to the WAN.

Current backend capabilities:
- Exposes announced VFO frequency, modulation and PTT status through
  the existing per-rig backend worker; outgoing tuning and mode requests
  use the same authorization as all other rig backends.
- The backend requests 48-kHz mono S16 audio, a rate supported by
  ExpertSDR. Mono S16/F32 streams at 8/12/16/24/48 kHz can feed the
  existing graph-gated backend RX route; the shared PCM engine converts
  the source rate to the 16-kHz bus. An unconnected backend RX cable
  admits no audio; stereo is not silently downmixed.
- Parses incoming IQ frames but does **not yet** provide a live IQ or
  waterfall graph source. No fabricated waterfall or implicit DSP route.
- TCI TX audio and TX_CHRONO scheduling are not yet implemented.
  `tci.tx-enabled` defaults to true unless disabled in the backend block; all normal
  RustyRig PTT permissions and watchdogs remain in force.

## Both TCI roles on rrclient

Every numbered VRig can **listen** and **connect** independently. Open its
**Virtual Rig Properties → TCI WebSocket listener** section:

- **Listener URL:** `ws://127.0.0.1:50001/` or
  `wss://127.0.0.1:50001/` (each VRig uses its own port). Choose a
  specific LAN/VPN interface IP in the URL to accept peers there; a wildcard
  bind is an explicit choice and must be protected by firewall rules.
- **Enable TLS (WSS):** converts the listener URL scheme while keeping the
  host and port. Supply the certificate and private-key PEM paths when on.
- **Connect to TCI server:** optional independent outgoing
  `ws://` on a trusted LAN/VPN or verified `wss://` URL.
- **Allow TCI transmit requests:** follows the current VRig's CAT binding
  and the authorized remote backend; turning it off rejects requests.
- **TCI receiver:** select receiver 0–7 on the outgoing peer; several VRigs
  may select different receivers on the same remote URL.
- **Subscribe to receiver audio:** optional, with explicit mono or stereo
  selection. The outgoing peer requests 48 kHz S16; received supported
  sample formats are normalized into the core's native float PCM producer
  `tci.vrigN.rx`. A disconnected output has no implicit speaker or TX path.
- **Subscribe to receiver IQ:** optional, with 48/96/192/384 kHz selection.
  Incoming IQ is dispatched to the core with bounded backlog, converted to
  native complex float, then emitted from the persistent `tci.vrigN.iq`
  output. Connect it to an **IQ Splitter** using normal graph wiring;
  no PCM route is inferred.

The listener and outbound connection appear independently under
**Resource Explorer → This Client → TCI listeners**. Both configurations
persist and are restored on client startup. A listener accepts connections
on exactly its configured IP interface; no WAN-facing authentication protocol
has been added. Keep listeners behind a LAN/VPN boundary and firewall.
Plain WS is unencrypted, including control and PTT requests.

Command-line controls remain available:

```text
/tci on 0
/tci status
/tci off 0
/tci connect 0 wss://radio.example.net:50001/
/tci send 0 vfo:0,0,14074000;
/tci disconnect 0
```

The inbound client listener supports CAT/PTT requests through the existing
`ttyCATN` binding. The outbound client receives TCI frequency/mode state
and can send validated control commands. Outgoing TCI RX audio is a
format-aware graph PCM source; IQ receive is graph-dispatched through the
existing IQ Splitter/Combiner executor, with per-VRig receiver selection
and persisted IQ wires. Its separate `tci.vrigN.waterfall` typed block
remains dormant until a native RF spectrum worker is bound. Inbound TCI
media and TX audio/chrono are not yet complete. In particular, a socket never creates a graph audio cable or
obtains a PTT grant.

## TCI roles on rrserver

The server's `tci` rig backend is an **outbound** WebSocket client. Any
registered rig backend can also expose a separate **inbound** listener:

```ini
tci.listen.url=wss://127.0.0.1:50011/
tci.listen.cert-file=/var/lib/rustyrig/identity/tls-cert.pem
tci.listen.key-file=/var/lib/rustyrig/identity/tls-key.pem
```

Remote Routing → Backend Properties includes a collapsed TCI WebSocket roles
and security section, including the listener URL, TLS paths, and outbound
certificate pin/CA options. The inbound server listener currently accepts
status queries only. Remote rig control/PTT awaits explicit authenticated
session authorization; LAN/VPN listener binding is supported, but remains
read-only and must not be exposed to the WAN.

The shared TCI wire codec, IQ converter and typed block descriptors live
in librustyrig. `make test-tci`, `make test-tci-iq`, and
`make test-tci-graph` cover the protocol and graph contracts.
