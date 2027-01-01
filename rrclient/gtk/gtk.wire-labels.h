/* SPDX-License-Identifier: GPL-2.0-only */
/* Shared view-only wire annotations. Paths are borrowed for one paint.
 * All coordinates are logical canvas units, font sizes are screen pixels. */
#ifndef RR_GTK_WIRE_LABELS_H
#define RR_GTK_WIRE_LABELS_H
#include <librustyui/gtk.patchbay.render.h>
#include <rrclient/database.h>
typedef struct { double x0,y0,x1,y1; } rr_wire_label_rect_t;
typedef struct {
   const cairo_path_t *path;
   const char *source, *target, *value;
} rr_wire_label_entry_t;
typedef struct {
   GArray *boxes, *wires;
   rr_wire_label_rect_t viewport;
   double scale;
} rr_wire_label_frame_t;
static inline gboolean rr_wire_label_pref(guint which) {
   char *v = rrclient_database_setting_get(which ? "ui.patchbay.wire-endpoints" : "ui.patchbay.wire-values");
   gboolean enabled = !v || g_strcmp0(v,"false");
   g_free(v);
   return enabled;
}
static inline void rr_wire_label_frame_init(rr_wire_label_frame_t *f, double scale,
   double x, double y, double w, double h) {
   *f = (rr_wire_label_frame_t){.boxes=g_array_new(FALSE,FALSE,sizeof(rr_wire_label_rect_t)),
      .wires=g_array_new(FALSE,FALSE,sizeof(rr_wire_label_entry_t)),
      .scale=MAX(.01,scale),.viewport={x,y,x+w,y+h}};
}
static inline void rr_wire_label_frame_clear(rr_wire_label_frame_t *f) {
   g_array_unref(f->boxes); g_array_unref(f->wires);
}
static inline void rr_wire_label_obstacle(rr_wire_label_frame_t *f,double x,double y,double w,double h) {
   const double p = 4./f->scale;
   rr_wire_label_rect_t rect={x-p,y-p,x+w+p,y+h+p};
   g_array_append_val(f->boxes,rect);
}
static inline void rr_wire_label_nodes(rr_wire_label_frame_t *f,const rr_gtk_graph_node_t *nodes,guint n) {
   for (guint i=0;i<n;i++) {
      if (!nodes[i].hidden && !nodes[i].ports_only) {
         rr_wire_label_obstacle(f,nodes[i].x,nodes[i].y,RR_GTK_GRAPH_NODE_W,rr_gtk_graph_node_height(&nodes[i]));
      }
   }
}
static inline gboolean rr_wire_label_inside(rr_wire_label_rect_t r,double x,double y) {
   return x>=r.x0 && x<=r.x1 && y>=r.y0 && y<=r.y1;
}
static inline gboolean rr_wire_label_overlap(rr_wire_label_rect_t a,rr_wire_label_rect_t b) {
   return a.x0<b.x1 && a.x1>b.x0 && a.y0<b.y1 && a.y1>b.y0;
}
/* Clip a segment to a rectangle (Liang-Barsky). Also used for clearance
 * testing, including wires that cross a label between sampled points. */
static inline gboolean rr_wire_label_clip(rr_wire_label_rect_t r,double x,double y,
   double dx,double dy,double *lo,double *hi) {
   double p[]={-dx,dx,-dy,dy},q[]={x-r.x0,r.x1-x,y-r.y0,r.y1-y};
   *lo=0.; *hi=1.;
   for (guint i=0;i<4;i++) {
      if (fabs(p[i])<1e-9) {
         if (q[i]<0.) return FALSE;
      } else {
         double t=q[i]/p[i];
         if (p[i]<0.) *lo=MAX(*lo,t);
         else *hi=MIN(*hi,t);
         if (*lo>*hi) return FALSE;
      }
   }
   return TRUE;
}
static inline double rr_wire_label_sample(const cairo_path_t *path,rr_wire_label_rect_t clip,
   double target,double *x,double *y,double *nx,double *ny) {
   double length=0.,px=0.,py=0.;
   gboolean have=FALSE;
   for (int i=0;path && i<path->num_data;i+=path->data[i].header.length) {
      const cairo_path_data_t *d=&path->data[i];
      if (d->header.type==CAIRO_PATH_MOVE_TO) {
         px=d[1].point.x; py=d[1].point.y; have=TRUE;
      } else if (d->header.type==CAIRO_PATH_LINE_TO && have) {
         double dx=d[1].point.x-px,dy=d[1].point.y-py,lo,hi;
         double len=hypot(dx,dy);
         if (len>1e-6 && rr_wire_label_clip(clip,px,py,dx,dy,&lo,&hi)) {
            double span=len*(hi-lo);
            if (target>=0. && target<=length+span) {
               double t=lo+(target-length)/len;
               *x=px+dx*t; *y=py+dy*t; *nx=-dy/len; *ny=dx/len;
               return target;
            }
            length+=span;
         }
         px=d[1].point.x; py=d[1].point.y;
      }
   }
   return length;
}
/* Placement anchors are measured against the COMPLETE cable, never the
 * viewport-clipped portion. A pan changes visibility, not wire identity or
 * the position of a label along that wire. */
