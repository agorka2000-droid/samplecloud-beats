// Live: pads that start, repeat and stop on a grid of beats, as clips do in Ableton Live. The grid is
// the song's while it runs (SongGrid, from the host), else one that begins with the first pad.
//
// RenderVoices stops at every start, repeat and stop on its way, so they fall on their exact frame
// whatever the block size. A loop repeats on the grid, not where its buffer ends: files are seldom
// exactly a bar long, and loops running free would drift apart.
//
// All of this runs on the audio thread and allocates nothing.

#include "engine.h"

#include <algorithm>
#include <cmath>

namespace scbeats
{

namespace
{
constexpr double kJumpBeats = 0.02;    ///< the song is somewhere else than where it was going
constexpr double kSeamSeconds = 0.002; ///< a buffer that ends this close to the repeat just goes round
} // namespace

long long Engine::LiveFrame(double beat) const { return std::llround((beat - m_liveBeat) / m_livePerFrame); }

double Engine::LiveNow() const { return m_liveBeat + double(m_frame) * m_livePerFrame; }

/// The last grid line of this step at or before a beat (half a frame of tolerance).
double Engine::LiveLine(double beat, double step) const
{
    return m_liveOrigin + std::floor((beat - m_liveOrigin) / step + 0.5 * m_livePerFrame / step) * step;
}

bool Engine::LiveSounds(int pad) const
{
    for (const auto& v : m_voices)
        if (v.active && v.live && v.pad == pad && v.stage != Voice::Stage::Release) return true;
    return false;
}

bool Engine::LiveIdle() const
{
    for (const auto& w : m_waits)
        if (w.what != LiveWait::What::None) return false;
    for (const auto& v : m_voices)
        if (v.active && v.live && v.stage != Voice::Stage::Release) return false;
    return true;
}

void Engine::LiveStopAll()
{
    for (auto& w : m_waits) w.what = LiveWait::What::None;
    for (auto& v : m_voices)
        if (v.active && v.live && v.stage != Voice::Stage::Release) Release(v, 0.02f);
}

void Engine::LiveBegin(uint32_t frames, double bpm, const SongGrid& song)
{
    m_frame = 0;
    m_blockFrames = frames;
    const double expected = m_liveNext;
    m_livePerFrame = std::max(1.0, bpm) / 60.0 / m_sr;
    const bool on = m_current && m_current->live;
    // switched off, or the song stopped: what it started stops too
    if ((m_liveOn && !on) || (m_liveSong && !song.running)) LiveStopAll();
    m_liveOn = on;
    m_liveBar = song.barBeats > 0 ? song.barBeats : 4;
    if (song.running)
    {
        const bool jumped = !m_liveSong || std::fabs(song.beat - expected) > kJumpBeats;
        const double before = m_liveOrigin;
        m_liveBeat = song.beat;
        m_liveOrigin = song.origin;
        if (on && jumped) LiveJump(song.beat - expected, before);
    }
    else
        m_liveBeat = expected;
    m_liveSong = song.running;
    m_liveNext = m_liveBeat + double(frames) * m_livePerFrame;
}

/// The beat is another one than expected: the loops move with it by whole bars, and the rest at once.
void Engine::LiveJump(double delta, double originBefore)
{
    const double origins = m_liveOrigin - originBefore;
    const double shift = origins + std::round((delta - origins) / m_liveBar) * m_liveBar;
    std::array<bool, kVoices> moved{};
    for (size_t i = 0; i < m_voices.size(); ++i)
    {
        Voice& v = m_voices[i];
        if (moved[i] || !v.active || !v.live || v.lenBeats <= 0 || v.stage == Voice::Stage::Release) continue;
        v.anchor += shift;
        double phase = std::fmod(m_liveBeat - v.anchor, v.lenBeats);
        if (phase < 0) phase += v.lenBeats;
        v.anchor = m_liveBeat - phase;
        const double pos = v.from + phase / m_livePerFrame * RateOf(v);
        if (std::fabs(pos - v.pos) < 0.005 * v.buf->sampleRate) continue;
        Voice* n = CrossFade(v);
        n->pos = pos;
        moved[size_t(n - m_voices.data())] = true;
    }
    for (auto& w : m_waits)
        if (w.what != LiveWait::What::None)
        {
            const double line = LiveLine(m_liveBeat, w.step);
            w.at = m_liveBeat - line < m_livePerFrame ? line : line + w.step;
        }
}

/// The voice goes on as another one, which fades in quickly while this one fades out.
Engine::Voice* Engine::CrossFade(Voice& v)
{
    Voice copy = v;
    Release(v, 0.006f);
    Voice* n = FreeVoice();
    *n = copy;
    n->fade = 0;
    n->fadeStep = float(1.0 / (0.0015 * m_sr));
    n->serial = ++m_serial;
    return n;
}

/// A hit of a pad with a step. False: not for the grid, it plays as it is.
bool Engine::LiveHit(int pad, int velocity, uint32_t hit)
{
    if (!m_liveOn) return false;
    const Pad& p = m_current->pads[size_t(pad)];
    const double step = LiveStepBeats(m_current->liveStep[size_t(pad)], m_liveBar);
    LiveWait& w = m_waits[size_t(pad)];
    const bool loop = m_current->liveLoop[size_t(pad)];
    const bool toggles = loop && p.mode != PadMode::Gate;
    if (step <= 0)
    {
        // set to start at once while its loop was going: the hit ends that
        if (!toggles || !LiveSounds(pad)) return false;
        w.what = LiveWait::What::None;
        for (auto& v : m_voices)
            if (v.active && v.live && v.pad == pad) Release(v, std::max(0.01f, p.release));
        return true;
    }
    if (!p.HasSound() || !m_current->play[size_t(pad)]) return false;
    if (toggles)
    {
        if (w.what != LiveWait::What::None) // waits to start: not after all; waits to stop: it plays on
        {
            w.what = LiveWait::What::None;
            return true;
        }
        if (LiveSounds(pad))
        {
            LiveStop(pad, step);
            return true;
        }
    }
    // the first one: the grid begins with it
    if (!m_liveSong && LiveIdle())
    {
        m_liveBeat = -double(m_frame) * m_livePerFrame;
        m_liveOrigin = 0;
        m_liveNext = m_liveBeat + double(m_blockFrames) * m_livePerFrame;
    }
    // of two waiting in one choke group the last one hit starts
    if (p.choke)
        for (int i = 0; i < kPads; ++i)
            if (m_waits[size_t(i)].what == LiveWait::What::Start && m_current->pads[size_t(i)].choke == p.choke) m_waits[size_t(i)].what = LiveWait::What::None;
    const double now = LiveNow(), line = LiveLine(now, step);
    const double late = std::max(0.0, (now - line) / m_livePerFrame);
    w = {LiveWait::What::Start, line + step, step, velocity, hit};
    if (late <= m_liveLate.load(std::memory_order_relaxed) * m_sr)
    {
        w.what = LiveWait::What::None;
        LiveStart(pad, velocity, hit, line, late);
    }
    return true;
}

/// The pad was let go. False: nothing for the grid to do.
bool Engine::LiveLetGo(int pad)
{
    if (!m_liveOn) return false;
    const double step = LiveStepBeats(m_current->liveStep[size_t(pad)], m_liveBar);
    if (step <= 0) return false;
    const bool loop = m_current->liveLoop[size_t(pad)];
    if (m_current->pads[size_t(pad)].mode != PadMode::Gate) return loop;
    if (m_waits[size_t(pad)].what == LiveWait::What::Start)
    {
        m_waits[size_t(pad)].what = LiveWait::What::None;
        return true;
    }
    if (!loop) return false;
    if (LiveSounds(pad)) LiveStop(pad, step);
    return true;
}

void Engine::LiveStop(int pad, double step)
{
    const double now = LiveNow(), line = LiveLine(now, step);
    const bool atOnce = (now - line) / m_livePerFrame <= m_liveLate.load(std::memory_order_relaxed) * m_sr;
    m_waits[size_t(pad)] = {LiveWait::What::Stop, atOnce ? line : line + step, step, 0, 0};
}

/// late: frames since the grid line it belongs to; it starts that far in.
void Engine::LiveStart(int pad, int velocity, uint32_t hit, double line, double late)
{
    Voice* v = Start(pad, velocity, hit);
    if (!v) return;
    v->live = true;
    v->anchor = line;
    v->pos += late * RateOf(*v);
    v->sound = m_current->base[size_t(pad)].get();
    if (!m_current->liveLoop[size_t(pad)]) return;
    // its length on the grid; with an unknown tempo it repeats as long as it is
    v->lenBeats = m_current->liveBeats[size_t(pad)];
    v->loop = v->lenBeats <= 0;
    LiveSeam(*v);
}

/// A loop that ends well before its repeat fades out instead of clicking.
void Engine::LiveSeam(Voice& v) const
{
    const double plays = (v.to - v.from) / RateOf(v), repeat = v.lenBeats / m_livePerFrame;
    v.cutFade = v.lenBeats > 0 && plays < repeat - kSeamSeconds * m_sr;
}

/// The loop's next time round, with what the pad plays now.
void Engine::LiveRepeat(Voice& v)
{
    const size_t pad = size_t(v.pad);
    const Pad& p = m_current->pads[pad];
    const AudioPtr& buf = m_current->play[pad];
    v.anchor += v.lenBeats;
    // nothing there, or no loop any more (cut to a piece, taken off the grid): this was its last time round
    if (!p.HasSound() || !buf || !buf->Frames() || !m_current->liveLoop[pad]) return Release(v, 0.01f);
    const double frames = double(buf->Frames());
    const double a = std::min(p.start, p.end) * frames, b = std::max(p.start, p.end) * frames;
    if (b - a < 0.002 * buf->sampleRate) return Release(v, 0.01f);
    Voice* n = &v;
    // at its end anyway: round it goes; else (longer than its bars, another sound or tempo) over into the new one
    if (buf != v.buf || a != v.from || std::fabs(v.pos - v.to) > kSeamSeconds * buf->sampleRate) n = CrossFade(v);
    n->buf = buf;
    n->from = a;
    n->to = b;
    n->pos = a;
    n->sound = m_current->base[pad].get();
    if (m_current->liveBeats[pad] > 0) n->lenBeats = m_current->liveBeats[pad];
    LiveSeam(*n);
}

/// Its loop has been rendered for the tempo (or the tuning) meanwhile: on with that, where the grid is now.
void Engine::LiveFollow(Voice& v)
{
    const size_t pad = size_t(v.pad);
    const Pad& p = m_current->pads[pad];
    const AudioPtr& buf = m_current->play[pad];
    // another sound or length waits for the next time round
    if (!m_current->fits[pad] || !buf || buf == v.buf || !buf->Frames() || !p.HasSound() || !m_current->liveLoop[pad] ||
        v.sound != m_current->base[pad].get() || std::fabs(m_current->liveBeats[pad] - v.lenBeats) > 1e-6)
        return;
    const double frames = double(buf->Frames());
    const double a = std::min(p.start, p.end) * frames, b = std::max(p.start, p.end) * frames;
    if (b - a < 0.002 * buf->sampleRate) return;
    Voice* n = CrossFade(v);
    n->buf = buf;
    n->from = a;
    n->to = b;
    n->pos = a + std::max(0.0, LiveNow() - n->anchor) / m_livePerFrame * RateOf(*n);
    LiveSeam(*n);
}

/// Does what is due at the frame; the frame of what comes next, or `to`.
uint32_t Engine::LiveRun(uint32_t from, uint32_t to)
{
    const auto due = [&](double beat) { return LiveFrame(beat) <= (long long)from; };
    // stops before repeats, repeats before starts
    for (int i = 0; i < kPads; ++i)
    {
        LiveWait& w = m_waits[size_t(i)];
        if (w.what != LiveWait::What::Stop || !due(w.at)) continue;
        w.what = LiveWait::What::None;
        for (auto& v : m_voices)
            if (v.active && v.live && v.pad == i && v.stage != Voice::Stage::Release) Release(v, std::max(0.01f, m_current->pads[size_t(i)].release));
    }
    for (auto& v : m_voices)
        if (v.active && v.live && v.lenBeats > 0 && v.stage != Voice::Stage::Release && due(v.anchor + v.lenBeats)) LiveRepeat(v);
    for (auto& v : m_voices)
        if (v.active && v.live && v.lenBeats > 0 && v.stage != Voice::Stage::Release && v.buf != m_current->play[size_t(v.pad)]) LiveFollow(v);
    for (int i = 0; i < kPads; ++i)
    {
        LiveWait& w = m_waits[size_t(i)];
        if (w.what != LiveWait::What::Start || !due(w.at)) continue;
        const LiveWait now = w;
        w.what = LiveWait::What::None;
        LiveStart(i, now.velocity, now.hit, now.at, 0);
    }
    long long next = to;
    const auto soon = [&](double beat) { next = std::min(next, std::max<long long>(LiveFrame(beat), (long long)from + 1)); };
    for (const auto& w : m_waits)
        if (w.what != LiveWait::What::None) soon(w.at);
    for (const auto& v : m_voices)
        if (v.active && v.live && v.lenBeats > 0 && v.stage != Voice::Stage::Release) soon(v.anchor + v.lenBeats);
    return uint32_t(next);
}

/// What the editor shows, at the end of a block.
void Engine::LiveShow()
{
    const bool running = m_liveOn && (m_liveSong || !LiveIdle());
    for (int i = 0; i < kPads; ++i)
    {
        LiveWait& w = m_waits[size_t(i)];
        const bool sounds = m_liveOn && LiveSounds(i);
        if (w.what == LiveWait::What::Stop && !sounds) w.what = LiveWait::What::None; // another pad of its group cut it
        const LiveState s = w.what == LiveWait::What::Start ? LiveState::Waiting
                            : w.what == LiveWait::What::Stop ? LiveState::Stopping
                            : sounds                         ? LiveState::Playing
                                                             : LiveState::None;
        m_liveState[size_t(i)].store(s, std::memory_order_relaxed);
        m_liveLeft[size_t(i)].store(w.what == LiveWait::What::None ? 0.0f : float(std::max(0.0, w.at - m_liveNext)), std::memory_order_relaxed);
    }
    float inBar = -1;
    if (running)
    {
        const double at = m_liveNext - m_liveOrigin;
        inBar = float(at - std::floor(at / m_liveBar) * m_liveBar);
        m_liveBarNumber.store(int(std::floor(at / m_liveBar)) + 1, std::memory_order_relaxed);
    }
    m_liveBarBeats.store(float(m_liveBar), std::memory_order_relaxed);
    m_liveInBar.store(inBar, std::memory_order_relaxed);
}

} // namespace scbeats
