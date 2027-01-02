// The kit's data and what its pads play: site kits survive opening and saving, and loops from the
// Loop Mixer (shift, feel) come out in the right key and tempo.
// With arguments (in.wav out.wav scale semitones) it fits a loop instead, to compare with the site.

#include "audio_file.h"
#include "kit.h"
#include "loop_render.h"
#include "stretch.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

using namespace scbeats;
using nlohmann::json;

namespace
{
int g_failed = 0, g_checks = 0;
void Check(bool ok, const char* what)
{
    ++g_checks;
    if (!ok) ++g_failed;
    std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
}

constexpr double kPi = 3.14159265358979323846;
constexpr int kRate = 44100;

AudioBuffer Tone(double hz, double seconds)
{
    AudioBuffer b;
    b.sampleRate = kRate;
    b.channels.assign(2, std::vector<float>(size_t(seconds * kRate)));
    for (size_t i = 0; i < b.Frames(); ++i) b.channels[0][i] = b.channels[1][i] = 0.5f * float(std::sin(2 * kPi * hz * double(i) / kRate));
    return b;
}

/// Decaying noise on every beat.
AudioBuffer Beat(double bpm, int beats)
{
    AudioBuffer b;
    b.sampleRate = kRate;
    b.channels.assign(1, std::vector<float>(size_t(std::lround(kRate * 60 * beats / bpm))));
    auto& x = b.channels[0];
    uint32_t seed = 1;
    for (int k = 0; k < beats; ++k)
    {
        const size_t at = size_t(std::lround(k * 60 * kRate / bpm));
        for (size_t i = 0; i < size_t(kRate * 0.15) && at + i < x.size(); ++i)
        {
            seed = seed * 16807u % 2147483647u;
            x[at + i] = 0.8f * float((double(seed) / 2147483647.0 * 2 - 1) * std::exp(-double(i) / (kRate * 0.02)));
        }
    }
    return b;
}

/// The level at a frequency: a Hann-windowed DFT bin in the middle of the sound.
double Level(const std::vector<float>& x, double hz)
{
    const size_t n = 32768, from = (x.size() - n) / 2;
    double re = 0, im = 0;
    for (size_t i = 0; i < n; ++i)
    {
        const double w = (0.5 - 0.5 * std::cos(2 * kPi * double(i) / double(n))) * x[from + i], a = 2 * kPi * hz * double(i) / kRate;
        re += w * std::cos(a);
        im -= w * std::sin(a);
    }
    return std::sqrt(re * re + im * im) / (double(n) / 4);
}

/// The strongest frequency within a semitone of hz.
double Pitch(const std::vector<float>& x, double hz)
{
    double best = 0, at = 0;
    for (double c = -100; c <= 100; c += 2)
        if (const double f = hz * std::pow(2, c / 1200), l = Level(x, f); l > best) best = l, at = f;
    return at;
}

/// Where hits start: a tenth of the peak after 50 ms of less.
std::vector<size_t> Hits(const std::vector<float>& x)
{
    std::vector<size_t> out;
    size_t quiet = kRate;
    for (size_t i = 0; i < x.size(); ++i)
        if (std::fabs(x[i]) > 0.08f)
        {
            if (quiet > size_t(kRate * 0.05)) out.push_back(i);
            quiet = 0;
        }
        else
            ++quiet;
    return out;
}

/// A kit as the site stores it, with a Loop Mixer pad, a pattern and a field nobody knows yet.
json SiteKit()
{
    json j = KitToJson(EmptyKit(), true);
    json& a1 = j["banks"][0]["pads"][0];
    a1["asset_id"] = "ast_01ABCDEFGHJKMNPQRSTVWXYZ01";
    a1["sync"] = "stretch";
    a1["shift"] = -5;
    a1["feel"] = 0.5;
    j["bpm"] = 140;
    j["effects"] = {{"reverb", 0.3}};
    json row = json::array();
    for (int i = 0; i < 48; ++i) row.push_back(i % 16 ? 0 : 100);
    row[47] = 1; // past the length: hidden, not gone
    j["seq"] = {{"length", 32}, {"swing", 66}, {"steps", {{"0:0", row}, {"3:15", {0, 0, 127}}}}, {"later", true}};
    return j;
}
} // namespace

