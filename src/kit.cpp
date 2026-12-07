#include "kit.h"

#include <algorithm>
#include <cmath>

namespace scbeats
{

using nlohmann::json;

namespace
{
float Num(const json& j, const char* key, float def, float lo, float hi)
{
    const auto it = j.find(key);
    if (it == j.end() || !it->is_number()) return def;
    const double v = it->get<double>();
    if (!std::isfinite(v)) return def;
    return float(std::clamp(v, double(lo), double(hi)));
}

std::string Str(const json& j, const char* key)
{
    const auto it = j.find(key);
    return it != j.end() && it->is_string() ? it->get<std::string>() : std::string();
}

bool ValidAssetId(const std::string& id)
{
    if (id.size() != 30 || id.rfind("ast_", 0) != 0) return false;
    for (size_t i = 4; i < id.size(); ++i)
    {
        const char c = id[i];
        if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z'))) return false;
    }
    return true;
}

PadMode ModeFrom(const std::string& s)
{
    if (s == "mono") return PadMode::Mono;
    if (s == "gate") return PadMode::Gate;
    if (s == "loop") return PadMode::Loop;
    return PadMode::OneShot;
}

SyncMode SyncFrom(const std::string& s)
{
    if (s == "pitch") return SyncMode::Pitch;
    if (s == "slice") return SyncMode::Slice;
    if (s == "stretch") return SyncMode::Stretch;
    return SyncMode::Off;
}

// JSON numbers as the site writes them: short, no float noise
double Round(double v, double step) { return std::round(v / step) * step; }
} // namespace

const char* ModeKey(PadMode m)
{
    switch (m)
    {
    case PadMode::Mono: return "mono";
    case PadMode::Gate: return "gate";
    case PadMode::Loop: return "loop";
    default: return "oneshot";
    }
}

const char* SyncKey(SyncMode m)
{
    switch (m)
    {
    case SyncMode::Pitch: return "pitch";
    case SyncMode::Slice: return "slice";
    case SyncMode::Stretch: return "stretch";
    default: return "off";
    }
}

Pad DefaultPad(int bank, int index)
{
    Pad p;
    p.note = std::min(127, 36 + bank * kPadsPerBank + index);
    return p;
}

KitData EmptyKit()
{
    KitData k;
    for (int b = 0; b < kBanks; ++b)
        for (int i = 0; i < kPadsPerBank; ++i) k.At(b, i) = DefaultPad(b, i);
    k.extra = json::object();
    k.extra["seq"] = {{"length", 16}, {"swing", 50}, {"steps", json::object()}};
    return k;
}

json KitToJson(const KitData& kit, bool forServer)
{
    json j = kit.extra.is_object() ? kit.extra : json::object();
    j["version"] = 1;
    j["volume"] = Round(std::clamp(double(kit.volume), 0.0, 1.0), 0.001);
    j["bpm"] = Round(std::clamp(kit.bpm, kMinBpm, kMaxBpm), 0.1);
    if (!j.contains("seq")) j["seq"] = {{"length", 16}, {"swing", 50}, {"steps", json::object()}};
    json banks = json::array();
    for (int b = 0; b < kBanks; ++b)
    {
        json pads = json::array();
        for (int i = 0; i < kPadsPerBank; ++i)
        {
            const Pad& p = kit.At(b, i);
            json o;
            const bool keep = p.HasSound() && !(forServer && (p.IsLocalFile() || !ValidAssetId(p.assetId)));
            o["asset_id"] = keep ? json(p.assetId) : json(nullptr);
            o["note"] = std::clamp(p.note, 0, 127);
            o["gain_db"] = Round(std::clamp(p.gainDb, -60.0f, 12.0f), 0.01);
            o["pan"] = Round(std::clamp(p.pan, -1.0f, 1.0f), 0.001);
            o["tune"] = Round(std::clamp(p.tune, -48.0f, 48.0f), 0.01);
            o["attack"] = Round(std::clamp(p.attack, 0.0f, 10.0f), 0.0001);
            o["decay"] = Round(std::clamp(p.decay, 0.0f, 10.0f), 0.0001);
            o["sustain"] = Round(std::clamp(p.sustain, 0.0f, 1.0f), 0.001);
            o["release"] = Round(std::clamp(p.release, 0.0f, 10.0f), 0.0001);
            o["mode"] = ModeKey(p.mode);
            o["choke"] = std::clamp(p.choke, 0, 16);
            o["velocity"] = Round(std::clamp(p.velocity, 0.0f, 1.0f), 0.001);
            o["start"] = Round(std::clamp(p.start, 0.0f, 1.0f), 0.00001);
            o["end"] = Round(std::clamp(p.end, 0.0f, 1.0f), 0.00001);
            o["sync"] = SyncKey(p.sync);
            pads.push_back(std::move(o));
        }
        banks.push_back({{"pads", std::move(pads)}});
    }
    j["banks"] = std::move(banks);
    return j;
}

KitData KitFromJson(const json& j)
{
    KitData k = EmptyKit();
    if (!j.is_object()) return k;
    k.extra = json::object();
    for (auto it = j.begin(); it != j.end(); ++it)
        if (it.key() != "banks" && it.key() != "volume" && it.key() != "bpm" && it.key() != "version") k.extra[it.key()] = *it;
    if (!k.extra.contains("seq")) k.extra["seq"] = {{"length", 16}, {"swing", 50}, {"steps", json::object()}};
    k.volume = Num(j, "volume", 0.8f, 0, 1);
    k.bpm = Num(j, "bpm", 120, float(kMinBpm), float(kMaxBpm));
    const auto banks = j.find("banks");
    if (banks == j.end() || !banks->is_array()) return k;
    for (int b = 0; b < kBanks && b < int(banks->size()); ++b)
    {
        const json& bank = (*banks)[size_t(b)];
        const auto pads = bank.find("pads");
        if (pads == bank.end() || !pads->is_array()) continue;
        for (int i = 0; i < kPadsPerBank && i < int(pads->size()); ++i)
        {
            const json& o = (*pads)[size_t(i)];
            if (!o.is_object()) continue;
            const Pad d = DefaultPad(b, i);
            Pad& p = k.At(b, i);
            p.assetId = Str(o, "asset_id");
            if (!ValidAssetId(p.assetId) && p.assetId.rfind("file:", 0) != 0) p.assetId.clear();
            p.note = int(Num(o, "note", float(d.note), 0, 127));
            p.gainDb = Num(o, "gain_db", 0, -60, 12);
            p.pan = Num(o, "pan", 0, -1, 1);
            p.tune = Num(o, "tune", 0, -48, 48);
            p.attack = Num(o, "attack", 0, 0, 10);
            p.decay = Num(o, "decay", 0.3f, 0, 10);
            p.sustain = Num(o, "sustain", 1, 0, 1);
            p.release = Num(o, "release", 0.05f, 0, 10);
            p.mode = ModeFrom(Str(o, "mode"));
            p.choke = int(Num(o, "choke", 0, 0, 16));
            p.velocity = Num(o, "velocity", 1, 0, 1);
            p.start = Num(o, "start", 0, 0, 1);
            p.end = Num(o, "end", 1, 0, 1);
            p.sync = SyncFrom(Str(o, "sync"));
        }
    }
    return k;
}

void CopySound(const Pad& from, Pad& to)
{
    const int note = to.note;
    to = from;
    to.note = note;
}

json SoundToJson(const SoundInfo& s)
{
    json j;
    j["title"] = s.title;
    if (!s.packTitle.empty()) j["pack"] = s.packTitle;
    if (!s.publisher.empty()) j["publisher"] = s.publisher;
    if (!s.sampleType.empty()) j["sample_type"] = s.sampleType;
    if (s.bpm > 0) j["bpm"] = s.bpm;
    if (!s.key.empty()) j["key"] = s.key;
    if (s.durationMs > 0) j["duration_ms"] = s.durationMs;
    if (s.sizeBytes > 0) j["size_bytes"] = s.sizeBytes;
    if (!s.audioUrl.empty()) j["audio"] = s.audioUrl;
    if (!s.previewUrl.empty()) j["preview"] = s.previewUrl;
    if (!s.unavailable.empty()) j["unavailable"] = s.unavailable;
    return j;
}

SoundInfo SoundFromJson(const json& j)
{
    SoundInfo s;
    if (!j.is_object()) return s;
    s.title = Str(j, "title");
    s.packTitle = Str(j, "pack");
    s.publisher = Str(j, "publisher");
    s.sampleType = Str(j, "sample_type");
    s.bpm = Num(j, "bpm", 0, 0, 1000);
    s.key = Str(j, "key");
    if (auto it = j.find("duration_ms"); it != j.end() && it->is_number()) s.durationMs = it->get<int64_t>();
    if (auto it = j.find("size_bytes"); it != j.end() && it->is_number()) s.sizeBytes = it->get<int64_t>();
    s.audioUrl = Str(j, "audio");
    s.previewUrl = Str(j, "preview");
    s.unavailable = Str(j, "unavailable");
    return s;
}

std::string NoteName(int note)
{
    static const char* names[] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    note = std::clamp(note, 0, 127);
    return std::string(names[note % 12]) + std::to_string(note / 12 - 1);
}

} // namespace scbeats
