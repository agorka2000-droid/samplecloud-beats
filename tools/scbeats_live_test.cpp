// Live: pads that start, repeat and stop on the grid (engine_live.cpp), and its fields in the kit's
// JSON. Plays the engine alone, in blocks of odd sizes, and looks at where the clicks fall. Without
// network; registered with ctest.

#include "beats_plugin.h"
#include "engine.h"
#include "render_queue.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

using namespace scbeats;

namespace
{
int g_failed = 0;
void Check(bool ok, const std::string& what)
{
    std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what.c_str());
    if (!ok) ++g_failed;
}

constexpr double kRate = 48000, kBpm = 120; // a beat is 24000 frames, a bar 96000
constexpr double kBeat = 24000;

/// A click at its start (one per sound: its level says whose it is), then a quiet constant to its end.
AudioPtr Click(double seconds, float level, double rate = kRate)
{
    auto b = std::make_shared<AudioBuffer>();
    b->sampleRate = rate;
    b->channels.assign(1, std::vector<float>(size_t(std::llround(seconds * rate)), 0.001f));
    for (size_t i = 0; i < 400; ++i) b->channels[0][i] = level;
    return b;
}

struct Rig
{
    Engine engine;
    KitData kit = EmptyKit();
    std::array<AudioPtr, kPads> sounds;
    std::array<double, kPads> bpm{};
    std::array<AudioPtr, kPads> rendered; ///< what plays instead of the sound
    bool waits = false;                   ///< the renders are not ready
    std::vector<float> out;
    SongGrid song;
    bool songMoves = true;
    size_t block = 0;

    Rig()
    {
        kit.live = true;
        engine.Prepare(kRate, 1024);
    }
    /// A loop of the kit's tempo on a pad, `beats` long (times stretch, as a file that is not exact).
    void Loop(int pad, double beats, float level, double stretch = 1)
    {
        sounds[size_t(pad)] = Click(beats * 60 / kBpm * stretch, level);
        bpm[size_t(pad)] = kBpm;
        kit.pads[size_t(pad)].assetId = "file:" + std::to_string(pad);
    }
    void Publish()
    {
        auto p = std::make_unique<Program>();
        p->live = kit.live;
        for (int i = 0; i < kPads; ++i)
        {
            const size_t k = size_t(i);
            SoundInfo info;
            info.bpm = bpm[k];
            p->pads[k] = kit.pads[k];
            p->play[k] = p->base[k] = sounds[k];
            if (rendered[k]) p->play[k] = rendered[k];
            p->fits[k] = !waits;
            p->soundBpm[k] = bpm[k];
            p->liveStep[k] = LiveStepOf(kit, i, &info);
            p->liveLoop[k] = p->liveStep[k] != LiveStep::Off && IsLoopPad(kit.pads[k], &info);
            if (p->liveLoop[k] && sounds[k])
                p->liveBeats[k] = LiveLoopBeats(double(sounds[k]->Frames()) / sounds[k]->sampleRate, bpm[k]);
        }
        engine.Publish(std::move(p));
    }
    /// Plays up to this beat since the start of the test, in blocks of changing size.
    void To(double beat)
    {
        static const uint32_t sizes[] = {512, 64, 1024, 333, 480, 7, 941};
        const size_t end = size_t(std::llround(beat * kBeat));
        FxSettings fx;
        fx.volume = 1;
        std::vector<float> l(1024), r(1024);
        while (out.size() < end)
        {
            const uint32_t n = uint32_t(std::min<size_t>(sizes[block++ % 7], end - out.size()));
            engine.BeginBlock(n, kBpm, song);
            engine.RenderVoices(0, n);
            engine.EndBlock(l.data(), r.data(), n, fx, kBpm);
            out.insert(out.end(), l.begin(), l.begin() + n);
            if (song.running && songMoves) song.beat += n / kBeat;
        }
        engine.CollectGarbage();
    }
    /// Beats at which a click between the two levels (of the sound) begins.
    std::vector<double> Clicks(float low = 0.02f, float high = 2) const
    {
        std::vector<double> at;
        for (size_t i = 0; i < out.size(); ++i)
            if (std::fabs(out[i]) > 0.02f)
            {
                float top = 0;
                for (size_t k = i; k < std::min(out.size(), i + 300); ++k) top = std::max(top, std::fabs(out[k]));
                top *= float(std::sqrt(2.0)); // a mono sound in the middle
                if (top >= low && top < high) at.push_back(double(i) / kBeat);
                i += 600;
            }
        return at;
    }
};

