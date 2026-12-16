/************************************************************************
 *
 *                      >>>>>>> SYNGRANUL~ <<<<<<<
 *
 *          synthetic waveform (sine) granulator,
 *          multi-buffer external envelope,
 *          grain continuity when the envelope buffer changes,
 *          float and/or signal control
 *
 *          GMEM 2002-2004 (v2.0 2012)
 *          Laurent Pottier / Loic Kessous / Charles Bascou / Leopold Frey
 *
 * -----------------------------------------------------------------------
 *
 * 2026 port to the current Max SDK (max-sdk-base, CMake, universal
 * arm64 + x86_64). Max-only: the Pure Data branch of the original
 * source was removed. See README.md for the list of changes.
 * The DSP algorithm (magic-circle sine, interpolated envelope read,
 * panner) is unchanged.
 *
 ************************************************************************/

#include "ext.h"
#include "ext_obex.h"
#include "ext_buffer.h"
#include "z_dsp.h"

#include <math.h>
#include <string.h>

#ifndef TWOPI
#define TWOPI 6.28318530717958647692
#endif

#define NVOICES  4096  // maximum number of voices
#define NEBUF    64    // maximum number of envelope buffers
#define MAXOUTS  16    // the panner handles 1..16 outputs

#define MIN_LENGTH 0.1 // minimum grain length (ms) for the float inlet

#define SG_MIN(a, b) (((a) < (b)) ? (a) : (b))
#define SG_MAX(a, b) (((a) > (b)) ? (a) : (b))

static double sg_mod1(double x)
{
	x = fmod(x, 1.);
	return (x < 0.) ? x + 1. : x;
}

// INTERPOLATION TRICK
// The envelope read index is kept as a fixed-point long:
// FRAC_BITS bits of fraction, of which the top TABLE_BITS select a
// precomputed (1-f, f) pair in the interpolation table.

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

// PERF_DEBUG adds an info outlet (leftmost outlet after the signals is the
// first one created, so it is the rightmost in the box). With [poll 1] it
// reports the active voice count and envelope buffer state.
#define PERF_DEBUG 1

static t_class *synGranul_class = NULL;

typedef struct _synGranul
{
	t_pxobject x_obj;

	// ENVELOPE BUFFERS
	t_buffer_ref *x_env_ref[NEBUF];     // reference to each envelope buffer~
	t_symbol     *x_env_sym[NEBUF];     // name of each envelope buffer~
	long          x_env_frames[NEBUF];  // frame count (valid during perform)
	long          x_env_nchans[NEBUF];  // channel count (valid during perform)
	float        *x_env_samples[NEBUF]; // locked samples (valid during perform only)
	t_buffer_obj *x_env_obj[NEBUF];     // locked buffer objects (perform only)
	int           x_nenvbuffer;         // number of envelope buffers in use
	int           x_active_env;         // envelope used by new grains

	// GLOBAL PARAMETERS
	int  x_nvoices;        // polyphony (+1, voice 0 is never used)
	int  x_sinterp;        // envelope interpolation on/off
	long x_nouts;          // number of signal outputs (1..16)

	// NON-SIGNAL GRAIN PARAMETERS
	int    x_askfor;       // a bang asked for a grain
	double x_freq, x_phase, x_amp, x_pan, x_length, x_dist;
	int    x_env_dir;      // envelope read direction (from the length inlet sign)

	// PER-VOICE STATE
	long   *x_ind;         // index of each voice
	long   *x_remain_ind;  // samples left to compute for each grain
	double *Vfreq, *Vphase, *Vamp, *Vlength, *Vpan, *Vdist;
	double *Vphase_inc;
	double *Vmem1, *Vmem2; // magic circle oscillator state
	double *Vcoef;
	double *envinc;        // envelope read increment
	double *envind;        // envelope read start index
	double *x_env;         // current envelope value of each voice
	int    *Venv;          // envelope buffer number of each grain
	int    *x_delay;       // trigger offset inside the next vector
	int    *x_voiceOn;     // voice active
	double **Vhp;          // per-voice gain for each output

	t_linear_interp *x_linear_interp_table;

	// DSP
	double x_sr;
	short  x_in2con, x_in3con, x_in4con, x_in5con, x_in6con, x_in7con; // signal connected to inlet 2..7
	double x_sigin;        // last input sample (zero-crossing detection)

#ifdef PERF_DEBUG
	void  *x_info;         // info outlet
	t_atom x_info_list[5];
	int    x_ask_poll;
	long   x_voices_active;// written in perform, output by the qelem
	void  *x_qelem;
#endif

	// DEBUG ("debug 1"): perform measures each output, a qelem posts it
	int    x_debug;
	long   x_dbg_numins, x_dbg_numouts, x_dbg_samples, x_dbg_voices;
	double x_dbg_peak[MAXOUTS];
	void  *x_dbg_qelem;
} t_synGranul;

