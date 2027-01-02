// The MCP server and its tools over HTTP, as an assistant calls them: pads with files from this
// computer, the pattern, renders, kits as JSON, undo, and what is refused. sample.cloud is not
// reached. ctest gives the port and the token in the environment, and the output folder.

#include "beats_plugin.h"
#include "mcp/sound_analysis.h"
#include "offline_render.h"

#include <httplib.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <thread>

using namespace scbeats;
using nlohmann::json;
namespace fs = std::filesystem;

namespace
{
int g_failed = 0;

void Check(bool ok, const std::string& what)
{
    std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what.c_str());
    if (!ok) ++g_failed;
}

std::atomic<bool> g_callback{false};
const void* GetExtension(const clap_host*, const char*) { return nullptr; }
void Request(const clap_host*) {}
void RequestCallback(const clap_host*) { g_callback = true; }

/// A decaying tone: a hit.
AudioBuffer Tone(double hz, double seconds, double level, double decay)
{
    AudioBuffer a;
    a.sampleRate = 48000;
    a.channels.resize(1);
    for (int i = 0; i < int(seconds * 48000); ++i)
        a.channels[0].push_back(float(level * std::sin(6.283185307 * hz * i / 48000) * std::exp(-decay * i / 48000)));
    return a;
}

struct Tester
{
    const clap_plugin* plugin = nullptr;
    int port = 0;
    std::string token;
    int calls = 0;

    /// Sends a request on a thread and plays the host's main thread meanwhile: on_main_thread only
    /// when the plugin asked for it.
    httplib::Result Post(const json& body, httplib::Headers headers)
    {
        std::atomic<bool> done{false};
        httplib::Result result;
        std::thread t([&] {
            httplib::Client c("127.0.0.1", port);
            c.set_read_timeout(60);
            result = c.Post("/mcp", headers, body.dump(), "application/json");
            done = true;
        });
        while (!done)
        {
            if (g_callback.exchange(false)) plugin->on_main_thread(plugin);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        t.join();
        return result;
    }
    json Rpc(const std::string& method, const json& params)
    {
        auto r = Post({{"jsonrpc", "2.0"}, {"id", ++calls}, {"method", method}, {"params", params}},
                      {{"Authorization", "Bearer " + token}, {"Accept", "application/json, text/event-stream"}});
        return r && r->status == 200 ? json::parse(r->body, nullptr, false) : json::object();
    }
    json Raw(const std::string& tool, const json& args)
    {
        json r = Rpc("tools/call", {{"name", tool}, {"arguments", args}});
        return r.contains("result") ? r["result"] : json{{"isError", true}, {"content", json::array({{{"text", r.dump()}}})}};
    }
    /// The first text as JSON; a failure is printed and is an empty object.
    json Call(const std::string& tool, const json& args)
    {
        const json r = Raw(tool, args);
        if (r.value("isError", false))
        {
            Check(false, tool + " answered: " + r["content"][0]["text"].get<std::string>());
            return json::object();
        }
        return json::parse(r["content"][0]["text"].get<std::string>(), nullptr, false);
    }
    void Refused(const std::string& tool, const json& args, const std::string& says)
    {
        const json r = Raw(tool, args);
        const std::string text = r["content"][0].value("text", "");
        Check(r.value("isError", false) && text.find(says) != std::string::npos, tool + " refuses: " + says + (text.find(says) == std::string::npos ? " (said: " + text + ")" : ""));
    }
};

/// Where the sound starts after each silence, in seconds.
std::vector<double> Starts(const std::vector<float>& x, double rate)
{
    std::vector<double> out;
    size_t quiet = size_t(rate);
    for (size_t i = 0; i < x.size(); ++i)
    {
        if (std::fabs(x[i]) > 0.02f)
        {
            if (quiet > size_t(rate * 0.02)) out.push_back(double(i) / rate);
            quiet = 0;
        }
        else
            ++quiet;
    }
    return out;
}

void TestPatternText()
{
    std::vector<int> v;
    std::string error;
    Check(StepsFromText("x..o|X..5", v, error) && v == std::vector<int>({100, 0, 0, 60, 127, 0, 0, 64}), "steps from text");
    bool exact = false;
    Check(StepsToText(v, 8, &exact) == "x..o|X..5" && exact, "and back");
    StepsToText({33}, 4, &exact);
    Check(!exact, "a velocity the text cannot say is told");
    Check(!StepsFromText("x?", v, error), "other characters are refused");
    Check(PadFromName("A1") == 0 && PadFromName("d16") == 63 && PadFromName("E1") == -1 && PadFromName("A17") == -1 && PadFromName("A") == -1 && PadName(17) == "B2", "pad names");
    const json seq = {{"length", 32}, {"swing", 62}, {"steps", {{"0:0", {100, 0, 0, 0}}, {"3:15", {0, 90}}, {"9:1", {1}}, {"0:x", {1}}, {"0:2", {0, 0}}}}, {"later", 1}};
    const Pattern p = PatternFromJson(seq);
    Check(p.length == 32 && p.swing == 62 && p.steps.size() == 2 && p.steps.at(0) == std::vector<int>({100}) && p.steps.at(63) == std::vector<int>({0, 90}), "the site's pattern");
    const json back = PatternToJson(p, seq);
    Check(back["later"] == 1 && back["steps"].size() == 2 && back["steps"]["3:15"] == json({0, 90}) && back["length"] == 32, "and back, with fields unknown here kept");
    Pattern s;
    s.length = 4;
    s.swing = 75;
    s.steps[0] = {100, 100};
    const auto hits = PatternHits(s, 120, 2);
    Check(hits.size() == 4 && std::fabs(hits[1].start - 0.1875) < 1e-9 && std::fabs(hits[2].start - 0.5) < 1e-9 && std::fabs(hits[0].length - 0.1125) < 1e-9, "times of the steps with swing");
}
} // namespace

