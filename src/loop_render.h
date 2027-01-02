#pragma once
// What a pad with a loop of known tempo plays at the kit's tempo: the sound itself, or a render of
// it (slice, stretch, or fit when it is also transposed). The renders are cached by their key.

#include "audio_file.h"
#include "kit.h"

#include <string>

namespace scbeats
{

struct LoopRender
{
    SyncMode mode = SyncMode::Off; ///< Off: the sound plays as it is
    double scale = 1;              ///< the loop's new length over its old one, before the pad's tuning shortens it again
    int shift = 0;                 ///< semitones up

    explicit operator bool() const { return mode != SyncMode::Off; }
};

/// The loop's tempo as the grid counts it: at half time (feel 0.5) a 70 BPM loop is one of 140.
double FeltBpm(const Pad& pad, double soundBpm);
/// soundBpm 0: the sound's tempo is not known, and it plays as it is.
LoopRender LoopRenderFor(const Pad& pad, double soundBpm, double bpm);
std::string RenderKey(const std::string& assetId, const LoopRender& r);
/// slices: how many a loop was cut into, 0 for the other modes.
AudioPtr RenderLoop(const AudioBuffer& sound, const LoopRender& r, int* slices = nullptr);

} // namespace scbeats