// prototypes
void *synGranul_new(t_symbol *s, long ac, t_atom *av);
void  synGranul_free(t_synGranul *x);
int   synGranul_alloc(t_synGranul *x);
void  synGranul_desalloc(t_synGranul *x);

void synGranul_setenv(t_synGranul *x, t_symbol *msg, long ac, t_atom *av);
void synGranul_envbuffer(t_synGranul *x, long n);
t_max_err synGranul_notify(t_synGranul *x, t_symbol *s, t_symbol *msg, void *sender, void *data);

void synGranul_bang(t_synGranul *x);
void synGranul_grain(t_synGranul *x, t_symbol *s, long ac, t_atom *av);
void synGranul_float(t_synGranul *x, double f);
void synGranul_int(t_synGranul *x, long n);

void synGranul_sinterp(t_synGranul *x, long n);
void synGranul_clear(t_synGranul *x);
void synGranul_nvoices(t_synGranul *x, long n);
void synGranul_tellme(t_synGranul *x);

#ifdef PERF_DEBUG
void synGranul_poll(t_synGranul *x, long n);
void synGranul_info(t_synGranul *x, long n);
void synGranul_qfn(t_synGranul *x);
#endif
void synGranul_debug(t_synGranul *x, long n);
void synGranul_dbg_qfn(t_synGranul *x);

float spat(float x, float d, int n);
float spat2(float x, float d);
void  panner(double *out, int n, double teta, double d);

void synGranul_assist(t_synGranul *x, void *b, long m, long a, char *s);
void synGranul_dsp64(t_synGranul *x, t_object *dsp64, short *count, double samplerate, long maxvectorsize, long flags);
void synGranul_perform64(t_synGranul *x, t_object *dsp64, double **ins, long numins, double **outs, long numouts, long sampleframes, long flags, void *userparam);

static int  bufferenv_check(t_synGranul *x, int num);
static void zero_outs(double **outs, long nouts, long n);
static double atom2float(t_atom *av, int ind);
static t_symbol *atom2symbol(t_atom *av, int ind);

//%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%//

void ext_main(void *r)
{
	t_class *c = class_new("synGranul~", (method)synGranul_new, (method)synGranul_free,
	                       sizeof(t_synGranul), (method)NULL, A_GIMME, 0);

	class_addmethod(c, (method)synGranul_setenv, "setenv", A_GIMME, 0);
	class_addmethod(c, (method)synGranul_envbuffer, "envbuffer", A_LONG, 0);
	class_addmethod(c, (method)synGranul_nvoices, "nvoices", A_LONG, 0);
	class_addmethod(c, (method)synGranul_tellme, "tellme", 0);
	class_addmethod(c, (method)synGranul_bang, "bang", 0);
	class_addmethod(c, (method)synGranul_float, "float", A_FLOAT, 0);
	class_addmethod(c, (method)synGranul_int, "int", A_LONG, 0);
	class_addmethod(c, (method)synGranul_assist, "assist", A_CANT, 0);
	class_addmethod(c, (method)synGranul_dsp64, "dsp64", A_CANT, 0);
	class_addmethod(c, (method)synGranul_notify, "notify", A_CANT, 0);
	class_addmethod(c, (method)synGranul_sinterp, "sinterp", A_LONG, 0);
	class_addmethod(c, (method)synGranul_clear, "clear", 0);
	class_addmethod(c, (method)synGranul_clear, "panic", 0);
	class_addmethod(c, (method)synGranul_grain, "grain", A_GIMME, 0);
#ifdef PERF_DEBUG
	class_addmethod(c, (method)synGranul_poll, "poll", A_LONG, 0);
	class_addmethod(c, (method)synGranul_debug, "debug", A_LONG, 0);
	class_addmethod(c, (method)synGranul_info, "info", A_LONG, 0);
#endif

	class_dspinit(c);
	class_register(CLASS_BOX, c);
	synGranul_class = c;

	post("synGranul~ v2.0 (GMEM) - 2026 port, build %s", __DATE__);
}

//%%%%%%%%%%%%%%%%%%%%%%%%%% creation / free %%%%%%%%%%%%%%%%%%%%%%%%%%%%//

