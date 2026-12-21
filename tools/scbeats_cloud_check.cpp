// scbeats_cloud_check: runs the plugin's own kit code (CloudSession) against sample.cloud with the
// signed-in session of SampleCloud Player / Beats: saves a private test kit with a sound uploaded
// from a generated file and a catalog sound, lists, opens, changes and deletes it, and checks what
// anonymous visitors see on the way. A development tool: it changes the signed-in account (the
// test kit is deleted at the end; the uploaded test sound, a 0.3 s tone, stays in it), so it is not
// a ctest. It never prints a token or the account's name.
//
//   scbeats_cloud_check            run the checks (needs a session)
//   scbeats_cloud_check --sign-in  sign in first (device flow: open the link and enter the code)
//   scbeats_cloud_check --generate generate a sound onto a pad (then deletes the generation)
//   scbeats_cloud_check --marks    favorite and dislike a sound, see the filters, then take both back
//   scbeats_cloud_check --kit "<title>"  open one of your kits and time how each of its sounds loads

#include "audio_file.h"
#include "cloud_session.h"
#include "kit.h"

#include <samplecloud/samplecloud.h>

#include <algorithm>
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
/// --generate: a sound made with sample.cloud's models goes onto a pad; the generation is deleted at
/// the end (one generation of the daily limit is used).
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

    // generate
    sc::GenerationRequest rq;
    rq.model = "sa3-sfx";
    rq.prompt = "Deep electric bass guitar, one sustained note C2, clean, dry, no reverb";
    rq.seconds = 2;
    s.Generate(rq);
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
    Check(!done.privateAssetId.empty(), "generate: a private copy for kits: " + done.privateAssetId);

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

    // away with it
    s.DeleteGeneration(genId);
    WaitFor(s, [&](const CloudSession::View& v) {
        for (const auto& g : v.generations)
            if (g.id == genId) return false;
        return true;
    }, 30);
    std::printf(g_failed ? "%d check(s) failed\n" : "all checks passed\n", g_failed);
    return g_failed ? 1 : 0;
}
/// Runs a search and returns the ids it found.
std::vector<std::string> SearchIds(CloudSession& s, const CloudSession::SearchFilters& f)
{
    s.Search(f, false);
    std::vector<std::string> ids;
    WaitFor(s, [&](const CloudSession::View& v) {
        if (v.filters != f || v.searching) return false;
        ids.clear();
        for (const auto& a : v.results) ids.push_back(a.id);
        return true;
    }, 120);
    return ids;
}

bool Contains(const std::vector<std::string>& ids, const std::string& id) { return std::find(ids.begin(), ids.end(), id) != ids.end(); }

/// Reloads the marks from the server and reads one sound's.
void Marks(CloudSession& s, const std::string& id, bool& fav, int& vote)
{
    s.Read([](const CloudSession::View&) {});
    s.LoadMarks();
    Sleep(300);
    WaitFor(s, [](const CloudSession::View& v) { return v.marksLoaded; }, 60);
    Sleep(1500); // the reload's answer
    s.Read([&](const CloudSession::View& v) {
        fav = v.favorites.count(id) > 0;
        vote = v.liked.count(id) ? 1 : v.disliked.count(id) ? -1 : 0;
    });
}

