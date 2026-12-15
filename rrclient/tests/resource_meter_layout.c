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
   check(120,2,1);
   check(180,2,2);
   check(200,2,3);
   check(208,2,3); /* narrow sidebar still has visible category names */
   check(320,2,4);
   check(480,2,7);
   check(800,3,6);
   check(0,2,1);
   puts("PASS: named legend toggles fit logical GTK width");
   return 0;
}
