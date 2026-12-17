/************************************************************************
 *
 *                      >>>>>>> BUFGRANUL~ <<<<<<<
 *
 *          multi-buffer external envelope,
 *          multi-buffer external sound,
 *          grain continuity when a buffer changes,
 *          float and/or signal control,
 *          sound buffer selection by signal
 *
 *          GMEM 2002-2017
 *          Laurent Pottier / Loic Kessous / Charles Bascou / Leopold Frey
 *
 * -----------------------------------------------------------------------
 *
 * 2026 port to the current Max SDK (max-sdk-base, CMake, universal
 * arm64 + x86_64). The three source files of the original
 * (bufGranul2~.h, bufGranul2~.c, bufGranul2~_DSP.c) are merged here.
 * See README.md for the list of changes. The DSP algorithm (fixed-point
 * linear interpolation, windowed-sinc interpolation, loops, polyphony
 * modes, panner) is unchanged.
 *
 ************************************************************************/

#include "ext.h"
#include "ext_obex.h"
#include "ext_buffer.h"
#include "ext_critical.h"
#include "z_dsp.h"

#include <math.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define NVOICES  512   // maximum number of voices
#define NSBUF    512   // maximum number of sound buffers
#define NEBUF    512   // maximum number of envelope buffers
#define MAXOUTS  16    // the panner handles 1..16 outputs
#define NPENDING 256   // grain messages queued between two signal vectors

#define MIN_LENGTH      0.1 // minimum grain length (ms) for the float inlet
#define MIN_LOOP_LENGTH 0.1 // ms
#define MAX_TRANSPOS    10000. // keeps the fixed-point read index in range

#define BG_MIN(a, b) (((a) < (b)) ? (a) : (b))
#define BG_MAX(a, b) (((a) > (b)) ? (a) : (b))
#define BG_SAT(a, lo, hi) (((a) < (lo)) ? (lo) : (((a) > (hi)) ? (hi) : (a)))

// INTERPOLATION TRICK
// Read indexes are kept as fixed-point longs: FRAC_BITS bits of fraction,
// of which the top TABLE_BITS select a precomputed (1-f, f) pair.

#define TABLE_BITS 10
#define TABLE_SIZE (1 << TABLE_BITS)
#define LOST_BITS  6
#define FRAC_BITS  (TABLE_BITS + LOST_BITS)
#define FRAC_SIZE  (1 << FRAC_BITS)

#define SINC_TABLE_SIZE 16385 // 8 zero crossings each side, 16 points

typedef struct linear_interp
{
	float a;
	float b;
} t_linear_interp;

#define interp_index_scale(f)     ((long)((f) * FRAC_SIZE))
#define interp_get_int(i)         ((i) >> FRAC_BITS)
#define interp_get_table_index(i) (((i) >> LOST_BITS) & (TABLE_SIZE - 1))

static const int x_sinc_table_offset[16] = {15360, 14336, 13312, 12288, 11264, 10240, 9216, 8192,
                                            7168, 6144, 5120, 4096, 3072, 2048, 1024, 0};

// PERF_DEBUG adds an info outlet (rightmost). With [poll 1] it reports
// the active voice count and the buffer state.
#define PERF_DEBUG 1

// a grain requested by the "grain" message, created by the next perform
typedef struct _bg_pending
{
	double delay;   // trigger delay in samples
	double begin;   // read start in samples
	double transpos;
	double amp;
	double length;  // samples, sign = envelope direction
	double pan;
	double dist;
	int    buf;
	int    env;
} t_bg_pending;

static t_class *bufGranul_class = NULL;

typedef struct _bufGranul
{
	t_pxobject x_obj;

	// SOUND BUFFERS
	t_buffer_ref *x_buf_ref[NSBUF];
	t_symbol     *x_buf_sym[NSBUF];
	int           x_buf_valid_index[NSBUF]; // requested buffer -> usable buffer (perform)
	long          x_buf_nchan[NSBUF];
	long          x_buf_frames[NSBUF];
	float        *x_buf_samples[NSBUF];     // locked samples (perform only)
	t_buffer_obj *x_buf_obj[NSBUF];         // locked objects (perform only)
	double        x_buf_sronsr[NSBUF];      // buffer sr / dsp sr
	int           x_nbuffer;
	int           x_active_buf;

	// ENVELOPE BUFFERS
	t_buffer_ref *x_env_ref[NEBUF];
	t_symbol     *x_env_sym[NEBUF];
	long          x_env_frames[NEBUF];
	long          x_env_nchans[NEBUF];      // only channel 1 is read
	float        *x_env_samples[NEBUF];     // locked samples (perform only)
	t_buffer_obj *x_env_obj[NEBUF];
	int           x_nenvbuffer;
	int           x_active_env;

	// PARAMETERS
	int    x_nvoices;      // polyphony limit
	int    x_sinterp;      // 0 none, 1 linear, 2 windowed sinc
	long   x_nouts;        // 1..16
	long   x_bchan_offset; // channel read in the sound buffer
	int    x_loop;         // 0 off, 1 whole buffer, 2 loopstart..loopend
	double x_loopstart, x_loopend; // ms
	int    x_poly_mode;    // 0 wait, 1 round robin, 2 oldest, 3 longest remaining

	// NON-SIGNAL GRAINS
	int    x_askfor;
	double x_begin, x_transpos, x_amp, x_pan, x_length, x_dist;
	int    x_env_dir;

	t_bg_pending x_pending[NPENDING];
	volatile long x_pend_head;
	volatile long x_pend_tail;

	// VOICES
	long   *x_ind;
	long   *x_remain_ind;
	double *x_sind;
	double *Vbeg;
	double *Vtranspos, *Vamp, *Vlength, *Vpan, *Vdist;
	long   *Vloop;
	double *Vloopstart, *Vloopend; // ms
	long   *Vbuf;
	double *envinc;
	double *envind;
	double *x_env;
	long   *Venv;
	int    *x_delay;
	int    *x_voiceOn;     // 1 on, 2 fading out (killed)
	double **Vhp;          // [NVOICES][MAXOUTS]

	t_linear_interp *x_linear_interp_table;
	double *x_sinc_interp_table;
	double *x_blackman_table;
	double *x_sinc_norm_table;

	// DSP
	double x_sr;
	short  x_in2con, x_in3con, x_in4con, x_in5con, x_in6con, x_in7con, x_in8con;
	double x_sigin;

#ifdef PERF_DEBUG
	int    ask_poll;
	void  *info;
	long   x_voices_active;
	void  *x_qelem;
#endif
} t_bufGranul;

//%%%%%%%%%%%%%%%%%%%%%%%%%% prototypes %%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%//

void *bufGranul_new(t_symbol *s, long ac, t_atom *av);
void  bufGranul_free(t_bufGranul *x);
int   bufGranul_alloc(t_bufGranul *x);
void  bufGranul_desalloc(t_bufGranul *x);

void bufGranul_set(t_bufGranul *x, t_symbol *msg, long ac, t_atom *av);
void bufGranul_setenv(t_bufGranul *x, t_symbol *msg, long ac, t_atom *av);
void bufGranul_envbuffer(t_bufGranul *x, long n);
t_max_err bufGranul_notify(t_bufGranul *x, t_symbol *s, t_symbol *msg, void *sender, void *data);