static inline rr_wire_label_rect_t rr_wire_label_path_bounds(const cairo_path_t *path) {
   rr_wire_label_rect_t bounds={G_MAXDOUBLE,G_MAXDOUBLE,-G_MAXDOUBLE,-G_MAXDOUBLE};
   for(int i=0;path && i<path->num_data;i+=path->data[i].header.length) {
      const cairo_path_data_t *d=&path->data[i];
      if(d->header.type!=CAIRO_PATH_MOVE_TO &&
         d->header.type!=CAIRO_PATH_LINE_TO)continue;
      const double x=d[1].point.x,y=d[1].point.y;
      bounds.x0=MIN(bounds.x0,x);
      bounds.y0=MIN(bounds.y0,y);
      bounds.x1=MAX(bounds.x1,x);
      bounds.y1=MAX(bounds.y1,y);
   }
   if(bounds.x0>bounds.x1)return (rr_wire_label_rect_t){0.,0.,0.,0.};
   /* The clipper accepts a zero-width or zero-height rectangle, but the
    * margin avoids edge-rounding changes on horizontal/vertical paths. */
   return (rr_wire_label_rect_t){bounds.x0-1.,bounds.y0-1.,
                                 bounds.x1+1.,bounds.y1+1.};
}
static inline gboolean rr_wire_label_endpoints(const cairo_path_t *p,double *ax,double *ay,double *zx,double *zy) {
   gboolean have=FALSE;
   for (int i=0;p && i<p->num_data;i+=p->data[i].header.length) {
      const cairo_path_data_t *d=&p->data[i];
      if (d->header.type!=CAIRO_PATH_MOVE_TO && d->header.type!=CAIRO_PATH_LINE_TO) continue;
      *zx=d[1].point.x; *zy=d[1].point.y;
      if (!have) { *ax=*zx; *ay=*zy; have=TRUE; }
   }
   return have;
}
static inline gboolean rr_wire_label_clear(const rr_wire_label_frame_t *f,rr_wire_label_rect_t box) {
   if (!rr_wire_label_inside(f->viewport,box.x0,box.y0) || !rr_wire_label_inside(f->viewport,box.x1,box.y1)) return FALSE;
   for (guint i=0;i<f->boxes->len;i++) {
      if (rr_wire_label_overlap(box,g_array_index(f->boxes,rr_wire_label_rect_t,i))) return FALSE;
   }
   for (guint i=0;i<f->wires->len;i++) {
      const cairo_path_t *p=g_array_index(f->wires,rr_wire_label_entry_t,i).path;
      /* A nonzero clipped length means some cable crosses this rectangle. */
      if (rr_wire_label_sample(p,box,-1.,NULL,NULL,NULL,NULL)>0.) return FALSE;
   }
   return TRUE;
}
/* Long A/Z endpoint labels wrap at their semantic A/Z boundary.
 * Calculate both lines before collision testing; cairo_show_text does not
 * interpret newlines. */
