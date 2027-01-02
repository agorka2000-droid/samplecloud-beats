#include "loop_render.h"

#include "stretch.h"

#include <cmath>
#include <cstdio>

namespace scbeats
{

double FeltBpm(const Pad& p, double soundBpm)
{
    return p.sync == SyncMode::Slice || p.sync == SyncMode::Stretch ? soundBpm / double(p.feel) : soundBpm;
}

LoopRender LoopRenderFor(const Pad& p, double soundBpm, double bpm)
{
    LoopRender r;
    if ((p.sync != SyncMode::Slice && p.sync != SyncMode::Stretch) || soundBpm <= 0 || bpm <= 0) return r;
    // tuned up it is read faster: as much longer, so that it still takes its bars
    const double scale = FeltBpm(p, soundBpm) / bpm * std::pow(2.0, double(p.tune) / 12);
    const int shift = p.sync == SyncMode::Stretch ? p.shift : 0;
    if (std::fabs(scale - 1.0) < 0.0005 && !shift) return r;
    r.mode = p.sync;
    r.scale = scale;
    r.shift = shift;
    return r;
}

std::string RenderKey(const std::string& assetId, const LoopRender& r)
{
    char b[64];
    std::snprintf(b, sizeof b, "|%s|%.5f|%d", SyncKey(r.mode), r.scale, r.shift);
    return assetId + b;
}

AudioPtr RenderLoop(const AudioBuffer& sound, const LoopRender& r, int* slices)
{
    if (slices) *slices = 0;
    if (r.mode == SyncMode::Slice) return SliceStretch(sound, r.scale, slices);
    return r.shift ? FitLoop(sound, r.scale, r.shift) : WsolaStretch(sound, r.scale);
}

} // namespace scbeats
