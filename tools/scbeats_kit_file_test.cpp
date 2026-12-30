// Opens .json files as kits, the way a file dropped on the window does: a kit file of the plugin, a kit
// as the sample.cloud API gives it, the pads alone, a plugin state; and files that are no kit.
// No network. Registered with ctest.

#include "beats_plugin.h"

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <thread>

using namespace scbeats;
using nlohmann::json;
namespace fs = std::filesystem;

namespace
{
int g_failed = 0;

void Check(bool ok, const char* what)
{
    std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failed;
}

const void* GetExtension(const clap_host*, const char*) { return nullptr; }
void Request(const clap_host*) {}

const char* const kAsset = "ast_01M8Z775SAF14AV5FW85GZ23TH";
const char* const kGone = "ast_01M8Z775SAF14AV5FW85GZ23TJ";
} // namespace

int main()
{
    clap_host host{};
    host.clap_version = CLAP_VERSION;
    host.name = "scbeats_kit_file_test";
    host.vendor = "sample.cloud";
    host.url = "";
    host.version = "1";
    host.get_extension = GetExtension;
    host.request_restart = Request;
    host.request_process = Request;
    host.request_callback = Request;
    const clap_plugin* p = BeatsPlugin::Create(&host);
    if (!p || !p->init(p))
    {
        std::printf("FAIL  the plugin did not start\n");
        return 1;
    }
    BeatsPlugin& b = *static_cast<BeatsPlugin*>(p->plugin_data);

    const fs::path dir = fs::temp_directory_path() / ("scbeats_kit_file_test_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(dir);
    // true when a kit opened, false when the file was refused
    auto open = [&](const char* name, const std::string& text) {
        const fs::path file = dir / name;
        std::ofstream(file, std::ios::binary) << text;
        const uint64_t before = b.KitGeneration();
        b.OpenKitFile(file.string());
        for (int i = 0; i < 1000; ++i)
        {
            b.OnMainThread();
            if (b.KitGeneration() != before) return true;
            bool refused = false;
            b.Cloud().Read([&](const CloudSession::View& v) { refused = v.kitMessage.find(name) != std::string::npos; });
            if (refused) return false;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        Check(false, "an answer within 5 seconds");
        return false;
    };

    KitData kit = EmptyKit();
    kit.bpm = 124;
    kit.pads[0].assetId = kAsset;
    kit.pads[0].gainDb = -4;
    kit.pads[17].assetId = kGone;
    const json pads = KitToJson(kit, false);
    auto same = [&] { return b.Kit().bpm == 124 && b.Kit().pads[0].assetId == kAsset && b.Kit().pads[0].gainDb == -4 && b.Kit().pads[17].assetId == kGone; };

    const json own = {{"format", "sample.cloud kit"}, {"title", "Mine"}, {"visibility", "public"}, {"id", "kit_1"}, {"kit", pads}, {"sounds", {{kAsset, {{"title", "Kick"}, {"pack", "Drums"}}}}}};
    Check(open("own.json", own.dump()) && same(), "a kit file of the plugin opens");
    Check(b.Meta().title == "Mine" && b.Meta().id == "kit_1" && b.Meta().visibility == "public" && b.Info(kAsset) && b.Info(kAsset)->packTitle == "Drums",
          "with its title, id and sounds");
    b.NewKit();

    json api = {{"id", "kit_2"}, {"object", "kit"}, {"title", "909 House Kit"}, {"visibility", "public"}, {"data", pads}, {"editable", false},
                {"unavailable", {{kGone, "sign_in"}}},
                {"sounds", {{kAsset, {{"title", "TR-909 kick"}, {"pack", {{"slug", "x"}, {"title", "TR-909"}}}, {"bpm", nullptr}, {"key", nullptr}}}, {kGone, nullptr}}}};
    Check(open("api.json", api.dump()) && same(), "a kit from the API opens");
    Check(b.Meta().title == "909 House Kit" && b.Meta().id.empty() && b.Meta().visibility == "private", "someone else's is a new private kit");
    Check(b.Info(kAsset)->title == "TR-909 kick" && b.Info(kAsset)->packTitle == "TR-909", "with its sounds");
    Check(b.Info(kGone)->unavailable == "sign_in", "and why one can't be played");
    api["editable"] = true;
    Check(open("api2.json", api.dump()) && b.Meta().id == "kit_2", "the user's own keeps its id");

    Check(open("Only Pads.JSON", "\xEF\xBB\xBF" + pads.dump()) && same() && b.Meta().title == "Only Pads", "the pads alone open, named after the file");
    std::string state;
    b.StateSaveToString(state);
    b.NewKit();
    Check(open("state.json", state) && same() && b.Meta().title == "Only Pads", "a plugin state opens");
    Check(open("odd.json", json{{"title", nullptr}, {"visibility", 5}, {"id", nullptr}, {"kit", pads}}.dump()) && b.Meta().title == "odd", "wrong types in the fields around the pads");

    Check(!open("other.json", R"({"nodes": [1, 2]})"), "another JSON file is refused");
    Check(!open("data.json", R"({"data": [1], "kit": 3})"), "and one with the same keys");
    Check(!open("broken.json", "{\"kit\": "), "and a broken one");
    Check(same(), "the open kit stays then");

    p->destroy(p);
    std::error_code ec;
    fs::remove_all(dir, ec);
    std::printf("%s\n", g_failed ? "FAILED" : "PASSED");
    return g_failed ? 1 : 0;
}
