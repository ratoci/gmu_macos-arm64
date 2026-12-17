/* rand_dist_list stub test (no Max), under ASan/UBSan. */
#include "../../source/rand_dist_list/rand_dist_list.c"
#include <assert.h>
#include <stdio.h>
extern double g_lastfloat; extern int g_nfloat;
int main(void){
  setvbuf(stdout,NULL,_IONBF,0);
  ext_main(NULL);
  t_rand_dist_list *x=rand_dist_list_new(NULL,0,NULL); assert(x);
  /* no list yet: outputs 0 */
  rand_dist_list_bang(x); assert(g_lastfloat==0 && g_nfloat==1);
  /* weights 1 0 3: index 0 ~25 %, 1 never, 2 ~75 % */
  t_atom l[4]; atom_setlong(l,1); atom_setlong(l+1,0); atom_setfloat(l+2,3); atom_setsym(l+3,gensym("x"));
  rand_dist_list_list(x,NULL,4,l); assert(x->n_points==3);
  int h[4]={0}; for(int i=0;i<100000;i++){ rand_dist_list_bang(x); h[(int)g_lastfloat]++; }
  printf("1 0 3 -> %d %d %d\n",h[0],h[1],h[2]);
  assert(h[1]==0 && h[3]==0 && abs(h[0]-25000)<1000 && abs(h[2]-75000)<1000);
  /* normalise */
  rand_dist_list_normalise(x,10.); for(int i=0;i<1000;i++){ rand_dist_list_bang(x); assert(g_lastfloat==0 || fabs(g_lastfloat-20./3)<1e-9); }
  rand_dist_list_normalise(x,0); 
  /* empty list, all-zero weights, too many points */
  rand_dist_list_list(x,NULL,0,NULL); rand_dist_list_normalise(x,1.); rand_dist_list_bang(x); assert(g_lastfloat==0);
  rand_dist_list_normalise(x,0);
  t_atom z[3]; for(int i=0;i<3;i++) atom_setlong(z+i,0); rand_dist_list_list(x,NULL,3,z); rand_dist_list_bang(x); assert(g_lastfloat==0);
  static t_atom big[5000]; for(int i=0;i<5000;i++) atom_setlong(big+i,1); rand_dist_list_list(x,NULL,5000,big); assert(x->n_points==MAX_N_POINTS);
  for(int i=0;i<10000;i++){ rand_dist_list_bang(x); assert(g_lastfloat>=0 && g_lastfloat<MAX_N_POINTS); }
  char s[256]; rand_dist_list_assist(x,NULL,1,0,s); rand_dist_list_assist(x,NULL,2,0,s);
  object_free(x);
  printf("ALL OK\n"); return 0;
}
