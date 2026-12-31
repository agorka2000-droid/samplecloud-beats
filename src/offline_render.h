#pragma once
// Renders pad hits to memory with an Engine of its own, as fast as the computer can: the same
// voices, tempo sync and effects the plugin plays, without touching what it plays now. Call it on
// any thread but the audio thread.

#include "engine.h"
#include "pattern.h"

#include <atomic>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace scbeats
{

struct OfflineJob
{
    KitData kit;
    std::map<std::string, AudioPtr> sounds; ///< decoded, by asset id; a pad without one is silent
    std::map<std::string, double> soundBpm; ///< the loops' own tempos, where known
    FxSettings fx;
    double bpm = 120;
    int rate = 48000;
    std::vector<PadHit> hits; ///< in time order
    double skip = 0;    ///< seconds rendered and left out at the start (a loop's lead-in)
    double seconds = 0; ///< what is kept after them
    double tailMax = 0; ///< then up to this much more, until it is quiet
};

struct OfflineResult
{
    AudioBuffer audio;    ///< two channels
    bool tailCut = false; ///< it still sounded at tailMax and was faded out
};

/// cancel (may be null) ends it early with an empty result.
OfflineResult RenderOffline(const OfflineJob& job, const std::atomic<bool>* cancel = nullptr);

} // namespace scbeats