void *synGranul_new(t_symbol *s, long ac, t_atom *av)
{
	int i;
	long j;
	t_synGranul *x;

	if (ac < 1) {
		error("synGranul~: missing arguments: <envelope buffer name> [number of outputs 1-16]");
		return NULL;
	}

	x = (t_synGranul *)object_alloc(synGranul_class); // memory is zeroed
	if (!x)
		return NULL;

	dsp_setup((t_pxobject *)x, 7);
	// Outputs must not share memory with inputs: perform clears the outputs
	// before it reads the inputs (freq, amp, length...).
	x->x_obj.z_misc |= Z_NO_INPLACE;

	x->x_nouts = 2;
	for (i = 0; i < NEBUF; i++) {
		x->x_env_ref[i] = NULL;
		x->x_env_sym[i] = NULL;
		x->x_env_samples[i] = NULL;
		x->x_env_obj[i] = NULL;
		x->x_env_frames[i] = 0;
		x->x_env_nchans[i] = 1;
	}
	x->x_env_sym[0] = gensym("empty_buffer");

	// arguments: a symbol = envelope buffer, an int = number of outputs
	for (j = 0; j < ac; j++) {
		switch (atom_gettype(av + j)) {
			case A_LONG:
				x->x_nouts = (long)atom_getlong(av + j);
				break;
			case A_SYM:
				x->x_env_sym[0] = atom_getsym(av + j);
				break;
			case A_FLOAT:
				object_warn((t_object *)x, "argument %ld is a float (%f), not assigned", j, atom_getfloat(av + j));
				break;
			default:
				break;
		}
	}
	if (x->x_nouts < 1 || x->x_nouts > MAXOUTS) {
		object_warn((t_object *)x, "number of outputs must be 1-%d, using %d",
		            MAXOUTS, (int)SG_MIN(SG_MAX(x->x_nouts, 1), MAXOUTS));
		x->x_nouts = SG_MIN(SG_MAX(x->x_nouts, 1), MAXOUTS);
	}

	x->x_env_ref[0] = buffer_ref_new((t_object *)x, x->x_env_sym[0]);

	// outlets are created right to left: the info outlet ends up rightmost
#ifdef PERF_DEBUG
	x->x_info = outlet_new((t_object *)x, NULL);
	x->x_qelem = qelem_new(x, (method)synGranul_qfn);
#endif
	x->x_dbg_qelem = qelem_new(x, (method)synGranul_dbg_qfn);
	for (i = 0; i < x->x_nouts; i++)
		outlet_new((t_object *)x, "signal");

	if (!synGranul_alloc(x)) {
		object_error((t_object *)x, "not enough memory to instantiate");
		object_free(x);
		return NULL;
	}

	x->x_nvoices = 64;
	x->x_askfor = 0;
	x->x_freq = 440.;
	x->x_phase = 0.0;
	x->x_amp = 1.0;
	x->x_length = 100;
	x->x_sinterp = 1;
	x->x_pan = 0.; // the original wrote 1/(n*2) in integer arithmetic, which is 0
	x->x_dist = 1;
	x->x_env_dir = 1;
	x->x_sr = sys_getsr();
	if (x->x_sr <= 0)
		x->x_sr = 44100.;

	for (i = 0; i < NVOICES; i++) {
		x->x_ind[i] = -1;
		x->x_env[i] = 0;
		x->x_voiceOn[i] = 0;
	}

	x->x_nenvbuffer = 1;
	x->x_active_env = 0;

	// interpolation coefficient table
	for (i = 0; i < TABLE_SIZE; i++) {
		float f = (float)i / TABLE_SIZE; // 0..1
		x->x_linear_interp_table[i].a = 1 - f;
		x->x_linear_interp_table[i].b = f;
	}

	return x;
}

void synGranul_free(t_synGranul *x)
{
	int i;

	dsp_free((t_pxobject *)x); // stop DSP first
#ifdef PERF_DEBUG
	if (x->x_qelem)
		qelem_free(x->x_qelem);
#endif
	if (x->x_dbg_qelem)
		qelem_free(x->x_dbg_qelem);
	for (i = 0; i < NEBUF; i++)
		if (x->x_env_ref[i])
			object_free(x->x_env_ref[i]);
	synGranul_desalloc(x);
}

#define SG_ALLOC(ptr, type, n) \
	if (!((ptr) = (type *)sysmem_newptrclear((n) * sizeof(type)))) return 0;

