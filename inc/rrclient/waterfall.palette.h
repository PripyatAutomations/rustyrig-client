/* SPDX-License-Identifier: GPL-2.0-only
 * Shared client AF/RF waterfall palettes. Indices are persisted in SQLite:
 * append new palettes, never reorder existing entries.
 * Used by both GTK and the terminal renderer; no GTK dependency.
 */
#ifndef RRCLIENT_WATERFALL_PALETTE_H
#define RRCLIENT_WATERFALL_PALETTE_H
#include <stdint.h>
#include <stddef.h>
typedef struct {
   double r, g, b;
} palette_rgb_t;
typedef struct {
   const char *name;
   palette_rgb_t stops[5];
} palette_t;
static const palette_t palettes[] = {{"Classic", {{.02, .05, .16}, {.04, .28, .68}, {.03, .77, .68}, {.99, .77, .13}, {1, .16, .10}}},
                                     {"Viridis", {{.267, .005, .329}, {.230, .322, .546}, {.128, .567, .551}, {.369, .789, .383}, {.993, .906, .144}}},
                                     {"Plasma", {{.050, .030, .528}, {.495, .012, .658}, {.798, .280, .470}, {.973, .585, .252}, {.940, .975, .131}}},
                                     {"Inferno", {{.002, .001, .014}, {.258, .039, .407}, {.578, .148, .404}, {.902, .364, .184}, {.988, .998, .645}}},
                                     {"Magma", {{.001, .000, .014}, {.251, .059, .447}, {.550, .161, .506}, {.870, .369, .349}, {.987, .991, .749}}},
                                     {"Turbo", {{.190, .072, .232}, {.160, .490, .971}, {.258, .905, .497}, {.984, .735, .190}, {.480, .016, .011}}},
                                     {"Grayscale", {{0, 0, 0}, {.25, .25, .25}, {.5, .5, .5}, {.75, .75, .75}, {1, 1, 1}}},
                                     {"Green phosphor", {{0, .025, 0}, {0, .13, .025}, {.02, .38, .06}, {.22, .76, .18}, {.78, 1, .68}}},
                                     {"Amber phosphor", {{.035, .012, 0}, {.22, .060, 0}, {.48, .18, .008}, {.85, .49, .055}, {1, .91, .51}}},
                                     {"Ice", {{.015, .026, .095}, {.035, .13, .32}, {.10, .43, .68}, {.41, .78, .91}, {.92, 1, 1}}},
                                     {"Heat", {{0, 0, 0}, {.38, 0, .02}, {.84, .08, .01}, {1, .57, .03}, {1, 1, .80}}},
                                     {"Ocean", {{0, .018, .065}, {0, .14, .29}, {0, .39, .48}, {.06, .72, .73}, {.76, 1, .91}}},
                                     {"SDR# classic", {{0, 0, 0}, {.04, .06, .12}, {.02, .30, .58}, {.02, .75, .95}, {1, .86, .24}}},
                                     {"SDR# enhanced", {{0, 0, 0}, {.02, .08, .24}, {.04, .53, .63}, {.95, .80, .12}, {1, 1, .94}}},
                                     {"HDSDR", {{0, 0, 0}, {0, .08, .28}, {.02, .40, .72}, {.10, .90, .95}, {1, .95, .85}}},
                                     {"GQRX", {{0, 0, .05}, {.10, .05, .35}, {.65, .03, .45}, {1, .30, .12}, {1, .95, .55}}},
                                     {"SDR++", {{0, 0, .05}, {.03, .13, .46}, {.04, .58, .78}, {.25, .90, .48}, {1, .92, .24}}},
                                     {"Sora", {{.01, .01, .04}, {.03, .05, .31}, {.08, .32, .72}, {.20, .78, .88}, {.98, .90, .43}}},
                                     {"Red", {{.01, .01, .02}, {.08, .02, .03}, {.38, .04, .05}, {.82, .13, .08}, {1, .66, .28}}},
                                     {"Classic black-blue", {{0, 0, 0}, {0, .025, .12}, {0, .12, .40}, {.05, .50, .80}, {.75, .95, 1}}}};


#define RR_WATERFALL_PALETTE_COUNT (sizeof(palettes)/sizeof(palettes[0]))
static inline uint32_t rr_waterfall_palette_rgb(double v,unsigned palette) {
   if(!(v>=0.)) v=0.;
   if(v>1.) v=1.;
   if(palette>=RR_WATERFALL_PALETTE_COUNT) palette=0;
   double pos=v*4.;
   unsigned index=(unsigned)pos;
   if(index>3u) index=3u;
   double fraction=pos-index;
   const palette_rgb_t *stops=palettes[palette].stops;
   unsigned r=(unsigned)(255.*(stops[index].r+fraction*(stops[index+1].r-stops[index].r)));
   unsigned g=(unsigned)(255.*(stops[index].g+fraction*(stops[index+1].g-stops[index].g)));
   unsigned b=(unsigned)(255.*(stops[index].b+fraction*(stops[index+1].b-stops[index].b)));
   return (r<<16)|(g<<8)|b;
}
#endif
