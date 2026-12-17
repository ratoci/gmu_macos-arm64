/************************************************************************
 *
 *                      >>>>>>> LIVEGRANUL~ <<<<<<<
 *
 *          live granulation: the input signal is recorded into an
 *          internal circular buffer and grains are read from it,
 *          multi-buffer external envelope,
 *          float and/or signal control
 *
 *          GMEM 2002-2006
 *          Laurent Pottier / Loic Kessous / Charles Bascou / Leopold Frey
 *
 * -----------------------------------------------------------------------
 *
 * 2026 port to the current Max SDK (max-sdk-base, CMake, universal
 * arm64 + x86_64). See README.md for the list of changes.
 * The DSP algorithm (circular record buffer, fixed-point interpolated
 * read, delay/length constraints, panner) is unchanged.
 *
 ************************************************************************/

#include "ext.h"
#include "ext_obex.h"
#include "ext_buffer.h"
#include "ext_critical.h"
#include "z_dsp.h"

#include <math.h>
#include <string.h>

#define NVOICES  4096  // maximum number of voices
#define NEBUF    64    // maximum number of envelope buffers
#define MAXOUTS  16    // the panner handles 1..16 outputs
#define NPENDING 256   // grain messages queued between two signal vectors

#define MIN_LENGTH 0.1 // minimum grain length (ms) for the float inlet

#define MIN_BUF_FRAMES 22050
#define MAX_BUF_FRAMES 4410000
#define MAX_LENGTH     4646000 // "no constraint" grain length (samples)
#define MAX_TRANSPOS   10000.  // keeps the fixed-point read index in range

#define LG_MIN(a, b) (((a) < (b)) ? (a) : (b))
#define LG_MAX(a, b) (((a) > (b)) ? (a) : (b))
#define LG_SAT(a, lo, hi) (((a) < (lo)) ? (lo) : (((a) > (hi)) ? (hi) : (a)))

// "saturating add" of the original: below min, the minimum is added
#define LG_SATADD(a, lo, hi) (((a) < (lo)) ? (a) + (lo) : (((a) > (hi)) ? (hi) : (a)))

// INTERPOLATION TRICK
// Read indexes are kept as fixed-point longs: FRAC_BITS bits of fraction,
// of which the top TABLE_BITS select a precomputed (1-f, f) pair.

#define TABLE_BITS 10
#define TABLE_SIZE (1 << TABLE_BITS)
#define LOST_BITS  6
#define FRAC_BITS  (TABLE_BITS + LOST_BITS)
#define FRAC_SIZE  (1 << FRAC_BITS)

typedef struct linear_interp
{
	float a;
	float b;
} t_linear_interp;

#define interp_index_scale(f)     ((long)((f) * FRAC_SIZE))
#define interp_get_int(i)         ((i) >> FRAC_BITS)
#define interp_get_table_index(i) (((i) >> LOST_BITS) & (TABLE_SIZE - 1))

// PERF_DEBUG adds an info outlet (rightmost). With [poll 1] it reports
// the active voice count and the envelope buffer state.
#define PERF_DEBUG 1

// a grain requested by the "grain" message, created by the next perform
typedef struct _lg_pending
{
	double offset;  // trigger offset in samples (from the next vector)
	double delay;   // read delay in samples
	double transpos;
	double amp;
	double length;  // ms, sign = envelope direction
	double pan;
	double dist;
	int    env;
} t_lg_pending;

static t_class *liveGranul_class = NULL;

typedef struct _liveGranul
{
	t_pxobject x_obj;

	// RECORD BUFFER (internal, circular)
	long    x_buf_frames;     // size of the record buffer
	double *x_buf_samples;    // record buffer
	long    x_buf_recpt;      // write position
	long    x_buf_recpt_pad;  // write position while frozen (pad)

	int  x_freeze;
	long x_freeze_pad;        // samples still recorded after freeze
	long x_freeze_pad_curr;   // samples recorded since freeze

	// ENVELOPE BUFFERS
	t_buffer_ref *x_env_ref[NEBUF];     // reference to each envelope buffer~
	t_symbol     *x_env_sym[NEBUF];     // buffer~ names
	long          x_env_frames[NEBUF];  // frame count (updated each vector)
	long          x_env_nchans[NEBUF];  // channel count (only channel 1 is read)
	float        *x_env_samples[NEBUF]; // locked samples (valid during perform only)
	t_buffer_obj *x_env_obj[NEBUF];     // locked buffer objects (perform only)
	int           x_nenvbuffer;         // number of envelope buffers
	int           x_active_env;         // envelope buffer used by new grains

	// PARAMETERS
	int  x_nvoices;       // polyphony (+1: voice 0 is never used)
	int  x_sinterp;       // linear interpolation on/off
	long x_nouts;         // number of signal outputs (1..16)
	int  x_constr_type;   // 1: delay is constrained, 0: length is constrained

	// NON-SIGNAL GRAINS
	int    x_askfor;      // a bang asked for a grain
	double x_begin, x_transpos, x_amp, x_pan, x_length, x_dist;
	int    x_env_dir;     // envelope read direction for the float length

	// "grain" message queue (single producer under a critical section,
	// single consumer in perform)
	t_lg_pending x_pending[NPENDING];
	volatile long x_pend_head;  // written by the producer
	volatile long x_pend_tail;  // written by perform

	// VOICES
	long   *x_ind;        // samples computed for each voice
	long   *x_remain_ind; // samples still to compute
	double *x_sind;       // current read index in the record buffer
	double *Vbeg;
	double *Vtranspos, *Vamp, *Vlength, *Vpan, *Vdist;
	double *envinc;       // envelope increment per sample
	double *envind;       // envelope start index
	double *x_env;        // current envelope value
	int    *Venv;         // envelope buffer number for each voice
	int    *x_delay;      // trigger delay inside the vector
	int    *x_voiceOn;    // voice active
	double **Vhp;         // output gains for each voice [NVOICES][MAXOUTS]

	t_linear_interp *x_linear_interp_table;

	// DSP
	double x_sr;
	short  x_in2con, x_in3con, x_in4con, x_in5con, x_in6con, x_in7con;
	double x_sigin;       // last trigger sample (zero-crossing detection)

#ifdef PERF_DEBUG
	int    ask_poll;
	void  *info;
	long   x_voices_active; // written in perform, output by the qelem
	void  *x_qelem;
#endif
} t_liveGranul;