int synGranul_alloc(t_synGranul *x)
{
	int i;

	SG_ALLOC(x->x_ind, long, NVOICES);
	SG_ALLOC(x->x_remain_ind, long, NVOICES);
	SG_ALLOC(x->Vfreq, double, NVOICES);
	SG_ALLOC(x->Vphase, double, NVOICES);
	SG_ALLOC(x->Vamp, double, NVOICES);
	SG_ALLOC(x->Vlength, double, NVOICES);
	SG_ALLOC(x->Vpan, double, NVOICES);
	SG_ALLOC(x->Vdist, double, NVOICES);
	SG_ALLOC(x->Vphase_inc, double, NVOICES);
	SG_ALLOC(x->Vmem1, double, NVOICES);
	SG_ALLOC(x->Vmem2, double, NVOICES);
	SG_ALLOC(x->Vcoef, double, NVOICES);
	SG_ALLOC(x->envinc, double, NVOICES);
	SG_ALLOC(x->envind, double, NVOICES);
	SG_ALLOC(x->x_env, double, NVOICES);
	SG_ALLOC(x->Venv, int, NVOICES);
	SG_ALLOC(x->x_delay, int, NVOICES);
	SG_ALLOC(x->x_voiceOn, int, NVOICES);
	SG_ALLOC(x->Vhp, double *, NVOICES);
	for (i = 0; i < NVOICES; i++)
		SG_ALLOC(x->Vhp[i], double, x->x_nouts);
	SG_ALLOC(x->x_linear_interp_table, t_linear_interp, TABLE_SIZE);

	return 1;
}

#define SG_FREE(ptr) if (ptr) { sysmem_freeptr(ptr); (ptr) = NULL; }

void synGranul_desalloc(t_synGranul *x)
{
	int i;

	SG_FREE(x->x_ind);
	SG_FREE(x->x_remain_ind);
	SG_FREE(x->Vfreq);
	SG_FREE(x->Vphase);
	SG_FREE(x->Vamp);
	SG_FREE(x->Vlength);
	SG_FREE(x->Vpan);
	SG_FREE(x->Vdist);
	SG_FREE(x->Vphase_inc);
	SG_FREE(x->Vmem1);
	SG_FREE(x->Vmem2);
	SG_FREE(x->Vcoef);
	SG_FREE(x->envinc);
	SG_FREE(x->envind);
	SG_FREE(x->x_env);
	SG_FREE(x->Venv);
	SG_FREE(x->x_delay);
	SG_FREE(x->x_voiceOn);
	if (x->Vhp) {
		for (i = 0; i < NVOICES; i++)
			SG_FREE(x->Vhp[i]);
		SG_FREE(x->Vhp);
	}
	SG_FREE(x->x_linear_interp_table);
}

//%%%%%%%%%%%%%%%%%%%%%%%%%%%% grains %%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%//

// bang: trigger one grain at the start of the next vector
void synGranul_bang(t_synGranul *x)
{
	x->x_askfor = 1;
}

// grain <delay(ms)> <freq> <phase> <amp> <length(ms)> <pan> <dist> <envbuffer>
void synGranul_grain(t_synGranul *x, t_symbol *s, long ac, t_atom *av)
{
	int p;
	double fn, iphase, srms;
	double delay, freq, phase, amp, length, pan, dist;
	int envbuffer, env;
	double frames;

	if (ac < 8) {
		object_error((t_object *)x, "grain args are <delay(ms)> <freq> <phase> <amp> <length> <pan> <dist> <envbuffer>");
		return;
	}

	delay     = atom2float(av, 0);
	freq      = atom2float(av, 1);
	phase     = atom2float(av, 2);
	amp       = atom2float(av, 3);
	length    = atom2float(av, 4);
	pan       = atom2float(av, 5);
	dist      = atom2float(av, 6);
	envbuffer = (int)atom2float(av, 7);

	srms = x->x_sr * 0.001;
	delay = delay * srms;
	if (delay < 0)
		delay = 0;

	p = x->x_nvoices;
	while (--p && x->x_voiceOn[p]) { } // first free voice

	if (!p)
		return;

	env = bufferenv_check(x, envbuffer);
	frames = (double)x->x_env_frames[env];
	if (length == 0)
		return; // zero-length grain: nothing to play

	x->Vfreq[p] = freq;
	x->Vphase[p] = sg_mod1(phase);
	x->Vphase_inc[p] = freq / x->x_sr;

	// MAGIC CIRCLE
	fn = x->Vfreq[p] * TWOPI / x->x_sr;
	iphase = x->Vphase[p] * TWOPI;
	x->Vcoef[p] = 2. * cos(fn);
	x->Vmem1[p] = sin(iphase - fn);
	x->Vmem2[p] = sin(iphase - 2 * fn);

	x->Vamp[p] = amp;
	x->Venv[p] = env;

	if (length < 0) {
		x->Vlength[p] = -length * srms;
		x->envinc[p] = -1. * (frames - 1.) / x->Vlength[p];
		x->envind[p] = frames - 1;
	} else {
		x->Vlength[p] = length * srms;
		x->envinc[p] = (frames - 1.) / x->Vlength[p];
		x->envind[p] = 0.;
	}

	x->Vpan[p] = pan;
	x->Vdist[p] = dist;
	panner(x->Vhp[p], (int)x->x_nouts, x->Vpan[p], x->Vdist[p]);

	x->x_ind[p] = 0;
	x->x_remain_ind[p] = (long)x->Vlength[p];
	x->x_delay[p] = (int)delay;

	x->x_voiceOn[p] = 1; // activate last, after all fields are set
}

