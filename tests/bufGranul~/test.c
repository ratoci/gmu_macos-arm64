/* bufGranul~ stub test: run the external's code without Max, under ASan/UBSan. */
#include "../../source/bufGranul~/bufGranul~.c"
#include <assert.h>
#include <stdio.h>
#include "orig.inc"
typedef struct fbuf fbuf;
fbuf *test_make_buffer(const char *name, long frames, long nch);
void test_resize_buffer(fbuf *b, long frames);
int test_locks_balanced(void);
extern long g_inlet; extern int g_listcount; extern double g_bufsr;
struct fbuf { t_symbol *name; float *samples; long frames, nch; int locked; };

#define VS 64
#define NIN 8
static double inb[NIN][VS], outb[16][VS];
static double *ins[NIN], *outs[16];

static void run(t_bufGranul *x, int nouts, int vectors, double *peak, double *energy){
  static double alias[NIN][VS];
  for(int v=0; v<vectors; v++){
    for(int i=0;i<NIN;i++) ins[i]=inb[i];
    for(int i=0;i<16;i++) outs[i]=outb[i];
    if(!(x->x_obj.z_misc & Z_NO_INPLACE)){ for(int i=0;i<NIN && i<nouts;i++){ memcpy(alias[i],inb[i],sizeof alias[i]); ins[i]=alias[i]; outs[i]=alias[i]; } }
    double save[NIN][VS]; memcpy(save,inb,sizeof save);
    bufGranul_perform64(x,NULL,ins,NIN,outs,nouts,VS,0,NULL);
    assert(!memcmp(save,inb,sizeof save)); /* inputs must not be written */
    for(int k=0;k<nouts;k++) for(int j=0;j<VS;j++){ double a=fabs(outs[k][j]); if(a>*peak)*peak=a; *energy+=a*a; assert(isfinite(outs[k][j])); }
  }
}
static int active(t_bufGranul *x){ int n=0; for(int i=0;i<NVOICES;i++) n+=x->x_voiceOn[i]!=0; return n; }
static void msg_grain(t_bufGranul *x, double d, double b, double tr, double amp, double len, double pan, double dist, double buf, double env){
  t_atom g[9]; double v[9]={d,b,tr,amp,len,pan,dist,buf,env}; for(int i=0;i<9;i++) atom_setfloat(g+i,v[i]); bufGranul_grain(x,NULL,9,g); }