static inline gboolean rr_wire_label_place(cairo_t *cr,rr_wire_label_frame_t *f,
   const cairo_path_t *path,const char *text,double length,gboolean near_end,
   gboolean value_callout) {
   const char *break_at=strchr(text,'\n');
   char first[256];
   const char *lines[2]={text,NULL};
   guint count=1;
   if (break_at) {
      gsize n=MIN((gsize)(break_at-text),sizeof(first)-1);
      memcpy(first,text,n);
      first[n]=0;
      lines[0]=first;
      lines[1]=break_at+1;
      count=2;
   }
   cairo_text_extents_t ext[2];
   double widest=0.;
   for (guint i=0;i<count;i++) {
      cairo_text_extents(cr,lines[i],&ext[i]);
      widest=MAX(widest,ext[i].width);
   }
   /* Keep labels proportional to the graph when zoomed out. At normal
    * zoom preserve the existing generous callout spacing. */
   const double size_factor=CLAMP(sqrt(f->scale),.65,1.);
   const double pad=8.*size_factor/f->scale;
   const double line_height=24.*size_factor/f->scale;
   const double height=count*line_height+2.*pad;
   const double width=widest+2.*pad;
   if (width*f->scale>640. || length*f->scale<28.) return FALSE;
   /* One deterministic attachment point per wire. Trying new fractions
    * of the currently visible segment caused the labels to slide and jump
    * as the operator panned. Hide a crowded label rather than teleport it. */
   const rr_wire_label_rect_t full=rr_wire_label_path_bounds(path);
   {
      double x=0.,y=0.,nx=0.,ny=0.;
      rr_wire_label_sample(path,full,length*(near_end?.72:.50),&x,&y,&nx,&ny);
      /* Intersect the perpendicular ray with the actual label rectangle.
       * Summing projected half-extents made diagonal leaders much too long
       * (particularly on wide, two-line endpoint labels). */
      const double edge_distance=MIN(fabs(nx)>1e-6 ? width*.5/fabs(nx) : G_MAXDOUBLE,
                                     fabs(ny)>1e-6 ? height*.5/fabs(ny) : G_MAXDOUBLE);
      const double gap=edge_distance+12./f->scale;
      /* Prefer the same side every frame; use the opposite only when the
       * preferred location is obstructed. Never place text atop a cable. */
      for (int side=1;side>=-1;side-=2) {
         double cx=x+side*gap*nx,cy=y+side*gap*ny;
         rr_wire_label_rect_t box={cx-width*.5,cy-height*.5,cx+width*.5,cy+height*.5};
         if (!rr_wire_label_clear(f,box)) continue;
         /* The leader touches the near edge and terminates on the cable. */
         const double edge_x=cx-side*nx*edge_distance;
         const double edge_y=cy-side*ny*edge_distance;
         cairo_save(cr);
         cairo_set_line_width(cr,2.25/f->scale);
         cairo_set_line_cap(cr,CAIRO_LINE_CAP_ROUND);
         cairo_set_source_rgba(cr,.88,.92,.95,.82);
         cairo_move_to(cr,edge_x,edge_y);
         cairo_line_to(cr,x,y);
         cairo_stroke(cr);
         cairo_arc(cr,x,y,3.8/f->scale,0.,2.*G_PI);
         cairo_fill(cr);
         cairo_restore(cr);
         /* Live values get an amber equipment-style backing; endpoint
          * names retain the neutral dark panel for easy distinction. */
         if(value_callout)
            cairo_set_source_rgba(cr,.94,.51,.12,.94);
         else
            cairo_set_source_rgba(cr,.10,.12,.15,.88);
         cairo_rectangle(cr,box.x0,box.y0,width,height);
         cairo_fill(cr);
         if(value_callout)
            cairo_set_source_rgba(cr,.12,.09,.06,.98);
         else
            cairo_set_source_rgba(cr,.87,.91,.94,.96);
         for (guint row=0;row<count;row++) {
            double baseline=box.y0+pad+(row+.5)*line_height;
            cairo_move_to(cr,cx-ext[row].width*.5-ext[row].x_bearing,
                          baseline-ext[row].height*.5-ext[row].y_bearing);
            cairo_show_text(cr,lines[row]);
         }
         g_array_append_val(f->boxes,box);
         return TRUE;
      }
   }
   return FALSE;
}
/* Multiple legacy channel records can resolve to one physical cable.
 * Keep their topology intact, but annotate coincident paths only once.
 * Distinct L/R sockets or separate inactive lanes retain their labels. */
