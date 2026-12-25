// SPDX-License-Identifier: GPL-2.0-only
/* Reusable canvas annotations, independent of audio and network code. Store world coordinates; callers own persistence and transforms. */
#ifndef RR_CANVAS_MARKS_H
#define RR_CANVAS_MARKS_H
#include <gtk/gtk.h>
#include <pango/pangocairo.h>
#include <math.h>
typedef enum { RR_MARK_SELECT, RR_MARK_PEN, RR_MARK_DIVIDER, RR_MARK_RECT, RR_MARK_TEXT, RR_MARK_SECTION, RR_MARK_ERASER } RRMarkTool;
typedef enum { RR_MARK_PATH, RR_MARK_LINE, RR_MARK_BOX, RR_MARK_LABEL, RR_MARK_GROUP } RRMarkKind;
typedef struct {
   char *uuid, *text;
   char *font;        /* Pango font description; null follows theme default */
   char *anchor_node; /* Stable graph block ID, never a screen coordinate */
   double anchor_dx, anchor_dy;
   gboolean hidden; /* Transient while its attached block is filtered */
   gboolean underline;
   double label_width; /* text wrap limit in world pixels */
   RRMarkKind kind;
   GArray *xy; /* array of doubles: x0,y0,x1,y1,... */
   GdkRGBA color;
   double width;
   gboolean selected;
} RRMark;
typedef struct {
   char *snapshot;
   gint64 at;
} RRMarkHistory;
typedef struct {
   GPtrArray *items, *undo, *redo;
   RRMarkTool tool;
   GdkRGBA default_color;
   GdkRGBA label_tape, label_ink;
   char *label_font;
   double label_width;
   double default_width;
   RRMark *active;
   gboolean dragging;
   double px, py;
   void (*notify)(gpointer);
   gpointer owner;
} RRMarks;
void rr_mark_free(gpointer p);

void rr_mark_history_free(gpointer p);

RRMarks *rr_marks_new(void (*notify)(gpointer), gpointer owner);

void rr_marks_free(RRMarks *m);

void rr_mark_add_xy(RRMark *s, double x, double y);

RRMark *rr_mark_new(RRMarkKind kind, double x, double y);

char *rr_marks_dump(const RRMarks *m);

gboolean rr_marks_load(RRMarks *m, const char *data);

void rr_marks_changed(RRMarks *m);

void rr_marks_checkpoint(RRMarks *m);

gboolean rr_marks_history(RRMarks *m, gboolean redo);

void rr_mark_label_measure(const RRMark *s, int *width, int *height);
gboolean rr_mark_hit(const RRMark *s, double x, double y, double tolerance);

gboolean rr_marks_press(RRMarks *m, double x, double y, gboolean additive);

gboolean rr_marks_motion(RRMarks *m, double x, double y, gboolean constrain);

void rr_marks_release(RRMarks *m);
gboolean rr_marks_cancel(RRMarks *m);

gboolean rr_marks_delete_selected(RRMarks *m);

void rr_marks_bounds(RRMarks *m, double *width, double *height);

void rr_marks_draw_layer(RRMarks *m, cairo_t *cr, int layer);
void rr_marks_draw(RRMarks *m, cairo_t *cr);
void rr_marks_draw_background(RRMarks *m, cairo_t *cr);
void rr_marks_draw_labels(RRMarks *m, cairo_t *cr);

GHashTable *rr_marks_selection_snapshot(const RRMarks *m, gboolean additive);
void rr_marks_marquee_select(RRMarks *m, GHashTable *base, double x0, double y0, double x1, double y1);

void rr_marks_marquee_draw(cairo_t *cr, double x0, double y0, double x1, double y1, double zoom);

#endif
