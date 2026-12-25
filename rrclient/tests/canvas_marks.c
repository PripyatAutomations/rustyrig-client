// SPDX-License-Identifier: GPL-2.0-only
/* Run with test_canvas_marks.sh against the shared annotation implementation. */
#include <assert.h>
#include <rrclient/gtk/gtk.canvas-marks.h>
int main(void) {
   RRMarks *m = rr_marks_new(NULL, NULL);
   m->tool = RR_MARK_SECTION;
   assert(rr_marks_press(m, 100, 100, FALSE));
   assert(rr_marks_motion(m, 400, 300, FALSE));
   rr_marks_release(m);
   assert(m->items->len == 1);
   assert(m->tool == RR_MARK_SELECT);
   assert(!rr_marks_press(m, 600, 600, FALSE));
   assert(m->items->len == 1);
   m->tool = RR_MARK_RECT;
   assert(rr_marks_press(m, 500, 500, FALSE));
   assert(rr_marks_cancel(m));
   assert(m->items->len == 1);
   assert(m->tool == RR_MARK_SELECT);
   assert(!rr_mark_hit(g_ptr_array_index(m->items, 0), 200, 200, 5));
   assert(rr_mark_hit(g_ptr_array_index(m->items, 0), 100, 110, 5));
   char *saved = rr_marks_dump(m);
   RRMarks *copy = rr_marks_new(NULL, NULL);
   assert(rr_marks_load(copy, saved));
   assert(copy->items->len == 1);
   assert(rr_marks_history(m, FALSE));
   assert(m->items->len == 0);
   assert(rr_marks_history(m, TRUE));
   assert(m->items->len == 1);
   m->tool = RR_MARK_SELECT;
   RRMark *mark = g_ptr_array_index(m->items, 0);
   rr_marks_marquee_select(m, NULL, 0, 0, 500, 500);
   assert(mark->selected);
   GHashTable *base = rr_marks_selection_snapshot(m, TRUE);
   rr_marks_marquee_select(m, base, 0, 0, 50, 50);
   assert(mark->selected);
   mark->hidden = TRUE;
   rr_marks_marquee_select(m, base, 0, 0, 500, 500);
   assert(!mark->selected);
   mark->hidden = FALSE;
   g_hash_table_unref(base);
   rr_marks_marquee_select(m, NULL, 0, 0, 50, 50);
   assert(!mark->selected);
   assert(rr_marks_press(m, 100, 110, FALSE));
   rr_marks_release(m);
   assert(rr_marks_delete_selected(m));
   assert(m->items->len == 0);
   g_free(saved);
   rr_marks_free(copy);
   rr_marks_free(m);

   return 0;
}
