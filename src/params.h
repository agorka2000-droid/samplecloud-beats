#pragma once
// The plugin's host parameters: the master volume and every effect setting, all automatable. The
// pads' own settings live in the kit (kit.h) and the project state, not here.
//
// Ids are stable (saved in projects and automation): never renumber.

#include <clap/clap.h>

#include <cstdint>
#include <string>

namespace scbeats
{

/// The effect slots: one per bank, then the master's.
constexpr int kSlots = 5;
constexpr int kMasterSlot = 4;

enum ParamId : clap_id
{
    kParamVolume = 0, ///< master level 0..1 (the kit's volume)

    /// slot s: type at kParamSlot0 + s * 5, its knobs at +1..+4
    kParamSlot0 = 10,

    kParamDelayTime = 40, ///< division index
    kParamDelayFeedback,
    kParamDelayTone,
    kParamDelayMix,

    kParamReverbSize = 44,
    kParamReverbTone,
    kParamReverbPreDelay,
    kParamReverbMix,

    kParamCompThreshold = 48,
    kParamCompRatio,
    kParamCompRelease,
    kParamCompMakeup,

    kParamIdEnd = 52,
};

inline clap_id SlotTypeParam(int slot) { return clap_id(kParamSlot0 + slot * 5); }
inline clap_id SlotKnobParam(int slot, int knob) { return clap_id(kParamSlot0 + slot * 5 + 1 + knob); }

struct ParamSpec
{
    clap_id id;
    const char* key;    ///< stable name in the state
    const char* name;   ///< shown by the host
    const char* module; ///< "FX/Bank A", ...
    double min, max, def;
    bool stepped;
};

/// Every parameter, in the order the host lists them.
int ParamCount();
const ParamSpec& ParamAt(int index);
/// nullptr for an id that is not one.
const ParamSpec* FindParam(clap_id id);
const ParamSpec* FindParamByKey(const std::string& key);

/// What a value means, for the host's display ("1/8.", "-12.0 dB").
std::string ParamText(clap_id id, double value, int slotTypeForKnob = -1);

} // namespace scbeats