void bufGranul_bang(t_bufGranul *x);
void bufGranul_grain(t_bufGranul *x, t_symbol *s, long ac, t_atom *av);
void bufGranul_float(t_bufGranul *x, double f);
void bufGranul_int(t_bufGranul *x, long n);

void bufGranul_sinterp(t_bufGranul *x, long n);
void bufGranul_clear(t_bufGranul *x);
void bufGranul_killall(t_bufGranul *x);
void bufGranul_kill(t_bufGranul *x, long k);
void bufGranul_polymode(t_bufGranul *x, long k);
void bufGranul_nvoices(t_bufGranul *x, long n);
void bufGranul_bchan_offset(t_bufGranul *x, long n);
void bufGranul_tellme(t_bufGranul *x);
void bufGranul_loop(t_bufGranul *x, t_symbol *s, long ac, t_atom *av);

float spat(float x, float d, int n);
float spat2(float x, float d);
void  panner(double *out, int n, double teta, double d);

void bufGranul_assist(t_bufGranul *x, void *b, long m, long a, char *s);

void bufGranul_dsp64(t_bufGranul *x, t_object *dsp64, short *count, double samplerate, long maxvectorsize, long flags);
void bufGranul_perform64(t_bufGranul *x, t_object *dsp64, double **ins, long numins, double **outs, long numouts, long sampleframes, long flags, void *userparam);

static double    atom2float(t_atom *av, int ind);
static t_symbol *atom2symbol(t_atom *av, int ind);

#ifdef PERF_DEBUG
void bufGranul_poll(t_bufGranul *x, long n);
void bufGranul_info(t_bufGranul *x, long n);
void bufGranul_qfn(t_bufGranul *x);
#endif

//%%%%%%%%%%%%%%%%%%%%%%%%%%%%%% helpers %%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%//

static double bg_fmod(double val, double mod)
{
	double r = fmod(val, mod);
	if (r < 0.)
		r += mod;
	if (r >= mod)
		r = 0.;
	return r;
}

// floor modulo for longs, result in [0, mod)
// (the original MODI macro returned mod for negative multiples of mod)
static inline long bg_modl(long val, long mod)
{
	long r = val % mod;
	return (r < 0) ? r + mod : r;
}

static double bg_finite(double v, double def)
{
	return (v == v && v - v == 0.) ? v : def;
}

static long bg_tolong(double v)
{
	if (!(v == v))
		return 0;
	if (v > 1e12)
		return (long)1e12;
	if (v < -1e12)
		return (long)-1e12;
	return (long)v;
}

//%%%%%%%%%%%%%%%%%%%%%%%%%%%%%% class %%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%//

void ext_main(void *r)
{
	// The 2017 build registered "bufgranul~" while the file, the help patch
	// and the patches use "bufGranul~": register both.
	t_class *c = class_new("bufGranul~", (method)bufGranul_new, (method)bufGranul_free,
	                       sizeof(t_bufGranul), (method)NULL, A_GIMME, 0);

	class_addmethod(c, (method)bufGranul_set,          "set",          A_GIMME, 0);
	class_addmethod(c, (method)bufGranul_setenv,       "setenv",       A_GIMME, 0);
	class_addmethod(c, (method)bufGranul_envbuffer,    "envbuffer",    A_LONG, 0);
	class_addmethod(c, (method)bufGranul_loop,         "loop",         A_GIMME, 0);
	class_addmethod(c, (method)bufGranul_nvoices,      "nvoices",      A_LONG, 0);
	class_addmethod(c, (method)bufGranul_bchan_offset, "bchan_offset", A_LONG, 0);
	class_addmethod(c, (method)bufGranul_tellme,       "tellme",       0);
	class_addmethod(c, (method)bufGranul_bang,         "bang",         0);
	// (the original declared "float" with no argument type, so the value
	// it received was undefined)
	class_addmethod(c, (method)bufGranul_float,        "float",        A_FLOAT, 0);
	class_addmethod(c, (method)bufGranul_int,          "int",          A_LONG, 0);
	class_addmethod(c, (method)bufGranul_assist,       "assist",       A_CANT, 0);
	class_addmethod(c, (method)bufGranul_dsp64,        "dsp64",        A_CANT, 0);
	class_addmethod(c, (method)bufGranul_notify,       "notify",       A_CANT, 0);
	class_addmethod(c, (method)bufGranul_sinterp,      "sinterp",      A_LONG, 0);
	class_addmethod(c, (method)bufGranul_clear,        "clear",        0);
	class_addmethod(c, (method)bufGranul_clear,        "panic",        0);
	class_addmethod(c, (method)bufGranul_killall,      "killall",      0);
	class_addmethod(c, (method)bufGranul_kill,         "kill",         A_LONG, 0);
	class_addmethod(c, (method)bufGranul_polymode,     "polymode",     A_LONG, 0);
	class_addmethod(c, (method)bufGranul_grain,        "grain",        A_GIMME, 0);
#ifdef PERF_DEBUG
	class_addmethod(c, (method)bufGranul_poll,         "poll",         A_LONG, 0);
	class_addmethod(c, (method)bufGranul_info,         "info",         A_LONG, 0);
#endif

	class_dspinit(c);
	class_register(CLASS_BOX, c);
	class_alias(c, gensym("bufgranul~"));
	bufGranul_class = c;
}

//%%%%%%%%%%%%%%%%%%%%%%%%%%%%%% new / free %%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%//

