/* SPDX-License-Identifier: GPL-2.0-only */
/* Optional OpenGL 3.2 renderer for AF/RF perspective waterfalls.
 * GTK owns the GL context; this code never touches audio/FFT workers. */
#ifndef RR_GTK_WATERFALL_GPU_H
#define RR_GTK_WATERFALL_GPU_H
#ifdef RR_WATERFALL_GPU_GL
#include <epoxy/gl.h>
#include <stddef.h>
#include <string.h>
typedef struct {
   GLfloat x,y,r,g,b,a;
} rr_wf_gl_vertex_t;
typedef struct {
   GLuint program,vertex_shader,fragment_shader,vao,vbo;
   gboolean ready,failed;
   guint64 frames,init_attempts;
   char renderer[128];
} rr_wf_gl_state_t;
typedef double (*rr_wf_gl_sample_t)(const void *,unsigned,unsigned,unsigned);
typedef gboolean (*rr_wf_gl_boundary_t)(const void *,unsigned);
typedef struct {
   const void *source;
   rr_wf_gl_sample_t sample;
   rr_wf_gl_boundary_t boundary;
   unsigned rows,row_step,columns,palette,angle,peak_height;
   double plot_height,row_pitch_px;
   gboolean horizontal,reverse_time;
} rr_wf_gl_scene_t;
static void rr_wf_gl_state_free(gpointer data) { g_free(data); }
static GLuint rr_wf_gl_shader(GLenum type,const char *source) {
   GLuint shader=glCreateShader(type);
   glShaderSource(shader,1,&source,NULL);
   glCompileShader(shader);
   GLint ok=GL_FALSE;
   glGetShaderiv(shader,GL_COMPILE_STATUS,&ok);
   if(!ok) {
      char log[512]={0};
      glGetShaderInfoLog(shader,sizeof(log),NULL,log);
      g_warning("waterfall OpenGL shader: %s",log);
      glDeleteShader(shader);
      return 0;
   }
   return shader;
}
static gboolean rr_wf_gl_init(GtkGLArea *area,rr_wf_gl_state_t *state) {
   if(state->failed)return FALSE;
   if(state->ready)return TRUE;
   state->init_attempts++;
   const char *renderer=(const char *)glGetString(GL_RENDERER);
   g_strlcpy(state->renderer,renderer?renderer:"unavailable",sizeof(state->renderer));
   if(!renderer || strstr(renderer,"llvmpipe") ||
      strstr(renderer,"softpipe") || strstr(renderer,"Software Rasterizer") ||
      strstr(renderer,"swrast")) {
      state->failed=TRUE;
      Log(LOG_WARN,"gtk.waterfall",
          "Waterfalls: CPU/Cairo fallback (OpenGL renderer %s is not accelerated)",
          renderer?renderer:"unknown");
      return FALSE;
   }
   const char *vert=
      "#version 150\n"
      "in vec2 a_position; in vec4 a_color; out vec4 v_color;\n"
      "void main(){gl_Position=vec4(a_position,0.,1.);v_color=a_color;}\n";
   const char *frag=
      "#version 150\n"
      "in vec4 v_color; out vec4 fragment;\n"
      "void main(){fragment=v_color;}\n";
   state->vertex_shader=rr_wf_gl_shader(GL_VERTEX_SHADER,vert);
   state->fragment_shader=rr_wf_gl_shader(GL_FRAGMENT_SHADER,frag);
   if(!state->vertex_shader || !state->fragment_shader)goto failure;
   state->program=glCreateProgram();
   glAttachShader(state->program,state->vertex_shader);
   glAttachShader(state->program,state->fragment_shader);
   glBindAttribLocation(state->program,0,"a_position");
   glBindAttribLocation(state->program,1,"a_color");
   glLinkProgram(state->program);
   GLint linked=GL_FALSE;
   glGetProgramiv(state->program,GL_LINK_STATUS,&linked);
   if(!linked)goto failure;
   glGenVertexArrays(1,&state->vao);
   glGenBuffers(1,&state->vbo);
   if(!state->vao || !state->vbo)goto failure;
   state->ready=TRUE;
   Log(LOG_INFO,"gtk.waterfall",
       "Waterfalls: GPU/OpenGL 3.2 active (%s)",renderer);
   return TRUE;
failure:
   state->failed=TRUE;
   Log(LOG_WARN,"gtk.waterfall",
       "Waterfalls: CPU/Cairo fallback (OpenGL shader or buffer initialization failed)");
   return FALSE;
}
static void rr_wf_gl_release(GtkWidget *widget,gpointer unused) {
   (void)unused;
   GtkGLArea *area=GTK_GL_AREA(widget);
   rr_wf_gl_state_t *s=g_object_get_data(G_OBJECT(area),"rr-wf-gl-state");
   if(!s || !s->ready)return;
   gtk_gl_area_make_current(area);
   if(gtk_gl_area_get_error(area))return;
   glDeleteBuffers(1,&s->vbo);
   glDeleteVertexArrays(1,&s->vao);
   glDeleteProgram(s->program);
   glDeleteShader(s->vertex_shader);
   glDeleteShader(s->fragment_shader);
   s->vbo=s->vao=s->program=s->vertex_shader=s->fragment_shader=0;
   s->ready=FALSE;
}
static rr_wf_gl_vertex_t rr_wf_gl_vertex(double x,double y,
      double r,double g,double b,double a,double w,double h) {
   return (rr_wf_gl_vertex_t){
      .x=(GLfloat)(2.*x/w-1.),.y=(GLfloat)(1.-2.*y/h),
      .r=(GLfloat)r,.g=(GLfloat)g,.b=(GLfloat)b,.a=(GLfloat)a
   };
}
/* 3D is modeled in frequency/time coordinates. Reflect history inside
 * the plot, then map logical axes onto physical OpenGL pixel positions;
 * Cairo retains ownership of the upright frequency/hover overlays. */