//%%%%%%%%%%%%%%%%%%%%%%%%%% prototypes %%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%//

void *liveGranul_new(t_symbol *s, long ac, t_atom *av);
void  liveGranul_free(t_liveGranul *x);
int   liveGranul_alloc(t_liveGranul *x);
void  liveGranul_desalloc(t_liveGranul *x);

void liveGranul_setenv(t_liveGranul *x, t_symbol *msg, long ac, t_atom *av);
void liveGranul_envbuffer(t_liveGranul *x, long n);
t_max_err liveGranul_notify(t_liveGranul *x, t_symbol *s, t_symbol *msg, void *sender, void *data);

void liveGranul_bang(t_liveGranul *x);
void liveGranul_float(t_liveGranul *x, double f);
void liveGranul_int(t_liveGranul *x, long n);
void liveGranul_grain(t_liveGranul *x, t_symbol *s, long ac, t_atom *av);

void liveGranul_sinterp(t_liveGranul *x, long n);
void liveGranul_clear(t_liveGranul *x);
void liveGranul_nvoices(t_liveGranul *x, long n);
void liveGranul_tellme(t_liveGranul *x);
void liveGranul_freeze(t_liveGranul *x, long n);
void liveGranul_constr(t_liveGranul *x, long n);

float spat(float x, float d, int n);
float spat2(float x, float d);
void  panner(double *out, int n, double teta, double d);

void liveGranul_assist(t_liveGranul *x, void *b, long m, long a, char *s);

void liveGranul_dsp64(t_liveGranul *x, t_object *dsp64, short *count, double samplerate, long maxvectorsize, long flags);
void liveGranul_perform64(t_liveGranul *x, t_object *dsp64, double **ins, long numins, double **outs, long numouts, long sampleframes, long flags, void *userparam);

static double    atom2float(t_atom *av, int ind);
static t_symbol *atom2symbol(t_atom *av, int ind);

#ifdef PERF_DEBUG
void liveGranul_poll(t_liveGranul *x, long n);
void liveGranul_info(t_liveGranul *x, long n);
void liveGranul_qfn(t_liveGranul *x);
#endif

//%%%%%%%%%%%%%%%%%%%%%%%%%%%%%% helpers %%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%//

// floor modulo for doubles, result in [0, mod)
static double lg_fmod(double val, double mod)
{
	double r = fmod(val, mod);
	if (r < 0.)
		r += mod;
	if (r >= mod) // -tiny + mod can round to mod
		r = 0.;
	return r;
}

// floor modulo for longs, result in [0, mod)
// (the original MODI macro returned mod for negative multiples of mod)
static inline long lg_modl(long val, long mod)
{
	long r = val % mod;
	return (r < 0) ? r + mod : r;
}

// non-finite -> def
static double lg_finite(double v, double def)
{
	return (v == v && v - v == 0.) ? v : def;
}

// double -> long without overflow (NaN -> 0)
static long lg_tolong(double v)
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
	t_class *c = class_new("liveGranul~", (method)liveGranul_new, (method)liveGranul_free,
	                       sizeof(t_liveGranul), (method)NULL, A_GIMME, 0);

	class_addmethod(c, (method)liveGranul_setenv,    "setenv",     A_GIMME, 0);
	class_addmethod(c, (method)liveGranul_envbuffer, "envbuffer",  A_LONG, 0);
	class_addmethod(c, (method)liveGranul_freeze,    "freeze",     A_LONG, 0);
	class_addmethod(c, (method)liveGranul_constr,    "constraint", A_LONG, 0);
	class_addmethod(c, (method)liveGranul_nvoices,   "nvoices",    A_LONG, 0);
	class_addmethod(c, (method)liveGranul_tellme,    "tellme",     0);
	class_addmethod(c, (method)liveGranul_bang,      "bang",       0);
	class_addmethod(c, (method)liveGranul_grain,     "grain",      A_GIMME, 0);
	class_addmethod(c, (method)liveGranul_float,     "float",      A_FLOAT, 0);
	class_addmethod(c, (method)liveGranul_int,       "int",        A_LONG, 0);
	class_addmethod(c, (method)liveGranul_sinterp,   "sinterp",    A_LONG, 0);
	class_addmethod(c, (method)liveGranul_clear,     "clear",      0);
	class_addmethod(c, (method)liveGranul_clear,     "panic",      0);
	class_addmethod(c, (method)liveGranul_assist,    "assist",     A_CANT, 0);
	class_addmethod(c, (method)liveGranul_dsp64,     "dsp64",      A_CANT, 0);
	class_addmethod(c, (method)liveGranul_notify,    "notify",     A_CANT, 0);
