#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Source-level migration contract; the integration build separately verifies
# linker/ABI operation using the installed patchbay packages.
set -eu
cd "$(dirname "$0")/../.."
src=rrclient/audio.blocks.c
grep -Fq '#include <rrpb/instance.h>' "$src"
grep -Fq 'rrpb_instance_create(registry, external_type, id, rate, 1' "$src"
grep -Fq 'rrpb_instance_process(external, samples, out, n, control)' "$src"
grep -Fq 'rrpb_instance_destroy_quiesced(external)' "$src"
grep -Fq 'rrpb_instance_replace_live(instance, utility_module_registry, 2000' "$src"
grep -Fq 'rrpb_registry_watch(utility_module_registry' "$src"
grep -Fq 'case '\''S'\'': return "rr-core:audio/squelch";' "$src"
grep -Fq 'case '\''C'\'': return "rr-core:audio/cng";' "$src"
grep -Fq 'case '\''V'\'': return "rr-core:dsp/speech-detector";' "$src"
grep -Fq 'if (!allow_legacy && !external_type)' "$src"
grep -Fq 'saved configuration retained' "$src"
grep -Fq 'librustyrig-patchbay-dev' debian/control
grep -Fq 'pkg-config --exists rrpb-core' GNUmakefile
echo 'PASS: external patchbay utility ownership, missing-block gate and live reload path'