static rr_wf_gl_vertex_t rr_wf_gl_scene_vertex(const rr_wf_gl_scene_t *scene,
        double x,double y,double r,double g,double b,double a,double w,double h) {
   if(scene->reverse_time)y=scene->plot_height-y;
   if(scene->horizontal) {
      const double logical_width=h;
      const double physical_x=w-y;
      const double physical_y=logical_width-x;
      return rr_wf_gl_vertex(physical_x,physical_y,r,g,b,a,w,h);
   }
   return rr_wf_gl_vertex(x,y,r,g,b,a,w,h);
}
/* Apply signal height after orienting the time/frequency plane. */
static rr_wf_gl_vertex_t rr_wf_gl_peak_vertex(const rr_wf_gl_scene_t *scene,
      double x,double base,double peak,double amplitude,
      double r,double g,double b,double a,double w,double h) {
   if(scene->horizontal) {
      const double time=scene->reverse_time?base:scene->plot_height-base;
      return rr_wf_gl_vertex(time,h-x-peak,r,g,b,a,w,h);
   }
   const double y=scene->reverse_time ? amplitude+scene->plot_height-base-peak : base-peak;
   return rr_wf_gl_vertex(x,y,r,g,b,a,w,h);
}
static void rr_wf_gl_upload(rr_wf_gl_state_t *s,
                            const rr_wf_gl_vertex_t *v,unsigned count,
                            GLenum primitive) {
   glBufferData(GL_ARRAY_BUFFER,(GLsizeiptr)count*sizeof(*v),v,GL_STREAM_DRAW);
   glDrawArrays(primitive,0,(GLsizei)count);
}
/* The surface is GPU-rasterized. CPU work only samples the existing FFT
 * rows at <=256 frequency columns; Cairo still draws axis and controls. */
