#include "kit.h"

#include <algorithm>
#include <cctype>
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

const char* StopPadKey(StopPad s) { return s == StopPad::All ? "all" : s == StopPad::Group ? "group" : ""; }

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

double LiveStepBeats(LiveStep s, double barBeats)
{
    switch (s)
    {
    case LiveStep::Eighth: return 0.5;
    case LiveStep::Quarter: return 1;
    case LiveStep::Half: return 2;
    case LiveStep::Bar1: return barBeats;
    case LiveStep::Bar2: return barBeats * 2;
    case LiveStep::Bar4: return barBeats * 4;
    case LiveStep::Bar8: return barBeats * 8;
    default: return 0;
    }
}

namespace
{
const char* const kLiveSteps[int(LiveStep::Count)] = {"auto", "off", "1/8", "1/4", "1/2", "1", "2", "4", "8"};
}
const char* LiveStepKey(LiveStep s) { return kLiveSteps[int(s)]; }

LiveStep LiveStepFrom(const std::string& key, LiveStep def)
{
    for (int i = 0; i < int(LiveStep::Count); ++i)
        if (key == kLiveSteps[i]) return LiveStep(i);
    return def;
}

bool IsLoopPad(const Pad& p, const SoundInfo* info)
{
    if (p.mode == PadMode::Loop) return true;
    if (std::fabs(p.end - p.start) < 0.98f) return false;
    return p.HasSound() && info && (info->sampleType == "loop" || (p.IsLocalFile() && info->bpm > 0));
}

LiveStep LiveStepOf(const KitData& kit, int pad, const SoundInfo* info)
{
    const Pad& p = kit.pads[size_t(pad)];
    if (!kit.live) return LiveStep::Off;
    if (p.liveStart != LiveStep::Auto) return p.liveStart;
    return IsLoopPad(p, info) ? kit.liveStart : LiveStep::Off;
}

SyncMode LiveSync(const KitData& kit, int pad, const SoundInfo* info)
{
    const Pad& p = kit.pads[size_t(pad)];
    if (p.sync != SyncMode::Off || LiveStepOf(kit, pad, info) == LiveStep::Off || !IsLoopPad(p, info)) return p.sync;
    return SyncMode::Stretch;
}

bool ParseKey(const std::string& text, MusicalKey& out)
{
    static constexpr int kNotes[] = {9, 11, 0, 2, 4, 5, 7}; // A..G
    if (text.empty()) return false;
    const char n = char(std::toupper(static_cast<unsigned char>(text[0])));
    if (n < 'A' || n > 'G') return false;
    int tonic = kNotes[n - 'A'];
    size_t at = 1;
    if (at < text.size() && (text[at] == '#' || text[at] == 'b')) tonic += text[at++] == '#' ? 1 : 11;
    while (at < text.size() && (text[at] == ' ' || text[at] == '_')) ++at;
    std::string scale = text.substr(at);
    if (scale != "M")
        for (char& c : scale) c = char(std::tolower(static_cast<unsigned char>(c)));
    const bool minor = scale == "m" || scale == "min" || scale == "minor";
    if (!minor && !scale.empty() && scale != "M" && scale != "maj" && scale != "major") return false;
    out = {tonic % 12, minor};
    return true;
}

