#include "fx.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace scbeats
{

namespace
{
constexpr double kPi = 3.14159265358979323846;
constexpr float kAntiDenormal = 1e-18f;
// Freeverb tuning at 44.1 kHz.
constexpr int kCombTuning[8] = {1116, 1188, 1277, 1356, 1422, 1491, 1557, 1617};
constexpr int kAllpassTuning[4] = {556, 441, 341, 225};
constexpr int kStereoSpread = 23;

float DbToGain(float db) { return std::pow(10.0f, db / 20.0f); }

/// A smoothing coefficient for a time constant in seconds.
float Coef(double sr, double seconds) { return float(1.0 - std::exp(-1.0 / (std::max(1e-4, seconds) * sr))); }

float ReadFrac(const std::vector<float>& buf, size_t mask, size_t write, float delay)
{
    const float pos = float(write) - delay;
    const float fl = std::floor(pos);
    const float frac = pos - fl;
    const size_t i0 = size_t(int64_t(fl)) & mask;
    const size_t i1 = (i0 + 1) & mask;
    return buf[i0] + (buf[i1] - buf[i0]) * frac;
}

size_t PowerOfTwoAtLeast(size_t n)
{
    size_t p = 1;
    while (p < n) p <<= 1;
    return p;
}

std::string Fmt(const char* f, double v)
{
    char b[48];
    std::snprintf(b, sizeof b, f, v);
    return b;
}

const std::array<KnobInfo, 4> kNoKnobs = {{{"", 0}, {"", 0}, {"", 0}, {"", 0}}};
const std::array<KnobInfo, 4> kDistortKnobs = {{{"Drive", 0.4f}, {"Tone", 0.8f}, {"Mix", 1.0f}, {"Output", 0.8f}}};
const std::array<KnobInfo, 4> kCrushKnobs = {{{"Bits", 0.5f}, {"Rate", 0.4f}, {"Jitter", 0.0f}, {"Mix", 1.0f}}};
const std::array<KnobInfo, 4> kFlangerKnobs = {{{"Rate", 0.35f}, {"Depth", 0.6f}, {"Feedback", 0.75f}, {"Mix", 0.5f}}};
} // namespace

const char* FxTypeName(FxType t)
{
    switch (t)
    {
    case FxType::Distort: return "Distort";
    case FxType::Crush: return "Crush / S&H";
    case FxType::Flanger: return "Flanger";
    default: return "Off";
    }
}

const std::array<KnobInfo, 4>& FxKnobs(FxType t)
{
    switch (t)
    {
    case FxType::Distort: return kDistortKnobs;
    case FxType::Crush: return kCrushKnobs;
    case FxType::Flanger: return kFlangerKnobs;
    default: return kNoKnobs;
    }
}

std::string FxKnobText(FxType t, int knob, float v)
{
    using namespace fxmap;
    switch (t)
    {
    case FxType::Distort:
        if (knob == 0) return Fmt("%.1f dB", DistortDriveDb(v));
        if (knob == 1) return DistortToneHz(v) >= 1000 ? Fmt("%.1f kHz", DistortToneHz(v) / 1000) : Fmt("%.0f Hz", DistortToneHz(v));
        if (knob == 2) return Fmt("%.0f%%", v * 100);
        return Fmt("%+.1f dB", DistortOutDb(v));
    case FxType::Crush:
        if (knob == 0) return Fmt("%.1f bit", CrushBits(v));
        if (knob == 1)
        {
            const float hz = CrushRateHz(v, 48000);
            return hz >= 1000 ? Fmt("%.1f kHz", hz / 1000) : Fmt("%.0f Hz", hz);
        }
        return Fmt("%.0f%%", v * 100);
    case FxType::Flanger:
        if (knob == 0) return Fmt("%.2f Hz", FlangerRateHz(v));
        if (knob == 1) return Fmt("%.0f%%", v * 100);
        if (knob == 2) return Fmt("%+.0f%%", FlangerFeedback(v) * 100);
        return Fmt("%.0f%%", v * 100);
    default: return {};
    }
}

namespace fxmap
{
float DistortDriveDb(float v) { return 36.0f * v; }
float DistortToneHz(float v) { return 800.0f * std::pow(25.0f, v); }
float DistortOutDb(float v) { return -24.0f + 30.0f * v; }
float CrushBits(float v) { return 16.0f - 15.0f * v; }
float CrushRateHz(float v, double sampleRate) { return float(sampleRate * std::pow(2.0, -8.0 * v)); }
float FlangerRateHz(float v) { return 0.05f * std::pow(100.0f, v); }
float FlangerFeedback(float v) { return -0.95f + 1.9f * v; }

namespace
{
struct Division
{
    const char* name;
    double beats;
};
const Division kDivisions[] = {{"1/32", 0.125}, {"1/16T", 1.0 / 6}, {"1/16", 0.25}, {"1/16.", 0.375}, {"1/8T", 1.0 / 3},
                               {"1/8", 0.5},    {"1/8.", 0.75},     {"1/4T", 2.0 / 3}, {"1/4", 1.0},  {"1/4.", 1.5},
                               {"1/2", 2.0},    {"1/1", 4.0}};
} // namespace
int DelayDivisionCount() { return int(std::size(kDivisions)); }
double DelayBeats(int d) { return kDivisions[std::clamp(d, 0, DelayDivisionCount() - 1)].beats; }
const char* DelayDivisionName(int d) { return kDivisions[std::clamp(d, 0, DelayDivisionCount() - 1)].name; }
float DelayFeedback(float v) { return 0.95f * v; }
float DelayToneHz(float v) { return 500.0f * std::pow(40.0f, v); }
float ReverbPreDelayMs(float v) { return 120.0f * v; }
float CompThresholdDb(float v) { return -40.0f + 40.0f * v; }
float CompRatio(float v)
{
    if (v >= 0.995f) return 0; // limiter
    return 1.0f + 19.0f * v * v;
}
float CompReleaseMs(float v) { return 20.0f * std::pow(50.0f, v); }
float CompMakeupDb(float v) { return 24.0f * v; }
void MixGains(float mix, float& dry, float& wet)
{
    mix = std::clamp(mix, 0.0f, 1.0f);
    dry = mix <= 0.5f ? 1.0f : 2.0f * (1.0f - mix);
    wet = mix >= 0.5f ? 1.0f : 2.0f * mix;
}
} // namespace fxmap

// =====================================================================================
// FxSlot
// =====================================================================================

void FxSlot::Prepare(double sampleRate)
{
    m_sr = sampleRate;
    const float c = Coef(sampleRate, 0.02);
    m_mix.coef = c;
    for (auto& k : m_k) k.coef = c;
    const size_t len = PowerOfTwoAtLeast(size_t(sampleRate * 0.02) + 4);
    for (auto& b : m_buf) b.assign(len, 0.0f);
    m_mask = len - 1;
    Reset();
}

void FxSlot::Reset()
{
    for (auto& b : m_buf) std::fill(b.begin(), b.end(), 0.0f);
    m_write = 0;
    m_lp[0] = m_lp[1] = 0;
    m_dcX[0] = m_dcX[1] = m_dcY[0] = m_dcY[1] = 0;
    m_hold[0] = m_hold[1] = 0;
    m_holdPhase = 1;
    m_fb[0] = m_fb[1] = 0;
    m_mix.Init(0);
    m_last = FxType::Off;
}

void FxSlot::Process(float* l, float* r, uint32_t n, FxType type, const float* knobs)
{
    float peak = 0;
    for (uint32_t i = 0; i < n; ++i) peak = std::max(peak, std::max(std::fabs(l[i]), std::fabs(r[i])));
    inputPeak.store(std::max(peak, inputPeak.load(std::memory_order_relaxed) * 0.9f), std::memory_order_relaxed);

    if (type != m_last)
    {
        // a new effect starts from its own settings, faded in from dry
        Reset();
        m_last = type;
        for (int k = 0; k < 4; ++k) m_k[k].Init(knobs[k]);
    }
    if (type == FxType::Off) return;

    const float targetMix = type == FxType::Distort ? knobs[2] : type == FxType::Crush ? knobs[3] : knobs[3];
    switch (type)
    {
    case FxType::Distort:
    {
        for (uint32_t i = 0; i < n; ++i)
        {
            const float drive = DbToGain(fxmap::DistortDriveDb(m_k[0].Next(knobs[0])));
            const float toneHz = fxmap::DistortToneHz(m_k[1].Next(knobs[1]));
            const float out = DbToGain(fxmap::DistortOutDb(m_k[3].Next(knobs[3])));
            const float a = float(1.0 - std::exp(-2.0 * kPi * double(toneHz) / m_sr));
            const float mix = m_mix.Next(targetMix);
            float* ch[2] = {l + i, r + i};
            for (int c = 0; c < 2; ++c)
            {
                const float x = *ch[c];
                // a touch of asymmetry gives even harmonics, like a driven tube
                const float d0 = std::tanh(drive * x + 0.08f * drive * x * x);
                // the asymmetry leaves a DC offset: a 10 Hz high-pass takes it out
                const float d = d0 - m_dcX[c] + 0.9987f * m_dcY[c];
                m_dcX[c] = d0;
                m_dcY[c] = d + kAntiDenormal;
                m_lp[c] += (d - m_lp[c]) * a + kAntiDenormal;
                *ch[c] = x * (1.0f - mix) + m_lp[c] * out * mix;
            }
        }
        break;
    }
    case FxType::Crush:
    {
        for (uint32_t i = 0; i < n; ++i)
        {
            const float bits = fxmap::CrushBits(m_k[0].Next(knobs[0]));
            const float rate = fxmap::CrushRateHz(m_k[1].Next(knobs[1]), m_sr);
            const float jitter = m_k[2].Next(knobs[2]);
            const float mix = m_mix.Next(targetMix);
            m_holdPhase += double(rate) / m_sr;
            if (m_holdPhase >= 1.0)
            {
                m_rng = m_rng * 1664525u + 1013904223u;
                const double rnd = double(m_rng >> 8) / double(1u << 24); // 0..1
                // jitter: the next hold comes a random part of a period sooner
                m_holdPhase -= 1.0;
                m_holdPhase = std::min(0.999, m_holdPhase + rnd * double(jitter) * 0.9);
                const float steps = std::pow(2.0f, bits - 1.0f);
                m_hold[0] = std::round(l[i] * steps) / steps;
                m_hold[1] = std::round(r[i] * steps) / steps;
            }
            l[i] = l[i] * (1.0f - mix) + m_hold[0] * mix;
            r[i] = r[i] * (1.0f - mix) + m_hold[1] * mix;
        }
        break;
    }
    case FxType::Flanger:
    {
        for (uint32_t i = 0; i < n; ++i)
        {
            const float rate = fxmap::FlangerRateHz(m_k[0].Next(knobs[0]));
            const float depth = m_k[1].Next(knobs[1]);
            const float fb = fxmap::FlangerFeedback(m_k[2].Next(knobs[2]));
            float dry, wet;
            fxmap::MixGains(m_mix.Next(targetMix), dry, wet);
            m_phase += double(rate) / m_sr;
            if (m_phase >= 1.0) m_phase -= 1.0;
            float* ch[2] = {l + i, r + i};
            for (int c = 0; c < 2; ++c)
            {
                // the right channel a quarter period later: the sweep moves across the stereo field
                const double ph = m_phase + (c ? 0.25 : 0.0);
                const float lfo = float(0.5 - 0.5 * std::cos(2 * kPi * ph));
                const float delayMs = 0.3f + depth * 7.7f * lfo;
                const float d = float(delayMs * 0.001 * m_sr);
                const float x = *ch[c];
                const float w = ReadFrac(m_buf[c], m_mask, m_write, d);
                m_fb[c] = w;
                m_buf[c][m_write] = x + w * fb + kAntiDenormal;
                *ch[c] = x * dry + (x + w) * 0.5f * wet;
            }
            m_write = (m_write + 1) & m_mask;
        }
        lfoPhase.store(float(m_phase), std::memory_order_relaxed);
        break;
    }
    default: break;
    }
}

// =====================================================================================
// Delay
// =====================================================================================

void Delay::Prepare(double sampleRate)
{
    m_sr = sampleRate;
    // the longest echo: a whole note at 30 BPM
    const size_t len = PowerOfTwoAtLeast(size_t(sampleRate * 8.5));
    for (auto& b : m_buf) b.assign(len, 0.0f);
    m_mask = len - 1;
    const float c = Coef(sampleRate, 0.03);
    m_mix.coef = m_fb.coef = m_tone.coef = c;
    m_samples.coef = Coef(sampleRate, 0.08);
    Reset();
}

void Delay::Reset()
{
    for (auto& b : m_buf) std::fill(b.begin(), b.end(), 0.0f);
    m_write = 0;
    m_lp[0] = m_lp[1] = 0;
    m_mix.Init(0);
    m_samples.Init(-1);
    m_clean = true;
}

void Delay::Process(float* l, float* r, uint32_t n, int division, float feedback, float tone, float mix, double bpm)
{
    if (mix <= 0 && m_mix.value < 1e-4f)
    {
        if (!m_clean) Reset();
        return;
    }
    m_clean = false;
    bpm = std::clamp(bpm, 20.0, 300.0);
    const double seconds = std::min(fxmap::DelayBeats(division) * 60.0 / bpm, 8.0);
    const float target = float(seconds * m_sr);
    if (m_samples.value < 0) m_samples.Init(target);
    for (uint32_t i = 0; i < n; ++i)
    {
        float dry, wet;
        fxmap::MixGains(m_mix.Next(mix), dry, wet);
        const float d = std::clamp(m_samples.Next(target), 1.0f, float(m_mask - 2));
        const float fb = fxmap::DelayFeedback(m_fb.Next(feedback));
        const float a = float(1.0 - std::exp(-2.0 * kPi * double(fxmap::DelayToneHz(m_tone.Next(tone))) / m_sr));
        float* ch[2] = {l + i, r + i};
        for (int c = 0; c < 2; ++c)
        {
            const float x = *ch[c];
            const float echo = ReadFrac(m_buf[c], m_mask, m_write, d);
            m_lp[c] += (echo - m_lp[c]) * a + kAntiDenormal;
            m_buf[c][m_write] = x + m_lp[c] * fb;
            *ch[c] = x * dry + echo * wet;
        }
        m_write = (m_write + 1) & m_mask;
    }
}

// =====================================================================================
// Reverb
// =====================================================================================

float Reverb::Comb::Process(float in, float feedback, float damp)
{
    const float out = buf[idx];
    store = out * (1.0f - damp) + store * damp;
    buf[idx] = in + store * feedback;
    if (++idx >= buf.size()) idx = 0;
    return out;
}

float Reverb::Allpass::Process(float in)
{
    const float b = buf[idx];
    buf[idx] = in + b * 0.5f;
    if (++idx >= buf.size()) idx = 0;
    return b - in;
}

void Reverb::Prepare(double sampleRate)
{
    m_sr = sampleRate;
    const double k = sampleRate / 44100.0;
    for (int c = 0; c < 2; ++c)
    {
        for (int i = 0; i < 8; ++i) m_combs[c][i].buf.assign(size_t((kCombTuning[i] + c * kStereoSpread) * k) + 1, 0.0f);
        for (int i = 0; i < 4; ++i) m_allpasses[c][i].buf.assign(size_t((kAllpassTuning[i] + c * kStereoSpread) * k) + 1, 0.0f);
    }
    const size_t len = PowerOfTwoAtLeast(size_t(sampleRate * 0.13) + 4);
    m_pre.assign(len * 2, 0.0f);
    m_preMask = len - 1;
    const float c = Coef(sampleRate, 0.03);
    m_mix.coef = m_fb.coef = m_damp.coef = c;
    m_preSamples.coef = Coef(sampleRate, 0.05);
    Reset();
}

void Reverb::Reset()
{
    for (int c = 0; c < 2; ++c)
    {
        for (auto& comb : m_combs[c])
        {
            std::fill(comb.buf.begin(), comb.buf.end(), 0.0f);
            comb.store = 0;
            comb.idx = 0;
        }
        for (auto& ap : m_allpasses[c])
        {
            std::fill(ap.buf.begin(), ap.buf.end(), 0.0f);
            ap.idx = 0;
        }
    }
    std::fill(m_pre.begin(), m_pre.end(), 0.0f);
    m_preWrite = 0;
    m_mix.Init(0);
    m_preSamples.Init(-1);
    m_clean = true;
}

void Reverb::Process(float* l, float* r, uint32_t n, float size, float tone, float preDelay, float mix)
{
    if (mix <= 0 && m_mix.value < 1e-4f)
    {
        if (!m_clean) Reset();
        return;
    }
    m_clean = false;
    const float targetFb = 0.7f + 0.28f * std::clamp(size, 0.0f, 1.0f);
    const float targetDamp = 0.05f + 0.6f * (1.0f - std::clamp(tone, 0.0f, 1.0f));
    const float targetPre = float(fxmap::ReverbPreDelayMs(preDelay) * 0.001 * m_sr);
    if (m_preSamples.value < 0)
    {
        m_preSamples.Init(targetPre);
        m_fb.Init(targetFb);
        m_damp.Init(targetDamp);
    }
    // Freeverb's own wet gain (3.0) builds a tail far louder than the hit with 8 combs summed;
    // a quarter of it keeps a long tail at mix 0.5 under the dry level
    constexpr float kInputGain = 0.015f, kWetGain = 0.75f;
    const size_t len = m_preMask + 1;
    for (uint32_t i = 0; i < n; ++i)
    {
        float dry, wet;
        fxmap::MixGains(m_mix.Next(mix), dry, wet);
        const float fb = m_fb.Next(targetFb);
        const float damp = m_damp.Next(targetDamp);
        const float pre = m_preSamples.Next(targetPre);
        // pre-delay: one line per channel, side by side in m_pre
        m_pre[m_preWrite] = l[i];
        m_pre[len + m_preWrite] = r[i];
        const float pl = pre < 1 ? l[i] : ReadFracOffset(m_pre, 0, m_preMask, m_preWrite, pre);
        const float pr = pre < 1 ? r[i] : ReadFracOffset(m_pre, len, m_preMask, m_preWrite, pre);
        m_preWrite = (m_preWrite + 1) & m_preMask;
        const float in = (pl + pr) * kInputGain + kAntiDenormal;
        float out[2];
        for (int c = 0; c < 2; ++c)
        {
            float acc = 0;
            for (auto& comb : m_combs[c]) acc += comb.Process(in, fb, damp);
            for (auto& ap : m_allpasses[c]) acc = ap.Process(acc);
            out[c] = acc * kWetGain;
        }
        l[i] = l[i] * dry + out[0] * wet;
        r[i] = r[i] * dry + out[1] * wet;
    }
}

float Reverb::ReadFracOffset(const std::vector<float>& buf, size_t offset, size_t mask, size_t write, float delay)
{
    const float pos = float(write) - delay;
    const float fl = std::floor(pos);
    const float frac = pos - fl;
    const size_t i0 = size_t(int64_t(fl)) & mask;
    const size_t i1 = (i0 + 1) & mask;
    return buf[offset + i0] + (buf[offset + i1] - buf[offset + i0]) * frac;
}

// =====================================================================================
// Compressor
// =====================================================================================

float CompCurve(float inDb, float thresholdDb, float ratio)
{
    // a soft knee of 6 dB around the threshold
    constexpr float knee = 6.0f;
    const float slope = ratio <= 0 ? 1.0f : 1.0f - 1.0f / ratio;
    const float over = inDb - thresholdDb;
    if (over <= -knee / 2) return inDb;
    if (over >= knee / 2) return inDb - slope * over;
    const float x = over + knee / 2;
    return inDb - slope * x * x / (2 * knee);
}

void Compressor::Prepare(double sampleRate)
{
    m_sr = sampleRate;
    m_makeup.coef = Coef(sampleRate, 0.03);
    Reset();
}

void Compressor::Reset()
{
    m_envDb = 0;
    m_makeup.Init(1);
}

void Compressor::Process(float* l, float* r, uint32_t n, float threshold, float ratio, float release, float makeup)
{
    const float th = fxmap::CompThresholdDb(threshold);
    const float ra = fxmap::CompRatio(ratio);
    const bool limit = ra <= 0;
    // attack: 3 ms; the limiter catches peaks at once
    const float att = limit ? 1.0f : Coef(m_sr, 0.003);
    const float rel = Coef(m_sr, fxmap::CompReleaseMs(release) * 0.001);
    const float mk = DbToGain(fxmap::CompMakeupDb(makeup));
    float peakIn = 0, maxRed = 0;
    for (uint32_t i = 0; i < n; ++i)
    {
        const float x = std::max(std::fabs(l[i]), std::fabs(r[i]));
        peakIn = std::max(peakIn, x);
        const float inDb = x > 1e-6f ? 20.0f * std::log10(x) : -120.0f;
        const float want = inDb - CompCurve(inDb, th, ra); // reduction wanted, dB >= 0
        m_envDb += (want - m_envDb) * (want > m_envDb ? att : rel);
        maxRed = std::max(maxRed, m_envDb);
        const float g = DbToGain(-m_envDb) * m_makeup.Next(mk);
        l[i] *= g;
        r[i] *= g;
        if (limit)
        {
            // the ceiling (threshold + makeup) holds even between detector steps
            const float ceil = DbToGain(th) * mk;
            l[i] = std::clamp(l[i], -ceil, ceil);
            r[i] = std::clamp(r[i], -ceil, ceil);
        }
    }
    reductionDb.store(std::max(maxRed, reductionDb.load(std::memory_order_relaxed) * 0.85f), std::memory_order_relaxed);
    const float inDb = peakIn > 1e-6f ? 20.0f * std::log10(peakIn) : -120.0f;
    inputDb.store(std::max(inDb, inputDb.load(std::memory_order_relaxed) - 1.5f), std::memory_order_relaxed);
}

} // namespace scbeats