void synGranul_clear(t_synGranul *x)
{
	int i;
	for (i = 0; i < NVOICES; i++)
		x->x_voiceOn[i] = 0;
}

//%%%%%%%%%%%%%%%%%%%%%%%%%%% parameters %%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%//

void synGranul_float(t_synGranul *x, double f)
{
	long in = proxy_getinlet((t_object *)x);

	switch (in) {
		case 0:
			object_post((t_object *)x, "a float in the first inlet does nothing");
			break;
		case 1:
			x->x_freq = f;
			break;
		case 2:
			x->x_phase = sg_mod1(f);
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
			x->x_pan = f;
			break;
		case 6:
			x->x_dist = f;
			break;
		default:
			break;
	}
}

void synGranul_int(t_synGranul *x, long n)
{
	synGranul_float(x, (double)n);
}

// polyphony
void synGranul_nvoices(t_synGranul *x, long n)
{
	n = (n > 0) ? n : 1;
	x->x_nvoices = (n < NVOICES) ? (int)n + 1 : NVOICES;
}

// envelope interpolation on/off
void synGranul_sinterp(t_synGranul *x, long n)
{
	x->x_sinterp = n ? 1 : 0;
}

void synGranul_tellme(t_synGranul *x)
{
	int i;
	post("  ");
	post("_______synGranul~'s State_______");
	post("::global settings::");
	post("outputs : %ld", x->x_nouts);
	post("voices : %ld", (long)x->x_nvoices);
	post("________________________________");
	post("::envelope buffers::");
	post("-- Active envelope buffer : %ld --", (long)x->x_active_env + 1);
	post("-- Number of envelope buffers : %ld --", (long)x->x_nenvbuffer);
	for (i = 0; i < x->x_nenvbuffer; i++) {
		if (x->x_env_sym[i])
			post("   envelope buffer~ %ld name : %s", (long)i + 1, x->x_env_sym[i]->s_name);
	}
	post("________________________________");
	post("-- sample rate: %ld --", (long)x->x_sr);
	post("________________________________");

#ifdef PERF_DEBUG
	synGranul_info(x, -1);
#endif
}

#ifdef PERF_DEBUG
void synGranul_poll(t_synGranul *x, long n)
{
	x->x_ask_poll = (n > 0) ? 1 : 0;
}

// called from the main/scheduler thread only
void synGranul_info(t_synGranul *x, long n)
{
	int i;

	if (!x->x_ask_poll)
		return;

	if (n == 1 || n == -1) {
		atom_setsym(x->x_info_list, gensym("active_env"));
		atom_setfloat(x->x_info_list + 1, x->x_active_env + 1);
		outlet_list(x->x_info, NULL, 2, x->x_info_list);

		for (i = 0; i < x->x_nenvbuffer; i++) {
			if (x->x_env_sym[i]) {
				atom_setsym(x->x_info_list, gensym("envbuffer"));
				atom_setlong(x->x_info_list + 1, i);
				atom_setsym(x->x_info_list + 2, x->x_env_sym[i]);
				outlet_list(x->x_info, NULL, 3, x->x_info_list);
			}
		}
	}
}

// outputs the voice count measured in perform (the original sent it from
// the audio thread, which is not safe in current Max)
void synGranul_qfn(t_synGranul *x)
{
	t_atom a[2];
	atom_setsym(a, gensym("voices"));
	atom_setlong(a + 1, x->x_voices_active);
	outlet_list(x->x_info, NULL, 2, a);
}
#endif

void synGranul_debug(t_synGranul *x, long n)
{
	int k;
	for (k = 0; k < MAXOUTS; k++)
		x->x_dbg_peak[k] = 0;
	x->x_dbg_samples = 0;
	x->x_dbg_voices = 0;
	x->x_debug = n ? 1 : 0;
	if (x->x_debug)
		object_post((t_object *)x, "debug on: restart audio to see the dsp64 line; peaks are posted once per second");
}

// posts the peak of each output over the last second
void synGranul_dbg_qfn(t_synGranul *x)
{
	char buf[512] = "";
	int k;
	for (k = 0; k < SG_MIN(x->x_dbg_numouts, MAXOUTS); k++) {
		snprintf_zero(buf + strlen(buf), 512 - strlen(buf), "%.3f ", x->x_dbg_peak[k]);
		x->x_dbg_peak[k] = 0;
	}
	object_post((t_object *)x, "debug: ins %ld outs %ld, max voices %ld, peak per output: %s",
	            x->x_dbg_numins, x->x_dbg_numouts, x->x_dbg_voices, buf);
	x->x_dbg_samples = 0;
	x->x_dbg_voices = 0;
}