std::string KeyName(const MusicalKey& key)
{
    static const char* const kMajor[] = {"C", "Db", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B"};
    static const char* const kMinor[] = {"Cm", "C#m", "Dm", "Ebm", "Em", "Fm", "F#m", "Gm", "G#m", "Am", "Bbm", "Bm"};
    return (key.minor ? kMinor : kMajor)[((key.tonic % 12) + 12) % 12];
}

int SemitonesToKey(const MusicalKey& from, const MusicalKey& to)
{
    const auto major = [](const MusicalKey& k) { return k.tonic + (k.minor ? 3 : 0); };
    const int up = ((major(to) - major(from)) % 12 + 12) % 12;
    return up > 6 ? up - 12 : up;
}

bool AutoKeyWorks(const KitData& kit, int pad, const SoundInfo* info)
{
    MusicalKey k;
    const Pad& p = kit.pads[size_t(pad)];
    return p.autoKey && p.HasSound() && info && ParseKey(info->key, k) && ParseKey(kit.key, k);
}

Pad PadAsPlayed(const KitData& kit, int pad, const SoundInfo* info)
{
    Pad p = kit.pads[size_t(pad)];
    if (p.sync != SyncMode::Stretch) p.shift = 0; // one that only Live stretches keeps its key, as on the site
    p.sync = LiveSync(kit, pad, info);
    if (!AutoKeyWorks(kit, pad, info)) return p;
    MusicalKey from, to;
    ParseKey(info->key, from);
    ParseKey(kit.key, to);
    p.tune = 0;
    p.shift = 0;
    const int semis = SemitonesToKey(from, to);
    if (p.sync != SyncMode::Off && info->bpm > 0)
    {
        p.sync = SyncMode::Stretch;
        p.shift = semis;
    }
    else
        p.tune = float(semis);
    return p;
}

std::string PadKey(const KitData& kit, int pad, const SoundInfo* info, double bpm)
{
    MusicalKey k;
    if (!kit.pads[size_t(pad)].HasSound() || !info || !ParseKey(info->key, k)) return {};
    const Pad p = PadAsPlayed(kit, pad, info);
    double semis = double(p.tune);
    if (info->bpm > 0 && p.sync == SyncMode::Stretch) semis += p.shift;
    if (info->bpm > 0 && bpm > 0 && p.sync == SyncMode::Pitch) semis += 12 * std::log2(bpm / info->bpm);
    const double whole = std::round(semis);
    if (std::fabs(semis - whole) > 0.3) return {};
    k.tonic = ((k.tonic + int(whole)) % 12 + 12) % 12;
    return KeyName(k);
}

double LoopTempo(const std::string& title, const std::string& sampleType, double bpm, int64_t durationMs)
{
    if (sampleType != "loop" || bpm <= 0 || durationMs <= 0) return bpm;
    std::string t = title;
    for (char& c : t) c = char(std::tolower(static_cast<unsigned char>(c)));
    const size_t at = t.find("bpm");
    if (at == std::string::npos) return bpm;
    size_t end = at;
    while (end > 0 && t[end - 1] == ' ') --end;
    size_t from = end;
    while (from > 0 && (std::isdigit(static_cast<unsigned char>(t[from - 1])) || t[from - 1] == '.')) --from;
    const double said = from < end ? std::atof(t.substr(from, end - from).c_str()) : 0;
    if (said < kMinBpm || said > kMaxBpm || std::fabs(said - bpm) <= 1.5) return bpm;
    const auto wholeBars = [&](double tempo) {
        const double bars = double(durationMs) / 1000 * tempo / 240;
        return bars > 0.9 && std::fabs(bars - std::round(bars)) < 0.02;
    };
    return wholeBars(said) && !wholeBars(bpm) ? said : bpm;
}

float SnapToBar(float at, double bar, float lo, float hi)
{
    if (bar <= 0) return at;
    double best = -1;
    const auto take = [&](double line) {
        if (line < double(lo) - 1e-6 || line > double(hi) + 1e-6) return;
        if (best < 0 || std::fabs(line - double(at)) < std::fabs(best - double(at))) best = line;
    };
    // a last line right beside the end is the end: files are seldom exact
    for (int i = 0; i * bar < 1 - bar * 0.1; ++i) take(i * bar);
    take(1);
    return best < 0 ? at : float(best);
}

double LiveLoopBeats(double seconds, double bpm)
{
    if (seconds <= 0 || bpm <= 0) return 0;
    const double beats = seconds * bpm / 60, whole = std::round(beats);
    if (whole >= 1 && std::fabs(beats - whole) <= 0.15) return whole;
    return std::max(0.25, std::round(beats * 4) / 4);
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
    // left out as they are by default: kits without Live stay as they were
    if (!kit.key.empty()) j["key"] = kit.key;
    if (kit.live) j["live"] = true;
    if (kit.liveStart != LiveStep::Bar1) j["live_start"] = LiveStepKey(kit.liveStart);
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
            // only when there is something to say, as the site writes them
            if (p.shift) o["shift"] = std::clamp(p.shift, -12, 12);
            if (p.feel != 1) o["feel"] = Round(std::clamp(p.feel, 0.125f, 8.0f), 0.0001);
            o["hp_hz"] = Round(std::clamp(p.hpHz, kFilterMinHz, kFilterMaxHz), 0.1);
            o["hp_q"] = Round(std::clamp(p.hpQ, kFilterMinQ, kFilterMaxQ), 0.001);
            o["lp_hz"] = Round(std::clamp(p.lpHz, kFilterMinHz, kFilterMaxHz), 0.1);
            o["lp_q"] = Round(std::clamp(p.lpQ, kFilterMinQ, kFilterMaxQ), 0.001);
            o["delay_send"] = Round(std::clamp(p.delaySend, 0.0f, 1.0f), 0.001);
            o["reverb_send"] = Round(std::clamp(p.reverbSend, 0.0f, 1.0f), 0.001);
            if (p.liveStart != LiveStep::Auto) o["live_start"] = LiveStepKey(p.liveStart);
            if (p.autoKey) o["auto_key"] = true;
            if (p.latch) o["latch"] = true;
            if (p.stop != StopPad::None && !p.HasSound()) o["stop"] = StopPadKey(p.stop);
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
        if (it.key() != "banks" && it.key() != "volume" && it.key() != "bpm" && it.key() != "version" && it.key() != "live" &&
            it.key() != "live_start")
            k.extra[it.key()] = *it;
    if (!k.extra.contains("seq")) k.extra["seq"] = {{"length", 16}, {"swing", 50}, {"steps", json::object()}};
    k.volume = Num(j, "volume", 0.8f, 0, 1);
    k.bpm = Num(j, "bpm", 120, float(kMinBpm), float(kMaxBpm));
    if (const auto live = j.find("live"); live != j.end() && live->is_boolean()) k.live = live->get<bool>();
    if (MusicalKey key; ParseKey(Str(j, "key"), key))
    {
        k.key = KeyName(key);
        k.extra.erase("key");
    }
    k.liveStart = LiveStepFrom(Str(j, "live_start"), LiveStep::Bar1);
    if (k.liveStart == LiveStep::Auto || k.liveStart == LiveStep::Off) k.liveStart = LiveStep::Bar1;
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
            p.shift = int(Num(o, "shift", 0, -12, 12));
            p.feel = Num(o, "feel", 1, 0.125f, 8);
            p.hpHz = Num(o, "hp_hz", kFilterMinHz, kFilterMinHz, kFilterMaxHz);
            p.hpQ = Num(o, "hp_q", kFilterFlatQ, kFilterMinQ, kFilterMaxQ);
            p.lpHz = Num(o, "lp_hz", kFilterMaxHz, kFilterMinHz, kFilterMaxHz);
            p.lpQ = Num(o, "lp_q", kFilterFlatQ, kFilterMinQ, kFilterMaxQ);
            p.delaySend = Num(o, "delay_send", 0, 0, 1);
            p.reverbSend = Num(o, "reverb_send", 0, 0, 1);
            p.liveStart = LiveStepFrom(Str(o, "live_start"), LiveStep::Auto);
            if (const auto on = o.find("auto_key"); on != o.end() && on->is_boolean()) p.autoKey = on->get<bool>();
            if (const auto latch = o.find("latch"); latch != o.end() && latch->is_boolean()) p.latch = latch->get<bool>();
            if (const std::string stop = Str(o, "stop"); !p.HasSound()) p.stop = stop == "all" ? StopPad::All : stop == "group" ? StopPad::Group : StopPad::None;
        }
    }
    return k;
}