std::string Text(const std::vector<double>& v)
{
    std::string s;
    for (double x : v)
    {
        char b[24];
        std::snprintf(b, sizeof b, "%s%.3f", s.empty() ? "" : " ", x);
        s += b;
    }
    return "[" + s + "]";
}

/// Within 2 ms (the attack takes one until the click is loud enough to be seen).
void At(const std::vector<double>& got, const std::vector<double>& want, const std::string& what)
{
    bool ok = got.size() == want.size();
    for (size_t i = 0; ok && i < got.size(); ++i) ok = std::fabs(got[i] - want[i]) < 0.004; // beats, 2 ms
    Check(ok, what + (ok ? "" : ": " + Text(got) + ", not " + Text(want)));
}
} // namespace

/// A loop started before its render is ready is on the beat as soon as there is one.
void TestFollow()
{
    const auto beats = [](double beat) {
        auto b = std::make_shared<AudioBuffer>();
        b->sampleRate = kRate;
        b->channels.assign(1, std::vector<float>(size_t(beat * 16), 0.001f));
        for (int k = 0; k < 16; ++k)
            for (size_t i = 0; i < 400; ++i) b->channels[0][size_t(k * beat) + i] = 0.3f;
        return b;
    };
    Rig t;
    t.Loop(0, 16, 0.3f);
    t.rendered[0] = beats(kBeat * 0.8); // too fast, as the sound itself
    t.waits = true;
    t.Publish();
    t.To(1);
    t.engine.PadDown(0, 127);
    t.To(3.3);
    t.rendered[0] = beats(kBeat);
    t.waits = false;
    t.Publish();
    t.To(18.5);
    std::vector<double> want{1, 1.8, 2.6};
    for (int k = 4; k <= 18; ++k) want.push_back(k);
    At(t.Clicks(), want, "a loop whose render comes late goes on with it on the beat, and repeats on it");
}

