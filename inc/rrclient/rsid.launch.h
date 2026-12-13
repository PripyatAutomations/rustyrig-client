// SPDX-License-Identifier: GPL-2.0-only
#ifndef RRCLIENT_RSID_LAUNCH_H
#define RRCLIENT_RSID_LAUNCH_H
/* Explicitly supported RSID -> installed modem argument mappings.
 * A detected RSID is untrusted telemetry, NOT a command or TX grant.
 * Unsupported/upstream-only variants must never silently start a different mode.
 */
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
typedef struct {
   char engine[16], option[24];
   unsigned value;
} rr_rsid_launch_t;
static inline bool rr_rsid_launch_plan(const char *mode,unsigned center,
                                       rr_rsid_launch_t *out) {
   if (!mode || !out || center<300 || center>3700) return false;
   rr_rsid_launch_t p={{0},{0},0};
   static const char *const psk[]={"BPSK31","BPSK63","BPSK125",
      "QPSK31","QPSK63","QPSK125"};
   for (unsigned i=0;i<sizeof(psk)/sizeof(psk[0]);i++) {
      if (!strcmp(mode,psk[i])) {
         if (center>3500) return false;
         strcpy(p.engine,"psk");
         strcpy(p.option,mode);
         p.value=center;
         *out=p;return true;
      }
   }
   /* RSID does not announce CW speed, so 20 WPM is an editable
    * receive-only starting estimate, never an inferred TX speed. */
   if (!strcmp(mode,"CW")) {
      strcpy(p.engine,"cw");strcpy(p.option,"20");
      p.value=center;*out=p;return true;
   }
   if (!strcmp(mode,"FELD_HELL")) {
      strcpy(p.engine,"hell");strcpy(p.option,"auto");
      p.value=center;*out=p;return true;
   }
   /* MT63's current upstream library has fixed audio carrier centers.
    * Do not launch a wrong-frequency worker from an arbitrary RSID offset. */
   static const struct {const char *rsid,*preset;unsigned hz;} mt63[]={
      {"MT63_500_ST","500S",750}, {"MT63_500_LG","500L",750},
      {"MT63_1000_ST","1000S",1000},{"MT63_1000_LG","1000L",1000},
      {"MT63_2000_ST","2000S",1500},{"MT63_2000_LG","2000L",1500}
   };
   for(unsigned i=0;i<sizeof(mt63)/sizeof(mt63[0]);i++) {
      if(!strcmp(mode,mt63[i].rsid)) {
         if(center+100<mt63[i].hz || center>mt63[i].hz+100) return false;
         strcpy(p.engine,"mt63"); strcpy(p.option,mt63[i].preset);
         p.value=0; *out=p; return true;
      }
   }
   unsigned tones=0,bw=0;
   char canonical[48];
   if (sscanf(mode,"OLIVIA_%u_%u",&tones,&bw)==2) {
      snprintf(canonical,sizeof(canonical),"OLIVIA_%u_%u",tones,bw);
      if (!strcmp(mode,canonical) &&
          (tones==4||tones==8||tones==16||tones==32||tones==64) &&
          (bw==125||bw==250||bw==500||bw==1000||bw==2000)) {
         strcpy(p.engine,"olivia");
         snprintf(p.option,sizeof(p.option),"%u",tones);
         p.value=bw; *out=p;return true;
      }
   }
   if (sscanf(mode,"CONTESTIA_%u_%u",&tones,&bw)==2) {
      snprintf(canonical,sizeof(canonical),"CONTESTIA_%u_%u",tones,bw);
      if (!strcmp(mode,canonical) &&
          (tones==4||tones==8||tones==16||tones==32||tones==64) &&
          (bw==125||bw==250||bw==500||bw==1000||bw==2000)) {
         strcpy(p.engine,"contestia");
         snprintf(p.option,sizeof(p.option),"%u",tones);
         p.value=bw; *out=p;return true;
      }
   }
   if (!strcmp(mode,"MFSK16") || !strcmp(mode,"MFSK32") ||
       !strcmp(mode,"MFSK64")) {
      if ((!strcmp(mode,"MFSK32") && center<450) ||
          (!strcmp(mode,"MFSK64") && center<700) || center<350) return false;
      strcpy(p.engine,"mfsk");strcpy(p.option,mode);
      p.value=center;*out=p;return true;
   }
   for (unsigned baud=45;baud<=75;baud+=5) {
      if (baud!=45 && baud!=50 && baud!=75) continue;
      snprintf(canonical,sizeof(canonical),"RTTY_%u",baud);
      if (!strcmp(mode,canonical)) {
         if (center<300 || center>3500) return false;
         strcpy(p.engine,"rtty");
         snprintf(p.option,sizeof(p.option),"%u",baud);
         p.value=center;*out=p;return true;
      }
   }
   if (!strcmp(mode,"AMTOR_FEC") && center<=3500) {
      strcpy(p.engine,"amtor");strcpy(p.option,"AMTOR-B");
      p.value=center;*out=p;return true;
   }
   for (unsigned speed=1;speed<=4;speed*=2) {
      snprintf(canonical,sizeof(canonical),"THROB_%u",speed);
      if (!strcmp(mode,canonical)) {
         strcpy(p.engine,"throb");
         snprintf(p.option,sizeof(p.option),"THROB%u",speed);
         p.value=center;*out=p;return true;
      }
      snprintf(canonical,sizeof(canonical),"THROBX_%u",speed);
      if (!strcmp(mode,canonical)) {
         strcpy(p.engine,"throb");
         snprintf(p.option,sizeof(p.option),"THROBX%u",speed);
         p.value=center;*out=p;return true;
      }
   }
   static const unsigned domino_speeds[]={5,11,16,22};
   for(unsigned i=0;i<sizeof(domino_speeds)/sizeof(domino_speeds[0]);i++) {
      snprintf(canonical,sizeof(canonical),"DOMINOEX_%u",domino_speeds[i]);
      if (!strcmp(mode,canonical) && center>=700) {
         strcpy(p.engine,"domino");
         snprintf(p.option,sizeof(p.option),"DOMINOEX%u",domino_speeds[i]);
         p.value=center;*out=p;return true;
      }
   }
   static const unsigned thor_speeds[]={4,5,8,11,16,22};
   for(unsigned i=0;i<sizeof(thor_speeds)/sizeof(thor_speeds[0]);i++) {
      snprintf(canonical,sizeof(canonical),"THOR_%u",thor_speeds[i]);
      if (!strcmp(mode,canonical)) {
         strcpy(p.engine,"thor");
         snprintf(p.option,sizeof(p.option),"THOR%u",thor_speeds[i]);
         p.value=center;*out=p;return true;
      }
   }
   return false;
}
#endif