//%%%%%%%%%%%%%%%%%%%%%%%%%%% envelope buffers %%%%%%%%%%%%%%%%%%%%%%%%%%//

// setenv <#buffer> <buffer name>
void synGranul_setenv(t_synGranul *x, t_symbol *msg, long ac, t_atom *av)
{
	int num;
	t_symbol *s;

	if (ac != 2) {
		object_error((t_object *)x, "setenv <#buffer> <buffer name>");
		return;
	}

	num = (int)atom2float(av, 0);
	if (num < 0 || num >= NEBUF) {
		object_error((t_object *)x, "<#buffer> out of range (0-%d)", NEBUF - 1);
		return;
	}

	if (!(s = atom2symbol(av, 1)))
		return;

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
		synGranul_info(x, 1);
#endif
	} else {
		object_error((t_object *)x, "no buffer~ %s", s->s_name);
	}
}

// active envelope buffer number for new grains
void synGranul_envbuffer(t_synGranul *x, long n)
{
	x->x_active_env = (n < 0) ? 0 : ((n >= NEBUF) ? NEBUF - 1 : (int)n);
}

t_max_err synGranul_notify(t_synGranul *x, t_symbol *s, t_symbol *msg, void *sender, void *data)
{
	int i;
	for (i = 0; i < NEBUF; i++)
		if (x->x_env_ref[i])
			buffer_ref_notify(x->x_env_ref[i], s, msg, sender, data);
	return MAX_ERR_NONE;
}

// returns num if that envelope buffer is usable, else 0 (the default buffer)
static int bufferenv_check(t_synGranul *x, int num)
{
	if (num < 0 || num >= NEBUF)
		return 0;
	if (!x->x_env_ref[num] || !buffer_ref_exists(x->x_env_ref[num]))
		return 0;
	return num;
}

// lock all envelope buffers for this vector; returns 0 if buffer 0 is unusable
static int synGranul_lockbuffers(t_synGranul *x)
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
				x->x_env_nchans[cpt] = SG_MAX((long)buffer_getchannelcount(b), 1);
			} else {
				buffer_unlocksamples(b);
			}
		}
	}
	return x->x_env_samples[0] != NULL;
}

static void synGranul_unlockbuffers(t_synGranul *x)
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

//%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%% DSP %%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%//

void synGranul_dsp64(t_synGranul *x, t_object *dsp64, short *count, double samplerate, long maxvectorsize, long flags)
{
	x->x_sr = samplerate;

	// signal connected to inlets 2..7 (ins[1]..ins[6])
	// (the 2012 build read count[2]..count[8], one inlet off)
	x->x_in2con = count[1] > 0;
	x->x_in3con = count[2] > 0;
	x->x_in4con = count[3] > 0;
	x->x_in5con = count[4] > 0;
	x->x_in6con = count[5] > 0;
	x->x_in7con = count[6] > 0;

	if (x->x_debug) {
		int i;
		char buf[256] = "";
		for (i = 0; i < 7 + x->x_nouts && strlen(buf) < 200; i++)
			snprintf_zero(buf + strlen(buf), 256 - strlen(buf), "%d ", (int)count[i]);
		object_post((t_object *)x, "debug dsp64: sr %.0f, vector %ld, outputs %ld, count[]: %s",
		            samplerate, maxvectorsize, x->x_nouts, buf);
	}

	object_method(dsp64, gensym("dsp_add64"), x, synGranul_perform64, 0, NULL);
}

