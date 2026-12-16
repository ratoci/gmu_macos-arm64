# synGranul~

Port of GMEM's `synGranul~` (v2.0, 2012) to the current Max SDK, built as a universal binary (arm64 + x86_64) for Max 8/9 on Apple Silicon and Intel Macs.

The 2012 source is kept unchanged in `original/synGranul~/` at the top of this repository.

## What the object does

Sine-wave granular synthesis. Each grain is a sine oscillator (computed with the "magic circle" recursion) shaped by an envelope read from a `buffer~`. Grains are triggered by a rising zero-crossing on the left signal inlet, by `bang`, or by a `grain` message. Inlets 2–7 set freq, phase, amp, length (ms, negative = reversed envelope), pan and dist, as floats or signals. Output is panned over 1–16 channels.

Arguments: `[synGranul~ <envelope buffer name> <number of outputs>]`

Messages: `bang`, `grain <delay ms> <freq> <phase> <amp> <length ms> <pan> <dist> <env#>`, `setenv <#> <buffer name>`, `envbuffer <#>`, `nvoices <n>`, `sinterp 0/1`, `clear` / `panic`, `poll 0/1`, `info <n>`, `tellme`, `debug 0/1` (posts per-output peak levels and DSP setup to the Max console).

## Build

See the top-level README. The help patch is `help/synGranul~.maxhelp`.

## Why the 2012 binary does not load natively

The `.mxo` in the original folder contains i386 and x86_64 code only. Max on Apple Silicon runs natively as arm64 and will not load it. It loads only if Max is started under Rosetta ("Open using Rosetta" in Finder), which also forces every other external and Max for Live to run under Rosetta.

## Changes from the 2012 source

API updates (required by the current SDK):

- `main()` → `ext_main()`.
- Direct `t_buffer` struct access (`s_thing`, `b_samples`, `b_frames`, `b_valid`, `b_inuse`) replaced with `t_buffer_ref` / `buffer_locksamples()`. Direct access is deprecated and not reliable in current Max. Buffers are locked for the duration of each signal vector, and the object handles the `notify` message so it follows buffers that are renamed, reloaded or deleted.
- `t_freebytes`, `error()`, `sprintf` and direct `z_in` reads replaced with `sysmem_freeptr`, `object_error`, `snprintf_zero` and `proxy_getinlet`.
- Old Xcode project (i386/x86_64, macOS 10.7 SDK) replaced with a CMake project using `max-sdk-base`.
- The Pure Data code paths (`#ifdef ARCH_PD`) were removed. They no longer compiled against the 64-bit perform routine anyway.

Fix after the first test in Max (no sound): the object now sets `Z_NO_INPLACE`. Without it, Max can give the object the same memory for inputs and outputs. The port clears the outputs at the start of each vector, which then also cleared the freq/amp/length signals, so every grain had zero length and was dropped. The stub test now simulates shared input/output memory to catch this.

Bug fixes (these change behaviour compared with the 2012 binary):

1. **Signal-inlet detection was off by one.** `dsp64` read `count[2]`…`count[8]` for inlets 2–8 instead of `count[1]`…`count[6]`. In the 2012 build a signal in the freq inlet was used only when the phase inlet was also connected, and so on along the row; the dist inlet's flag came from `count[7]`, which belongs to the outlets.
2. **The perform routine wrote into its input vector** (`in[0] = 1.` to simulate a trigger on `bang`). Inputs are read-only in current Max. A local flag now does the same thing.
3. **Output was not cleared when the envelope buffer was missing.** The outputs then held whatever was in the vector. They are now set to zero.
4. **Envelope reads could run past the end of the buffer** (interpolation reads index+1; the float-length path used `frames/len` instead of `(frames-1)/len`; a buffer resized while grains play). Read indices are now clamped to the buffer.
5. **Multichannel envelope buffers were read as interleaved data**, which gave a wrong envelope for a stereo buffer. Channel 1 is now read.
6. **`grain … <env#>` with a number outside 0–63** read outside the array. Out-of-range or empty slots now fall back to envelope 0.
7. **The info outlet, `poll` state and info list were global variables** shared by all instances, so with two `synGranul~` objects in a patch the info went to the last one created. They are now per instance. The voice count is sent from a qelem instead of from the audio thread.
8. **The panner's 1-output case fell through into the 2-output case** and wrote past its 1-element array. The 16 hand-written cases are replaced by a loop that produces the same gains for 2–16 outputs (checked against the original code for 2–16 outputs over a range of pan and distance values).
9. **Freeing memory**: `Vhp` was freed with the wrong count and size, and some arrays were allocated with `sysmem_newptr` but freed with `t_freebytes`. All allocation and freeing now use `sysmem_newptrclear` / `sysmem_freeptr`.
10. Number of outputs is limited to 1–16 (the panner only handles 16). `tellme` no longer crashes when an envelope slot between two set slots is empty. A grain is set active only after all its parameters are written.

## Testing

`scripts/test.sh` runs `tests/synGranul~/` with stub Max functions under AddressSanitizer and UndefinedBehaviorSanitizer: bang grains, `grain` messages (reversed, delayed, out-of-range envelope), stereo envelope buffer, signal triggering with signal-rate freq and length, shared input/output memory, buffer resized and removed during playback, 1/3/8/16 outputs, and freeing. It also checks the panner against the original 2012 code. It does not replace listening in Max.

## License

The source carries "GMEM 2002-2004", "Copyright © 2012 synGranul~ v2.0 Zorglub GMEM Marseille" and the authors Laurent Pottier, Loïc Kessous, Charles Bascou and Léopold Frey, with no license text. See the top-level README.
