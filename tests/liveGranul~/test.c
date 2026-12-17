/* liveGranul~ stub test: run the external's code without Max, under ASan/UBSan. */
#include "../../source/liveGranul~/liveGranul~.c"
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
#define NIN 8
static double inb[NIN][VS], outb[16][VS];
static double *ins[NIN], *outs[16];
static long tclock; /* absolute sample time */
static int ramp_input = 1;

static void run(t_liveGranul *x, int nouts, int vectors, double *peak, double *energy){
  static double alias[NIN][VS];
  for(int v=0; v<vectors; v++){
    if(ramp_input) for(int j=0;j<VS;j++) inb[0][j]=((tclock+j)%40000)*1e-5;
    for(int i=0;i<NIN;i++) ins[i]=inb[i];
    for(int i=0;i<16;i++) outs[i]=outb[i];
    /* Max may give an object the same memory for inputs and outputs unless it sets Z_NO_INPLACE */
    if(!(x->x_obj.z_misc & Z_NO_INPLACE)){ for(int i=0;i<NIN && i<nouts;i++){ memcpy(alias[i],inb[i],sizeof alias[i]); ins[i]=alias[i]; outs[i]=alias[i]; } }
    double save[NIN][VS]; memcpy(save,inb,sizeof save);
    liveGranul_perform64(x,NULL,ins,NIN,outs,nouts,VS,0,NULL);
    assert(!memcmp(save,inb,sizeof save)); /* inputs must not be written */
    for(int k=0;k<nouts;k++) for(int j=0;j<VS;j++){ double a=fabs(outs[k][j]); if(a>*peak)*peak=a; *energy+=a*a; assert(isfinite(outs[k][j])); }
    tclock+=VS;
  }
}
static int active(t_liveGranul *x){ int n=0; for(int i=0;i<NVOICES;i++) n+=x->x_voiceOn[i]; return n; }

