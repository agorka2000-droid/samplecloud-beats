// scbeats_test_host: loads the built SampleCloud Beats .clap like a DAW would, without a DAW.
//
//   scbeats_test_host <plugin.clap> [--out folder] [--gui seconds [--live] [--standalone] [--screenshot gui.bmp]]
//
// It writes two test sounds (a kick and a one-bar loop at 100 BPM) into the folder, puts them on
// pads through the plugin's CLAP state (like a saved project), plays notes offline and checks:
// pads play from CLAP and MIDI notes; loops fit the tempo (stretch, slice, pitch) and follow the
// host's tempo; every effect changes the sound; the volume mutes; the state comes back. It writes
// a short demo WAV. With --gui it also opens the editor in a window (Windows).
//
// Exit code 0 = all checks passed.

#define _USE_MATH_DEFINES // M_PI on MSVC
#include "params.h"

#include <clap/clap.h>
#include <clapwrapper/standalone_features.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace fs = std::filesystem;
using namespace scbeats;

namespace
{

constexpr double kSampleRate = 48000.0;
constexpr uint32_t kBlock = 512;

int g_failures = 0;
void Check(bool ok, const std::string& what)
{
    std::printf("[%s] %s\n", ok ? " OK " : "FAIL", what.c_str());
    if (!ok) ++g_failures;
}

std::string Fmt(const char* f, double v)
{
    char b[96];
    std::snprintf(b, sizeof b, f, v);
    return b;
}

bool WriteWav(const fs::path& file, const std::vector<float>& l, const std::vector<float>& r, int sampleRate)
{
    const uint16_t nch = 2, bytes = 2;
    const uint32_t frames = uint32_t(l.size());
    const uint32_t dataSize = frames * nch * bytes;
    std::ofstream f(file, std::ios::binary);
    auto put = [&](uint32_t v, int n) {
        for (int i = 0; i < n; ++i) f.put(char((v >> (8 * i)) & 0xFF));
    };
    f.write("RIFF", 4);
    put(36 + dataSize, 4);
    f.write("WAVEfmt ", 8);
    put(16, 4);
    put(1, 2);
    put(nch, 2);
    put(uint32_t(sampleRate), 4);
    put(uint32_t(sampleRate) * nch * bytes, 4);
    put(nch * bytes, 2);
    put(16, 2);
    f.write("data", 4);
    put(dataSize, 4);
    for (uint32_t i = 0; i < frames; ++i)
        for (const auto* ch : {&l, &r}) put(uint32_t(int32_t(std::lrint(std::clamp(double((*ch)[i]), -1.0, 1.0) * 32767.0))), 2);
    return f.good();
}

// ---------------------------------------------------------------------------------------------
// a minimal host
// ---------------------------------------------------------------------------------------------

std::atomic<bool> g_callbackRequested{false};
const clap_host_params kHostParams = {
    [](const clap_host_t*, clap_param_rescan_flags) {},
    [](const clap_host_t*, clap_id, clap_param_clear_flags) {},
    [](const clap_host_t*) {},
};
const clap_host_state kHostState = {[](const clap_host_t*) {}};
bool g_standalone = false; // says it is the standalone app, for what only that one shows
const clap_host kHost = {
    CLAP_VERSION_INIT,
    nullptr,
    "scbeats_test_host",
    "sample.cloud",
    "",
    "1.0",
    [](const clap_host_t*, const char* id) -> const void* {
        if (!std::strcmp(id, CLAP_EXT_PARAMS)) return &kHostParams;
        if (!std::strcmp(id, CLAP_EXT_STATE)) return &kHostState;
        static const clap_wrapper_standalone_features kNothing{};
        if (g_standalone && !std::strcmp(id, CLAP_WRAPPER_STANDALONE_FEATURES)) return &kNothing;
        return nullptr;
    },
    [](const clap_host_t*) {},
    [](const clap_host_t*) {},
    [](const clap_host_t*) { g_callbackRequested = true; },
};

struct EventList
{
    std::vector<std::vector<uint8_t>> storage;
    clap_input_events in{this, &EventList::Size, &EventList::Get};
    void Add(const clap_event_header* e)
    {
        const auto* p = reinterpret_cast<const uint8_t*>(e);
        storage.emplace_back(p, p + e->size);
    }
    static uint32_t Size(const clap_input_events* l) { return uint32_t(static_cast<EventList*>(l->ctx)->storage.size()); }
    static const clap_event_header* Get(const clap_input_events* l, uint32_t i)
    {
        return reinterpret_cast<const clap_event_header*>(static_cast<EventList*>(l->ctx)->storage[i].data());
    }
};

const clap_output_events kOutEvents = {nullptr, [](const clap_output_events*, const clap_event_header*) { return true; }};

struct MemStream
{
    std::string data;
    size_t pos = 0;
    clap_ostream out{this, [](const clap_ostream* s, const void* buf, uint64_t size) -> int64_t {
                         static_cast<MemStream*>(s->ctx)->data.append(static_cast<const char*>(buf), size_t(size));
                         return int64_t(size);
                     }};
    clap_istream in{this, [](const clap_istream* s, void* buf, uint64_t size) -> int64_t {
                        auto* m = static_cast<MemStream*>(s->ctx);
                        const size_t n = std::min<size_t>(size_t(size), m->data.size() - m->pos);
                        std::memcpy(buf, m->data.data() + m->pos, n);
                        m->pos += n;
                        return int64_t(n);
                    }};
};

const clap_plugin_entry* LoadEntry(const fs::path& path)
{
#if defined(_WIN32)
    HMODULE h = LoadLibraryW(path.c_str());
    return h ? reinterpret_cast<const clap_plugin_entry*>(GetProcAddress(h, "clap_entry")) : nullptr;
#elif defined(__APPLE__)
    void* h = dlopen((path / "Contents" / "MacOS" / path.stem()).c_str(), RTLD_LOCAL | RTLD_NOW);
    return h ? static_cast<const clap_plugin_entry*>(dlsym(h, "clap_entry")) : nullptr;
#else
    void* h = dlopen(path.c_str(), RTLD_LOCAL | RTLD_NOW);
    return h ? static_cast<const clap_plugin_entry*>(dlsym(h, "clap_entry")) : nullptr;
#endif
}

// ---------------------------------------------------------------------------------------------
// test sounds
// ---------------------------------------------------------------------------------------------

/// A kick: a falling sine, half a second.
void WriteKick(const fs::path& file)
{
    std::vector<float> s(size_t(kSampleRate * 0.5));
    double phase = 0;
    for (size_t i = 0; i < s.size(); ++i)
    {
        const double t = double(i) / kSampleRate;
        phase += 2 * M_PI * (50.0 + 120.0 * std::exp(-t * 30.0)) / kSampleRate;
        s[i] = float(0.8 * std::exp(-t * 7.0) * std::sin(phase));
    }
    WriteWav(file, s, s, int(kSampleRate));
}

/// One bar at 100 BPM (2.4 s): a click on every eighth note, a quiet hum under it to the end.
void WriteLoop(const fs::path& file)
{
    const size_t n = size_t(kSampleRate * 2.4);
    std::vector<float> s(n);
    uint32_t rng = 1;
    for (size_t i = 0; i < n; ++i)
    {
        const double t = double(i) / kSampleRate;
        const double sinceHit = std::fmod(t, 0.3);
        rng = rng * 1664525u + 1013904223u;
        const double noise = (double(rng >> 9) / double(1 << 23)) * 2 - 1;
        const double hit = std::exp(-sinceHit * 60.0) * (0.5 * std::sin(2 * M_PI * 1000.0 * sinceHit) + 0.3 * noise);
        s[i] = float(hit + 0.05 * std::sin(2 * M_PI * 110.0 * t));
    }
    WriteWav(file, s, s, int(kSampleRate));
}

// ---------------------------------------------------------------------------------------------
// rendering
// ---------------------------------------------------------------------------------------------

struct Ev
{
    uint32_t frame;
    enum Type { NoteOn, NoteOff, MidiOn, Param } type;
    int key;
    double value;
};

struct Render
{
    std::vector<float> l, r;
    double Peak(double from, double to) const
    {
        double p = 0;
        for (size_t i = size_t(from * kSampleRate); i < size_t(to * kSampleRate) && i < l.size(); ++i) p = std::max(p, double(std::fabs(l[i])));
        return p;
    }
    double Energy(double from, double to) const
    {
        double e = 0;
        for (size_t i = size_t(from * kSampleRate); i < size_t(to * kSampleRate) && i < l.size(); ++i) e += double(l[i]) * l[i] + double(r[i]) * r[i];
        return e;
    }
    /// Seconds to the last sample louder than the threshold.
    double End(double threshold = 0.004) const
    {
        for (size_t i = l.size(); i-- > 0;)
            if (std::fabs(l[i]) > threshold) return double(i) / kSampleRate;
        return 0;
    }
};

struct Host
{
    const clap_plugin* plugin = nullptr;
    double tempo = 0; ///< 0: no transport
    double beat = -1; ///< where the song is, which runs then; -1: stopped

