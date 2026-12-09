# Source ownership after the runtime split

The client builds rrclient, its frontend, the time helper and gmatrix. Worker code and tests live in librustyrig; bridges and modem workers are separate rrpk inputs. The headless GPIO provider and legacy DDS sources belong to rustyrig-rrserver. The IQ descriptor implementation and regression are in librustyrig.

Removed legacy librrsdrmgr source was not in the build inventory; the active local SDR implementations communicate directly with rrsdr. The old source remains recoverable from Git history.

Use rrpk for package builds, or the installed SDK for standalone builds. Do not copy shared SDK headers or binaries back into this checkout.
