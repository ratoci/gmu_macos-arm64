# rand_dist_list~

Port of GMEM's `rand_dist_list~` to the current Max SDK (universal arm64 + x86_64). The original is unchanged in `original/rand_dist_list~/`.

## What the object does

Signal version of `rand_dist_list`: outputs a random index drawn from a list of weights, held until the next draw. A new value is drawn on each rising zero-crossing of the input signal, or, when no signal is connected, at the rate set by the right inlet (Hz). `active 0` outputs the default value; `default <f>` sets it; `normalise <max>` as in `rand_dist_list`.

Arguments: `[rand_dist_list~ <default value> <rate Hz>]`

## Changes

- `ext_main`, `proxy_getinlet` for the rate inlet, an `int` method, `dsp64` uses the sample rate it is given, CMake project.
- Per-instance random generator (xorshift32) instead of `rand()`.
- The rate period is at least one sample (very high rates gave a period of 0).
- Behaviour change: the original condition for drawing values was `active OR no weights`, so with no weights it ran the draw loop on an empty list, and `active 0` had no effect once weights were set. Now values are drawn when the object is active and has weights; otherwise it outputs the default value.
