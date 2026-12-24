# Local MIDI control routing

Map a device using Local Routing → Add → External → MIDI Controller.
A saved alias is a logical graph identity, not an automatic physical
device choice. If the OS assigns a different port ID, remap the alias.

Numeric widget Properties accepts CC, pitch wheel (14-bit), channel or polyphonic pressure, or program change. A source may be written as
`midi.desk.ch1.cc074`, an inversion flag, and absolute, pickup, or
relative encoder mode. Check Learn next MIDI control, Save, and move the
physical control within 15 seconds. An empty source removes the binding.
The configured widget minimum, maximum and step are used. Switch
Properties supports CC or individual note/pad bindings, with follow or
rising-edge toggle modes. Momentary switches always follow the button.
Mapped switch gates are released on unplug and are not persisted HIGH
by the MIDI runtime.

Add → External → MIDI CV Output creates an actual numeric graph source
with a stable ID. Choose controller alias, channel and one output:
pitch (1 V/oct, MIDI note 12 = 0 V), frequency (Hz), gate (0/10 V),
velocity, bend, modulation, channel pressure, CC, note/pad gate,
polyphonic pressure, or program change. Select All keyboard CV outputs to place the seven keyboard sources together. Outputs for one device/channel
share monophonic last-note-priority state. Wire them to compatible
numeric inputs. No route, PTT grant or destination is inferred.

Core callbacks run independently of the editor. The backend queues
bounded packets; the core drains them, evaluates mappings, and updates
the existing numeric registry/explicit control destinations. GTK receives
observed values on its own domain. Queue overflow releases notes and
reopens inputs. Continuous widget controls retain their last value on
device removal. Native driver availability and the current physical
device ID determine reconnection; aliases are not fuzzy device matching.

Current limits: 16 mapped local ports, 48 explicit MIDI numeric output
sources, shared numeric graph capacity. This is the initial single-output
block implementation, not a consolidated multi-pin Note to CV face.
Numeric MIDI gates are not separate Boolean/PTT authorization signals.
The server's existing admin/catalog MIDI mapping remains available,
but its live numeric graph execution and remote widget binding are not
implemented by this client adapter. Full builds and real USB testing are
required; no hardware test is implied by these changes.