json KitFileFromJson(json j)
{
    auto hasPads = [](const json& k) {
        const auto b = k.is_object() ? k.find("banks") : k.end();
        return k.is_object() && b != k.end() && b->is_array();
    };
    if (!j.is_object()) return nullptr;
    if (const auto kit = j.find("kit"); kit == j.end() || !hasPads(*kit))
    {
        if (const auto data = j.find("data"); data != j.end() && hasPads(*data))
        {
            // the API's answer. Someone else's kit is not saved over: it starts as a new one
            json kitData = std::move(*data);
            j.erase("data");
            j["kit"] = std::move(kitData);
            const auto editable = j.find("editable");
            if (editable == j.end() || !editable->is_boolean() || !editable->get<bool>())
            {
                j.erase("id");
                j.erase("visibility");
            }
        }
        else if (hasPads(j))
            j = json{{"kit", std::move(j)}};
        else
            return nullptr;
    }
    // a plugin state names its kit in "meta"
    if (const auto meta = j.find("meta"); !j.contains("title") && meta != j.end() && meta->is_object()) j["title"] = Str(*meta, "title");
    for (const char* key : {"title", "visibility", "id"})
        if (j.contains(key) && !j[key].is_string()) j.erase(key);
    if (const auto sounds = j.find("sounds"); sounds != j.end() && sounds->is_object())
    {
        const json why = j.value("unavailable", json::object());
        for (auto it = sounds->begin(); it != sounds->end(); ++it)
        {
            if (it->is_null()) // the API: this account can't play it
            {
                const std::string reason = why.is_object() ? Str(why, it.key().c_str()) : std::string();
                *it = json{{"unavailable", reason.empty() ? "removed" : reason}};
            }
            else if (it->is_object() && it->contains("pack") && (*it)["pack"].is_object())
            {
                const std::string title = Str((*it)["pack"], "title");
                (*it)["pack"] = title;
            }
        }
    }
    return j;
}

