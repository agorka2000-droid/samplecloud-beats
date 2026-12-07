#pragma once
// The effects. Each bank (A-D) has a slot for one selectable effect, and so does the master; after
// the master slot come the delay, the reverb and the compressor / limiter, which are always there:
//
//   pads of bank A -> slot A --+
//   pads of bank B -> slot B --+--> master slot -> delay -> reverb -> compressor / limiter -> volume
//   ...                        |
//   listening in the browser --+
//
// Every knob is a value 0..1; the functions below turn it into what it means (dB, Hz, ms) for the
// DSP and for the editor's labels. Prepare() allocates (main thread, plugin inactive); Process() is
// real-time safe. Settings are smoothed, so knobs and automation never click.

#include <array>
#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

namespace scbeats
{

enum class FxType : int
{
    Off = 0,
    Distort,
    Crush, ///< bit crusher and sample-and-hold
    Flanger,
    Count
};

const char* FxTypeName(FxType t);

/// The knobs of a selectable effect: at most 4; the others are unused (empty name).
struct KnobInfo
{
    const char* name;
    float def; ///< default position 0..1
};
const std::array<KnobInfo, 4>& FxKnobs(FxType t);
/// "12.0 dB", "440 Hz": a knob position as its effect shows it.
std::string FxKnobText(FxType t, int knob, float v);

// --- what the knobs mean (shared by the DSP and the editor) ---
namespace fxmap
{
float DistortDriveDb(float v);  ///< 0..36 dB
float DistortToneHz(float v);   ///< 800 Hz..20 kHz
float DistortOutDb(float v);    ///< -24..+6 dB
float CrushBits(float v);       ///< 16..1 bits
float CrushRateHz(float v, double sampleRate); ///< full rate down to 1/256 of it
float FlangerRateHz(float v);   ///< 0.05..5 Hz
float FlangerFeedback(float v); ///< -0.95..0.95
/// Delay divisions in beats: 1/32 .. 1/1, with triplets and dotted notes.
int DelayDivisionCount();
double DelayBeats(int division);
const char* DelayDivisionName(int division);
float DelayFeedback(float v); ///< 0..0.95
float DelayToneHz(float v);   ///< 500 Hz..20 kHz
float ReverbPreDelayMs(float v); ///< 0..120 ms
float CompThresholdDb(float v);  ///< -40..0 dB
float CompRatio(float v);        ///< 1..20, and at the top: limiting (returns 0 for infinity)
float CompReleaseMs(float v);    ///< 20..1000 ms
float CompMakeupDb(float v);     ///< 0..24 dB
/// 0 dry .. 0.5 both .. 1 wet
void MixGains(float mix, float& dry, float& wet);
} // namespace fxmap

struct Smoothed
{
    float value = 0, coef = 1;
    void Init(float v) { value = v; }
    float Next(float target) { return value += (target - value) * coef; }
};

/// One selectable effect (a bank's or the master's).
class FxSlot
{
public:
    void Prepare(double sampleRate);
    void Reset();
    /// knobs: 0..1 each.
    void Process(float* l, float* r, uint32_t n, FxType type, const float* knobs);

    /// For the editor: the input level of the last block (linear peak) and the flanger's LFO phase.
    std::atomic<float> inputPeak{0};
    std::atomic<float> lfoPhase{0};

private:
    double m_sr = 48000;
    FxType m_last = FxType::Off;
    Smoothed m_mix, m_k[4];
    // distort
    float m_lp[2] = {};
    float m_dcX[2] = {}, m_dcY[2] = {};
    // crush
    float m_hold[2] = {};
    double m_holdPhase = 1;
    uint32_t m_rng = 12345;
    // flanger
    std::vector<float> m_buf[2];
    size_t m_mask = 0, m_write = 0;
    double m_phase = 0;
    float m_fb[2] = {};
};

/// The master's delay: tempo-synced echoes with a darkening feedback.
class Delay
{
public:
    void Prepare(double sampleRate);
    void Reset();
    void Process(float* l, float* r, uint32_t n, int division, float feedback, float tone, float mix, double bpm);

private:
    double m_sr = 48000;
    std::vector<float> m_buf[2];
    size_t m_mask = 0, m_write = 0;
    Smoothed m_mix, m_samples, m_fb, m_tone;
    float m_lp[2] = {};
    bool m_clean = true;
};

/// The master's reverb: Freeverb (Jezar at Dreampoint, public domain) with a pre-delay.
class Reverb
{
public:
    void Prepare(double sampleRate);
    void Reset();
    void Process(float* l, float* r, uint32_t n, float size, float tone, float preDelay, float mix);

private:
    struct Comb
    {
        std::vector<float> buf;
        size_t idx = 0;
        float store = 0;
        float Process(float in, float feedback, float damp);
    };
    struct Allpass
    {
        std::vector<float> buf;
        size_t idx = 0;
        float Process(float in);
    };
    static float ReadFracOffset(const std::vector<float>& buf, size_t offset, size_t mask, size_t write, float delay);
    double m_sr = 48000;
    Comb m_combs[2][8];
    Allpass m_allpasses[2][4];
    std::vector<float> m_pre;
    size_t m_preMask = 0, m_preWrite = 0;
    Smoothed m_mix, m_fb, m_damp, m_preSamples;
    bool m_clean = true;
};

/// The master's compressor; at the top of its ratio a limiter.
class Compressor
{
public:
    void Prepare(double sampleRate);
    void Reset();
    void Process(float* l, float* r, uint32_t n, float threshold, float ratio, float release, float makeup);

    /// For the editor: gain reduction (dB, >= 0) and the input level (dBFS) of the last block.
    std::atomic<float> reductionDb{0};
    std::atomic<float> inputDb{-120};

private:
    double m_sr = 48000;
    float m_envDb = 0; ///< current gain reduction, dB
    Smoothed m_makeup;
};

/// Static curve of the compressor (input dBFS -> output dBFS, before makeup), for the editor.
float CompCurve(float inDb, float thresholdDb, float ratio);

} // namespace scbeats