/// --kit: opens the user's kit of that title and loads its sounds one by one, as the plugin does,
/// printing how long each takes and what it ends as. Changes nothing (sounds go into the library).
int KitLoadChecks(CloudSession& s, const std::string& title)
{
    s.LoadKits();
    std::string id;
    WaitFor(s, [&](const CloudSession::View& v) {
        for (const auto& k : v.myKits)
            if (id.empty() && k.title == title) id = k.id;
        return v.kitsLoaded;
    }, 60);
    Check(!id.empty(), "kit found: " + title);
    if (id.empty()) return 1;
    s.OpenKit(id);
    auto opened = WaitResult(s, CloudSession::Result::Type::Kit, 60);
    Check(opened && opened->kit, "kit opened");
    if (!opened || !opened->kit) return 1;
    const auto& kit = *opened->kit;
    std::printf("      %zu sounds\n", kit.sounds.size());
    for (const auto& [assetId, ks] : kit.sounds)
    {
        scbeats::SoundInfo info;
        if (ks)
        {
            info.title = ks->title;
            info.audioUrl = ks->audioUrl;
            info.previewUrl = ks->previewUrl;
            info.sizeBytes = ks->sizeBytes;
        }
        const auto t0 = std::chrono::steady_clock::now();
        s.RequestSound(assetId, info, true);
        std::string msg, last;
        CloudSession::SoundState st = CloudSession::SoundState::Loading;
        WaitFor(s, [&](const CloudSession::View& v) {
            auto it = v.sounds.find(assetId);
            if (it == v.sounds.end()) return false;
            st = it->second.state;
            msg = it->second.message;
            if (msg != last)
            {
                std::printf("      %6.1f s  %s: %s\n", std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(),
                            assetId.c_str(), msg.c_str());
                std::fflush(stdout);
                last = msg;
            }
            return st != CloudSession::SoundState::Loading;
        }, 300);
        const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        std::printf("%s  %6.1f s  %s  %s%s%s\n", st == CloudSession::SoundState::Ready ? "ok  " : "FAIL", secs, assetId.c_str(),
                    ks ? ks->title.c_str() : "(no details)", msg.empty() ? "" : "  -- ", msg.c_str());
        if (st != CloudSession::SoundState::Ready) ++g_failed;
        std::fflush(stdout);
    }
    // a kit opened again after the plugin let its sounds go: asked for again (not as a retry), they come again
    if (!kit.sounds.empty())
    {
        while (s.TakeResults().size()) {}
        const std::string again = kit.sounds.begin()->first;
        s.RequestSound(again, {}, false);
        auto r = WaitResult(s, CloudSession::Result::Type::Sound, 60);
        Check(r && r->assetId == again && r->audio, "a sound loaded before comes again when a kit asks for it again");
    }
    std::printf(g_failed ? "%d sound(s) did not load\n" : "all sounds loaded\n", g_failed);
    return g_failed ? 1 : 0;
}

/// --marks: favorites and votes as the browser uses them; the account ends as it began.
// --preview: a generation's preview plays, also from a link that no longer works (they are signed
// for an hour; the session gets a fresh one)
int PreviewChecks(CloudSession& s)
{
    s.LoadGenerations();
    Check(WaitFor(s, [](const CloudSession::View& v) { return v.genListLoaded; }, 60), "preview: your generations load");
    sc::Generation g;
    s.Read([&](const CloudSession::View& v) {
        for (const auto& x : v.generations)
            if (x.Done() && !x.audioUrl.empty())
            {
                g = x;
                break;
            }
    });
    if (g.id.empty()) return std::printf("no finished generation to listen to\n"), 0;
    const fs::path cached = sc::LocalLibrary::DefaultRoot().parent_path() / "Beats" / "cache" / "previews" / (g.id + ".mp3");
    for (int pass = 0; pass < 2; ++pass)
    {
        std::error_code ec;
        fs::remove(cached, ec);
        while (s.TakeResults().size()) {}
        // pass 1: the link spoilt, as an old one is
        const std::string url = pass == 1 ? g.audioUrl.substr(0, g.audioUrl.find('?')) + "?expired=1" : g.audioUrl;
        const auto t0 = std::chrono::steady_clock::now();
        s.RequestPreview(g.id, url);
        auto r = WaitResult(s, CloudSession::Result::Type::Preview, 90);
        const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        std::string err;
        s.Read([&](const CloudSession::View& v) { err = v.previewError; });
        Check(r && r->audio, std::string(pass == 0 ? "preview plays" : "preview plays from a link that no longer works") + " (" + std::to_string(int(secs * 10) / 10.0).substr(0, 4) + " s)" +
                                 (r ? "" : " - " + err));
        s.EndPreview();
    }
    return g_failed ? 1 : 0;
}