void SetSound(Pad& pad, const std::string& assetId)
{
    if (pad.assetId != assetId)
    {
        pad.shift = 0;
        pad.feel = 1;
    }
    pad.assetId = assetId;
    pad.stop = StopPad::None;
    pad.start = 0;
    pad.end = 1;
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
    if (!s.instrumentPaths.empty()) j["instrument_paths"] = s.instrumentPaths;
    if (!s.unavailable.empty()) j["unavailable"] = s.unavailable;
    if (!s.orangatorPatch.empty())
        j["orangator"] = {{"json", s.orangatorPatch}, {"rate", s.orangatorRate}, {"frames", s.orangatorFrames}};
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
    s.bpm = LoopTempo(s.title, s.sampleType, s.bpm, s.durationMs); // one kept before this was checked
    if (auto it = j.find("duration_ms"); it != j.end() && it->is_number()) s.durationMs = it->get<int64_t>();
    if (auto it = j.find("size_bytes"); it != j.end() && it->is_number()) s.sizeBytes = it->get<int64_t>();
    if (auto o = j.find("orangator"); o != j.end() && o->is_object())
    {
        const auto patch = Str(*o, "json");
        const auto rate = int(Num(*o, "rate", 0, 0, 192001));
        const auto frames = int(Num(*o, "frames", 0, 0, 192000 * 60 + 1));
        if (!patch.empty() && patch.size() <= (1u << 20) && rate >= 8000 && rate <= 192000 && frames > 0 && frames <= rate * 60)
        {
            s.orangatorPatch = patch;
            s.orangatorRate = rate;
            s.orangatorFrames = frames;
        }
    }
    s.audioUrl = Str(j, "audio");
    s.previewUrl = Str(j, "preview");
    if (auto it = j.find("instrument_paths"); it != j.end() && it->is_array())
        for (const auto& p : *it)
            if (p.is_string()) s.instrumentPaths.push_back(p.get<std::string>());
    s.unavailable = Str(j, "unavailable");
    return s;
}

std::string NoteName(int note)
{
    static const char* names[] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    note = std::clamp(note, 0, 127);
    return std::string(names[note % 12]) + std::to_string(note / 12 - 1);
}

// --- pad colours --------------------------------------------------------------------------------