void *bufGranul_new(t_symbol *s, long ac, t_atom *av)
{
	int i, j, symcount = 0, longcount = 0;
	double f, w;
	t_bufGranul *x = (t_bufGranul *)object_alloc(bufGranul_class);

	if (!x)
		return NULL;

	// 8 inlets: trigger, begin, transpos, amp, length, pan, dist, sound buffer #
	dsp_setup((t_pxobject *)x, 8);
	// perform zeroes the outputs before it reads the inputs
	x->x_obj.z_misc |= Z_NO_INPLACE;

	x->x_nouts = 2;
	x->x_bchan_offset = 0;
	x->x_poly_mode = 0;
	x->x_sr = sys_getsr();
	if (x->x_sr <= 0)
		x->x_sr = 44100.;

	// arguments: <sound buffer 0> <env buffer 0> <outputs> <buffer channel offset>
	for (j = 0; j < ac; j++) {
		switch (atom_gettype(av + j)) {
			case A_LONG:
				if (longcount)
					x->x_bchan_offset = BG_MAX((long)atom_getlong(av + j), 0);
				else
					x->x_nouts = (long)atom_getlong(av + j);
				longcount++;
				break;
			case A_SYM:
				if (symcount == 0)
					x->x_buf_sym[0] = atom_getsym(av + j);
				else if (symcount == 1)
					x->x_env_sym[0] = atom_getsym(av + j);
				symcount++;
				break;
			case A_FLOAT:
				object_warn((t_object *)x, "argument %ld is a float (%f), not used", (long)j, atom_getfloat(av + j));
				break;
		}
	}
	if (symcount < 2)
		object_warn((t_object *)x, "arguments: <sound buffer> <env buffer> <outputs 1-16> <buffer channel offset>");

	x->x_nouts = BG_SAT(x->x_nouts, 1, MAXOUTS);

#ifdef PERF_DEBUG
	x->info = outlet_new((t_object *)x, NULL);
	x->x_qelem = qelem_new(x, (method)bufGranul_qfn);
#endif
	for (i = 0; i < x->x_nouts; i++)
		outlet_new((t_object *)x, "signal");

	if (!bufGranul_alloc(x)) {
		object_error((t_object *)x, "not enough memory to instantiate");
		object_free(x);
		return NULL;
	}

	if (x->x_buf_sym[0])
		x->x_buf_ref[0] = buffer_ref_new((t_object *)x, x->x_buf_sym[0]);
	if (x->x_env_sym[0])
		x->x_env_ref[0] = buffer_ref_new((t_object *)x, x->x_env_sym[0]);

	x->x_nvoices = 64;
	x->x_askfor = 0;
	x->x_begin = 0;
	x->x_transpos = 1.0;
	x->x_amp = 1.0;
	x->x_length = 100;
	x->x_sinterp = 1;
	x->x_loop = 0;
	x->x_pan = 0.; // the original wrote 1/(n*2) in integer arithmetic, which is 0
	x->x_dist = 1;
	x->x_env_dir = 1;
	x->x_nbuffer = 1;
	x->x_active_buf = 0;
	x->x_nenvbuffer = 1;
	x->x_active_env = 0;

	for (i = 0; i < NVOICES; i++) {
		x->x_ind[i] = -1;
		x->x_voiceOn[i] = 0;
	}

	// linear interpolation coefficients
	for (i = 0; i < TABLE_SIZE; i++) {
		f = (double)i / TABLE_SIZE; // 0..1
		x->x_linear_interp_table[i].a = 1 - f;
		x->x_linear_interp_table[i].b = f;
	}

	// sinc table + blackman window (8 zero crossings, 16 points)
	{
		int half = SINC_TABLE_SIZE / 2;
		int m;
		for (i = 0; i < SINC_TABLE_SIZE; i++) {
			f = (double)(i - half) / (double)half; // -1..1
			f = M_PI * f * 8;
			w = .42 - .5 * cos((2 * M_PI * i) / SINC_TABLE_SIZE) + .08 * cos((4 * M_PI * i) / SINC_TABLE_SIZE);
			x->x_blackman_table[i] = w;
			x->x_sinc_interp_table[i] = (f != 0.) ? (sin(f) / f) : 1.;
		}
		for (i = 0; i < SINC_TABLE_SIZE; i++) {
			double highpass_fact = (double)i / (double)SINC_TABLE_SIZE;
			double val = 0.;
			for (m = -7; m < 9; m++)
				val += x->x_sinc_interp_table[(long)(8192 + highpass_fact * (8192 - (x_sinc_table_offset[m + 7])))];
			x->x_sinc_norm_table[i] = 1. / val;
		}
	}

	return x;
}

void bufGranul_free(t_bufGranul *x)
{
	int i;

	dsp_free((t_pxobject *)x); // stop DSP first (the original freed memory before)
#ifdef PERF_DEBUG
	if (x->x_qelem)
		qelem_free(x->x_qelem);
#endif
	for (i = 0; i < NSBUF; i++)
		if (x->x_buf_ref[i])
			object_free(x->x_buf_ref[i]);
	for (i = 0; i < NEBUF; i++)
		if (x->x_env_ref[i])
			object_free(x->x_env_ref[i]);
	bufGranul_desalloc(x);
}

#define BG_ALLOC(ptr, type, n) \
	if (!((ptr) = (type *)sysmem_newptrclear((n) * sizeof(type)))) return 0;

int bufGranul_alloc(t_bufGranul *x)
{
	int i;

	BG_ALLOC(x->x_linear_interp_table, t_linear_interp, TABLE_SIZE);
	BG_ALLOC(x->x_sinc_interp_table, double, SINC_TABLE_SIZE);
	BG_ALLOC(x->x_blackman_table, double, SINC_TABLE_SIZE);
	BG_ALLOC(x->x_sinc_norm_table, double, SINC_TABLE_SIZE);
	BG_ALLOC(x->x_ind, long, NVOICES);
	BG_ALLOC(x->x_remain_ind, long, NVOICES);
	BG_ALLOC(x->x_sind, double, NVOICES);
	BG_ALLOC(x->Vbeg, double, NVOICES);
	BG_ALLOC(x->Vtranspos, double, NVOICES);
	BG_ALLOC(x->Vamp, double, NVOICES);
	BG_ALLOC(x->Vlength, double, NVOICES);
	BG_ALLOC(x->Vpan, double, NVOICES);
	BG_ALLOC(x->Vdist, double, NVOICES);
	BG_ALLOC(x->Vloop, long, NVOICES);
	BG_ALLOC(x->Vloopstart, double, NVOICES);
	BG_ALLOC(x->Vloopend, double, NVOICES);
	BG_ALLOC(x->Vbuf, long, NVOICES);
	BG_ALLOC(x->envinc, double, NVOICES);
	BG_ALLOC(x->envind, double, NVOICES);
	BG_ALLOC(x->x_env, double, NVOICES);
	BG_ALLOC(x->Venv, long, NVOICES);
	BG_ALLOC(x->x_delay, int, NVOICES);
	BG_ALLOC(x->x_voiceOn, int, NVOICES);
	BG_ALLOC(x->Vhp, double *, NVOICES);
	for (i = 0; i < NVOICES; i++)
		BG_ALLOC(x->Vhp[i], double, MAXOUTS);
	return 1;
}

#define BG_FREE(ptr) \
	if (ptr) { sysmem_freeptr(ptr); (ptr) = NULL; }

// (the original never freed the sinc, blackman, norm and fade tables)
void bufGranul_desalloc(t_bufGranul *x)
{
	int i;

	BG_FREE(x->x_linear_interp_table);
	BG_FREE(x->x_sinc_interp_table);
	BG_FREE(x->x_blackman_table);
	BG_FREE(x->x_sinc_norm_table);
	BG_FREE(x->x_ind);
	BG_FREE(x->x_remain_ind);
	BG_FREE(x->x_sind);
	BG_FREE(x->Vbeg);
	BG_FREE(x->Vtranspos);
	BG_FREE(x->Vamp);
	BG_FREE(x->Vlength);
	BG_FREE(x->Vpan);
	BG_FREE(x->Vdist);
	BG_FREE(x->Vloop);
	BG_FREE(x->Vloopstart);
	BG_FREE(x->Vloopend);
	BG_FREE(x->Vbuf);
	BG_FREE(x->envinc);
	BG_FREE(x->envind);
	BG_FREE(x->x_env);
	BG_FREE(x->Venv);
	BG_FREE(x->x_delay);
	BG_FREE(x->x_voiceOn);
	if (x->Vhp) {
		for (i = 0; i < NVOICES; i++)
			BG_FREE(x->Vhp[i]);
		BG_FREE(x->Vhp);
	}
}

//%%%%%%%%%%%%%%%%%%%%%%%%%%%%%% assist %%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%//