static gboolean rr_wf_gl_draw(GtkGLArea *area,const rr_wf_gl_scene_t *scene,
                              guint32 (*color)(double,unsigned)) {
   rr_wf_gl_state_t *state=g_object_get_data(G_OBJECT(area),"rr-wf-gl-state");
   if(!state || !rr_wf_gl_init(area,state))return FALSE;
   const double w=gtk_widget_get_allocated_width(GTK_WIDGET(area));
   const double h=gtk_widget_get_allocated_height(GTK_WIDGET(area));
   const unsigned columns=MIN(256,MAX(8,scene->columns));
   const double lean[]={.055,.12,.20};
   const double slopes[]={.40,.57,.70};
   const double peaks[]={.23,.36,.49};
   const double logical_w=scene->horizontal?h:w;
   const double side=MAX(5.,logical_w*.012);
   const double skew=logical_w*lean[MIN(scene->angle,2)];
   const double retreat=scene->plot_height*slopes[MIN(scene->angle,2)];
   const double span_width=MAX(1.,logical_w-skew-side*2.);
   const double floor_y=scene->plot_height-5.;
   const double amplitude=scene->plot_height*peaks[MIN(scene->peak_height,2)];
   if(w<8. || h<8.)return TRUE;
   const int scale=gtk_widget_get_scale_factor(GTK_WIDGET(area));
   glViewport(0,0,(GLsizei)(w*scale),(GLsizei)(h*scale));
   glDisable(GL_DEPTH_TEST);
   glDisable(GL_CULL_FACE);
   glEnable(GL_BLEND);
   glBlendFunc(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA);
   glClearColor(.05f,.085f,.13f,1.f);
   glClear(GL_COLOR_BUFFER_BIT);
   glUseProgram(state->program);
   glBindVertexArray(state->vao);
   glBindBuffer(GL_ARRAY_BUFFER,state->vbo);
   glEnableVertexAttribArray(0);
   glEnableVertexAttribArray(1);
   glVertexAttribPointer(0,2,GL_FLOAT,GL_FALSE,sizeof(rr_wf_gl_vertex_t),
                         (void *)offsetof(rr_wf_gl_vertex_t,x));
   glVertexAttribPointer(1,4,GL_FLOAT,GL_FALSE,sizeof(rr_wf_gl_vertex_t),
                         (void *)offsetof(rr_wf_gl_vertex_t,r));
   rr_wf_gl_vertex_t vertices[2*257],ridge[257],grid[36];
   unsigned grid_count=0;
   for(unsigned i=0;i<=6;i++) {
      const double d=i/6.,x=side+d*skew,y=floor_y-d*retreat;
      grid[grid_count++]=rr_wf_gl_scene_vertex(scene,x,y,.42,.62,.75,.20,w,h);
      grid[grid_count++]=rr_wf_gl_scene_vertex(scene,x+span_width,y,.42,.62,.75,.20,w,h);
   }
   for(unsigned i=0;i<=8;i++) {
      const double x=side+span_width*i/8.;
      grid[grid_count++]=rr_wf_gl_scene_vertex(scene,x,floor_y,.42,.62,.75,.20,w,h);
      grid[grid_count++]=rr_wf_gl_scene_vertex(scene,x+skew,floor_y-retreat,.42,.62,.75,.20,w,h);
   }
   rr_wf_gl_upload(state,grid,grid_count,GL_LINES);
   for(int row=(int)scene->rows-1;row>=0;row--) {
      const unsigned age=(unsigned)row*MAX(1u,scene->row_step);
      /* One history sample has a fixed projected pitch; do not expand
       * a handful of old frames to occupy an enlarged fullscreen view. */
      const double d=MIN(1.,age*scene->row_pitch_px/MAX(1.,retreat));
      const double x0=side+d*skew,base=floor_y-d*retreat;
      const double amplitude_now=amplitude*(1.-d*.38);
      /* Compute once per frequency column. Adjacent segments share these
       * samples, so there is no need to resample the same FFT bins twice. */
      double levels[257];
      for(unsigned i=0;i<=columns;i++)
         levels[i]=CLAMP(scene->sample(scene->source,age,i,columns),0.,1.);
      for(unsigned i=0;i<=columns;i++) {
         const double v=levels[i];
         const double after=i<columns?levels[i+1]:v;
         const guint32 pixel=color(MAX(v,after),scene->palette);
         const double light=CLAMP(.78-(after-v)*.72,.52,1.12);
         const double r=CLAMP(((pixel>>16)&255)/255.*light,0.,1.);
         const double g=CLAMP(((pixel>>8)&255)/255.*light,0.,1.);
         const double b=CLAMP((pixel&255)/255.*light,0.,1.);
         const double x=x0+span_width*i/columns;
         vertices[2*i]=rr_wf_gl_scene_vertex(scene,x,base,r,g,b,.27+.48*(1.-d),w,h);
         vertices[2*i+1]=rr_wf_gl_peak_vertex(scene,x,base,v*amplitude_now,amplitude,
                                        r,g,b,.27+.48*(1.-d),w,h);
         ridge[i]=rr_wf_gl_peak_vertex(scene,x,base,v*amplitude_now,amplitude,
              age==0?.95:.76,age==0?.98:.92,1.,age==0?1.:.24+.58*(1.-d),w,h);
      }
      rr_wf_gl_upload(state,vertices,2*(columns+1),GL_TRIANGLE_STRIP);
      if(age==0)glLineWidth(2.f);
      else glLineWidth(1.f);
      rr_wf_gl_upload(state,ridge,columns+1,GL_LINE_STRIP);
      if(scene->boundary && scene->boundary(scene->source,(unsigned)age)) {
         rr_wf_gl_vertex_t marker[2]={
            rr_wf_gl_scene_vertex(scene,x0,base+1.,1.,.7,.25,.9,w,h),
            rr_wf_gl_scene_vertex(scene,x0+span_width,base+1.,1.,.7,.25,.9,w,h)
         };
         rr_wf_gl_upload(state,marker,2,GL_LINES);
      }
   }
   glBindVertexArray(0);
   glUseProgram(0);
   state->frames++;
   return TRUE;
}
#endif
#endif
