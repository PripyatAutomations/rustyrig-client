// SPDX-License-Identifier: GPL-2.0-only
#include <rrclient/rsid.launch.h>
#include <assert.h>
#include <string.h>
#include <stdio.h>
static void expect(const char *mode,unsigned hz,const char *engine,
                   const char *option,unsigned value) {
   rr_rsid_launch_t p;
   assert(rr_rsid_launch_plan(mode,hz,&p));
   assert(!strcmp(p.engine,engine));
   assert(!strcmp(p.option,option));
   assert(p.value==value);
}
int main(void) {
   expect("BPSK31",1500,"psk","BPSK31",1500);
   expect("QPSK125",1600,"psk","QPSK125",1600);
   expect("OLIVIA_8_250",1500,"olivia","8",250);
   expect("CONTESTIA_16_500",1500,"contestia","16",500);
   expect("RTTY_45",2125,"rtty","45",2125);
   expect("MFSK32",1500,"mfsk","MFSK32",1500);
   expect("THROBX_4",1500,"throb","THROBX4",1500);
   expect("DOMINOEX_16",1500,"domino","DOMINOEX16",1500);
   expect("THOR_11",1500,"thor","THOR11",1500);
   expect("AMTOR_FEC",1615,"amtor","AMTOR-B",1615);
   expect("CW",700,"cw","20",700);
   expect("FELD_HELL",980,"hell","auto",980);
   expect("MT63_500_ST",750,"mt63","500S",0);
   expect("MT63_1000_LG",1000,"mt63","1000L",0);
   expect("MT63_2000_ST",1500,"mt63","2000S",0);
   rr_rsid_launch_t p;
   const char *unsupported[]={"MT63_1000_VST","PACTOR1_FEC","PSK125R",
       "MFSK8","MFSK128","OLIVIA_8_250junk","RTTY_ASCII_7",
       "DOMINOEX_44","THOR_100","BPSK31;rm -rf /"};
   for(unsigned i=0;i<sizeof(unsupported)/sizeof(*unsupported);i++)
      assert(!rr_rsid_launch_plan(unsupported[i],1500,&p));
   assert(!rr_rsid_launch_plan("BPSK31",0,&p));
   assert(!rr_rsid_launch_plan("DOMINOEX_16",400,&p));
   assert(!rr_rsid_launch_plan("MT63_1000_LG",1500,&p));
   assert(!rr_rsid_launch_plan("OLIVIA_8_250",1500,NULL));
   puts("PASS: bounded RSID suggestions, exact presets, unsupported mode default-deny");
   return 0;
}
