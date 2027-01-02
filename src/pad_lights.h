#pragma once
// Lights on a controller's pads: the colours of the kit's sounds, and an effect at every hit.
//
// A thread of its own draws the picture and sends what changed, the largest change first, as fast as
// the controller takes it. Notes come from the audio thread through lock-free queues.
//
//   M-VAVE SMC-PAD  does not light by notes: its service port ("SMC-PAD-Private"; "MIDIOUT2 (...)" on
//                   Windows) takes the protocol of its editor, sysex with 7-bit packing. Colours go to
//                   its working memory; the command that saves them to flash is never sent, so the
//                   pads have their own colours again after they are switched off.
//                   Protocol: github.com/spectalive/smc-pad, github.com/fedepaj/open-smc-pad.
//   Ableton Push 1  sysex with a colour per pad.
//   Push 2 and 3    notes whose velocity is a place in the palette, which is read first.

#include "midi_io.h"

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace scbeats
{

class Engine;

enum class PadDevice
{
    Auto, ///< by the names of the ports
    SmcPad,
    Push1,
    Push2
};
enum class PadEffect
{
    Flash,
    Rings,
    Cross,
    Sparks,
    Rainbow,
    Sound, ///< a flash in the sound's colour
    None
};
constexpr int kPadDevices = 4, kPadEffects = 7;
const char* PadDeviceName(PadDevice d);
const char* PadEffectName(PadEffect e);

struct PadLightsSettings
{
    bool on = false;
    std::string output; ///< a MIDI output's name; empty: found by its name
    PadDevice device = PadDevice::Auto;
    PadEffect effect = PadEffect::Rings;
    int lengthMs = 500;
    bool sounds = true; ///< the pads show their sounds' colours between hits
    int preset = 0;     ///< SMC-PAD: the preset chosen on it, 0..7
    bool operator==(const PadLightsSettings& o) const
    {
        return on == o.on && output == o.output && device == o.device && effect == o.effect && lengthMs == o.lengthMs && sounds == o.sounds &&
               preset == o.preset;
    }
};
/// The SMC-PAD's service port, which the lights open themselves where they can.
bool IsSmcService(const std::string& portName);
PadLightsSettings LoadPadLights();
void SavePadLights(const PadLightsSettings& s);

struct Rgb
{
    uint8_t r = 0, g = 0, b = 0;
    bool operator==(const Rgb& o) const { return r == o.r && g == o.g && b == o.b; }
};

/// The SMC-PAD's protocol.
namespace smc
{
constexpr int kPreset = 3539, kPads = 211, kRecord = 26, kRgb = 5, kConfig = 28312, kChunk = 1009, kPadsPerPreset = 128;
/// 00 59 command length(24) data checksum, packed into 7-bit bytes between F0 and F7. Empty for
/// anything that is not one of: who are you, a read, the colour of one pad.
std::vector<uint8_t> Packet(uint8_t command, const std::vector<uint8_t>& data);
std::vector<uint8_t> Read(uint8_t region, uint32_t address, uint32_t length);
std::vector<uint8_t> Colour(int preset, int pad, Rgb c);
/// The other way; false when it is not one of its packets.
bool Parse(const uint8_t* sysex, size_t size, uint8_t& command, std::vector<uint8_t>& data);
} // namespace smc

class LightDevice; // pad_lights.cpp

class PadLights
{
public:
    /// What a pad of the kit looks like.
    struct Look
    {
        int note = -1;
        uint32_t color = 0; ///< 0xRRGGBB
        bool sound = false;
        bool latch = false; ///< a loop that plays without being held: lit while it does
    };
    using Looks = std::array<Look, 64>;
    enum class State
    {
        Off,
        Looking, ///< no controller yet
        Connected,
        Problem
    };
    struct Status
    {
        State state = State::Off;
        std::string text;
        PadDevice device = PadDevice::Auto; ///< the one connected
    };

    /// Main thread. Opens the ports at once when the lights are on, before the host opens them all.
    PadLights(const Engine& engine, std::unique_ptr<MidiIo> io, const PadLightsSettings& settings);
    /// Gives the pads their own colours back.
    ~PadLights();

    // ---- main thread ----
    const PadLightsSettings& Settings() const { return m_settings; }
    void Set(const PadLightsSettings& s);
    void SetLooks(const Looks& looks);
    Status GetStatus() const;
    std::vector<std::string> Outputs() { return m_io->Outputs(); }
    /// Plays the chosen effect on the controller, without a hit and without a kit.
    void Test() { m_tests.fetch_add(1, std::memory_order_relaxed); }
    /// The ports, what was asked and what came back: for finding out why a controller stays dark.
    std::string Report();

    // ---- audio thread ----
    void Note(int note, int velocity, int channel);
    /// Sysex that came through the host: on Windows it has the controller's ports, each of which only one can open.
    void Sysex(const uint8_t* data, size_t size);

private:
    using Clock = std::chrono::steady_clock;
    struct Hit
    {
        int cell;
        float strength;
        double at;
        uint32_t serial;
    };

    void Run();
    void OpenInputs(bool all);
    void Log(const std::string& line);
    void LogMessage(const std::string& from, const uint8_t* data, size_t size);
    bool Connect(const PadLightsSettings& s);
    void Disconnect(bool quitting);
    /// Hands what came from the controller to the device; waits up to `seconds` for `until`.
    template <typename Until>
    bool Receive(double seconds, Until until);
    void MapPads(const Looks& looks);
    void TakeHits(const PadLightsSettings& s, double now);
    void AddHit(int cell, int velocity, double now);
    void Send(const PadLightsSettings& s, const Looks& looks, double now);
    Rgb Colour(const PadLightsSettings& s, const Looks& looks, int cell, double now) const;
    void SetStatus(State state, std::string text, PadDevice device = PadDevice::Auto);
    double Now() const { return std::chrono::duration<double>(Clock::now() - m_epoch).count(); }

    const Engine& m_engine;
    std::unique_ptr<MidiIo> m_io;
    Clock::time_point m_epoch = Clock::now();

    PadLightsSettings m_settings; ///< main thread's
    mutable std::mutex m_mutex;
    std::condition_variable m_wake;
    PadLightsSettings m_wanted;
    Looks m_looks{};
    Status m_status;
    bool m_quit = false;
    struct Mail
    {
        std::string port;
        std::vector<uint8_t> bytes;
    };
    std::vector<Mail> m_inbox;      ///< from ports of our own
    std::deque<std::string> m_log;
    /// The controller answers on a port of our own: the same through the host would count twice.
    std::atomic<bool> m_ownAnswers{false};
    std::atomic<uint32_t> m_tests{0};

    // the audio thread's queues
    std::array<std::atomic<uint32_t>, 256> m_notes{};
    std::atomic<uint32_t> m_noteWrite{0};
    uint32_t m_noteRead = 0;
    struct SysexSlot
    {
        std::array<uint8_t, 1400> bytes;
        uint32_t size = 0;
    };
    std::array<SysexSlot, 32> m_sysex{};
    std::atomic<uint32_t> m_sysexWrite{0}, m_sysexRead{0};

    // the thread's
    std::unique_ptr<LightDevice> m_device;
    std::deque<Hit> m_hits;
    uint32_t m_hitSerial = 0;
    std::array<uint32_t, 64> m_seenHits{};
    bool m_fresh = false; ///< the ports opened at the start are still unused
    std::vector<std::string> m_ownInputs; ///< open now
    int m_silent = 0;     ///< attempts in a row without an answer
    bool m_logInput = false;
    uint32_t m_testSeen = 0;
    struct TestHit
    {
        int cell; ///< in the bank
        double at;
    };
    std::deque<TestHit> m_testHits;
    bool m_remap = false;
    int m_notesLogged = 0;
    std::vector<int> m_padOf;  ///< the kit's pad under each cell, -1: none
    std::thread m_thread;
};

} // namespace scbeats
