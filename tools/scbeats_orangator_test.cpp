// Exercise the real Windows editor and the complete handoff without a sound device.
#include "beats_plugin.h"
#include "win32/orangator.h"
#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

using namespace scbeats;
namespace
{
const void* GetExtension(const clap_host*, const char*) { return nullptr; }
void Request(const clap_host*) {}
void Check(bool pass, const char* message)
{
    std::printf("%s %s\n", pass ? "ok" : "FAIL", message);
    if (!pass) std::exit(1);
}
template<class F> bool WaitFor(BeatsPlugin& plugin, F ready)
{
    for (int i = 0; i < 1000; ++i)
    {
        plugin.OnMainThread();
        if (ready()) return true;
        Sleep(4);
    }
    std::fprintf(stderr, "Plugin status: %s\n", plugin.Status().c_str());
    return false;
}
float Process(Engine& engine)
{
    float l[512]{}, r[512]{};
    engine.BeginBlock(512, 120);
    engine.RenderVoices(0, 512);
    engine.EndBlock(l, r, 512, FxSettings{}, 120);
    float peak = 0;
    for (auto s : l) peak = std::max(peak, std::abs(s));
    return peak;
}
} // namespace

int main()
{
    Check(std::getenv("SCBEATS_ORANGATOR_DIR") != nullptr, "isolated sample directory");
    clap_host host{};
    host.clap_version = CLAP_VERSION;
    host.name = "scbeats_orangator_test";
    host.vendor = "sample.cloud";
    host.url = "";
    host.version = "1";
    host.get_extension = GetExtension;
    host.request_restart = host.request_process = host.request_callback = Request;
    const auto start = [&] {
        const auto* p = BeatsPlugin::Create(&host);
        Check(p && p->init(p) && p->activate(p, 48000, 1, 512), "plugin ready");
        return p;
    };
    const auto stop = [](const clap_plugin* p) { p->deactivate(p); p->destroy(p); };
    const auto* p = start();
    auto& b = *static_cast<BeatsPlugin*>(p->plugin_data);
    HWND parent = CreateWindowExW(0, L"STATIC", L"Beats", WS_POPUP, 0, 0, 1280, 760, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    Check(parent != nullptr, "test host");
    OrangatorWindow w;
    constexpr int pad = 19;
    b.EditPad(pad, [](Pad& q) { q.note = 44; q.gainDb = -4; });
    Check(w.Open(b, parent, pad), "embed at B04");
    w.Resize(1100, 720);
    w.Tick();
    w.Close();
    Check(!b.Kit().pads[pad].HasSound(), "cancel leaves target unchanged");
    Check(w.Open(b, parent, pad) && w.RequestApply(), "send to B04");
    Check(WaitFor(b, [&] { w.Tick(); return !w.Active() && b.Kit().pads[pad].HasSound(); }), "sample assigned");
    const auto id = b.Kit().pads[pad].assetId;
    Check(b.LocalFilePads() == 1 && b.Kit().pads[pad].note == 44 && b.Kit().pads[pad].gainDb == -4, "target and pad controls");
    const auto rendered = b.Sound(id);
    Check(rendered && rendered->Frames() && rendered->Channels() == 2, "planar stereo");
    const auto info = *b.Info(id);
    std::string err;
    const auto file = DecodeAudioFile(id.substr(5), err, true);
    Check(file && file->channels == rendered->channels, "lossless WAV");
    const auto recovered = OrangatorWindow::Restore(info, err);
    Check(recovered && recovered->channels == rendered->channels, "patch reproduces the render");
    auto& engine = b.GetEngine();
    float peak = 0;
    for (int n = 0; n < 16; ++n) peak = std::max(peak, Process(engine));
    Check(peak > 0.0001f, "pad plays through Beats");
    b.Undo();
    Check(!b.Kit().pads[pad].HasSound(), "undo send");
    b.Redo();
    Check(b.Kit().pads[pad].assetId == id, "redo send");
    std::string state;
    Check(b.StateSaveToString(state) && state.find("orangator") != std::string::npos, "host state contains source");
    Check(w.Open(b, parent, pad), "reopen");
    b.NewKit();
    w.Tick();
    Check(!w.Active() && b.LocalFilePads() == 0, "changed kit cancels editor");
    b.AssignOrangator(pad, rendered, info);
    b.NewKit();
    Check(WaitFor(b, [&] { return b.Status().find("Pad changed") != std::string::npos; }) && b.LocalFilePads() == 0, "late result ignored");
    stop(p);

    const auto* p2 = start();
    auto& b2 = *static_cast<BeatsPlugin*>(p2->plugin_data);
    Check(b2.StateLoadFromString(state), "restore session");
    Check(WaitFor(b2, [&] { return b2.Sound(id) != nullptr; }) && b2.Sound(id)->channels == rendered->channels, "reload WAV");
    Check(b2.Info(id) && b2.Info(id)->orangatorPatch == info.orangatorPatch, "source round trip");
    b2.EditPad(pad, [](Pad& q) { q.start = .2f; q.end = .8f; });
    Check(w.Open(b2, parent, pad) && w.RequestApply(), "edit saved patch");
    Check(WaitFor(b2, [&] { w.Tick(); return !w.Active() && b2.Status().find("Orangator: ") == 0; }) &&
          b2.Kit().pads[pad].assetId == id, "identical patch reuses the file");
    Check(b2.Kit().pads[pad].start == .2f && b2.Kit().pads[pad].end == .8f, "unchanged render keeps trim");
    b2.Undo();
    Check(b2.Kit().pads[pad].start == 0, "unchanged render does not add an undo step");
    stop(p2);

    // Simulate a moved project, without modifying the original file.
    auto j = nlohmann::json::parse(state);
    const auto missing = id + ".absent.wav";
    j["sounds"][missing] = j["sounds"].at(id);
    j["sounds"].erase(id);
    auto kit = KitFromJson(j["kit"]);
    kit.pads[pad].assetId = missing;
    j["kit"] = KitToJson(kit, false);
    const auto* p3 = start();
    auto& b3 = *static_cast<BeatsPlugin*>(p3->plugin_data);
    Check(b3.StateLoadFromString(j.dump()) && WaitFor(b3, [&] { return b3.Sound(missing) != nullptr; }) &&
          b3.Sound(missing)->channels == rendered->channels, "recover detached WAV on worker");
    stop(p3);
    DestroyWindow(parent);

    Engine audition;
    audition.Prepare(48000, 512);
    auto tone = std::make_shared<AudioBuffer>();
    tone->channels = {{0.5f, -0.5f, 0.25f, -0.25f}};
    auto program = std::make_unique<Program>();
    program->audition = tone;
    program->auditionSerial = 1;
    audition.Publish(std::move(program));
    audition.PlayAudition(1, true);
    Check(Process(audition) > 0 && audition.AuditionSounding(), "loop survives end of buffer");
    audition.PauseAudition(true);
    Check(Process(audition) == 0, "pause");
    audition.PauseAudition(false);
    Check(Process(audition) > 0, "resume");
    audition.PauseAudition(true);
    audition.StopAudition();
    Process(audition);
    Check(!audition.AuditionSounding(), "stop while paused");
}
