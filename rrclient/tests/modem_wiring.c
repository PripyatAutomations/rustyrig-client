// SPDX-License-Identifier: GPL-2.0-only
#include <rrclient/modem.wiring.h>
#include <assert.h>
#include <stdio.h>
int main(void) {
   assert(rr_modem_pcm_rate_compatible("acars",48000));
   assert(!rr_modem_pcm_rate_compatible("acars",16000));
   assert(!rr_modem_pcm_rate_compatible("acars",44100));
   assert(rr_modem_pcm_rate_compatible("fmlink",48000));
   assert(!rr_modem_pcm_rate_compatible("fmlink",0));
   for (unsigned i=0;i<3;i++) {
      const char *const e[]={"mt63","pskr","psk8"};
      assert(rr_modem_pcm_rate_compatible(e[i],16000));
      assert(rr_modem_pcm_rate_compatible(e[i],44100));
      assert(rr_modem_pcm_rate_compatible(e[i],48000));
      assert(!rr_modem_pcm_rate_compatible(e[i],0));
      assert(!rr_modem_pcm_rate_compatible(e[i],8000));
   }
   assert(!rr_modem_pcm_rate_compatible("ft8",0));
   assert(rr_modem_pcm_rate_compatible("ft8",16000));
   /* Narrowband decoders must never become HQ-only graph sinks. Legacy
    * workers process at 16 kHz; the capture bridge may accept HQ inputs. */
   const char *const narrowband[]={"sstv","wefax","ft8","ft4","wspr","aprs","psk"};
   for (unsigned i=0;i<sizeof(narrowband)/sizeof(narrowband[0]);i++) {
      assert(rr_modem_pcm_rate_compatible(narrowband[i],16000));
      assert(rr_modem_pcm_rate_compatible(narrowband[i],44100));
      assert(rr_modem_pcm_rate_compatible(narrowband[i],48000));
   }
   assert(!rr_modem_pcm_rate_compatible("ft8",32000));
   assert(!rr_modem_pcm_rate_compatible("",48000));
   puts("PASS: modem blocks accept LQ/HQ capture rates and enforce native-rate restrictions");
   return 0;
}
