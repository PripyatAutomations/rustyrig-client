# Routing pin and wire colors

The **Pin colors** button at the bottom-right of the Routing tab (beside the
touch zoom buttons) opens this legend without leaving the graph.

| Color / style | Type | Meaning |
| --- | --- | --- |
| **Cyan / blue** | PCM mono or left | Audio samples; the left channel of stereo streams |
| **Purple** | PCM right | The right channel of stereo streams |
| **Red** | PTT | Logical push-to-talk control **messages**; not an audio stream, and not a report that a radio is transmitting |
| **Yellow** | COS | *Carrier-operated squelch* or authoritative synchronization lock; logical **receive detection** output |
| **Green** | Parameter control | Local slider/knob to gain or LV2 parameter; not audio |
| **Orange wire / bypass socket** | Bypass | Standby/fallback audio connection, used if the normal source fails |
| **Amber/orange double-ring socket, SPARE** | Negotiable paired trunk pin | Not yet assigned a signal type or direction; first connected compatible terminal establishes one concrete type on both trunk ends |
| **Black** | Serial CAT / GPS | Local PTY bindings between virtual rigs and selected remote resources; not raw serial tunneled across the mesh |

## Type negotiation and hit testing

Unassigned paired Trunk A/B and INSIDE spare pins are **not** numeric/CV
sockets merely because the renderer needs a placeholder signal. The shared
RustyUI `rr_gtk_graph_trunk_node()` marks them `unbound` and its renderer
already draws a double amber ring plus SPARE caption. Their backend type and
direction are zero/unbound until a valid terminal attaches; a committed circuit
then carries exactly one signal type, checked against the opposite endpoint.
After the circuit is fully detached, its spare can negotiate a new type.

The type-neutral SPARE indicator is not permission to attach a mixed PCM/CV/
Boolean/MIDI stream or to convert a payload implicitly. Boolean PTT and COS
are different semantic roles and must retain their respective safety policy.
Switches and selectors with a shared signal contract continue to lock all
their data pins to one concrete type per switch instance.

The local trunk hit tester now chooses the nearest visible socket within the
same zoom-adjusted logical radius used by ordinary graph ports. Painting and
hit testing both consume `rrui_trunk_block_t.pins[]`; cable endpoints remain
stable by pin ID rather than presentation label. On an IC's parent face,
SPARE remains hidden: only its INSIDE master may publish new public pins.

There are two **different** forms of polymorphism: an unassigned trunk
*circuit* locks to one type when paired, whereas a provider-declared
`RR_SIGNAL_ANY` port can resolve independently on each connection if the
provider and host explicitly support that behavior. Neither is a wildcard
runtime payload. The shared headless `rr_signal_port_contract_t` now exposes an explicit
`accepted_types` bitmask, with strict per-cable resolution and ambiguity
rejection. RustyUI exposes `rrui_patch_pin_types_caption()` for GTK, TUI and
other terminal-oriented inspectors; a multi-type contract such as PCM+MIDI
formats as `[PCM|MIDI]`. The GTK view additionally accepts a *projection*
of that mask and paints a thin orange rim only when multiple types were
explicitly advertised. This is not a type conversion, nor permission to
attach a wire. **Runtime integration remains pending:** individual modules
and client/server graph authorities still need to publish accepted masks
and validate each link against the headless contract. An ordinary fixed
pin stays on its established color scheme.

## Property pin exposure

On the **Tone Detector**, the properties dialog has a checkbox alongside
Frequency, Tolerance and Minimum Level. Checked means the compatible
numeric input socket is visible and routable; unchecked means the value
is edited only in the properties dialog. The PCM input and DETECT output
remain present. A connected control pin cannot be hidden: explicitly
disconnect the cable before unchecking the box, so an active route never
becomes invisible. The saved property value survives hiding and showing
its control socket.

This is the initial implementation for typed utility parameters. Other
block providers still need equivalent property metadata and rejection
of hidden-socket connections before the checkboxes are generalized.

## Cable styles (independent of color)

| Style | Meaning |
| --- | --- |
| **Solid** | Connected/active route; color identifies the signal type |
| **Dashed** | Inactive or disconnected saved wire |
| **Dotted** | Proposed route only; double-click to accept and commit the connection |

For instance, a *dotted cyan* cable is a suggested mono/left PCM route,
not a muted PCM stream, while a *solid black* cable is an active CAT/GPS
binding. A suggestion must never be routed or persisted without user
approval. It must disappear when the corresponding real wire is present,
and a route cannot bypass explicit resampler, mixer, transport or PTT
requirements.

A **filled pin** is an output and a **hollow ring** is an input. Cable
state is communicated by line style, and signal type by color. The graph
must validate compatible *types*, never infer compatibility from
visual proximity alone.

## COS design contract

A COS output belongs on a receive/demodulator block **only when the backend
has a definite, authoritative detection state**. That includes:

- **FM:** carrier-operated squelch (or a configured reliable FM squelch-open
  detector), with appropriate threshold and hysteresis.
- **AM:** a carrier-detection or squelch-open detector, *not merely selected AM
  mode* or the presence of audio noise.
- **Synchronized digital modes:** the mode's validated frame synchronization
  or signal-lock condition, with defined acquire/release behavior.

The yellow output is **asserted while that specific receiver detects a
qualifying signal**, and deasserted on loss of carrier/sync, source removal,
disconnect, or detector reset. It is not driven by VFO TX/PTT, microphone
activity, generic audio energy, or a different receiver's detection state.
Every COS control message must identify its originating resource/pin, so
consumers observe only the wire they are actually connected to.

**Current implementation:** the shared GTK graph primitives reserve and
render yellow COS pins and COS wire types for providers that explicitly
advertise a detector. At present the RX audio graph does **not** export a
verified AM/FM/sync-detection signal; don't manufacture a live COS output
until the receiver's actual detector and source-qualified event path have
been connected. No permanent COS state should be inferred just from a
selected radio mode.

The ON AIR indicator is for **PTT messages from its specific wired red pin**;
it deliberately does not follow COS or the radio's reported TX state.

## Graph editing and layout

**Ctrl+click** or **Shift+click** an audio-routing block to add/remove it
from the current selection. The selected blocks remain highlighted. Drag
the body of any selected block to move the whole group as a rigid set;
existing wires remain connected and redraw at their new endpoints.
Positions are saved on release. Click an unselected block to select
only it, or click empty canvas space to clear selection. Ports and trim
controls retain their own drag/double-click behavior.

The **AUTO** button arranges graph blocks by connection depth in
spaced columns, wrapping deeper chains into additional vertical bands.
It resets user-positioned graph blocks without modifying the actual
audio connections. Regular graph refreshes leave manually pinned
positions alone. **Snap** applies one displacement to the whole group,
so selected blocks keep their relative spacing.

## Signal gate contract

The shared `rrclient/signal.gate.h` contract distinguishes payload type from semantic role (PTT/COS). A signal gate forwards a valid input unchanged only when its enable is valid and asserted. Closed gates invalidate the output rather than queueing data for later release. PCM consumers render silence, numeric consumers use their configured fallback, and Boolean consumers deassert on invalid input. Physical PTT authorization remains outside the gate. This primitive is groundwork; it is not yet registered as a patchable block in either frontend.
