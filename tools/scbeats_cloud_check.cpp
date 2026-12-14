// scbeats_cloud_check: runs the plugin's own kit code (CloudSession) against sample.cloud with the
// signed-in session of SampleCloud Player / Beats: saves a private test kit with a sound uploaded
// from a generated file and a catalog sound, lists, opens, changes and deletes it, and checks what
// anonymous visitors see on the way. A development tool: it changes the signed-in account (the
// test kit is deleted at the end; the uploaded test sound, a 0.3 s tone, stays in it), so it is not
// a ctest. It never prints a token or the account's name.
//
//   scbeats_cloud_check            run the checks (needs a session)
//   scbeats_cloud_check --sign-in  sign in first (device flow: open the link and enter the code)
//   scbeats_cloud_check --generate generate a sound into a new private pack and onto a pad (then deletes both)

#include "audio_file.h"
#include "cloud_session.h"
#include "kit.h"
#include "plugin_info.h"

#include <samplecloud/samplecloud.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <thread>

namespace fs = std::filesystem;
namespace sc = samplecloud;
using scbeats::CloudSession;

namespace
{
int g_failed = 0;

void Check(bool ok, const std::string& what)
{
    std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what.c_str());
    if (!ok) ++g_failed;
}

void Sleep(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

/// Waits until `done` holds for the session's view (or the timeout).
template <class F>
bool WaitFor(CloudSession& s, F done, int seconds = 120)
{
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
    while (std::chrono::steady_clock::now() < end)
    {
        bool ok = false;
        s.Read([&](const CloudSession::View& v) { ok = done(v); });
        if (ok) return true;
        Sleep(100);
    }
    return false;
}

/// The next result of a type (others are dropped).
std::optional<CloudSession::Result> WaitResult(CloudSession& s, CloudSession::Result::Type type, int seconds = 180)
{
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
    while (std::chrono::steady_clock::now() < end)
    {
        for (auto& r : s.TakeResults())
            if (r.type == type) return std::move(r);
        Sleep(100);
    }
    return std::nullopt;
}

std::string KitMessage(CloudSession& s)
{
    std::string m;
    s.Read([&](const CloudSession::View& v) { m = v.kitMessage; });
    return m;
}

bool WriteTone(const fs::path& file)
{
    const int rate = 44100, frames = rate * 3 / 10;
    std::ofstream f(file, std::ios::binary);
    auto put = [&](uint32_t v, int n) {
        for (int i = 0; i < n; ++i) f.put(char((v >> (8 * i)) & 0xFF));
    };
    f.write("RIFF", 4);
    put(36 + frames * 2, 4);
    f.write("WAVEfmt ", 8);
    put(16, 4);
    put(1, 2);
    put(1, 2);
    put(rate, 4);
    put(rate * 2, 4);
    put(2, 2);
    put(16, 2);
    f.write("data", 4);
    put(frames * 2, 4);
    for (int i = 0; i < frames; ++i)
    {
        const double env = std::exp(-6.0 * i / frames);
        put(uint32_t(int32_t(std::lrint(std::sin(2 * 3.14159265358979 * 220.0 * i / rate) * env * 0.5 * 32767.0))), 2);
    }
    return f.good();
}
/// --generate: a sound made with sample.cloud's models goes into a new private pack and onto a pad;
/// the pack and the generation are deleted at the end (one generation of the daily limit is used).
int GenerateChecks(CloudSession& s)
{
    bool needsScope = true;
    WaitFor(s, [&](const CloudSession::View& v) {
        needsScope = v.genNeedsScope;
        return v.account == CloudSession::Account::SignedIn;
    }, 30);
    Check(!needsScope, "the session may generate (scope \"generate\")");
    if (needsScope)
    {
        std::printf("Sign in again in Beats (Generate tab: Sign in again), then run this again.\n");
        return 1;
    }

    s.LoadGenerationModels();
    bool hasModel = false;
    WaitFor(s, [&](const CloudSession::View& v) {
        for (const auto& m : v.genModels) hasModel = hasModel || m.id == "sa3-sfx";
        return !v.genModels.empty() || !v.genModelsError.empty();
    }, 30);
    Check(hasModel, "models: HQ One-shot (sa3-sfx) is there");

    // a private pack for it
    s.LoadMyPacks();
    WaitFor(s, [](const CloudSession::View& v) { return v.myPacksLoaded; }, 30);
    const std::string title = "Beats check " + std::to_string(std::time(nullptr));
    s.CreateMyPack(title, "private");
    std::string packId, msg;
    WaitFor(s, [&](const CloudSession::View& v) {
        for (const auto& p : v.myPacks)
            if (p.title == title) packId = p.id;
        msg = v.packsMessage;
        return !packId.empty() || msg.rfind("Could not", 0) == 0;
    }, 30);
    Check(!packId.empty(), "pack: made a private pack (" + msg + ")");
    if (packId.empty()) return 1;

    // generate, straight into the pack
    sc::GenerationRequest rq;
    rq.model = "sa3-sfx";
    rq.prompt = "Deep electric bass guitar, one sustained note C2, clean, dry, no reverb";
    rq.seconds = 2;
    s.Generate(rq, packId);
    std::string genId, status, error;
    WaitFor(s, [&](const CloudSession::View& v) {
        error = v.genError;
        if (!v.generations.empty() && v.generations.front().prompt == rq.prompt) genId = v.generations.front().id;
        return !genId.empty() || !error.empty();
    }, 30);
    Check(!genId.empty(), "generate: queued" + (error.empty() ? std::string() : " (" + error + ")"));
    if (genId.empty()) return 1;
    sc::Generation done;
    const auto t0 = std::chrono::steady_clock::now();
    WaitFor(s, [&](const CloudSession::View& v) {
        for (const auto& g : v.generations)
            if (g.id == genId) done = g;
        return !done.Pending() && !done.status.empty();
    }, 600);
    std::printf("      %s after %.0f s\n", done.status.c_str(), std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
    Check(done.Done(), "generate: done" + (done.error.empty() ? std::string() : " (" + done.error + ")"));
    Check(!done.privateAssetId.empty(), "generate: a private copy for kits and packs: " + done.privateAssetId);
    bool inPack = false;
    WaitFor(s, [&](const CloudSession::View& v) {
        msg = v.packsMessage;
        inPack = v.genPacks.count(genId) > 0;
        return inPack || msg.rfind("Could not", 0) == 0;
    }, 30);
    Check(inPack, "pack: the sound went into it when done (" + msg + ")");

    // onto a pad
    s.UseGeneration(genId, 5);
    auto used = WaitResult(s, CloudSession::Result::Type::Generated, 120);
    Check(used && used->assetId == done.privateAssetId && used->pad == 5, "pad: the generation comes for pad 5 under its private id");
    if (used)
    {
        std::printf("      pad shows: %s (%s)\n", used->info.title.c_str(), used->info.sampleType.c_str());
        s.RequestSound(used->assetId, used->info, true);
        auto sound = WaitResult(s, CloudSession::Result::Type::Sound, 120);
        Check(sound && sound->audio && sound->audio->Seconds() > 0.5, "pad: it decodes from the fetched file");
    }

    // the pack, as sample.cloud lists it; then away with both
    sc::ClientConfig cfg;
    if (const char* api = std::getenv("SAMPLECLOUD_API"); api && *api) cfg.apiBase = api;
    cfg.clientId = SCBEATS_OAUTH_CLIENT_ID;
    cfg.userAgent = "SampleCloudBeats-check";
    cfg.tokenStore = sc::MakeDefaultTokenStore(SCBEATS_TOKEN_STORE_NAME);
    sc::Client client(cfg);
    auto packs = client.ListMyPacks(done.privateAssetId);
    bool listed = false;
    if (packs)
        for (const auto& p : *packs) listed = listed || (p.id == packId && p.containsAsset && p.itemCount == 1);
    Check(listed, "pack: /v1/me/packs has it with the sound");
    Check(bool(client.DeleteMyPack(packId)), "cleanup: pack deleted");
    s.DeleteGeneration(genId);
    WaitFor(s, [&](const CloudSession::View& v) {
        for (const auto& g : v.generations)
            if (g.id == genId) return false;
        return true;
    }, 30);
    std::printf(g_failed ? "%d check(s) failed\n" : "all checks passed\n", g_failed);
    return g_failed ? 1 : 0;
}
} // namespace

int main(int argc, char** argv)
{
    bool signIn = false;
    for (int i = 1; i < argc; ++i) signIn = signIn || std::strcmp(argv[i], "--sign-in") == 0;
    CloudSession s([] {});
    WaitFor(s, [](const CloudSession::View& v) { return v.account != CloudSession::Account::Checking; }, 30);
    if (!s.SignedIn() || signIn) // --sign-in: again, also over a session (one with more permissions)
    {
        if (!signIn)
        {
            std::printf("Not signed in. Run with --sign-in, or sign in in SampleCloud Player or Beats.\n");
            return 2;
        }
        s.SignIn();
        std::string url, code;
        WaitFor(s, [&](const CloudSession::View& v) {
            url = v.verificationUrl;
            code = v.userCode;
            return !code.empty() || v.account == CloudSession::Account::SignedOut;
        });
        if (code.empty()) return std::printf("Sign-in did not start.\n"), 2;
        std::printf("Open %s and enter the code %s\n", url.c_str(), code.c_str());
        std::fflush(stdout);
        WaitFor(s, [](const CloudSession::View& v) { return v.account != CloudSession::Account::SigningIn; }, 900);
        if (!s.SignedIn()) return std::printf("Not signed in.\n"), 2;
    }
    std::printf("signed in\n");
    for (int i = 1; i < argc; ++i)
        if (std::strcmp(argv[i], "--generate") == 0) return GenerateChecks(s);

    // an anonymous client: what visitors see
    sc::ClientConfig anonCfg;
    if (const char* api = std::getenv("SAMPLECLOUD_API"); api && *api) anonCfg.apiBase = api;
    anonCfg.userAgent = "SampleCloudBeats-check";
    anonCfg.tokenStore = sc::MakeMemoryTokenStore();
    sc::Client anon(anonCfg);

    // a catalog sound with a web copy, and a file of our own
    sc::AssetQuery q;
    q.kind = "sample";
    q.sampleType = "one_shot";
    q.webAudioOnly = true;
    q.limit = 1;
    auto found = anon.SearchAssets(q);
    Check(found && !found->items.empty(), "search: a catalog one-shot with web_audio=true");
    if (!found || found->items.empty()) return 1;
    const sc::Asset catalog = found->items[0];
    Check(!catalog.webAudioUrl.empty(), "search: the asset has its web_audio URL");
    // what a pad loads signed out: the web copy, decoded by the plugin's decoder
    auto decodes = [](const std::string& url) {
        sc::HttpRequest get;
        get.url = url;
        auto resp = sc::MakeDefaultTransport()->Send(get);
        if (!resp || !resp->IsSuccess() || resp->body.empty()) return false;
        std::string err;
        auto audio = scbeats::DecodeAudioMemory(resp->body.data(), resp->body.size(), err);
        return audio && audio->Seconds() > 0;
    };
    Check(decodes(catalog.webAudioUrl), "search: its web copy (" + catalog.webAudioFormat + ") downloads and decodes");

    const fs::path dir = fs::temp_directory_path() / "scbeats_cloud_check";
    fs::create_directories(dir);
    const fs::path tone = dir / "scbeats-api-test-tone.wav";
    Check(WriteTone(tone), "a 0.3 s test tone written");
    const std::string fileId = "file:" + sc::PathToUtf8(tone);

    scbeats::KitData kit = scbeats::EmptyKit();
    kit.bpm = 101;
    kit.pads[0].assetId = fileId;
    kit.pads[1].assetId = catalog.id;
    kit.pads[1].gainDb = -3;

    // 1. a new private kit, the file uploaded first
    CloudSession::SaveRequest rq;
    rq.title = "SampleCloud Beats API test (delete me)";
    rq.visibility = "private";
    rq.kit = kit;
    rq.fileContents = nlohmann::json::object();
    rq.uploadFiles = true;
    s.SaveKit(rq);
    auto saved = WaitResult(s, CloudSession::Result::Type::KitSaved);
    std::printf("      message: %s\n", KitMessage(s).c_str());
    Check(saved && !saved->kitId.empty(), "create: a private kit saved on sample.cloud");
    if (!saved || saved->kitId.empty()) return 1;
    const std::string id = saved->kitId;
    std::printf("      kit %s\n", id.c_str());
    const auto up = saved->uploaded.find(fileId);
    Check(up != saved->uploaded.end() && up->second.rfind("ast_", 0) == 0, "upload: the pad's file became an asset");
    const std::string uploadedId = up != saved->uploaded.end() ? up->second : std::string();
    std::printf("      uploaded %s\n", uploadedId.c_str());
    Check(saved->kit && saved->kit->sounds.count(uploadedId) && saved->kit->sounds.at(uploadedId) &&
              !saved->kit->sounds.at(uploadedId)->audioUrl.empty(),
          "upload: the kit lists the uploaded sound with a web copy");

    // 2. listed among the user's kits
    s.LoadKits();
    WaitFor(s, [](const CloudSession::View& v) { return v.kitsLoaded && !v.kitsLoading; });
    bool listed = false;
    std::string kitsError;
    s.Read([&](const CloudSession::View& v) {
        for (const auto& k : v.myKits) listed |= k.id == id;
        kitsError = v.kitsError;
    });
    Check(listed, "list: the kit is in My kits" + (kitsError.empty() ? std::string() : " (" + kitsError + ")"));

    // 3. opened again, as the plugin opens kits
    s.OpenKit(id);
    auto opened = WaitResult(s, CloudSession::Result::Type::Kit);
    Check(opened && opened->kit, "get: the kit opens");
    if (opened && opened->kit)
    {
        const auto& k = *opened->kit;
        const scbeats::KitData back = scbeats::KitFromJson(k.data);
        Check(k.editable, "get: editable for its owner");
        Check(k.summary.visibility == "private", "get: private");
        Check(back.pads[0].assetId == uploadedId, "get: pad A1 plays the uploaded sound");
        Check(back.pads[1].assetId == catalog.id && std::fabs(back.pads[1].gainDb + 3) < 0.01, "get: pad A2 keeps its sound and level");
        Check(std::fabs(back.bpm - 101) < 0.01, "get: the kit's tempo");
        Check(k.sounds.count(catalog.id) && k.sounds.at(catalog.id) && !k.sounds.at(catalog.id)->audioUrl.empty(),
              "get: the catalog sound comes with its web copy");
    }
    auto anonPrivate = anon.GetKit(id);
    Check(!anonPrivate && anonPrivate.error().status == 404, "get: a private kit is hidden from visitors");

    // 4. changed: title, visibility, a pad
    kit.pads[0].assetId = uploadedId;
    kit.pads[2].assetId = catalog.id;
    rq.id = id;
    rq.title = "SampleCloud Beats API test (renamed, delete me)";
    rq.visibility = "unlisted";
    rq.kit = kit;
    rq.uploadFiles = false;
    s.SaveKit(rq);
    auto updated = WaitResult(s, CloudSession::Result::Type::KitSaved);
    std::printf("      message: %s\n", KitMessage(s).c_str());
    Check(updated && updated->kitId == id, "update: saved over the same kit");
    auto visitor = anon.GetKit(id);
    Check(visitor.ok(), "update: unlisted, a visitor opens it");
    if (visitor)
    {
        Check(visitor->summary.title == rq.title, "update: the new title");
        Check(!visitor->editable, "update: not editable for a visitor");
        const scbeats::KitData back = scbeats::KitFromJson(visitor->data);
        Check(back.pads[2].assetId == catalog.id, "update: the new pad");
        const bool uploadedPlays = visitor->sounds.count(uploadedId) && visitor->sounds.at(uploadedId) &&
                                   !visitor->sounds.at(uploadedId)->audioUrl.empty();
        Check(uploadedPlays, "update: the uploaded sound plays for a visitor of the kit");
        if (uploadedPlays)
        {
            Check(decodes(visitor->sounds.at(uploadedId)->audioUrl), "update: its web copy downloads without a token and decodes");
        }
    }

    // 5. deleted
    s.DeleteKit(id, {});
    WaitFor(s, [](const CloudSession::View& v) { return v.kitMessage.rfind("Deleted", 0) == 0 || v.kitMessage.rfind("Not deleted", 0) == 0; });
    std::printf("      message: %s\n", KitMessage(s).c_str());
    auto gone = anon.GetKit(id);
    Check(!gone && gone.error().status == 404, "delete: the kit is gone");

    fs::remove_all(dir);
    std::printf(g_failed ? "%d check(s) failed\n" : "all checks passed\n", g_failed);
    return g_failed ? 1 : 0;
}
