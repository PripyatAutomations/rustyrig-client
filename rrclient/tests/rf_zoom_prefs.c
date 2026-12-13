// SPDX-License-Identifier: GPL-2.0-only
#include <rrclient/rf.zoom.prefs.h>
#include <assert.h>
#include <string.h>
#include <stdio.h>
static void equals(double actual, double expected) {
   assert(fabs(actual - expected) < 1e-6);
}
int main(void) {
   /* New views are not automatically reset to an unusably wide 1x span. */
   equals(rr_rf_zoom_decode(NULL, 2.), 2.);
   equals(rr_rf_zoom_decode("0:0", 2.), 2.); /* old unmodified widget */
   equals(rr_rf_zoom_decode("v2:0", 2.), 0.); /* user deliberately chose wide */
   equals(rr_rf_zoom_decode("v2:3.4", 2.), 3.4);
   equals(rr_rf_zoom_decode("3:0.4", 2.), 3.4);
   equals(rr_rf_zoom_decode("0:4.5", 2.), 4.5); /* legacy remote */
   equals(rr_rf_zoom_decode("2:5", 2.), 5.);   /* legacy remote */
   equals(rr_rf_zoom_decode("9:0", 2.), 2.);
   equals(rr_rf_zoom_decode("oops", 2.), 2.);
   for (int i = 0; i <= 30; i++) {
      double requested = i / 5.;
      char *encoded = rr_rf_zoom_encode(requested);
      assert(g_str_has_prefix(encoded, "v2:"));
      equals(rr_rf_zoom_decode(encoded, 2.), requested);
      g_free(encoded);
   }
   unsigned native = 0;
   double fraction = 0;
   rr_rf_zoom_local_levels(4.6, 0, 2, &native, &fraction);
   equals(native + fraction, 2.); /* temporary receiver cap */
   rr_rf_zoom_local_levels(4.6, 0, 6, &native, &fraction);
   equals(native + fraction, 4.6); /* original preference restored */
   puts("PASS: RF zoom persistence, legacy remote migration and capability clamping");
   return 0;
}
