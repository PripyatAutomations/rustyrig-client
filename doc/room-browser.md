# Room Browser: catalog and IRC discovery policy

The GTK Room Browser is opened from the main toolbar and reads the
**already received authenticated global resource inventory** (including
linked RustyRig nodes). It doesn't issue a room-list request merely
because the dialog was opened or a search query changed. An explicit
refresh uses the existing asynchronous inventory pipeline; completed
snapshots notify the browser to update. Each row carries the connected
profile that can route JOIN to the room. Room visibility is advisory:
the owning server enforces privileges and bans on JOIN.

The browser excludes known deleted, banned, disabled and unavailable
rooms and never fabricates entries. Its search is client-side and
case-insensitive. The default icon is a doorway (`rooms`); alternatives
`room-list` and `room-chat` are included in the shared theme-aware
icon registry.

## IRC

**Never send IRC LIST automatically**, including during authorization,
room-browser opening, refresh, or search. A large network can return
thousands of channels and impose flood penalties. The browser currently
shows authenticated RustyRig catalogs only. Existing IRC channels remain
joinable by name and reconnect intents do **not** depend on LIST.

If IRC discovery is added later, require a user-initiated explicit
request per network with a server-supported filter, a configurable hard
row/byte/time budget, cancellation, streaming incremental rows with
backpressure, and a cooldown/TTL. Prefer cached network directory or
CHATHISTORY/metadata supported by a particular network over full LIST.
Never assume IRC LIST supports paging or resume.

## Reconnection

Room JOIN intents and previously acknowledged rooms are stored in
separate per-connection contexts. On disconnect, non-ephemeral joined
rooms become reconnect intents. After authorization of **that same
profile**, resend its pending JOINs even if they do not appear in a
catalog (e.g., private rooms). A JOIN ACK removes an intent; PART removes
the user's explicit intent; synthetic SDR rooms require recreation of
the receiver and are not blindly rejoined. No other profile consumes
these intents. This avoids waiting for LIST and duplicate resends when
a later room-list response arrives.

This pass has not been validated in a running GTK client or live IRC
network. Tests to run: connect/disconnect/reconnect each of two profiles
with disjoint rooms, private rooms, PART while offline, and a large IRC
server that never sends LIST. Confirm no automatic LIST and a single
JOIN per reconnect intent.
