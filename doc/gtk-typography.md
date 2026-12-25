# GTK typography

RustyRig prefers Inter for interface typography and Iosevka for technical readouts. Release packages provide these families, with native desktop fallbacks for source installations. Both are optional; no font availability changes graph behavior.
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

Debian's GTK package depends on `fonts-inter` and carries a small
unmodified Iosevka subset because Debian Trixie does not provide that
family. The usual `make deb` (including rrpk) prepares the pinned
archive before invoking dpkg-buildpackage. For direct offline Debian
builds, run `python3 tools/prepare-release-fonts.py Iosevka` first
or prepopulate the verified archive cache. No network access occurs
inside debian/rules. For uninstalled source builds, the same script
can extract fonts into a user font directory with `--dest`.
Restart the GTK application after installing fonts.

Upstream sources and licenses:

- Inter: https://github.com/rsms/inter (SIL OFL 1.1)
- Iosevka: https://github.com/be5invis/Iosevka (SIL OFL 1.1)

Win64 staging includes Inter 4.1 and Iosevka 34.9.2 in
share/rustyrig/fonts, with their OFL notices. The application registers
the supplied TrueType faces privately before GTK initializes. No admin
rights or system-wide font installation is needed. Both staging and
Debian packaging verify SHA-256 of pinned upstream archives and extract
only six normal-width faces per family. Source archives are cached in
packaging/fonts/cache, outside generated build directories. No fonts
are downloaded at application startup.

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
