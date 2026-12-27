# External-only patchbay migration (tester diagnostic)

The client-side legacy utility executor is **disabled by default** beginning
with the external-only migration. Squelch (S), Comfort Noise Generator (C),
and Speech Detector (V) now create executable instances through
`librustyrig-patchbay` instead of their compiled-in DSP dispatch.
Other legacy `proc.utility.*` kinds (including Beep Buster until its
telemetry migration) remain deliberately unavailable by default.
Persisted configuration is **not deleted**: GTK's retained graph blueprint
can display missing nodes with their identities, layout and wires.
Unavailable blocks must never silently execute an old built-in.

To temporarily recover a graph with legacy utilities during the migration,
launch the client with:

```sh
RR_PATCHBAY_ALLOW_LEGACY_UTILITIES=1 rustyrig-client
```

This is a temporary migration escape hatch, **not** a substitute for the
module runtime, and must be removed with the legacy utility code. Rebuild
and relaunch with the flag absent to exercise external-only behavior.
The gate currently targets **client utilities only**; it does not make
other patchbay families external. The module runtime scans the directory
published by `pkg-config --variable=module_dir rrpb-core`, or the
`RR_PATCHBAY_MODULE_DIR` environment override, and watches for new
immutable module generations. Compatible, non-TX module-owned utility
instances can be hot-replaced via the core-thread reload event. TX-connected
utilities retain their existing module generation until TX/PTT-safe
handoff is available. No restart is required to discover a new module,
although missing saved blocks may need explicit activation after installation.

The client build requires `librustyrig-patchbay-dev` and runtime packages
`librustyrig-patchbay-{core,audio,dsp}`. rrpk's dependency schedule already
builds the patchbay package before the client.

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