/// Loops come with their tempo, and a pad that kept none (before 0.3.15) gets it from the API. Needs no account.
int TempoChecks(CloudSession& s)
{
    sc::ClientConfig cfg;
    if (const char* api = std::getenv("SAMPLECLOUD_API"); api && *api) cfg.apiBase = api;
    cfg.userAgent = "SampleCloudBeats-check";
    cfg.tokenStore = sc::MakeMemoryTokenStore();
    sc::Client anon(cfg);
    sc::AssetQuery q;
    q.kind = "sample";
    q.sampleType = "loop";
    q.webAudioOnly = true;
    q.limit = 30;
    auto found = anon.SearchAssets(q);
    Check(found && !found->items.empty(), "tempo: a search for loops");
    if (!found) return 1;
    const sc::Asset* loop = nullptr;
    int withTempo = 0, withKey = 0;
    for (const auto& a : found->items)
    {
        withTempo += a.bpm > 0;
        withKey += !a.key.empty();
        if (!loop && a.bpm > 0) loop = &a;
    }
    Check(withTempo > 0, "tempo: loops found come with their BPM (" + std::to_string(withTempo) + " of " + std::to_string(found->items.size()) + ")");
    std::printf("      keys: %d of %zu\n", withKey, found->items.size());
    for (const auto& a : found->items)
        if (!a.key.empty())
        {
            const bool ok = a.key.size() <= 3 && a.key[0] >= 'A' && a.key[0] <= 'G';
            Check(ok, "tempo: a key reads as a name: " + a.key);
            break;
        }
    if (!loop) return 1;
    std::printf("      %s: %.1f BPM, %s\n", loop->title.c_str(), loop->bpm, loop->key.c_str());

    scbeats::SoundInfo old; // what a pad kept before 0.3.15
    old.title = loop->title;
    old.sampleType = "loop";
    old.audioUrl = loop->webAudioUrl;
    s.RequestSound(loop->id, old);
    auto r = WaitResult(s, CloudSession::Result::Type::Info, 60);
    Check(r && r->assetId == loop->id && std::fabs(r->info.bpm - loop->bpm) < 0.01,
          "tempo: a pad's loop kept without its tempo gets it again" + (r ? " (" + std::to_string(r->info.bpm).substr(0, 5) + " BPM)" : std::string()));
    return g_failed ? 1 : 0;
}

/// Sounds written as files to drag into other programs: a loop as it is and at another tempo, WAV and AIFF.
int ExportChecks(CloudSession& s)
{
    sc::ClientConfig cfg;
    if (const char* api = std::getenv("SAMPLECLOUD_API"); api && *api) cfg.apiBase = api;
    cfg.userAgent = "SampleCloudBeats-check";
    cfg.tokenStore = sc::MakeMemoryTokenStore();
    sc::Client anon(cfg);
    sc::AssetQuery q;
    q.kind = "sample";
    q.sampleType = "loop";
    q.webAudioOnly = true;
    q.limit = 10;
    auto found = anon.SearchAssets(q);
    const sc::Asset* loop = nullptr;
    if (found)
        for (const auto& a : found->items)
            if (a.bpm > 0 && !a.webAudioUrl.empty())
            {
                loop = &a;
                break;
            }
    Check(loop != nullptr, "export: a loop with its tempo");
    if (!loop) return 1;
    auto run = [&](scbeats::FileFormat f, double bpm) {
        CloudSession::ExportRequest r;
        r.assetId = loop->id;
        r.info.title = loop->title;
        r.info.sampleType = "loop";
        r.info.bpm = loop->bpm;
        r.info.audioUrl = loop->webAudioUrl;
        r.format = f;
        r.bpm = bpm;
        const std::string key = CloudSession::ExportKey(r);
        s.RequestExport(r);
        CloudSession::View::Export e;
        WaitFor(s, [&](const CloudSession::View& v) {
            auto it = v.exports.find(key);
            if (it == v.exports.end()) return false;
            e = it->second;
            return e.ready || e.failed;
        }, 120);
        return e;
    };
    // as it is: same length, 24-bit WAV
    auto e1 = run({false, 24}, 0);
    Check(e1.ready, "export: the loop as a 24-bit WAV" + (e1.failed ? " - " + e1.message : ""));
    std::string err;
    auto a1 = e1.ready ? scbeats::DecodeAudioFile(e1.path, err) : nullptr;
    Check(a1 && a1->Frames() > 0, "export: it decodes: " + e1.path);
    // at another tempo: 2/3 of the tempo, 1.5x the length
    const double to = std::round(loop->bpm * 2.0 / 3.0 * 10) / 10;
    auto e2 = run({true, 16}, to);
    Check(e2.ready, "export: at " + std::to_string(to).substr(0, 5) + " BPM as a 16-bit AIFF" + (e2.failed ? " - " + e2.message : ""));
    auto a2 = e2.ready ? scbeats::DecodeAudioFile(e2.path, err) : nullptr;
    if (a1 && a2)
    {
        const double ratio = a2->Seconds() / a1->Seconds();
        Check(std::fabs(ratio - loop->bpm / to) < 0.02, "export: its length follows the tempo (" + std::to_string(ratio).substr(0, 5) + "x)");
        Check(std::fabs(a2->sampleRate - a1->sampleRate) < 1, "export: the AIFF keeps the sample rate");
    }
    Check(e2.path.find(" BPM.aif") != std::string::npos, "export: the name says the tempo: " + e2.path);
    // asked again: the same file, at once
    auto e3 = run({false, 24}, 0);
    Check(e3.ready && e3.path == e1.path, "export: asked again, the same file");
    return g_failed ? 1 : 0;
}