void synGranul_perform64(t_synGranul *x, t_object *dsp64, double **ins, long numins, double **outs, long numouts, long sampleframes, long flags, void *userparam)
{
	long n = sampleframes;
	const long N = sampleframes;

	double *in       = ins[0];
	double *t_freq   = ins[1];
	double *t_phase  = ins[2];
	double *t_amp    = ins[3];
	double *t_length = ins[4];
	double *t_pan    = ins[5];
	double *t_dist   = ins[6];

	double **Vhps = x->Vhp;
	int nouts = (int)SG_MIN(x->x_nouts, numouts);

	long xn = 0;
	int p, k, i;
	long j;

	double srms = x->x_sr * 0.001;
	double val;
	double sigin, prevsigin;
	double fn, iphase;
	double lengthind = x->x_length * srms;

	int t_active_env;
	float *t_envsamples;
	long t_frames, t_nchans;

	int nvoices = x->x_nvoices;
	int force_trigger;

	double mem1, mem2, coef, amp;
	long dsp_i_begin, dsp_i_end, nech_process;

	long base_lindex_env, lindex_env, lincr_env;
	long buffer_index, idx0, idx1;
	int interp_table_index;

	t_linear_interp *interp_table = x->x_linear_interp_table;

	zero_outs(outs, numouts, N);

	if (x->x_obj.z_disabled)
		return;

#ifdef PERF_DEBUG
	if (x->x_ask_poll) {
		long nact = 0;
		for (i = 0; i < nvoices; i++)
			if (x->x_voiceOn[i])
				nact++;
		x->x_voices_active = nact;
		qelem_set(x->x_qelem);
	}
#endif

	if (!synGranul_lockbuffers(x)) {
		synGranul_unlockbuffers(x);
		return;
	}

	t_active_env = x->x_active_env;
	if (t_active_env >= x->x_nenvbuffer || !x->x_env_samples[t_active_env])
		t_active_env = 0;

	//%%%%%%%%%% grain creation %%%%%%%%%%
	sigin = x->x_sigin;
	p = nvoices;

	// a bang forces a rising zero-crossing on the first sample
	// (the original wrote 1. into the input vector; inputs are read-only here)
	force_trigger = x->x_askfor;
	if (force_trigger) {
		sigin = -1.;
		x->x_askfor = 0;
	}

	while (n-- && p) {
		prevsigin = sigin;
		sigin = (force_trigger && xn == 0) ? 1. : in[xn];

		if (prevsigin <= 0 && sigin > 0) { // rising zero-crossing: new grain
			while (--p && x->x_voiceOn[p]) { } // first free voice

			if (p) {
				double frames = (double)x->x_env_frames[t_active_env];

				x->Vfreq[p] = x->x_in2con ? t_freq[xn] : x->x_freq;
				x->Vphase[p] = x->x_in3con ? sg_mod1(t_phase[xn]) : x->x_phase;
				x->Vphase_inc[p] = x->Vfreq[p] / x->x_sr;

				// MAGIC CIRCLE
				fn = x->Vfreq[p] * TWOPI / x->x_sr;
				iphase = x->Vphase[p] * TWOPI;
				x->Vcoef[p] = 2. * cos(fn);
				x->Vmem1[p] = sin(iphase - fn);
				x->Vmem2[p] = sin(iphase - 2 * fn);

				x->Vamp[p] = x->x_in4con ? t_amp[xn] : x->x_amp;
				x->Venv[p] = t_active_env;

				if (x->x_in5con) {
					double len = t_length[xn];
					if (len < 0) {
						x->Vlength[p] = -len * srms;
						x->envinc[p] = -1. * (frames - 1.) / x->Vlength[p];
						x->envind[p] = frames - 1;
					} else {
						x->Vlength[p] = len * srms;
						x->envinc[p] = (frames - 1.) / x->Vlength[p];
						x->envind[p] = 0.;
					}
				} else {
					x->Vlength[p] = lengthind;
					x->envinc[p] = x->x_env_dir * frames / x->Vlength[p];
					x->envind[p] = (x->x_env_dir < 0) ? frames - 1 : 0.;
				}

				x->Vpan[p] = x->x_in6con ? t_pan[xn] : x->x_pan;
				x->Vdist[p] = x->x_in7con ? t_dist[xn] : x->x_dist;
				panner(x->Vhp[p], (int)x->x_nouts, x->Vpan[p], x->Vdist[p]);

				x->x_ind[p] = 0;
				x->x_remain_ind[p] = (long)x->Vlength[p];
				x->x_delay[p] = (int)xn;

				// a zero-length grain (length 0 or signal 0) is dropped
				x->x_voiceOn[p] = (x->x_remain_ind[p] > 0 && isfinite(x->envinc[p])) ? 1 : 0;
			} else
				break;
		}
		xn++;
	}
	x->x_sigin = (xn >= N) ? sigin : in[N - 1];

	//%%%%%%%%%% DSP loop %%%%%%%%%%
	for (i = 0; i < nvoices; i++) {
		if (!x->x_voiceOn[i])
			continue;

		// trigger later than this vector: wait
		if (x->x_delay[i] >= N) {
			x->x_delay[i] -= (int)N;
			continue;
		}

		t_envsamples = (x->Venv[i] < x->x_nenvbuffer) ? x->x_env_samples[x->Venv[i]] : NULL;
		if (!t_envsamples) { // its envelope buffer disappeared: stop the grain
			x->x_voiceOn[i] = 0;
			continue;
		}
		t_frames = x->x_env_frames[x->Venv[i]];
		t_nchans = x->x_env_nchans[x->Venv[i]];

		nech_process = SG_MIN(N - x->x_delay[i], x->x_remain_ind[i]);
		dsp_i_begin = x->x_delay[i];
		dsp_i_end = x->x_delay[i] + nech_process;

		// fixed-point envelope index and increment
		base_lindex_env = (long)x->envind[i];
		lindex_env = interp_index_scale(x->envind[i] - (double)base_lindex_env);
		lincr_env = interp_index_scale(x->envinc[i]);

		x->envind[i] += nech_process * x->envinc[i];

		coef = x->Vcoef[i];
		mem1 = x->Vmem1[i];
		mem2 = x->Vmem2[i];
		amp = x->Vamp[i];

		for (j = dsp_i_begin; j < dsp_i_end; j++) {
			// envelope read (channel 1 of the buffer, index clamped to the buffer)
			buffer_index = base_lindex_env + interp_get_int(lindex_env);
			idx0 = SG_MIN(SG_MAX(buffer_index, 0), t_frames - 1);

			if (x->x_sinterp) {
				idx1 = SG_MIN(idx0 + 1, t_frames - 1);
				interp_table_index = (int)interp_get_table_index(lindex_env);
				x->x_env[i] = interp_table[interp_table_index].a * t_envsamples[idx0 * t_nchans]
				            + interp_table[interp_table_index].b * t_envsamples[idx1 * t_nchans];
			} else {
				x->x_env[i] = t_envsamples[idx0 * t_nchans];
			}
			lindex_env += lincr_env;

			// sine (magic circle)
			val = coef * mem1 - mem2;
			mem2 = mem1;
			mem1 = val;

			val = x->x_env[i] * val * amp;

			for (k = 0; k < nouts; k++)
				outs[k][j] += Vhps[i][k] * val;
		}

		x->x_ind[i] += nech_process;
		x->Vmem1[i] = mem1;
		x->Vmem2[i] = mem2;

		if ((x->x_remain_ind[i] -= nech_process) <= 0)
			x->x_voiceOn[i] = 0;

		x->x_delay[i] = (int)SG_MAX(x->x_delay[i] - N, 0);
	}

	synGranul_unlockbuffers(x);

	if (x->x_debug) {
		long nact = 0;
		for (i = 0; i < nvoices; i++)
			if (x->x_voiceOn[i])
				nact++;
		if (nact > x->x_dbg_voices)
			x->x_dbg_voices = nact;
		for (k = 0; k < SG_MIN(numouts, MAXOUTS); k++)
			for (j = 0; j < N; j++)
				if (fabs(outs[k][j]) > x->x_dbg_peak[k])
					x->x_dbg_peak[k] = fabs(outs[k][j]);
		x->x_dbg_numins = numins;
		x->x_dbg_numouts = numouts;
		x->x_dbg_samples += N;
		if (x->x_dbg_samples >= x->x_sr) // about once per second
			qelem_set(x->x_dbg_qelem);
	}
}