#ifdef PERF_DEBUG
	class_addmethod(c, (method)liveGranul_poll,      "poll",       A_LONG, 0);
	class_addmethod(c, (method)liveGranul_info,      "info",       A_LONG, 0);
#endif

	class_dspinit(c);
	class_register(CLASS_BOX, c);
	liveGranul_class = c;
}

//%%%%%%%%%%%%%%%%%%%%%%%%%%%%%% new / free %%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%//

void *liveGranul_new(t_symbol *s, long ac, t_atom *av)
{
	int i, j;
	int got_env = 0;
	double size_ms = -1.;
	t_liveGranul *x = (t_liveGranul *)object_alloc(liveGranul_class);

	if (!x)
		return NULL;

	// 8 inlets: input, trigger, delay, transpos, amp, length, pan, dist
	dsp_setup((t_pxobject *)x, 8);
	// perform zeroes the outputs before it reads the inputs
	x->x_obj.z_misc |= Z_NO_INPLACE;

	x->x_sr = sys_getsr();
	if (x->x_sr <= 0)
		x->x_sr = 44100.;
	x->x_nouts = 2;

	// arguments: [env buffer name] [number of outputs] [record buffer size in ms]
	for (j = 0; j < ac; j++) {
		switch (atom_gettype(av + j)) {
			case A_LONG:
				x->x_nouts = (long)atom_getlong(av + j);
				break;
			case A_SYM:
				// the original stored the name at the argument's position,
				// then cleared every slot but 0: only a first argument worked
				if (!got_env) {
					x->x_env_sym[0] = atom_getsym(av + j);
					got_env = 1;
				}
				break;
			case A_FLOAT:
				size_ms = atom_getfloat(av + j);
				break;
		}
	}

	if (size_ms > 0.) {
		x->x_buf_frames = lg_tolong(size_ms * x->x_sr / 1000.);
		x->x_buf_frames = LG_SAT(x->x_buf_frames, MIN_BUF_FRAMES, MAX_BUF_FRAMES);
		object_post((t_object *)x, "record buffer size %.1f ms", x->x_buf_frames * 1000. / x->x_sr);
	} else {
		x->x_buf_frames = lg_tolong(10. * x->x_sr); // 10 s
		x->x_buf_frames = LG_SAT(x->x_buf_frames, MIN_BUF_FRAMES, MAX_BUF_FRAMES);
	}

	x->x_nouts = LG_SAT(x->x_nouts, 1, MAXOUTS);

#ifdef PERF_DEBUG
	x->info = outlet_new((t_object *)x, NULL);
	x->x_qelem = qelem_new(x, (method)liveGranul_qfn);
#endif
	for (i = 0; i < x->x_nouts; i++)
		outlet_new((t_object *)x, "signal");

	if (!liveGranul_alloc(x)) {
		object_error((t_object *)x, "not enough memory to instantiate");
		object_free(x);
		return NULL;
	}

	if (x->x_env_sym[0])
		x->x_env_ref[0] = buffer_ref_new((t_object *)x, x->x_env_sym[0]);

	x->x_nvoices = 64;
	x->x_askfor = 0;
	x->x_begin = 0;
	x->x_transpos = 1.0;
	x->x_amp = 1.0;
	x->x_length = 100;
	x->x_sinterp = 1;
	x->x_freeze = 0;
	x->x_constr_type = 1;
	x->x_pan = 0.; // the original wrote 1/(n*2) in integer arithmetic, which is 0
	x->x_dist = 1;
	x->x_env_dir = 1;
	x->x_nenvbuffer = 1;
	x->x_active_env = 0;

	for (i = 0; i < NEBUF; i++)
		x->x_env_frames[i] = 0;
	for (i = 0; i < NVOICES; i++) {
		x->x_ind[i] = -1;
		x->x_voiceOn[i] = 0;
	}

	for (i = 0; i < TABLE_SIZE; i++) {
		float f = (float)i / TABLE_SIZE; // 0..1
		x->x_linear_interp_table[i].a = 1 - f;
		x->x_linear_interp_table[i].b = f;
	}

	return x;
}

void liveGranul_free(t_liveGranul *x)
{
	int i;

	dsp_free((t_pxobject *)x); // stop DSP first
#ifdef PERF_DEBUG
	if (x->x_qelem)
		qelem_free(x->x_qelem);
#endif
	for (i = 0; i < NEBUF; i++)
		if (x->x_env_ref[i])
			object_free(x->x_env_ref[i]);
	liveGranul_desalloc(x);
}

#define LG_ALLOC(ptr, type, n) \
	if (!((ptr) = (type *)sysmem_newptrclear((n) * sizeof(type)))) return 0;