int MarkChecks(CloudSession& s)
{
    Check(WaitFor(s, [](const CloudSession::View& v) { return v.marksLoaded || !v.markError.empty(); }, 60), "marks: favorites and votes load");
    std::string err;
    size_t favCount = 0, likeCount = 0, dislikeCount = 0;
    s.Read([&](const CloudSession::View& v) {
        err = v.markError;
        favCount = v.favorites.size(), likeCount = v.liked.size(), dislikeCount = v.disliked.size();
    });
    Check(err.empty(), "marks: no error" + (err.empty() ? std::string() : " (" + err + ")"));
    std::printf("      %zu favorites, %zu liked, %zu disliked\n", favCount, likeCount, dislikeCount);

    CloudSession::SearchFilters all;
    const auto newest = SearchIds(s, all);
    Check(!newest.empty(), "search: the newest sounds");
    std::string id;
    s.Read([&](const CloudSession::View& v) {
        for (const auto& x : newest)
            if (id.empty() && !v.favorites.count(x) && !v.liked.count(x) && !v.disliked.count(x)) id = x;
    });
    Check(!id.empty(), "a sound with no marks: " + id);
    if (id.empty()) return 1;

    // a favorite
    s.SetFavorite(id, true);
    bool fav = false;
    int vote = 0;
    Marks(s, id, fav, vote);
    Check(fav, "favorite: saved on sample.cloud");
    CloudSession::SearchFilters favs;
    favs.mine = 2;
    Check(Contains(SearchIds(s, favs), id), "Favorites: the sound is listed first");
    CloudSession::SearchFilters favLoops = favs;
    favLoops.sampleType = "nothing";
    Check(SearchIds(s, favLoops).empty(), "Favorites: the type filter applies");

    // a dislike
    s.SetVote(id, -1);
    Marks(s, id, fav, vote);
    Check(vote == -1, "dislike: saved on sample.cloud");
    CloudSession::SearchFilters hide;
    hide.mine = 1;
    const auto hidden = SearchIds(s, hide);
    Check(!hidden.empty() && !Contains(hidden, id), "No dislikes: the disliked sound is left out");
    Check(Contains(SearchIds(s, all), id), "All sounds: it is there");

    // back as it was
    s.SetVote(id, 0);
    s.SetFavorite(id, false);
    Marks(s, id, fav, vote);
    Check(!fav && vote == 0, "both taken back");
    std::printf(g_failed ? "%d check(s) failed\n" : "all checks passed\n", g_failed);
    return g_failed ? 1 : 0;
}
} // namespace

int main(int argc, char** argv)
{
    bool signIn = false;
    for (int i = 1; i < argc; ++i) signIn = signIn || std::strcmp(argv[i], "--sign-in") == 0;
    CloudSession s([] {});
    for (int i = 1; i < argc; ++i)
        if (std::strcmp(argv[i], "--tempo") == 0) return TempoChecks(s);
        else if (std::strcmp(argv[i], "--export") == 0) return ExportChecks(s);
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
        else if (std::strcmp(argv[i], "--marks") == 0) return MarkChecks(s);
        else if (std::strcmp(argv[i], "--preview") == 0) return PreviewChecks(s);
        else if (std::strcmp(argv[i], "--kit") == 0 && i + 1 < argc) return KitLoadChecks(s, argv[i + 1]);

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
