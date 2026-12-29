# Local spot, decode and callsign history

The GTK client uses `spots.sqlite3` under
`g_get_user_state_dir()/rustyrig/` (typically
`~/.local/state/rustyrig/spots.sqlite3` on Linux). This file is independent
of `client.db` (configuration) and `map.sqlite3` (map geography).
Package upgrades do not recreate it. Do not remove it during a reinstall.

## Saved information

- `observations`: short recent decoder feed, including unlocated decodes.
  Automatically collected, displayed in the map's Recent Decodes panel.
- `spots`: decoded callsigns with confirmed Maidenhead grids or APRS positions.
- `raw_decodes`: full decoder output, **opt-in** via the map's raw logging
  checkbox.
- `callsign_seen`: cumulative last-heard, last-CQ, first-heard and seen
  counts for located callsigns. Retained even after old spots expire.
- `callsign_notes`: manually edited local callsign notes.
- `qso_history`: manually recorded QSOs. The schema can be reused by a
  future logbook/ADIF integration; it is not yet an automatic QSO logger.

The **History** button on the map opens the **Spots database settings**
dialog. Defaults: located spots 90 days/50,000 rows, raw decodes 14 days/
25,000 rows, recent observations 7 days/5,000 rows, and a 256 MiB soft
database budget. Age and row-count cleanup runs at startup and hourly.
The soft budget deletes oldest expendable history first, never notes, QSOs
or per-callsign summary records. The settings dialog shows the main SQLite
file's allocated size (excluding WAL) and offers **Compact now** to run
VACUUM and a WAL checkpoint on demand; this can pause the GTK UI briefly.
The limit is not a hard filesystem quota, especially when protected records
exceed the budget.

**Callsign History** shows lifetime last-heard/CQ data for located spots,
the operator's local notes and recent manually logged QSOs; it allows
editing/deleting notes and adding a QSO. QSO entries are not automatically
pruned. The **Clear Decodes** command deletes only spots, observations
and raw decoder rows; it does not delete operator notes, QSOs or the
cumulative callsign summary.

The database uses WAL mode. For backups while the client is running use
SQLite's online backup API or `VACUUM INTO`, not a blind copy of only the
main SQLite file; otherwise copy `spots.sqlite3` with the client closed.
Do not place the WAL or SHM files in a package-owned directory.

## Scope and remaining work

This change preserves new history across restarts and future normal package
updates. Already-lost in-memory decodes cannot be recovered. Older
per-day decoder CSV exports are not imported automatically. Map/decoder
history is local; no cross-client synchronization or automatic ADIF
logging is implemented yet. The existing Log tab continues to display
application diagnostic events separately from the new operator/QSO history.
