#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

${CC:-cc} -std=c11 -Wall -Wextra -Werror -Iinc -x c -o "$work/prestart" - <<'C'
#include <rrclient/roomtx.codec-policy.h>
#include <assert.h>
int main(void) {
   /* Subscribed, explicitly wired TX is prewarmed BEFORE any PTT. */
   assert(rr_roomtx_codec_wanted(true, true, false));
   assert(rr_roomtx_codec_wanted(true, true, true));
   /* A currently granted TX still resolves its encoder, even if its
    * graph is miswired; the PCM send gate independently refuses audio. */
   assert(rr_roomtx_codec_wanted(true, false, true));
   assert(!rr_roomtx_codec_wanted(true, false, false));
   assert(!rr_roomtx_codec_wanted(false, true, false));
   assert(!rr_roomtx_codec_wanted(false, true, true));
   return 0;
}
C
"$work/prestart"

# Protect the real transport boundary, not only the policy helper.
grep -Fq 'rr_roomtx_codec_wanted(' rrclient/roomtx.c
grep -Fq 'fwdsp_codec_local_input_ready(' rrclient/roomtx.c
grep -Fq 'fwdsp_codec_local_tx_session(' rrclient/roomtx.c
grep -Fq 'fwdsp_codec_stop_channel_immediate(' rrclient/roomtx.c
grep -Fq '!rrclient_media_local_tx(tx->uuid)' rrclient/roomtx.c
echo 'PASS: TX codec prewarms on a wired subscription; confirmed PTT still owns media permission'
