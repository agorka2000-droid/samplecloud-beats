// The pad lights (pad_lights.h) with stand-ins for the controllers: an SMC-PAD that takes colours only
// after its whole configuration was read, and a Push 1. Registered with ctest; opens no MIDI port.

#include "beats_plugin.h"
#include "engine.h"
#include "fake_standalone.h"
#include "pad_lights.h"

#include <cmath>
#include <cstdio>
#include <functional>
#include <map>
#include <set>
#include <thread>

using namespace scbeats;

namespace
{
int g_failed = 0;
std::mutex g_checks; // the scenarios run side by side
void Check(bool ok, const std::string& what)
{
    std::lock_guard<std::mutex> lock(g_checks);
    std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what.c_str());
    if (!ok) ++g_failed;
}
void Sleep(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
bool Wait(const std::function<bool()>& until, int ms = 3000)
{
    for (int i = 0; i < ms / 2; ++i)
    {
        if (until()) return true;
        Sleep(2);
    }
    return until();
}

std::vector<uint8_t> Pack(uint8_t command, const std::vector<uint8_t>& d)
{
    std::vector<uint8_t> p{0, 0x59, command, uint8_t(d.size()), uint8_t(d.size() >> 8), 0};
    unsigned sum = 0;
    for (uint8_t b : d) p.push_back(b), sum += b;
    p.push_back(uint8_t(~sum));
    std::vector<uint8_t> out{0xF0};
    unsigned bits = 0;
    int n = 0;
    for (uint8_t b : p)
        for (bits |= unsigned(b) << n, n += 8; n >= 7; n -= 7, bits >>= 7) out.push_back(bits & 127);
    if (n) out.push_back(bits & 127);
    out.push_back(0xF7);
    return out;
}

/// What the fake ports and the test share: the MidiIo belongs to the lights.
struct World
{
    std::mutex mutex;
    std::vector<uint8_t> memory;
    std::set<uint32_t> read;
    bool plugged = true, outputBusy = false, hostHasInput = false, deaf = false;
    int writes = 0, strange = 0, early = 0, otherInputs = 0;
    std::vector<std::vector<uint8_t>> push;
    std::function<void(const std::vector<uint8_t>&)> throughHost;
    std::string service = "MIDIOUT2 (SMC-PAD)", answersOn = "MIDIIN2 (SMC-PAD)";
    std::set<std::string> hostInputs; ///< the host has these ports only
    bool both = false;                ///< answers come on our port and through the host (macOS)
    std::vector<std::string> names{"SMC-PAD", "MIDIOUT2 (SMC-PAD)", "MIDIOUT3 (SMC-PAD)", "Synth"};

    World() { Boot(); }
    void Boot()
    {
        read.clear();
        memory.assign(smc::kConfig, 7);
        for (int p = 0; p < 8; ++p)
            for (int i = 0; i < 128; ++i)
            {
                uint8_t* r = &memory[size_t(p * smc::kPreset + smc::kPads + i * smc::kRecord)];
                r[0] = 9, r[1] = uint8_t((4 + i) & 127), r[5] = 150, r[6] = 200, r[7] = uint8_t(100 + p);
            }
    }
    Rgb At(int pad, int preset = 0)
    {
        std::lock_guard<std::mutex> lock(mutex);
        const uint8_t* r = &memory[size_t(preset * smc::kPreset + smc::kPads + pad * smc::kRecord + 5)];
        return {r[0], r[1], r[2]};
    }
    std::vector<uint8_t> Memory()
    {
        std::lock_guard<std::mutex> lock(mutex);
        return memory;
    }
};

class FakeMidi final : public MidiIo
{
public:
    explicit FakeMidi(World& w) : m_w(w) {}
    std::vector<std::string> Inputs() override
    {
        if (!m_w.plugged) return {};
        return {"SMC-PAD", "MIDIIN2 (SMC-PAD)", "MIDIIN3 (SMC-PAD)"};
    }
    std::vector<std::string> Outputs() override { return m_w.plugged ? m_w.names : std::vector<std::string>{"Synth"}; }
    int OpenOutput(const std::string& name) override
    {
        if (m_w.outputBusy) return -1;
        m_open.push_back(name);
        return int(m_open.size()) - 1;
    }
    bool OpenInput(const std::string& name, Receiver r) override
    {
        if (name != "MIDIIN2 (SMC-PAD)") ++m_w.otherInputs;
        if (m_w.hostHasInput || m_w.hostInputs.count(name)) return false;
        m_in[name] = std::move(r);
        return true;
    }
    void CloseAll() override
    {
        m_open.clear();
        m_in.clear();
    }
    bool Send(int o, const uint8_t* d, size_t n) override
    {
        if (!m_w.plugged) return false;
        const std::string& name = m_open.at(size_t(o));
        if (name.find("Push") != std::string::npos)
        {
            std::lock_guard<std::mutex> lock(m_w.mutex);
            m_w.push.emplace_back(d, d + n);
            return true;
        }
        if (name != m_w.service || m_w.deaf) return true;
        uint8_t command = 0;
        std::vector<uint8_t> p;
        if (!smc::Parse(d, n, command, p))
        {
            ++m_w.strange;
            return true;
        }
        std::vector<uint8_t> answer;
        uint8_t as = command;
        {
            std::lock_guard<std::mutex> lock(m_w.mutex);
            if (command == 0x11)
                for (char c : std::string("SMC-PAD_004")) answer.push_back(uint8_t(c));
            else if (command == 0x23)
            {
                const uint32_t at = p[1] | p[2] << 8 | p[3] << 16, size = p[5] | p[6] << 8;
                answer.assign(p.begin(), p.begin() + 8);
                if (p[0] == 5) m_w.read.insert(at), answer.insert(answer.end(), m_w.memory.begin() + at, m_w.memory.begin() + at + size);
                else answer.insert(answer.end(), 12, 0);
            }
            else if (command == 0x22 && p.size() == 11)
            {
                if (m_w.read.size() < 29)
                {
                    ++m_w.early; // the real one keeps silent
                    return true;
                }
                const uint32_t at = p[1] | p[2] << 8 | p[3] << 16;
                for (int i = 0; i < 3; ++i) m_w.memory[at + size_t(i)] = p[size_t(8 + i)];
                ++m_w.writes;
                as = 0;
                answer = {0};
            }
            else
            {
                ++m_w.strange;
                return true;
            }
        }
        const auto m = Pack(as, answer);
        const auto in = m_in.find(m_w.answersOn);
        if (in != m_in.end()) in->second(m.data(), m.size());
        if ((in == m_in.end() || m_w.both) && m_w.throughHost) m_w.throughHost(m);
        return true;
    }

private:
    World& m_w;
    std::vector<std::string> m_open;
    std::map<std::string, Receiver> m_in;
};

std::string Hex(const std::vector<uint8_t>& d)
{
    std::string s;
    char t[4];
    for (uint8_t b : d) std::snprintf(t, sizeof(t), "%02X ", b), s += t;
    if (!s.empty()) s.pop_back();
    return s;
}

PadLights::Looks Kit()
{
    PadLights::Looks k;
    for (int i = 0; i < 64; ++i) k[size_t(i)] = {36 + i, i == 1 ? 0x2040FFu : 0xFF2020u, i < 20};
    return k;
}
int Sum(Rgb c) { return c.r + c.g + c.b; }
bool Connected(const PadLights& l) { return l.GetStatus().state == PadLights::State::Connected; }
} // namespace

