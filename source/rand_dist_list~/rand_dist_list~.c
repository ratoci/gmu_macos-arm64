/************************************************************************
 *
 *  rand_dist_list~
 *  Signal-rate random generator following a user-defined distribution.
 *  New values at a rising zero-crossing of the left signal inlet, or
 *  at a fixed rate (right inlet, Hz) when no signal is connected.
 *
 *  GMEM (Marseille) - Charles Bascou / Leopold Frey
 *
 *  2026 port to the current Max SDK (universal arm64 + x86_64).
 *  See README.md for the list of changes.
 *
 ************************************************************************/

#include "ext.h"
#include "ext_obex.h"
#include "z_dsp.h"
#include <stdlib.h>
#include <math.h>

#define MAX_N_POINTS 4096

typedef struct _rand_dist_list
{
	t_pxobject x_obj;

	double cur_out;
	double def_out;

	double sum_tab[MAX_N_POINTS];
	double total_sum;
	long   n_points;

	int    normalise;
	double norm_max;

	double freq;
	long   period;
	long   dec;

	double sr;
	double sigin;        // last input sample (zero-crossing detection)
	int    in_connected;
	int    is_active;
	uint32_t rng;        // per-instance random state
} t_rand_dist_list;

void *rand_dist_list_new(t_symbol *s, long ac, t_atom *av);
void  rand_dist_list_free(t_rand_dist_list *x);
void  rand_dist_list_assist(t_rand_dist_list *x, void *b, long m, long a, char *s);
void  rand_dist_list_normalise(t_rand_dist_list *x, double f);
void  rand_dist_list_bang(t_rand_dist_list *x);
void  rand_dist_list_float(t_rand_dist_list *x, double f);
void  rand_dist_list_int(t_rand_dist_list *x, long n);
void  rand_dist_list_list(t_rand_dist_list *x, t_symbol *msg, long ac, t_atom *av);
void  rand_dist_list_active(t_rand_dist_list *x, long n);
void  rand_dist_list_default(t_rand_dist_list *x, double f);
void  rand_dist_list_dsp64(t_rand_dist_list *x, t_object *dsp64, short *count, double samplerate, long maxvectorsize, long flags);
double rand_dist_list_gen(t_rand_dist_list *x);
void  rand_dist_list_perform64(t_rand_dist_list *x, t_object *dsp64, double **ins, long numins, double **outs, long numouts, long sampleframes, long flags, void *userparam);

static t_class *rand_dist_list_class;

static double rdl_uniform(uint32_t *state)
{
	uint32_t v = *state;
	v ^= v << 13;
	v ^= v >> 17;
	v ^= v << 5;
	*state = v;
	return (double)v / 4294967295.0;
}

static long rdl_period(double sr, double freq)
{
	long p = (long)(sr / freq);
	return (p < 1) ? 1 : p;
}

void ext_main(void *r)
{
	t_class *c = class_new("rand_dist_list~", (method)rand_dist_list_new, (method)rand_dist_list_free,
	                       sizeof(t_rand_dist_list), (method)NULL, A_GIMME, 0);

	class_addmethod(c, (method)rand_dist_list_normalise, "normalise", A_FLOAT, 0);
	class_addmethod(c, (method)rand_dist_list_active, "active", A_LONG, 0);
	class_addmethod(c, (method)rand_dist_list_default, "default", A_FLOAT, 0);
	class_addmethod(c, (method)rand_dist_list_bang, "bang", 0);
	class_addmethod(c, (method)rand_dist_list_float, "float", A_FLOAT, 0);
	class_addmethod(c, (method)rand_dist_list_int, "int", A_LONG, 0);
	class_addmethod(c, (method)rand_dist_list_list, "list", A_GIMME, 0);
	class_addmethod(c, (method)rand_dist_list_assist, "assist", A_CANT, 0);
	class_addmethod(c, (method)rand_dist_list_dsp64, "dsp64", A_CANT, 0);

	class_dspinit(c);
	class_register(CLASS_BOX, c);
	rand_dist_list_class = c;
}

// bang: restart the internal-rate period
void rand_dist_list_bang(t_rand_dist_list *x)
{
	x->dec = x->period;
}

void rand_dist_list_active(t_rand_dist_list *x, long n)
{
	x->is_active = n ? 1 : 0;
}