void bufGranul_assist(t_bufGranul *x, void *b, long m, long a, char *s)
{
	static const char *inlets[8] = {
		"(signal) trigger (zero-crossing), bang, messages",
		"(float/signal) begin (ms)",
		"(float/signal) transpos (1 = original pitch, <0 = backward)",
		"(float/signal) amp",
		"(float/signal) length (ms, <0 = envelope backward)",
		"(float/signal) pan (0..1)",
		"(float/signal) dist (0..1)",
		"(float/signal) sound buffer number",
	};

	if (m == ASSIST_INLET) {
		if (a >= 0 && a < 8)
			snprintf_zero(s, 256, "%s", inlets[a]);
	} else {
		if (a < x->x_nouts)
			snprintf_zero(s, 256, "(signal) Output %ld", a + 1);
		else
			snprintf_zero(s, 256, "info out (voices, buffers)");
	}
}

//%%%%%%%%%%%%%%%%%%%%%%%%%%%%%% messages %%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%//

void bufGranul_bang(t_bufGranul *x)
{
	x->x_askfor = 1;
}

// float inlets (proxy inlets 1..7)
void bufGranul_float(t_bufGranul *x, double f)
{
	long in = proxy_getinlet((t_object *)x);

	switch (in) {
		case 0:
			object_post((t_object *)x, "a float in the first inlet does nothing");
			break;
		case 1:
			x->x_begin = (f > 0.) ? f : 0.;
			break;
		case 2:
			x->x_transpos = f;
			break;
		case 3:
			x->x_amp = (f > 0.) ? f : 0.;
			break;
		case 4:
			if (f < 0) {
				x->x_length = (-f > MIN_LENGTH) ? -f : MIN_LENGTH;
				x->x_env_dir = -1;
			} else {
				x->x_length = (f > MIN_LENGTH) ? f : MIN_LENGTH;
				x->x_env_dir = 1;
			}
			break;
		case 5:
			x->x_pan = bg_fmod(f, 1.);
			break;
		case 6:
			x->x_dist = f;
			break;
		case 7:
			x->x_active_buf = ((int)f < 0 || (int)f >= NSBUF) ? 0 : (int)f;
			break;
	}
}

void bufGranul_int(t_bufGranul *x, long n)
{
	bufGranul_float(x, (double)n);
}

// grain <delay(ms)> <begin(ms)> <detune> <amp> <length(ms)> <pan> <dist> <buffer> <envbuffer>
// The grain is queued and created by the next signal vector.
// (the original wrote the voice arrays here while perform could be
// reading them, and indexed the envelope arrays with an unchecked number)
void bufGranul_grain(t_bufGranul *x, t_symbol *s, long ac, t_atom *av)
{
	double srms = x->x_sr * 0.001;
	t_bg_pending g;
	long head, next;

	if (ac < 9) {
		object_error((t_object *)x, "grain args are <delay(ms)> <begin(ms)> <detune> <amp> <length(ms)> <pan> <dist> <buffer> <envbuffer>");
		return;
	}

	g.delay    = atom2float(av, 0) * srms;
	g.begin    = atom2float(av, 1) * srms;
	g.transpos = atom2float(av, 2);
	g.amp      = atom2float(av, 3);
	g.length   = atom2float(av, 4) * srms;
	g.pan      = atom2float(av, 5);
	g.dist     = atom2float(av, 6);
	g.buf      = (int)atom2float(av, 7);
	g.env      = (int)atom2float(av, 8);

	critical_enter(0);
	head = x->x_pend_head;
	next = (head + 1) % NPENDING;
	if (next == __atomic_load_n(&x->x_pend_tail, __ATOMIC_ACQUIRE)) {
		critical_exit(0);
		return; // queue full: drop
	}
	x->x_pending[head] = g;
	__atomic_store_n(&x->x_pend_head, next, __ATOMIC_RELEASE);
	critical_exit(0);
}

void bufGranul_clear(t_bufGranul *x)
{
	int i;
	for (i = 0; i < NVOICES; i++)
		x->x_voiceOn[i] = 0;
}

// fade out every grain over one vector
void bufGranul_killall(t_bufGranul *x)
{
	int i;
	for (i = 0; i < NVOICES; i++)
		x->x_voiceOn[i] = (x->x_voiceOn[i]) ? 2 : 0;
}

void bufGranul_kill(t_bufGranul *x, long k)
{
	if (k >= 0 && k < NVOICES && x->x_voiceOn[k]) // (the original accepted k < 0)
		x->x_voiceOn[k] = 2;
}

void bufGranul_polymode(t_bufGranul *x, long k)
{
	x->x_poly_mode = (int)BG_SAT(k, 0, 3);
}

// (the original set n >= 512 to 256; voice 0 is never used, so 511 is the limit)
void bufGranul_nvoices(t_bufGranul *x, long n)
{
	n = (n > 0) ? n : 1;
	x->x_nvoices = (n < NVOICES) ? (int)n : NVOICES - 1;
}

void bufGranul_bchan_offset(t_bufGranul *x, long n)
{
	x->x_bchan_offset = (n > 0) ? n : 0;
}

void bufGranul_sinterp(t_bufGranul *x, long n)
{
	x->x_sinterp = (int)BG_SAT(n, 0, 2);
}

// loop <0|1>  or  loop <mode> <begin ms> <end ms>
void bufGranul_loop(t_bufGranul *x, t_symbol *s, long ac, t_atom *av)
{
	if (ac < 1) {
		object_error((t_object *)x, "loop <mode> [<begin> <end>]");
		return;
	}

	if (ac == 1 && (atom_gettype(av) == A_LONG || atom_gettype(av) == A_FLOAT)) {
		x->x_loop = (atom_getfloat(av) != 0);
		return;
	}

	if (ac == 3 && (atom_gettype(av) == A_LONG || atom_gettype(av) == A_FLOAT)) {
		if (atom_getfloat(av) != 0) {
			if ((atom_gettype(av + 1) != A_LONG && atom_gettype(av + 1) != A_FLOAT) ||
			    (atom_gettype(av + 2) != A_LONG && atom_gettype(av + 2) != A_FLOAT)) {
				object_error((t_object *)x, "loop: bad arguments");
				x->x_loop = 0;
				return;
			}
			x->x_loopstart = BG_MAX(atom_getfloat(av + 1), 0.);
			x->x_loopend = BG_MAX(atom_getfloat(av + 2), x->x_loopstart + MIN_LOOP_LENGTH);
			x->x_loop = 2;
		} else
			x->x_loop = 0;
	} else {
		x->x_loop = 0;
		object_error((t_object *)x, "loop <mode> [<begin> <end>]");
	}
}

