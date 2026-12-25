# Native voltmeter displays

Each local Voltmeter graph sink owns an independent floating seven-segment
display, sampled on the core reactor at 10 Hz. Add > Controls > Voltmeter
creates a probe and opens its panel. The CV / GATE and AUDIO inputs are explicit and mutually exclusive; the last explicit cable replaces the previous one. The compact floating face is titled `Meter 1`, `Meter 2`, etc., with its unit beside the digits: `V` for CV/GATE and `V AC` for audio. Audio displays peak magnitude, with full-scale PCM corresponding to 10 V peak; it is not an RMS measurement. Disconnected probes always display dashes. The graph input remains explicit;
the face never creates a cable. Right-click or double-click its display,
or use graph block Properties, to set total digits (2–6), LED color, and
whether the floating display is visible. Two integer positions accommodate
10 V; the remaining positions are decimals. Default: four digits, red,
0.00–10.00 V. The color picker accepts arbitrary colors. Disconnected or
invalid readings show dashes; out-of-range values show HI or LO, not an
incorrect clipped reading. Display settings and geometry persist per probe.

The optional /voltmeter script remains available for an explicitly opened
custom face for probe 1. It no longer creates duplicate automatic panels.
