# liveGranul~

Port of GMEM's `liveGranul~` (64-bit version, `LiveGranul~.c`) to the current Max SDK, built as a universal binary (arm64 + x86_64). The original is unchanged in `original/liveGranul~/`.

## What the object does

Live granulation. The left signal inlet is recorded continuously into an internal circular buffer (10 s by default) and grains are read from it with a delay behind the write position. Grains are triggered by a rising zero-crossing on the second inlet, by `bang`, or by a `grain` message. Inlets 3–8 set delay (ms), transpos, amp, length (ms, negative = reversed envelope), pan and dist, as floats or signals. The `constraint` mode keeps grains from reading past the write position: `constraint 1` (default) moves the delay, `constraint 0` shortens the grain. `freeze 1` stops recording after a short pad, `freeze 0` resumes.

Arguments: `[liveGranul~ <envelope buffer> <outputs 1-16> <buffer size in ms (float)>]`

Messages: `bang`, `grain <offset ms> <delay ms> <detune> <amp> <length ms> <pan> <dist> <envbuffer#>`, `setenv [<#>] <buffer>`, `envbuffer <#>`, `freeze 0/1`, `constraint 0/1`, `nvoices <n>`, `sinterp 0/1`, `clear` / `panic`, `poll 0/1`, `info <n>`, `tellme`.

## Changes from the original

API updates: `ext_main`, `t_buffer_ref` with per-vector locking and `notify`, `proxy_getinlet`, `sysmem_*`, `snprintf_zero`, CMake project.

Bug fixes (these change behaviour compared with the original binary):

1. **`Z_NO_INPLACE` set** (see bufGranul~/synGranul~).
2. **Perform wrote into its input vector** (`t_xing[0] = 1.` for `bang`). Replaced by a flag.
3. **No envelope buffer**: the original went on with a NULL envelope (crash). It now records and outputs silence.
4. **Envelope reads past the end** (index+1, `frames/len` with the float length inlet, negative indexes when reading backward). Clamped; multichannel envelope buffers read on channel 1 only.
5. **Wrap of the record buffer read index** used a macro that returned the buffer size for negative multiples of it (one past the end). Replaced with a correct modulo.
6. **`grain` message**: wrote the voice arrays from the message thread; an out-of-range `<envbuffer#>` read outside the arrays; a negative offset wrote before the output vector. Now queued and checked.
7. **Zero or negative grain length** (possible with `constraint 0`) gave an infinite envelope step; `constraint 0` with `freeze` and transpos 0 divided by zero. Such grains are skipped / not limited.
8. **Envelope buffer argument**: the name was stored at the argument's position and then cleared unless it was the first argument. The first symbol argument is now used wherever it is. The object also loads without arguments.
9. **`freeze 1` twice unfroze** (it toggled). `freeze 1` freezes, `freeze 0` unfreezes.
10. Memory: `Vhp` freed with the wrong count, `x_hp` never freed, DSP not stopped before freeing. Fixed. Info outlet written from a qelem.
11. Default buffer size is 10 s at the current sample rate (the original used 441000 frames whatever the rate). The size argument still sets it, clamped to 22050–4410000 frames.
12. NaN or huge signal values are ignored instead of overflowing the read index.

Unchanged: default pan 0 (integer `1/(n*2)` in the original).
