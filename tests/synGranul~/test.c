#include "../../source/synGranul~/synGranul~.c"
#include <assert.h>
#include <stdio.h>
#include "orig.inc"
typedef struct fbuf fbuf;
fbuf *test_make_buffer(const char *name, long frames, long nch);
void test_resize_buffer(fbuf *b, long frames);
int test_locks_balanced(void);
extern long g_inlet; extern int g_listcount;
struct fbuf { t_symbol *name; float *samples; long frames, nch; int locked; };

#define VS 64
static double inb[7][VS], outb[16][VS];
static double *ins[7], *outs[16];
static void run(t_synGranul *x, int nouts, int vectors, double *peak, double *energy){
  /* Max may give an object the same memory for inputs and outputs unless it sets Z_NO_INPLACE */
  static double alias[7][VS];
  for(int v=0; v<vectors; v++){
    if(!(x->x_obj.z_misc & Z_NO_INPLACE)){ for(int i=0;i<7 && i<nouts;i++){ memcpy(alias[i],inb[i],sizeof alias[i]); ins[i]=alias[i]; outs[i]=alias[i]; } }
    synGranul_perform64(x,NULL,ins,7,outs,nouts,VS,0,NULL);
    for(int k=0;k<nouts;k++) for(int j=0;j<VS;j++){ double a=fabs(outs[k][j]); if(a>*peak)*peak=a; *energy+=a*a; assert(isfinite(outs[k][j])); }
  }
}
static int active(t_synGranul *x){ int n=0; for(int i=0;i<NVOICES;i++) n+=x->x_voiceOn[i]; return n; }

int main(void){
  for(int i=0;i<7;i++) ins[i]=inb[i]; for(int i=0;i<16;i++) outs[i]=outb[i];
  ext_main(NULL);
  fbuf *env=test_make_buffer("env",512,1);
  for(int i=0;i<512;i++) env->samples[i]=0.5-0.5*cos(TWOPI*i/511);
  fbuf *env2=test_make_buffer("env2",1000,2);
  for(int i=0;i<1000;i++){ env2->samples[2*i]=1.0f; env2->samples[2*i+1]=-100.f; }

  t_atom av[2]; atom_setsym(av,gensym("env")); atom_setlong(av+1,2);
  t_synGranul *x=synGranul_new(NULL,2,av); assert(x);
  short count[7]={0};
  synGranul_dsp64(x,NULL,count,48000,VS,0);

  /* 1. bang -> one grain of 100 ms = 4800 samples, 75 vectors */
  double pk=0,en=0;
  synGranul_bang(x); run(x,2,1,&pk,&en); assert(active(x)==1);
  run(x,2,80,&pk,&en);
  printf("bang grain: peak %.3f energy %.1f active after %d\n",pk,en,active(x));
  assert(pk>0.3 && pk<=1.0001 && active(x)==0 && test_locks_balanced());

  /* 2. grain message, reversed, out-of-range env buffer, delay */
  t_atom g[8]; double gv[8]={10,220,0,0.5,-20,0.25,1,99};
  for(int i=0;i<8;i++) atom_setfloat(g+i,gv[i]);
  synGranul_grain(x,NULL,8,g); assert(active(x)==1);
  pk=en=0; run(x,2,30,&pk,&en);
  printf("reverse grain env 99: peak %.3f active %d\n",pk,active(x)); assert(pk>0.1 && active(x)==0);

  /* 3. stereo env buffer in slot 1, reads channel 1 only */
  t_atom s[2]; atom_setlong(s,1); atom_setsym(s+1,gensym("env2"));
  synGranul_setenv(x,NULL,2,s); synGranul_envbuffer(x,1);
  pk=en=0; synGranul_bang(x); run(x,2,80,&pk,&en);
  printf("stereo env buffer: peak %.3f (must be <=1, channel 2 holds -100)\n",pk); assert(pk<=1.0001 && pk>0.5);

  /* 4. signal triggering: square wave, freq signal connected, many grains */
  synGranul_envbuffer(x,0);
  short count2[7]={1,1,0,0,1,0,0}; synGranul_dsp64(x,NULL,count2,48000,VS,0);
  for(int j=0;j<VS;j++){ inb[0][j]= (j%8<4)?1:-1; inb[1][j]=1000; inb[4][j]= (j%16<8)? 5 : -5; }
  synGranul_nvoices(x,200);
  pk=en=0; run(x,2,50,&pk,&en);
  printf("signal trigger: active %d peak %.2f\n",active(x),pk); assert(active(x)>0 && active(x)<=200);
  /* 5. shrink buffer while grains play */
  test_resize_buffer(env,10); for(int i=0;i<10;i++) env->samples[i]=1;
  run(x,2,50,&pk,&en);
  /* 6. remove buffer 0 */
  free(env->samples); env->samples=NULL; env->frames=0;
  memset(outb,1,sizeof outb); pk=en=0; run(x,2,5,&pk,&en); printf("no buffer: energy %.3f\n",en); assert(en==0);
  assert(test_locks_balanced());
  synGranul_clear(x); assert(active(x)==0);

  /* float inlets, int inlet, poll */
  g_inlet=4; synGranul_float(x,-50); assert(x->x_env_dir==-1 && x->x_length==50);
  g_inlet=1; synGranul_int(x,300); assert(x->x_freq==300);
  synGranul_poll(x,1); synGranul_tellme(x);
  object_free(x);

  /* panner equivalence with the original 2012 code, 2..16 outputs */
  double a[16],b[16]; int bad=0;
  for(int n=2;n<=16;n++) for(double t=-1;t<2;t+=0.037) for(double d=0;d<=1;d+=0.25){
    panner(a,n,t,d); panner_o(b,n,t,d);
    for(int k=0;k<n;k++) if(fabs(a[k]-b[k])>1e-6) bad++;
  }
  printf("panner mismatches: %d\n",bad); assert(!bad);

  /* 1, 3, 8, 16 outputs instances */
  int ns[]={1,3,8,16};
  for(int q=0;q<4;q++){ env->samples=calloc(512,4); env->frames=512; for(int i=0;i<512;i++) env->samples[i]=1;
    atom_setlong(av+1,ns[q]); t_synGranul *y=synGranul_new(NULL,2,av); short c0[7]={0}; synGranul_dsp64(y,NULL,c0,48000,VS,0);
    for(int j=0;j<VS;j++) inb[0][j]=0;
    pk=en=0; synGranul_bang(y); run(y,ns[q],10,&pk,&en); printf("%d outs: peak %.3f\n",ns[q],pk); assert(pk>0); object_free(y); free(env->samples); env->samples=NULL; }
  atom_setlong(av+1,40); t_synGranul *z=synGranul_new(NULL,2,av); assert(z->x_nouts==16); object_free(z);
  printf("ALL OK\n");
  return 0;
}