void rand_dist_list_default(t_rand_dist_list *x, double f)
{
	x->def_out = f;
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

// float in the right inlet: rate in Hz
void rand_dist_list_float(t_rand_dist_list *x, double f)
{
	if (proxy_getinlet((t_object *)x) == 0) {
		object_post((t_object *)x, "a float in the first inlet does nothing");
		return;
	}
	f = (f > 0.001) ? f : 0.001;
	if (f > x->sr / 2)
		f = x->sr / 2;
	x->freq = f;
	x->period = rdl_period(x->sr, f);
}

void rand_dist_list_int(t_rand_dist_list *x, long n)
{
	rand_dist_list_float(x, (double)n);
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

// arguments: [default value] [rate in Hz]
void *rand_dist_list_new(t_symbol *s, long ac, t_atom *av)
{
	long k;
	double f;
	t_rand_dist_list *x = (t_rand_dist_list *)object_alloc(rand_dist_list_class);

	if (x) {
		dsp_setup((t_pxobject *)x, 2);
		outlet_new((t_object *)x, "signal");

		x->cur_out = 0.;
		x->def_out = 0.;
		x->total_sum = 1.;
		x->n_points = 0;
		x->normalise = 0;
		x->norm_max = 1.;
		x->sigin = 0.;
		x->in_connected = 0;
		x->is_active = 1;
		x->sr = sys_getsr();
		if (x->sr <= 0)
			x->sr = 44100.;
		x->freq = 20.;
		x->period = rdl_period(x->sr, x->freq);
		x->dec = x->period;
		x->rng = (uint32_t)(gettime() * 2654435761u) ^ (uint32_t)(uintptr_t)x;
		if (!x->rng)
			x->rng = 0x9E3779B9u;

		if (ac > 0 && (atom_gettype(av) == A_FLOAT || atom_gettype(av) == A_LONG))
			x->def_out = atom_getfloat(av);

		if (ac > 1 && (atom_gettype(av + 1) == A_FLOAT || atom_gettype(av + 1) == A_LONG)) {
			f = atom_getfloat(av + 1);
			x->freq = (f > 0.001) ? f : 0.001;
			x->period = rdl_period(x->sr, x->freq);
		}

		k = (long)(x->def_out);
		k = (k < MAX_N_POINTS) ? k : MAX_N_POINTS - 1;
		k = (k > 0) ? k : 0;
		x->sum_tab[k] = 1.;
	}
	return x;
}

void rand_dist_list_assist(t_rand_dist_list *x, void *b, long m, long a, char *s)
{
	if (m == ASSIST_INLET) {
		switch (a) {
			case 0: snprintf_zero(s, 256, "(signal) rising zero-crossing = new value; list (weights), normalise, active, default"); break;
			case 1: snprintf_zero(s, 256, "rate in Hz when no signal is connected (float)"); break;
		}
	} else
		snprintf_zero(s, 256, "(signal) random output");
}

void rand_dist_list_perform64(t_rand_dist_list *x, t_object *dsp64, double **ins, long numins, double **outs, long numouts, long sampleframes, long flags, void *userparam)
{
	double *in = ins[0];
	double *out = outs[0];
	long n = sampleframes;
	long dec = x->dec;
	double sigin = x->sigin;
	double prevsigin;
	double cur_out = x->cur_out;
	long period = x->period;

	if (x->is_active && x->n_points > 0) {
		if (x->in_connected) { // zero-crossing generation
			while (n--) {
				prevsigin = sigin;
				sigin = *in++;          // read before write: safe if in == out
				if (prevsigin <= 0 && sigin > 0)
					cur_out = rand_dist_list_gen(x);
				*out++ = cur_out;
			}
			x->sigin = sigin;
		} else { // internal rate
			while (n--) {
				if (--dec <= 0) {
					cur_out = rand_dist_list_gen(x);
					dec = period;
				}
				*out++ = cur_out;
			}
		}
	} else {
		while (n--)
			*out++ = x->def_out;
	}

	x->cur_out = cur_out;
	x->dec = dec;
}

void rand_dist_list_dsp64(t_rand_dist_list *x, t_object *dsp64, short *count, double samplerate, long maxvectorsize, long flags)
{
	x->sr = samplerate;
	x->period = rdl_period(x->sr, x->freq);
	x->in_connected = count[0] > 0;

	object_method(dsp64, gensym("dsp_add64"), x, rand_dist_list_perform64, 0, NULL);
}

void rand_dist_list_free(t_rand_dist_list *x)
{
	dsp_free((t_pxobject *)x);
}
