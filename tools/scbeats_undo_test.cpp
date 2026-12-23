// Undo and redo of the kit (BeatsPlugin::Undo / Redo), without the editor and without sounds, so it
// needs no network: pad edits, merged edits, the tempo, the master volume, the step limit, a new kit.
// Registered with ctest.

#include "beats_plugin.h"

#include <cstdio>
#include <cstdlib>

using namespace scbeats;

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
} // namespace

int main()
{
    clap_host host{};
    host.clap_version = CLAP_VERSION;
    host.name = "scbeats_undo_test";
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
    auto gain = [&](int pad) { return b.Kit().pads[size_t(pad)].gainDb; };

    Check(!b.CanUndo() && !b.CanRedo(), "a new kit has no history");

    // one knob drag = one step
    b.EditPad(0, [](Pad& q) { q.gainDb = -3; });
    b.EditPad(0, [](Pad& q) { q.gainDb = -6; });
    b.EditPad(0, [](Pad& q) { q.gainDb = -6; }); // no change: nothing recorded
    Check(b.CanUndo() && gain(0) == -6, "a pad edit can be undone");
    b.Undo();
    Check(gain(0) == 0 && !b.CanUndo() && b.CanRedo(), "quick edits of one pad are one step");
    b.Redo();
    Check(gain(0) == -6 && b.CanUndo() && !b.CanRedo(), "redo brings the edit back");

    // another pad is another step; undo shows the pad it changed, in its bank
    b.Select(3);
    b.EditPad(20, [](Pad& q) { q.note = 60; });
    b.Undo();
    Check(b.Kit().pads[20].note != 60 && b.Bank() == 1 && b.SelectedIndex() == 4, "undo selects the pad it changed (B05)");
    Check(gain(0) == -6, "and leaves the step before it");
    Check(b.Status().find("B05") != std::string::npos, "the status line says which pad");

    // a new edit drops what could be redone
    b.EditPad(1, [](Pad& q) { q.pan = 0.5f; }, true);
    Check(!b.CanRedo(), "a new edit clears redo");

    // a step that does not merge, right after one that would
    b.EditPad(1, [](Pad& q) { q.pan = -0.5f; }, true);
    b.Undo();
    Check(b.Kit().pads[1].pan == 0.5f, "newStep makes its own step");

    // tempo
    const double bpm0 = b.KitBpm();
    b.SetKitBpm(97);
    b.Undo();
    Check(b.KitBpm() == bpm0, "the tempo is undone");
    b.Redo();
    Check(b.KitBpm() == 97, "and redone");

    // master volume (the parameter follows)
    const double vol0 = b.ParamValue(kParamVolume);
    b.SetVolumeFromUi(0.3, false);
    b.SetVolumeFromUi(0.25, true);
    b.Undo();
    Check(std::abs(b.ParamValue(kParamVolume) - vol0) < 1e-6, "the master volume is undone, the drag as one step");
    b.Redo();
    Check(std::abs(b.ParamValue(kParamVolume) - 0.25) < 1e-6, "and redone");
    // a pad step leaves the volume where it is now
    b.EditPad(2, [](Pad& q) { q.tune = 2; }, true);
    b.SetVolumeFromUi(0.6, true);
    b.Undo(); // the volume
    b.Undo(); // the pad
    Check(std::abs(b.ParamValue(kParamVolume) - 0.25) < 1e-6 && b.Kit().pads[2].tune == 0, "pad and volume steps apart");

    // moving pads
    b.EditPad(6, [](Pad& q) { q.decay = 1.5f; }, true);
    b.MovePad(6, 7, true);
    Check(b.Kit().pads[7].decay == 1.5f, "copy a pad");
    b.Undo();
    Check(b.Kit().pads[7].decay != 1.5f && b.Kit().pads[6].decay == 1.5f, "the copy is undone");

    // the limit
    for (int i = 0; i < 150; ++i) b.EditPad(10, [i](Pad& q) { q.gainDb = -float(i % 40) - 1; }, true);
    int steps = 0;
    while (b.CanUndo())
    {
        b.Undo();
        ++steps;
    }
    Check(steps == int(BeatsPlugin::kUndoSteps), "at most 100 steps");

    // another kit starts its own history
    b.EditPad(0, [](Pad& q) { q.gainDb = -1; }, true);
    b.NewKit();
    Check(!b.CanUndo() && !b.CanRedo(), "a new kit clears the history");

    p->destroy(p);
    std::printf(g_failed ? "%d failed\n" : "all passed\n", g_failed);
    return g_failed ? 1 : 0;
}
