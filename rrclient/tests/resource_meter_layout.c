// SPDX-License-Identifier: GPL-2.0-only
#include <rrclient/resource.meter.layout.h>
#include <assert.h>
#include <stdio.h>

static void check(unsigned logical_width, unsigned density, unsigned columns) {
   rr_meter_legend_plan_t plan=rr_meter_legend_plan(logical_width);
   assert(plan.density==density);
   assert(plan.columns==columns);
   assert((10u+plan.columns-1u)/plan.columns<=10u);
}
int main(void) {
   check(120,1,2);
   check(180,1,4);
   check(200,1,5);
   check(208,1,5); /* narrow sidebar, 2 legend rows */
   check(320,2,3);
   check(480,2,5);
   check(800,3,6);
   check(0,1,1);
   puts("PASS: compact legend columns follow logical GTK width");
   return 0;
}