/// Changes one after another, faster than the loops are rendered: those of the last one all come.
void TestQueue()
{
    AudioPtr sound = Click(6, 0.3f);
    RenderQueue queue;
    LoopRender render;
    render.mode = SyncMode::Stretch;
    for (int change = 0; change < 6; ++change)
    {
        std::vector<RenderQueue::Job> jobs;
        for (int i = 0; i < 5; ++i)
        {
            render.scale = 1.1 + 0.01 * i + (i < 3 ? 0 : 0.1 * change); // three stay as they were
            jobs.push_back({RenderKey(std::to_string(i), render), std::to_string(i), render, sound});
        }
        queue.Want(jobs, {});
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    std::vector<std::string> got;
    for (int i = 0; i < 2000 && std::count(got.begin(), got.end(), RenderKey("4", render)) == 0; ++i)
    {
        for (auto& d : queue.Take())
            if (d.audio) got.push_back(d.key);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    bool all = true;
    for (int i = 0; i < 5; ++i)
    {
        render.scale = 1.1 + 0.01 * i + (i < 3 ? 0 : 0.5);
        all = all && std::count(got.begin(), got.end(), RenderKey(std::to_string(i), render)) >= 1;
    }
    Check(all, "changes in a row: every loop of the last one is rendered (" + std::to_string(got.size()) + " in all)");
}

/// Loops that a hit starts and the next one stops, and the pads that stop: without Live.
/// A loop hit near the end of one that plays waits for that one's next time round, not for a bar more.
void TestJoin()
{
    Rig t;
    t.Loop(0, 16, 0.2f);
    t.Loop(1, 16, 0.5f);
    t.Publish();
    t.To(1);
    t.engine.NoteOn(t.kit.pads[0].note, 127);
    t.To(1 + 15.4);
    Check(t.engine.LiveBar() == 4 && std::fabs(t.engine.LiveInBar() - 3.4f) < 0.1f, "the time shown: bar 4, in its last beat");
    t.engine.NoteOn(t.kit.pads[1].note, 127);
    t.To(1 + 15.5);
    Check(t.engine.Live(1) == LiveState::Waiting && t.engine.LiveLeft(1) < 0.7f, "a loop hit at the end of a four bar one waits for the rest of it only");
    t.To(1 + 20);
    const auto at = t.Clicks(0.4f);
    Check(at.size() == 1 && std::fabs(at[0] - 17) < 0.004, "and begins where that one begins again: " + Text(at));
    // with the tempo a catalog had for a 100 BPM loop it was 13 beats, off every bar
    Check(LiveLoopBeats(9.6, 82) == 13 && LiveLoopBeats(9.6, LoopTempo("Salsa piano montuno, 100 BPM", "loop", 82, 9600)) == 16, "a wrong tempo in the catalog does not take it off the bars");
}

void TestLatch()
{
    Rig t;
    t.kit.live = false;
    for (int i = 0; i < 4; ++i)
    {
        t.Loop(i, 4, 0.2f);
        t.kit.pads[size_t(i)].mode = PadMode::Loop;
        t.kit.pads[size_t(i)].latch = i != 3;
        t.kit.pads[size_t(i)].choke = i < 2 ? 1 : 0;
    }
    t.kit.pads[4].stop = StopPad::Group;
    t.kit.pads[4].choke = 1;
    t.kit.pads[5].stop = StopPad::All;
    t.Publish();
    double at = 0.1;
    t.To(at);
    auto On = [&](int pad) { t.To(at += 0.5); return t.engine.Playhead(pad) >= 0; };
    auto Tap = [&](int pad) {
        t.engine.NoteOn(t.kit.pads[size_t(pad)].note, 127);
        t.To(at += 0.1);
        t.engine.NoteOff(t.kit.pads[size_t(pad)].note);
    };
    Tap(0);
    at += 9;
    Check(On(0), "latch: a tap starts the loop, it goes round when let go");
    Tap(0);
    Check(!On(0), "latch: the next tap stops it");
    Tap(0);
    Tap(1);
    Check(On(1) && !On(0), "latch: the next loop of a choke group takes over");
    Tap(2);
    Tap(4);
    Check(!On(1) && On(2), "a Stop pad stops its group only");
    Tap(0);
    Tap(5);
    Check(!On(0) && !On(2), "a Stop pad for everything");
    Tap(3);
    Check(!On(3), "not latched: it plays while held");
    Tap(2);
    t.kit.pads[2].mode = PadMode::OneShot;
    t.Publish();
    Tap(2);
    Check(!On(2), "one that became a one shot while it played can still be stopped");
    t.engine.PadDown(0, 127, 7);
    t.To(at += 0.2);
    t.engine.PadUp(0, 7);
    Check(!On(0), "a pattern's numbered hit ends as written");

    const auto j = KitToJson(t.kit, false);
    const KitData back = KitFromJson(j);
    Check(back.pads[0].latch && !back.pads[3].latch && back.pads[4].stop == StopPad::Group && back.pads[5].stop == StopPad::All && back.pads[6].stop == StopPad::None, "kept in the kit");
    Check(!j["banks"][0]["pads"][6].contains("latch") && !j["banks"][0]["pads"][6].contains("stop"), "and left out where unused");
    Pad p = t.kit.pads[5];
    SetSound(p, "file:x");
    Check(p.stop == StopPad::None, "a sound put on a Stop pad makes it a pad again");
}

int main()
{
    TestJoin();
    TestFollow();
    TestQueue();
    TestLatch();
    {
        Rig t;
        t.Loop(0, 4, 0.3f);
        t.Loop(1, 4, 0.6f);
        t.Publish();
        t.To(0.7);
        t.engine.PadDown(0, 127);
        t.To(1.0);
        t.engine.PadUp(0);
        Check(t.engine.Live(0) == LiveState::Playing, "no song: the first loop plays at once, and on when let go");
        t.To(2.9);
        t.engine.PadDown(1, 127);
        t.To(3.0);
        Check(t.engine.Live(1) == LiveState::Waiting && std::fabs(t.engine.LiveLeft(1) - 1.7f) < 0.01f, "the second one waits, 1.7 beats");
        t.To(13);
        t.engine.PadDown(0, 127); // stops at 16.7
        t.To(13.5);
        Check(t.engine.Live(0) == LiveState::Stopping, "pressed again: it is to stop");
        t.To(22);
        Check(t.engine.Live(0) == LiveState::None && t.engine.Live(1) == LiveState::Playing, "and has stopped, the other plays on");
        // together they are 0.9 loud
        At(t.Clicks(0.2f, 0.4f), {0.7}, "the first loop alone for a bar");
        At(t.Clicks(0.8f, 1.0f), {4.7, 8.7, 12.7}, "then both on the same beat, each bar");
        At(t.Clicks(0.5f, 0.7f), {16.7, 20.7}, "then the second alone");
        t.engine.StopAll();
        t.To(23.3);
        t.out.clear(); // beats from 0 again; the engine's own grid is over
        t.engine.PadDown(0, 127);
        t.To(1);
        At(t.Clicks(), {0}, "after all stopped the next one starts a grid of its own");
    }
    {
        Rig t;
        t.Loop(0, 4, 0.3f);
        t.Publish();
        t.engine.PadDown(0, 127);
        t.To(1);
        t.Loop(1, 4, 0.6f);
        t.Publish();
        t.engine.PadDown(1, 127);
        t.To(2);
        t.engine.PadDown(1, 127);
        t.To(5);
        At(t.Clicks(0.5f), {}, "pressed again while it waits: it does not start");
        t.engine.PadDown(0, 127);
        t.To(6);
        t.engine.PadDown(0, 127);
        t.To(9);
        At(t.Clicks(), {0, 4, 8}, "pressed again while it waits to stop: it plays on");
    }
    {
        // the song runs, from beat 2.5; steps of 2 bars and of 1/8
        Rig t;
        t.song = {true, 2.5, 4, 0};
        t.Loop(0, 4, 0.3f);
        t.Loop(1, 1, 0.6f);
        t.kit.pads[0].liveStart = LiveStep::Bar2;
        t.kit.pads[1].liveStart = LiveStep::Eighth;
        t.Publish();
        t.engine.PadDown(0, 127);
        t.To(0.2);
        t.engine.PadDown(1, 127);
        t.To(1.2);
        t.engine.PadDown(1, 127); // stops at 4.0 of the song = 1.5
        t.To(10);
        At(t.Clicks(0.5f), {0.5}, "the song's 1/8: starts at its next eighth");
        At(t.Clicks(0.2f, 0.4f), {5.5, 9.5}, "every 2 bars: starts at the song's bar 3 (beat 8)");
        t.song.running = false;
        t.To(10.5);
        Check(t.engine.Live(0) == LiveState::None, "the song stops: so do the loops");
    }
    {
        // 3/4, and a bar line that is not at 0
        Rig t;
        t.song = {true, 0, 3, 1};
        t.Loop(0, 3, 0.5f);
        t.Publish();
        t.To(0.5);
        t.engine.PadDown(0, 127);
        t.To(5);
        At(t.Clicks(), {1, 4}, "3/4: on its bar lines");
    }
    {
        // files that are not exactly a bar: 20 ms too long, 20 ms too short
        for (const double off : {0.01, -0.01})
        {
            Rig t;
            t.Loop(0, 4, 0.5f, 1 + off);
            t.Publish();
            t.engine.PadDown(0, 127);
            t.To(41);
            At(t.Clicks(), {0, 4, 8, 12, 16, 20, 24, 28, 32, 36, 40}, off > 0 ? "a loop 1% too long stays on the bar" : "and one 1% too short");
        }
    }
    {
        // late and early
        Rig t;
        t.song = {true, 0, 4, 0};
        t.Loop(0, 4, 0.5f);
        t.Publish();
        t.To(4.04); // 20 ms after the bar line
        t.engine.PadDown(0, 127);
        t.To(9);
        At(t.Clicks(), {8}, "20 ms late: in at once without its first 20 ms, then on the bar");
        float soon = 0;
        for (size_t i = size_t(4.1 * kBeat); i < size_t(4.2 * kBeat); ++i) soon = std::max(soon, std::fabs(t.out[i]));
        Check(soon > 0.0005f, "it does sound from there");
    }
    {
        // 50 ms late: for the next bar, unless more is allowed
        for (const bool more : {false, true})
        {
            Rig t;
            t.song = {true, 0, 4, 0};
            t.Loop(0, 4, 0.5f);
            t.Publish();
            if (more) t.engine.SetLiveLate(0.06);
            t.To(4.1);
            t.engine.PadDown(0, 127);
            t.To(4.2);
            Check(t.engine.Live(0) == (more ? LiveState::Playing : LiveState::Waiting), more ? "50 ms late, with 60 allowed: plays" : "50 ms late: waits");
        }
    }
    {
        // the song starts while a loop plays, half a bar off
        Rig t;
        t.Loop(0, 4, 0.5f);
        t.Publish();
        t.engine.PadDown(0, 127);
        t.To(5);
        t.song = {true, 3, 4, 0};
        t.To(11);
        At(t.Clicks(), {0, 4, 6, 10}, "the song starts: the loop moves to its bars");
        // and jumps back from beat 9 to 0, a bar line
        t.song.beat -= 9;
        t.To(16);
        At(t.Clicks(), {0, 4, 6, 10, 11, 15}, "the song jumps: the loop is on its bars again");
    }
    {
        // choke: one of a group at a time, over at the bar; the last one pressed wins
        Rig t;
        for (int i = 0; i < 3; ++i)
        {
            t.Loop(i, 1, 0.2f * float(i + 1));
            t.kit.pads[size_t(i)].choke = 1;
        }
        t.Publish();
        t.engine.PadDown(0, 127);
        t.To(1.5);
        t.engine.PadDown(1, 127);
        t.To(2.5);
        t.engine.PadDown(2, 127);
        t.To(6.5);
        At(t.Clicks(0.15f, 0.3f), {0, 1, 2, 3}, "choke: the first plays until the bar");
        At(t.Clicks(0.35f, 0.5f), {}, "the second was pressed, but");
        At(t.Clicks(0.55f, 0.8f), {4, 5, 6}, "the last one pressed takes over");
        Check(t.engine.Live(0) == LiveState::None && t.engine.Live(1) == LiveState::None && t.engine.Live(2) == LiveState::Playing, "and only it plays");
    }
    {
        // gate: while held; a drum hit plays at once
        Rig t;
        t.Loop(0, 1, 0.3f);
        t.kit.pads[0].mode = PadMode::Gate;
        t.Loop(1, 0.5, 0.6f);
        t.bpm[1] = 0;
        t.Publish();
        t.engine.PadDown(0, 127);
        t.To(2.5);
        t.engine.PadDown(1, 127);
        t.To(3.2);
        t.engine.PadUp(0);
        t.To(7);
        At(t.Clicks(0.2f, 0.4f), {0, 1, 2, 3}, "gate: until the bar after it was let go");
        At(t.Clicks(0.5f, 0.7f), {2.5}, "a sound that is no loop plays at once");
        t.kit.pads[1].liveStart = LiveStep::Quarter;
        t.kit.pads[0].mode = PadMode::Mono;
        t.Publish();
        t.engine.PadDown(0, 127); // a new grid at 7
        t.To(7.3);
        t.engine.PadDown(1, 127);
        t.To(9.5);
        const auto hits = t.Clicks(0.8f, 1.0f); // together with the loop's second time round
        At(hits, {8}, "unless the pad has a step: on the next beat, once");
    }
    {
        // another sound while it plays: from the next time round; Live off stops it
        Rig t;
        t.Loop(0, 4, 0.3f);
        t.Publish();
        t.engine.PadDown(0, 127);
        t.To(2);
        t.Loop(0, 2, 0.6f);
        t.Publish();
        t.To(7);
        At(t.Clicks(), {0, 4, 6}, "another sound takes over at the repeat, with its own length");
        t.kit.live = false;
        t.Publish();
        t.To(10);
        At(t.Clicks(), {0, 4, 6}, "Live off: it stops");
        t.engine.PadDown(0, 127);
        t.To(10.2);
        Check(t.Clicks().size() == 4, "and the pad plays at once again");
    }
    {
        // tuned up an octave it ends early: silent until the bar, not out of time
        Rig t;
        t.Loop(0, 4, 0.5f);
        t.kit.pads[0].tune = 12;
        t.Publish();
        t.engine.PadDown(0, 127);
        t.To(9);
        At(t.Clicks(), {0, 4, 8}, "a tuned loop still repeats on the bar");
    }
    // the length on the grid
    Check(LiveLoopBeats(2.05, 120) == 4 && LiveLoopBeats(1.95, 120) == 4, "about a bar is a bar");
    Check(LiveLoopBeats(0.75, 120) == 1.5 && LiveLoopBeats(0.01, 120) == 0.25, "parts of a beat");
    Check(LiveLoopBeats(2, 0) == 0, "no tempo, no length");

    // the kit's JSON
    {
        const auto plain = KitToJson(EmptyKit(), false);
        Check(!plain.contains("live") && !plain.contains("live_start") && !plain["banks"][0]["pads"][0].contains("live_start"),
              "a kit without Live is written as before");
        KitData k = EmptyKit();
        k.live = true;
        k.liveStart = LiveStep::Bar4;
        k.pads[17].liveStart = LiveStep::Eighth;
        k.pads[18].liveStart = LiveStep::Off;
        const auto j = KitToJson(k, false);
        Check(j["live"] == true && j["live_start"] == "4" && j["banks"][1]["pads"][1]["live_start"] == "1/8", "the fields of Live");
        const KitData back = KitFromJson(j);
        Check(back.live && back.liveStart == LiveStep::Bar4 && back.pads[17].liveStart == LiveStep::Eighth && back.pads[18].liveStart == LiveStep::Off &&
                  KitToJson(back, false) == j,
              "and read again");
        auto odd = j;
        odd["live_start"] = "off";
        odd["banks"][1]["pads"][1]["live_start"] = 3;
        Check(KitFromJson(odd).liveStart == LiveStep::Bar1 && KitFromJson(odd).pads[17].liveStart == LiveStep::Auto, "values that are none: the default");
        SoundInfo loop;
        loop.sampleType = "loop";
        k.pads[0].assetId = "ast_1";
        Check(LiveStepOf(k, 0, &loop) == LiveStep::Bar4 && LiveStepOf(k, 0, nullptr) == LiveStep::Off, "auto: loops wait, other sounds do not");
        Check(LiveSync(k, 0, &loop) == SyncMode::Stretch && LiveSync(k, 0, nullptr) == SyncMode::Off, "a loop on the grid is fitted to the tempo");
        k.pads[0].end = 0.125f;
        Check(LiveStepOf(k, 0, &loop) == LiveStep::Off && LiveSync(k, 0, &loop) == SyncMode::Off, "a piece of a loop is a hit: at once, once, at its own speed");
        k.pads[0].mode = PadMode::Loop;
        Check(LiveStepOf(k, 0, &loop) == LiveStep::Bar4, "unless its mode is Loop");
        k.pads[0].mode = PadMode::OneShot, k.pads[0].end = 1;
        k.live = false;
        Check(LiveStepOf(k, 17, &loop) == LiveStep::Off && LiveSync(k, 0, &loop) == SyncMode::Off, "nothing of it without Live");
    }
    std::printf(g_failed ? "%d failed\n" : "all passed\n", g_failed);
    return g_failed ? 1 : 0;
}