int main(void){ setvbuf(stdout,NULL,_IONBF,0);
  ext_main(NULL);
  fbuf *env=test_make_buffer("env",512,1);
  for(int i=0;i<512;i++) env->samples[i]=1.0f;   /* flat envelope for the delay test */
  fbuf *env2=test_make_buffer("env2",1000,2);
  for(int i=0;i<1000;i++){ env2->samples[2*i]=1.0f; env2->samples[2*i+1]=-100.f; }

  /* liveGranul~ env 2 1000. */
  t_atom av[3]; atom_setsym(av,gensym("env")); atom_setlong(av+1,2); atom_setfloat(av+2,1000.);
  t_liveGranul *x=liveGranul_new(NULL,3,av); assert(x);
  assert(x->x_buf_frames==48000 && x->x_nouts==2 && (x->x_obj.z_misc & Z_NO_INPLACE));
  short count[NIN+2]={0};
  liveGranul_dsp64(x,NULL,count,48000,VS,0);
  double pk=0,en=0;
  run(x,2,200,&pk,&en); assert(en==0);  /* record 200 vectors, no grain */

  /* 1. bang, delay 10 ms, length 20 ms: output = gain * input delayed by 480 samples */
  g_inlet=2; liveGranul_float(x,10.); g_inlet=5; liveGranul_float(x,20.);
  liveGranul_bang(x);
  long t0=tclock; run(x,2,1,&pk,&en); assert(active(x)==1);
  double g=spat2(0.+0.5,1.); double maxerr=0;
  for(int j=0;j<VS;j++){ double want=g*(((t0+j-480)%40000)*1e-5); double e=fabs(outb[0][j]-want); if(e>maxerr)maxerr=e; }
  printf("delay test: max error %.2e (gain %.3f)\n",maxerr,g); assert(maxerr<1e-6);
  run(x,2,20,&pk,&en); assert(active(x)==0 && test_locks_balanced());

  /* hanning envelope from here */
  for(int i=0;i<512;i++) env->samples[i]=0.5-0.5*cos(2*M_PI*i/511);

  /* 2. grain messages: negative offset, out-of-range env buffer, reversed length, transpos 2 */
  t_atom gm[8]; double gv[8]={-5,50,2,0.5,-20,0.25,1,99};
  for(int i=0;i<8;i++) atom_setfloat(gm+i,gv[i]);
  liveGranul_grain(x,NULL,8,gm);
  double gv2[8]={30,100,0.5,1,40,0.7,0.5,0}; for(int i=0;i<8;i++) atom_setfloat(gm+i,gv2[i]);
  liveGranul_grain(x,NULL,8,gm);
  assert(active(x)==0);           /* created by the next vector */
  pk=en=0; run(x,2,1,&pk,&en); assert(active(x)==2);
  run(x,2,60,&pk,&en);
  printf("grain messages: peak %.3f active %d\n",pk,active(x)); assert(pk>0 && active(x)==0);
  for(int i=0;i<300;i++) liveGranul_grain(x,NULL,8,gm); /* queue overflow is dropped */
  run(x,2,60,&pk,&en);

  /* 3. stereo envelope buffer in slot 1: only channel 1 is read */
  t_atom s[2]; atom_setlong(s,1); atom_setsym(s+1,gensym("env2"));
  liveGranul_setenv(x,NULL,2,s); liveGranul_envbuffer(x,1);
  g_inlet=2; liveGranul_float(x,10.);
  pk=en=0; liveGranul_bang(x); run(x,2,30,&pk,&en);
  printf("stereo env buffer: peak %.3f (input <= 0.4)\n",pk); assert(pk<=0.41 && pk>0);
  liveGranul_envbuffer(x,0);

  /* 4. signal triggers with every signal inlet connected, both constraint modes, freeze */
  short c2[NIN+2]={1,1,1,1,1,1,1,1,0,0}; liveGranul_dsp64(x,NULL,c2,48000,VS,0);
  liveGranul_nvoices(x,200);
  double trs[]={1,3,-2,0.5,0,-0.1};
  for(int cm=0;cm<2;cm++) for(int fr=0;fr<2;fr++) for(int t=0;t<6;t++){
    liveGranul_constr(x,cm); liveGranul_freeze(x,fr);
    for(int j=0;j<VS;j++){ inb[1][j]=(j%8<4)?1:-1; inb[2][j]=(j%3)*7.0; inb[3][j]=trs[t]; inb[4][j]=0.5;
      inb[5][j]=(j%16<8)? 5 : -5; inb[6][j]=j/64.0; inb[7][j]=0.5; }
    pk=en=0; run(x,2,20,&pk,&en);
    assert(active(x)<=200 && pk<10);
  }
  liveGranul_freeze(x,1); liveGranul_freeze(x,1); assert(x->x_freeze==1);
  liveGranul_freeze(x,0); assert(x->x_freeze==0);
  printf("signal triggers: active %d\n",active(x));
  /* 5. no interpolation */
  liveGranul_sinterp(x,0); run(x,2,20,&pk,&en); liveGranul_sinterp(x,1);
  /* 6. NaN / huge parameters */
  for(int j=0;j<VS;j++){ inb[2][j]=NAN; inb[3][j]=1e300; inb[5][j]=-1e300; }
  run(x,2,5,&pk,&en);
  for(int j=0;j<VS;j++){ inb[2][j]=1e300; inb[3][j]=1; inb[5][j]=1e-9; }
  run(x,2,5,&pk,&en);
  /* 7. shrink envelope buffer while grains play */
  for(int j=0;j<VS;j++){ inb[2][j]=5; inb[3][j]=1; inb[5][j]=50; }
  run(x,2,5,&pk,&en);
  test_resize_buffer(env,10); for(int i=0;i<10;i++) env->samples[i]=1;
  run(x,2,50,&pk,&en);
  /* 8. remove buffer 0: silence, recording goes on */
  free(env->samples); env->samples=NULL; env->frames=0;
  long rp=x->x_buf_recpt; pk=en=0; liveGranul_bang(x); run(x,2,5,&pk,&en);
  printf("no buffer: energy %.3f\n",en); assert(en==0 && x->x_buf_recpt!=rp);
  assert(test_locks_balanced());
  liveGranul_clear(x); assert(active(x)==0);

  /* messages */
  g_inlet=5; liveGranul_float(x,-50); assert(x->x_env_dir==-1 && x->x_length==50);
  g_inlet=3; liveGranul_int(x,2); assert(x->x_transpos==2);
  liveGranul_poll(x,1); liveGranul_tellme(x);
  char str[256]; for(int a=0;a<10;a++){ liveGranul_assist(x,NULL,1,a,str); liveGranul_assist(x,NULL,2,a,str); }
  t_atom one; atom_setsym(&one,gensym("nobuf")); liveGranul_setenv(x,NULL,1,&one);
  object_free(x);

  /* panner equivalence with the original code, 2..16 outputs */
  double a[16],b[16]; int bad=0;
  for(int n=2;n<=16;n++) for(double t=-1;t<2;t+=0.037) for(double d=0;d<=1;d+=0.25){
    panner(a,n,t,d); panner_o(b,n,t,d);
    for(int k=0;k<n;k++) if(fabs(a[k]-b[k])>1e-6) bad++;
  }
  printf("panner mismatches: %d\n",bad); assert(!bad);

  /* 1, 3, 8, 16 outputs, no arguments, too many outputs */
  int ns[]={1,3,8,16};
  env->samples=calloc(512,4); env->frames=512; for(int i=0;i<512;i++) env->samples[i]=1;
  for(int q=0;q<4;q++){
    atom_setlong(av+1,ns[q]); t_liveGranul *y=liveGranul_new(NULL,2,av); short c0[NIN+16]={0}; liveGranul_dsp64(y,NULL,c0,48000,VS,0);
    memset(inb,0,sizeof inb); run(y,ns[q],50,&pk,&en);
    g_inlet=2; liveGranul_float(y,5.);
    pk=en=0; liveGranul_bang(y); run(y,ns[q],10,&pk,&en); printf("%d outs: peak %.3f\n",ns[q],pk); assert(pk>0); object_free(y); }
  t_liveGranul *z=liveGranul_new(NULL,0,NULL); assert(z && z->x_nouts==2); object_free(z);
  atom_setlong(av+1,40); z=liveGranul_new(NULL,2,av); assert(z->x_nouts==16); object_free(z);
  printf("ALL OK\n");
  return 0;
}