int main(int argc, char** argv)
{
    if (argc == 5)
    {
        std::string error;
        const AudioPtr in = DecodeAudioFile(argv[1], error);
        const AudioPtr out = in ? FitLoop(*in, std::atof(argv[3]), std::atoi(argv[4])) : nullptr;
        if (!out || !WriteWavFloat(argv[2], *out)) return std::printf("%s\n", error.c_str()), 1;
        return 0;
    }

    {
        MusicalKey a, b;
        Check(ParseKey("Em", a) && a.tonic == 4 && a.minor && ParseKey("Bb", b) && b.tonic == 10 && !b.minor, "keys are read");
        Check(!ParseKey("", a) && !ParseKey("H", a) && !ParseKey("Cdim", a) && ParseKey("F# minor", a) && KeyName(a) == "F#m", "only keys");
        auto semis = [](const char* from, const char* to) {
            MusicalKey f, t;
            ParseKey(from, f), ParseKey(to, t);
            return SemitonesToKey(f, t);
        };
        Check(semis("Am", "C") == 0 && semis("Em", "Am") == 5 && semis("Am", "Em") == -5 && semis("C", "F#") == 6 && semis("Bm", "C") == -2, "the nearest way to a key");
        KitData k = EmptyKit();
        SoundInfo loop, hit;
        loop.sampleType = "loop", loop.bpm = 100, loop.key = "Am";
        hit.sampleType = "one_shot", hit.key = "C";
        k.pads[0].assetId = k.pads[1].assetId = "ast_01MAX9CKF4F8NR2P00D92VR90N";
        k.pads[0].sync = SyncMode::Slice, k.pads[0].tune = 3;
        Check(PadKey(k, 0, &loop, 100) == "Cm", "the key with the tuning");
        k.pads[0].autoKey = k.pads[1].autoKey = true;
        Check(PadAsPlayed(k, 0, &loop).tune == 3, "Auto without a key of the kit: as tuned");
        k.key = "Bm";
        const Pad l = PadAsPlayed(k, 0, &loop), h = PadAsPlayed(k, 1, &hit);
        Check(l.sync == SyncMode::Stretch && l.shift == 2 && l.tune == 0 && PadKey(k, 0, &loop, 100) == "Bm", "Auto: a loop is transposed at its length");
        Check(h.sync == SyncMode::Off && h.tune == 2 && PadKey(k, 1, &hit, 100) == "D", "Auto: a single sound is tuned");
        const KitData again = KitFromJson(KitToJson(k, false));
        Check(again.key == "Bm" && again.pads[0].autoKey && !again.pads[2].autoKey, "the key and Auto are kept");
        k.pads[0].autoKey = false, k.pads[0].tune = 0, k.pads[0].sync = SyncMode::Pitch;
        Check(PadKey(k, 0, &loop, 200) == "Am" && PadKey(k, 0, &loop, 103).empty(), "pitch sync moves the key too");
        Check(LoopTempo("Salsa piano montuno, 100 BPM", "loop", 82, 9600) == 100, "a tempo that gives no whole bars: the title's");
        {
            // a loop of 4 bars at 108 BPM in a kit of 91, tuned: as long as ever
            Pad t;
            AudioBuffer in;
            in.sampleRate = 48000;
            in.channels.assign(1, std::vector<float>(size_t(48000 * 960 / 108)));
            for (size_t i = 0; i < in.channels[0].size(); ++i) in.channels[0][i] = float(std::sin(double(i) * 0.03));
            bool kept = true;
            for (const SyncMode mode : {SyncMode::Stretch, SyncMode::Slice})
                for (const float tune : {0.0f, 2.0f, -5.0f, 0.5f})
                {
                    t.sync = mode, t.tune = tune;
                    const AudioPtr out = RenderLoop(in, LoopRenderFor(t, 108, 91));
                    const double bars = out ? double(out->Frames()) / 48000 / std::pow(2.0, tune / 12.0) * 91 / 240 : 0;
                    if (std::fabs(bars - 4) > 0.005) kept = false, std::printf("      %s %+.1f: %.3f bars\n", SyncKey(mode), double(tune), bars);
                }
            Check(kept, "Tune leaves a loop that follows the tempo its length");
        }
        Check(SnapToBar(0.3f, 0.25, 0, 1) == 0.25f && SnapToBar(0.9f, 0.25, 0, 1) == 1 && SnapToBar(0.6f, 0.25, 0, 0.45f) == 0.25f, "markers keep to the bar lines, within their bounds");
        Check(SnapToBar(0.97f, 0.249, 0, 1) == 1 && SnapToBar(0.3f, 0.2, 0.31f, 0.39f) == 0.3f && SnapToBar(0.3f, 0, 0, 1) == 0.3f, "the end is a line; without one nothing moves");
        Check(LoopTempo("Attack loop 75 bpm", "loop", 140, 27430) == 140 && LoopTempo("Loop 100 BPM", "loop", 50, 9600) == 50 && LoopTempo("Loop", "loop", 82, 9600) == 82, "else the catalog's");
    }

    const json site = SiteKit();
    const KitData kit = KitFromJson(site);
    const Pad& a1 = kit.At(0, 0);
    Check(a1.shift == -5 && a1.feel == 0.5f, "shift and feel are read");
    Check(kit.extra.contains("effects") && kit.extra.contains("seq"), "and the rest is kept");
    Check(KitToJson(kit, true) == site, "a site kit comes back from saving exactly as it was");
    Check(KitToJson(KitFromJson(KitToJson(EmptyKit(), true)), true) == KitToJson(EmptyKit(), true), "an empty kit too");
    const json empty = KitToJson(EmptyKit(), true);
    Check(!empty["banks"][0]["pads"][0].contains("shift") && !empty["banks"][0]["pads"][0].contains("feel"), "no shift or feel on a plain pad");
    Check(empty["seq"] == json({{"length", 16}, {"swing", 50}, {"steps", json::object()}}), "an empty 16-step pattern");

    json bad = site;
    bad["banks"][0]["pads"][0]["shift"] = 40;
    bad["banks"][0]["pads"][0]["feel"] = "slow";
    const KitData b = KitFromJson(bad);
    Check(b.At(0, 0).shift == 12 && b.At(0, 0).feel == 1, "values that make no sense are clamped or left out");

    Pad p = a1;
    SetSound(p, p.assetId);
    Check(p.shift == -5 && p.feel == 0.5f, "the same sound again keeps its fit");
    SetSound(p, "ast_01ABCDEFGHJKMNPQRSTVWXYZ02");
    Check(p.shift == 0 && p.feel == 1, "another sound starts without it");
    Pad copy = DefaultPad(1, 1);
    CopySound(a1, copy);
    Check(copy.shift == -5 && copy.feel == 0.5f && copy.note == 53, "copying a pad takes it along, not the note");

    // which render a pad asks for
    p = a1;
    LoopRender r = LoopRenderFor(p, 70, 140);
    Check(r && r.scale == 1 && r.shift == -5, "a 70 BPM loop at half time under 140: its own length, transposed");
    p.shift = 0;
    Check(!LoopRenderFor(p, 70, 140), "not transposed either: the sound itself");
    Check(LoopRenderFor(p, 140, 140).scale == 2, "half time makes it twice as long");
    p.shift = 3, p.sync = SyncMode::Slice;
    Check(LoopRenderFor(p, 140, 140).shift == 0, "slices are not transposed");
    Check(FeltBpm(p, 70) == 140, "at half time the grid counts a 70 BPM loop as one of 140");
    p.sync = SyncMode::Pitch;
    Check(FeltBpm(p, 70) == 70, "but not with pitch sync, as on the site");
    Check(!LoopRenderFor(p, 140, 120), "pitch sync needs no render");
    p.sync = SyncMode::Stretch;
    Check(!LoopRenderFor(p, 0, 120), "an unknown tempo: the sound itself");
    Check(RenderKey("a", {SyncMode::Stretch, 1, 0}) != RenderKey("a", {SyncMode::Stretch, 1, 2}), "renders in two keys are two renders");

    // shift changes the pitch and not the length
    const AudioBuffer tone = Tone(440, 2);
    bool length = true, pitch = true, level = true;
    for (const auto& [scale, semitones] : {std::pair{1.0, 4}, {1.0, -5}, {0.75, 7}, {1.4, -12}, {1.3, 0}})
    {
        const AudioPtr out = RenderLoop(tone, {SyncMode::Stretch, scale, semitones});
        const double want = 440 * std::pow(2, semitones / 12.0), got = Pitch(out->channels[0], want);
        length = length && out->Frames() == size_t(std::llround(double(tone.Frames()) * scale)) && out->Channels() == 2;
        pitch = pitch && std::fabs(1200 * std::log2(got / want)) < 6;
        level = level && std::fabs(Level(out->channels[0], got) - 0.5) < 0.03;
    }
    Check(length, "the length is the tempo's, to the sample");
    Check(pitch, "the pitch moves by the semitones");
    Check(level, "the level stays");

    // hits stay on the beat, one each
    const AudioBuffer beat = Beat(100, 8);
    bool onBeat = true;
    for (const auto& [bpm, semitones] : {std::pair{120.0, 3}, {90.0, -4}})
    {
        const AudioPtr out = FitLoop(beat, 100 / bpm, semitones);
        const auto hits = Hits(out->channels[0]);
        onBeat = onBeat && hits.size() == 8;
        for (size_t i = 0; i < hits.size(); ++i) onBeat = onBeat && std::fabs(double(hits[i]) / kRate - double(i) * 60 / bpm) < 0.004;
    }
    Check(onBeat, "hits stay on the beat, and none is doubled");
    const AudioPtr tiny = FitLoop(Tone(440, 0.001), 0.5, 5);
    Check(tiny && tiny->Frames() == 22, "a sound shorter than a window");

    std::printf("%d of %d checks passed\n", g_checks - g_failed, g_checks);
    return g_failed ? 1 : 0;
}
