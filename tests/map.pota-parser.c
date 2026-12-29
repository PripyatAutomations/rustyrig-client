// SPDX-License-Identifier: GPL-2.0-only
/* POTA parser regression checks; build with the project GLib/json support.
 * This fixture mirrors api.pota.app/spot/activator public schema.
 * It verifies coordinates are bounded, timestamps are mandatory, and
 * 'expire' is remaining seconds at retrieval (not since spotTime).
 */
#include <rrclient/map.pota.h>
#include <glib.h>
#include <string.h>
static const char fixture[]= 
  "[{\"activator\":\"K1ABC\",\"reference\":\"US-1234\","
  "\"latitude\":40.25,\"longitude\":-74.6,"
  "\"spotTime\":\"2026-12-29T07:04:55\","
  "\"expire\":120,\"frequency\":\"14074\",\"mode\":\"FT8\","
  "\"source\":\"RBN\",\"invalid\":null,\"name\":\"Test Park\"}]";
static const char no_location[]=
  "[{\"activator\":\"K1ABC\",\"reference\":\"US-1234\","
  "\"spotTime\":\"2026-12-29T07:04:55\","
  "\"expire\":120}]";
static const char no_date[]=
  "[{\"activator\":\"K1ABC\",\"reference\":\"US-1234\","
  "\"latitude\":40.25,\"longitude\":-74.6,\"expire\":120}]";
static void test_pota_good(void) {
   GDateTime *stamp=g_date_time_new_from_iso8601(
      "2026-12-29T07:06:00Z",NULL);
   g_assert_nonnull(stamp);
   gint64 fetched=g_date_time_to_unix(stamp);
   g_date_time_unref(stamp);
   rr_map_pota_t *s=rr_map_pota_parse(fixture,strlen(fixture),fetched);
   g_assert_nonnull(s);
   g_assert_cmpuint(s->spots->len,==,1);
   rr_map_pota_spot_t *p=&g_array_index(s->spots,rr_map_pota_spot_t,0);
   g_assert_cmpstr(p->call,==,"K1ABC");
   g_assert_cmpstr(p->park,==,"US-1234");
   g_assert_cmpfloat(p->latitude,==,40.25);
   g_assert_cmpint(p->expires_at,==,fetched+120);
   g_assert_cmpfloat(p->frequency_khz,==,14074.);
   rr_map_pota_free(s);
}
static void test_pota_invalid(void) {
   GDateTime *stamp=g_date_time_new_from_iso8601(
      "2026-12-29T07:06:00Z",NULL);
   gint64 fetched=g_date_time_to_unix(stamp);
   g_date_time_unref(stamp);
   rr_map_pota_t *s=rr_map_pota_parse(no_location,strlen(no_location),fetched);
   g_assert_nonnull(s);g_assert_cmpuint(s->spots->len,==,0);
   rr_map_pota_free(s);
   s=rr_map_pota_parse(no_date,strlen(no_date),fetched);
   g_assert_nonnull(s);g_assert_cmpuint(s->spots->len,==,0);
   rr_map_pota_free(s);
   s=rr_map_pota_parse("<html>error</html>",18,fetched);
   g_assert_null(s);
}
int main(int argc,char **argv) {
   g_test_init(&argc,&argv,NULL);
   g_test_add_func("/map/pota/valid",test_pota_good);
   g_test_add_func("/map/pota/missing-data",test_pota_invalid);
   return g_test_run();
}
