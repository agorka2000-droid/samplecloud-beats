#include "params.h"

#include "fx.h"

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace scbeats
{

namespace
{
std::vector<ParamSpec> Build()
{
    std::vector<ParamSpec> v;
    v.push_back({kParamVolume, "volume", "Master Volume", "Master", 0, 1, 0.8, false});
    static const char* slotNames[kSlots] = {"Bank A", "Bank B", "Bank C", "Bank D", "Master"};
    static std::string keys[kSlots][5], names[kSlots][5], modules[kSlots];
    for (int s = 0; s < kSlots; ++s)
    {
        modules[s] = std::string("FX/") + slotNames[s];
        keys[s][0] = "fx" + std::to_string(s) + "_type";
        names[s][0] = std::string(slotNames[s]) + " FX Type";
        v.push_back({SlotTypeParam(s), keys[s][0].c_str(), names[s][0].c_str(), modules[s].c_str(), 0, double(int(FxType::Count) - 1), 0, true});
        for (int k = 0; k < 4; ++k)
        {
            keys[s][k + 1] = "fx" + std::to_string(s) + "_k" + std::to_string(k + 1);
            names[s][k + 1] = std::string(slotNames[s]) + " FX " + std::to_string(k + 1);
            v.push_back({SlotKnobParam(s, k), keys[s][k + 1].c_str(), names[s][k + 1].c_str(), modules[s].c_str(), 0, 1, 0.5, false});
        }
    }
    v.push_back({kParamDelayTime, "delay_time", "Delay Time", "Master/Delay", 0, double(fxmap::DelayDivisionCount() - 1), 6, true});
    v.push_back({kParamDelayFeedback, "delay_feedback", "Delay Feedback", "Master/Delay", 0, 1, 0.35, false});
    v.push_back({kParamDelayTone, "delay_tone", "Delay Tone", "Master/Delay", 0, 1, 0.6, false});
    v.push_back({kParamDelayMix, "delay_mix", "Delay Mix", "Master/Delay", 0, 1, 0, false});
    v.push_back({kParamReverbSize, "reverb_size", "Reverb Size", "Master/Reverb", 0, 1, 0.5, false});
    v.push_back({kParamReverbTone, "reverb_tone", "Reverb Tone", "Master/Reverb", 0, 1, 0.6, false});
    v.push_back({kParamReverbPreDelay, "reverb_predelay", "Reverb Pre-delay", "Master/Reverb", 0, 1, 0.1, false});
    v.push_back({kParamReverbMix, "reverb_mix", "Reverb Mix", "Master/Reverb", 0, 1, 0, false});
    v.push_back({kParamCompThreshold, "comp_threshold", "Comp Threshold", "Master/Compressor", 0, 1, 1, false});
    v.push_back({kParamCompRatio, "comp_ratio", "Comp Ratio", "Master/Compressor", 0, 1, 0.35, false});
    v.push_back({kParamCompRelease, "comp_release", "Comp Release", "Master/Compressor", 0, 1, 0.45, false});
    v.push_back({kParamCompMakeup, "comp_makeup", "Comp Makeup", "Master/Compressor", 0, 1, 0, false});
    return v;
}

const std::vector<ParamSpec>& All()
{
    static const std::vector<ParamSpec> v = Build();
    return v;
}

std::string Fmt(const char* f, double v)
{
    char b[48];
    std::snprintf(b, sizeof b, f, v);
    return b;
}
} // namespace

int ParamCount() { return int(All().size()); }
const ParamSpec& ParamAt(int index) { return All()[size_t(index)]; }

const ParamSpec* FindParam(clap_id id)
{
    for (const auto& p : All())
        if (p.id == id) return &p;
    return nullptr;
}

const ParamSpec* FindParamByKey(const std::string& key)
{
    for (const auto& p : All())
        if (key == p.key) return &p;
    return nullptr;
}

std::string ParamText(clap_id id, double v, int slotTypeForKnob)
{
    using namespace fxmap;
    const float f = float(v);
    if (id == kParamVolume) return f <= 0 ? "-inf dB" : Fmt("%.1f dB", 20.0 * std::log10(v));
    if (id >= kParamSlot0 && id < kParamSlot0 + kSlots * 5)
    {
        const int k = int(id - kParamSlot0) % 5;
        if (k == 0) return FxTypeName(FxType(int(v + 0.5)));
        if (slotTypeForKnob > 0) return FxKnobText(FxType(slotTypeForKnob), k - 1, f);
        return Fmt("%.0f%%", v * 100);
    }
    switch (id)
    {
    case kParamDelayTime: return DelayDivisionName(int(v + 0.5));
    case kParamDelayFeedback: return Fmt("%.0f%%", DelayFeedback(f) * 100);
    case kParamDelayTone: return DelayToneHz(f) >= 1000 ? Fmt("%.1f kHz", DelayToneHz(f) / 1000) : Fmt("%.0f Hz", DelayToneHz(f));
    case kParamReverbPreDelay: return Fmt("%.0f ms", ReverbPreDelayMs(f));
    case kParamCompThreshold: return Fmt("%.1f dB", CompThresholdDb(f));
    case kParamCompRatio: return CompRatio(f) <= 0 ? "Limit" : Fmt("%.1f:1", CompRatio(f));
    case kParamCompRelease: return Fmt("%.0f ms", CompReleaseMs(f));
    case kParamCompMakeup: return Fmt("+%.1f dB", CompMakeupDb(f));
    default: return Fmt("%.0f%%", v * 100);
    }
}

} // namespace scbeats