void bufGranul_tellme(t_bufGranul *x)
{
	int i;

	post("  ");
	post("_______BufGranul~'s State_______");
	post("::global settings::");
	post("outputs : %ld", x->x_nouts);
	post("voices : %d", x->x_nvoices);
	post("________________________________");
	post("::sound buffers::");
	post("-- Active sound buffer : %d --", x->x_active_buf);
	post("-- Number of sound buffers : %d --", x->x_nbuffer);
	for (i = 0; i < x->x_nbuffer; i++) {
		if (x->x_buf_sym[i]) {
			post("   sound buffer~ %d name : %s", i, x->x_buf_sym[i]->s_name);
			if (x->x_buf_ref[i] && buffer_ref_exists(x->x_buf_ref[i])) {
				t_symbol *fn = buffer_getfilename(buffer_ref_getobject(x->x_buf_ref[i]));
				if (fn && fn->s_name[0])
					post("   sound buffer~ %d filename : %s", i, fn->s_name);
			}
		}
	}
	post("________________________________");
	post("::envelope buffers::");
	post("-- Active envelope buffer : %d --", x->x_active_env);
	post("-- Number of envelope buffers : %d --", x->x_nenvbuffer);
	for (i = 0; i < x->x_nenvbuffer; i++)
		if (x->x_env_sym[i])
			post("   envelope buffer~ %d name : %s", i, x->x_env_sym[i]->s_name);
	post("________________________________");

#ifdef PERF_DEBUG
	bufGranul_info(x, -1);
#endif
}

#ifdef PERF_DEBUG
void bufGranul_poll(t_bufGranul *x, long n)
{
	x->ask_poll = (n > 0) ? 1 : 0;
}

// n = 0: sound buffers, 1: envelope buffers, -1: both (only with [poll 1])
void bufGranul_info(t_bufGranul *x, long n)
{
	int i;
	t_atom list[5];

	if (!x->ask_poll)
		return;

	if (n == 0 || n == -1) {
		for (i = 0; i < x->x_nbuffer; i++) {
			t_buffer_obj *b = NULL;
			t_symbol *fn = NULL;
			double ms = 0.;

			if (x->x_buf_ref[i] && buffer_ref_exists(x->x_buf_ref[i]))
				b = buffer_ref_getobject(x->x_buf_ref[i]);
			if (b) {
				double bsr = buffer_getsamplerate(b);
				fn = buffer_getfilename(b);
				// (the original divided by 44.1 whatever the sample rate)
				ms = (bsr > 0) ? buffer_getframecount(b) * 1000. / bsr : 0.;
			}
			atom_setsym(list, gensym("buffer"));
			atom_setlong(list + 1, i);
			atom_setsym(list + 2, x->x_buf_sym[i] ? x->x_buf_sym[i] : gensym("unknown name"));
			atom_setsym(list + 3, (fn && fn->s_name[0]) ? fn : gensym("unknown filename"));
			atom_setfloat(list + 4, ms);
			outlet_list(x->info, NULL, 5, list);
		}
	}
	if (n == 1 || n == -1) {
		atom_setsym(list, gensym("active_env"));
		atom_setfloat(list + 1, x->x_active_env + 1);
		outlet_list(x->info, NULL, 2, list);

		for (i = 0; i < x->x_nenvbuffer; i++) {
			if (x->x_env_sym[i]) {
				atom_setsym(list, gensym("envbuffer"));
				atom_setlong(list + 1, i);
				atom_setsym(list + 2, x->x_env_sym[i]);
				outlet_list(x->info, NULL, 3, list);
			}
		}
	}
}

void bufGranul_qfn(t_bufGranul *x)
{
	t_atom a[2];
	atom_setsym(a, gensym("voices"));
	atom_setlong(a + 1, x->x_voices_active);
	outlet_list(x->info, NULL, 2, a);
}
#endif

//%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%% buffers %%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%//

// shared by set and setenv: parse [<#buffer>] <name>
static int bg_parse_set(t_bufGranul *x, const char *msg, int max, long ac, t_atom *av, int *num, t_symbol **s)
{
	if (ac == 2) {
		*num = (int)atom2float(av, 0);
		if (*num < 0 || *num >= max) {
			object_error((t_object *)x, "%s: <#buffer> out of range (0-%d)", msg, max - 1);
			return 0;
		}
		return (*s = atom2symbol(av, 1)) != NULL;
	}
	if (ac == 1) {
		*num = 0;
		return (*s = atom2symbol(av, 0)) != NULL;
	}
	object_error((t_object *)x, "%s <#buffer> <buffer name>", msg);
	return 0;
}

void bufGranul_set(t_bufGranul *x, t_symbol *msg, long ac, t_atom *av)
{
	int num;
	t_symbol *s;

	if (!bg_parse_set(x, "set", NSBUF, ac, av, &num, &s))
		return;

	x->x_buf_sym[num] = s;
	if (x->x_buf_ref[num])
		buffer_ref_set(x->x_buf_ref[num], s);
	else
		x->x_buf_ref[num] = buffer_ref_new((t_object *)x, s);
	if (x->x_nbuffer < num + 1)
		x->x_nbuffer = num + 1;

	if (buffer_ref_exists(x->x_buf_ref[num])) {
#ifdef PERF_DEBUG
		bufGranul_info(x, 0);
#endif
	} else
		object_error((t_object *)x, "no buffer~ %s", s->s_name);
}

void bufGranul_setenv(t_bufGranul *x, t_symbol *msg, long ac, t_atom *av)
{
	int num;
	t_symbol *s;

	if (!bg_parse_set(x, "setenv", NEBUF, ac, av, &num, &s))
		return;

	x->x_env_sym[num] = s;
	if (x->x_env_ref[num])
		buffer_ref_set(x->x_env_ref[num], s);
	else
		x->x_env_ref[num] = buffer_ref_new((t_object *)x, s);
	if (x->x_nenvbuffer < num + 1)
		x->x_nenvbuffer = num + 1;

	if (buffer_ref_exists(x->x_env_ref[num])) {
#ifdef PERF_DEBUG
		bufGranul_info(x, 1);
#endif
	} else
		object_error((t_object *)x, "no buffer~ %s", s->s_name);
}

void bufGranul_envbuffer(t_bufGranul *x, long n)
{
	x->x_active_env = (n < 0) ? 0 : ((n >= NEBUF) ? NEBUF - 1 : (int)n);
}

t_max_err bufGranul_notify(t_bufGranul *x, t_symbol *s, t_symbol *msg, void *sender, void *data)
{
	int i;
	for (i = 0; i < NSBUF; i++)
		if (x->x_buf_ref[i])
			buffer_ref_notify(x->x_buf_ref[i], s, msg, sender, data);
	for (i = 0; i < NEBUF; i++)
		if (x->x_env_ref[i])
			buffer_ref_notify(x->x_env_ref[i], s, msg, sender, data);
	return MAX_ERR_NONE;
}

static int buffer_check(t_bufGranul *x, int num)
{
	return (num < 0 || num >= NSBUF) ? 0 : num;
}

static int bufferenv_check(t_bufGranul *x, int num)
{
	if (num < 0 || num >= x->x_nenvbuffer)
		return 0;
	return x->x_env_samples[num] ? num : 0;
}

static float *bg_lock(t_buffer_ref *ref, t_buffer_obj **obj, long *frames, long *nch, double *sr)
{
	t_buffer_obj *b = ref ? buffer_ref_getobject(ref) : NULL;
	float *samples = b ? buffer_locksamples(b) : NULL;

	*obj = NULL;
	if (!samples)
		return NULL;
	*frames = (long)buffer_getframecount(b);
	if (*frames <= 0) {
		buffer_unlocksamples(b);
		return NULL;
	}
	*nch = BG_MAX((long)buffer_getchannelcount(b), 1);
	if (sr)
		*sr = buffer_getsamplerate(b);
	*obj = b;
	return samples;
}

