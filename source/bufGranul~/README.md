# bufGranul~

Port of GMEM's `bufGranul~` (2017 64-bit version, source files `bufGranul2~.h`, `bufGranul2~.c`, `bufGranul2~_DSP.c`) to the current Max SDK, built as a universal binary (arm64 + x86_64). The three source files are merged into `bufGranul~.c`. The original is unchanged in `original/bufGranul~/`.

## What the object does

Granulation of sound files held in `buffer~` objects (up to 512 sound buffers and 512 envelope buffers). Each grain reads a sound buffer from a start position at a given transposition, shaped by an envelope buffer, and is panned over 1–16 outputs. Grains are triggered by a rising zero-crossing on the left signal inlet, by `bang`, or by a `grain` message. Inlets 2–8 set begin (ms), transpos, amp, length (ms, negative = reversed envelope), pan, dist and sound buffer number, as floats or signals.

Arguments: `[bufGranul~ <sound buffer> <envelope buffer> <outputs 1-16> <buffer channel offset>]`

Messages: `bang`, `grain <delay ms> <begin ms> <detune> <amp> <length ms> <pan> <dist> <buffer#> <envbuffer#>`, `set [<#>] <buffer>`, `setenv [<#>] <buffer>`, `envbuffer <#>`, `loop 0/1`, `loop 1 <begin ms> <end ms>`, `sinterp 0/1/2` (none / linear / windowed sinc), `nvoices <n>` (max 511), `polymode 0-3` (wait / round robin / kill oldest / kill longest remaining), `kill <voice>`, `killall` (fade out over one vector), `clear` / `panic`, `bchan_offset <n>`, `poll 0/1`, `info <n>`, `tellme`.

Sound buffer 0 and envelope buffer 0 must exist, otherwise the object outputs silence.

## Changes from the original

API updates:

- `t_buffer` struct access (`s_thing`, `b_samples`, `b_frames`, `b_nchans`, `b_sr`, `b_filename`, `b_valid`, `b_inuse`) replaced with `t_buffer_ref`, `buffer_locksamples()` and the `buffer_get…()` functions. Used buffers are locked for each signal vector; the object handles `notify`.
- `sprintf` / `post` / `error` / `z_in` replaced with `snprintf_zero`, `object_error`, `proxy_getinlet`.
- CMake project with `max-sdk-base` instead of the Xcode project.

Bug fixes (these change behaviour compared with the original binary):

1. **Float inlets did not work.** The `float` method was registered without `A_FLOAT`, so the value it received was undefined (on arm64 it is whatever is in a floating-point register). Fixed, and an `int` method added.
2. **Class name.** The 2017 build registered `bufgranul~`, while the file and the help patch use `bufGranul~`. Both names are registered now.
3. **`Z_NO_INPLACE` set.** Without it Max can share input and output memory, and clearing the outputs would clear the inputs (the same cause as the silent first synGranul~ test).
4. **Perform wrote into its input vector** (`in[0] = 1.` for `bang`). Replaced by a flag.
5. **Reads past the end of the sound buffer**: linear interpolation read index+1 at the last frame (looped and not looped), the non-looped read could reach index `frames`, and the sinc read clamped to `frames` instead of `frames-1`.
6. **Non-interpolated loop used stale loop points** from the last vector in which `loop` was on. Turning loop off while grains played could divide by zero. Loop points are now computed per voice, as in the other modes.
7. **Sinc normalisation index could be -1** for transpositions above ~16000×. Clamped.
8. **Envelope reads past the end** (index+1, and `frames/len` instead of `(frames-1)/len` with the float length inlet), and multichannel envelope buffers were read as interleaved. Now clamped, channel 1 only.
9. **`polymode 3` used the wrong variable** (the longest remaining grain was compared against the age), and modes 1–3 could kill an uninitialised voice number. Fixed.
10. **`grain` message**: it wrote the voice arrays from the message thread while perform read them; an out-of-range `<envbuffer#>` read outside the arrays; a negative delay wrote before the start of the output vector; length 0 gave an infinite envelope step. Grain messages now go through a queue read by the next vector; values are checked.
11. **Kill fade-out** used a 4096-value table, overrun with larger vectors. Computed per vector now.
12. Memory: buffers freed before DSP stopped, five tables never freed. Fixed. `nvoices` above 511 now means 511 (it was set to 256). The info outlet is written from a qelem, not the audio thread; buffer length in `info` uses the buffer's sample rate (it assumed 44.1 kHz). NaN or huge signal values are ignored instead of overflowing the read index.

Unchanged: the default pan is 0 (the original computed `1/(n*2)` in integer arithmetic, which is 0; with 2 outputs this is hard left).

The help patch loaded `gmu.env.trapez05.aif`, which is not in the envelope set; the copy in `help/` uses `gmu.env.trapez10.aif`.
