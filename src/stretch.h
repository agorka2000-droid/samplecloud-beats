#pragma once
// Time-stretching of a loop for the pads' tempo sync, the same two ways as the site
// (apps/web/src/scripts/stretch.worker.ts). Both keep the pitch:
// - slice: the loop is cut at its attacks (an onset detector on the high-frequency energy) and each
//   slice is put where it falls on the new tempo's grid, unchanged; a faster tempo cuts a slice
//   short with a short fade, a slower one leaves a gap. Clean on drums, rough on sustained sounds.
// - stretch: WSOLA (waveform-similarity overlap-add). Windows of ~46 ms are taken from the input at
//   the stretched rate, each one shifted by up to a quarter window to where it best continues the
//   previous one, and overlap-added. Reads wrap around, so the result still loops seamlessly.
// - fit (FitLoop): stretch that leaves the attacks as they are and on the beat, then a resampling
//   that transposes: for a loop with a shift (the site's Loop Mixer). A port of the site's stretch.ts.
// `scale` is the new length over the old (the loop's tempo / the kit's tempo).

#include "audio_file.h"

#include <vector>

namespace scbeats
{

/// Sample positions of the attacks of a mono signal, the first always 0.
std::vector<size_t> Onsets(const std::vector<float>& x, double sampleRate);

/// The loop cut at its attacks and laid on the new grid. slices: how many it was cut into.
AudioPtr SliceStretch(const AudioBuffer& in, double scale, int* slices = nullptr);

/// The loop time-stretched by WSOLA.
AudioPtr WsolaStretch(const AudioBuffer& in, double scale);

/// The loop in another tempo and key: `semitones` higher, its length times scale.
AudioPtr FitLoop(const AudioBuffer& in, double scale, int semitones);

} // namespace scbeats
