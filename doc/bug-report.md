# GTK client screenshots and bug reports

The main Debug popover includes **Save Screenshot** and **Bug Report…**.

## Screenshots

Save Screenshot captures the complete *RustyRig main window*, including
toolbars, selected tab, docked panels, and visible graph canvas. It does not
capture the entire desktop or other applications. Files are written under:

`$XDG_DATA_HOME/rustyrig/screenshots/YYYY-MM-DD HH-MM-SS rrclient main.png`

If another snapshot exists within the same second, a numeric suffix prevents
overwriting. Errors are recorded by the `gtk.bug-report` logger.

## Bug Report…

This is a local export tool, **not a submission/upload client**. The window
shows the bounded in-memory client and host history retained by the Log tab,
and allows edits or deletion of any line before packaging. **Redact selection**\nreplaces highlighted text with `$REDACTED`; **Remove selected lines** deletes\nwhole selected log lines. **Reload preview** intentionally discards edits.

Default settings:

- **Include screenshot: on.** Screenshots can expose private messages,
  station information or other screen contents. Review before sharing.
- **Disable automatic log redaction: off.** Thus best-effort masking is ON.
  Toggle this checkbox only to turn automatic redaction off.
- **Include SQL log lines: off.** SQL lines are not automatically scrubbed.
  Enabling SQL displays a warning and requires confirmation at save time.
- **Description/reproduction steps:** optional, editable by the user.

Known sensitive patterns are replaced using placeholders such as
`$USER`, `$HOME`, `$GRID`, `$IP`, `$EMAIL`, `$LOCATION`,
`$SERVER_URL`, `$SECRET`, and `$CALLSIGN`.

**Best effort, not a privacy guarantee:** other personal details, custom
application fields, station names, database text, and screenshot pixels may
remain. The edited preview, not the original log, is saved. Changing redaction
or SQL options resets pending manual log edits; the UI warns about this.

The resulting tar/gzip archive is written locally to:

`$XDG_DATA_HOME/rustyrig/bug-reports/YYYY-MM-DD HH-MM-SS rrclient $VERSION.tgz`

Archive members are restricted to `report.txt`, `reviewed-log.csv`, and
optionally `screenshot.png`. The screenshot is additionally saved in the
standalone screenshot directory for reuse. A private temporary staging
directory is removed after packaging. Credential files, entire configuration,
database dumps, SQL files, TLS keys, and arbitrary filesystem paths are not
collected automatically.

The code currently uses the system `tar` executable for packaging, called
with explicit argv (not a shell). Missing tar or file-write failures are
reported in the GTK Log tab. This pass has not been exercised against a live
GTK client; test both screenshot inclusion states and SQL/redaction options
before distributing reports externally.

## Optional GDB snapshots

The GTK bug report dialog offers three **mutually exclusive**, default-off
GDB recipes: all-thread backtraces, detailed stacks (including potentially
sensitive locals), or a thread/library inventory. The command files ship in
`/usr/libexec/rustyrig/gdb/support-*.gdb`. If GDB is absent, the UI explains
that `gdb` and matching `-dbgsym` packages may need installation. GDB is a
Debian `Suggests`, not a runtime dependency.

On Linux, the client temporarily authorizes its specific GDB child via
`PR_SET_PTRACER`, with an independent watchdog that kills a stuck debugger
after eight seconds. No root permission or global ptrace policy changes are
requested. The resulting `gdb-diagnostics.txt` is staged into the archive
and removed afterward. **This file is not automatically redacted**, and can
expose function arguments, memory addresses, symbols, and absolute paths.
Review it before sharing the archive. Debugging can briefly suspend audio.

This is currently an opt-in snapshot of **rrclient itself**; managed subprocess
collection and remote server requests remain separate follow-up integrations.
