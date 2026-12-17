#include "ext.h"
#include "ext_obex.h"
#include "ext_buffer.h"
#include "z_dsp.h"
#include "ext_critical.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>

/* symbols */
typedef struct { char *name; t_symbol sym; } symentry;
static t_symbol *syms[1024]; static int nsyms;
t_symbol *gensym(C74_CONST char *s){ for(int i=0;i<nsyms;i++) if(!strcmp(syms[i]->s_name,s)) return syms[i];
  t_symbol *y=calloc(1,sizeof(t_symbol)); y->s_name=strdup(s); syms[nsyms++]=y; return y; }

/* atoms */
long atom_gettype(C74_CONST t_atom *a){ return a->a_type; }
t_atom_float atom_getfloat(C74_CONST t_atom *a){ return a->a_type==A_FLOAT? a->a_w.w_float : a->a_type==A_LONG? (double)a->a_w.w_long:0; }
t_atom_long atom_getlong(C74_CONST t_atom *a){ return a->a_type==A_LONG? a->a_w.w_long : a->a_type==A_FLOAT? (long)a->a_w.w_float:0; }
t_symbol *atom_getsym(C74_CONST t_atom *a){ return a->a_type==A_SYM? a->a_w.w_sym : gensym(""); }
t_max_err atom_setfloat(t_atom *a, double f){ a->a_type=A_FLOAT; a->a_w.w_float=f; return 0; }
t_max_err atom_setlong(t_atom *a, t_atom_long l){ a->a_type=A_LONG; a->a_w.w_long=l; return 0; }
t_max_err atom_setsym(t_atom *a, t_symbol *s){ a->a_type=A_SYM; a->a_w.w_sym=(t_symbol*)s; return 0; }

/* fake buffers */
typedef struct fbuf { t_symbol *name; float *samples; long frames, nch; int locked; } fbuf;
static fbuf bufs[16]; static int nbufs;
fbuf *test_make_buffer(const char *name, long frames, long nch){ fbuf *b=&bufs[nbufs++]; b->name=gensym(name); b->frames=frames; b->nch=nch; b->samples=calloc(frames*nch,sizeof(float)); return b; }
void test_resize_buffer(fbuf *b, long frames){ free(b->samples); b->frames=frames; b->samples=calloc(frames*b->nch,sizeof(float)); }
static fbuf *findbuf(t_symbol *s){ for(int i=0;i<nbufs;i++) if(bufs[i].name==s && bufs[i].samples) return &bufs[i]; return NULL; }
typedef struct fref { int isref; t_symbol *name; } fref;
t_buffer_ref *buffer_ref_new(t_object *self, t_symbol *name){ fref *r=calloc(1,sizeof(fref)); r->isref=1; r->name=name; return (t_buffer_ref*)r; }
void buffer_ref_set(t_buffer_ref *x, t_symbol *name){ ((fref*)x)->name=name; }
t_atom_long buffer_ref_exists(t_buffer_ref *x){ return findbuf(((fref*)x)->name)!=NULL; }
t_buffer_obj *buffer_ref_getobject(t_buffer_ref *x){ return (t_buffer_obj*)findbuf(((fref*)x)->name); }
t_max_err buffer_ref_notify(t_buffer_ref *x, t_symbol *s, t_symbol *msg, void *sender, void *data){ return 0; }
float *buffer_locksamples(t_buffer_obj *b){ ((fbuf*)b)->locked++; return ((fbuf*)b)->samples; }
void buffer_unlocksamples(t_buffer_obj *b){ ((fbuf*)b)->locked--; }
t_atom_long buffer_getchannelcount(t_buffer_obj *b){ return ((fbuf*)b)->nch; }
t_atom_long buffer_getframecount(t_buffer_obj *b){ return ((fbuf*)b)->frames; }
double g_bufsr=48000; t_atom_float buffer_getsamplerate(t_buffer_obj *b){ return g_bufsr; }
t_symbol *buffer_getfilename(t_buffer_obj *b){ return gensym("file.aif"); }
t_max_err class_alias(t_class *c, t_symbol *s){ return 0; }
int test_locks_balanced(void){ for(int i=0;i<nbufs;i++) if(bufs[i].locked) return 0; return 1; }

/* classes / objects */
static long g_size;
t_class *class_new(C74_CONST char *name, C74_CONST method mnew, C74_CONST method mfree, long size, C74_CONST method mmenu, short type, ...){ g_size=size; return (t_class*)calloc(1,64); }
t_max_err class_addmethod(t_class *c, C74_CONST method m, C74_CONST char *name, ...){ return 0; }
void class_dspinit(t_class *c){}
t_max_err class_register(t_symbol *s, t_class *c){ return 0; }
void *object_alloc(t_class *c){ return calloc(1,g_size); }
t_max_err object_free(void *x){ if(!x) return 0; if(((fref*)x)->isref==1 && g_size && 0){} 
  extern void bufGranul_free(void*); /* refs are fref; objects are big */
  if(((fref*)x)->isref==1){ free(x); return 0; } bufGranul_free(x); free(x); return 0; }
void *object_method_imp(void *x, void *sym, void *p1, void *p2, void *p3, void *p4, void *p5, void *p6, void *p7, void *p8){ return 0; }
long g_inlet; long proxy_getinlet(t_object *x){ return g_inlet; }
static int nouts; void *outlet_new(void *x, C74_CONST char *s){ return (void*)(long)(++nouts); }
int g_listcount; void *outlet_list(void *o, t_symbol *s, short ac, t_atom *av){ g_listcount++; return 0; }
void *qelem_new(void *obj, method fn){ return calloc(1,8); } void qelem_set(void *q){} void qelem_free(void *q){ free(q); }
void z_dsp_setup(t_pxobject *x, long n){} void z_dsp_free(t_pxobject *x){}
float sys_getsr(void){ return 48000; }
void critical_enter(t_critical x){} void critical_exit(t_critical x){}
t_ptr sysmem_newptrclear(t_ptr_size s){ return calloc(1,s); } void sysmem_freeptr(void *p){ free(p); }
void post(C74_CONST char *fmt, ...){ va_list a; va_start(a,fmt); vprintf(fmt,a); va_end(a); printf("\n"); }
void error(C74_CONST char *fmt, ...){ va_list a; va_start(a,fmt); printf("ERR "); vprintf(fmt,a); va_end(a); printf("\n"); }
void object_post(t_object *x, C74_CONST char *fmt, ...){ va_list a; va_start(a,fmt); vprintf(fmt,a); va_end(a); printf("\n"); }
void object_error(t_object *x, C74_CONST char *fmt, ...){ va_list a; va_start(a,fmt); printf("ERR "); vprintf(fmt,a); va_end(a); printf("\n"); }
void object_warn(t_object *x, C74_CONST char *fmt, ...){ va_list a; va_start(a,fmt); printf("WARN "); vprintf(fmt,a); va_end(a); printf("\n"); }
int snprintf_zero(char *b, size_t n, const char *fmt, ...){ va_list a; va_start(a,fmt); int r=vsnprintf(b,n,fmt,a); va_end(a); return r; }