static void zero_outs(double **outs, long nouts, long n)
{
	long i;
	for (i = 0; i < nouts; i++)
		memset(outs[i], 0, n * sizeof(double));
}

//%%%%%%%%%%%%%%%%%%%%%%%%%%% spatialisation %%%%%%%%%%%%%%%%%%%%%%%%%%%%//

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

// Panning for n outputs (1..16).
// The original listed each case by hand; this loop produces the same
// speaker order: out[0] at teta+0.5, then outputs going down
// (-1, -2, ... -n/2 deltas), then coming back up (+.. +1 delta).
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
	down = n / 2;          // number of outputs at teta+0.5 - k*delta, k=1..down
	up = n - 1 - down;     // number at teta+0.5 + k*delta, k=up..1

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

void synGranul_assist(t_synGranul *x, void *b, long m, long a, char *s)
{
	if (m == ASSIST_INLET) {
		switch (a) {
			case 0: snprintf_zero(s, 256, "(signal) rising zero-crossing triggers a grain; bang, grain, setenv..."); break;
			case 1: snprintf_zero(s, 256, "freq (float & signal)"); break;
			case 2: snprintf_zero(s, 256, "phase (float & signal)"); break;
			case 3: snprintf_zero(s, 256, "amp (float & signal)"); break;
			case 4: snprintf_zero(s, 256, "length in ms, negative = reversed envelope (float & signal)"); break;
			case 5: snprintf_zero(s, 256, "pan (float & signal)"); break;
			case 6: snprintf_zero(s, 256, "dist (float & signal)"); break;
		}
	} else {
		if (a < x->x_nouts)
			snprintf_zero(s, 256, "(signal) Output %ld", a + 1);
		else
			snprintf_zero(s, 256, "info out (voices...)");
	}
}
