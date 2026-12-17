/* rand_dist_list~ stub test (no Max), under ASan/UBSan. */
#include "../../source/rand_dist_list~/rand_dist_list~.c"
#include <assert.h>
#include <stdio.h>
extern long g_inlet;
#define VS 64
int main(void){
  setvbuf(stdout,NULL,_IONBF,0);
  ext_main(NULL);
  t_atom a[2]; atom_setfloat(a,-1.); atom_setfloat(a+1,1000.);
  t_rand_dist_list *x=rand_dist_list_new(NULL,2,a); assert(x);
  double in[VS]={0}, out[VS]; double *ins[2]={in,in}, *outs[1]={out};
  short c[3]={0,0,0}; rand_dist_list_dsp64(x,NULL,c,48000,VS,0);
  /* no weights: default value */
  rand_dist_list_perform64(x,NULL,ins,2,outs,1,VS,0,NULL); for(int j=0;j<VS;j++) assert(out[j]==-1.);
  t_atom l[3]; atom_setlong(l,1); atom_setlong(l+1,0); atom_setlong(l+2,1); rand_dist_list_list(x,NULL,3,l);
  /* internal rate 1000 Hz = new value every 48 samples, values 0 or 2 */
  int changes=0; double prev=-5;
  for(int v=0;v<100;v++){ rand_dist_list_perform64(x,NULL,ins,2,outs,1,VS,0,NULL);
    for(int j=0;j<VS;j++){ assert(out[j]==0 || out[j]==2); if(out[j]!=prev) changes++; prev=out[j]; } }
  printf("internal rate: %d value changes in 6400 samples\n",changes); assert(changes>20 && changes<=134);
  /* signal input: a value per rising zero-crossing, input and output may share memory */
  short c1[3]={1,0,0}; rand_dist_list_dsp64(x,NULL,c1,48000,VS,0);
  double buf[VS]; for(int j=0;j<VS;j++) buf[j]=(j%4<2)?1:-1;
  double *ii[2]={buf,buf}, *oo[1]={buf};
  rand_dist_list_perform64(x,NULL,ii,2,oo,1,VS,0,NULL); for(int j=0;j<VS;j++) assert(buf[j]==0 || buf[j]==2);
  /* inactive -> default */
  rand_dist_list_active(x,0); rand_dist_list_default(x,7); rand_dist_list_perform64(x,NULL,ins,2,outs,1,VS,0,NULL); assert(out[5]==7);
  rand_dist_list_active(x,1);
  /* rate inlet */
  g_inlet=1; rand_dist_list_float(x,-5); assert(x->period>=1); rand_dist_list_int(x,1000000); assert(x->period>=1);
  g_inlet=0; rand_dist_list_float(x,3);
  rand_dist_list_normalise(x,1.); rand_dist_list_bang(x);
  char s[256]; rand_dist_list_assist(x,NULL,1,0,s); rand_dist_list_assist(x,NULL,1,1,s); rand_dist_list_assist(x,NULL,2,0,s);
  object_free(x);
  /* odd arguments */
  atom_setfloat(a,1e9); x=rand_dist_list_new(NULL,1,a); object_free(x);
  atom_setfloat(a,-1e9); x=rand_dist_list_new(NULL,1,a); object_free(x);
  printf("ALL OK\n"); return 0;
}