int main()
{
    Engine engine;
    engine.Prepare(48000, 512);
    PadLightsSettings on;
    on.on = true;
    on.effect = PadEffect::Flash;
    on.lengthMs = 300;

    // the protocol, against what the pad's editor sends
    Check(Hex(smc::Packet(0x11, {})) == "F0 00 32 45 00 00 00 40 7F F7", "asks who it is as its editor does");
    Check(Hex(smc::Read(5, 1009, 1009)) == "F0 00 32 0D 41 00 00 40 02 71 07 00 00 10 7E 00 00 12 00 F7", "reads as its editor does");
    Check(Hex(smc::Colour(0, 3, {255, 0, 0})) == "F0 00 32 09 59 00 00 40 02 26 02 00 00 30 00 00 00 7F 01 00 08 0D F7", "colours a pad as its editor does");
    Check(smc::Packet(0x22, {5, 0, 0, 0, 0, 0, 0, 0}).empty(), "never saves to its flash");
    Check(smc::Packet(0x21, {0, 0, 0, 0, 0}).empty() && smc::Packet(0x22, {5, 0xD9, 0, 0, 0, 3, 0, 0, 1, 2, 3}).empty() && smc::Packet(0x22, {0, 0xD8, 0, 0, 0, 3, 0, 0, 1, 2, 3}).empty(),
          "never erases, nor writes anything but a pad's colour");

    {
        // the settings window's audio and MIDI page, against an app that only notes what it is asked
        namespace fake = fake_standalone;
        StandaloneSetup setup(nullptr, *fake::Features());
        setup.Refresh();
        Check(setup.Works() && setup.Outputs().size() == 2 && setup.Outputs()[0].open && setup.MidiInputs().size() == 3, "the app's devices are listed");
        setup.SetOutput("interface");
        setup.Refresh();
        setup.SetFirstChannel(2);
        setup.SetBuffer(128);
        Check(fake::g.output == "interface" && fake::g.first == 2 && fake::g.buffer == 128 && fake::g.rate == 48000, "a change keeps the rest");
        setup.SetMidiInput("MIDIIN3 (SMC-PAD)", false, {"MIDIIN2 (SMC-PAD)"});
        Check(fake::g.midi == std::set<std::string>{"SMC-PAD", "MIDIIN2 (SMC-PAD)"} && !fake::g.bindAll, "an input off; the one the lights have stays wanted");
        setup.SetMidiInput("MIDIIN3 (SMC-PAD)", true, {});
        Check(fake::g.midi.size() == 3 && fake::g.bindAll, "all on: later ones too");

        auto Control = [](std::vector<uint8_t> m) { return BeatsPlugin::ControlOf(m.data(), m.size()); };
        Check(BeatsPlugin::ControlName(Control({0xB0, 47, 127})) == "CC 47, channel 1" && BeatsPlugin::ControlName(Control({0x99, 36, 90})) == "Note C2, channel 10" &&
                  BeatsPlugin::ControlName(Control({0xFC, 0, 0})) == "MIDI Stop" && BeatsPlugin::ControlName(Control({0xF0, 0x7F, 0x7F, 6, 1, 0xF7})) == "MMC Stop",
              "buttons the Stop can have");
        Check(!Control({0xB0, 47, 0}) && !Control({0x99, 36, 0}) && !Control({0x89, 36, 64}) && !Control({0xF8, 0, 0}) && !Control({0xB0, 123, 1}), "a release or the clock is none");
    }

    std::vector<std::thread> scenarios;
    scenarios.emplace_back([&] {
        World w;
        const auto own = w.Memory();
        {
            PadLights lights(engine, std::make_unique<FakeMidi>(w), on);
            lights.SetLooks(Kit());
            {
            const bool ok = Wait([&] { return Connected(lights); });
            Check(ok, "finds the SMC-PAD by itself: " + lights.GetStatus().text);
            }
            // notes 36.. are the pads from 32 on; the next bank is coloured as well
            Check(Wait([&] { return w.At(32).r > 20 && w.At(32).b < 10 && w.At(33).b > 20 && Sum(w.At(52)) == 0 && w.At(49).r > 20 && w.At(49).b < 10; }), "pads have their sounds' colours, empty ones are dark");
            lights.Note(37, 127, 9);
            Check(Wait([&] { return Sum(w.At(33)) > 500; }, 200), "a hit lights its pad");
            Check(Sum(w.At(34)) < 100, "and no other, with Flash");
            Check(Wait([&] { return Sum(w.At(33)) < 110; }, 800), "the light fades to the sound's colour");
            lights.Note(53, 127, 0);
            Sleep(60);
            Check(Sum(w.At(49)) < 110, "a note of another keyboard leaves the bank as it is");
            lights.Note(53, 127, 9);
            Check(Wait([&] { return Sum(w.At(49)) > 500; }, 200), "a note of its next bank moves the lights there");
            PadLightsSettings rings = on;
            rings.effect = PadEffect::Rings;
            rings.sounds = false;
            lights.Set(rings);
            Check(Wait([&] { return Sum(w.At(48)) == 0; }), "without the sounds' colours the pads are dark");
            lights.Note(52, 127, 9);
            Check(Wait([&] { return Sum(w.At(53)) > 60; }, 300), "Rings reach the pads around");
            rings.on = false;
            lights.Set(rings);
            Check(Wait([&] { return w.Memory() == own; }), "turned off: all its own colours are back");
            lights.Set(on);
            Check(Wait([&] { return Connected(lights) && w.At(32).b < 10; }), "and on again");
            w.plugged = false;
            {
            const bool ok = Wait([&] { return !Connected(lights); }, 4000);
            Check(ok, "unplugged: " + lights.GetStatus().text);
            }
            {
                std::lock_guard<std::mutex> lock(w.mutex);
                w.Boot();
            }
            w.plugged = true;
            Check(Wait([&] { return Connected(lights) && w.At(32).b < 10; }, 5000), "plugged in again it goes on");
            PadLightsSettings third = on;
            third.preset = 2;
            lights.Set(third);
            Check(Wait([&] { return w.At(32, 2).b < 10 && w.At(32, 0) == Rgb{150, 200, 100}; }), "another preset: the lights move, the first has its own colours");
        }
        Check(w.Memory() == own, "closed: all its own colours are back");
        Check(w.strange == 0 && w.early == 0, "nothing else was sent to it, no colour before the configuration was read");
        Check(w.otherInputs == 0, "the port with its notes was left to the host");
    });
    scenarios.emplace_back([&] {
        // Windows: the host opened every input first, the answers come with its blocks
        World w;
        w.hostHasInput = true;
        const auto own = w.Memory();
        std::mutex m;
        std::vector<std::vector<uint8_t>> queue;
        std::atomic<bool> audio{true};
        w.throughHost = [&](const std::vector<uint8_t>& d) {
            std::lock_guard<std::mutex> lock(m);
            queue.push_back(d);
        };
        {
            PadLights lights(engine, std::make_unique<FakeMidi>(w), on);
            lights.SetLooks(Kit());
            std::thread host([&] {
                while (audio)
                {
                    Sleep(10);
                    std::lock_guard<std::mutex> lock(m);
                    for (auto& d : queue) lights.Sysex(d.data(), d.size());
                    queue.clear();
                }
            });
            Check(Wait([&] { return Connected(lights) && w.At(32).r > 20 && w.At(32).b < 10; }, 6000), "answers through the host: connected");
            Check(lights.Report().find("through the host") != std::string::npos, "the report says how it answers");
            const int before = w.writes;
            for (int i = 0; i < 10; ++i) lights.Note(36 + i, 127, 9), Sleep(50);
            std::printf("      %d colours in half a second, answers every 10 ms\n", w.writes - before);
            Check(w.writes - before > 60, "and fast enough for the effects");
            audio = false;
            host.join();
        }
        Check(w.Memory() == own, "closed without answers: its own colours are back all the same");
    });
    for (const bool both : {false, true})
        scenarios.emplace_back([&, both] {
            // both: macOS, where the lights and the host hear the same port. Otherwise Windows after a
            // start with the lights on: they have the second port, and the pad answers on the third
            World w;
            w.both = both;
            if (!both) w.service = "MIDIOUT3 (SMC-PAD)", w.answersOn = "MIDIIN3 (SMC-PAD)", w.hostInputs = {"SMC-PAD", "MIDIIN3 (SMC-PAD)"};
            const auto own = w.Memory();
            std::atomic<PadLights*> to{nullptr};
            w.throughHost = [&](const std::vector<uint8_t>& d) {
                if (PadLights* l = to) l->Sysex(d.data(), d.size());
            };
            {
                PadLights lights(engine, std::make_unique<FakeMidi>(w), on);
                to = &lights;
                lights.SetLooks(PadLights::Looks{});
                const bool ok = Wait([&] { return Connected(lights) && Sum(w.At(32)) == 0 && Sum(w.At(47)) == 0; }, 6000);
                Check(ok, std::string(both ? "answers heard twice: " : "answers on a port the host has: ") + lights.GetStatus().text);
                if (!ok) std::printf("%s", lights.Report().c_str());
                lights.Test();
                Check(Wait([&] { return Sum(w.At(32)) > 500; }, 400) && Wait([&] { return Sum(w.At(47)) > 500; }, 1500), "the test shows the effect without a hit or a kit");
                Check(Wait([&] { return Sum(w.At(32)) + Sum(w.At(47)) + Sum(w.At(42)) + Sum(w.At(37)) == 0; }, 4000), "and ends");
                lights.Set({});
                Check(Wait([&] { return w.Memory() == own; }), "its own colours are back");
                to = nullptr;
            }
        });
    scenarios.emplace_back([&] {
        // the port it answers on is off in the host
        World w;
        w.service = "MIDIOUT3 (SMC-PAD)", w.answersOn = "MIDIIN3 (SMC-PAD)", w.hostInputs = {"SMC-PAD", "MIDIIN2 (SMC-PAD)"};
        PadLights lights(engine, std::make_unique<FakeMidi>(w), on);
        const bool ok = Wait([&] { return Connected(lights); }, 16000);
        Check(ok, "answers on a port nobody has: " + lights.GetStatus().text);
    });
    for (const bool same : {true, false})
        scenarios.emplace_back([&, same] {
            // its configuration does not say which notes the pads play: nonsense, or others than they do
            World w;
            for (int i = 0; i < 128; ++i) w.memory[size_t(smc::kPads + i * smc::kRecord + 1)] = same ? 0 : uint8_t((68 + i) % 128 | (i < 60 ? 0 : 128));
            const std::string what = same ? "no notes in its configuration: " : "other notes than in its configuration: ";
            PadLights lights(engine, std::make_unique<FakeMidi>(w), on);
            lights.SetLooks(Kit());
            const bool ok = Wait([&] { return Connected(lights); });
            Check(ok, what + lights.GetStatus().text);
            Sleep(300);
            lights.Note(37, 127, 0);
            Check(Wait([&] { return Sum(w.At(33)) > 500; }, 400), what + "a hit lights the pad in its place");
            Check(Wait([&] { return w.At(32).r > 20 && w.At(32).b < 10 && Sum(w.At(33)) < 110; }, 2000), what + "and the sounds' colours are there");
            Check(lights.Report().find("note 37, channel 1: pad 2") != std::string::npos, what + "the report has the note");
        });
    scenarios.emplace_back([&] {
        World w;
        w.outputBusy = true;
        PadLights lights(engine, std::make_unique<FakeMidi>(w), on);
        {
            const bool ok = Wait([&] { return lights.GetStatus().state == PadLights::State::Problem; });
            Check(ok, "busy port: " + lights.GetStatus().text);
            }
        w.outputBusy = false;
        w.deaf = true;
        {
            const bool ok = Wait([&] { return lights.GetStatus().text.find("does not answer") != std::string::npos; }, 6000);
            Check(ok, "no answer: " + lights.GetStatus().text);
            }
    });
    scenarios.emplace_back([&] {
        World w;
        w.names = {"Synth", "Ableton Push", "MIDIOUT2 (Ableton Push)"};
        {
            PadLights lights(engine, std::make_unique<FakeMidi>(w), on);
            lights.SetLooks(Kit());
            {
            const bool ok = Wait([&] { return Connected(lights) && lights.GetStatus().device == PadDevice::Push1; });
            Check(ok, "a Push 1: " + lights.GetStatus().text);
            }
            lights.Note(99, 127, 0);
            Sleep(150);
        }
        std::lock_guard<std::mutex> lock(w.mutex);
        bool lit = false;
        for (auto& m : w.push) lit = lit || (m.size() == 16 && m[1] == 0x47 && m[7] == 63 && m[9] > 10);
        Check(lit, "its top right pad lights at note 99");
    });
    for (auto& t : scenarios) t.join();
    std::printf(g_failed ? "%d FAILED\n" : "all passed\n", g_failed);
    return g_failed ? 1 : 0;
}