PadType PadTypeOf(const std::vector<std::string>& instrumentPaths, const std::string& title)
{
    // instrument tag prefixes, most specific first
    static const std::pair<const char*, PadType> kByTag[] = {
        {"drums/kick", PadType::Kick},       {"drums/snare", PadType::Snare},   {"drums/clap", PadType::Clap},
        {"drums/hihat", PadType::Hat},       {"drums/cymbal", PadType::Cymbal}, {"drums/tom", PadType::Perc},
        {"drums/percussion", PadType::Perc}, {"drums", PadType::Perc},          {"bass", PadType::Bass},
        {"strings/double-bass", PadType::Bass}, {"synth/bass", PadType::Bass},  {"mallets", PadType::Melody},
        {"synth/lead", PadType::Melody},     {"synth/pluck", PadType::Melody},  {"synth/sequence", PadType::Melody},
        {"woodwinds", PadType::Melody},      {"brass", PadType::Melody},        {"synth/brass", PadType::Melody},
        {"keys", PadType::Chords},           {"guitar", PadType::Chords},       {"strings", PadType::Chords},
        {"synth", PadType::Chords},          {"vocals", PadType::Vocals},       {"fx", PadType::Fx},
    };
    for (const auto& [prefix, type] : kByTag)
    {
        const std::string pre(prefix);
        for (const auto& p : instrumentPaths)
            if (p == pre || (p.size() > pre.size() && p.compare(0, pre.size(), pre) == 0 && p[pre.size()] == '/')) return type;
    }

    // title words, checked in order: "808 kick" is a kick, "kick and bass loop" too
    std::vector<std::string> words;
    std::string w;
    for (const char c : title + " ")
    {
        if (std::isalnum(static_cast<unsigned char>(c))) w += char(std::tolower(static_cast<unsigned char>(c)));
        else if (!w.empty())
        {
            words.push_back(w);
            w.clear();
        }
    }
    // "hi-hat", "hi hats": one word
    for (size_t i = 0; i + 1 < words.size(); ++i)
        if (words[i] == "hi" && (words[i + 1] == "hat" || words[i + 1] == "hats")) words[i] = "hihat";
    static const std::pair<std::vector<const char*>, PadType> kByWord[] = {
        {{"kick", "bd", "bassdrum"}, PadType::Kick},
        {{"snare", "sd", "rim", "rimshot", "sidestick"}, PadType::Snare},
        {{"clap", "claps", "snap"}, PadType::Clap},
        {{"hihat", "hihats", "hh", "hat", "hats"}, PadType::Hat},
        {{"crash", "ride", "cymbal", "splash", "china"}, PadType::Cymbal},
        {{"tom", "toms", "perc", "percussion", "shaker", "conga", "bongo", "tamb", "tambourine", "cowbell", "clave", "drum", "drums",
          "break", "beat"},
         PadType::Perc},
        {{"bass", "808", "sub"}, PadType::Bass},
        {{"vox", "vocal", "vocals", "voice", "choir"}, PadType::Vocals},
        {{"fx", "riser", "whoosh", "impact", "sweep", "noise"}, PadType::Fx},
        {{"melody", "lead", "kalimba", "vibraphone", "vibes", "marimba", "bell", "bells", "flute", "pluck", "arp"}, PadType::Melody},
        {{"chord", "chords", "piano", "keys", "rhodes", "organ", "guitar", "ukulele", "strum", "strings", "pad"}, PadType::Chords},
    };
    for (const auto& [list, type] : kByWord)
        for (const char* k : list)
            if (std::find(words.begin(), words.end(), k) != words.end()) return type;
    return PadType::None;
}

uint32_t PadTypeColor(PadType t)
{
    switch (t)
    {
    case PadType::Kick: return 0xff5d5d;
    case PadType::Snare: return 0xffd24d;
    case PadType::Clap: return 0xff70c3;
    case PadType::Hat: return 0x4da6ff;
    case PadType::Cymbal: return 0x4fd38c;
    case PadType::Perc: return 0xff9740;
    case PadType::Bass: return 0x9d7dff;
    case PadType::Chords: return 0x36d3d3;
    case PadType::Melody: return 0xc4e85b;
    case PadType::Vocals: return 0xf2a6ff;
    case PadType::Fx: return 0xa3acb6;
    case PadType::None: break;
    }
    return 0;
}

const char* PadTypeName(PadType t)
{
    static const char* names[] = {"", "Kick", "Snare", "Clap", "Hi-hat", "Cymbal", "Percussion", "Bass", "Chords", "Melody", "Vocals", "FX"};
    return names[int(t)];
}

} // namespace scbeats