int main(void){ setvbuf(stdout,NULL,_IONBF,0);
  ext_main(NULL);
  fbuf *snd=test_make_buffer("snd",48000,1);
  for(int i=0;i<48000;i++) snd->samples[i]=i*1e-5f;
  fbuf *st=test_make_buffer("st",1000,2);
  for(int i=0;i<1000;i++){ st->samples[2*i]=0.25f; st->samples[2*i+1]=-0.5f; }
  fbuf *env=test_make_buffer("env",512,1);
  for(int i=0;i<512;i++) env->samples[i]=1.0f;

  t_atom av[3]; atom_setsym(av,gensym("snd")); atom_setsym(av+1,gensym("env")); atom_setlong(av+2,2);
  t_bufGranul *x=bufGranul_new(NULL,3,av); assert(x && x->x_nouts==2 && (x->x_obj.z_misc & Z_NO_INPLACE));
  short count[NIN+2]={0};
  bufGranul_dsp64(x,NULL,count,48000,VS,0);
  double pk=0,en=0;

  /* 1. bang, begin 10 ms (480), length 20 ms: output = gain * snd[480+j] (float inlets now take their value) */
  g_inlet=1; bufGranul_float(x,10.); g_inlet=4; bufGranul_float(x,20.);
  assert(x->x_begin==10. && x->x_length==20.);
  bufGranul_bang(x); run(x,2,1,&pk,&en); assert(active(x)==1);
  double g=spat2(0.0+0.5,1.); double maxerr=0;
  for(int j=0;j<VS;j++){ double want=g*(float)((480+j)*1e-5f); double e=fabs(outb[0][j]-want); if(e>maxerr)maxerr=e; }
  printf("begin test: max error %.2e (gain %.3f)\n",maxerr,g); assert(maxerr<1e-6);
  run(x,2,20,&pk,&en); assert(active(x)==0 && test_locks_balanced());

  for(int i=0;i<512;i++) env->samples[i]=0.5-0.5*cos(2*M_PI*i/511);

  /* 2. every interpolation x loop mode, grains running into both ends of the buffer */
  double begins[]={0.,995.,500.}; double trs[]={1.,2.,-1.,0.37,-3.3,7.9,1e5,-1e5};
  for(int si=0;si<3;si++) for(int lp=0;lp<4;lp++){
    bufGranul_sinterp(x,si);
    if(lp==0){ t_atom a; atom_setlong(&a,0); bufGranul_loop(x,NULL,1,&a); }
    if(lp==1){ t_atom a; atom_setlong(&a,1); bufGranul_loop(x,NULL,1,&a); }
    if(lp==2){ t_atom a[3]; atom_setlong(a,1); atom_setfloat(a+1,10); atom_setfloat(a+2,20); bufGranul_loop(x,NULL,3,a); }
    if(lp==3){ t_atom a[3]; atom_setlong(a,1); atom_setfloat(a+1,999); atom_setfloat(a+2,5000); bufGranul_loop(x,NULL,3,a); }
    for(int b=0;b<3;b++) for(int t=0;t<8;t++) msg_grain(x,0,begins[b],trs[t],0.5,30,0.3,1,0,0);
    pk=en=0; run(x,2,3,&pk,&en);
    /* switch loop off while grains play (the non-interpolated loop used stale loop points) */
    { t_atom a; atom_setlong(&a,0); bufGranul_loop(x,NULL,1,&a); }
    run(x,2,40,&pk,&en); assert(pk<10);
  }
  bufGranul_sinterp(x,1);
  printf("interp x loop: done, active %d\n",active(x)); assert(test_locks_balanced());

  /* 3. buffer at another sample rate */
  g_bufsr=44100; msg_grain(x,0,100,1,1,10,0,1,0,0); run(x,2,20,&pk,&en); g_bufsr=48000;

  /* 4. stereo sound buffer, channel offset 1 reads channel 2 only */
  t_atom s[2]; atom_setlong(s,1); atom_setsym(s+1,gensym("st")); bufGranul_set(x,NULL,2,s);
  for(int i=0;i<512;i++) env->samples[i]=1.0f;
  bufGranul_bchan_offset(x,1); msg_grain(x,0,1,1,1,10,0,1,1,0);
  run(x,2,1,&pk,&en);
  printf("stereo buffer offset 1: out %.4f (want %.4f)\n",outb[0][10],-0.5*g); assert(fabs(outb[0][10]+0.5*g)<1e-6);
  bufGranul_clear(x); bufGranul_bchan_offset(x,3); msg_grain(x,0,1,1,1,10,0,1,1,0); run(x,2,1,&pk,&en);
  assert(fabs(outb[0][10]+0.5*g)<1e-6); /* 3 % 2 = 1 */
  bufGranul_bchan_offset(x,0); run(x,2,20,&pk,&en);

  /* 5. polyphony modes with 4 voices */
  bufGranul_nvoices(x,4);
  for(int pm=0;pm<4;pm++){ bufGranul_polymode(x,pm);
    for(int k=0;k<20;k++) msg_grain(x,0,10*k,1,0.2,200,0.5,1,0,0);
    run(x,2,2,&pk,&en); int a=active(x); printf("polymode %d: active %d\n",pm,a); assert(a<=5);
    bufGranul_killall(x); run(x,2,1,&pk,&en); assert(active(x)==0); }
  bufGranul_kill(x,-1); bufGranul_kill(x,100000); bufGranul_nvoices(x,100000); assert(x->x_nvoices==NVOICES-1);
  bufGranul_nvoices(x,64);

  /* 6. bad grain messages: unknown buffers, negative delay, zero/NaN length, queue overflow */
  msg_grain(x,-10,0,1,1,10,0,1,9999,-3); msg_grain(x,5000,0,1,1,0,0,1,1,1); msg_grain(x,0,0,NAN,NAN,NAN,NAN,NAN,0,0);
  for(int k=0;k<400;k++) msg_grain(x,0,0,1,0.01,5,0,1,0,0);
  run(x,2,200,&pk,&en);

  /* 7. signal triggers, every inlet connected, sound buffer chosen by signal */
  short c2[NIN+2]={1,1,1,1,1,1,1,1,0,0}; bufGranul_dsp64(x,NULL,c2,48000,VS,0);
  for(int j=0;j<VS;j++){ inb[0][j]=(j%8<4)?1:-1; inb[1][j]=j; inb[2][j]=(j%2)?2.5:-0.5; inb[3][j]=0.3;
    inb[4][j]=(j%16<8)?5:-5; inb[5][j]=j/64.; inb[6][j]=0.5; inb[7][j]=(j%3)-1+((j%5==0)?1e9:0)+((j==7)?NAN:0); }
  for(int si=0;si<3;si++){ bufGranul_sinterp(x,si); pk=en=0; run(x,2,30,&pk,&en); assert(pk<10); }
  printf("signal triggers: active %d\n",active(x));
  /* 8. shrink and remove buffers while grains play */
  test_resize_buffer(snd,100); run(x,2,10,&pk,&en);
  test_resize_buffer(env,3); run(x,2,10,&pk,&en);
  free(st->samples); st->samples=NULL; st->frames=0; run(x,2,10,&pk,&en);
  free(snd->samples); snd->samples=NULL; snd->frames=0;
  pk=en=0; bufGranul_bang(x); run(x,2,5,&pk,&en); printf("no buffer: energy %.3f\n",en); assert(en==0);
  assert(test_locks_balanced());
  bufGranul_clear(x); assert(active(x)==0);

  /* messages */
  g_inlet=4; bufGranul_float(x,-50); assert(x->x_env_dir==-1 && x->x_length==50);
  g_inlet=5; bufGranul_float(x,1.25); assert(fabs(x->x_pan-0.25)<1e-12);
  g_inlet=7; bufGranul_int(x,3); assert(x->x_active_buf==3); bufGranul_int(x,-3); assert(x->x_active_buf==0);
  bufGranul_poll(x,1); bufGranul_tellme(x); assert(g_listcount>0);
  char str[256]; for(int a=0;a<10;a++){ bufGranul_assist(x,NULL,1,a,str); bufGranul_assist(x,NULL,2,a,str); }
  t_atom one; atom_setsym(&one,gensym("nobuf")); bufGranul_setenv(x,NULL,1,&one); bufGranul_set(x,NULL,1,&one);
  t_atom bad[2]; atom_setlong(bad,600); atom_setsym(bad+1,gensym("x")); bufGranul_set(x,NULL,2,bad);
  object_free(x);

  /* panner equivalence with the original code, 2..16 outputs */
  double a[16],b[16]; int bad2=0;
  for(int n=2;n<=16;n++) for(double t=-1;t<2;t+=0.037) for(double d=0;d<=1;d+=0.25){
    panner(a,n,t,d); panner_o(b,n,t,d);
    for(int k=0;k<n;k++) if(fabs(a[k]-b[k])>1e-6) bad2++;
  }
  printf("panner mismatches: %d\n",bad2); assert(!bad2);

  /* 1, 3, 8, 16 outputs */
  test_resize_buffer(snd,4800); for(int i=0;i<4800;i++) snd->samples[i]=0.5f;
  test_resize_buffer(env,512); for(int i=0;i<512;i++) env->samples[i]=1;
  int ns[]={1,3,8,16};
  for(int q=0;q<4;q++){
    atom_setlong(av+2,ns[q]); t_bufGranul *y=bufGranul_new(NULL,3,av); short c0[NIN+16]={0}; bufGranul_dsp64(y,NULL,c0,48000,VS,0);
    memset(inb,0,sizeof inb); pk=en=0; bufGranul_bang(y); run(y,ns[q],10,&pk,&en); printf("%d outs: peak %.3f\n",ns[q],pk); assert(pk>0); object_free(y); }
  t_bufGranul *z=bufGranul_new(NULL,0,NULL); assert(z && z->x_nouts==2); memset(inb,0,sizeof inb); bufGranul_bang(z); run(z,2,2,&pk,&en); object_free(z);
  atom_setlong(av+2,40); z=bufGranul_new(NULL,3,av); assert(z->x_nouts==16); object_free(z);
  printf("ALL OK\n");
  return 0;
}
