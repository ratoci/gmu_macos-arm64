# Changelog

## Unreleased

### New ports from gmu_objects-master
- `bufGranul~`, `liveGranul~`, `rand_dist_list`, `rand_dist_list~`, `idleubutton` ported to max-sdk-base, universal arm64/x86_64. Originals in `original/`, change lists in each `source/<name>/README.md`.
- bufGranul~: float inlets fixed (registered without `A_FLOAT`), class registered as `bufGranul~` with alias `bufgranul~`, `Z_NO_INPLACE`, reads past the end of sound and envelope buffers, stale loop points in the non-interpolated loop, polymode 3 bug, thread-safe `grain` queue, memory leaks.
- liveGranul~: `Z_NO_INPLACE`, NULL envelope crash, envelope reads past the end, record-buffer wrap off by one, thread-safe `grain` queue, `freeze` toggling, argument parsing, memory errors.
- rand_dist_list / rand_dist_list~: per-instance random generator, empty-list division by zero, `active`/default logic in the signal version.
- Added stub tests for bufGranul~, liveGranul~, rand_dist_list and rand_dist_list~; help patches; the GMU envelope files in `envelopes/`.

### synGranul~
- Added a `debug 1/0` message: posts the signal-inlet connection flags when audio starts, and once per second the number of inputs/outputs Max passes to perform, the highest active voice count and the peak level of each output. Used to diagnose silence with more than 2 outputs.
- Removed the help-patch note about 10-output pan routing (it was not the cause).

## 2026-12-16

### synGranul~
- Ported the GMEM v2.0 (2012) source to the current Max SDK: CMake + max-sdk-base, universal arm64/x86_64, `ext_main`, `t_buffer_ref` with sample locking and `notify`, per-instance info outlet (sent from a qelem), Pure Data code removed.
- Fixed: off-by-one signal-inlet detection in `dsp64`; perform wrote into its input vector; outputs not cleared without an envelope buffer; envelope reads past the end of the buffer; multichannel envelope buffers read as interleaved; out-of-range `<env#>` in `grain`; global info outlet shared between instances; panner 1-output fall-through; mismatched alloc/free; outputs limited to 1–16.
- Fixed after the first test in Max (no sound): set `Z_NO_INPLACE`. Max shared the input and output vectors, and clearing the outputs at the start of perform wiped the freq/amp/length inputs, so every grain was dropped.
- Added stub test (ASan/UBSan) and build/test scripts.