int main(int argc, char** argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    const char* port = std::getenv("SCBEATS_MCP_PORT");
    const char* token = std::getenv("SCBEATS_MCP_TOKEN");
    if (argc < 2 || !port || !token)
    {
        std::printf("usage: SCBEATS_MCP_PORT=.. SCBEATS_MCP_TOKEN=.. scbeats_mcp_test <folder>\n");
        return 2;
    }
    const fs::path dir = fs::absolute(argv[1]);
    fs::create_directories(dir);
    TestPatternText();

    WriteWavFloat((dir / "kick.wav").string(), Tone(60, 0.3, 0.8, 12));
    WriteWavFloat((dir / "hat.wav").string(), Tone(6000, 0.06, 0.4, 60));
    const std::string kick = (dir / "kick.wav").string(), hat = (dir / "hat.wav").string();

    clap_host host{};
    host.clap_version = CLAP_VERSION;
    host.name = "scbeats_mcp_test";
    host.vendor = "sample.cloud";
    host.url = "";
    host.version = "1";
    host.get_extension = GetExtension;
    host.request_restart = Request;
    host.request_process = Request;
    host.request_callback = RequestCallback;
    const clap_plugin* p = BeatsPlugin::Create(&host);
    if (!p || !p->init(p))
    {
        std::printf("FAIL  the plugin did not start\n");
        return 1;
    }
    BeatsPlugin& b = *static_cast<BeatsPlugin*>(p->plugin_data);
    Tester t;
    t.plugin = p;
    t.port = std::atoi(port);
    t.token = token;

    // ---- who may call
    const json ping = {{"jsonrpc", "2.0"}, {"id", 1}, {"method", "ping"}};
    auto status = [&](httplib::Headers h) {
        auto r = t.Post(ping, std::move(h));
        return r ? r->status : 0;
    };
    const std::string auth = "Bearer " + t.token;
    Check(status({{"Authorization", auth}}) == 200, "a ping with the token");
    Check(status({}) == 401, "without the token: 401");
    Check(status({{"Authorization", "Bearer wrong"}}) == 401, "with another token: 401");
    Check(status({{"Authorization", auth}, {"Origin", "http://evil.example"}}) == 403, "from a web page: 403");
    Check(status({{"Authorization", auth}, {"Host", "evil.example"}}) == 403, "for another host: 403");
    const json init = t.Rpc("initialize", {{"protocolVersion", "2025-06-18"}, {"capabilities", json::object()}, {"clientInfo", {{"name", "test"}, {"version", "1"}}}});
    Check(init.contains("result") && init["result"]["serverInfo"]["name"] == "samplecloud-beats" && !init["result"].value("instructions", "").empty(), "initialize");
    const json list = t.Rpc("tools/list", json::object());
    bool schemas = list.contains("result") && list["result"]["tools"].size() == 23;
    if (schemas)
        for (const auto& tool : list["result"]["tools"]) schemas = schemas && tool["inputSchema"]["type"] == "object" && !tool.value("description", "").empty();
    Check(schemas, "23 tools with schemas");

    // ---- pads
    json r = t.Call("get_status", json::object());
    Check(r["instances"].size() == 1 && r["instances"][0]["pads_with_sounds"] == 0, "get_status: one instance, no pads");
    r = t.Call("set_pads", {{"pads", {{{"pad", "A1"}, {"file", kick}, {"gain_db", -3}, {"choke", 1}}, {{"pad", "A3"}, {"file", hat}, {"note", "F#2"}, {"pan", 0.5}}}}});
    Check(r["pads"].size() == 2 && r["pads"][0]["sound"]["state"] == "ready" && r["pads"][0]["gain_db"] == -3 && r["pads"][1]["note"] == 42, "set_pads: two files on pads, loaded");
    Check(b.Kit().pads[0].HasSound() && b.Kit().pads[2].pan == 0.5f && b.Dirty() && b.CanUndo(), "the plugin has them, unsaved");
    const std::string before = KitToJson(b.Kit(), false).dump();
    t.Refused("set_pads", {{"pads", {{{"pad", "A1"}, {"tune", 3}}, {{"pad", "A9"}, {"gain_db", 40}}}}}, "A9: \"gain_db\"");
    r = t.Call("edit_kit", {{"live", true}, {"live_start", "2"}});
    Check(r["live"] == true && r["live_start"] == "2" && b.Kit().live && b.Kit().liveStart == LiveStep::Bar2, "edit_kit: Live and its step");
    r = t.Call("set_pads", {{"pads", {{{"pad", "A1"}, {"live_start", "1/8"}}}}});
    Check(r["pads"][0]["live_start"] == "1/8" && b.Kit().pads[0].liveStart == LiveStep::Eighth, "set_pads: a pad's own step");
    r = t.Call("set_pads", {{"pads", {{{"pad", "D15"}, {"mode", "loop"}, {"latch", true}}, {{"pad", "D16"}, {"stop", "group"}, {"choke", 2}}}}});
    Check(b.Kit().pads[62].latch && b.Kit().pads[63].stop == StopPad::Group && b.Kit().pads[63].choke == 2, "set_pads: a loop that plays on, a Stop pad");
    t.Refused("set_pads", {{"pads", {{{"pad", "D16"}, {"stop", "some"}}}}}, "stop");
    t.Call("set_pads", {{"pads", {{{"pad", "D15"}, {"mode", "oneshot"}, {"latch", false}}, {{"pad", "D16"}, {"stop", "none"}, {"choke", 0}}}}});
    t.Call("edit_kit", {{"key", "f# minor"}});
    Check(b.Kit().key == "F#m", "edit_kit: the key");
    t.Refused("edit_kit", {{"key", "H"}}, "key");
    t.Call("edit_kit", {{"key", ""}});
    t.Refused("edit_kit", {{"live_start", "3"}}, "live_start");
    t.Refused("set_pads", {{"pads", {{{"pad", "A1"}, {"live_start", "3"}}}}}, "live_start");
    t.Call("set_pads", {{"pads", {{{"pad", "A1"}, {"live_start", "auto"}}}}});
    t.Call("edit_kit", {{"live", false}, {"live_start", "1"}});
    t.Refused("set_pads", {{"pads", {{{"pad", "A1"}, {"volume", 3}}}}}, "unknown setting \"volume\"");
    t.Refused("set_pads", {{"pads", {{{"pad", "A1"}, {"file", (dir / "none.wav").string()}}}}}, "there is no file");
    t.Refused("set_pads", {{"pads", {{{"pad", "A1"}, {"sound", "kick"}}}}}, "ast_");
    t.Refused("set_pads", {{"pads", {{{"pad", "Q1"}}}}}, "A1..A16");
    t.Refused("set_pads", {{"pads", {{{"pad", "A2"}, {"sound", "ast_01M8Z775SAF14AV5FW85GZ23TH"}}}}}, "No pad was changed");
    Check(KitToJson(b.Kit(), false).dump() == before, "a refused call changes nothing");
    t.Refused("get_kit", {{"bank", "A"}}, "unknown argument");
    t.Refused("get_kit", {{"instance", 77}}, "no Beats instance 77");

    // ---- the pattern
    r = t.Call("set_pattern", {{"tracks", {{"A1", "x...|x...|x...|x..."}, {"A3", "..x.|..x.|..x.|..x."}}}, {"swing", 50}});
    Check(r["tracks"]["A1"] == "x...|x...|x...|x..." && r["length"] == 16, "set_pattern");
    Check(b.Kit().extra["seq"]["steps"]["0:0"] == json({100, 0, 0, 0, 100, 0, 0, 0, 100, 0, 0, 0, 100}), "in the kit in the site's form");
    t.Refused("set_pattern", {{"length", 20}}, "8, 12, 16");
    t.Refused("set_pattern", {{"tracks", {{"A1", std::string(20, 'x')}}}}, "give \"length\" too");
    r = t.Call("set_pattern", {{"tracks", {{"A3", ""}, {"B2", {33, 0, 90}}}}});
    Check(!r["tracks"].contains("A3") && r["velocities"]["B2"] == json({33, 0, 90}) && r["pads_without_a_sound"] == json({"B2"}), "a track cleared, one with exact velocities, on an empty pad");
    r = t.Call("undo", json::object());
    Check(r["can_redo"] == true && t.Call("get_kit", json::object())["pattern"]["tracks"].contains("A3"), "undo brings the pattern back");

    // ---- renders: 120 BPM, a bar is 2 s, a beat 0.5 s
    json raw = t.Raw("render_pattern", {{"bpm", 120}, {"tail_max_s", 2}, {"sample_rate", 48000}});
    Check(!raw.value("isError", true) && raw["content"].size() == 3 && raw["content"][2]["type"] == "image", "render_pattern with a picture");
    r = json::parse(raw["content"][0].value("text", "{}"), nullptr, false);
    const std::string first = r.value("render_id", "");
    Check(r["analysis"]["silent"] == false && r["pad_levels_before_effects"].size() == 2 && r["frames"].get<int>() >= 96000, "its numbers");
    Check(r["pad_levels_before_effects"][0]["pad"] == "A1" && r["pad_levels_before_effects"][0]["hits"] == 4, "each pad's level");
    std::string error;
    AudioPtr wav = DecodeAudioFile(r.value("wav", ""), error, true);
    Check(wav && wav->Channels() == 2 && wav->sampleRate == 48000, "the WAV file");
    r = t.Call("render_pattern", {{"bpm", 120}, {"solo", {"A1"}}, {"tail_max_s", 0}, {"spectrogram", false}, {"sample_rate", 48000}});
    wav = DecodeAudioFile(r.value("wav", ""), error, true);
    Check(r["frames"] == 96000 && wav && wav->Frames() == 96000, "without a tail exactly a bar");
    if (wav)
    {
        const auto at = Starts(wav->channels[0], 48000);
        Check(at.size() == 4 && at[0] < 0.005 && std::fabs(at[1] - 0.5) < 0.005 && std::fabs(at[3] - 1.5) < 0.005, "the hits are on the beats");
    }
    r = t.Call("render_pattern", {{"tracks", {{"A3", "xx"}}}, {"replace", true}, {"swing", 75}, {"length", 2}, {"bpm", 120}, {"tail_max_s", 0}, {"spectrogram", false}, {"sample_rate", 48000}});
    wav = DecodeAudioFile(r.value("wav", ""), error, true);
    if (wav)
    {
        const auto at = Starts(wav->channels[1], 48000);
        Check(at.size() == 2 && std::fabs(at[1] - 0.1875) < 0.005, "a pattern of its own with swing, the second 16th late");
    }
    Check(t.Call("get_kit", json::object())["pattern"]["tracks"].size() == 2, "and the kit's stays as it was");
    // the tail of the last step sounds over the start of a loop
    json loop = {{"tracks", {{"A1", "...............x"}}}, {"replace", true}, {"bpm", 120}, {"tail_max_s", 1}, {"spectrogram", false}, {"sample_rate", 48000}};
    r = t.Call("render_pattern", loop);
    AudioPtr once = DecodeAudioFile(r.value("wav", ""), error, true);
    loop["loop"] = true;
    r = t.Call("render_pattern", loop);
    wav = DecodeAudioFile(r.value("wav", ""), error, true);
    auto level = [](const AudioPtr& a, size_t from, size_t n) {
        double m = 0;
        for (size_t i = from; a && i < from + n && i < a->Frames(); ++i) m = std::max(m, double(std::fabs(a->channels[0][i])));
        return m;
    };
    Check(wav && wav->Frames() == 96000 && level(wav, 0, 2400) > 0.05 && level(once, 0, 2400) < 0.001, "loop: exactly the bar, with the end's tail over its start");
    // the offline voices are the plugin's: two renders of the same are the same
    r = t.Call("render_pad", {{"pad", "A1"}, {"velocity", 127}, {"spectrogram", false}});
    Check(r["played"]["pad"] == "A1" && r["analysis"]["level"]["peak_dbfs"].get<double>() < 0, "render_pad");
    t.Refused("render_pad", {{"pad", "C5"}}, "C5 has no sound");
    t.Refused("render_pattern", {{"mute", {"A1", "A3"}}}, "nothing to play");
    t.Refused("render_pattern", {{"bpm", 20}, {"repeats", 32}}, "at most 120 s");

    // ---- notes with a start and a length of their own: a steady tone on a gate pad
    WriteWavFloat((dir / "tone.wav").string(), Tone(440, 3, 0.5, 0));
    t.Call("set_pads", {{"pads", {{{"pad", "B1"}, {"file", (dir / "tone.wav").string()}, {"mode", "gate"}, {"release", 0.01}}}}});
    auto notes = [&](json list, json more) {
        more["notes"] = std::move(list);
        more["spectrogram"] = false;
        more["sample_rate"] = 48000;
        if (!more.contains("bpm")) more["bpm"] = 120;
        r = t.Call("render_notes", more);
        wav = DecodeAudioFile(r.value("wav", ""), error, true);
    };
    auto sounds = [&](double at) { return level(wav, size_t(at * 48000), 480) > 0.05; };
    // a step is 0.125 s: held 0.25..1.0625 s
    notes({{{"pad", "B1"}, {"start", 2}, {"length", 6.5}}}, {{"tail_max_s", 0}});
    Check(wav && wav->Frames() == 96000 && r["end"] == 16 && !sounds(0.2) && sounds(0.26) && sounds(1.04) && !sounds(1.09), "render_notes holds a note for its length, to the end of the bar");
    notes({{{"pad", "B1"}, {"start", 0.1}, {"length", 0.75}}}, {{"unit", "seconds"}, {"tail_max_s", 0}});
    Check(wav && wav->Frames() == 40800 && !sounds(0.08) && sounds(0.11) && sounds(0.83), "in seconds, to the end of the last note");
    notes({{{"pad", "B1"}, {"start", 0}, {"length", 2}}, {{"pad", "B1"}, {"start", 1}, {"length", 2.5}}}, {{"unit", "beats"}, {"tail_max_s", 0}});
    Check(sounds(0.9) && sounds(1.1) && sounds(1.7) && !sounds(1.8), "a note that ends leaves the one over it on the same pad");
    // held 1.75..2.25 s in a loop of 2 s: its last 0.25 s are at the start
    notes({{{"pad", "B1"}, {"start", 14}, {"length", 4}}}, {{"end", 16}, {"loop", true}, {"tail_max_s", 0}});
    Check(wav && wav->Frames() == 96000 && sounds(0) && sounds(0.23) && !sounds(0.3) && sounds(1.98), "loop: a note held over the end goes on at the start");
    notes({{{"pad", "A1"}, {"start", 0}, {"length", 0.5}}}, json::object());
    Check(r["length_has_no_effect_on"]["pads"] == json({"A1"}), "a one shot's length is told to do nothing");
    json many = json::array();
    for (int i = 0; i < 1000; ++i) many.push_back({{"pad", "B1"}, {"start", 0}, {"length", 4}});
    notes(many, {{"tail_max_s", 0}, {"pad_levels", false}});
    Check(sounds(0.4) && !sounds(0.6), "a thousand notes at one moment all end");
    t.Refused("render_notes", json::object(), "\"notes\" is a list");
    t.Refused("render_notes", {{"notes", {{{"pad", "B1"}, {"start", 0}, {"length", 1}}, {{"pad", "B1"}, {"start", 1}}}}}, "note 2: give \"length\"");
    t.Refused("render_notes", {{"notes", {{{"pad", "B1"}, {"start", 0}, {"length", 0}}}}}, "more than 0");
    t.Refused("render_notes", {{"notes", {{{"pad", "B1"}, {"start", 8}, {"length", 1}}}}, {"end", 8}}, "at or after");
    t.Refused("render_notes", {{"notes", {{{"pad", "B1"}, {"start", 0}, {"length", 1}}}}, {"unit", "bars"}}, "steps, beats, seconds");
    t.Refused("render_notes", {{"notes", {{{"pad", "B1"}, {"start", 0}, {"length", 121}}}}, {"unit", "seconds"}}, "at most 120 s");
    t.Call("undo", json::object());

    raw = t.Raw("read_render", {{"render_id", first}, {"start_s", 0}, {"end_s", 0.5}, {"mono", true}});
    Check(!raw.value("isError", true) && raw["content"][1]["resource"]["mimeType"] == "audio/wav" && json::parse(raw["content"][0].value("text", "{}"))["bytes"].get<int>() == 44 + 48000, "read_render: half a second as a 16-bit WAV");
    t.Refused("read_render", {{"render_id", "../../kick"}}, "\"render_id\"");
    const json resources = t.Rpc("resources/list", json::object());
    Check(resources.contains("result") && !resources["result"]["resources"].empty(), "resources/list has the renders");
    const json content = t.Rpc("resources/read", {{"uri", "beats://renders/" + first + ".wav"}});
    Check(content.contains("result") && content["result"]["contents"][0]["blob"].get<std::string>().rfind("UklGR", 0) == 0, "resources/read gives a WAV");
    Check(t.Rpc("resources/read", {{"uri", "beats://renders/../settings.wav"}}).contains("error"), "and nothing else on the disk");
    t.Refused("listen", {{"render_id", "r0"}}, "gone");

    // ---- effects
    r = t.Call("get_effects", json::object());
    Check(r.dump().find("\"fx0_type\"") != std::string::npos && r.dump().find("\"fx0_k1\"") == std::string::npos, "get_effects: a slot that is off shows no knobs");
    r = t.Call("set_effects", {{"changes", {{"fx0_type", "Distort"}, {"reverb_mix", 0.4}}}});
    Check(r.dump().find("\"fx0_k1\"") != std::string::npos && std::fabs(b.ParamValue(FindParamByKey("reverb_mix")->id) - 0.4) < 1e-6, "set_effects");
    t.Refused("set_effects", {{"changes", {{"reverb_mix", 4}}}}, "0..1");
    t.Refused("set_effects", {{"changes", {{"echo", 1}}}}, "no effect setting");

    // ---- kits
    const json kit = t.Call("get_kit", {{"raw", true}});
    t.Refused("new_kit", json::object(), "unsaved changes");
    r = t.Call("new_kit", {{"title", "Another"}, {"bpm", 90}, {"discard_changes", true}});
    Check(r["title"] == "Another" && r["kit_bpm"] == 90 && r["pads"].empty() && r["pattern"]["tracks"].empty(), "new_kit");
    r = t.Call("open_kit", {{"kit", kit}, {"discard_changes", true}});
    Check(r["pads"].size() == 2 && r["pads"][0]["sound"]["state"] == "ready" && r["pattern"]["tracks"].size() == 2, "open_kit takes get_kit's raw JSON back, pattern too");
    {
        // what the Loop Mixer wrote for a loop stays with the sound it was for
        json mixed = kit;
        mixed["kit"]["banks"][0]["pads"][0].update({{"sync", "stretch"}, {"shift", -3}, {"feel", 0.5}});
        r = t.Call("open_kit", {{"kit", mixed}, {"discard_changes", true}});
        Check(r["pads"][0]["shift"] == -3 && r["pads"][0]["feel"] == 0.5, "a Loop Mixer kit keeps shift and feel");
        t.Call("set_pads", {{"pads", {{{"pad", "A1"}, {"gain_db", -1}}}}});
        Check(b.Kit().pads[0].shift == -3 && b.Kit().pads[0].feel == 0.5f, "also when another setting changes");
        t.Call("set_pads", {{"pads", {{{"pad", "A1"}, {"file", (dir / "tone.wav").string()}}}}});
        Check(b.Kit().pads[0].shift == 0 && b.Kit().pads[0].feel == 1, "another sound starts without them");
        t.Call("open_kit", {{"kit", kit}, {"discard_changes", true}});
    }
    t.Refused("open_kit", {{"kit", {{"a", 1}}}, {"discard_changes", true}}, "is not a kit");
    t.Refused("open_kit", {{"path", hat}, {"discard_changes", true}}, "is not a kit");
    r = t.Call("move_pad", {{"from", "A1"}, {"to", "B1"}, {"copy", true}});
    Check(b.Kit().pads[16].assetId == b.Kit().pads[0].assetId && r["pads"][1]["pad"] == "B1", "move_pad copies");
    r = t.Call("edit_kit", {{"title", "MCP"}, {"bpm", 100}, {"volume", 0.5}});
    Check(r["title"] == "MCP" && r["kit_bpm"] == 100 && std::fabs(b.ParamValue(kParamVolume) - 0.5) < 1e-6, "edit_kit");
    t.Refused("save_kit", {{"upload_files", true}}, "ask the user");
    t.Refused("delete_kit", {{"path", kick}}, "list_kits");
    t.Refused("delete_kit", {{"id", "../me"}}, "kit_...");
    Check(fs::exists(kick), "and the file is still there");
    t.Refused("play", {{"pad", "A1"}}, "not running");
    t.Refused("search_sounds", {{"q", "kick"}}, "failed");
    t.Refused("search_sounds", {{"instruments", "drums"}}, "unknown argument");

    // two instances: the newest is the default; a closed one is gone
    const clap_plugin* p2 = BeatsPlugin::Create(&host);
    p2->init(p2);
    r = t.Call("get_status", json::object());
    Check(r["instances"].size() == 2 && r["instances"][1]["default"] == true, "two instances");
    Check(t.Call("get_kit", {{"instance", 1}})["title"] == "MCP", "a call goes to the one named");
    p2->destroy(p2);
    Check(t.Call("get_status", json::object())["instances"].size() == 1, "one after the other closed");

    // closing the last one while a render runs: it ends, the port is free
    std::thread late([&] {
        httplib::Client c("127.0.0.1", t.port);
        c.Post("/mcp", {{"Authorization", auth}}, json{{"jsonrpc", "2.0"}, {"id", 1}, {"method", "tools/call"}, {"params", {{"name", "render_pattern"}, {"arguments", {{"bpm", 60}, {"repeats", 30}}}}}}.dump(), "application/json");
    });
    for (int i = 0; i < 40; ++i)
    {
        p->on_main_thread(p);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    const auto closing = std::chrono::steady_clock::now();
    p->destroy(p);
    late.join();
    Check(std::chrono::steady_clock::now() - closing < std::chrono::seconds(5), "closed while rendering, without waiting for it");
    httplib::Client c("127.0.0.1", t.port);
    Check(!c.Post("/mcp", {{"Authorization", auth}}, ping.dump(), "application/json"), "the server is gone with the last instance");

    std::printf("%s\n", g_failed ? "FAILED" : "passed");
    return g_failed ? 1 : 0;
}
