# UI status reporting and diagnostics

A status or validation message displayed in a GTK window, dialog, or
tab **must be logged on change**. Tester logs must be sufficient to
reconstruct failures without screenshots.

GTK labels: include `<rrclient/gtk.status-log.h>`, then call

```c
status = gtk_label_new("");
rr_gtk_status_watch(status, "gtk.feature", LOG_DEBUG);
```

before any asynchronous update. The watch handles all subsequent
`gtk_label_set_text()` calls, deduplicates unchanged text, and
keeps ordinary progress at `LOG_DEBUG` and elevates failure messages to `LOG_WARN`. For high-rate
state/measurement fields choose `LOG_CRAZY`, and for clock/throughput
or other per-frame/per-second telemetry choose `LOG_BLITZKREIG`.
These levels prevent normal log floods while retaining detailed
profiling when enabled.

For non-label widgets (e.g. the sign-on Cairo panel) log when the
underlying status actually changes. For core/TUI-originated statuses
log at the model setter or event source so no GTK instance is needed.
Do not log user secrets or raw passwords; log the *result* of operations
instead. Never log again from a redraw function, a per-frame renderer,
or `receiver_directory_info()`.

The SDR Directory additionally prints the independent provider cache
state for Kiwi/AetherSDR, OpenWebRX, SpyServer, FM-DX, UberSDR, SDR List,
Receiverbook and SDRx.io. Logs record provider imports and cluster
status replies, including whether the server has a valid cache,
upstream HTTP result and refresh schedule. Reading the Directory
does not force an upstream download. A standalone client still owns
its private manual/User SDR entries and provider cache.

## Diagnostic profile duration

The Logger Settings dialog offers remote diagnostic overrides for **5, 15,
30 or 60 minutes**, plus **Until Restart**. The last choice applies only
to the selected server process; it is held in memory, never written into
the server configuration, and ends on server restart or when Normal is
applied. Server logging changes require admin or owner permission and
cannot enable security/audit-sensitive debugging. Client-side profiles
remain active until manually changed.

## Troubleshoot one problem at a time

The bundled Normal profile keeps warnings, critical errors and audit entries. Routine
progress and successful transitions are still available at DEBUG. A warning
should name the failed operation, the affected room/device/server, and
what to check next. Repeated counters belong in DEBUG; warn again when the
failure changes or recurs after recovery. Silence while keyed, retries
during startup, and old packets discarded on key-up are not automatically
faults.

In **Log → Logger Settings**, select the **Target**, choose a **Debug
profile**, click **Load**, then **Apply**. Reproduce once and start with
the first failed step, not the last symptom. Useful starting points:

| Symptom | Profile |
| --- | --- |
| PTT works but no transmit audio | Transmit audio / PTT |
| The wrong sound device opens, or none opens | Audio devices / no sound |
| A remote graph will not load or save | Remote Routing / Apply |
| Audio breaks when switching codec or transport | Codec / media transport |
| The radio stops responding to CAT | Radio control / CAT |
| The client cannot sign in | Connection / sign-in (client only) |

Client profiles affect this running client; load Normal and apply to
restore the usual filter. Server profiles require admin or owner access,
only add temporary diagnostics, and expire after the selected time.
Load Normal and apply to stop a server capture early. Logger Settings
shows the server's response, or tells you if the client could not send
the request. Leaving the rules field blank does not stop another active
override: load Normal first. Neither mode removes audit records.