static inline gboolean rr_wire_label_same_path(const cairo_path_t *a,const cairo_path_t *b) {
   if (!a || !b || a->status!=CAIRO_STATUS_SUCCESS ||
       b->status!=CAIRO_STATUS_SUCCESS || a->num_data!=b->num_data) return FALSE;
   for (int i=0;i<a->num_data;) {
      const cairo_path_data_t *x=&a->data[i], *y=&b->data[i];
      if (x->header.type!=y->header.type || x->header.length!=y->header.length ||
          x->header.length<=0 || x->header.length>a->num_data-i) return FALSE;
      for (int k=1;k<x->header.length;k++)
         if (fabs(x[k].point.x-y[k].point.x)>.01 ||
             fabs(x[k].point.y-y[k].point.y)>.01) return FALSE;
      i+=x->header.length;
   }
   return TRUE;
}
static inline void rr_wire_labels_draw(cairo_t *cr,rr_wire_label_frame_t *f) {
   gboolean values=rr_wire_label_pref(0), endpoints=rr_wire_label_pref(1);
   if ((!values && !endpoints) || f->scale<.3) return;
   cairo_save(cr);
   cairo_select_font_face(cr,"Sans",CAIRO_FONT_SLANT_NORMAL,CAIRO_FONT_WEIGHT_NORMAL);
   cairo_set_font_size(cr,16.*CLAMP(sqrt(f->scale),.65,1.)/f->scale);
   guint placed=0, attempted=0;
   /* Values have priority over endpoint names. Cap work on dense graphs. */
   for (guint pass=0;pass<2 && placed<48;pass++) {
      attempted=0;
      if ((!pass && !values) || (pass && !endpoints)) continue;
      for (guint i=0;i<f->wires->len && placed<48 && attempted<96;i++) {
         rr_wire_label_entry_t e=g_array_index(f->wires,rr_wire_label_entry_t,i);
         if (!e.path || e.path->status!=CAIRO_STATUS_SUCCESS) continue;
         gboolean duplicate=FALSE;
         for (guint j=0;j<i;j++) {
            rr_wire_label_entry_t p=g_array_index(f->wires,rr_wire_label_entry_t,j);
            if ((pass ? (!g_strcmp0(e.source,p.source) && !g_strcmp0(e.target,p.target))
                      : !g_strcmp0(e.value,p.value)) &&
                rr_wire_label_same_path(e.path,p.path)) {
               duplicate=TRUE;
               break;
            }
         }
         if (duplicate) continue;
         char label[512], alternate[512] = "";
         gboolean has_alternate = FALSE;
         if (!pass) {
            if (!e.value || !*e.value) continue;
            g_strlcpy(label,e.value,sizeof(label));
         } else {
            if ((!e.source || !*e.source) && (!e.target || !*e.target)) continue;
            double ax,ay,zx,zy;
            if (!rr_wire_label_endpoints(e.path,&ax,&ay,&zx,&zy)) continue;
            /* The preference promises OFF-SCREEN endpoint names. When
             * both sockets are visible their faceplates already identify
             * them; a long floating A/Z plate adds no information and
             * obscures multiple neighboring wires and junctions. */
            if (rr_wire_label_inside(f->viewport,ax,ay) &&
                rr_wire_label_inside(f->viewport,zx,zy))
               continue;
            const char *a=e.source && *e.source ? e.source : "?";
            const char *z=e.target && *e.target ? e.target : "?";
            char inline_label[512], stacked_label[512];
            g_snprintf(inline_label,sizeof(inline_label),"A: %s / Z: %s",a,z);
            g_snprintf(stacked_label,sizeof(stacked_label),"A: %s\nZ: %s",a,z);
            cairo_text_extents_t ext;
            cairo_text_extents(cr,inline_label,&ext);
            /* Stack when the combined label is long, the visible cable is
             * mostly vertical, or the available viewport is narrow. If
             * that placement collides, try the other arrangement. */
            gboolean stack = ext.width*f->scale > 300. ||
               ext.width > (f->viewport.x1-f->viewport.x0)*.45 ||
               (fabs(zy-ay)>fabs(zx-ax)*1.3 && ext.width*f->scale>180.);
            g_strlcpy(label,stack?stacked_label:inline_label,sizeof(label));
            g_strlcpy(alternate,stack?inline_label:stacked_label,sizeof(alternate));
            has_alternate=TRUE;
         }
         double len=rr_wire_label_sample(e.path,rr_wire_label_path_bounds(e.path),
                                          -1.,NULL,NULL,NULL,NULL);
         if (len*f->scale<28.) continue;
         attempted++;
         if (rr_wire_label_place(cr,f,e.path,label,len,!pass,!pass) ||
             (has_alternate && rr_wire_label_place(cr,f,e.path,alternate,len,!pass,!pass))) {
            placed++;
         }
      }
   }
   cairo_restore(cr);
}
#endif