int liveGranul_alloc(t_liveGranul *x)
{
	int i;

	LG_ALLOC(x->x_buf_samples, double, x->x_buf_frames);
	LG_ALLOC(x->x_linear_interp_table, t_linear_interp, TABLE_SIZE);
	LG_ALLOC(x->x_ind, long, NVOICES);
	LG_ALLOC(x->x_remain_ind, long, NVOICES);
	LG_ALLOC(x->x_sind, double, NVOICES);
	LG_ALLOC(x->Vbeg, double, NVOICES);
	LG_ALLOC(x->Vtranspos, double, NVOICES);
	LG_ALLOC(x->Vamp, double, NVOICES);
	LG_ALLOC(x->Vlength, double, NVOICES);
	LG_ALLOC(x->Vpan, double, NVOICES);
	LG_ALLOC(x->Vdist, double, NVOICES);
	LG_ALLOC(x->envinc, double, NVOICES);
	LG_ALLOC(x->envind, double, NVOICES);
	LG_ALLOC(x->x_env, double, NVOICES);
	LG_ALLOC(x->Venv, int, NVOICES);
	LG_ALLOC(x->x_delay, int, NVOICES);
	LG_ALLOC(x->x_voiceOn, int, NVOICES);
	LG_ALLOC(x->Vhp, double *, NVOICES);
	for (i = 0; i < NVOICES; i++)
		LG_ALLOC(x->Vhp[i], double, MAXOUTS);
	return 1;
}

#define LG_FREE(ptr) \
	if (ptr) { sysmem_freeptr(ptr); (ptr) = NULL; }

// (the original freed Vhp with the wrong count and size, and never freed x_hp)
void liveGranul_desalloc(t_liveGranul *x)
{
	int i;

	LG_FREE(x->x_buf_samples);
	LG_FREE(x->x_linear_interp_table);
	LG_FREE(x->x_ind);
	LG_FREE(x->x_remain_ind);
	LG_FREE(x->x_sind);
	LG_FREE(x->Vbeg);
	LG_FREE(x->Vtranspos);
	LG_FREE(x->Vamp);
	LG_FREE(x->Vlength);
	LG_FREE(x->Vpan);
	LG_FREE(x->Vdist);
	LG_FREE(x->envinc);
	LG_FREE(x->envind);
	LG_FREE(x->x_env);
	LG_FREE(x->Venv);
	LG_FREE(x->x_delay);
	LG_FREE(x->x_voiceOn);
	if (x->Vhp) {
		for (i = 0; i < NVOICES; i++)
			LG_FREE(x->Vhp[i]);
		LG_FREE(x->Vhp);
	}
}

//%%%%%%%%%%%%%%%%%%%%%%%%%%%%%% assist %%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%//

void liveGranul_assist(t_liveGranul *x, void *b, long m, long a, char *s)
{
	static const char *inlets[8] = {
		"(signal) Input to record",
		"(signal) trigger (zero-crossing), bang, messages",
		"(float/signal) delay (ms)",
		"(float/signal) transpos (1 = original pitch, <0 = backward)",
		"(float/signal) amp",
		"(float/signal) length (ms, <0 = envelope backward)",
		"(float/signal) pan (0..1)",
		"(float/signal) dist (0..1)",
	};

	if (m == ASSIST_INLET) {
		if (a >= 0 && a < 8)
			snprintf_zero(s, 256, "%s", inlets[a]);
	} else {
		if (a < x->x_nouts)
			snprintf_zero(s, 256, "(signal) Output %ld", a + 1);
		else
			snprintf_zero(s, 256, "info out (voices, envelope buffers)");
	}
}

//%%%%%%%%%%%%%%%%%%%%%%%%%%%%%% messages %%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%//

// bang: one grain at the start of the next vector
void liveGranul_bang(t_liveGranul *x)
{
	x->x_askfor = 1;
}

// float inlets (proxy inlets 2..7)
void liveGranul_float(t_liveGranul *x, double f)
{
	long in = proxy_getinlet((t_object *)x);

	switch (in) {
		case 1:
			object_post((t_object *)x, "a float in the trigger inlet does nothing");
			break;
		case 2:
			x->x_begin = (f > 0.) ? f : 0.;
			break;
		case 3:
			x->x_transpos = f;
			break;
		case 4:
			x->x_amp = (f > 0.) ? f : 0.;
			break;
		case 5:
			if (f < 0) {
				x->x_length = (-f > MIN_LENGTH) ? -f : MIN_LENGTH;
				x->x_env_dir = -1;
			} else {
				x->x_length = (f > MIN_LENGTH) ? f : MIN_LENGTH;
				x->x_env_dir = 1;
			}
			break;
		case 6:
			x->x_pan = f;
			break;
		case 7:
			x->x_dist = f;
			break;
	}
}

void liveGranul_int(t_liveGranul *x, long n)
{
	liveGranul_float(x, (double)n);
}

