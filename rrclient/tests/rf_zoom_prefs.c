// SPDX-License-Identifier: GPL-2.0-only
#include <rrclient/rf.zoom.prefs.h>
#include <rrclient/af.zoom.prefs.h>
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
   /* AF stores actual Hz, not a ratio of a changing source rate. */
   assert(rr_af_span_decode(NULL) == 4000);
   assert(rr_af_span_decode("3000") == 3000);
   assert(rr_af_span_decode("0") == 4000);
   assert(rr_af_span_decode("junk") == 4000);
   equals(rr_af_pan_decode("1500.5"), 1500.5);
   equals(rr_af_pan_decode("nan"), 0.);
   double low, high;
   rr_af_view_bounds(3000, 1500, 8000, &low, &high);
   equals(low, 1500); equals(high, 4500);
   rr_af_view_bounds(3000, 1500, 24000, &low, &high);
   equals(low, 1500); equals(high, 4500);
   rr_af_view_bounds(3000, 1500, 2000, &low, &high);
   equals(low, 0); equals(high, 2000);
   rr_af_view_bounds(3000, 1500, 8000, &low, &high);
   equals(low, 1500); equals(high, 4500);
   puts("PASS: AF/RF zoom persistence and temporary source capability clamping");
   return 0;
}
