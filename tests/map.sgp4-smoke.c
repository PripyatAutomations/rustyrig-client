// SPDX-License-Identifier: MIT
/* Standalone native SGP4 smoke test.
 * cc -std=c99 -Wall -Wextra -Irrclient tests/map.sgp4-smoke.c rrclient/sgp4.c -lm -o /tmp/map-sgp4-smoke
 * /tmp/map-sgp4-smoke
 * Uses plausible LEO and geosynchronous GP mean elements; this verifies
 * initialization, TEME propagation, Earth transforms, and observer angles.
 * Detailed accuracy regression should additionally use Vallado test vectors.
 */
#include <sgp4.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

static int test_orbit(const char *name,double period_revs_per_day,
                      double inclination_deg,double expected_radius,
                      double tolerance) {
    sgp4_elements_t elements={0};
    elements.epoch_jd=sgp4_unix_to_jd(1704067200.);
    elements.inclination=sgp4_deg_to_rad(inclination_deg);
    elements.raan=sgp4_deg_to_rad(100.);
    elements.eccentricity=0.0002;
    elements.arg_perigee=sgp4_deg_to_rad(60.);
    elements.mean_anomaly=sgp4_deg_to_rad(70.);
    elements.mean_motion=period_revs_per_day*SGP4_TWO_PI/1440.;
    sgp4_state_t state={0};
    if(sgp4_init(&state,&elements)!=SGP4_SUCCESS) {
        fprintf(stderr,"%s: init failed\n",name);return 1;
    }
    for(int minute=-45;minute<=45;minute+=15) {
        sgp4_result_t r={0};
        if(sgp4_propagate(&state,(double)minute,&r)!=SGP4_SUCCESS) {
            fprintf(stderr,"%s: propagation at %d failed\n",name,minute);
            return 1;
        }
        double radius=hypot(hypot(r.r[0],r.r[1]),r.r[2]);
        double speed=hypot(hypot(r.v[0],r.v[1]),r.v[2]);
        if(!isfinite(radius)||fabs(radius-expected_radius)>tolerance||
           !isfinite(speed)||speed<2.||speed>9.) {
            fprintf(stderr,"%s: implausible radius=%.3f speed=%.3f\n",
                    name,radius,speed);
            return 1;
        }
        sgp4_vec3_t teme={r.r[0],r.r[1],r.r[2]},ecef={0};
        double jd=elements.epoch_jd+minute/1440.;
        sgp4_eci_to_ecef(&teme,sgp4_gmst(jd),&ecef);
        sgp4_geodetic_t geo={0};
        sgp4_ecef_to_geodetic(&ecef,&geo);
        if(!isfinite(geo.lat_rad)||!isfinite(geo.lon_rad)||
           !isfinite(geo.alt_km)||geo.alt_km<100.)return 1;
        sgp4_geodetic_t observer={
           .lat_rad=geo.lat_rad,.lon_rad=geo.lon_rad,.alt_km=0.
        };
        sgp4_look_angles_t look={0};
        sgp4_look_angles(&ecef,&observer,&look);
        if(!isfinite(look.azimuth_rad)||!isfinite(look.elevation_rad)||
           look.elevation_rad<sgp4_deg_to_rad(88.)||
           look.range_km<100.)return 1;
    }
    printf("%s: passed\n",name);
    return 0;
}
int main(void) {
    int failures=0;
    failures+=test_orbit("LEO",15.5,51.6,6790.,180.);
    failures+=test_orbit("GEO",1.0027,0.1,42164.,1000.);
    return failures?EXIT_FAILURE:EXIT_SUCCESS;
}
