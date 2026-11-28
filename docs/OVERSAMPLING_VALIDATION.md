# Oversampling evaluation plan

This document defines the validation gate before enabling selectable 1x/2x/4x processing in SSL9000 Channel and SSL9000 Master.

## Current baseline

The current `DynamicSaturation` processes the host-rate stereo buffer directly. Its envelope follower and waveshaper use double-precision intermediate calculations, but the plugin does not currently oversample. No alias-reduction result is claimed for the baseline.

## JUCE implementation constraints

- Target JUCE 8.0.6, pinned in `CMakeLists.txt`.
- Use separate preallocated `juce::dsp::Oversampling<float>` and `juce::dsp::Oversampling<double>` instances. Never allocate or rebuild oversamplers in `processBlock`.
- Call `initProcessing(maximumBlockSize)` during preparation and reset the processing state when the host re-prepares the plugin.
- Use `processSamplesUp`, run the nonlinear saturation at the oversampled rate, then call `processSamplesDown`.
- Query the actual latency after initialization. The host-facing latency must remain stable when quality is changed; do not expose a live selector until all modes are aligned to a common reported latency and switching is click-safe.
- Keep float and double host paths supported. Keep the saturation/envelope calculations in double precision.
- Do not add inter-plugin routing, shared memory, Console Link, or cross-channel crosstalk.

## Measurement protocol

Run each plugin and each quality mode with identical input, parameter values, sample rate, and block size. Capture output in floating point and compare against the 1x baseline.

1. **High-frequency sine sweep:** sweep 8 kHz to 20 kHz at several input levels and drive settings. Measure harmonic and folded components below Nyquist.
2. **Two-tone intermodulation:** use two high-frequency tones with non-coherent frequencies; measure in-band intermodulation products.
3. **Impulse and latency:** measure impulse response, peak position, tail, and reported plugin latency. Confirm the DAW's plugin delay compensation aligns parallel paths.
4. **Level matching:** compare outputs after loudness/RMS matching so that a louder result is not mistaken for better quality.
5. **CPU:** measure steady-state processing time at 44.1, 48, 96, and 192 kHz, with representative block sizes (64, 128, 256, 512).
6. **Switching:** automate each quality transition during sustained audio and inspect discontinuities/clicks and latency stability.

## Acceptance criteria

- No audio-thread allocations or locks in any processing mode.
- Identical host-reported latency in all selectable modes, with correct impulse alignment.
- No clicks or state corruption when quality changes.
- Measurable reduction of alias products at 2x and/or 4x compared with 1x under nonlinear drive; publish the measured results rather than assuming improvement.
- CPU cost documented for both plugins and both host sample formats.
- Windows x64 VST3 CI succeeds before merging.

## Current status

Planning and API verification only. No oversampling code or quality selector has been enabled yet, and no aliasing or CPU measurements have been recorded.
