# rand_dist_list

Port of GMEM's `rand_dist_list` to the current Max SDK (universal arm64 + x86_64). The original is unchanged in `original/rand_dist_list/`.

## What the object does

Random index from a list of weights. Send a list of weights (e.g. `1 0 3`); each `bang` outputs an index (0, 1, 2…) drawn with probability proportional to its weight. `normalise <max>` scales the output to `max * index / number of weights`; `normalise 0` turns that off. Up to 4096 weights.

## Changes

- `ext_main`, `long` argument counts, `snprintf_zero` in assist, CMake project.
- Each instance has its own random generator (xorshift32, seeded per instance) instead of the C library `rand()`, whose state is shared by every object in Max.
- `normalise` with an empty list output a division by zero (NaN/inf); it now outputs 0.
