#include "mcp_hub.h"

#include "../beats_plugin.h"
#include "../settings.h"
#include "listen.h"
#include "mcp_server.h"
#include "plugin_info.h"
#include "sound_analysis.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <set>
#include <stdexcept>

namespace scbeats
{

using nlohmann::json;
namespace sc = samplecloud;
namespace fs = std::filesystem;

namespace
{

constexpr int kRate = 48000;
constexpr double kMaxRenderSeconds = 120;
constexpr double kMaxTail = 10;
constexpr size_t kMaxNotes = 4096;
constexpr size_t kKeepRenders = 64;
constexpr int kLoadTimeoutMs = 60000;
constexpr int kRenderTimeoutMs = 55000; // both fit into the server's kCallTimeoutMs
constexpr int kCloudTimeoutMs = 60000;

[[noreturn]] void Fail(const std::string& message) { throw std::runtime_error(message); }

std::string Lower(std::string s)
{
    for (auto& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

json Ok(const json& value) { return {{"content", json::array({mcp::TextContent(value.dump(-1, ' ', false, json::error_handler_t::replace))})}, {"isError", false}}; }

double Round(double v, int digits)
{
    const double k = std::pow(10.0, digits);
    return std::round(v * k) / k;
}
double Db(double v) { return v > 1e-7 ? 20 * std::log10(v) : -140.0; }

// ---- arguments: null counts as left out; a wrong type is an error, not the default

const json* Arg(const json& args, const char* key)
{
    const auto it = args.find(key);
    return it == args.end() || it->is_null() ? nullptr : &*it;
}
std::string ArgString(const json& args, const char* key)
{
    const json* v = Arg(args, key);
    if (!v) return {};
    if (!v->is_string()) Fail(std::string("\"") + key + "\" is a string");
    return v->get<std::string>();
}
double ArgNumber(const json& args, const char* key, double def, double lo, double hi)
{
    const json* v = Arg(args, key);
    if (!v) return def;
    if (!v->is_number()) Fail(std::string("\"") + key + "\" is a number");
    const double d = v->get<double>();
    if (!(d >= lo && d <= hi)) Fail(std::string("\"") + key + "\" is " + json(lo).dump() + ".." + json(hi).dump());
    return d;
}
int ArgInt(const json& args, const char* key, int def, int lo, int hi)
{
    const double d = ArgNumber(args, key, def, lo, hi);
    if (d != std::floor(d)) Fail(std::string("\"") + key + "\" is a whole number");
    return int(d);
}
bool ArgFlag(const json& args, const char* key, bool def)
{
    const json* v = Arg(args, key);
    if (!v) return def;
    if (!v->is_boolean()) Fail(std::string("\"") + key + "\" is true or false");
    return v->get<bool>();
}
/// "a,b" or ["a", "b"], as "a,b".
std::string ArgList(const json& args, const char* key)
{
    const json* v = Arg(args, key);
    if (!v) return {};
    if (v->is_string()) return v->get<std::string>();
    if (!v->is_array()) Fail(std::string("\"") + key + "\" is a string or a list of strings");
    std::string out;
    for (const auto& x : *v)
    {
        if (!x.is_string()) Fail(std::string("\"") + key + "\" is a string or a list of strings");
        out += (out.empty() ? "" : ",") + x.get<std::string>();
    }
    return out;
}
int PadArg(const json& v, const char* key)
{
    const int pad = v.is_string() ? PadFromName(v.get<std::string>()) : -1;
    if (pad < 0) Fail(std::string("\"") + key + "\" is a pad: A1..A16, B1..B16, C1..C16, D1..D16, not " + v.dump());
    return pad;
}
std::set<int> PadList(const json& args, const char* key)
{
    std::set<int> pads;
    const json* v = Arg(args, key);
    if (!v) return pads;
    if (!v->is_array()) Fail(std::string("\"") + key + "\" is a list of pads");
    for (const auto& p : *v) pads.insert(PadArg(p, key));
    return pads;
}
/// Refuses names a tool does not know, so a typo is not a silent no-op.
void CheckKeys(const json& args, std::initializer_list<const char*> known)
{
    for (auto it = args.begin(); it != args.end(); ++it)
        if (it.key() != "instance" && std::none_of(known.begin(), known.end(), [&](const char* k) { return it.key() == k; }))
            Fail("unknown argument \"" + it.key() + "\"");
}

bool IsAssetId(const std::string& id)
{
    return id.size() == 30 && id.rfind("ast_", 0) == 0 && std::all_of(id.begin() + 4, id.end(), [](unsigned char c) { return std::isdigit(c) || std::isupper(c); });
}
std::string AssetArg(const json& args, const char* key)
{
    const std::string id = ArgString(args, key);
    if (!IsAssetId(id)) Fail(std::string("\"") + key + "\" is a sound's id, as search_sounds gives it (ast_...)");
    return id;
}

// ---- pads

struct PadNumber
{
    const char* key;
    double min, max;
};
constexpr PadNumber kPadNumbers[] = {
    {"gain_db", -60, 12}, {"pan", -1, 1},        {"tune", -48, 48},    {"attack", 0, 10},     {"decay", 0, 10},     {"sustain", 0, 1},
    {"release", 0, 10},   {"choke", 0, 16},      {"velocity", 0, 1},   {"start", 0, 1},       {"end", 0, 1},        {"hp_hz", 20, 20000},
    {"hp_q", 0.5, 10},    {"lp_hz", 20, 20000},  {"lp_q", 0.5, 10},    {"delay_send", 0, 1},  {"reverb_send", 0, 1},
};
const char* const kModes[] = {"oneshot", "mono", "gate", "loop"};
const char* const kSyncs[] = {"off", "pitch", "slice", "stretch"};
const char* const kPadSteps[] = {"auto", "off", "1/8", "1/4", "1/2", "1", "2", "4", "8"};
const char* const kStops[]= {"none", "all", "group"};
const char* const kKitSteps[] = {"1/8", "1/4", "1/2", "1", "2", "4", "8"};

json PadToJson(const KitData& kit, int pad)
{
    return KitToJson(kit, false)["banks"][size_t(pad / kPadsPerBank)]["pads"][size_t(pad % kPadsPerBank)];
}

template <size_t N>
void OneOf(const json& v, const char* key, const char* const (&names)[N])
{
    std::string all;
    for (const char* n : names)
    {
        if (v.is_string() && v.get<std::string>() == n) return;
        all += std::string(all.empty() ? "" : ", ") + n;
    }
    Fail(std::string("\"") + key + "\" is one of " + all);
}

SoundInfo FileInfo(const std::string& path)
{
    SoundInfo info;
    info.title = sc::PathToUtf8(sc::PathFromUtf8(path).stem());
    info.publisher = "Your computer";
    return info;
}

/// How a pad's sound is doing: "ready", "loading" or "failed" with the reason.
json SoundState(BeatsPlugin& b, const std::string& id)
{
    if (b.Sound(id)) return "ready";
    json out = "loading";
    b.Cloud().Read([&](const CloudSession::View& v) {
        const auto it = v.sounds.find(id);
        if (it != v.sounds.end() && it->second.state == CloudSession::SoundState::Failed) out = "failed: " + it->second.message;
    });
    return out;
}

json SoundJson(BeatsPlugin& b, const std::string& id)
{
    json j = {{"id", id}};
    if (const SoundInfo* s = b.Info(id))
    {
        j["title"] = s->title;
        if (!s->packTitle.empty()) j["pack"] = s->packTitle;
        if (!s->sampleType.empty()) j["type"] = s->sampleType;
        if (s->bpm > 0) j["bpm"] = Round(s->bpm, 2);
        if (!s->key.empty()) j["key"] = s->key;
        if (s->durationMs > 0) j["seconds"] = Round(double(s->durationMs) / 1000, 2);
        if (!s->instrumentPaths.empty()) j["instruments"] = s->instrumentPaths;
    }
    j["state"] = SoundState(b, id);
    return j;
}

/// A pad for the assistant: its sound, and the settings that are not the defaults.
json PadSummary(BeatsPlugin& b, int pad)
{
    const Pad& p = b.Kit().pads[size_t(pad)];
    json j = {{"pad", PadName(pad)}, {"note", p.note}};
    if (p.HasSound()) j["sound"] = SoundJson(b, p.assetId);
    const json now = PadToJson(b.Kit(), pad);
    static const json defaults = PadToJson(EmptyKit(), 0);
    for (auto it = now.begin(); it != now.end(); ++it)
    {
        if (it.key() == "asset_id" || it.key() == "note" || (defaults.contains(it.key()) && *it == defaults[it.key()])) continue;
        j[it.key()] = it->is_number_float() ? json(Round(it->get<double>(), 5)) : *it;
    }
    return j;
}

// ---- the pattern

Pattern KitPattern(const KitData& kit) { return PatternFromJson(kit.extra.is_object() ? kit.extra.value("seq", json::object()) : json::object()); }

json PatternSummary(const Pattern& p)
{
    json tracks = json::object(), velocities = json::object();
    for (const auto& [pad, row] : p.steps)
    {
        bool exact = true;
        tracks[PadName(pad)] = StepsToText(row, p.length, &exact);
        if (!exact) velocities[PadName(pad)] = row;
    }
    json j = {{"length", p.length}, {"swing", p.swing}, {"tracks", tracks}};
    if (!velocities.empty()) j["velocities"] = velocities;
    return j;
}

/// length, swing, tracks and replace of a call, over the pattern p.
void ChangePattern(Pattern& p, const json& args, int maxSteps)
{
    if (ArgFlag(args, "replace", false)) p.steps.clear();
    p.length = ArgInt(args, "length", p.length, 1, maxSteps);
    p.swing = ArgNumber(args, "swing", p.swing, kMinSwing, kMaxSwing);
    if (const json* tracks = Arg(args, "tracks"))
    {
        if (!tracks->is_object()) Fail("\"tracks\" is an object: {\"A1\": \"x...x...\"}");
        for (auto it = tracks->begin(); it != tracks->end(); ++it)
        {
            const int pad = PadArg(json(it.key()), "tracks");
            std::vector<int> row;
            if (it->is_string())
            {
                std::string error;
                if (!StepsFromText(it->get<std::string>(), row, error)) Fail(it.key() + ": " + error);
            }
            else if (it->is_array())
                for (const auto& v : *it)
                {
                    if (!v.is_number_integer() || v.get<int>() < 0 || v.get<int>() > 127) Fail(it.key() + ": velocities are 0..127, 0 for a rest");
                    row.push_back(v.get<int>());
                }
            else if (!it->is_null())
                Fail(it.key() + ": steps are a text (\"x...x...\") or a list of velocities");
            if (row.size() > size_t(p.length))
                Fail(it.key() + " has " + std::to_string(row.size()) + " steps, the pattern " + std::to_string(p.length) + ": give \"length\" too");
            if (std::any_of(row.begin(), row.end(), [](int v) { return v > 0; }))
                p.steps[pad] = std::move(row);
            else
                p.steps.erase(pad);
        }
    }
    // steps past a shorter length do not play
    for (auto it = p.steps.begin(); it != p.steps.end();)
    {
        if (it->second.size() > size_t(p.length)) it->second.resize(size_t(p.length));
        it = std::any_of(it->second.begin(), it->second.end(), [](int v) { return v > 0; }) ? std::next(it) : p.steps.erase(it);
    }
}

// ---- renders on disk

fs::path RendersFolder()
{
    const auto dir = sc::PathFromUtf8(CloudSession::DataFolderPath()) / "mcp" / "renders";
    std::error_code ec;
    fs::create_directories(dir, ec);
    return dir;
}
bool ValidRenderId(const std::string& id)
{
    return id.size() >= 2 && id.size() <= 24 && id[0] == 'r' && std::all_of(id.begin() + 1, id.end(), [](char c) { return c >= '0' && c <= '9'; });
}
std::string RenderArg(const json& args)
{
    const std::string id = ArgString(args, "render_id");
    if (!ValidRenderId(id)) Fail("\"render_id\" is a render's id, as render_pattern gives it (r...)");
    return id;
}
fs::path RenderPath(const std::string& id) { return RendersFolder() / (id + ".wav"); }
std::string RenderUri(const std::string& id) { return "beats://renders/" + id + ".wav"; }

AudioPtr LoadRender(const std::string& id)
{
    std::string error;
    AudioPtr a = DecodeAudioFile(sc::PathToUtf8(RenderPath(id)), error, true);
    if (!a || a->Channels() < 2) Fail("render " + id + " is gone (the newest 64 are kept)");
    return a;
}

std::vector<std::pair<fs::file_time_type, fs::path>> RenderFiles()
{
    std::error_code ec;
    std::vector<std::pair<fs::file_time_type, fs::path>> files;
    for (const auto& f : fs::directory_iterator(RendersFolder(), ec))
        if (f.path().extension() == ".wav" && ValidRenderId(sc::PathToUtf8(f.path().stem()))) files.emplace_back(f.last_write_time(ec), f.path());
    std::sort(files.rbegin(), files.rend()); // the newest first
    return files;
}

/// MCP resources: the renders on disk. Runs on the server's threads: files only.
json RenderResources(const std::string& method, const json& params)
{
    std::error_code ec;
    if (method == "resources/list")
    {
        json list = json::array();
        for (const auto& [time, path] : RenderFiles())
        {
            const std::string id = sc::PathToUtf8(path.stem());
            list.push_back({{"uri", RenderUri(id)}, {"name", id + ".wav"}, {"title", "Beats render " + id}, {"mimeType", "audio/wav"}, {"size", fs::file_size(path, ec)}});
        }
        return {{"resources", list}};
    }
    const std::string uri = params.contains("uri") && params["uri"].is_string() ? params["uri"].get<std::string>() : "";
    const std::string prefix = "beats://renders/";
    if (uri.rfind(prefix, 0) != 0 || uri.size() < prefix.size() + 6 || uri.compare(uri.size() - 4, 4, ".wav") != 0) Fail("no resource " + uri);
    const std::string id = uri.substr(prefix.size(), uri.size() - prefix.size() - 4);
    if (!ValidRenderId(id)) Fail("no resource " + uri);
    std::ifstream in(RenderPath(id), std::ios::binary);
    if (!in) Fail("render " + id + " is gone (the newest 64 are kept)");
    const std::vector<uint8_t> data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return {{"contents", json::array({{{"uri", uri}, {"mimeType", "audio/wav"}, {"blob", mcp::Base64Of(data)}}})}};
}

// ---- sample.cloud

/// A sound of the catalog as the assistant sees it; full: everything the API says that helps to choose.
json AssetJson(const sc::Asset& a, bool full)
{
    json j = {{"id", a.id}, {"title", a.title}};
    if (!a.sampleType.empty()) j["type"] = a.sampleType;
    if (a.bpm > 0) j["bpm"] = Round(a.bpm, 2);
    if (!a.key.empty()) j["key"] = a.key;
    if (a.durationMs > 0) j["seconds"] = Round(double(a.durationMs) / 1000, 2);
    if (a.pack) j["pack"] = full ? json{{"slug", a.pack->slug}, {"title", a.pack->title}} : json(a.pack->title);
    if (!a.instruments.empty()) j["instruments"] = a.instruments;
    if (!a.genres.empty()) j["genres"] = a.genres;
    if (!a.moods.empty()) j["moods"] = a.moods;
    if (const auto it = a.raw.find("attributes"); it != a.raw.end() && it->is_array() && !it->empty()) j["attributes"] = *it;
    if (const auto it = a.raw.find("goes_with"); it != a.raw.end() && !it->is_null()) j["goes_with"] = *it;
    if (a.license) j["license"] = a.license->title.empty() ? a.license->slug : a.license->title;
    if (!a.attribution.empty()) j["attribution"] = a.attribution;
    if (full)
    {
        if (!a.tags.empty()) j["tags"] = a.tags;
        if (!a.author.empty()) j["author"] = a.author;
        if (!a.publisherName.empty()) j["publisher"] = a.publisherName;
        if (!a.description.empty()) j["description"] = a.description;
        for (const char* key : {"features", "stats"})
            if (const auto it = a.raw.find(key); it != a.raw.end() && !it->is_null()) j[key] = *it;
        if (const auto s = a.raw.find("sample"); s != a.raw.end() && s->is_object())
            for (const char* key : {"music", "loudness_lufs", "true_peak_dbtp", "channels", "sample_rate"})
                if (const auto it = s->find(key); it != s->end() && !it->is_null()) j[key] = *it;
        j["page"] = CloudSession::SoundPageUrl(a.id);
    }
    return j;
}

json KitListJson(const std::vector<sc::KitSummary>& kits, const std::string& query, bool mine)
{
    json list = json::array();
    for (const auto& k : kits)
    {
        if (!query.empty() && Lower(k.title + " " + k.description).find(query) == std::string::npos) continue;
        json j = {{"id", k.id}, {"title", k.title}, {"pads", k.padCount}, {"updated", k.updatedAt}};
        if (!k.description.empty()) j["description"] = k.description;
        if (mine)
            j["visibility"] = k.visibility;
        else
            j["by"] = k.owner.handle.empty() ? k.owner.name : k.owner.handle;
        list.push_back(std::move(j));
    }
    return list;
}

/// The effects and sends switched off: the pads as they are, at the master volume.
void MakeDry(OfflineJob& job)
{
    FxSettings dry;
    dry.volume = job.fx.volume;
    dry.compRatio = 0; // 1:1
    job.fx = dry;
    for (auto& p : job.kit.pads) p.delaySend = p.reverbSend = 0;
}

void CheckUnsaved(BeatsPlugin& b, const json& args)
{
    if (b.Dirty() && !ArgFlag(args, "discard_changes", false))
        Fail("the open kit has unsaved changes: save_kit first, or give discard_changes: true if the user does not want them");
}

void CheckVisibility(const std::string& v)
{
    if (v != "private" && v != "unlisted" && v != "public") Fail("\"visibility\" is private, unlisted or public");
}
void SetVisibility(BeatsPlugin& b, const std::string& v)
{
    CheckVisibility(v);
    b.SetKitVisibility(v);
}

void CheckKitId(const std::string& id)
{
    if (id.rfind("kit_", 0) != 0 || id.size() > 64 || !std::all_of(id.begin(), id.end(), [](unsigned char c) { return std::isalnum(c) || c == '_'; }))
        Fail("\"id\" is a kit's id, as list_kits gives it (kit_...)");
}

int SlotOf(clap_id id) { return id >= kParamSlot0 && id < kParamSlot0 + kSlots * 5 ? int(id - kParamSlot0) / 5 : -1; }
} // namespace

McpHub& McpHub::Instance()
{
    static McpHub hub;
    return hub;
}

// ---------------------------------------------------------------------------- instances

void McpHub::Register(BeatsPlugin* plugin, std::function<void()> wake)
{
    auto e = std::make_unique<Entry>();
    e->id = m_nextId++;
    e->plugin = plugin;
    {
        std::lock_guard<std::mutex> lock(m_wakeMutex);
        m_wakes[e->id] = std::move(wake);
    }
    m_entries.push_back(std::move(e));
    if (!m_toolsSet)
    {
        auto& server = mcp::Server::Instance();
        server.SetTools(Tools(), Instructions());
        server.SetResources(RenderResources);
        server.SetWaker([this] { WakeAll(); });
        m_toolsSet = true;
    }
    if (m_entries.size() == 1)
    {
        *m_cancel = false;
        ApplySettings();
    }
}

void McpHub::Unregister(BeatsPlugin* plugin)
{
    const auto it = std::find_if(m_entries.begin(), m_entries.end(), [&](const auto& e) { return e->plugin == plugin; });
    if (it == m_entries.end()) return;
    const uint32_t id = (*it)->id;
    {
        std::lock_guard<std::mutex> lock(m_wakeMutex);
        m_wakes.erase(id);
    }
    for (auto op = m_ops.begin(); op != m_ops.end();)
        if (op->instance == id)
        {
            op->reply(mcp::ToolError("Beats instance " + std::to_string(id) + " was closed"));
            op = m_ops.erase(op);
        }
        else
            ++op;
    m_entries.erase(it);
    if (!m_entries.empty()) return;
    // the last one: no thread of the hub outlives it (the module may be unloaded next)
    *m_cancel = true;
    mcp::Server::Instance().Stop();
    StopTicker();
    for (auto& w : m_workers) w.thread.join();
    m_workers.clear();
    m_played.clear();
}

void McpHub::ApplySettings()
{
    auto& server = mcp::Server::Instance();
    McpSettings s = GetMcpSettings();
    if (s.enabled && s.token.empty())
    {
        s.token = mcp::NewToken();
        SetMcpSettings(s);
    }
    const bool enabled = s.enabled && !m_entries.empty();
    server.Configure(enabled, s.port, s.token);
    m_lastTry = Clock::now();
    m_retry = enabled && !server.GetStatus().running;
    enabled ? StartTicker() : StopTicker();
}

void McpHub::WakeAll()
{
    std::lock_guard<std::mutex> lock(m_wakeMutex);
    for (auto& [id, wake] : m_wakes) wake();
}

/// While calls run (or the port was taken) the hosts are asked for on_main_thread again and again.
void McpHub::StartTicker()
{
    if (m_ticker.joinable()) return;
    m_tickQuit = false;
    m_ticker = std::thread([this] {
        std::unique_lock<std::mutex> lock(m_tickMutex);
        while (!m_tickQuit)
        {
            m_tickCv.wait_for(lock, std::chrono::milliseconds(m_busy ? 30 : 1000));
            if (m_tickQuit) break;
            if (!m_busy && !m_retry) continue;
            lock.unlock();
            WakeAll();
            lock.lock();
        }
    });
}

void McpHub::StopTicker()
{
    if (!m_ticker.joinable()) return;
    {
        std::lock_guard<std::mutex> lock(m_tickMutex);
        m_tickQuit = true;
    }
    m_tickCv.notify_all();
    m_ticker.join();
}

McpHub::Entry* McpHub::ById(uint32_t id)
{
    for (auto& e : m_entries)
        if (e->id == id) return e.get();
    return nullptr;
}

McpHub::Entry& McpHub::Find(const json& args)
{
    if (m_entries.empty()) Fail("no Beats instance is open");
    if (const json* v = Arg(args, "instance"))
    {
        Entry* e = v->is_number_integer() && v->get<int64_t>() > 0 ? ById(v->get<uint32_t>()) : nullptr;
        if (!e) Fail("there is no Beats instance " + v->dump() + "; get_status lists them");
        return *e;
    }
    Entry* withEditor = nullptr;
    int editors = 0;
    for (auto& e : m_entries)
        if (e->plugin->EditorOpen()) withEditor = e.get(), ++editors;
    return editors == 1 ? *withEditor : *m_entries.back();
}

// ---------------------------------------------------------------------------- running calls

void McpHub::Pump()
{
    if (m_retry && Clock::now() - m_lastTry > std::chrono::seconds(3)) ApplySettings();
    for (auto& call : mcp::Server::Instance().TakeCalls()) Dispatch(call.name, call.args, call.reply);
    for (auto w = m_workers.begin(); w != m_workers.end();)
        if (*w->done)
        {
            w->thread.join();
            w = m_workers.erase(w);
        }
        else
            ++w;
    if (!m_ops.empty())
    {
        std::vector<Op> ops;
        ops.swap(m_ops);
        const auto now = Clock::now();
        std::vector<Op> keep;
        for (auto& op : ops)
        {
            bool done = true;
            try
            {
                done = op.step(now >= op.deadline);
            }
            catch (const std::exception& ex)
            {
                op.reply(mcp::ToolError(ex.what()));
            }
            if (!done) keep.push_back(std::move(op));
        }
        // ops a step added while running go after the ones that were there
        for (auto& op : m_ops) keep.push_back(std::move(op));
        m_ops = std::move(keep);
    }
    const bool busy = !m_ops.empty();
    if (m_busy.exchange(busy) != busy && busy) m_tickCv.notify_all();
}

void McpHub::AddOp(Entry& e, Reply reply, int timeoutMs, std::function<bool(bool)> step)
{
    m_ops.push_back({e.id, Clock::now() + std::chrono::milliseconds(timeoutMs), std::move(reply), std::move(step)});
}

void McpHub::Background(Entry& e, Reply reply, int timeoutMs, std::function<json()> work, std::function<void(Entry&, json)> then)
{
    struct Result
    {
        json value;
        std::string error;
    };
    auto result = std::make_shared<Result>();
    auto done = std::make_shared<std::atomic<bool>>(false);
    m_workers.push_back({std::thread([result, done, work = std::move(work)] {
                             try
                             {
                                 result->value = work();
                             }
                             catch (const std::exception& ex)
                             {
                                 result->error = ex.what();
                                 if (result->error.empty()) result->error = "it failed";
                             }
                             *done = true;
                         }),
                         done});
    AddOp(e, reply, timeoutMs, [this, id = e.id, reply, result, done, then = std::move(then)](bool timedOut) {
        if (!*done)
        {
            if (timedOut) Fail("it took too long; try again");
            return false;
        }
        if (!result->error.empty()) Fail(result->error);
        if (!then)
            reply(Ok(result->value));
        else if (Entry* e = ById(id))
            then(*e, std::move(result->value));
        return true;
    });
}

void McpHub::WhenLoaded(Entry& e, std::vector<std::string> ids, Reply reply, int timeoutMs, std::function<void(Entry&)> then)
{
    AddOp(e, reply, timeoutMs, [this, id = e.id, ids = std::move(ids), then = std::move(then)](bool timedOut) {
        Entry* e = ById(id);
        if (!e) return true;
        if (!timedOut)
            for (const auto& s : ids)
                if (SoundState(*e->plugin, s) == "loading") return false;
        then(*e);
        return true;
    });
}

void McpHub::Dispatch(const std::string& name, const json& args, Reply reply)
{
    try
    {
        if (name == "get_status") return reply(Ok(GetStatus()));
        if (name == "read_render") return reply(ReadRender(args));
        Entry& e = Find(args);
        if (name == "get_kit") return reply(Ok(GetKit(e, args)));
        if (name == "list_kits") return ListKits(e, args, reply);
        if (name == "open_kit") return OpenKit(e, args, reply);
        if (name == "new_kit") return reply(Ok(NewKit(e, args)));
        if (name == "edit_kit") return reply(Ok(EditKit(e, args)));
        if (name == "save_kit") return SaveKit(e, args, reply);
        if (name == "delete_kit") return DeleteKit(e, args, reply);
        if (name == "search_sounds") return SearchSounds(e, args, reply);
        if (name == "list_search_terms") return ListSearchTerms(e, args, reply);
        if (name == "get_sound") return GetSound(e, args, reply);
        if (name == "set_pads") return SetPads(e, args, reply);
        if (name == "move_pad") return reply(Ok(MovePad(e, args)));
        if (name == "set_pattern") return reply(Ok(SetPattern(e, args)));
        if (name == "get_effects") return reply(Ok(GetEffects(e)));
        if (name == "set_effects") return reply(Ok(SetEffects(e, args)));
        if (name == "undo") return reply(Ok(UndoRedo(e, args)));
        if (name == "play") return Play(e, args, reply);
        if (name == "render_pattern") return RenderPattern(e, args, reply);
        if (name == "render_notes") return RenderNotes(e, args, reply);
        if (name == "render_pad") return RenderPad(e, args, reply);
        if (name == "listen") return Listen(e, args, reply);
        reply(mcp::ToolError("unknown tool: " + name));
    }
    catch (const std::exception& ex)
    {
        reply(mcp::ToolError(ex.what()));
    }
}

// ---------------------------------------------------------------------------- kits

json McpHub::GetStatus()
{
    json list = json::array();
    uint32_t def = 0;
    if (!m_entries.empty()) def = Find(json::object()).id;
    for (auto& e : m_entries)
    {
        BeatsPlugin& b = *e->plugin;
        const KitMeta& m = b.Meta();
        json kit = {{"title", m.title}, {"unsaved_changes", b.Dirty()}};
        if (!m.id.empty())
        {
            kit["id"] = m.id;
            kit["visibility"] = m.visibility;
            kit["editable"] = m.editable;
            if (!m.owner.empty()) kit["owner"] = m.owner;
            if (m.visibility != "private") kit["page"] = b.Cloud().KitUrl(m.id);
        }
        if (!b.KitFile().empty()) kit["file"] = b.KitFile();
        int pads = 0, loading = 0, failed = 0;
        for (const auto& p : b.Kit().pads)
        {
            if (!p.HasSound()) continue;
            ++pads;
            const std::string state = SoundState(b, p.assetId).get<std::string>();
            loading += state == "loading";
            failed += state.rfind("failed", 0) == 0;
        }
        json i = {{"instance", e->id},
                  {"default", e->id == def},
                  {"window_open", b.EditorOpen()},
                  {"kit", kit},
                  {"pads_with_sounds", pads},
                  {"pattern_tracks", KitPattern(b.Kit()).steps.size()},
                  {"tempo", {{"kit_bpm", b.KitBpm()}, {"follow_host", b.FollowHost()}, {"host_bpm", b.HostBpm()}, {"playing_at", Round(b.EffectiveBpm(), 2)}}}};
        if (loading) i["sounds_loading"] = loading;
        if (failed) i["sounds_failed"] = failed;
        std::string account, user, message;
        b.Cloud().Read([&](const CloudSession::View& v) {
            account = v.account == CloudSession::Account::SignedIn ? "signed in" : v.account == CloudSession::Account::Checking ? "checking" : "signed out";
            user = v.userName;
            if (v.termsNeeded) message = "the user has to accept sample.cloud's terms in Beats' window before a download";
        });
        i["account"] = user.empty() ? account : account + " as " + user;
        if (!message.empty()) i["needs_user"] = message;
        list.push_back(std::move(i));
    }
    return {{"version", SCBEATS_VERSION}, {"instances", list}};
}

json McpHub::GetKit(Entry& e, const json& args)
{
    CheckKeys(args, {"banks", "include_empty", "raw"});
    BeatsPlugin& b = *e.plugin;
    if (ArgFlag(args, "raw", false))
    {
        std::string state;
        b.StateSaveToString(state); // the kit with the volume as it is now
        const json s = json::parse(state);
        json j = {{"title", b.Meta().title}, {"visibility", b.Meta().visibility}, {"kit", s["kit"]}, {"sounds", s["sounds"]}};
        if (!b.Meta().id.empty() && b.Meta().editable) j["id"] = b.Meta().id;
        return j;
    }
    const std::string banks = ArgString(args, "banks");
    const bool empty = ArgFlag(args, "include_empty", false);
    json pads = json::array();
    for (int i = 0; i < kPads; ++i)
    {
        if (!banks.empty() && Lower(banks).find(char('a' + i / kPadsPerBank)) == std::string::npos) continue;
        if (empty || b.Kit().pads[size_t(i)].HasSound()) pads.push_back(PadSummary(b, i));
    }
    return {{"instance", e.id},
            {"title", b.Meta().title},
            {"unsaved_changes", b.Dirty()},
            {"kit_bpm", b.KitBpm()},
            {"playing_at", Round(b.EffectiveBpm(), 2)},
            {"volume", Round(b.ParamValue(kParamVolume), 3)},
            {"live", b.Kit().live},
            {"live_start", LiveStepKey(b.Kit().liveStart)},
            {"key", b.Kit().key},
            {"pads", pads},
            {"pattern", PatternSummary(KitPattern(b.Kit()))}};
}

void McpHub::ListKits(Entry& e, const json& args, Reply reply)
{
    CheckKeys(args, {"scope", "query", "offset", "limit"});
    const std::string scope = ArgString(args, "scope").empty() ? "mine" : ArgString(args, "scope");
    const std::string query = Lower(ArgString(args, "query"));
    if (scope == "files")
    {
        json list = json::array();
        for (const auto& k : CloudSession::LocalKits())
            if (query.empty() || Lower(k.title).find(query) != std::string::npos) list.push_back({{"path", k.path}, {"title", k.title}, {"info", k.info}});
        return reply(Ok({{"scope", scope}, {"kits", list}}));
    }
    if (scope != "mine" && scope != "public") Fail("\"scope\" is mine, public or files");
    sc::KitQuery q;
    q.scope = scope;
    q.limit = ArgInt(args, "limit", 50, 1, 100);
    q.offset = ArgInt(args, "offset", 0, 0, 1000000);
    auto client = e.plugin->Cloud().Client();
    Background(e, reply, kCloudTimeoutMs, [client, q, query]() -> json {
        if (q.scope == "mine" && !client->IsSignedIn()) Fail("the user is not signed in to sample.cloud: scope public or files works, or ask them to sign in in Beats' window");
        int next = -1;
        auto r = client->ListKits(q, &next);
        if (!r) Fail("sample.cloud: " + CloudSession::Describe(r.error()));
        json out = {{"scope", q.scope}, {"kits", KitListJson(*r, query, q.scope == "mine")}};
        if (next > q.offset) out["next_offset"] = next;
        return out;
    });
}

void McpHub::OpenKit(Entry& e, const json& args, Reply reply)
{
    CheckKeys(args, {"id", "path", "kit", "discard_changes"});
    BeatsPlugin& b = *e.plugin;
    const std::string id = ArgString(args, "id"), path = ArgString(args, "path");
    const json* kit = Arg(args, "kit");
    if (int(!id.empty()) + int(!path.empty()) + int(kit != nullptr) != 1) Fail("give one of \"id\", \"path\" and \"kit\"");
    CheckUnsaved(b, args);
    const uint64_t before = b.KitGeneration();
    b.Cloud().ClearKitMessage();
    if (!id.empty())
    {
        CheckKitId(id);
        b.OpenKit(id);
    }
    else if (!path.empty())
    {
        std::error_code ec;
        if (!fs::is_regular_file(sc::PathFromUtf8(path), ec)) Fail("there is no file " + path);
        b.OpenKitFile(path);
    }
    else if (!b.Cloud().OpenKitJson(*kit))
        Fail("\"kit\" is not a kit: it needs \"banks\" (4 of 16 \"pads\"), as get_kit with raw: true gives it");
    AddOp(e, reply, kCloudTimeoutMs, [this, iid = e.id, reply, before](bool timedOut) {
        Entry* e = ById(iid);
        BeatsPlugin& b = *e->plugin;
        if (b.KitGeneration() == before)
        {
            std::string message;
            b.Cloud().Read([&](const CloudSession::View& v) {
                if (!v.kitBusy) message = v.kitMessage;
            });
            if (!message.empty()) Fail(message);
            if (timedOut) Fail("the kit did not open in time");
            return false;
        }
        std::vector<std::string> ids;
        for (const auto& p : b.Kit().pads)
            if (p.HasSound()) ids.push_back(p.assetId);
        WhenLoaded(*e, ids, reply, 40000, [this, reply](Entry& e) { reply(Ok(GetKit(e, json::object()))); });
        return true;
    });
}

json McpHub::NewKit(Entry& e, const json& args)
{
    CheckKeys(args, {"title", "bpm", "discard_changes"});
    BeatsPlugin& b = *e.plugin;
    const std::string title = ArgString(args, "title");
    const double bpm = ArgNumber(args, "bpm", 120, kMinBpm, kMaxBpm);
    CheckUnsaved(b, args);
    b.NewKit();
    if (!title.empty()) b.SetKitTitle(title);
    if (Arg(args, "bpm")) b.SetKitBpm(bpm);
    return GetKit(e, json::object());
}

json McpHub::EditKit(Entry& e, const json& args)
{
    CheckKeys(args, {"title", "visibility", "bpm", "follow_host", "volume", "live", "live_start", "key"});
    BeatsPlugin& b = *e.plugin;
    const std::string title = ArgString(args, "title"), visibility = ArgString(args, "visibility");
    if (title.size() > 200) Fail("\"title\" is at most 200 characters");
    if (!visibility.empty()) CheckVisibility(visibility);
    const double bpm = ArgNumber(args, "bpm", 0, kMinBpm, kMaxBpm), volume = ArgNumber(args, "volume", 0, 0, 1);
    const bool follow = ArgFlag(args, "follow_host", false), live = ArgFlag(args, "live", false);
    if (const json* step = Arg(args, "live_start")) OneOf(*step, "live_start", kKitSteps);
    if (const json* key = Arg(args, "key"))
        if (MusicalKey k; !key->is_string() || (!key->get<std::string>().empty() && !ParseKey(key->get<std::string>(), k))) Fail("\"key\" is a key like Em, F# or Bb, or \"\" for none");
    if (!title.empty()) b.SetKitTitle(title);
    if (!visibility.empty()) SetVisibility(b, visibility);
    if (Arg(args, "bpm")) b.SetKitBpm(bpm);
    if (Arg(args, "follow_host")) b.SetFollowHost(follow);
    if (Arg(args, "live")) b.SetLive(live);
    if (const json* key = Arg(args, "key")) b.SetKitKey(key->get<std::string>());
    if (const json* step = Arg(args, "live_start")) b.SetLiveStart(LiveStepFrom(step->get<std::string>(), LiveStep::Bar1));
    if (Arg(args, "volume"))
    {
        b.BeginGesture(kParamVolume);
        b.SetVolumeFromUi(volume, true);
        b.EndGesture(kParamVolume);
    }
    json out = {{"title", b.Meta().title}, {"visibility", b.Meta().visibility}, {"kit_bpm", b.KitBpm()}, {"follow_host", b.FollowHost()},
                {"playing_at", Round(b.EffectiveBpm(), 2)}, {"volume", Round(b.ParamValue(kParamVolume), 3)}, {"live", b.Kit().live},
                {"live_start", LiveStepKey(b.Kit().liveStart)}, {"key", b.Kit().key}, {"unsaved_changes", b.Dirty()}};
    if (Arg(args, "bpm") && std::fabs(b.EffectiveBpm() - b.KitBpm()) > 0.05) out["note"] = "loops follow the host's tempo now: follow_host: false makes them follow the kit's";
    return out;
}

void McpHub::SaveKit(Entry& e, const json& args, Reply reply)
{
    CheckKeys(args, {"as_new", "visibility", "to_file", "upload_files", "rights"});
    BeatsPlugin& b = *e.plugin;
    const bool asNew = ArgFlag(args, "as_new", false), toFile = ArgFlag(args, "to_file", false), upload = ArgFlag(args, "upload_files", false);
    if (upload && !ArgFlag(args, "rights", false))
        Fail("upload_files sends the pads' own files to sample.cloud: ask the user whether they made these sounds or may share them, then give rights: true");
    bool busy = false;
    b.Cloud().Read([&](const CloudSession::View& v) { busy = v.kitBusy; });
    if (busy) Fail("a kit is being opened or saved: try again in a moment");
    // a copy of a public kit is not published along with it, unless asked to
    const std::string visibility = ArgString(args, "visibility");
    if (!visibility.empty())
        SetVisibility(b, visibility);
    else if (asNew && !b.Meta().id.empty())
        SetVisibility(b, "private");
    const uint64_t before = b.KitSaves();
    toFile ? b.SaveKitFile() : b.SaveKit(asNew, upload);
    AddOp(e, reply, 110000, [this, iid = e.id, reply, before](bool timedOut) {
        BeatsPlugin& b = *ById(iid)->plugin;
        bool busy = false;
        std::string message;
        b.Cloud().Read([&](const CloudSession::View& v) {
            busy = v.kitBusy;
            message = v.kitMessage;
        });
        if (b.KitSaves() == before)
        {
            // the message comes a little before the result of a save that worked
            if (!busy && (message.rfind("Not saved", 0) == 0 || message.rfind("Could not write", 0) == 0)) Fail(message);
            if (timedOut) Fail("the save did not finish in time: get_status tells whether the kit still has unsaved changes");
            return false;
        }
        json out = {{"message", message}, {"title", b.Meta().title}};
        // signed out it went into a file although the kit may have an id of its own
        if (message.rfind("Saved on this computer", 0) == 0)
            out["file"] = b.KitFile();
        else
        {
            out["id"] = b.Meta().id;
            out["visibility"] = b.Meta().visibility;
            out["page"] = b.Cloud().KitUrl(b.Meta().id);
        }
        reply(Ok(out));
        return true;
    });
}

void McpHub::DeleteKit(Entry& e, const json& args, Reply reply)
{
    CheckKeys(args, {"id", "path", "discard_changes"});
    BeatsPlugin& b = *e.plugin;
    const std::string id = ArgString(args, "id"), path = ArgString(args, "path");
    if (id.empty() == path.empty()) Fail("give \"id\" or \"path\"");
    if (!id.empty()) CheckKitId(id);
    std::string title;
    if (!path.empty())
    {
        // only the kits list_kits shows: no other file on the disk
        const auto kits = CloudSession::LocalKits();
        const auto it = std::find_if(kits.begin(), kits.end(), [&](const auto& k) { return k.path == path; });
        if (it == kits.end()) Fail("\"path\" is a kit file, as list_kits with scope files gives it");
        title = it->title;
    }
    auto isOpen = [id, path](BeatsPlugin& b) { return id.empty() ? b.Meta().id.empty() && b.KitFile() == path : b.Meta().id == id; };
    if (isOpen(b)) CheckUnsaved(b, args);
    auto client = b.Cloud().Client();
    Background(
        e, reply, kCloudTimeoutMs,
        [client, id, path]() -> json {
            if (id.empty())
            {
                std::error_code ec;
                if (!fs::remove(sc::PathFromUtf8(path), ec)) Fail("could not delete " + path);
                return nullptr;
            }
            if (auto r = client->DeleteKit(id); !r) Fail("not deleted: " + CloudSession::Describe(r.error()));
            return nullptr;
        },
        [isOpen, id, path, title, reply](Entry& e, json) {
            // the open kit goes with it, as with the window's Delete
            const bool open = isOpen(*e.plugin);
            if (open) e.plugin->NewKit();
            e.plugin->Cloud().LoadKits();
            json out = {{"deleted", id.empty() ? path : id}};
            if (!title.empty()) out["title"] = title;
            if (open) out["note"] = "it was the open kit: Beats has a new empty one now";
            reply(Ok(out));
        });
}

// ---------------------------------------------------------------------------- sounds

void McpHub::SearchSounds(Entry& e, const json& args, Reply reply)
{
    // the names and meanings of GET /v1/assets
    static const char* const kLists[] = {"instrument", "genre", "mood", "attribute", "tag", "exclude_instrument", "exclude_genre", "exclude_mood", "exclude_attribute", "exclude_tag"};
    CheckKeys(args, {"q", "mode", "sample_type", "instrument", "genre", "mood", "attribute", "tag", "exclude_instrument", "exclude_genre", "exclude_mood",
                     "exclude_attribute", "exclude_tag", "bpm_min", "bpm_max", "key", "pack", "similar_to", "goes_with", "no_attribution", "all_takes", "sort",
                     "seed", "facets", "limit", "cursor"});
    sc::AssetQuery q;
    q.kind = "sample";
    q.webAudioOnly = true; // what a pad can load
    q.q = ArgString(args, "q");
    q.sampleType = ArgList(args, "sample_type");
    q.pack = ArgString(args, "pack");
    q.key = ArgString(args, "key");
    q.sort = ArgString(args, "sort");
    q.cursor = ArgString(args, "cursor");
    q.includeFacets = ArgFlag(args, "facets", false);
    q.limit = ArgInt(args, "limit", 20, 1, 100);
    if (Arg(args, "bpm_min")) q.bpmMin = ArgNumber(args, "bpm_min", 0, 0, 1000);
    if (Arg(args, "bpm_max")) q.bpmMax = ArgNumber(args, "bpm_max", 0, 0, 1000);
    for (const char* key : kLists)
        if (const std::string v = ArgList(args, key); !v.empty()) q.extra.emplace_back(key, v);
    const std::string mode = ArgString(args, "mode");
    if (mode == "semantic" && q.q.empty()) Fail("mode semantic needs \"q\": a description of the sound");
    if (!mode.empty()) q.extra.emplace_back("mode", mode);
    if (Arg(args, "seed")) q.extra.emplace_back("seed", ArgString(args, "seed"));
    for (const char* key : {"similar_to", "goes_with"})
        if (Arg(args, key)) q.extra.emplace_back(key, AssetArg(args, key));
    if (ArgFlag(args, "no_attribution", false)) q.extra.emplace_back("no_attribution", "true");
    // as the browser and the site's pad picker: one take per multisampled hit or note
    q.extra.emplace_back("components", ArgFlag(args, "all_takes", false) ? "all" : "representatives");
    if (!ArgFlag(args, "all_takes", false)) q.extra.emplace_back("variants", "one");
    auto client = e.plugin->Cloud().Client();
    Background(e, reply, kCloudTimeoutMs, [client, q]() -> json {
        auto r = client->SearchAssets(q);
        if (!r) Fail("the search on sample.cloud failed: " + CloudSession::Describe(r.error()));
        json sounds = json::array();
        for (const auto& a : r->items) sounds.push_back(AssetJson(a, false));
        json out = {{"sounds", sounds}};
        if (r->total) out["total"] = *r->total;
        if (r->hasMore && !r->nextCursor.empty()) out["next_cursor"] = r->nextCursor;
        if (!r->facets.empty()) out["facets"] = r->facets;
        return out;
    });
}

void McpHub::ListSearchTerms(Entry& e, const json& args, Reply reply)
{
    CheckKeys(args, {"facet", "query"});
    const std::string facet = Lower(ArgString(args, "facet")), query = Lower(ArgString(args, "query"));
    auto client = e.plugin->Cloud().Client();
    Background(e, reply, kCloudTimeoutMs, [client, facet, query]() -> json {
        auto r = client->GetTaxonomy("en");
        if (!r) Fail("sample.cloud: " + CloudSession::Describe(r.error()));
        json out = json::array();
        for (const auto& f : *r)
        {
            if (!facet.empty() && f.slug != facet) continue;
            if (!f.appliesTo.empty() && std::find(f.appliesTo.begin(), f.appliesTo.end(), "sample") == f.appliesTo.end()) continue;
            // the search's argument: instruments -> instrument
            json j = {{"facet", f.slug}, {"search_argument", f.field.empty() || f.field.back() != 's' ? f.field : f.field.substr(0, f.field.size() - 1)}};
            json terms = json::array();
            for (const auto& t : f.terms)
                if (query.empty() || Lower(t.value + " " + t.label).find(query) != std::string::npos) terms.push_back(t.value);
            if (!query.empty() && terms.empty()) continue;
            if (facet.empty() && query.empty())
                j["term_count"] = terms.size();
            else
                j["terms"] = terms;
            out.push_back(std::move(j));
        }
        if (out.empty()) Fail("no such facet or term; without arguments the facets are listed");
        return {{"facets", out}};
    });
}

void McpHub::GetSound(Entry& e, const json& args, Reply reply)
{
    CheckKeys(args, {"id"});
    const std::string id = AssetArg(args, "id");
    auto client = e.plugin->Cloud().Client();
    Background(e, reply, kCloudTimeoutMs, [client, id]() -> json {
        auto r = client->GetAsset(id);
        if (!r) Fail("sample.cloud: " + CloudSession::Describe(r.error()));
        return AssetJson(*r, true);
    });
}

// ---------------------------------------------------------------------------- pads

void McpHub::SetPads(Entry& e, const json& args, Reply reply)
{
    CheckKeys(args, {"pads"});
    const json* list = Arg(args, "pads");
    if (!list || !list->is_array() || list->empty() || list->size() > size_t(kPads)) Fail("\"pads\" is a list of 1..64 changes, each with \"pad\"");

    // everything is checked before anything changes
    struct Change
    {
        int pad;
        json fields = json::object();
    };
    auto changes = std::make_shared<std::vector<Change>>();
    std::map<std::string, SoundInfo> files;
    std::vector<std::string> unknown;
    std::set<int> seen;
    for (const auto& c : *list)
    {
        if (!c.is_object() || !Arg(c, "pad")) Fail("each change is an object with \"pad\"");
        Change out;
        out.pad = PadArg(c["pad"], "pad");
        const std::string where = PadName(out.pad) + ": ";
        if (!seen.insert(out.pad).second) Fail(where + "given twice");
        try
        {
            const std::string sound = ArgString(c, "sound"), file = ArgString(c, "file");
            const bool clear = ArgFlag(c, "clear", false);
            if (int(!sound.empty()) + int(!file.empty()) + int(clear) > 1) Fail("give one of sound, file and clear");
            if (!sound.empty() || !file.empty() || clear)
            {
                // a new sound plays whole, unless this call sets the markers
                out.fields["start"] = 0;
                out.fields["end"] = 1;
                out.fields["asset_id"] = nullptr;
            }
            if (!sound.empty())
            {
                out.fields["asset_id"] = AssetArg(c, "sound");
                const SoundInfo* known = e.plugin->Info(sound);
                if ((!known || known->audioUrl.empty()) && std::find(unknown.begin(), unknown.end(), sound) == unknown.end()) unknown.push_back(sound);
            }
            if (!file.empty())
            {
                std::error_code ec;
                if (!IsAudioFileName(file)) Fail("\"file\" is a WAV, AIFF, FLAC, MP3 or Ogg file");
                if (!fs::is_regular_file(sc::PathFromUtf8(file), ec)) Fail("there is no file " + file);
                out.fields["asset_id"] = "file:" + file;
                files["file:" + file] = FileInfo(file);
            }
            for (auto it = c.begin(); it != c.end(); ++it)
            {
                const std::string& key = it.key();
                if (it->is_null() || key == "pad" || key == "sound" || key == "file" || key == "clear") continue;
                if (key == "note")
                {
                    int note = -1;
                    if (it->is_string() ? !mcp::ParseNoteName(it->get<std::string>(), note) : !it->is_number_integer() || (note = it->get<int>()) < 0 || note > 127)
                        Fail("\"note\" is a MIDI note, 0..127 or a name (C2 = 36)");
                    out.fields[key] = note;
                    continue;
                }
                if (key == "mode") OneOf(*it, "mode", kModes);
                else if (key == "sync") OneOf(*it, "sync", kSyncs);
                else if (key == "live_start") OneOf(*it, "live_start", kPadSteps);
                else if (key == "stop") OneOf(*it, "stop", kStops);
                else if (key == "latch" || key == "auto_key")
                {
                    if (!it->is_boolean()) Fail("\"" + key + "\" is true or false");
                }
                else
                {
                    const auto n = std::find_if(std::begin(kPadNumbers), std::end(kPadNumbers), [&](const PadNumber& k) { return key == k.key; });
                    if (n == std::end(kPadNumbers)) Fail("unknown setting \"" + key + "\"");
                    ArgNumber(c, n->key, 0, n->min, n->max);
                }
                out.fields[key] = *it;
            }
        }
        catch (const std::exception& ex)
        {
            Fail(where + ex.what());
        }
        changes->push_back(std::move(out));
    }

    auto apply = [this, changes, reply](Entry& e, std::map<std::string, SoundInfo> info) {
        BeatsPlugin& b = *e.plugin;
        std::vector<std::string> ids;
        b.ChangeKit(
            "pads",
            [&](KitData& kit) {
                // through the kit's own JSON: the same names, ranges and rounding
                json j = KitToJson(kit, false);
                for (const auto& c : *changes)
                {
                    json& pad = j["banks"][size_t(c.pad / kPadsPerBank)]["pads"][size_t(c.pad % kPadsPerBank)];
                    // what fitted the old sound to a mix of the Loop Mixer goes with it
                    if (c.fields.contains("asset_id") && c.fields["asset_id"] != pad["asset_id"])
                        for (const char* key : {"shift", "feel"}) pad.erase(key);
                    pad.update(c.fields);
                }
                kit = KitFromJson(j);
            },
            std::move(info));
        for (const auto& c : *changes)
        {
            const std::string& id = b.Kit().pads[size_t(c.pad)].assetId;
            if (id.empty()) continue;
            ids.push_back(id);
            // one that failed before gets another try
            if (c.fields.contains("asset_id") && !b.Kit().pads[size_t(c.pad)].IsLocalFile() && SoundState(b, id).get<std::string>().rfind("failed", 0) == 0)
                b.Cloud().RequestSound(id, b.Info(id) ? *b.Info(id) : SoundInfo{}, true);
        }
        WhenLoaded(e, ids, reply, kLoadTimeoutMs, [changes, reply](Entry& e) {
            json pads = json::array();
            for (const auto& c : *changes) pads.push_back(PadSummary(*e.plugin, c.pad));
            reply(Ok({{"pads", pads}}));
        });
    };
    if (unknown.empty()) return apply(e, std::move(files));
    auto client = e.plugin->Cloud().Client();
    Background(
        e, reply, 50000,
        [client, unknown]() -> json {
            json out = json::object();
            for (const auto& id : unknown)
            {
                auto r = client->GetAsset(id);
                if (!r) Fail("sound " + id + ": " + CloudSession::Describe(r.error()) + ". No pad was changed");
                if (r->kind != "sample") Fail(id + " is a " + r->kind + ", not a sound a pad can play. No pad was changed");
                out[id] = SoundToJson(CloudSession::InfoFrom(*r));
            }
            return out;
        },
        [apply, files](Entry& e, json found) {
            auto info = files;
            for (auto it = found.begin(); it != found.end(); ++it) info[it.key()] = SoundFromJson(*it);
            apply(e, std::move(info));
        });
}

json McpHub::MovePad(Entry& e, const json& args)
{
    CheckKeys(args, {"from", "to", "copy"});
    if (!Arg(args, "from") || !Arg(args, "to")) Fail("give \"from\" and \"to\"");
    const int from = PadArg(args["from"], "from"), to = PadArg(args["to"], "to");
    if (!e.plugin->Kit().pads[size_t(from)].HasSound()) Fail(PadName(from) + " has no sound");
    e.plugin->MovePad(from, to, ArgFlag(args, "copy", false));
    return {{"pads", json::array({PadSummary(*e.plugin, from), PadSummary(*e.plugin, to)})}, {"note", "the pattern's tracks stay on their pads"}};
}

json McpHub::SetPattern(Entry& e, const json& args)
{
    CheckKeys(args, {"tracks", "length", "swing", "replace"});
    BeatsPlugin& b = *e.plugin;
    Pattern p = KitPattern(b.Kit());
    ChangePattern(p, args, kMaxSeqSteps);
    // the lengths the site's sequencer offers
    static const int kLengths[] = {8, 12, 16, 24, 32, 48, 64};
    if (std::find(std::begin(kLengths), std::end(kLengths), p.length) == std::end(kLengths)) Fail("a kit's pattern has 8, 12, 16, 24, 32, 48 or 64 steps; render_pattern takes any length up to 256");
    b.ChangeKit("pattern", [&](KitData& kit) {
        if (!kit.extra.is_object()) kit.extra = json::object();
        kit.extra["seq"] = PatternToJson(p, kit.extra.value("seq", json::object()));
    });
    json out = PatternSummary(KitPattern(b.Kit()));
    json silent = json::array();
    for (const auto& [pad, row] : p.steps)
        if (!b.Kit().pads[size_t(pad)].HasSound()) silent.push_back(PadName(pad));
    if (!silent.empty()) out["pads_without_a_sound"] = silent;
    return out;
}

json McpHub::UndoRedo(Entry& e, const json& args)
{
    CheckKeys(args, {"redo", "steps"});
    BeatsPlugin& b = *e.plugin;
    const bool redo = ArgFlag(args, "redo", false);
    const int steps = ArgInt(args, "steps", 1, 1, int(BeatsPlugin::kUndoSteps));
    json done = json::array();
    for (int i = 0; i < steps && (redo ? b.CanRedo() : b.CanUndo()); ++i)
    {
        redo ? b.Redo() : b.Undo();
        done.push_back(b.Status());
    }
    if (done.empty()) Fail(redo ? "there is nothing to redo" : "there is nothing to undo");
    return {{"done", done}, {"can_undo", b.CanUndo()}, {"can_redo", b.CanRedo()}};
}

// ---------------------------------------------------------------------------- effects

json McpHub::GetEffects(Entry& e)
{
    BeatsPlugin& b = *e.plugin;
    json out = json::object();
    for (int i = 0; i < ParamCount(); ++i)
    {
        const ParamSpec& p = ParamAt(i);
        const int slot = SlotOf(p.id);
        const int type = slot < 0 ? -1 : int(b.ParamValue(SlotTypeParam(slot)) + 0.5);
        const bool knob = slot >= 0 && p.id != SlotTypeParam(slot);
        std::string name = p.name;
        if (knob)
        {
            // only the knobs the slot's effect has
            const char* k = FxKnobs(FxType(type))[size_t((p.id - kParamSlot0) % 5 - 1)].name;
            if (type == int(FxType::Off) || !k || !*k) continue;
            name = k;
        }
        const double v = b.ParamValue(p.id);
        json j = {{"name", name}, {"value", Round(v, 4)}, {"text", ParamText(p.id, v, type)}};
        if (p.stepped)
        {
            json options = json::array();
            for (int o = int(p.min); o <= int(p.max); ++o) options.push_back(ParamText(p.id, o, type));
            j["options"] = options;
        }
        else
        {
            json scale = json::array();
            for (double t : {0.0, 0.25, 0.5, 0.75, 1.0}) scale.push_back(ParamText(p.id, t, type));
            j["text_at_0_25_50_75_100"] = scale;
        }
        out[p.module][p.key] = std::move(j);
    }
    return out;
}

json McpHub::SetEffects(Entry& e, const json& args)
{
    CheckKeys(args, {"changes"});
    BeatsPlugin& b = *e.plugin;
    const json* changes = Arg(args, "changes");
    if (!changes || !changes->is_object() || changes->empty()) Fail("\"changes\" is an object: {\"fx0_type\": \"Distort\", \"reverb_mix\": 0.2}");
    std::vector<std::pair<const ParamSpec*, double>> types, values;
    for (auto it = changes->begin(); it != changes->end(); ++it)
    {
        const ParamSpec* p = FindParamByKey(it.key());
        if (!p) Fail("there is no effect setting \"" + it.key() + "\"; get_effects lists them");
        double v = -1;
        if (it->is_number())
            v = it->get<double>();
        else if (it->is_string() && p->stepped)
            for (int o = int(p->min); o <= int(p->max); ++o)
                if (Lower(ParamText(p->id, o)) == Lower(it->get<std::string>())) v = o;
        if (!(v >= p->min && v <= p->max))
            Fail(it.key() + (p->stepped ? " takes one of its options (get_effects)" : " is a knob position 0..1; get_effects shows what positions mean"));
        (p->id >= kParamSlot0 && SlotOf(p->id) >= 0 && p->id == SlotTypeParam(SlotOf(p->id)) ? types : values).emplace_back(p, v);
    }
    // an effect starts from its own defaults, as in the window; then the knobs given
    for (const auto& [p, v] : types)
    {
        if (int(b.ParamValue(p->id) + 0.5) == int(v + 0.5)) continue;
        b.ChangeParamFromUi(p->id, v);
        for (int k = 0; k < 4; ++k) b.ChangeParamFromUi(SlotKnobParam(SlotOf(p->id), k), FxKnobs(FxType(int(v + 0.5)))[size_t(k)].def);
    }
    for (const auto& [p, v] : values)
    {
        if (p->id != kParamVolume)
        {
            b.ChangeParamFromUi(p->id, v);
            continue;
        }
        b.BeginGesture(p->id);
        b.SetVolumeFromUi(v, true);
        b.EndGesture(p->id);
    }
    return GetEffects(e);
}

// ---------------------------------------------------------------------------- playing for the user

void McpHub::Play(Entry& e, const json& args, Reply reply)
{
    CheckKeys(args, {"pad", "velocity", "seconds", "sound", "render_id", "stop"});
    BeatsPlugin& b = *e.plugin;
    if (ArgFlag(args, "stop", false))
    {
        b.StopAudition();
        b.StopAll();
        return reply(Ok({{"stopped", true}}));
    }
    if (int(Arg(args, "pad") != nullptr) + int(Arg(args, "sound") != nullptr) + int(Arg(args, "render_id") != nullptr) != 1)
        Fail("give one of \"pad\", \"sound\" and \"render_id\", or stop: true");
    if (!b.SampleRate()) Fail("the host is not running the plugin's audio now");
    if (const json* p = Arg(args, "pad"))
    {
        const int pad = PadArg(*p, "pad");
        const int velocity = ArgInt(args, "velocity", 100, 1, 127);
        const double seconds = ArgNumber(args, "seconds", 1, 0.05, 20);
        if (!b.Sound(b.Kit().pads[size_t(pad)].assetId)) Fail(PadName(pad) + " has no sound loaded");
        b.PadDown(pad, velocity);
        AddOp(e, [](json) {}, int(seconds * 1000), [this, id = e.id, pad](bool timedOut) {
            if (timedOut) ById(id)->plugin->PadUp(pad);
            return timedOut;
        });
        return reply(Ok({{"playing", PadName(pad)}}));
    }
    if (Arg(args, "render_id"))
    {
        const std::string id = RenderArg(args);
        AudioPtr a = LoadRender(id);
        b.StopAudition();
        b.AuditionLocal(a, false);
        // the last ones stay in memory here while a voice may still fade out with them
        m_played.push_back(a);
        if (m_played.size() > 4) m_played.pop_front();
        return reply(Ok({{"playing", id}, {"seconds", Round(a->Seconds(), 2)}}));
    }
    const std::string id = AssetArg(args, "sound");
    auto client = b.Cloud().Client();
    Background(
        e, reply, kCloudTimeoutMs,
        [client, id]() -> json {
            auto r = client->GetAsset(id);
            if (!r) Fail("sample.cloud: " + CloudSession::Describe(r.error()));
            if (r->previewMp3Url.empty()) Fail("this sound has no preview");
            return {{"title", r->title}, {"url", r->previewMp3Url}};
        },
        [id, reply](Entry& e, json found) {
            e.plugin->Audition(id, found["url"].get<std::string>());
            reply(Ok({{"playing", id}, {"title", found["title"]}, {"note", "its preview, not a pad"}}));
        });
}

// ---------------------------------------------------------------------------- renders

void McpHub::RenderPattern(Entry& e, const json& args, Reply reply)
{
    CheckKeys(args, {"tracks", "length", "swing", "replace", "bpm", "repeats", "loop", "solo", "mute", "effects", "tail_max_s", "pad_levels", "spectrogram", "sample_rate"});
    BeatsPlugin& b = *e.plugin;
    Pattern p = KitPattern(b.Kit());
    ChangePattern(p, args, kMaxRenderSteps);
    const auto solo = PadList(args, "solo"), mute = PadList(args, "mute");
    for (auto it = p.steps.begin(); it != p.steps.end();) it = (!solo.empty() && !solo.count(it->first)) || mute.count(it->first) ? p.steps.erase(it) : std::next(it);
    if (p.steps.empty()) Fail("there is nothing to play: the kit's pattern is empty (set_pattern, or \"tracks\" here), or every track is muted");
    const double bpm = ArgNumber(args, "bpm", b.EffectiveBpm(), kMinBpm, kMaxBpm);
    const int repeats = ArgInt(args, "repeats", 1, 1, 32);
    const bool loop = ArgFlag(args, "loop", false);
    const double tail = ArgNumber(args, "tail_max_s", 4, 0, kMaxTail);
    const double once = PatternSeconds(p, bpm);
    if (once * repeats > kMaxRenderSeconds) Fail("that is " + std::to_string(int(once * repeats)) + " s; a render is at most 120 s");

    RenderPlan plan;
    // a seamless loop: the pattern runs first until its tails are in it, and that part is left out
    const int lead = loop ? std::min(64, int(std::ceil(std::max(tail, 0.1) / once))) : 0;
    plan.job.hits = PatternHits(p, bpm, lead + repeats);
    plan.job.skip = lead * once;
    plan.job.seconds = repeats * once;
    plan.job.tailMax = loop ? 0 : tail;
    plan.job.bpm = bpm;
    plan.effects = ArgFlag(args, "effects", true);
    plan.padLevels = ArgFlag(args, "pad_levels", true);
    plan.once = PatternHits(p, bpm, 1);
    plan.onceSeconds = once;
    if (loop && (p.length * repeats) % kStepsPerBeat == 0) plan.loopBeats = p.length * repeats / kStepsPerBeat;
    plan.info = {{"bpm", Round(bpm, 3)}, {"repeats", repeats}, {"loop", loop}, {"pattern", PatternSummary(p)}};
    RunRender(e, args, std::move(plan), reply);
}

void McpHub::RenderNotes(Entry& e, const json& args, Reply reply)
{
    CheckKeys(args, {"notes", "unit", "end", "bpm", "repeats", "loop", "effects", "tail_max_s", "pad_levels", "spectrogram", "sample_rate"});
    BeatsPlugin& b = *e.plugin;
    const double bpm = ArgNumber(args, "bpm", b.EffectiveBpm(), kMinBpm, kMaxBpm);
    static const char* const kUnits[] = {"steps", "beats", "seconds"};
    const json unitName = Arg(args, "unit") ? args["unit"] : json("steps");
    OneOf(unitName, "unit", kUnits);
    const double beat = 60.0 / bpm;
    const double unit = unitName == "steps" ? beat / kStepsPerBeat : unitName == "beats" ? beat : 1.0; // seconds
    const json* notes = Arg(args, "notes");
    if (!notes || !notes->is_array() || notes->empty()) Fail("\"notes\" is a list: [{\"pad\": \"B1\", \"start\": 0, \"length\": 6}]");
    if (notes->size() > kMaxNotes) Fail("at most " + std::to_string(kMaxNotes) + " notes in one render");

    std::vector<PadHit> hits;
    double lastStart = 0, lastEnd = 0;
    std::set<int> toEnd;
    for (size_t i = 0; i < notes->size(); ++i)
    {
        const json& n = (*notes)[i];
        try
        {
            if (!n.is_object()) Fail("a note is an object with pad, start and length");
            CheckKeys(n, {"pad", "start", "length", "velocity"});
            for (const char* key : {"pad", "start", "length"})
                if (!Arg(n, key)) Fail(std::string("give \"") + key + "\"");
            PadHit h;
            h.pad = PadArg(n["pad"], "pad");
            h.start = ArgNumber(n, "start", 0, 0, 1e6) * unit;
            h.length = ArgNumber(n, "length", 0, 0, 1e6) * unit;
            if (h.length <= 0) Fail("\"length\" is more than 0");
            h.velocity = ArgInt(n, "velocity", 100, 1, 127);
            lastStart = std::max(lastStart, h.start);
            lastEnd = std::max(lastEnd, h.start + h.length);
            if (const Pad& p = b.Kit().pads[size_t(h.pad)]; p.HasSound() && p.PlaysToEnd()) toEnd.insert(h.pad);
            hits.push_back(h);
        }
        catch (const std::exception& ex)
        {
            Fail("note " + std::to_string(i + 1) + ": " + ex.what());
        }
    }
    std::stable_sort(hits.begin(), hits.end(), [](const PadHit& x, const PadHit& y) { return x.start < y.start; });

    // to the end of the last note; in steps and beats to the end of its bar
    const double bar = 4 * beat;
    double once = unitName == "seconds" ? lastEnd : std::max(1.0, std::ceil(lastEnd / bar - 1e-9)) * bar;
    if (Arg(args, "end")) once = ArgNumber(args, "end", 0, 0, 1e6) * unit;
    if (once < 0.02) Fail("\"end\" is too early: a render is at least 0.02 s");
    if (lastStart >= once - 1e-9) Fail("a note starts at or after \"end\"");
    const int repeats = ArgInt(args, "repeats", 1, 1, 32);
    const bool loop = ArgFlag(args, "loop", false);
    const double tail = ArgNumber(args, "tail_max_s", 4, 0, kMaxTail);
    if (once * repeats > kMaxRenderSeconds) Fail("that is " + std::to_string(int(std::ceil(once * repeats))) + " s; a render is at most 120 s");
    // a loop: notes held over its end, and the tails, go on over its start
    const double over = std::max(0.0, lastEnd - once);
    const double lead = loop ? std::ceil((std::max(tail, 0.1) + over) / once - 1e-9) : 0;
    if ((lead + repeats) * once > 3 * kMaxRenderSeconds || (lead + repeats) * double(hits.size()) > 200000) Fail("too much for one loop: shorter notes, fewer of them, or a smaller tail_max_s");

    RenderPlan plan;
    for (int t = 0; t < int(lead) + repeats; ++t)
        for (PadHit h : hits)
        {
            h.start += t * once;
            plan.job.hits.push_back(h);
        }
    // hits of a turn never start after the next one: the order in time holds
    plan.job.skip = lead * once;
    plan.job.seconds = repeats * once;
    plan.job.tailMax = loop ? 0 : tail;
    plan.job.bpm = bpm;
    plan.effects = ArgFlag(args, "effects", true);
    plan.padLevels = ArgFlag(args, "pad_levels", true);
    plan.once = hits;
    plan.onceSeconds = once;
    const double beats = once * repeats / beat;
    if (loop && beats > 0.5 && std::fabs(beats - std::round(beats)) < 1e-6) plan.loopBeats = std::round(beats);
    plan.info = {{"bpm", Round(bpm, 3)}, {"repeats", repeats}, {"loop", loop}, {"notes", hits.size()}, {"unit", unitName}, {"end", Round(once / unit, 4)}, {"seconds", Round(once * repeats, 4)}};
    if (!toEnd.empty())
    {
        json pads = json::array();
        for (int p : toEnd) pads.push_back(PadName(p));
        plan.info["length_has_no_effect_on"] = {{"pads", pads}, {"why", "mode oneshot or mono plays to the sound's end; set_pads mode gate or loop to hold notes"}};
    }
    RunRender(e, args, std::move(plan), reply);
}

void McpHub::RenderPad(Entry& e, const json& args, Reply reply)
{
    CheckKeys(args, {"pad", "velocity", "seconds", "bpm", "effects", "tail_max_s", "spectrogram", "sample_rate"});
    if (!Arg(args, "pad")) Fail("give \"pad\"");
    BeatsPlugin& b = *e.plugin;
    const int pad = PadArg(args["pad"], "pad");
    if (!b.Kit().pads[size_t(pad)].HasSound()) Fail(PadName(pad) + " has no sound");
    RenderPlan plan;
    const int velocity = ArgInt(args, "velocity", 100, 1, 127);
    const double seconds = ArgNumber(args, "seconds", 0.5, 0.01, 30);
    plan.job.hits = {{pad, velocity, 0, seconds}};
    plan.job.seconds = seconds;
    plan.job.tailMax = ArgNumber(args, "tail_max_s", kMaxTail, 0, kMaxTail);
    plan.job.bpm = ArgNumber(args, "bpm", b.EffectiveBpm(), kMinBpm, kMaxBpm);
    plan.effects = ArgFlag(args, "effects", true);
    plan.info = {{"bpm", Round(plan.job.bpm, 3)}, {"played", {{"pad", PadName(pad)}, {"velocity", velocity}, {"held_s", seconds}}}};
    RunRender(e, args, std::move(plan), reply);
}

void McpHub::RunRender(Entry& e, const json& args, RenderPlan plan, Reply reply)
{
    BeatsPlugin& b = *e.plugin;
    plan.spectrogram = ArgFlag(args, "spectrogram", true);
    plan.job.rate = ArgInt(args, "sample_rate", b.SampleRate() >= 22050 && b.SampleRate() <= 192000 ? int(std::lround(b.SampleRate())) : kRate, 22050, 192000);
    // the kit as it is now, whatever changes while its sounds load
    plan.job.kit = b.Kit();
    plan.job.fx = b.CurrentFx();
    if (!plan.effects) MakeDry(plan.job);
    std::set<int> pads;
    for (const auto& h : plan.job.hits) pads.insert(h.pad);
    std::vector<std::string> ids;
    for (int p : pads)
        if (const Pad& pad = plan.job.kit.pads[size_t(p)]; pad.HasSound()) ids.push_back(pad.assetId);
    const std::string id = "r" + std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count() % 100000000000LL) +
                           std::to_string(++m_renderCount % 10);
    WhenLoaded(e, ids, reply, kLoadTimeoutMs, [this, plan = std::move(plan), pads, id, reply](Entry& e) mutable {
        BeatsPlugin& b = *e.plugin;
        json silent = json::array();
        for (int p : pads)
        {
            Pad& pad = plan.job.kit.pads[size_t(p)];
            // in the kit's key; whether Live stretches it stays out of a render
            if (const SoundInfo* s = b.Info(pad.assetId); AutoKeyWorks(plan.job.kit, p, s))
            {
                KitData still = plan.job.kit;
                still.live = false;
                pad = PadAsPlayed(still, p, s);
            }
            if (AudioPtr a = pad.HasSound() ? b.Sound(pad.assetId) : nullptr)
            {
                plan.job.sounds[pad.assetId] = a;
                if (const SoundInfo* s = b.Info(pad.assetId); s && s->bpm > 0) plan.job.soundBpm[pad.assetId] = s->bpm;
            }
            else
                silent.push_back({{"pad", PadName(p)}, {"why", pad.HasSound() ? SoundState(b, pad.assetId) : json("no sound on it")}});
        }
        if (plan.job.sounds.empty()) Fail("none of the pads played has a sound: " + silent.dump());
        if (!silent.empty()) plan.info["silent_pads"] = silent;
        plan.info["instance"] = e.id;
        Background(
            e, reply, kRenderTimeoutMs,
            [plan = std::move(plan), id, cancel = m_cancel]() -> json {
                const OfflineResult r = RenderOffline(plan.job, cancel.get());
                if (r.audio.Frames() == 0) Fail("the render was stopped");
                const auto& l = r.audio.channels[0];
                const auto& rr = r.audio.channels[1];
                const auto files = RenderFiles();
                std::error_code ec;
                for (size_t i = kKeepRenders - 1; i < files.size(); ++i) fs::remove(files[i].second, ec);
                const std::string wav = sc::PathToUtf8(RenderPath(id));
                FileFormat format;
                format.bits = 32;
                LoopInfo loop;
                if (plan.loopBeats > 0) loop.bpm = plan.job.bpm, loop.beats = int(plan.loopBeats);
                if (!WriteAudioFile(wav, r.audio, format, loop)) Fail("could not write " + wav);

                json info = {{"render_id", id}, {"wav", wav}, {"uri", RenderUri(id)}, {"sample_rate", plan.job.rate}, {"frames", l.size()}};
                info.update(plan.info);
                if (!plan.effects) info["effects"] = "off";
                if (r.tailCut) info["tail_cut_with_fade"] = true;
                if (plan.padLevels)
                {
                    // each pad alone, before the effects: the balance of the mix in numbers
                    json levels = json::array();
                    std::map<int, std::vector<PadHit>> byPad;
                    for (const auto& h : plan.once) byPad[h.pad].push_back(h);
                    for (const auto& [pad, hits] : byPad)
                    {
                        OfflineJob solo = plan.job;
                        MakeDry(solo);
                        solo.hits = hits;
                        solo.skip = 0;
                        solo.seconds = plan.onceSeconds;
                        solo.tailMax = 0;
                        const OfflineResult one = RenderOffline(solo, cancel.get());
                        double peak = 0, sum = 0;
                        for (const auto& c : one.audio.channels)
                            for (float v : c) peak = std::max(peak, double(std::fabs(v))), sum += double(v) * v;
                        const double rms = std::sqrt(sum / std::max<double>(1, 2.0 * double(one.audio.Frames())));
                        levels.push_back({{"pad", PadName(pad)}, {"hits", hits.size()}, {"peak_dbfs", Round(Db(peak), 1)}, {"rms_dbfs", Round(Db(rms), 1)}});
                    }
                    info["pad_levels_before_effects"] = levels;
                }
                info["analysis"] = mcp::AnalyzeSound(l, rr, plan.job.rate, {});
                json content = json::array({mcp::TextContent(info.dump(-1, ' ', false, json::error_handler_t::replace))});
                if (plan.spectrogram && !info["analysis"].value("silent", false))
                {
                    content.push_back(mcp::TextContent("Spectrogram: time to the right, log frequency up (20 Hz at the bottom, 20 kHz at the top; faint lines at C1..C9), "
                                                       "level as color from black (90 dB down) through purple and orange to white; faint vertical lines every 0.5 s."));
                    content.push_back(mcp::ImageContent(mcp::SpectrogramPng(l, rr, plan.job.rate)));
                }
                return {{"content", content}, {"isError", false}};
            },
            [reply](Entry&, json result) { reply(std::move(result)); });
    });
}

json McpHub::ReadRender(const json& args)
{
    CheckKeys(args, {"render_id", "start_s", "end_s", "mono"});
    const std::string id = RenderArg(args);
    const AudioPtr a = LoadRender(id);
    const double total = a->Seconds();
    const double from = std::min(ArgNumber(args, "start_s", 0, 0, 1e6), total), to = std::clamp(ArgNumber(args, "end_s", total, 0, 1e6), from, total);
    const bool mono = ArgFlag(args, "mono", false);
    AudioBuffer out;
    out.sampleRate = a->sampleRate;
    const size_t f = size_t(from * a->sampleRate), t = std::min(a->Frames(), size_t(std::llround(to * a->sampleRate)));
    for (int c = 0; c < (mono ? 1 : 2); ++c) out.channels.emplace_back(a->channels[size_t(c)].begin() + long(f), a->channels[size_t(c)].begin() + long(std::max(f, t)));
    if (mono)
        for (size_t i = 0; i < out.channels[0].size(); ++i) out.channels[0][i] = 0.5f * (out.channels[0][i] + a->channels[1][f + i]);
    if (out.Frames() == 0) Fail("there is nothing between start_s and end_s");
    if (out.Frames() * out.channels.size() * 2 > (20u << 20)) Fail("over 20 MB: give start_s and end_s, or mono: true");
    // 16-bit, through a file of its own beside the renders
    const fs::path file = RendersFolder() / (id + ".read");
    FileFormat format;
    format.bits = 16;
    if (!WriteAudioFile(sc::PathToUtf8(file), out, format)) Fail("could not write into the renders folder");
    std::vector<uint8_t> data;
    {
        std::ifstream in(file, std::ios::binary);
        data.assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    }
    std::error_code ec;
    fs::remove(file, ec);
    const json meta = {{"render_id", id}, {"start_s", Round(from, 3)}, {"end_s", Round(to, 3)}, {"sample_rate", int(out.sampleRate)}, {"channels", out.channels.size()}, {"format", "16-bit WAV"}, {"bytes", data.size()}};
    return {{"content", json::array({mcp::TextContent(meta.dump()), {{"type", "resource"}, {"resource", {{"uri", RenderUri(id)}, {"mimeType", "audio/wav"}, {"blob", mcp::Base64Of(data)}}}}})},
            {"isError", false}};
}

void McpHub::Listen(Entry& e, const json& args, Reply reply)
{
    CheckKeys(args, {"render_id", "similar", "sample_type", "instrument", "pack"});
    const std::string id = RenderArg(args);
    const AudioPtr a = LoadRender(id);
    listen::Request request;
    request.similar = ArgInt(args, "similar", 10, 0, listen::kMaxSimilar);
    request.filters.emplace_back("kind", "sample");
    for (const char* key : {"sample_type", "instrument", "pack"})
        if (const std::string v = ArgList(args, key); !v.empty()) request.filters.emplace_back(key, v);
    const listen::Prepared audio = listen::PrepareAudio(a->channels[0], a->channels[1], int(a->sampleRate));
    auto client = e.plugin->Cloud().Client();
    if (!client->IsSignedIn()) Fail("listen needs the user signed in to sample.cloud: ask them to sign in in Beats' window (top right)");
    Background(e, reply, 100000, [client, request, audio, id]() -> json {
        const auto transport = sc::MakeDefaultTransport();
        auto token = [&](bool refresh) {
            auto t = client->AccessToken(refresh);
            if (!t) Fail("the user is not signed in to sample.cloud: ask them to sign in in Beats' window (top right)");
            return *t;
        };
        auto sleep = [](int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); };
        json out = listen::Summarize(listen::Analyze(*transport, listen::Url(client->ApiBase(), request), audio.wav, token, sleep));
        out["render_id"] = id;
        if (audio.cut) out["sent"] = "only the first 30 s: the model hears no more";
        return out;
    });
}

// ---------------------------------------------------------------------------- what clients see

const char* McpHub::Instructions()
{
    return "SampleCloud Beats is a drum machine and sampler plugin (or app) with 64 pads: banks A to D of 16, named A1..D16. A pad plays a "
           "sound from sample.cloud's catalog or a file from the user's computer. These tools find sounds, build and save kits, write the kit's "
           "step pattern and render it to audio, so you can check your work without hearing it.\n"
           "A good loop: get_status -> get_kit -> search_sounds for each role (kick, snare, hats, bass, a loop) -> set_pads -> set_pattern -> "
           "render_pattern -> read pad_levels_before_effects, the analysis and the spectrogram, and fix levels, clashes and clipping -> render "
           "again -> play the render to the user. Bank A usually holds the drums: A1 kick, A2 snare or rim, A4 clap, closed and open hats in one "
           "choke group.\n"
           "Loops: a loop's own bpm is known (search_sounds shows it). It plays at its own speed unless the pad's sync is set: stretch or slice "
           "keep the pitch, slice suits drums, pitch works like a record. In a pattern put a loop on a pad in mode mono with one step at the "
           "start: a pattern holds every note for 0.9 of a step, so gate and loop pads stop then. For held notes (bass, chords, pads, melodies) "
           "use render_notes, where each note has its own start and length. goes_with finds loops that fit another loop's tempo and key.\n"
           "Beats itself has no sequencer: the pattern is saved in the kit, plays on https://sample.cloud/pads, and render_pattern turns it into "
           "a WAV (loop: true gives a seamless one) that the user can drag into the DAW from the path given.\n"
           "Every change to pads or the pattern is an undo step the user sees at once. Save only when the user wants it; visibility public "
           "publishes the kit for everyone, so ask first. Signing in and accepting terms are the user's to do in Beats' window. Credit CC BY "
           "sounds (attribution) when the user publishes, or search with no_attribution.";
}

json McpHub::Tools()
{
    auto tool = [](const char* name, const char* title, const char* description, const char* properties, json required, bool readOnly, bool destructive = false) {
        json props = json::parse(properties);
        if (std::string(name) != "get_status" && std::string(name) != "read_render")
            props["instance"] = json::parse(R"J({"type": "integer", "description": "Beats instance number from get_status; leave out for the default one"})J");
        json schema = {{"type", "object"}, {"properties", props}, {"additionalProperties", false}};
        if (!required.empty()) schema["required"] = required;
        json annotations = {{"title", title}, {"readOnlyHint", readOnly}, {"openWorldHint", false}};
        if (!readOnly) annotations["destructiveHint"] = destructive;
        return json{{"name", name}, {"title", title}, {"description", description}, {"inputSchema", schema}, {"annotations", annotations}};
    };
    const json none = json::array();
    json tools = json::array();
    tools.push_back(tool("get_status", "Beats status",
                         "The open Beats instances: the kit each has open and whether it has unsaved changes, the tempo, sounds still loading, the "
                         "sample.cloud account. Call this first.",
                         "{}", none, true));
    tools.push_back(tool("get_kit", "The open kit",
                         "The pads with their sounds and the settings that differ from the defaults (gain_db 0, pan 0, tune 0, attack 0, decay 0.3, "
                         "sustain 1, release 0.05, mode oneshot, choke 0, velocity 1, start 0, end 1, sync off, filters open, sends 0), and the "
                         "pattern as text. raw: the kit in sample.cloud's own JSON, which open_kit takes back.",
                         R"J({"banks": {"type": "string", "description": "only these banks: A, AB, ..."},
                              "include_empty": {"type": "boolean", "description": "pads without a sound too"},
                              "raw": {"type": "boolean"}})J",
                         none, true));
    tools.push_back(tool("list_kits", "Kits", "The user's kits on sample.cloud (mine), everyone's public ones (public), or kit files on this computer (files).",
                         R"J({"scope": {"type": "string", "enum": ["mine", "public", "files"], "description": "default mine"},
                              "query": {"type": "string", "description": "text in the title or description, looked for in this page of the list"},
                              "limit": {"type": "integer", "minimum": 1, "maximum": 100},
                              "offset": {"type": "integer", "minimum": 0, "description": "next_offset of the page before"}})J",
                         none, true));
    tools.push_back(tool("open_kit", "Open a kit",
                         "Opens a kit in place of the current one, from sample.cloud (id), a .json file on this computer (path) or JSON given here "
                         "(kit). Waits for its sounds. Refused while the open kit has unsaved changes, unless discard_changes.",
                         R"J({"id": {"type": "string", "description": "kit_..."}, "path": {"type": "string"},
                              "kit": {"type": "object", "description": "as get_kit raw gives it, or as GET /v1/kits/{id} of the sample.cloud API"},
                              "discard_changes": {"type": "boolean"}})J",
                         none, false, true));
    tools.push_back(tool("new_kit", "New kit", "Starts an empty kit in place of the current one (refused with unsaved changes, unless discard_changes).",
                         R"J({"title": {"type": "string"}, "bpm": {"type": "number", "minimum": 20, "maximum": 300}, "discard_changes": {"type": "boolean"}})J", none,
                         false, true));
    tools.push_back(tool("edit_kit", "Kit settings",
                         "The kit's title, tempo, master volume, and the visibility the next save gives it (public: everyone sees it).",
                         R"J({"title": {"type": "string"}, "visibility": {"type": "string", "enum": ["private", "unlisted", "public"]},
                              "bpm": {"type": "number", "minimum": 20, "maximum": 300},
                              "follow_host": {"type": "boolean", "description": "loops follow the DAW's tempo instead of the kit's"},
                              "volume": {"type": "number", "minimum": 0, "maximum": 1},
                              "live": {"type": "boolean", "description": "the user plays loops as clips: a press starts one on the grid, it repeats until pressed again. Renders are not affected"},
                              "live_start": {"type": "string", "enum": ["1/8", "1/4", "1/2", "1", "2", "4", "8"], "description": "live: loops start and stop on every 1/8, 1/4, 1/2 note, or 1, 2, 4, 8 bars"},
                              "key": {"type": "string", "description": "the kit's key, like Em or F#; empty: none. Pads with auto_key are tuned to it"}})J",
                         none, false));
    tools.push_back(tool("save_kit", "Save the kit",
                         "Saves on sample.cloud: over the user's own kit when it is one (it keeps its visibility: a public one changes for everyone), else, or "
                         "with as_new, as a new kit; a copy made with as_new is private unless visibility is given. Signed out, or with "
                         "to_file, as a file on this computer. Pads with the user's own files are empty on sample.cloud unless upload_files; that "
                         "needs rights: the user said they made the sounds or may share them.",
                         R"J({"as_new": {"type": "boolean"}, "visibility": {"type": "string", "enum": ["private", "unlisted", "public"], "description": "public only when the user asked to publish"}, "to_file": {"type": "boolean"}, "upload_files": {"type": "boolean"}, "rights": {"type": "boolean"}})J", none,
                         false));
    tools.push_back(tool("delete_kit", "Delete a kit",
                         "Deletes one of the user's kits on sample.cloud (id) or a kit file on this computer (path). There is no way back: only when the user "
                         "asked for this kit to go.",
                         R"J({"id": {"type": "string", "description": "kit_..."}, "path": {"type": "string", "description": "from list_kits with scope files"},
                              "discard_changes": {"type": "boolean", "description": "it is the open kit and has unsaved changes"}})J",
                         none, false, true));
    tools.push_back(tool("search_sounds", "Search sample.cloud's sounds",
                         "The search of the sample.cloud API (GET /v1/assets) over sounds a pad can play. Lists take one term, a comma-separated text or a "
                         "list; list_search_terms gives the terms. mode semantic finds sounds by a description (\"dusty lo-fi snare with vinyl "
                         "crackle\"); similar_to finds ones that sound like a given one; goes_with finds loops that fit a given loop. facets: how many "
                         "results each filter value has.",
                         R"J({"q": {"type": "string", "description": "words in the title, tags, instruments, pack; with mode semantic a description"},
                              "mode": {"type": "string", "enum": ["text", "semantic"]},
                              "sample_type": {"type": ["string", "array"], "items": {"type": "string"}, "description": "one_shot, loop (repeats without a seam), phrase; any of them"},
                              "instrument": {"type": ["string", "array"], "items": {"type": "string"}, "description": "drums/kick, or a whole category: drums, bass; any of them"},
                              "genre": {"type": ["string", "array"], "items": {"type": "string"}, "description": "any of them"},
                              "mood": {"type": ["string", "array"], "items": {"type": "string"}, "description": "any of them"},
                              "attribute": {"type": ["string", "array"], "items": {"type": "string"}, "description": "character:bright, source:synth; of one facet any, of different facets all"},
                              "tag": {"type": ["string", "array"], "items": {"type": "string"}, "description": "all of them"},
                              "exclude_instrument": {"type": ["string", "array"], "items": {"type": "string"}},
                              "exclude_genre": {"type": ["string", "array"], "items": {"type": "string"}},
                              "exclude_mood": {"type": ["string", "array"], "items": {"type": "string"}},
                              "exclude_attribute": {"type": ["string", "array"], "items": {"type": "string"}},
                              "exclude_tag": {"type": ["string", "array"], "items": {"type": "string"}},
                              "bpm_min": {"type": "number"}, "bpm_max": {"type": "number"},
                              "key": {"type": "string", "description": "Am, F#, Eb"},
                              "pack": {"type": "string", "description": "a pack's id or slug"},
                              "similar_to": {"type": "string", "description": "a sound's id"},
                              "goes_with": {"type": "string", "description": "a loop's id"},
                              "no_attribution": {"type": "boolean", "description": "only sounds that need no credit"},
                              "all_takes": {"type": "boolean", "description": "every take and velocity of multisampled instruments; default one each"},
                              "sort": {"type": "string", "enum": ["relevance", "newest", "title", "bpm", "pack_order", "popular", "trending", "liked", "random"]},
                              "seed": {"type": "string", "description": "with sort random: the same seed, the same order"},
                              "facets": {"type": "boolean"},
                              "limit": {"type": "integer", "minimum": 1, "maximum": 100, "description": "default 20"},
                              "cursor": {"type": "string", "description": "next_cursor of the page before"}})J",
                         none, true));
    tools.push_back(tool("list_search_terms", "Search terms",
                         "The terms search_sounds takes. Without arguments the facets (instrument, genre, mood, character, source, ...) and which argument each goes "
                         "into; with facet its terms; with query the terms that hold it.",
                         R"J({"facet": {"type": "string"}, "query": {"type": "string"}})J", none, true));
    tools.push_back(tool("get_sound", "A sound in detail", "Everything sample.cloud says about a sound: tags, tempo, key, chords of a loop, loudness, features, license.",
                         R"J({"id": {"type": "string", "description": "ast_..."}})J", json::array({"id"}), true));
    tools.push_back(tool("set_pads", "Set pads",
                         "Puts sounds on pads and changes their settings, as one undo step; waits until the sounds are loaded. All changes are checked first: "
                         "with an error nothing changes. Only the settings given change; a new sound plays whole (start 0, end 1).",
                         R"J({"pads": {"type": "array", "minItems": 1, "maxItems": 64, "items": {"type": "object", "additionalProperties": false, "required": ["pad"], "properties": {
                              "pad": {"type": "string", "description": "A1..D16"},
                              "sound": {"type": "string", "description": "a sound's id from search_sounds"},
                              "file": {"type": "string", "description": "or an audio file on this computer, full path"},
                              "clear": {"type": "boolean", "description": "takes the sound off"},
                              "note": {"type": ["integer", "string"], "description": "the MIDI note that plays it, 36 or C2; A1 is 36, A2 37, ... B1 52"},
                              "gain_db": {"type": "number", "minimum": -60, "maximum": 12},
                              "pan": {"type": "number", "minimum": -1, "maximum": 1},
                              "tune": {"type": "number", "minimum": -48, "maximum": 48, "description": "semitones; changes the speed too, except of a loop with sync slice or stretch, which keeps its length"},
                              "attack": {"type": "number", "minimum": 0, "maximum": 10, "description": "seconds, as decay and release"},
                              "decay": {"type": "number", "minimum": 0, "maximum": 10},
                              "sustain": {"type": "number", "minimum": 0, "maximum": 1},
                              "release": {"type": "number", "minimum": 0, "maximum": 10},
                              "mode": {"type": "string", "enum": ["oneshot", "mono", "gate", "loop"], "description": "oneshot: to the end, hits overlap; mono: to the end, a new hit cuts the last; gate: while held; loop: repeats while held"},
                              "stop": {"type": "string", "enum": ["none", "all", "group"], "description": "a pad without a sound that stops everything, or the pads of its choke group"},
                              "auto_key": {"type": "boolean", "description": "tunes the pad to the kit's key instead of by tune, when the sound's key is known; a loop that follows the tempo keeps its length"},
                              "latch": {"type": "boolean", "description": "mode loop: a hit starts it and the next one stops it, without holding"},
                              "choke": {"type": "integer", "minimum": 0, "maximum": 16, "description": "pads of one group cut each other off (open and closed hat); 0 none"},
                              "velocity": {"type": "number", "minimum": 0, "maximum": 1, "description": "how much the level follows the velocity of a hit; not a hit's velocity"},
                              "start": {"type": "number", "minimum": 0, "maximum": 1, "description": "the part played, as fractions of the sound"},
                              "end": {"type": "number", "minimum": 0, "maximum": 1},
                              "sync": {"type": "string", "enum": ["off", "pitch", "slice", "stretch"], "description": "how a loop with a known bpm follows the tempo"},
                              "live_start": {"type": "string", "enum": ["auto", "off", "1/8", "1/4", "1/2", "1", "2", "4", "8"], "description": "in a live kit: the pad's own step; auto: a loop takes the kit's, other sounds play at once; off: at once. Loops of one choke group take over from each other"},
                              "hp_hz": {"type": "number", "minimum": 20, "maximum": 20000, "description": "low cut; 20 is off"},
                              "hp_q": {"type": "number", "minimum": 0.5, "maximum": 10, "description": "its resonance; 0.707 is flat"},
                              "lp_hz": {"type": "number", "minimum": 20, "maximum": 20000, "description": "high cut; 20000 is off"},
                              "lp_q": {"type": "number", "minimum": 0.5, "maximum": 10},
                              "delay_send": {"type": "number", "minimum": 0, "maximum": 1},
                              "reverb_send": {"type": "number", "minimum": 0, "maximum": 1}}}}})J",
                         json::array({"pads"}), false));
    tools.push_back(tool("move_pad", "Move or copy a pad", "Moves a pad's sound and settings to another pad (two pads with sounds trade), or copies them. Notes stay with the pads.",
                         R"J({"from": {"type": "string"}, "to": {"type": "string"}, "copy": {"type": "boolean"}})J", json::array({"from", "to"}), false));
    // shared by set_pattern and render_pattern
    const std::string steps =
        R"J("tracks": {"type": "object", "description": "pad to steps, each step a 16th: {\"A1\": \"x...|x...|x...|x...\", \"A3\": \"..o.x...\"}. x a hit (velocity 100), X an accent (127), o a soft one (60), 1-9 a velocity of 10-90 %, . a rest; | and spaces are only for reading. Or a list of velocities 0..127. A shorter track ends with rests; \"\" clears one", "additionalProperties": {"type": ["string", "array", "null"], "items": {"type": "integer", "minimum": 0, "maximum": 127}}},
            "replace": {"type": "boolean", "description": "true: only the tracks given; default: they go over the kit's pattern, other tracks stay"},
            "swing": {"type": "number", "minimum": 50, "maximum": 75, "description": "50 straight, 66 close to triplets"},)J";
    tools.push_back(tool("set_pattern", "Write the pattern",
                         "Changes the kit's step pattern, as one undo step. It is saved with the kit and plays on sample.cloud/pads.",
                         ("{" + steps + R"J("length": {"type": "integer", "enum": [8, 12, 16, 24, 32, 48, 64], "description": "steps; 16 is a bar of 4/4"}})J").c_str(), none, false));
    tools.push_back(tool("get_effects", "Effects",
                         "The effect of each bank (fx0..fx3 for A..D) and the master (fx4), the delay, reverb and compressor, and the master volume, by key: "
                         "value, what it means, and options or what knob positions mean.",
                         "{}", none, true));
    tools.push_back(tool("set_effects", "Set effects",
                         "Changes effect settings by the keys of get_effects. They are host parameters: saved with the project, not with the kit, and not in undo.",
                         R"J({"changes": {"type": "object", "description": "{\"fx0_type\": \"Distort\", \"fx0_k1\": 0.3, \"delay_time\": \"1/8\", \"reverb_mix\": 0.2}: a position 0..1, or an option's text", "additionalProperties": {"type": ["number", "string"]}}})J",
                         json::array({"changes"}), false));
    tools.push_back(tool("undo", "Undo or redo", "Takes back the last changes to pads, pattern, tempo or volume, the user's own too, or does them again.",
                         R"J({"redo": {"type": "boolean"}, "steps": {"type": "integer", "minimum": 1, "maximum": 100}})J", none, false));
    tools.push_back(tool("render_pattern", "Render the pattern",
                         "Plays the kit's pattern, or one given here without changing the kit, through the pads and effects offline and returns a "
                         "render_id, the WAV's path, each pad's level alone, an analysis (levels, clipping, stereo, energy per band, envelope) and a "
                         "spectrogram. Nothing sounds; play does that.",
                         ("{" + steps + R"J("length": {"type": "integer", "minimum": 1, "maximum": 256, "description": "steps; longer than a kit's pattern may be, for several bars"},
                              "bpm": {"type": "number", "minimum": 20, "maximum": 300, "description": "default: the tempo Beats plays at"},
                              "repeats": {"type": "integer", "minimum": 1, "maximum": 32},
                              "loop": {"type": "boolean", "description": "a seamless loop: exactly the pattern's length, with the tails of the end over the start"},
                              "solo": {"type": "array", "items": {"type": "string"}, "description": "only these pads"},
                              "mute": {"type": "array", "items": {"type": "string"}, "description": "without these pads"},
                              "effects": {"type": "boolean", "description": "default true; false: without effects and sends"},
                              "tail_max_s": {"type": "number", "minimum": 0, "maximum": 10, "description": "how long the sounds may ring on after the end, default 4"},
                              "pad_levels": {"type": "boolean", "description": "default true"},
                              "spectrogram": {"type": "boolean", "description": "default true"},
                              "sample_rate": {"type": "integer", "minimum": 22050, "maximum": 192000}})J")
                             .c_str(),
                         none, true));
    tools.push_back(tool("render_notes", "Render notes",
                         "Plays a list of notes, each with its own start and length, through the pads and effects offline: held basses, chords and melodies, or "
                         "hits off the grid, which a step pattern cannot say. Answers like render_pattern and does not change the kit. The length counts for pads "
                         "in mode gate or loop (loop also holds a note longer than its sound); oneshot and mono pads play to their end. A pad plays at the one "
                         "pitch its tune gives, so a melody takes a pad per pitch.",
                         R"J({"notes": {"type": "array", "minItems": 1, "maxItems": 4096, "description": "[{\"pad\": \"B1\", \"start\": 0, \"length\": 6}, {\"pad\": \"B2\", \"start\": 6.5, \"length\": 9.5, \"velocity\": 80}]; fractions are fine, notes may overlap, also on one pad",
                                  "items": {"type": "object", "additionalProperties": false, "required": ["pad", "start", "length"], "properties": {
                                      "pad": {"type": "string"}, "start": {"type": "number", "minimum": 0}, "length": {"type": "number", "exclusiveMinimum": 0},
                                      "velocity": {"type": "integer", "minimum": 1, "maximum": 127, "description": "default 100"}}}},
                              "unit": {"type": "string", "enum": ["steps", "beats", "seconds"], "description": "of start, length and end; default steps, 16ths as in a pattern (a bar of 4/4 is 16)"},
                              "end": {"type": "number", "exclusiveMinimum": 0, "description": "where the piece ends or loops; default: the end of the last note's bar, with seconds the end of the last note"},
                              "bpm": {"type": "number", "minimum": 20, "maximum": 300, "description": "default: the tempo Beats plays at"},
                              "repeats": {"type": "integer", "minimum": 1, "maximum": 32},
                              "loop": {"type": "boolean", "description": "a seamless loop: exactly up to end, with notes held over it and the tails over the start"},
                              "effects": {"type": "boolean", "description": "default true; false: without effects and sends"},
                              "tail_max_s": {"type": "number", "minimum": 0, "maximum": 10, "description": "how long the sounds may ring on after the end, default 4"},
                              "pad_levels": {"type": "boolean", "description": "default true"},
                              "spectrogram": {"type": "boolean", "description": "default true"},
                              "sample_rate": {"type": "integer", "minimum": 22050, "maximum": 192000}})J",
                         json::array({"notes"}), true));
    tools.push_back(tool("render_pad", "Render one pad", "One hit of a pad, rendered and analyzed like render_pattern: what its sound and settings do.",
                         R"J({"pad": {"type": "string"}, "velocity": {"type": "integer", "minimum": 1, "maximum": 127},
                              "seconds": {"type": "number", "minimum": 0.01, "maximum": 30, "description": "how long it is held, default 0.5 (gate and loop pads stop then)"},
                              "bpm": {"type": "number", "minimum": 20, "maximum": 300}, "effects": {"type": "boolean"},
                              "tail_max_s": {"type": "number", "minimum": 0, "maximum": 10}, "spectrogram": {"type": "boolean"},
                              "sample_rate": {"type": "integer", "minimum": 22050, "maximum": 192000}})J",
                         json::array({"pad"}), true));
    tools.push_back(tool("read_render", "Read a render's audio", "A render as an embedded 16-bit WAV, for clients that can hear audio or compute with it.",
                         R"J({"render_id": {"type": "string"}, "start_s": {"type": "number", "minimum": 0}, "end_s": {"type": "number", "minimum": 0}, "mono": {"type": "boolean"}})J",
                         json::array({"render_id"}), true));
    tools.push_back(tool("listen", "What a render sounds like",
                         "Sends a render (its first 30 s) to sample.cloud's sound model, which keeps nothing: the instruments, genres, moods and character its nearest "
                         "catalog sounds have (hints, not a verdict) and the most similar sounds. Needs the user signed in.",
                         R"J({"render_id": {"type": "string"}, "similar": {"type": "integer", "minimum": 0, "maximum": 50, "description": "how many similar sounds, default 10"},
                              "sample_type": {"type": "string"}, "instrument": {"type": "string"}, "pack": {"type": "string"}})J",
                         json::array({"render_id"}), true));
    tools.push_back(tool("play", "Play to the user",
                         "Plays through the plugin so the user hears it: a render, a pad, or the preview of a sound from the search. stop ends everything that sounds.",
                         R"J({"render_id": {"type": "string"}, "pad": {"type": "string"}, "velocity": {"type": "integer", "minimum": 1, "maximum": 127},
                              "seconds": {"type": "number", "minimum": 0.05, "maximum": 20, "description": "how long the pad is held, default 1"},
                              "sound": {"type": "string", "description": "a sound's id"}, "stop": {"type": "boolean"}})J",
                         none, false));
    return tools;
}

} // namespace scbeats
