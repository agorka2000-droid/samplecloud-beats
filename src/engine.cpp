#include "engine.h"

#include <algorithm>
#include <cmath>
#include <set>

namespace scbeats
{

namespace
{
constexpr double kPi = 3.14159265358979323846;

float DbToGain(float db) { return db <= -60.0f ? 0.0f : std::pow(10.0f, db / 20.0f); }

/// 4-point, 3rd-order Hermite interpolation.
inline float Hermite(const float* d, long long n, double pos, bool loop, long long loopFrom, long long loopTo)
{
    const long long i = (long long)std::floor(pos);
    const float t = float(pos - double(i));
    auto at = [&](long long k) -> float {
        if (loop && k >= loopTo) k = loopFrom + (k - loopTo) % std::max<long long>(1, loopTo - loopFrom);
        return k >= 0 && k < n ? d[k] : 0.0f;
    };
    const float xm1 = at(i - 1), x0 = at(i), x1 = at(i + 1), x2 = at(i + 2);
    const float c1 = 0.5f * (x1 - xm1);
    const float c2 = xm1 - 2.5f * x0 + 2.0f * x1 - 0.5f * x2;
    const float c3 = 0.5f * (x2 - xm1) + 1.5f * (x0 - x1);
    return ((c3 * t + c2) * t + c1) * t + x0;
}
} // namespace

Engine::Engine()
{
    for (auto& h : m_playhead) h.store(-1, std::memory_order_relaxed);
}

Engine::~Engine()
{
    // every program there is, once each
    std::set<Program*> all(m_unpublished.begin(), m_unpublished.end());
    all.insert(m_pending.exchange(nullptr));
    all.insert(m_current);
    all.insert(m_latest);
    for (auto& r : m_retired) all.insert(r.exchange(nullptr));
    all.erase(nullptr);
    for (Program* p : all) delete p;
}

void Engine::Prepare(double sampleRate, uint32_t maxFrames)
{
    m_sr = sampleRate;
    m_maxFrames = maxFrames;
    for (auto& bus : m_bus)
        for (auto& ch : bus) ch.assign(maxFrames, 0.0f);
    for (auto& s : m_slots) s.Prepare(sampleRate);
    m_delay.Prepare(sampleRate);
    m_reverb.Prepare(sampleRate);
    m_delaySend.Prepare(sampleRate);
    m_reverbSend.Prepare(sampleRate);
    m_comp.Prepare(sampleRate);
    m_volume.coef = float(1.0 - std::exp(-1.0 / (0.02 * sampleRate)));
    m_volume.Init(-1);
    m_waits = {};
    m_liveOn = m_liveSong = false;
    m_liveBeat = m_liveNext = m_liveOrigin = 0;
    for (auto& v : m_voices)
    {
        v.active = false;
        v.buf.reset(); // main thread, inactive: freeing is fine here
    }
}

void Engine::Publish(std::unique_ptr<Program> program)
{
    Program* p = program.release();
    Program* old = m_pending.exchange(p, std::memory_order_acq_rel);
    // never seen by the audio thread: ours to delete (but only after it is no longer m_latest)
    if (old) m_unpublished.push_back(old);
    m_latest = p;
}

void Engine::CollectGarbage()
{
    for (auto& r : m_retired)
    {
        Program* p = r.load(std::memory_order_acquire);
        if (p && p != m_latest && r.compare_exchange_strong(p, nullptr)) delete p;
    }
    for (auto it = m_unpublished.begin(); it != m_unpublished.end();)
    {
        if (*it != m_latest)
        {
            delete *it;
            it = m_unpublished.erase(it);
        }
        else
            ++it;
    }
}

bool Engine::PushCommand(const Command& c)
{
    const size_t w = m_cmdWrite.load(std::memory_order_relaxed);
    const size_t next = (w + 1) % kCommands;
    if (next == m_cmdRead.load(std::memory_order_acquire)) return false; // full: dropped
    m_commands[w] = c;
    m_cmdWrite.store(next, std::memory_order_release);
    return true;
}

void Engine::PadDown(int pad, int velocity, uint32_t hit) { PushCommand({Command::Type::PadDown, pad, velocity, false, hit}); }
void Engine::PadUp(int pad, uint32_t hit) { PushCommand({Command::Type::PadUp, pad, 0, false, hit}); }
void Engine::Hush(int pad) { PushCommand({Command::Type::Hush, pad, 0}); }
void Engine::StopAll() { PushCommand({Command::Type::StopAll, -1, 0}); }
void Engine::PlayAudition(uint32_t serial, bool loop) { PushCommand({Command::Type::Audition, -1, int(serial), loop}); }
void Engine::PauseAudition(bool paused) { PushCommand({Command::Type::PauseAudition, -1, int(paused)}); }
void Engine::StopAudition() { PushCommand({Command::Type::StopAudition, -1, 0}); }

// =====================================================================================
// audio thread
// =====================================================================================

void Engine::BeginBlock(uint32_t frames, double bpm, const SongGrid& song)
{
    m_bpm = bpm;
    // a newer program: the old one goes back to the main thread
    if (m_pending.load(std::memory_order_acquire))
    {
        size_t slot = kRetired;
        for (size_t i = 0; i < kRetired && m_current; ++i)
            if (!m_retired[i].load(std::memory_order_relaxed))
            {
                slot = i;
                break;
            }
        if (!m_current || slot < kRetired)
        {
            Program* next = m_pending.exchange(nullptr, std::memory_order_acq_rel);
            if (next)
            {
                if (m_current) m_retired[slot].store(m_current, std::memory_order_release);
                m_current = next;
            }
        }
    }

    for (auto& bus : m_bus)
        for (auto& ch : bus) std::fill(ch.begin(), ch.begin() + std::min<size_t>(frames, ch.size()), 0.0f);

    LiveBegin(frames, bpm, song);

    // the editor's commands
    size_t r = m_cmdRead.load(std::memory_order_relaxed);
    const size_t w = m_cmdWrite.load(std::memory_order_acquire);
    while (r != w)
    {
        const Command c = m_commands[r];
        r = (r + 1) % kCommands;
        switch (c.type)
        {
        case Command::Type::PadDown: Trigger(c.pad, c.value, c.hit); break;
        case Command::Type::PadUp: Untrigger(c.pad, c.hit); break;
        case Command::Type::Hush:
            m_waits[size_t(c.pad)].what = LiveWait::What::None;
            for (auto& v : m_voices)
                if (v.active && v.pad == c.pad) Release(v, 0.03f);
            break;
        case Command::Type::StopAll:
            for (auto& wait : m_waits) wait.what = LiveWait::What::None;
            for (auto& v : m_voices)
                if (v.active) Release(v, 0.02f);
            break;
        case Command::Type::Audition:
        {
            for (auto& v : m_voices)
                if (v.active && v.pad < 0) Release(v, 0.02f);
            if (!m_current || !m_current->audition || m_current->auditionSerial != uint32_t(c.value)) break;
            Voice* v = FreeVoice();
            v->active = true;
            v->pad = -1;
            v->buf = m_current->audition;
            v->pos = 0;
            v->from = 0;
            v->to = double(v->buf->Frames());
            v->loop = c.loop;
            v->paused = false;
            v->cutFade = false;
            v->live = false;
            v->lenBeats = 0;
            v->fade = 1;
            v->stage = Voice::Stage::Decay;
            v->env = v->level = v->sustain = 0.9f;
            v->decayCoef = 0;
            v->serial = ++m_serial;
            // sounding first: the editor reads started, then sounding
            m_auditionSounding.store(true, std::memory_order_relaxed);
            m_auditionStarted.store(uint32_t(c.value), std::memory_order_release);
            break;
        }
        case Command::Type::PauseAudition:
            for (auto& v : m_voices)
                if (v.active && v.pad < 0 && v.stage != Voice::Stage::Release) v.paused = c.value != 0;
            break;
        case Command::Type::StopAudition:
            for (auto& v : m_voices)
                if (v.active && v.pad < 0) Release(v, 0.02f);
            break;
        }
    }
    m_cmdRead.store(r, std::memory_order_release);
}

Engine::Voice* Engine::FreeVoice()
{
    for (auto& v : m_voices)
        if (!v.active) return &v;
    // all busy: the oldest releasing voice, else the oldest
    Voice* best = nullptr;
    for (auto& v : m_voices)
        if (v.stage == Voice::Stage::Release && (!best || v.serial < best->serial)) best = &v;
    if (!best)
        for (auto& v : m_voices)
            if (!best || v.serial < best->serial) best = &v;
    best->active = false;
    return best;
}

void Biquad::Set(bool highPass, double hz, double q, double sr)
{
    const double w0 = 2 * kPi * std::clamp(hz, 10.0, sr * 0.45) / sr;
    const double c = std::cos(w0), alpha = std::sin(w0) / (2 * std::max(0.1, q));
    const double a0 = 1 + alpha;
    const double bb = highPass ? (1 + c) / 2 : (1 - c) / 2;
    b0 = float(bb / a0);
    b1 = float((highPass ? -(1 + c) : 1 - c) / a0);
    b2 = float(bb / a0);
    a1 = float(-2 * c / a0);
    a2 = float((1 - alpha) / a0);
}

void Engine::UpdateFilters(Voice& v, const Pad& p, bool reset)
{
    if (reset)
    {
        v.hp.Clear();
        v.lp.Clear();
    }
    const bool hpOn = p.HpOn(), lpOn = p.LpOn();
    if (hpOn && (reset || !v.hpOn || v.hpHz != p.hpHz || v.hpQ != p.hpQ)) v.hp.Set(true, p.hpHz, p.hpQ, m_sr);
    if (lpOn && (reset || !v.lpOn || v.lpHz != p.lpHz || v.lpQ != p.lpQ)) v.lp.Set(false, p.lpHz, p.lpQ, m_sr);
    // one switched on while the voice plays starts from silence
    if (hpOn && !v.hpOn) v.hp.Clear();
    if (lpOn && !v.lpOn) v.lp.Clear();
    v.hpOn = hpOn, v.lpOn = lpOn;
    v.hpHz = p.hpHz, v.hpQ = p.hpQ, v.lpHz = p.lpHz, v.lpQ = p.lpQ;
}

void Engine::Release(Voice& v, float seconds)
{
    const float len = std::max(0.005f, seconds);
    if (v.paused) { v.active = false; return; }
    v.stage = Voice::Stage::Release;
    v.releaseStep = std::max(v.env, 1e-6f) / float(len * m_sr);
}

double Engine::RateOf(const Voice& v) const
{
    double rate = v.buf ? v.buf->sampleRate / m_sr : 1.0;
    if (v.pad < 0 || !m_current) return rate;
    const Pad& p = m_current->pads[size_t(v.pad)];
    rate *= std::pow(2.0, double(p.tune) / 12.0);
    // pitch sync: the loop at the kit's tempo, like a record
    if (p.sync == SyncMode::Pitch && m_current->soundBpm[size_t(v.pad)] > 0) rate *= m_bpm / m_current->soundBpm[size_t(v.pad)];
    return rate;
}

void Engine::Trigger(int pad, int velocity, uint32_t hit)
{
    if (pad < 0 || pad >= kPads) return;
    if (m_current)
    {
        const Pad& p = m_current->pads[size_t(pad)];
        if (p.stop != StopPad::None && !p.HasSound())
        {
            m_hits[size_t(pad)].fetch_add(1, std::memory_order_relaxed);
            return StopFrom(p);
        }
        // a latched loop ends with the next hit, whatever its pad was changed to meanwhile
        bool ended = false;
        for (auto& v : m_voices)
            if (!hit && v.active && v.pad == pad && v.latched && !v.live && v.stage != Voice::Stage::Release)
            {
                Release(v, std::max(0.01f, p.release));
                ended = true;
            }
        if (ended) return;
    }
    if (!LiveHit(pad, velocity, hit)) Start(pad, velocity, hit);
}

void Engine::StopFrom(const Pad& p)
{
    if (p.stop == StopPad::All || !p.choke) return AllNotesOff();
    for (int i = 0; i < kPads; ++i)
        if (m_current->pads[size_t(i)].choke == p.choke) m_waits[size_t(i)].what = LiveWait::What::None;
    for (auto& v : m_voices)
        if (v.active && v.pad >= 0 && m_current->pads[size_t(v.pad)].choke == p.choke) Release(v, 0.02f);
}

Engine::Voice* Engine::Start(int pad, int velocity, uint32_t hit)
{
    m_hits[size_t(pad)].fetch_add(1, std::memory_order_relaxed);
    if (!m_current) return nullptr;
    const Pad& p = m_current->pads[size_t(pad)];
    const AudioPtr& buf = m_current->play[size_t(pad)];
    if (!p.HasSound() || !buf || buf->Frames() == 0) return nullptr;
    // choke: pads in the same group cut each other off
    if (p.choke)
        for (auto& v : m_voices)
            if (v.active && v.pad >= 0 && m_current->pads[size_t(v.pad)].choke == p.choke) Release(v, 0.01f);
    // mono: a new hit cuts the pad's sound before it
    if (p.mode == PadMode::Mono)
        for (auto& v : m_voices)
            if (v.active && v.pad == pad) Release(v, 0.008f);
    const double frames = double(buf->Frames());
    const double a = std::min(p.start, p.end) * frames, b = std::max(p.start, p.end) * frames;
    if (b - a < 0.002 * buf->sampleRate) return nullptr;
    Voice* v = FreeVoice();
    v->active = true;
    v->pad = pad;
    v->buf = buf;
    v->from = a;
    v->to = b;
    v->pos = a;
    v->paused = false;
    v->loop = p.mode == PadMode::Loop;
    v->cutFade = !v->loop && b < frames - 0.001 * buf->sampleRate;
    v->level = DbToGain(p.gainDb) * (1.0f - p.velocity * (1.0f - float(velocity) / 127.0f));
    v->stage = Voice::Stage::Attack;
    v->env = 0;
    v->attackStep = v->level / float(std::max(0.001f, p.attack) * m_sr);
    v->sustain = p.sustain;
    // decay towards sustain with a time constant of a quarter of the decay time (Web Audio's
    // setTargetAtTime, as on the site)
    v->decayCoef = float(1.0 - std::exp(-1.0 / (double(std::max(0.001f, p.decay)) / 4.0 * m_sr)));
    v->serial = ++m_serial;
    v->hit = hit;
    v->live = false;
    v->latched = p.mode == PadMode::Loop && p.latch && !hit; // a numbered hit has its own end
    v->lenBeats = 0;
    v->fade = 1;
    UpdateFilters(*v, p, true);
    return v;
}

void Engine::Untrigger(int pad, uint32_t hit)
{
    if (!m_current || pad < 0 || pad >= kPads || LiveLetGo(pad)) return;
    for (auto& v : m_voices)
        if (v.active && v.pad == pad && !v.latched && (!hit || v.hit == hit) && !m_current->pads[size_t(pad)].PlaysToEnd() && v.stage != Voice::Stage::Release)
            Release(v, m_current->pads[size_t(pad)].release);
}

void Engine::NoteOn(int key, int velocity)
{
    if (velocity <= 0) return NoteOff(key);
    m_lastNote.store(uint32_t(key & 0x7F) | ((m_lastNote.load(std::memory_order_relaxed) >> 8) + 1) << 8, std::memory_order_relaxed);
    if (!m_current) return;
    for (int i = 0; i < kPads; ++i)
        if (m_current->pads[size_t(i)].note == key) Trigger(i, velocity);
}

void Engine::NoteOff(int key)
{
    if (!m_current) return;
    for (int i = 0; i < kPads; ++i)
        if (m_current->pads[size_t(i)].note == key) Untrigger(i);
}

void Engine::AllNotesOff()
{
    for (auto& w : m_waits) w.what = LiveWait::What::None;
    for (auto& v : m_voices)
        if (v.active) Release(v, 0.02f);
}

void Engine::RenderVoices(uint32_t from, uint32_t to)
{
    while (from < to)
    {
        m_frame = from;
        const uint32_t next = m_liveOn ? LiveRun(from, to) : to;
        RenderSpan(from, next);
        from = next;
    }
    m_frame = to;
}

void Engine::RenderSpan(uint32_t from, uint32_t to)
{
    for (auto& v : m_voices)
    {
        if (!v.active || v.paused) continue;
        const AudioBuffer& b = *v.buf;
        const long long n = (long long)b.Frames();
        const float* d0 = b.channels[0].data();
        const float* d1 = b.Channels() > 1 ? b.channels[1].data() : nullptr;
        const double rate = RateOf(v);
        // pan (Web Audio StereoPannerNode, equal power) and the bus: the pad's bank, or the master
        float pan = 0;
        int bus = kMasterBus;
        float dSend = 0, rSend = 0;
        bool hpOn = false, lpOn = false;
        if (v.pad >= 0 && m_current)
        {
            const Pad& pp = m_current->pads[size_t(v.pad)];
            pan = std::clamp(pp.pan, -1.0f, 1.0f);
            bus = v.pad / kPadsPerBank;
            UpdateFilters(v, pp, false);
            dSend = std::clamp(pp.delaySend, 0.0f, 1.0f);
            rSend = std::clamp(pp.reverbSend, 0.0f, 1.0f);
            hpOn = v.hpOn, lpOn = v.lpOn;
        }
        float* outL = m_bus[bus][0].data();
        float* outR = m_bus[bus][1].data();
        float* dL = m_bus[kDelayBus][0].data();
        float* dR = m_bus[kDelayBus][1].data();
        float* rL = m_bus[kReverbBus][0].data();
        float* rR = m_bus[kReverbBus][1].data();
        const bool sends = dSend > 0 || rSend > 0;
        const double xm = d1 ? (pan <= 0 ? pan + 1.0 : pan) : (pan + 1.0) / 2.0;
        const float gc = float(std::cos(xm * kPi / 2)), gs = float(std::sin(xm * kPi / 2));
        const long long lf = (long long)v.from, lt = (long long)std::ceil(v.to);
        const float cutLen = float(0.004 * m_sr);
        for (uint32_t i = from; i < to; ++i)
        {
            // envelope
            switch (v.stage)
            {
            case Voice::Stage::Attack:
                v.env += v.attackStep;
                if (v.env >= v.level)
                {
                    v.env = v.level;
                    v.stage = Voice::Stage::Decay;
                }
                break;
            case Voice::Stage::Decay: v.env += (v.level * v.sustain - v.env) * v.decayCoef; break;
            case Voice::Stage::Release:
                v.env -= v.releaseStep;
                if (v.env <= 0)
                {
                    v.env = 0;
                    v.active = false;
                }
                break;
            }
            if (!v.active) break;
            // the loop wraps; a one-way sound ends at its end marker
            if (v.loop)
            {
                const double len = v.to - v.from;
                if (len > 0)
                    while (v.pos >= v.to) v.pos -= len;
            }
            else if (v.pos >= v.to)
            {
                if (v.lenBeats > 0) continue; // silent until it repeats on the grid
                v.active = false;
                break;
            }
            float g = v.env;
            if (v.cutFade)
            {
                const float remaining = float((v.to - v.pos) / rate);
                if (remaining < cutLen) g *= std::max(0.0f, remaining / cutLen);
            }
            if (v.fade < 1)
            {
                g *= v.fade;
                v.fade = std::min(1.0f, v.fade + v.fadeStep);
            }
            float s0 = Hermite(d0, n, v.pos, v.loop, lf, lt);
            if (hpOn) s0 = v.hp.Run(s0, 0);
            if (lpOn) s0 = v.lp.Run(s0, 0);
            float oL, oR;
            if (d1)
            {
                float s1 = Hermite(d1, n, v.pos, v.loop, lf, lt);
                if (hpOn) s1 = v.hp.Run(s1, 1);
                if (lpOn) s1 = v.lp.Run(s1, 1);
                if (pan <= 0)
                {
                    oL = (s0 + s1 * gc) * g;
                    oR = s1 * gs * g;
                }
                else
                {
                    oL = s0 * gc * g;
                    oR = (s1 + s0 * gs) * g;
                }
            }
            else
            {
                oL = s0 * gc * g;
                oR = s0 * gs * g;
            }
            outL[i] += oL;
            outR[i] += oR;
            if (sends)
            {
                // the sends: after the pad's envelope, pan and filter, before its bank's effect
                dL[i] += oL * dSend;
                dR[i] += oR * dSend;
                rL[i] += oL * rSend;
                rR[i] += oR * rSend;
            }
            v.pos += rate;
        }
        if (!v.active) v.stage = Voice::Stage::Attack; // keep the buffer: the main thread owns its last reference
    }
}

void Engine::EndBlock(float* outL, float* outR, uint32_t frames, const FxSettings& fx, double bpm)
{
    // each bank through its slot into the master input
    float* mL = m_bus[kMasterBus][0].data();
    float* mR = m_bus[kMasterBus][1].data();
    for (int b = 0; b < kBanks; ++b)
    {
        float* l = m_bus[b][0].data();
        float* r = m_bus[b][1].data();
        m_slots[size_t(b)].Process(l, r, frames, fx.slotType[b], fx.slotKnobs[b]);
        for (uint32_t i = 0; i < frames; ++i)
        {
            mL[i] += l[i];
            mR[i] += r[i];
        }
    }
    m_slots[kMasterSlot].Process(mL, mR, frames, fx.slotType[kMasterSlot], fx.slotKnobs[kMasterSlot]);
    m_delay.Process(mL, mR, frames, fx.delayDivision, fx.delayFeedback, fx.delayTone, fx.delayMix, bpm);
    m_reverb.Process(mL, mR, frames, fx.reverbSize, fx.reverbTone, fx.reverbPreDelay, fx.reverbMix);
    // the pads' sends: only the effect comes back, added to the master
    for (int k = 0; k < 2; ++k)
    {
        float* sL = m_bus[k == 0 ? kDelayBus : kReverbBus][0].data();
        float* sR = m_bus[k == 0 ? kDelayBus : kReverbBus][1].data();
        bool sound = false;
        for (uint32_t i = 0; i < frames && !sound; ++i) sound = sL[i] != 0 || sR[i] != 0;
        const uint64_t idle = uint64_t(m_sr * 30);
        if (sound && m_sendQuiet[k] > idle) // waking up: what was left in it long ago goes
            k == 0 ? m_delaySend.Reset() : m_reverbSend.Reset();
        m_sendQuiet[k] = sound ? 0 : std::min(m_sendQuiet[k] + frames, idle * 2);
        // the tail rings on for a while after the last sound sent; then nothing is worked out
        if (m_sendQuiet[k] > idle) continue;
        if (k == 0)
            m_delaySend.Process(sL, sR, frames, fx.delayDivision, fx.delayFeedback, fx.delayTone, 1.0f, bpm);
        else
            m_reverbSend.Process(sL, sR, frames, fx.reverbSize, fx.reverbTone, fx.reverbPreDelay, 1.0f);
        for (uint32_t i = 0; i < frames; ++i)
        {
            mL[i] += sL[i];
            mR[i] += sR[i];
        }
    }
    // the volume before the compressor: the limiter's ceiling holds whatever the volume
    if (m_volume.value < 0) m_volume.Init(fx.volume);
    for (uint32_t i = 0; i < frames; ++i)
    {
        const float g = m_volume.Next(fx.volume);
        mL[i] *= g;
        mR[i] *= g;
    }
    m_comp.Process(mL, mR, frames, fx.compThreshold, fx.compRatio, fx.compRelease, fx.compMakeup);
    float pk[2] = {0, 0};
    for (uint32_t i = 0; i < frames; ++i)
    {
        outL[i] = mL[i];
        outR[i] = mR[i];
        pk[0] = std::max(pk[0], std::fabs(mL[i]));
        pk[1] = std::max(pk[1], std::fabs(mR[i]));
    }
    for (int c = 0; c < 2; ++c)
        if (pk[c] > m_peak[c].load(std::memory_order_relaxed)) m_peak[c].store(pk[c], std::memory_order_relaxed);

    // the newest voice of each pad, for the waveform's playhead
    std::array<uint64_t, kPads> newest{};
    std::array<float, kPads> head;
    head.fill(-1);
    bool audition = false;
    for (const auto& v : m_voices)
    {
        if (v.active && v.pad < 0) audition = true;
        if (!v.active || v.pad < 0 || v.serial < newest[size_t(v.pad)]) continue;
        newest[size_t(v.pad)] = v.serial;
        const double f = double(v.buf->Frames());
        head[size_t(v.pad)] = f > 0 ? float(std::clamp(v.pos / f, 0.0, 1.0)) : -1.0f;
    }
    for (int i = 0; i < kPads; ++i) m_playhead[size_t(i)].store(head[size_t(i)], std::memory_order_relaxed);
    m_auditionSounding.store(audition, std::memory_order_relaxed);
    LiveShow();
}

void Engine::ResetFx()
{
    for (auto& s : m_slots) s.Reset();
    m_delay.Reset();
    m_reverb.Reset();
    m_delaySend.Reset();
    m_reverbSend.Reset();
    m_comp.Reset();
}

} // namespace scbeats