// lock the sound and envelope buffers for this vector;
// returns 0 if sound buffer 0 or envelope buffer 0 is unusable
static int bufGranul_lockbuffers(t_bufGranul *x)
{
	int cpt;

	memset(x->x_buf_valid_index, 0, sizeof(x->x_buf_valid_index));

	for (cpt = 0; cpt < x->x_nbuffer; cpt++) {
		double bsr = 0.;
		x->x_buf_samples[cpt] = bg_lock(x->x_buf_ref[cpt], &x->x_buf_obj[cpt], &x->x_buf_frames[cpt],
		                                &x->x_buf_nchan[cpt], &bsr);
		if (x->x_buf_samples[cpt]) {
			x->x_buf_valid_index[cpt] = cpt;
			x->x_buf_sronsr[cpt] = (bsr > 0) ? bsr / x->x_sr : 1.;
		}
	}
	for (cpt = 0; cpt < x->x_nenvbuffer; cpt++)
		x->x_env_samples[cpt] = bg_lock(x->x_env_ref[cpt], &x->x_env_obj[cpt], &x->x_env_frames[cpt],
		                                &x->x_env_nchans[cpt], NULL);

	return x->x_buf_samples[0] && x->x_env_samples[0];
}

static void bufGranul_unlockbuffers(t_bufGranul *x)
{
	int cpt;
	for (cpt = 0; cpt < x->x_nbuffer; cpt++) {
		if (x->x_buf_obj[cpt])
			buffer_unlocksamples(x->x_buf_obj[cpt]);
		x->x_buf_obj[cpt] = NULL;
		x->x_buf_samples[cpt] = NULL;
	}
	for (cpt = 0; cpt < x->x_nenvbuffer; cpt++) {
		if (x->x_env_obj[cpt])
			buffer_unlocksamples(x->x_env_obj[cpt]);
		x->x_env_obj[cpt] = NULL;
		x->x_env_samples[cpt] = NULL;
	}
}

//%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%% voices %%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%//

// Find a voice for a new grain according to the polyphony mode.
// Returns 0 if none (voice 0 is never used).
static int bufGranul_poly_assign_voice(t_bufGranul *x)
{
	int freevoice = -1, curpoly = 0;
	int i;
	long actual_ind = 0, remain_ind = 0;
	int zombi_actual = -1, zombi_remain = -1, zombi_robin = -1;

	for (i = 0; i < NVOICES; i++) {
		if (x->x_voiceOn[i] == 1) {
			curpoly++;
			zombi_robin = i;
			if (actual_ind < x->x_ind[i]) {
				actual_ind = x->x_ind[i];
				zombi_actual = i;
			}
			if (remain_ind < x->x_remain_ind[i]) {
				remain_ind = x->x_remain_ind[i]; // (the original stored it in actual_ind)
				zombi_remain = i;
			}
		} else if (x->x_voiceOn[i] != 2) // not fading out
			freevoice = i;
	}

	if (freevoice <= 0)
		return 0;
	if (curpoly < x->x_nvoices)
		return freevoice;

	// (the original could kill an uninitialised voice number here)
	if (zombi_actual < 0)
		zombi_actual = zombi_robin;
	if (zombi_remain < 0)
		zombi_remain = zombi_robin;
	if (zombi_robin < 0)
		return 0;

	switch (x->x_poly_mode) {
		case 1: // round robin
			bufGranul_kill(x, zombi_robin);
			return freevoice;
		case 2: // the oldest grain
			bufGranul_kill(x, zombi_actual);
			return freevoice;
		case 3: // the grain with the longest tail
			bufGranul_kill(x, zombi_remain);
			return freevoice;
		default: // 0: wait
			return 0;
	}
}

// set up voice p; begin and length in samples (length sign = envelope direction)
static int bufGranul_setvoice(t_bufGranul *x, int p, double begin, double transpos, double amp,
                              double length, double pan, double dist, int buf, int env, int delay)
{
	double envframes;

	transpos = BG_SAT(bg_finite(transpos, 1.), -MAX_TRANSPOS, MAX_TRANSPOS);
	begin = BG_SAT(bg_finite(begin, 0.), -1e12, 1e12);
	length = bg_finite(length, 0.);
	// (grains of length 0 had an infinite envelope increment)
	if (!(fabs(length) >= 1.))
		return 0;

	env = bufferenv_check(x, env);
	envframes = (double)x->x_env_frames[env];

	x->x_sind[p] = x->Vbeg[p] = begin;
	x->Vtranspos[p] = transpos;
	x->Vamp[p] = bg_finite(amp, 0.);
	x->Vbuf[p] = buffer_check(x, buf);
	x->Venv[p] = env;
	x->Vlength[p] = BG_MIN(fabs(length), 1e12);
	// envelope read from 0 to frames-1 (or backward)
	// (with the float length inlet the original used frames: one sample past the end)
	if (length < 0) {
		x->envinc[p] = -(envframes - 1.) / x->Vlength[p];
		x->envind[p] = envframes - 1.;
	} else {
		x->envinc[p] = (envframes - 1.) / x->Vlength[p];
		x->envind[p] = 0.;
	}
	x->Vpan[p] = bg_fmod(bg_finite(pan, 0.), 1.);
	x->Vdist[p] = BG_SAT(bg_finite(dist, 1.), 0., 1.);
	x->Vloop[p] = x->x_loop;
	x->Vloopstart[p] = x->x_loopstart;
	x->Vloopend[p] = x->x_loopend;
	panner(x->Vhp[p], (int)x->x_nouts, x->Vpan[p], x->Vdist[p]);
	x->x_ind[p] = 0;
	x->x_remain_ind[p] = (long)x->Vlength[p];
	x->x_delay[p] = BG_MAX(delay, 0); // (a negative delay wrote before the output vector)
	x->x_voiceOn[p] = 1;
	return 1;
}

//%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%% DSP %%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%//

void bufGranul_dsp64(t_bufGranul *x, t_object *dsp64, short *count, double samplerate, long maxvectorsize, long flags)
{
	x->x_sr = samplerate;

	// signal connected to inlets 2..8
	x->x_in2con = count[1] > 0;
	x->x_in3con = count[2] > 0;
	x->x_in4con = count[3] > 0;
	x->x_in5con = count[4] > 0;
	x->x_in6con = count[5] > 0;
	x->x_in7con = count[6] > 0;
	x->x_in8con = count[7] > 0;

	object_method(dsp64, gensym("dsp_add64"), x, bufGranul_perform64, 0, NULL);
}

// envelope value at fixed-point index li (channel 1, clamped to the buffer)
static inline double env_read(const float *s, long nch, long frames, long base, long li, int interp,
                              const t_linear_interp *table)
{
	long idx = base + interp_get_int(li);
	long idx1;
	int t;

	if (idx < 0)
		idx = 0;
	else if (idx > frames - 1)
		idx = frames - 1;
	if (!interp)
		return s[idx * nch];
	idx1 = (idx + 1 > frames - 1) ? frames - 1 : idx + 1;
	t = (int)interp_get_table_index(li);
	return table[t].a * s[idx * nch] + table[t].b * s[idx1 * nch];
}