    void Pump(double seconds)
    {
        const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(int(seconds * 1000));
        while (std::chrono::steady_clock::now() < end)
        {
            if (g_callbackRequested.exchange(false)) plugin->on_main_thread(plugin);
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        plugin->on_main_thread(plugin);
    }

    Render Play(std::vector<Ev> events, double seconds)
    {
        Render out;
        const uint32_t frames = uint32_t(seconds * kSampleRate);
        out.l.assign(frames, 0);
        out.r.assign(frames, 0);
        std::sort(events.begin(), events.end(), [](const Ev& a, const Ev& b) { return a.frame < b.frame; });
        size_t next = 0;
        for (uint32_t pos = 0; pos < frames; pos += kBlock)
        {
            const uint32_t n = std::min(kBlock, frames - pos);
            EventList list;
            for (; next < events.size() && events[next].frame < pos + n; ++next)
            {
                const Ev& e = events[next];
                const uint32_t t = e.frame - pos;
                if (e.type == Ev::NoteOn || e.type == Ev::NoteOff)
                {
                    clap_event_note note{};
                    note.header = {sizeof(note), t, CLAP_CORE_EVENT_SPACE_ID, uint16_t(e.type == Ev::NoteOn ? CLAP_EVENT_NOTE_ON : CLAP_EVENT_NOTE_OFF), 0};
                    note.note_id = -1;
                    note.port_index = 0;
                    note.channel = 0;
                    note.key = int16_t(e.key);
                    note.velocity = e.value;
                    list.Add(&note.header);
                }
                else if (e.type == Ev::MidiOn)
                {
                    clap_event_midi m{};
                    m.header = {sizeof(m), t, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_MIDI, 0};
                    m.port_index = 0;
                    m.data[0] = 0x90;
                    m.data[1] = uint8_t(e.key);
                    m.data[2] = uint8_t(e.value);
                    list.Add(&m.header);
                }
                else
                {
                    clap_event_param_value p{};
                    p.header = {sizeof(p), t, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_PARAM_VALUE, 0};
                    p.param_id = clap_id(e.key);
                    p.note_id = -1;
                    p.port_index = -1;
                    p.channel = -1;
                    p.key = -1;
                    p.value = e.value;
                    list.Add(&p.header);
                }
            }
            float* chans[2] = {out.l.data() + pos, out.r.data() + pos};
            clap_audio_buffer buf{};
            buf.data32 = chans;
            buf.channel_count = 2;
            clap_event_transport transport{};
            transport.header = {sizeof(transport), 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_TRANSPORT, 0};
            transport.flags = CLAP_TRANSPORT_HAS_TEMPO;
            transport.tempo = tempo;
            if (beat >= 0)
            {
                transport.flags |= CLAP_TRANSPORT_IS_PLAYING | CLAP_TRANSPORT_HAS_BEATS_TIMELINE | CLAP_TRANSPORT_HAS_TIME_SIGNATURE;
                transport.song_pos_beats = clap_beattime(std::llround(beat * double(CLAP_BEATTIME_FACTOR)));
                transport.tsig_num = transport.tsig_denom = 4;
                // as clap-wrapper gives it with VST3: where the bar starts, without its number
                transport.bar_start = clap_beattime(std::floor(beat / 4) * 4) * CLAP_BEATTIME_FACTOR;
                beat += n / kSampleRate * tempo / 60;
            }
            clap_process pr{};
            pr.steady_time = -1;
            pr.frames_count = n;
            pr.transport = tempo > 0 ? &transport : nullptr;
            pr.audio_outputs = &buf;
            pr.audio_outputs_count = 1;
            pr.in_events = &list.in;
            pr.out_events = &kOutEvents;
            plugin->process(plugin, &pr);
        }
        return out;
    }

    /// Silence and empty effect tails before the next test.
    void Reset()
    {
        plugin->reset(plugin);
        Play({}, 0.05);
    }
};

std::string JsonEscape(const std::string& s)
{
    std::string o;
    for (char c : s)
    {
        if (c == '\\' || c == '"') o += '\\';
        o += c;
    }
    return o;
}

std::string Pad(const std::string& file, int note, const char* sync, const std::string& more = "")
{
    return "{\"asset_id\":\"file:" + JsonEscape(file) + "\",\"note\":" + std::to_string(note) + ",\"mode\":\"oneshot\",\"sync\":\"" + sync + "\"" +
           more + "}";
}

#if defined(_WIN32)
void RunGui(const clap_plugin* plugin, double seconds, const std::function<void(double)>& play)
{
    const auto* gui = static_cast<const clap_plugin_gui*>(plugin->get_extension(plugin, CLAP_EXT_GUI));
    Check(gui != nullptr, "plugin has a gui extension");
    if (!gui) return;
    Check(gui->create(plugin, CLAP_WINDOW_API_WIN32, false), "gui.create");
    gui->set_scale(plugin, 1.0);
    uint32_t w = 0, h = 0;
    gui->get_size(plugin, &w, &h);
    WNDCLASSW wc{};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"scbeats_test_host_window";
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    RegisterClassW(&wc);
    RECT rc{0, 0, LONG(w), LONG(h)};
    AdjustWindowRect(&rc, WS_OVERLAPPEDWINDOW, FALSE);
    HWND parent = CreateWindowExW(0, wc.lpszClassName, L"scbeats_test_host - SampleCloud Beats", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 60, 60,
                                  rc.right - rc.left, rc.bottom - rc.top, nullptr, nullptr, wc.hInstance, nullptr);
    clap_window win{CLAP_WINDOW_API_WIN32, {nullptr}};
    win.win32 = parent;
    Check(gui->set_parent(plugin, &win), "gui.set_parent");
    gui->show(plugin);
    const auto begin = std::chrono::steady_clock::now(), end = begin + std::chrono::milliseconds(int(seconds * 1000));
    while (std::chrono::steady_clock::now() < end && IsWindow(parent))
    {
        if (play) play(std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count());
        if (g_callbackRequested.exchange(false)) plugin->on_main_thread(plugin);
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    gui->hide(plugin);
    gui->destroy(plugin);
    if (IsWindow(parent)) DestroyWindow(parent);
    Check(true, "gui opened and closed");
}
#endif

} // namespace

int main(int argc, char** argv)
{
    if (argc < 2)
    {
        std::printf("usage: scbeats_test_host <plugin.clap> [--out folder] [--gui seconds [--live] [--standalone] [--screenshot gui.bmp]]\n");
        return 2;
    }
    const fs::path pluginPath = fs::u8path(argv[1]);
    fs::path outDir = fs::current_path() / "test_render";
    double guiSeconds = 0;
    bool guiLive = false; // the editor with a Live kit that plays
    std::string screenshot;
    for (int i = 2; i < argc; ++i)
    {
        const std::string a = argv[i];
        if (a == "--out" && i + 1 < argc) outDir = fs::u8path(argv[++i]);
        else if (a == "--gui" && i + 1 < argc) guiSeconds = std::atof(argv[++i]);
        else if (a == "--live") guiLive = true;
        else if (a == "--standalone") g_standalone = true;
        else if (a == "--screenshot" && i + 1 < argc) screenshot = argv[++i];
    }
    fs::create_directories(outDir);
    const fs::path kick = fs::absolute(outDir / "kick.wav"), loop = fs::absolute(outDir / "loop_100bpm.wav");
    WriteKick(kick);
    WriteLoop(loop);

#if defined(_WIN32)
    // read by the plugin's runtime when it loads: set before
    if (!screenshot.empty()) SetEnvironmentVariableA("SCBEATS_EDITOR_SCREENSHOT", screenshot.c_str());
#endif
    const clap_plugin_entry* entry = LoadEntry(pluginPath);
    Check(entry != nullptr, "clap_entry found");
    if (!entry) return 1;
    Check(entry->init(pluginPath.u8string().c_str()), "entry.init");
    const auto* factory = static_cast<const clap_plugin_factory*>(entry->get_factory(CLAP_PLUGIN_FACTORY_ID));
    Check(factory && factory->get_plugin_count(factory) == 1, "one plugin in the factory");
    const clap_plugin_descriptor* desc = factory->get_plugin_descriptor(factory, 0);
    std::printf("       %s %s (%s)\n", desc->name, desc->version, desc->id);
    const clap_plugin* plugin = factory->create_plugin(factory, &kHost, desc->id);
    Check(plugin && plugin->init(plugin), "plugin created and initialized");
    if (!plugin) return 1;
    Host host{plugin};

    const auto* state = static_cast<const clap_plugin_state*>(plugin->get_extension(plugin, CLAP_EXT_STATE));
    const auto* params = static_cast<const clap_plugin_params*>(plugin->get_extension(plugin, CLAP_EXT_PARAMS));
    Check(state && params, "state and params extensions");
    Check(params->count(plugin) == 38, "38 parameters: " + std::to_string(params->count(plugin)));

    // the kit, as a saved project would hold it
    const std::string k = kick.u8string(), lp = loop.u8string();
    auto stateJson = [&](bool followHost) {
        return std::string("{\"format\":\"SampleCloud Beats\",\"version\":1,\"follow_host_tempo\":") + (followHost ? "true" : "false") +
               ",\"kit\":{\"version\":1,\"volume\":0.8,\"bpm\":120,\"banks\":[{\"pads\":[" + Pad(k, 36, "off") + "," + Pad(lp, 37, "stretch") + "," +
               Pad(lp, 38, "slice") + "," + Pad(lp, 39, "off") + "," + Pad(lp, 40, "pitch") + "," +
               Pad(k, 41, "off", ",\"hp_hz\":2000") + "," + Pad(lp, 42, "off", ",\"lp_hz\":300") + "," +
               Pad(k, 43, "off", ",\"lp_hz\":150,\"lp_q\":4") + "," + Pad(k, 44, "off", ",\"reverb_send\":1") + "," +
               Pad(k, 45, "off", ",\"delay_send\":1") +
               "]}]},\"sounds\":{\"file:" + JsonEscape(lp) + "\":{\"title\":\"loop\",\"sample_type\":\"loop\",\"bpm\":100}}}";
    };
    {
        MemStream s;
        s.data = stateJson(false);
        Check(state->load(plugin, &s.in), "state with 10 pads loads");
    }
    Check(plugin->activate(plugin, kSampleRate, 1, kBlock), "activate at 48 kHz");
    plugin->start_processing(plugin);
    host.Pump(4.0); // the files are decoded and the loops rendered for 120 BPM in the background

    // --- pads ---
    {
        const Render r = host.Play({{0, Ev::NoteOn, 36, 1.0}}, 0.8);
        Check(r.Peak(0, 0.3) > 0.1, "a CLAP note plays the kick pad" + Fmt(" (peak %.2f)", r.Peak(0, 0.3)));
        Check(r.End() < 0.6, "the kick ends with its sound" + Fmt(" (%.2f s)", r.End()));
        host.Reset();
    }
    {
        const Render r = host.Play({{0, Ev::MidiOn, 39, 100}}, 3.0);
        Check(r.Peak(0, 0.3) > 0.1, "a MIDI note plays the loop pad");
        Check(std::fabs(r.End() - 2.4) < 0.08, "without sync the loop keeps its length (2.4 s)" + Fmt(": %.3f s", r.End()));
        host.Reset();
    }
    // --- tempo sync: one bar at 100 BPM fits one bar at 120 (2.0 s) ---
    for (auto [note, name] : {std::pair<int, const char*>{37, "stretch"}, {38, "slice"}, {40, "pitch"}})
    {
        const Render r = host.Play({{0, Ev::NoteOn, note, 1.0}}, 3.0);
        Check(std::fabs(r.End() - 2.0) < 0.08, std::string("sync ") + name + ": the loop lasts a bar at 120 BPM (2.0 s)" + Fmt(": %.3f s", r.End()));
        host.Reset();
    }
    {
        // slice: the clicks land on the eighths of 120 BPM (every 0.25 s)
        const Render r = host.Play({{0, Ev::NoteOn, 38, 1.0}}, 2.2);
        const double onGrid = r.Energy(0.25, 0.27), between = r.Energy(0.20, 0.22);
        Check(onGrid > between * 5, "slice: the second click is at 0.25 s" + Fmt(" (energy ratio %.1f)", onGrid / std::max(between, 1e-9)));
        host.Reset();
    }
    // --- the host's tempo ---
    {
        MemStream s;
        s.data = stateJson(true);
        state->load(plugin, &s.in);
        host.tempo = 150;
        host.Play({}, 0.05); // the plugin sees the tempo...
        host.Pump(3.0);      // ...and renders the loops for it
        const Render r = host.Play({{0, Ev::NoteOn, 37, 1.0}}, 2.5);
        Check(std::fabs(r.End() - 1.6) < 0.08, "following the host at 150 BPM the loop lasts 1.6 s" + Fmt(": %.3f s", r.End()));
        host.Reset();
        host.tempo = 0;
        MemStream s2;
        s2.data = stateJson(false);
        state->load(plugin, &s2.in);
        host.Pump(1.0);
    }

    // --- effects ---
    const Render dry = host.Play({{0, Ev::NoteOn, 36, 1.0}}, 1.5);
    host.Reset();

    // --- the pads' filters ---
    {
        auto highs = [](const Render& r) { // energy above about 2 kHz (a one-pole high-pass)
            const double k = 1.0 / (1.0 + 2 * M_PI * 2000.0 / kSampleRate);
            double e = 0, y = 0;
            for (size_t i = 1; i < r.l.size(); ++i)
            {
                y = k * (y + r.l[i] - r.l[i - 1]);
                e += y * y;
            }
            return e;
        };
        const Render cut = host.Play({{0, Ev::NoteOn, 41, 1.0}}, 1.5);
        host.Reset();
        Check(cut.Energy(0, 1.5) < dry.Energy(0, 1.5) * 0.3 && cut.Peak(0, 0.5) > 1e-4,
              "a low cut at 2 kHz takes the kick's body away" + Fmt(" (energy %.3f", cut.Energy(0, 1.5)) + Fmt(" of %.3f)", dry.Energy(0, 1.5)));
        const Render loopDry = host.Play({{0, Ev::NoteOn, 39, 1.0}}, 2.5);
        host.Reset();
        const Render dark = host.Play({{0, Ev::NoteOn, 42, 1.0}}, 2.5);
        host.Reset();
        Check(highs(dark) < highs(loopDry) * 0.05 && dark.Peak(0, 2.4) > 1e-3,
              "a high cut at 300 Hz takes the clicks' highs away" + Fmt(" (%.5f", highs(dark)) + Fmt(" of %.5f)", highs(loopDry)));
        const Render res = host.Play({{0, Ev::NoteOn, 43, 1.0}}, 1.5);
        host.Reset();
        // the sends: the delay's and the reverb's MIX are 0 here, only the pad's send reaches them
        const Render rev = host.Play({{0, Ev::NoteOn, 44, 1.0}}, 2.0);
        host.Reset();
        Check(rev.Energy(0.7, 2.0) > dry.Energy(0.7, 1.5) * 10 + 1e-3 && rev.Peak(0, 0.3) > dry.Peak(0, 0.3) * 0.9,
              "a pad's reverb send leaves a tail, the pad itself no quieter" + Fmt(" (tail %.4f", rev.Energy(0.7, 2.0)) +
                  Fmt(" against %.4f;", dry.Energy(0.7, 1.5)) + Fmt(" peak %.2f", rev.Peak(0, 0.3)) + Fmt(" / %.2f)", dry.Peak(0, 0.3)));
        const Render echo = host.Play({{0, Ev::NoteOn, 45, 1.0}}, 2.0);
        host.Reset();
        Check(echo.Energy(0.7, 2.0) > dry.Energy(0.7, 1.5) * 10 + 1e-3, "a pad's delay send echoes it" + Fmt(" (%.4f)", echo.Energy(0.7, 2.0)));
        const Render plain = host.Play({{0, Ev::NoteOn, 36, 1.0}}, 2.0);
        host.Reset();
        Check(plain.Energy(0.7, 2.0) < dry.Energy(0.7, 1.5) * 2 + 1e-4, "a pad without sends has no tail from the others' sends");
        Check(res.Peak(0, 0.5) > dry.Peak(0, 0.5) * 1.2,
              "resonance lifts what is at the cutoff" + Fmt(" (peak %.2f", res.Peak(0, 0.5)) + Fmt(" from %.2f)", dry.Peak(0, 0.5)));
    }
    auto differs = [&](const Render& r) {
        double d = 0, e = 0;
        for (size_t i = 0; i < r.l.size(); ++i)
        {
            d += double(r.l[i] - dry.l[i]) * (r.l[i] - dry.l[i]);
            e += double(dry.l[i]) * dry.l[i];
        }
        return d / std::max(e, 1e-12);
    };
    struct FxCase
    {
        const char* name;
        int slot, type;
        double k[4];
    };
    for (const FxCase& c : {FxCase{"bank A distort", 0, 1, {1.0, 0.8, 1.0, 0.8}}, FxCase{"bank A crush / S&H", 0, 2, {0.8, 0.7, 0.5, 1.0}},
                            FxCase{"master flanger", kMasterSlot, 3, {0.5, 1.0, 0.8, 0.5}}})
    {
        std::vector<Ev> ev = {{0, Ev::Param, int(SlotTypeParam(c.slot)), double(c.type)}};
        for (int i = 0; i < 4; ++i) ev.push_back({0, Ev::Param, int(SlotKnobParam(c.slot, i)), c.k[i]});
        host.Play(ev, 0.1); // the settings glide in
        host.Reset();
        const Render r = host.Play({{0, Ev::NoteOn, 36, 1.0}}, 1.5);
        Check(differs(r) > 0.02, std::string(c.name) + " changes the sound" + Fmt(" (difference %.3f)", differs(r)));
        host.Play({{0, Ev::Param, int(SlotTypeParam(c.slot)), 0.0}}, 0.1);
        host.Reset();
    }
    {
        host.Play({{0, Ev::Param, kParamDelayMix, 0.5}, {0, Ev::Param, kParamDelayFeedback, 0.6}}, 0.1);
        host.Reset();
        const Render r = host.Play({{0, Ev::NoteOn, 36, 1.0}}, 2.0);
        Check(r.Energy(0.8, 2.0) > dry.Energy(0.8, 1.5) * 10 + 1e-3, "the delay repeats the kick after it ended");
        host.Play({{0, Ev::Param, kParamDelayMix, 0.0}}, 0.1);
        host.Reset();
    }
    {
        host.Play({{0, Ev::Param, kParamReverbMix, 0.5}, {0, Ev::Param, kParamReverbSize, 0.8}}, 0.1);
        host.Reset();
        const Render r = host.Play({{0, Ev::NoteOn, 36, 1.0}}, 2.0);
        Check(r.Energy(0.7, 2.0) > dry.Energy(0.7, 1.5) * 10 + 1e-3, "the reverb leaves a tail");
        host.Play({{0, Ev::Param, kParamReverbMix, 0.0}}, 0.1);
        host.Reset();
    }
    {
        host.Play({{0, Ev::Param, kParamCompThreshold, 0.2}, {0, Ev::Param, kParamCompRatio, 1.0}}, 0.1);
        host.Reset();
        const Render r = host.Play({{0, Ev::NoteOn, 36, 1.0}}, 1.0);
        Check(r.Peak(0.05, 0.5) < dry.Peak(0.05, 0.5) * 0.7, "the limiter brings the peaks down" + Fmt(" (%.2f", r.Peak(0.05, 0.5)) +
                                                                Fmt(" from %.2f)", dry.Peak(0.05, 0.5)));
        host.Play({{0, Ev::Param, kParamCompThreshold, 1.0}, {0, Ev::Param, kParamCompRatio, 0.35}}, 0.1);
        host.Reset();
    }
    {
        host.Play({{0, Ev::Param, kParamVolume, 0.0}}, 0.5); // the volume glides (20 ms)
        const Render r = host.Play({{0, Ev::NoteOn, 36, 1.0}}, 0.5);
        Check(r.Peak(0, 0.5) < 1e-4, "volume 0 mutes");
        host.Play({{0, Ev::Param, kParamVolume, 0.8}}, 0.1);
        host.Reset();
    }

    // --- a short demo: kick and the stretched loop, with a little delay and reverb ---
    {
        host.Play({{0, Ev::Param, kParamDelayMix, 0.25}, {0, Ev::Param, kParamReverbMix, 0.2}}, 0.1);
        std::vector<Ev> ev;
        for (int beat = 0; beat < 8; ++beat) ev.push_back({uint32_t(beat * 0.5 * kSampleRate), Ev::NoteOn, 36, 1.0});
        ev.push_back({0, Ev::NoteOn, 37, 0.8});
        ev.push_back({uint32_t(2.0 * kSampleRate), Ev::NoteOn, 38, 0.8});
        const Render r = host.Play(ev, 5.0);
        Check(WriteWav(outDir / "demo.wav", r.l, r.r, int(kSampleRate)), "demo written: " + (outDir / "demo.wav").u8string());
        host.Play({{0, Ev::Param, kParamDelayMix, 0.0}, {0, Ev::Param, kParamReverbMix, 0.0}}, 0.1);
    }

    // --- the state comes back ---
    {
        MemStream s;
        Check(state->save(plugin, &s.out), "state saves");
        Check(s.data.find("\"hp_hz\":2000") != std::string::npos && s.data.find("\"lp_q\":4") != std::string::npos, "the pads' filters are saved");
        Check(s.data.find("\"reverb_send\":1") != std::string::npos && s.data.find("\"delay_send\":1") != std::string::npos, "the pads' sends are saved");
        Check(s.data.find("loop_100bpm.wav") != std::string::npos && s.data.find("\"sync\":\"stretch\"") != std::string::npos,
              "the state holds the pads (" + std::to_string(s.data.size()) + " bytes)");
        MemStream back;
        back.data = s.data;
        Check(state->load(plugin, &back.in), "the saved state loads again");
        MemStream again;
        state->save(plugin, &again.out);
        Check(again.data == s.data, "and saves the same");
        if (again.data != s.data)
        {
            std::ofstream(outDir / "state_1.json") << s.data;
            std::ofstream(outDir / "state_2.json") << again.data;
        }
    }

    {
        // Live through the plugin: the loop of 100 BPM, fitted to the song's 120, on its bars
        MemStream s;
        s.data = stateJson(true);
        s.data.insert(s.data.find("\"bpm\":120"), "\"live\":true,");
        Check(state->load(plugin, &s.in), "a Live kit loads");
        host.tempo = 120;
        host.Pump(1.5);
        host.Play({}, 0.1);
        host.Pump(1.5);
        host.beat = 6.5; // 0.75 s before bar 3
        const Render r = host.Play({{0, Ev::NoteOn, 39, 1}, {uint32_t(0.1 * kSampleRate), Ev::NoteOff, 39, 0}}, 5.5);
        Check(r.Peak(0, 0.745) < 1e-4 && r.Peak(0.75, 0.8) > 0.05, "Live: the loop waits for the song's bar" + Fmt(" (%.3f)", r.Peak(0.75, 0.8)));
        Check(r.Peak(2.75, 2.8) > 0.05 && r.Peak(4.75, 4.8) > 0.05 && r.Energy(4.75, 5.5) > 0, "and repeats each bar without being held");
        host.beat = -1;
        const Render stopped = host.Play({}, 1);
        Check(stopped.Peak(0.1, 1) < 1e-4, "the song stops: the loop too");
        host.tempo = 0;
    }

    if (guiSeconds > 0)
    {
        // effects on, so the editor shows each one's picture
        std::vector<Ev> ev = {{0, Ev::Param, int(SlotTypeParam(0)), 1}, {0, Ev::Param, int(SlotKnobParam(0, 0)), 0.45},
                              {0, Ev::Param, int(SlotTypeParam(1)), 2}, {0, Ev::Param, int(SlotKnobParam(1, 0)), 0.75},
                              {0, Ev::Param, int(SlotKnobParam(1, 1)), 0.55}, {0, Ev::Param, int(SlotTypeParam(2)), 3},
                              {0, Ev::Param, int(SlotKnobParam(2, 1)), 0.7}, {0, Ev::Param, kParamDelayMix, 0.3},
                              {0, Ev::Param, kParamReverbMix, 0.3}, {0, Ev::Param, kParamCompThreshold, 0.7}};
        host.Play(ev, 0.1);
    }
    std::function<void(double)> play;
    double played = 0;
    if (guiLive)
    {
        // all four banks full, loops in A and B, some playing, one waiting, one to stop
        const char* const names[] = {"Dusty Break 100", "Deep Sub Bass", "Rhodes Chords Dm", "Kalimba Melody", "Vocal Chop", "Shaker Loop", "Kick Round", "Snare Tight",
                                     "Closed Hat", "Crash Long", "Clap Wide", "Impact FX", "Guitar Strum", "Extraordinarily", "Tom Low", "Pad Strings"};
        std::string banks, sounds;
        for (int b = 0; b < 4; ++b)
        {
            std::string pads;
            for (int i = 0; i < 16; ++i)
            {
                // a name of its own for each: the sound is known by its path
                const fs::path file = fs::absolute(outDir / ("live_" + std::to_string(b * 16 + i) + ".wav"));
                fs::copy_file(i < 6 ? loop : kick, file, fs::copy_options::overwrite_existing);
                pads += (i ? "," : "") + Pad(file.u8string(), 36 + b * 16 + i, "off", i == 1 ? ",\"live_start\":\"2\",\"choke\":1" : "");
                sounds += (sounds.empty() ? "" : ",") + ("\"file:" + JsonEscape(file.u8string())) + "\":{\"title\":\"" + names[i] + "\"" +
                          (i < 6 ? ",\"sample_type\":\"loop\",\"bpm\":100}" : "}");
            }
            banks += (b ? "," : "") + ("{\"pads\":[" + pads + "]}");
        }
        MemStream s;
        s.data = "{\"format\":\"SampleCloud Beats\",\"version\":1,\"kit\":{\"version\":1,\"volume\":0.5,\"bpm\":120,\"live\":true,\"banks\":[" + banks + "]},\"sounds\":{" + sounds + "}}";
        Check(state->load(plugin, &s.in), "the Live kit loads");
        host.Pump(2.5);
        host.tempo = 0;
        play = [&](double now) {
            const double from = played;
            for (; played < now; played += kBlock / kSampleRate)
            {
                std::vector<Ev> ev;
                const auto at = [&](double t, int key) {
                    if (t >= played && t < played + kBlock / kSampleRate) ev.push_back({0, Ev::NoteOn, key, 0.8});
                };
                // the picture is the editor's 90th frame, about 1.5 s in: the grid begins then minus a bit
                at(0, 36), at(0, 38), at(0, 53), at(0, 84), at(0.6, 37), at(0.6, 70), at(0.7, 38);
                host.Play(ev, kBlock / kSampleRate);
                if (played - from > 0.5) break; // the window was held up
            }
        };
    }
    if (!play)
    {
        plugin->stop_processing(plugin);
        plugin->deactivate(plugin);
    }
#if defined(_WIN32)
    if (guiSeconds > 0)
    {
        RunGui(plugin, guiSeconds, play);
    }
#endif
    if (play)
    {
        plugin->stop_processing(plugin);
        plugin->deactivate(plugin);
    }
    plugin->destroy(plugin);
    entry->deinit();
    std::printf("%s: %d failure(s)\n", g_failures ? "FAILED" : "PASSED", g_failures);
    return g_failures ? 1 : 0;
}
