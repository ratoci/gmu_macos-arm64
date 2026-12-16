# Changelog

## 2026-12-16

### synGranul~
- Ported the GMEM v2.0 (2012) source to the current Max SDK: CMake + max-sdk-base, universal arm64/x86_64, `ext_main`, `t_buffer_ref` with sample locking and `notify`, per-instance info outlet (sent from a qelem), Pure Data code removed.
- Fixed: off-by-one signal-inlet detection in `dsp64`; perform wrote into its input vector; outputs not cleared without an envelope buffer; envelope reads past the end of the buffer; multichannel envelope buffers read as interleaved; out-of-range `<env#>` in `grain`; global info outlet shared between instances; panner 1-output fall-through; mismatched alloc/free; outputs limited to 1–16.
- Fixed after the first test in Max (no sound): set `Z_NO_INPLACE`. Max shared the input and output vectors, and clearing the outputs at the start of perform wiped the freq/amp/length inputs, so every grain was dropped.
- Added stub test (ASan/UBSan) and build/test scripts.