// windowed-sinc read at position pos (16 points).
// loop_length > 0: indexes wrap inside the loop, else they are clamped to the buffer.
static inline double sinc_read(t_bufGranul *x, const float *s, long nch, long chan, long frames,
                               double pos, double highpass_fact, long loop_start, long loop_length)
{
	const int sinc_phasei = SINC_TABLE_SIZE / 16;
	double fl = floor(pos);
	long iind = (long)fl;
	long fi = (long)((pos - fl) * (double)sinc_phasei);
	double val = 0.;
	int m;

	if (fi < 0)
		fi = 0;
	else if (fi > sinc_phasei - 1)
		fi = sinc_phasei - 1;

	for (m = -7; m < 9; m++) {
		long k = iind + m;
		long off = x_sinc_table_offset[m + 7] + fi;
		if (loop_length > 0)
			k = loop_start + bg_modl(k - loop_start, loop_length);
		else
			k = BG_SAT(k, 0, frames - 1); // (the original clamped to frames, one past the end)
		val += x->x_blackman_table[off] *
		       x->x_sinc_interp_table[(long)(8192 + highpass_fact * (8192 - off))] *
		       s[k * nch + chan];
	}
	return val;
}

void bufGranul_perform64(t_bufGranul *x, t_object *dsp64, double **ins, long numins, double **outs, long numouts, long sampleframes, long flags, void *userparam)
{
	double *in         = ins[0];
	double *t_begin    = ins[1];
	double *t_transpos = ins[2];
	double *t_amp      = ins[3];
	double *t_length   = ins[4];
	double *t_pan      = ins[5];
	double *t_dist     = ins[6];
	double *t_sndbuf   = ins[7];

	long n = sampleframes;
	const long N = sampleframes;
	long nouts = BG_MIN(x->x_nouts, numouts);
	double srms = x->x_sr * 0.001;
	double beginind = x->x_begin * srms;
	double lengthind = x->x_length * srms;
	const t_linear_interp *interp_table = x->x_linear_interp_table;
	double sigin, prevsigin;
	int force_trig = 0;
	int xn = 0, p, i, j, hp;
	int t_active_buf, t_active_env;
	int nact = 0;

	for (hp = 0; hp < numouts; hp++)
		memset(outs[hp], 0, N * sizeof(double));

	if (x->x_obj.z_disabled)
		return;

	if (!bufGranul_lockbuffers(x)) {
		// no usable sound buffer 0 or envelope buffer 0: no output,
		// grains wait (as in the original); queued grains are dropped
		x->x_pend_tail = __atomic_load_n(&x->x_pend_head, __ATOMIC_ACQUIRE);
		x->x_askfor = 0;
		bufGranul_unlockbuffers(x);
		return;
	}

	t_active_buf = buffer_check(x, x->x_active_buf);
	t_active_env = bufferenv_check(x, x->x_active_env);

	// grains queued by the "grain" message
	{
		long tail = x->x_pend_tail;
		long head = __atomic_load_n(&x->x_pend_head, __ATOMIC_ACQUIRE);
		while (tail != head) {
			t_bg_pending *g = &x->x_pending[tail];
			p = bufGranul_poly_assign_voice(x);
			if (p)
				bufGranul_setvoice(x, p, g->begin, g->transpos, g->amp, g->length, BG_MAX(g->pan, 0.),
				                   g->dist, g->buf, g->env, (int)BG_SAT(g->delay, -1e9, 1e9));
			tail = (tail + 1) % NPENDING;
		}
		__atomic_store_n(&x->x_pend_tail, tail, __ATOMIC_RELEASE);
	}

	//%%%%%%%%%% grain creation %%%%%%%%%%
	sigin = x->x_sigin;
	p = 1;

	// a bang forces a zero-crossing on the first sample
	// (the original wrote 1. into the input vector, which Max may share)
	if (x->x_askfor) {
		sigin = -1.;
		force_trig = 1;
		x->x_askfor = 0;
	}

	while (n-- && p) {
		prevsigin = sigin;
		sigin = (force_trig && xn == 0) ? 1. : in[xn];

		if (prevsigin <= 0 && sigin > 0) {
			p = bufGranul_poly_assign_voice(x);
			if (p) {
				double begin = x->x_in2con ? t_begin[xn] * srms : beginind;
				double transpos = x->x_in3con ? t_transpos[xn] : x->x_transpos;
				double amp = x->x_in4con ? t_amp[xn] : x->x_amp;
				double length = x->x_in5con ? t_length[xn] * srms : x->x_env_dir * lengthind;
				double pan = x->x_in6con ? t_pan[xn] : x->x_pan;
				double dist = x->x_in7con ? t_dist[xn] : x->x_dist;
				int buf = x->x_in8con ? (int)BG_SAT(bg_finite(t_sndbuf[xn], 0.), -1., (double)NSBUF) : t_active_buf;

				bufGranul_setvoice(x, p, begin, transpos, amp, length, pan, dist, buf, t_active_env, xn);
			}
		}
		xn++;
	}

	//%%%%%%%%%% DSP loop %%%%%%%%%%
	for (i = 0; i < NVOICES; i++) {
		long nech_process, nech_process_sat;
		int dsp_i_begin, dsp_i_end;
		int bufnum, env, killing;
		long bufframes, bufchan, chan;
		const float *bufs;
		const float *envs;
		long envframes, envnch;
		double finc, source_findex, target_findex, temp_sind;
		long base_lindex, lindex, lincr;
		long base_lindex_env, lindex_env, lincr_env;
		long loop_start = 0, loop_length = 0, loop_end;
		const double *vhp;
		double amp, gain_step, gain;

		if (!x->x_voiceOn[i])
			continue;
		nact++;

		if (x->x_delay[i] >= N) {
			x->x_delay[i] -= (int)N;
			continue;
		}

		killing = (x->x_voiceOn[i] == 2);
		nech_process = BG_MIN((N - x->x_delay[i]), x->x_remain_ind[i]);

		// the voice's sound buffer may have gone: buffer 0 is used
		bufnum = x->x_buf_valid_index[x->Vbuf[i]];
		bufframes = x->x_buf_frames[bufnum];
		bufs = x->x_buf_samples[bufnum];
		bufchan = x->x_buf_nchan[bufnum];
		chan = x->x_bchan_offset % bufchan;

		env = (int)x->Venv[i];
		if (env < 0 || env >= x->x_nenvbuffer || !x->x_env_samples[env])
			env = 0;
		envs = x->x_env_samples[env];
		envframes = x->x_env_frames[env];
		envnch = x->x_env_nchans[env];

		finc = x->Vtranspos[i] * x->x_buf_sronsr[bufnum];
		source_findex = x->x_sind[i];
		target_findex = source_findex + nech_process * finc;

		if (!x->Vloop[i]) {
			// outside the buffer: end of grain
			if (source_findex > bufframes || source_findex < 0) {
				x->x_voiceOn[i] = 0;
				continue;
			}
			if (target_findex > bufframes) {
				x->x_voiceOn[i] = 0;
				nech_process_sat = (long)(nech_process * (bufframes - source_findex) / (target_findex - source_findex));
			} else if (target_findex < 0) {
				x->x_voiceOn[i] = 0;
				nech_process_sat = (long)(nech_process * source_findex / (source_findex - target_findex));
			} else
				nech_process_sat = nech_process;
			temp_sind = source_findex;
		} else {
			nech_process_sat = nech_process;
			if (x->Vloop[i] == 2) {
				loop_start = (long)BG_SAT(bg_tolong(x->Vloopstart[i] * srms), 0, bufframes - 1);
				loop_end = (long)BG_SAT(bg_tolong(x->Vloopend[i] * srms), loop_start + 1, bufframes);
			} else {
				loop_start = 0;
				loop_end = bufframes;
			}
			loop_length = loop_end - loop_start;
			temp_sind = loop_start + bg_fmod(source_findex - loop_start, (double)loop_length);
		}

		dsp_i_begin = x->x_delay[i];
		dsp_i_end = x->x_delay[i] + (int)nech_process_sat;

		base_lindex = (long)temp_sind;
		lindex = interp_index_scale(temp_sind - (double)base_lindex);
		lincr = interp_index_scale(finc);

		base_lindex_env = (long)x->envind[i];
		lindex_env = interp_index_scale(x->envind[i] - (double)base_lindex_env);
		lincr_env = interp_index_scale(x->envinc[i]);
		x->envind[i] += nech_process_sat * x->envinc[i];

		vhp = x->Vhp[i];
		amp = x->Vamp[i];
		// killed voice: linear fade over the vector
		// (the original used a table of 4096 values: larger vectors overran it)
		gain_step = killing ? 1. / (double)N : 0.;
		gain = 1.;

		if (x->x_sinterp == 2) {
			double highpass_fact = (finc > 1.) ? 1. / finc : 1.;
			long norm_index = BG_SAT((long)(highpass_fact * SINC_TABLE_SIZE) - 1, 0, SINC_TABLE_SIZE - 1);
			double hp_norm = x->x_sinc_norm_table[norm_index];

			for (j = dsp_i_begin; j < dsp_i_end; j++) {
				double e, val;
				e = env_read(envs, envnch, envframes, base_lindex_env, lindex_env, 1, interp_table);
				lindex_env += lincr_env;
				val = sinc_read(x, bufs, bufchan, chan, bufframes, temp_sind, highpass_fact, loop_start, loop_length);
				temp_sind += finc;
				x->x_env[i] = e;
				val = e * val * amp * hp_norm * gain;
				gain -= gain_step;
				for (hp = 0; hp < nouts; hp++)
					outs[hp][j] += vhp[hp] * val;
			}
		} else {
			int interp = (x->x_sinterp == 1);
			for (j = dsp_i_begin; j < dsp_i_end; j++) {
				double e, val;
				long bi, bi1;

				e = env_read(envs, envnch, envframes, base_lindex_env, lindex_env, interp, interp_table);
				lindex_env += lincr_env;

				bi = base_lindex + interp_get_int(lindex);
				if (loop_length > 0) {
					// (the original did not wrap index+1, and the non-interpolated
					// loop used stale per-buffer loop points)
					bi = loop_start + bg_modl(bi - loop_start, loop_length);
					bi1 = (bi + 1 >= loop_start + loop_length) ? loop_start : bi + 1;
				} else {
					// (the original read index frames and frames+1 at the end)
					bi = BG_SAT(bi, 0, bufframes - 1);
					bi1 = (bi + 1 > bufframes - 1) ? bufframes - 1 : bi + 1;
				}
				if (interp) {
					int t = (int)interp_get_table_index(lindex);
					val = interp_table[t].a * bufs[bi * bufchan + chan] + interp_table[t].b * bufs[bi1 * bufchan + chan];
				} else
					val = bufs[bi * bufchan + chan];
				lindex += lincr;

				x->x_env[i] = e;
				val = e * val * amp * gain;
				gain -= gain_step;
				for (hp = 0; hp < nouts; hp++)
					outs[hp][j] += vhp[hp] * val;
			}
		}

		x->x_sind[i] = target_findex;
		x->x_ind[i] += nech_process_sat;
		if (((x->x_remain_ind[i] -= nech_process_sat) <= 0) || killing)
			x->x_voiceOn[i] = 0;
		x->x_delay[i] = 0;
	}

	bufGranul_unlockbuffers(x);
	x->x_sigin = sigin;

#ifdef PERF_DEBUG
	if (x->ask_poll) {
		x->x_voices_active = nact;
		qelem_set(x->x_qelem);
	}
#endif
}

