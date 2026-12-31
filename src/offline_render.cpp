#include "offline_render.h"

#include "stretch.h"

#include <algorithm>
#include <cmath>

namespace scbeats
{

namespace
{
constexpr uint32_t kBlock = 512;
constexpr double kQuiet = 3.2e-4;  // -70 dBFS: the tail is over
constexpr double kPreroll = 0.5;   // silence first: the effects' smoothed settings arrive
constexpr double kFade = 0.3;      // of a tail that is cut
constexpr int kEventsAtOnce = 256; // the engine's command queue holds 511
} // namespace

OfflineResult RenderOffline(const OfflineJob& job, const std::atomic<bool>* cancel)
{
    OfflineResult out;
    const double sr = job.rate;

    auto prog = std::make_unique<Program>();
    std::map<std::string, AudioPtr> stretched;
    for (int i = 0; i < kPads; ++i)
    {
        const Pad& p = job.kit.pads[size_t(i)];
        prog->pads[size_t(i)] = p;
        const auto sound = job.sounds.find(p.assetId);
        if (!p.HasSound() || sound == job.sounds.end() || !sound->second) continue;
        if (std::none_of(job.hits.begin(), job.hits.end(), [&](const PadHit& h) { return h.pad == i; })) continue;
        AudioPtr play = sound->second;
        const auto own = job.soundBpm.find(p.assetId);
        const double soundBpm = own == job.soundBpm.end() ? 0 : own->second;
        prog->base[size_t(i)] = play;
        prog->soundBpm[size_t(i)] = soundBpm;
        if (const double scale = StretchScale(p, soundBpm, job.bpm); scale > 0)
        {
            AudioPtr& s = stretched[p.assetId + "|" + SyncKey(p.sync)];
            if (!s) s = p.sync == SyncMode::Slice ? SliceStretch(*play, scale) : WsolaStretch(*play, scale);
            if (s)
            {
                play = s;
                prog->renderedBpm[size_t(i)] = job.bpm;
            }
        }
        prog->play[size_t(i)] = play;
        if (cancel && *cancel) return out;
    }

    // what happens when, in frames; at the same moment a pad is let go before it is hit again. Each
    // hit has a number: its end lets go of it alone, not of one that overlaps it on the same pad
    struct Event
    {
        long long at;
        bool down;
        int pad, velocity;
        uint32_t hit;
    };
    std::vector<Event> events;
    for (const auto& h : job.hits)
    {
        const uint32_t hit = uint32_t(events.size() / 2 + 1);
        const long long at = std::llround(h.start * sr);
        events.push_back({at, true, h.pad, h.velocity, hit});
        events.push_back({std::max(at + 1, std::llround((h.start + h.length) * sr)), false, h.pad, 0, hit});
    }
    std::stable_sort(events.begin(), events.end(), [](const Event& a, const Event& b) { return a.at != b.at ? a.at < b.at : !a.down && b.down; });

    auto engine = std::make_unique<Engine>();
    engine->Prepare(sr, kBlock);
    engine->Publish(std::move(prog));

    const long long skip = std::llround(job.skip * sr);
    const long long end = std::llround((job.skip + job.seconds) * sr);
    const long long last = end + std::llround(std::max(0.0, job.tailMax) * sr);
    const long long quietRun = std::llround(0.2 * sr);
    auto& ch = out.audio.channels;
    ch.assign(2, {});
    for (auto& c : ch) c.reserve(size_t(end - skip));
    out.audio.sampleRate = sr;

    float l[kBlock], r[kBlock];
    long long quiet = 0;
    size_t next = 0;
    // time 0 is the first step; the pre-roll before it is not kept
    for (long long at = -std::llround(kPreroll * sr); at < last;)
    {
        if (cancel && *cancel) return {};
        // the engine takes commands at the start of a block: a block ends where something happens
        for (int queued = 0; next < events.size() && events[next].at <= at;)
        {
            const Event& e = events[next++];
            e.down ? engine->PadDown(e.pad, e.velocity, e.hit) : engine->PadUp(e.pad, e.hit);
            if (++queued % kEventsAtOnce == 0) engine->BeginBlock(0, job.bpm); // takes them, renders nothing
        }
        long long to = std::min(last, at + kBlock);
        if (at < 0) to = std::min<long long>(to, 0);
        if (at < end) to = std::min(to, end);
        if (next < events.size()) to = std::min(to, events[next].at);
        const uint32_t n = uint32_t(to - at);
        engine->BeginBlock(n, job.bpm);
        engine->RenderVoices(0, n);
        engine->EndBlock(l, r, n, job.fx, job.bpm);
        const long long keepFrom = std::max(at, skip);
        if (at >= 0 && keepFrom < to)
        {
            ch[0].insert(ch[0].end(), l + (keepFrom - at), l + n);
            ch[1].insert(ch[1].end(), r + (keepFrom - at), r + n);
        }
        at = to;
        if (at <= end) continue;
        bool sound = false;
        for (uint32_t i = 0; i < n && !sound; ++i) sound = std::fabs(l[i]) > kQuiet || std::fabs(r[i]) > kQuiet;
        quiet = sound ? 0 : quiet + n;
        if (quiet >= quietRun) return out;
    }
    if (job.tailMax > 0)
    {
        out.tailCut = true;
        const size_t frames = ch[0].size(), fade = std::min(frames, size_t(std::min(kFade, job.tailMax) * sr));
        for (size_t i = 0; i < fade; ++i)
            for (auto& c : ch) c[frames - fade + i] *= float(1.0 - double(i + 1) / double(fade));
    }
    return out;
}

} // namespace scbeats
