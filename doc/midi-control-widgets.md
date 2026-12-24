# MIDI control widget binding

Local Routing numeric control widgets (knobs, horizontal/vertical sliders and
numeric selectors) expose MIDI CC source and inversion in their existing
Properties provider, keyed by the control UUID. An empty source unbinds.
For example, a device alias `desk`, channel 1, controller 7 is
`midi.desk.ch1.cc007`. The source and inversion persist alongside the
widget's range and step. An IC-mounted face refers to the same UUID.
String enums and Boolean switches are not exposed by this first CC editor.

The current status explicitly says that a saved binding awaits the runtime
adapter. This commit only configures the mapping; it does not open devices
or forward MIDI to GTK. MIDI Learn and a device/channel/CC picker belong in
this same Properties dialog, not a separate configuration application.

The runtime must resolve logical aliases on the graph owner host, open
inputs independently of editor visibility, and queue MIDI events to the
core reactor. Apply the widget's range, inversion and step through the same
core value setter used by manual/script control; the output pin and any
mounted or standalone GTK widget must observe the same accepted state.
Do not send synthetic GTK events, bypass the control block, or treat live
MIDI updates as graph edits. Remote Properties must configure the server's
own control UUID and use the normal authorized graph editing path.
