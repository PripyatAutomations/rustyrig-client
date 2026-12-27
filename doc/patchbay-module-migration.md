# External-only patchbay migration (tester diagnostic)

The client-side legacy utility executor is **disabled by default** beginning
with the external-only migration. `rrclient/audio.blocks.c` deliberately
does not create legacy `proc.utility.*` instances on startup or from Add
Block. Persisted utility configuration is **not deleted**: GTK's retained
graph blueprint can display missing nodes with their saved identities and
wires. Unavailable blocks must not silently execute an old built-in.

To temporarily recover a graph with legacy utilities during the migration,
launch the client with:

```sh
RR_PATCHBAY_ALLOW_LEGACY_UTILITIES=1 rustyrig-client
```

This is a temporary migration escape hatch, **not** a substitute for the
module runtime, and must be removed with the legacy utility code. Rebuild
and relaunch with the flag absent to exercise external-only behavior.
Currently, this guard targets **client utility execution only**. It does not
claim that every patchbay family is external, nor does it activate the
standalone patchbay DSP modules by itself.

## Remaining hard blockers

- Activate executable rrpb providers in client/server graph owners.
- Bind module leases to real graph instances and every callback/handler.
- Quiesce affected nodes, migrate state, atomically publish, rollback, and
  retire only when all old leases/workers have drained.
- Externalize remaining built-in categories (controls, indicators,
  generators, transports, logic, routing and server-side families).
- Provide a machine-readable built-in/provider coverage report in both
  client and server, then fail CI if any external-only type resolves through
  a compiled-in executor.
- Keep missing saved block identities, layout, wires and properties; do
  not reinterpret an unavailable block as another kind.
- Validate no accidental PTT rekey, silent routing fallback, or dropped
  saved configuration during migration.

The end state must have no legacy executor override and no duplicate
built-in DSP implementations. Generic graph mechanics, wire rendering,
transport infrastructure, and security policy remain host facilities.