// grain <offset ms> <delay ms> <detune> <amp> <length ms> <pan> <dist> <envbuffer>
// The grain is queued and created by the next signal vector.
// (the original wrote the voice arrays here while perform could be reading
// them, and indexed x_env_frames[] with the unchecked envbuffer number)
void liveGranul_grain(t_liveGranul *x, t_symbol *s, long ac, t_atom *av)
{
	double srms = x->x_sr * 0.001;
	t_lg_pending g;
	long head, next;

	if (ac < 8) {
		object_error((t_object *)x, "grain args are <offset(ms)> <delay(ms)> <detune> <amp> <length(ms)> <pan> <dist> <envbuffer>");
		return;
	}

	g.offset   = atom2float(av, 0) * srms;
	g.delay    = atom2float(av, 1) * srms;
	g.transpos = atom2float(av, 2);
	g.amp      = atom2float(av, 3);
	g.length   = atom2float(av, 4);
	g.pan      = atom2float(av, 5);
	g.dist     = atom2float(av, 6);
	g.env      = (int)atom2float(av, 7);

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

void liveGranul_clear(t_liveGranul *x)
{
	int i;
	for (i = 0; i < NVOICES; i++)
		x->x_voiceOn[i] = 0;
}

void liveGranul_nvoices(t_liveGranul *x, long n)
{
	n = (n > 0) ? n : 1;
	x->x_nvoices = (n < NVOICES) ? (int)n + 1 : NVOICES;
}

void liveGranul_sinterp(t_liveGranul *x, long n)
{
	x->x_sinterp = n ? 1 : 0;
}

// freeze 1: stop recording (after a short pad); freeze 0: record again
// (the original toggled: "freeze 1" twice also unfroze)
void liveGranul_freeze(t_liveGranul *x, long n)
{
	if (n > 0 && !x->x_freeze) {
		x->x_freeze_pad = 44100 / 4;
		x->x_freeze_pad_curr = 0;
		x->x_buf_recpt_pad = x->x_buf_recpt;
		x->x_freeze = 1;
	} else if (n <= 0 && x->x_freeze) {
		x->x_freeze = 0;
		x->x_buf_recpt = x->x_buf_recpt_pad;
	}
}

void liveGranul_constr(t_liveGranul *x, long n)
{
	x->x_constr_type = n ? 1 : 0;
}

void liveGranul_tellme(t_liveGranul *x)
{
	int i;

	post("  ");
	post("_______liveGranul~'s State_______");
	post("::global settings::");
	post("outputs : %ld", x->x_nouts);
	post("voices : %d", x->x_nvoices - 1);
	post("record buffer : %ld samples (%.1f ms)", x->x_buf_frames, x->x_buf_frames * 1000. / x->x_sr);
	post("freeze : %d, constraint : %s", x->x_freeze, x->x_constr_type ? "delay" : "length");
	post("________________________________");
	post("::envelope buffers::");
	post("-- Active envelope buffer : %d --", x->x_active_env);
	post("-- Number of envelope buffers : %d --", x->x_nenvbuffer);
	for (i = 0; i < x->x_nenvbuffer; i++)
		if (x->x_env_sym[i])
			post("   envelope buffer~ %d name : %s", i, x->x_env_sym[i]->s_name);
	post("________________________________");

#ifdef PERF_DEBUG
	liveGranul_info(x, -1);
#endif
}

#ifdef PERF_DEBUG
void liveGranul_poll(t_liveGranul *x, long n)
{
	x->ask_poll = (n > 0) ? 1 : 0;
}

// n = 1 or -1: envelope buffer infos (only with [poll 1])
void liveGranul_info(t_liveGranul *x, long n)
{
	int i;
	t_atom list[3];

	if (!x->ask_poll)
		return;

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

// voice count, output from the main thread (perform only sets the qelem)
void liveGranul_qfn(t_liveGranul *x)
{
	t_atom a[2];
	atom_setsym(a, gensym("voices"));
	atom_setlong(a + 1, x->x_voices_active);
	outlet_list(x->info, NULL, 2, a);
}
#endif

//%%%%%%%%%%%%%%%%%%%%%%%%%%% envelope buffers %%%%%%%%%%%%%%%%%%%%%%%%%%//

// setenv <buffer name>  or  setenv <#buffer> <buffer name>
void liveGranul_setenv(t_liveGranul *x, t_symbol *msg, long ac, t_atom *av)
{
	int num;
	t_symbol *s;

	if (ac == 2) {
		num = (int)atom2float(av, 0);
		if (num < 0 || num >= NEBUF) {
			object_error((t_object *)x, "<#buffer> out of range (0-%d)", NEBUF - 1);
			return;
		}
		if (!(s = atom2symbol(av, 1)))
			return;
	} else if (ac == 1) {
		if (!(s = atom2symbol(av, 0)))
			return;
		num = 0;
	} else {
		object_error((t_object *)x, "setenv <#buffer> <buffer name>");
		return;
	}

	x->x_env_sym[num] = s;
	if (x->x_env_ref[num])
		buffer_ref_set(x->x_env_ref[num], s);
	else
		x->x_env_ref[num] = buffer_ref_new((t_object *)x, s);

	if (x->x_nenvbuffer < num + 1)
		x->x_nenvbuffer = num + 1;

	if (buffer_ref_exists(x->x_env_ref[num])) {
		t_buffer_obj *b = buffer_ref_getobject(x->x_env_ref[num]);
		x->x_env_frames[num] = (long)buffer_getframecount(b);
#ifdef PERF_DEBUG
		liveGranul_info(x, 1);
#endif
	} else {
		object_error((t_object *)x, "no buffer~ %s", s->s_name);
	}
}

void liveGranul_envbuffer(t_liveGranul *x, long n)
{
	x->x_active_env = (n < 0) ? 0 : ((n >= NEBUF) ? NEBUF - 1 : (int)n);
}

t_max_err liveGranul_notify(t_liveGranul *x, t_symbol *s, t_symbol *msg, void *sender, void *data)
{
	int i;
	for (i = 0; i < NEBUF; i++)
		if (x->x_env_ref[i])
			buffer_ref_notify(x->x_env_ref[i], s, msg, sender, data);
	return MAX_ERR_NONE;
}

// envelope buffer usable during this vector? else buffer 0
static int bufferenv_check(t_liveGranul *x, int num)
{
	if (num < 0 || num >= x->x_nenvbuffer)
		return 0;
	return x->x_env_samples[num] ? num : 0;
}

// lock all envelope buffers for this vector; returns 0 if buffer 0 is unusable
static int liveGranul_lockbuffers(t_liveGranul *x)
{
	int cpt;

	for (cpt = 0; cpt < x->x_nenvbuffer; cpt++) {
		t_buffer_obj *b = NULL;
		float *samples = NULL;

		x->x_env_obj[cpt] = NULL;
		x->x_env_samples[cpt] = NULL;

		if (x->x_env_ref[cpt])
			b = buffer_ref_getobject(x->x_env_ref[cpt]);
		if (b)
			samples = buffer_locksamples(b);
		if (samples) {
			long frames = (long)buffer_getframecount(b);
			if (frames > 0) {
				x->x_env_obj[cpt] = b;
				x->x_env_samples[cpt] = samples;
				x->x_env_frames[cpt] = frames;
				x->x_env_nchans[cpt] = LG_MAX((long)buffer_getchannelcount(b), 1);
			} else {
				buffer_unlocksamples(b);
			}
		}
	}
	return x->x_env_samples[0] != NULL;
}

static void liveGranul_unlockbuffers(t_liveGranul *x)
{
	int cpt;
	for (cpt = 0; cpt < x->x_nenvbuffer; cpt++) {
		if (x->x_env_obj[cpt]) {
			buffer_unlocksamples(x->x_env_obj[cpt]);
			x->x_env_obj[cpt] = NULL;
			x->x_env_samples[cpt] = NULL;
		}
	}
}

//%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%% grains %%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%//

// Set up voice p. delay and lenabs are in samples, length's sign gives the
// envelope direction. back is how many samples before the write position
// the trigger happened. Returns 0 (voice left off) if the grain is empty.
static int liveGranul_setvoice(t_liveGranul *x, int p, double delay, double mindelay_offset,
                               double transpos, double amp, double length, double pan,
                               double dist, int env, int trig, long back)
{
	long bufframes = x->x_buf_frames;
	double lenabs;
	double mindelay = 0., maxdelay = bufframes - 1, maxlength = MAX_LENGTH;
	double begin, vlength, envframes;

	// NaN or huge values from a signal inlet would overflow the
	// fixed-point read indexes
	transpos = LG_SAT(lg_finite(transpos, 1.), -MAX_TRANSPOS, MAX_TRANSPOS);
	amp = lg_finite(amp, 0.);
	pan = lg_finite(pan, 0.);
	dist = lg_finite(dist, 1.);
	delay = lg_finite(delay, 0.);
	length = lg_finite(length, 0.);
	lenabs = fabs(length);

	env = bufferenv_check(x, env);
	envframes = (double)x->x_env_frames[env];

	// delay / length constraints so that a grain never reads past the
	// write position (or the frozen region)
	if (x->x_constr_type) {
		if (!x->x_freeze || x->x_freeze_pad) {
			if (transpos != 1.) {
				if (transpos > 1.)
					mindelay = (transpos - 1.) * lenabs - x->x_freeze_pad_curr;
				else
					maxdelay = bufframes - x->x_freeze_pad_curr + (transpos - 1.) * lenabs;
			}
		} else {
			if (transpos > 0.)
				mindelay = transpos * lenabs - x->x_freeze_pad_curr;
			else
				maxdelay = bufframes - x->x_freeze_pad_curr + transpos * lenabs;
		}
	} else {
		if (!x->x_freeze || x->x_freeze_pad) {
			if (transpos > 1.)
				maxlength = (delay + x->x_freeze_pad_curr) / (transpos - 1.);
			else if (transpos < 1.)
				maxlength = -(bufframes - delay - x->x_freeze_pad_curr) / (transpos - 1.);
		} else {
			// transpos 0 reads a single point: no limit
			// (the original divided by zero)
			if (transpos > 0.)
				maxlength = (delay + x->x_freeze_pad_curr) / transpos;
			else if (transpos < 0.)
				maxlength = -(bufframes - delay - x->x_freeze_pad_curr) / transpos;
		}
	}

	mindelay -= mindelay_offset;

	vlength = LG_MIN(lenabs, maxlength);
	vlength = LG_MIN(vlength, (double)MAX_LENGTH);
	// (the original started grains of length 0 or negative, with an
	// infinite envelope increment)
	if (!(vlength >= 1.))
		return 0;

	delay = LG_SATADD(delay, mindelay, maxdelay);
	begin = (double)x->x_buf_recpt - delay - (double)((1 - x->x_freeze) * back);

	x->Vtranspos[p] = transpos;
	x->Vamp[p] = amp;
	x->Venv[p] = env;
	x->Vlength[p] = vlength;
	// envelope read from 0 to frames-1 (or backward)
	// (the float-length case used frames, reading one sample past the end)
	if (length < 0) {
		x->envinc[p] = -(envframes - 1.) / vlength;
		x->envind[p] = envframes - 1.;
	} else {
		x->envinc[p] = (envframes - 1.) / vlength;
		x->envind[p] = 0.;
	}
	x->x_sind[p] = x->Vbeg[p] = lg_fmod(begin, (double)bufframes);
	x->x_ind[p] = 0;
	x->x_remain_ind[p] = (long)vlength;
	x->x_delay[p] = LG_MAX(trig, 0); // (a negative offset wrote before the output vector)
	x->Vpan[p] = pan;
	x->Vdist[p] = dist;
	panner(x->Vhp[p], (int)x->x_nouts, pan, dist);
	x->x_voiceOn[p] = 1;
	return 1;
}

//%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%% record %%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%//

static void buffer_record(t_liveGranul *x, double *in, long n)
{
	long rec_pt = x->x_buf_recpt;
	long rec_pt_pad = x->x_buf_recpt_pad;
	double *buf = x->x_buf_samples;
	long frames = x->x_buf_frames;

	if (!x->x_freeze) {
		while (n--) {
			if (rec_pt >= frames)
				rec_pt = 0;
			buf[rec_pt++] = *in++;
		}
		rec_pt_pad = rec_pt;
		x->x_freeze_pad_curr = 0;
	} else {
		while (n-- && x->x_freeze_pad) {
			if (rec_pt_pad >= frames)
				rec_pt_pad = 0;
			buf[rec_pt_pad++] = *in++;
			x->x_freeze_pad--;
			x->x_freeze_pad_curr++;
		}
	}

	x->x_buf_recpt = rec_pt;
	x->x_buf_recpt_pad = rec_pt_pad;
}

//%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%% DSP %%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%//

void liveGranul_dsp64(t_liveGranul *x, t_object *dsp64, short *count, double samplerate, long maxvectorsize, long flags)
{
	x->x_sr = samplerate;

	// signal connected to inlets 3..8 (delay .. dist)
	x->x_in2con = count[2] > 0;
	x->x_in3con = count[3] > 0;
	x->x_in4con = count[4] > 0;
	x->x_in5con = count[5] > 0;
	x->x_in6con = count[6] > 0;
	x->x_in7con = count[7] > 0;

	object_method(dsp64, gensym("dsp_add64"), x, liveGranul_perform64, 0, NULL);
}

static void zero_outs(double **outs, long nouts, long n)
{
	long i;
	for (i = 0; i < nouts; i++)
		memset(outs[i], 0, n * sizeof(double));
}

// envelope value at fixed-point index li (channel 1, clamped to the buffer)
static inline double env_read(const float *s, long nch, long frames, long base, long li, int interp,
                              const t_linear_interp *table)
{
	long idx = base + interp_get_int(li);
	long idx1;

	if (idx < 0)
		idx = 0;
	else if (idx > frames - 1)
		idx = frames - 1;
	if (!interp)
		return s[idx * nch];
	idx1 = (idx + 1 > frames - 1) ? frames - 1 : idx + 1;
	{
		int t = (int)interp_get_table_index(li);
		return table[t].a * s[idx * nch] + table[t].b * s[idx1 * nch];
	}
}

void liveGranul_perform64(t_liveGranul *x, t_object *dsp64, double **ins, long numins, double **outs, long numouts, long sampleframes, long flags, void *userparam)
{
	long n = sampleframes;
	const long N = sampleframes;

	double *in         = ins[0];
	double *t_xing     = ins[1];
	double *t_begin    = ins[2];
	double *t_transpos = ins[3];
	double *t_amp      = ins[4];
	double *t_length   = ins[5];
	double *t_pan      = ins[6];
	double *t_dist     = ins[7];

	long nouts = LG_MIN(x->x_nouts, numouts);
	int nvoices = x->x_nvoices;
	double srms = x->x_sr * 0.001;
	double beginind = x->x_begin * srms;
	double lengthind = x->x_length * srms;
	const double *bufsamples = x->x_buf_samples;
	long bufframes = x->x_buf_frames;
	const t_linear_interp *interp_table = x->x_linear_interp_table;
	double sigin, prevsigin;
	int force_trig = 0;
	int xn = 0, p, i, j, k;
	int t_active_env;
	int env_ok;

	zero_outs(outs, numouts, N);

	if (x->x_obj.z_disabled)
		return;

	env_ok = liveGranul_lockbuffers(x);

	// grains queued by the "grain" message. They are created before this
	// vector is recorded: the original computed their start from the
	// write position at the time of the message.
	{
		long tail = x->x_pend_tail;
		long head = __atomic_load_n(&x->x_pend_head, __ATOMIC_ACQUIRE);
		while (tail != head) {
			t_lg_pending *g = &x->x_pending[tail];
			if (env_ok) {
				p = nvoices;
				while (--p > 0 && x->x_voiceOn[p]) { }
				if (p > 0) {
					int off = (int)LG_SAT(g->offset, -1e9, 1e9);
					liveGranul_setvoice(x, p, g->delay, g->offset, g->transpos, g->amp,
					                    g->length * srms, g->pan, g->dist, g->env, off, 1);
				}
			}
			tail = (tail + 1) % NPENDING;
		}
		__atomic_store_n(&x->x_pend_tail, tail, __ATOMIC_RELEASE);
	}

	buffer_record(x, in, N);

	if (!env_ok) {
		// no usable envelope buffer 0: record only
		// (the original went on with a NULL envelope)
		x->x_askfor = 0;
		liveGranul_unlockbuffers(x);
		return;
	}

	t_active_env = bufferenv_check(x, x->x_active_env);

	//%%%%%%%%%% grain creation %%%%%%%%%%
	sigin = x->x_sigin;
	p = nvoices;

	// a bang forces a zero-crossing on the first sample
	// (the original wrote 1. into the input vector, which Max may share)
	if (x->x_askfor) {
		sigin = -1.;
		force_trig = 1;
		x->x_askfor = 0;
	}

	while (n-- && p) {
		prevsigin = sigin;
		sigin = (force_trig && xn == 0) ? 1. : t_xing[xn];

		if (prevsigin <= 0 && sigin > 0) {
			while (--p > 0 && x->x_voiceOn[p]) { } // first free voice

			if (p > 0) {
				double delay = x->x_in2con ? t_begin[xn] * srms : beginind;
				double transpos = x->x_in3con ? t_transpos[xn] : x->x_transpos;
				double amp = x->x_in4con ? t_amp[xn] : x->x_amp;
				double length;
				double pan = x->x_in6con ? t_pan[xn] : x->x_pan;
				double dist = x->x_in7con ? t_dist[xn] : x->x_dist;

				delay = (double)lg_tolong(delay); // the original kept it in a long
				delay = LG_MAX(delay, 0.);
				if (x->x_in5con)
					length = t_length[xn] * srms;
				else
					length = x->x_env_dir * lengthind;
				length = (double)lg_tolong(length);

				liveGranul_setvoice(x, p, delay, 0., transpos, amp, length, pan, dist,
				                    t_active_env, xn, n + 1);
			} else
				break;
		}
		xn++;
	}

	//%%%%%%%%%% DSP loop %%%%%%%%%%
#ifdef PERF_DEBUG
	int nact = 0;
#endif

	for (i = 0; i < nvoices; i++) {
		long nech_process;
		int dsp_i_begin, dsp_i_end;
		double finc, temp_sind;
		long base_lindex, lindex, lincr;
		long base_lindex_env, lindex_env, lincr_env;
		const float *envs;
		long envframes, envnch;
		const double *hp;
		double amp;
		int env;

		if (!x->x_voiceOn[i])
			continue;
#ifdef PERF_DEBUG
		nact++;
#endif
		// trigger later than this vector
		if (x->x_delay[i] >= N) {
			x->x_delay[i] -= (int)N;
			continue;
		}

		nech_process = LG_MIN((N - x->x_delay[i]), x->x_remain_ind[i]);

		// the voice's envelope buffer may have gone: use buffer 0
		env = x->Venv[i];
		if (env < 0 || env >= x->x_nenvbuffer || !x->x_env_samples[env])
			env = 0;
		envs = x->x_env_samples[env];
		envframes = x->x_env_frames[env];
		envnch = x->x_env_nchans[env];

		finc = x->Vtranspos[i];
		dsp_i_begin = x->x_delay[i];
		dsp_i_end = x->x_delay[i] + (int)nech_process;

		temp_sind = lg_fmod(x->x_sind[i], (double)bufframes);
		base_lindex = (long)temp_sind;
		lindex = interp_index_scale(temp_sind - (double)base_lindex);
		lincr = interp_index_scale(finc);

		base_lindex_env = (long)x->envind[i];
		lindex_env = interp_index_scale(x->envind[i] - (double)base_lindex_env);
		lincr_env = interp_index_scale(x->envinc[i]);
		x->envind[i] += nech_process * x->envinc[i];

		hp = x->Vhp[i];
		amp = x->Vamp[i];

		if (x->x_sinterp == 1) {
			for (j = dsp_i_begin; j < dsp_i_end; j++) {
				long bi, bi1;
				int t;
				double val, e;

				e = env_read(envs, envnch, envframes, base_lindex_env, lindex_env, 1, interp_table);
				lindex_env += lincr_env;

				bi = lg_modl(base_lindex + interp_get_int(lindex), bufframes);
				bi1 = (bi + 1 >= bufframes) ? 0 : bi + 1;
				t = (int)interp_get_table_index(lindex);
				val = interp_table[t].a * bufsamples[bi] + interp_table[t].b * bufsamples[bi1];
				lindex += lincr;

				x->x_env[i] = e;
				val = e * val * amp;
				for (k = 0; k < nouts; k++)
					outs[k][j] += hp[k] * val;
			}
		} else {
			for (j = dsp_i_begin; j < dsp_i_end; j++) {
				long bi;
				double val, e;

				e = env_read(envs, envnch, envframes, base_lindex_env, lindex_env, 0, interp_table);
				lindex_env += lincr_env;

				bi = lg_modl(base_lindex + interp_get_int(lindex), bufframes);
				val = bufsamples[bi];
				lindex += lincr;

				x->x_env[i] = e;
				val = e * val * amp;
				for (k = 0; k < nouts; k++)
					outs[k][j] += hp[k] * val;
			}
		}

		x->x_sind[i] = temp_sind + nech_process * finc;
		x->x_ind[i] += nech_process;
		if ((x->x_remain_ind[i] -= nech_process) <= 0)
			x->x_voiceOn[i] = 0;
		x->x_delay[i] = 0;
	}

	liveGranul_unlockbuffers(x);
	x->x_sigin = sigin;

#ifdef PERF_DEBUG
	if (x->ask_poll) {
		x->x_voices_active = nact;
		qelem_set(x->x_qelem);
	}
#endif
}

//%%%%%%%%%%%%%%%%%%%%%%%%%%%%% spatialisation %%%%%%%%%%%%%%%%%%%%%%%%%%%%//

// gain for n outputs
float spat(float x, float d, int n)
{
	float x1;

	x1 = fmodf(x, 1.0f);
	x1 = (x1 < 0.5f ? 0.5f - x1 : x1 - 0.5f); // abs(x - 0.5)
	x1 = (1 - (x1 * n * d));                  // linear
	x1 = (x1 < 0 ? 0 : x1);
	return powf(x1, 0.5f) * ((d / 2) + 0.5f); // sqrt, compensated for distance
}

// gain for 2 outputs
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
