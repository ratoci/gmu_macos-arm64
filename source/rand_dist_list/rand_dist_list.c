/************************************************************************
 *
 *  rand_dist_list
 *  Random number generator following a user-defined distribution.
 *  A list sets the weight of each value 0..n-1; bang outputs a value.
 *
 *  GMEM (Marseille) - Charles Bascou / Leopold Frey
 *
 *  2026 port to the current Max SDK (universal arm64 + x86_64).
 *  Changes: ext_main, long argument counts, snprintf_zero in assist,
 *  per-instance random generator. Behaviour unchanged.
 *
 ************************************************************************/

#include "ext.h"
#include "ext_obex.h"
#include <stdlib.h>
#include <math.h>

#define MAX_N_POINTS 4096

typedef struct _rand_dist_list
{
	t_object x_obj;
	double   cur_out;
	double   sum_tab[MAX_N_POINTS];
	double   total_sum;
	long     n_points;
	int      normalise;
	double   norm_max;
	uint32_t rng;      // per-instance random state
	void    *outlet;
} t_rand_dist_list;

void *rand_dist_list_new(t_symbol *s, long ac, t_atom *av);
void  rand_dist_list_normalise(t_rand_dist_list *x, double f);
void  rand_dist_list_bang(t_rand_dist_list *x);
void  rand_dist_list_list(t_rand_dist_list *x, t_symbol *msg, long ac, t_atom *av);
void  rand_dist_list_assist(t_rand_dist_list *x, void *b, long m, long a, char *s);
void  rand_dist_list_free(t_rand_dist_list *x);
double rand_dist_list_gen(t_rand_dist_list *x);

static t_class *rand_dist_list_class;

// xorshift32: uniform in [0, 1]
static double rdl_uniform(uint32_t *state)
{
	uint32_t v = *state;
	v ^= v << 13;
	v ^= v >> 17;
	v ^= v << 5;
	*state = v;
	return (double)v / 4294967295.0;
}

void ext_main(void *r)
{
	t_class *c = class_new("rand_dist_list", (method)rand_dist_list_new, (method)rand_dist_list_free,
	                       sizeof(t_rand_dist_list), (method)NULL, A_GIMME, 0);

	class_addmethod(c, (method)rand_dist_list_bang, "bang", 0);
	class_addmethod(c, (method)rand_dist_list_list, "list", A_GIMME, 0);
	class_addmethod(c, (method)rand_dist_list_assist, "assist", A_CANT, 0);
	class_addmethod(c, (method)rand_dist_list_normalise, "normalise", A_FLOAT, 0);

	class_register(CLASS_BOX, c);
	rand_dist_list_class = c;
}

void rand_dist_list_bang(t_rand_dist_list *x)
{
	x->cur_out = rand_dist_list_gen(x);
	outlet_float(x->outlet, x->cur_out);
}

void rand_dist_list_normalise(t_rand_dist_list *x, double f)
{
	if (f <= 0.)
		x->normalise = 0;
	else {
		x->normalise = 1;
		x->norm_max = f;
	}
}

void rand_dist_list_list(t_rand_dist_list *x, t_symbol *msg, long ac, t_atom *av)
{
	long i, p = 0;
	double sum = 0.;

	for (i = 0; i < ac && i < MAX_N_POINTS; i++) {
		switch (atom_gettype(av + i)) {
			case A_FLOAT:
			case A_LONG:
				sum += atom_getfloat(av + i);
				x->sum_tab[p++] = sum;
				break;
			default:
				break;
		}
	}
	x->total_sum = sum;
	x->n_points = p;
}

// returns the index p of the first cumulative weight >= a uniform random value
double rand_dist_list_gen(t_rand_dist_list *x)
{
	double urand;
	long p = 0;

	urand = x->total_sum * rdl_uniform(&x->rng);

	while (p < x->n_points && x->sum_tab[p] < urand)
		p++;

	if (x->normalise)
		return (x->n_points > 0) ? x->norm_max * (double)p / x->n_points : 0.;
	return (double)p;
}

void *rand_dist_list_new(t_symbol *s, long ac, t_atom *av)
{
	t_rand_dist_list *x = (t_rand_dist_list *)object_alloc(rand_dist_list_class);
	if (x) {
		x->outlet = floatout(x);
		x->cur_out = 0.;
		x->total_sum = 1.;
		x->n_points = 0;
		x->normalise = 0;
		x->norm_max = 1.;
		x->rng = (uint32_t)(gettime() * 2654435761u) ^ (uint32_t)(uintptr_t)x;
		if (!x->rng)
			x->rng = 0x9E3779B9u;
	}
	return x;
}

void rand_dist_list_assist(t_rand_dist_list *x, void *b, long m, long a, char *s)
{
	if (m == ASSIST_INLET)
		snprintf_zero(s, 256, "list (weights), bang, normalise");
	else
		snprintf_zero(s, 256, "random output");
}

void rand_dist_list_free(t_rand_dist_list *x)
{
}
