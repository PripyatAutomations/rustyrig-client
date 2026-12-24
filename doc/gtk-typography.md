# GTK typography

RustyRig prefers Inter for interface typography and Iosevka for technical readouts, using system-installed families rather than bundling font binaries. Both are optional; no font availability changes graph behavior.
The default stacks are selected in `rrclient/defconfig.c`:

| Platform | Interface | Monospaced data |
| --- | --- | --- |
| Linux | Inter → Cantarell → Noto Sans → DejaVu Sans → Sans | Iosevka → DejaVu Sans Mono → Liberation Mono → Monospace |
| Windows | Inter → Segoe UI → Arial → Sans | Iosevka → Consolas → DejaVu Sans Mono → Monospace |
| macOS | Inter → Helvetica Neue → Arial → Sans | Iosevka → Menlo → DejaVu Sans Mono → Monospace |

These are font *names*, not files distributed with the application. Pango
resolves missing fonts using the installed system's fallback machinery.

Typography roles:

- Buttons, editable inputs and selectors: interface sans, 10.5pt.
- Tables, resource explorers, rosters: interface sans, 10pt.
- Notebook tab labels: interface sans, semibold.
- Chat transcript: mono, 11pt.
- Host/client logs: mono, 10pt.
- Frequency controls: mono, 12pt; compact VFO readout: bold mono, 15pt.
- Generic labels and most floating panel titles inherit the desktop GTK theme.

## Routing faceplates

The shared GTK renderer uses Inter with Noto Sans and Sans fallbacks
for titles, pin labels and descriptions. Telemetry and local gain
readouts prefer Iosevka, then Inter and the same sans fallbacks.
Logical canvas sizes are independent of screen DPI: titles 13px
semibold, descriptions 10–11px medium, pins 11–12px semibold,
and technical readouts 9.5px medium with tabular numerals where
supported. Text is measured using Pango; avoid independently nudging
a caption or rail without checking its socket bounds.

Debian's GTK package recommends `fonts-inter`. For source builds on
Debian, install it with `apt install fonts-inter`. Iosevka may be
installed from its upstream releases. Restart the GTK application after
installing fonts so its font map is refreshed.

Upstream sources and licenses:

- Inter: https://github.com/rsms/inter (SIL OFL 1.1)
- Iosevka: https://github.com/be5invis/Iosevka (SIL OFL 1.1)

Windows installer bundling is not yet implemented. If adding font files
to release packages, use pinned upstream releases and retain their
copyright and OFL notices. Preserve desktop fallbacks and existing user
font preferences. Do not download fonts at application startup.

The compiled-in CSS is the default. Source installs and Debian packages also
ship **`/etc/rustyrig/rrclient.css` as a reference document only**: the client
does not read it. For a fresh copy from source, run:

```sh
perl tools/releng-dump-css.pl --css > rrclient.css
```

Copy and customize specific rules in a `[gtk-css]` section of your own
`rrclient.cfg`, then run `/css-reload`. That section overrides the compiled
CSS. The example config intentionally contains no active CSS or font overrides.
The script without `--css` emits the same rules in paste-ready INI format,
including escaped `#` selectors:

```sh
perl tools/releng-dump-css.pl > gtk-css.cfg
```

Avoid generic `label` or `button` overrides unless the same typography is
intended throughout the UI. If fonts are bundled later, verify their open
redistribution license and include its required notices.