//%%%%%%%%%%%%%%%%%%%%%%%%%%%%% spatialisation %%%%%%%%%%%%%%%%%%%%%%%%%%%%//

float spat(float x, float d, int n)
{
	float x1;

	x1 = fmodf(x, 1.0f);
	x1 = (x1 < 0.5f ? 0.5f - x1 : x1 - 0.5f); // abs(x - 0.5)
	x1 = (1 - (x1 * n * d));                  // linear
	x1 = (x1 < 0 ? 0 : x1);
	return powf(x1, 0.5f) * ((d / 2) + 0.5f); // sqrt, compensated for distance
}

float spat2(float x, float d)
{
	float x1;

	x1 = fmodf(x, 1.0f);
	x1 = (x1 < 0.5f ? 0.5f - x1 : x1 - 0.5f);
	x1 = (1 - (x1 * 2 * d));
	x1 = (x1 < 0 ? 0 : x1);
	return powf(x1 * ((d / 2) + 0.5f), 0.5f);
}

// Panning for n outputs (1..16), same speaker order as the original's
// hand-written cases: out[0] at teta+0.5, then going down, then back up.
void panner(double *out, int n, double teta, double d)
{
	double delta;
	int k, down, up;

	if (n <= 1) {
		out[0] = 1.; // original fell through to case 2 here (write past the array)
		return;
	}
	if (n == 2) {
		out[0] = spat2(teta + 0.5, d);
		out[1] = spat2(teta + 0.0, d);
		return;
	}

	delta = 1. / (double)n;
	down = n / 2;
	up = n - 1 - down;

	out[0] = spat(teta + 0.5, d, n);
	for (k = 1; k <= down; k++)
		out[k] = spat(teta + 0.5 - k * delta, d, n);
	for (k = 0; k < up; k++)
		out[down + 1 + k] = spat(teta + 0.5 + (up - k) * delta, d, n);
}

//%%%%%%%%%%%%%%%%%%%%%%%%%%%%% utilities %%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%//

static double atom2float(t_atom *av, int ind)
{
	switch (atom_gettype(av + ind)) {
		case A_FLOAT:
		case A_LONG:
			return atom_getfloat(av + ind);
		default:
			return 0.;
	}
}

static t_symbol *atom2symbol(t_atom *av, int ind)
{
	return (atom_gettype(av + ind) == A_SYM) ? atom_getsym(av + ind) : NULL;
}
