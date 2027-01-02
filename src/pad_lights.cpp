#include "pad_lights.h"

#include "engine.h"
#include "settings.h"
#include "plugin_info.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <utility>
#include <cstdlib>

namespace scbeats
{

using nlohmann::json;

// =====================================================================================
// settings
// =====================================================================================

namespace
{
const char* const kDeviceKeys[kPadDevices] = {"auto", "smc-pad", "push-1", "push-2"};
const char* const kEffectKeys[kPadEffects] = {"flash", "rings", "cross", "sparks", "rainbow", "sound", "none"};

int KeyIndex(const json& j, const char* key, const char* const* keys, int count, int fallback)
{
    const auto it = j.find(key);
    if (it != j.end() && it->is_string())
        for (int i = 0; i < count; ++i)
            if (*it == keys[i]) return i;
    return fallback;
}
int Number(const json& j, const char* key, int lo, int hi, int fallback)
{
    const auto it = j.find(key);
    return it != j.end() && it->is_number() ? int(std::clamp(it->get<double>(), double(lo), double(hi))) : fallback;
}
bool Flag(const json& j, const char* key, bool fallback)
{
    const auto it = j.find(key);
    return it != j.end() && it->is_boolean() ? it->get<bool>() : fallback;
}
} // namespace

const char* PadDeviceName(PadDevice d)
{
    static const char* const kNames[kPadDevices] = {"Found by name", "M-VAVE SMC-PAD", "Ableton Push 1", "Ableton Push 2 / 3"};
    return kNames[int(d)];
}

const char* PadEffectName(PadEffect e)
{
    static const char* const kNames[kPadEffects] = {"Flash", "Rings", "Cross", "Sparks", "Rainbow", "Sound's colour", "None"};
    return kNames[int(e)];
}

PadLightsSettings LoadPadLights()
{
    PadLightsSettings s;
    if (const char* env = std::getenv("SCBEATS_PAD_LIGHTS"); env && *env) // for screenshots: 1 on, 0 off, nothing of the user's read
    {
        s.on = *env == '1';
        return s;
    }
    const json j = ReadSetting("pad_lights");
    if (!j.is_object()) return s;
    s.on = Flag(j, "on", false);
    if (const auto it = j.find("output"); it != j.end() && it->is_string()) s.output = it->get<std::string>();
    s.device = PadDevice(KeyIndex(j, "device", kDeviceKeys, kPadDevices, 0));
    s.effect = PadEffect(KeyIndex(j, "effect", kEffectKeys, kPadEffects, int(s.effect)));
    s.lengthMs = Number(j, "length_ms", 150, 1500, s.lengthMs);
    s.sounds = Flag(j, "sounds", true);
    s.preset = Number(j, "smc_preset", 1, 8, 1) - 1;
    return s;
}

void SavePadLights(const PadLightsSettings& s)
{
    SaveSetting("pad_lights", json{{"on", s.on},
                                   {"output", s.output},
                                   {"device", kDeviceKeys[int(s.device)]},
                                   {"effect", kEffectKeys[int(s.effect)]},
                                   {"length_ms", s.lengthMs},
                                   {"sounds", s.sounds},
                                   {"smc_preset", s.preset + 1}});
}

// =====================================================================================
// the SMC-PAD's protocol
// =====================================================================================

namespace smc
{
namespace
{
uint8_t Checksum(const uint8_t* d, size_t n)
{
    unsigned sum = 0;
    for (size_t i = 0; i < n; ++i) sum += d[i];
    return uint8_t(~sum);
}
void Put(std::vector<uint8_t>& out, uint32_t v, int bytes)
{
    for (int i = 0; i < bytes; ++i) out.push_back(uint8_t(v >> (8 * i)));
}
uint32_t Get(const uint8_t* d, int bytes)
{
    uint32_t v = 0;
    for (int i = 0; i < bytes; ++i) v |= uint32_t(d[i]) << (8 * i);
    return v;
}
/// The same commands erase the flash, save to it (a write of no bytes) and replace the firmware.
bool Harmless(uint8_t command, const std::vector<uint8_t>& d)
{
    if (command == 0x11) return d.empty();
    if (command == 0x23) return d.size() == 8 && (d[0] == 4 || d[0] == 5);
    if (command != 0x22 || d.size() != 11 || d[0] != 5 || Get(&d[5], 3) != 3) return false;
    const uint32_t address = Get(&d[1], 4);
    if (address >= uint32_t(kConfig)) return false;
    const int at = int(address % kPreset) - smc::kPads;
    return at >= 0 && at % kRecord == kRgb && at / kRecord < kPadsPerPreset;
}
} // namespace

std::vector<uint8_t> Packet(uint8_t command, const std::vector<uint8_t>& data)
{
    if (!Harmless(command, data)) return {};
    std::vector<uint8_t> p{0x00, 0x59, command};
    Put(p, uint32_t(data.size()), 3);
    p.insert(p.end(), data.begin(), data.end());
    p.push_back(Checksum(data.data(), data.size()));
    std::vector<uint8_t> out{0xF0};
    unsigned bits = 0;
    int count = 0;
    for (const uint8_t b : p)
    {
        bits |= unsigned(b) << count;
        for (count += 8; count >= 7; count -= 7, bits >>= 7) out.push_back(uint8_t(bits & 0x7F));
    }
    if (count) out.push_back(uint8_t(bits & 0x7F));
    out.push_back(0xF7);
    return out;
}

std::vector<uint8_t> Read(uint8_t region, uint32_t address, uint32_t length)
{
    std::vector<uint8_t> d{region};
    Put(d, address, 4);
    Put(d, length, 3);
    return Packet(0x23, d);
}

std::vector<uint8_t> Colour(int preset, int pad, Rgb c)
{
    std::vector<uint8_t> d{5};
    Put(d, uint32_t(preset * kPreset + smc::kPads + pad * kRecord + kRgb), 4);
    Put(d, 3, 3);
    d.insert(d.end(), {c.r, c.g, c.b});
    return Packet(0x22, d);
}

bool Parse(const uint8_t* sysex, size_t size, uint8_t& command, std::vector<uint8_t>& data)
{
    if (size < 10 || sysex[0] != 0xF0 || sysex[size - 1] != 0xF7) return false;
    std::vector<uint8_t> p;
    p.reserve(size);
    unsigned bits = 0;
    int count = 0;
    for (size_t i = 1; i + 1 < size; ++i)
    {
        bits |= unsigned(sysex[i] & 0x7F) << count;
        if ((count += 7) >= 8)
        {
            p.push_back(uint8_t(bits));
            bits >>= 8;
            count -= 8;
        }
    }
    if (p.size() < 7 || p[0] != 0x00 || p[1] != 0x59) return false;
    const size_t length = Get(&p[3], 3);
    if (p.size() < 7 + length || p[6 + length] != Checksum(&p[6], length)) return false;
    command = p[2];
    data.assign(p.begin() + 6, p.begin() + 6 + std::ptrdiff_t(length));
    return true;
}
} // namespace smc

// =====================================================================================
// controllers
// =====================================================================================

namespace
{
std::string Lower(std::string s)
{
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}
bool Has(const std::string& s, const char* what) { return s.find(what) != std::string::npos; }

bool IsSmc(const std::string& name)
{
    const std::string n = Lower(name);
    return Has(n, "smc-pad") || Has(n, "smc pad") || Has(n, "sinco") || Has(n, "m-vave");
}
} // namespace
/// Windows numbers the ports of a device instead of naming them.
bool IsSmcService(const std::string& name)
{
    const std::string n = Lower(name);
    return IsSmc(name) && (Has(n, "private") || n.rfind("midiin2", 0) == 0 || n.rfind("midiout2", 0) == 0);
}
namespace
{
/// The Live and User ports, not the one that leads to the MIDI sockets.
bool IsPush(const std::string& name)
{
    const std::string n = Lower(name);
    return Has(n, "ableton push") && !Has(n, "external") && n.rfind("midiout3", 0) != 0;
}
bool IsPush1(const std::string& name) { return IsPush(name) && !Has(Lower(name), "push 2") && !Has(Lower(name), "push 3"); }
} // namespace

/// What the lights need of a controller. All on the lights' thread.
class LightDevice
{
public:
    LightDevice(PadDevice kind, int width, int cells) : kind(kind), width(width), sent(size_t(cells), kUnknown) {}
    virtual ~LightDevice() = default;
    virtual int NoteOf(int cell) const = 0;
    virtual void Receive(const uint8_t* data, size_t size, double now) = 0;
    /// Whether it takes another colour now.
    virtual bool Ready(double now) = 0;
    virtual bool Send(int cell, Rgb c, double now) = 0;
    /// Keeps the connection; false when it is gone.
    virtual bool Alive(double now) = 0;
    /// The cell a note is played on; the controller's own notes may show that it went to another bank.
    virtual int CellOf(int note, int channel)
    {
        (void)channel;
        for (int i = from; i < from + width * width; ++i)
            if (NoteOf(i) == note) return i;
        return -1;
    }
    /// Its colour before the lights.
    virtual Rgb Own(int cell) const
    {
        (void)cell;
        return {};
    }

    static constexpr int32_t kUnknown = -1;
    static int32_t Key(Rgb c) { return c.r << 16 | c.g << 8 | c.b; }

    const PadDevice kind;
    const int width;           ///< pads in a row
    std::vector<int32_t> sent; ///< per cell: the colour it has
    int from = 0;              ///< the first cell of the bank in front
    std::string name, error;
};

namespace
{
class SmcPad final : public LightDevice
{
public:
    SmcPad(MidiIo& io, int output, int preset)
        : LightDevice(PadDevice::SmcPad, 4, smc::kPadsPerPreset), m_io(io), m_output(output), m_preset(preset)
    {
        from = 32; // notes 36-51, where it starts
    }

    /// Its answers come straight here, not with the host's blocks.
    void Direct() { m_window = 2; }
    bool Ask(const std::vector<uint8_t>& packet) { return !packet.empty() && m_io.Send(m_output, packet.data(), packet.size()); }

    void Receive(const uint8_t* data, size_t size, double now) override
    {
        uint8_t command = 0;
        if (!smc::Parse(data, size, command, m_data)) return;
        m_heard = now;
        if (command == 0x11)
        {
            name.clear();
            for (const uint8_t c : m_data)
                if (c > 32 && c < 127) name += char(c);
            if (name.empty()) name = "SMC-PAD";
        }
        else if (command == 0x23 && m_data.size() > 8)
        {
            const size_t address = m_data[1] | m_data[2] << 8 | m_data[3] << 16, length = m_data.size() - 8;
            if (m_data[0] == 4) state = true;
            else if (m_data[0] == 5 && address == config.size() && address + length <= size_t(smc::kConfig))
                config.insert(config.end(), m_data.begin() + 8, m_data.end());
        }
        else if (command == 0x00 && !m_data.empty() && !m_waiting.empty())
        {
            const Waiting w = m_waiting.front();
            m_waiting.pop_front();
            if (m_data[0] == 0) m_refused = 0;
            else
            {
                sent[size_t(w.cell)] = kUnknown;
                ++m_refused;
            }
        }
    }

    bool Ready(double now) override
    {
        if (!m_waiting.empty() && now - m_waiting.front().at > 0.25) Forget(true);
        return m_waiting.size() < m_window;
    }

    bool Send(int cell, Rgb c, double now) override
    {
        m_waiting.push_back({cell, now});
        sent[size_t(cell)] = Key(c);
        return Ask(smc::Colour(m_preset, cell, c));
    }

    bool Alive(double now) override
    {
        if (m_refused > 32)
        {
            error = "The SMC-PAD refuses the colours. Switch it off and on.";
            return false;
        }
        if (now - m_polled > 0.5)
        {
            m_polled = now;
            if (!Ask(smc::Read(4, 0, 12))) return false;
        }
        return now - m_heard < 2.5;
    }

    /// As its configuration says, or in order from 4 (36 on the first pad of the bank it starts with).
    int NoteOf(int cell) const override { return inOrder ? 4 + cell : config[RecordOf(cell) + 1]; }

    /// After reading: a bank whose pads have no notes of their own says nothing about them.
    void CheckNotes()
    {
        std::array<bool, 256> seen{};
        for (int i = from; i < from + 16; ++i)
        {
            bool& s = seen[size_t(NoteOf(i)) & 255];
            if (s || NoteOf(i) > 127) inOrder = true;
            s = true;
            if (inOrder) break;
        }
    }
    std::string NotesText() const
    {
        std::string s = inOrder ? "notes in order, its own say: " : "notes: ";
        for (int i = from; i < from + 16; ++i) s += std::to_string(config[RecordOf(i) + 1]) + " ";
        char hex[4];
        s += "| first pad:";
        for (int i = 0; i < smc::kRecord; ++i) std::snprintf(hex, sizeof hex, " %02X", config[RecordOf(from) + size_t(i)]), s += hex;
        return s;
    }

    int CellOf(int note, int channel) override
    {
        const int here = LightDevice::CellOf(note, channel);
        if (here >= 0) return here;
        bool known = false;
        for (int i = 0; i < smc::kPadsPerPreset; ++i)
            if (NoteOf(i) == note)
            {
                known = true;
                if (channel != 9 && channel != config[RecordOf(i)]) continue; // another keyboard's
                from = i / 16 * 16;
                return i;
            }
        if (known) return -1;
        // none of its pads should play this note, and yet: the pad in its place then, and when the
        // note fits the bank in order, all of them so
        if (note >= 4 + from && note < 4 + from + 16) inOrder = true;
        return from + ((note - 36) % 16 + 16) % 16;
    }

    Rgb Own(int cell) const override
    {
        const uint8_t* c = &config[RecordOf(cell) + smc::kRgb];
        return {c[0], c[1], c[2]};
    }

    /// Stops waiting for the answers; lost: the colours may not have arrived.
    void Forget(bool lost)
    {
        if (lost)
        {
            for (const auto& w : m_waiting) sent[size_t(w.cell)] = kUnknown;
            m_window = std::max<size_t>(1, m_window - 1);
        }
        m_waiting.clear();
    }

    std::vector<uint8_t> config; ///< as read, in order
    bool state = false;
    bool inOrder = false; ///< the notes it plays are not those of its configuration

private:
    size_t RecordOf(int cell) const { return size_t(m_preset * smc::kPreset + smc::kPads + cell * smc::kRecord); }
    struct Waiting
    {
        int cell;
        double at;
    };
    MidiIo& m_io;
    const int m_output, m_preset;
    size_t m_window = 4; ///< colours on their way; more when the answers come through the host's blocks
    std::deque<Waiting> m_waiting;
    std::vector<uint8_t> m_data;
    double m_heard = 0, m_polled = 0;
    int m_refused = 0;
};

class Push final : public LightDevice
{
public:
    Push(MidiIo& io, std::vector<int> outputs, PadDevice kind) : LightDevice(kind, 8, 64), m_io(io), m_outputs(std::move(outputs))
    {
        name = kind == PadDevice::Push1 ? "Push 1" : "Push";
        for (auto& p : m_palette) p = kUnknown;
        // known without asking
        m_palette[0] = 0;
        m_palette[122] = 0xCCCCCC;
        m_palette[123] = 0x404040;
        m_palette[125] = 0x0000FF;
        m_palette[126] = 0x00FF00;
        m_palette[127] = 0xFF0000;
    }

    void AskPalette(int index)
    {
        const uint8_t m[] = {0xF0, 0x00, 0x21, 0x1D, 0x01, 0x01, 0x04, uint8_t(index), 0xF7};
        ToAll(m, sizeof(m));
    }

    void Receive(const uint8_t* d, size_t size, double) override
    {
        if (size < 15 || d[1] != 0x00 || d[2] != 0x21 || d[3] != 0x1D || d[6] != 0x04) return;
        auto Value = [&](size_t i) { return (d[i] & 0x7F) | (d[i + 1] & 1) << 7; };
        m_palette[d[7] & 0x7F] = Value(8) << 16 | Value(10) << 8 | Value(12);
    }

    bool Ready(double) override { return true; }
    bool Alive(double) override { return m_ok; }
    int NoteOf(int cell) const override { return 36 + cell; }

    bool Send(int cell, Rgb c, double) override
    {
        sent[size_t(cell)] = Key(c);
        if (kind == PadDevice::Push1)
        {
            const uint8_t m[] = {0xF0, 0x47, 0x7F, 0x15, 0x04, 0x00, 0x08, uint8_t(cell), 0x00, uint8_t(c.r >> 4), uint8_t(c.r & 15),
                                 uint8_t(c.g >> 4), uint8_t(c.g & 15), uint8_t(c.b >> 4), uint8_t(c.b & 15), 0xF7};
            return ToAll(m, sizeof(m));
        }
        const uint8_t m[] = {0x90, uint8_t(36 + cell), uint8_t(Nearest(c))};
        return ToAll(m, sizeof(m));
    }

private:
    bool ToAll(const uint8_t* d, size_t size)
    {
        // Live and User port: the one that is not in front ignores it
        bool any = false;
        for (const int o : m_outputs) any = m_io.Send(o, d, size) || any;
        return m_ok = any;
    }
    int Nearest(Rgb c) const
    {
        int best = 0;
        long distance = 1L << 30;
        for (int i = 0; i < 128; ++i)
        {
            if (m_palette[size_t(i)] == kUnknown) continue;
            const int p = m_palette[size_t(i)], r = (p >> 16) - c.r, g = ((p >> 8) & 255) - c.g, b = (p & 255) - c.b;
            const long d = 2L * r * r + 4L * g * g + 3L * b * b;
            if (d < distance) distance = d, best = i;
        }
        return best;
    }
    MidiIo& m_io;
    std::vector<int> m_outputs;
    std::array<int32_t, 128> m_palette{};
    bool m_ok = true;
};
} // namespace

// =====================================================================================
// the lights
// =====================================================================================

PadLights::PadLights(const Engine& engine, std::unique_ptr<MidiIo> io, const PadLightsSettings& settings)
    : m_engine(engine), m_io(std::move(io)), m_settings(settings), m_wanted(settings)
{
    if (settings.on && (settings.device == PadDevice::Auto || settings.device == PadDevice::SmcPad))
    {
        OpenInputs(false);
        m_fresh = true;
    }
    m_thread = std::thread([this] { Run(); });
}

PadLights::~PadLights()
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_quit = true;
    }
    m_wake.notify_all();
    m_thread.join();
}

void PadLights::Set(const PadLightsSettings& s)
{
    if (s == m_settings) return;
    m_settings = s;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_wanted = s;
    }
    m_wake.notify_all();
}

void PadLights::SetLooks(const Looks& looks)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_looks = looks;
}

PadLights::Status PadLights::GetStatus() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_status;
}

void PadLights::SetStatus(State state, std::string text, PadDevice device)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_status = {state, std::move(text), device};
}

void PadLights::Note(int note, int velocity, int channel)
{
    const uint32_t w = m_noteWrite.load(std::memory_order_relaxed);
    m_notes[w % m_notes.size()].store(uint32_t(note & 127) | uint32_t(velocity & 127) << 8 | uint32_t(channel & 15) << 16, std::memory_order_relaxed);
    m_noteWrite.store(w + 1, std::memory_order_release);
}

void PadLights::Sysex(const uint8_t* data, size_t size)
{
    const uint32_t w = m_sysexWrite.load(std::memory_order_relaxed);
    if (!data || size < 3 || size > m_sysex[0].bytes.size() || m_ownAnswers.load(std::memory_order_relaxed)) return;
    if (w - m_sysexRead.load(std::memory_order_acquire) >= m_sysex.size()) return;
    SysexSlot& slot = m_sysex[w % m_sysex.size()];
    std::copy(data, data + size, slot.bytes.begin());
    slot.size = uint32_t(size);
    m_sysexWrite.store(w + 1, std::memory_order_release);
}

/// The port the SMC-PAD should answer on, if it can be had: only that one, as another would take the
/// notes away from the host. all: every port of it that nobody has, when it did not answer so.
void PadLights::OpenInputs(bool all)
{
    for (const auto& name : m_io->Inputs())
    {
        if (!IsSmc(name) || !(all || IsSmcService(name)) || std::find(m_ownInputs.begin(), m_ownInputs.end(), name) != m_ownInputs.end()) continue;
        const bool opened = m_io->OpenInput(name, [this, name](const uint8_t* d, size_t n) {
            if (d[0] != 0xF0) return;
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                if (m_inbox.size() < 256) m_inbox.push_back({name, {d, d + n}});
            }
            m_wake.notify_all();
        });
        if (opened) m_ownInputs.push_back(name);
        Log("input " + name + (opened ? ": opened by the lights" : ": the host or another program has it"));
    }
}

void PadLights::Log(const std::string& line)
{
    char at[24];
    std::snprintf(at, sizeof(at), "%8.3f  ", Now());
    std::lock_guard<std::mutex> lock(m_mutex);
    m_log.push_back(at + line);
    if (m_log.size() > 300) m_log.pop_front();
}

void PadLights::LogMessage(const std::string& from, const uint8_t* data, size_t size)
{
    std::string line = "from " + from + ", " + std::to_string(size) + " bytes:";
    char hex[4];
    for (size_t i = 0; i < std::min<size_t>(size, 24); ++i) std::snprintf(hex, sizeof(hex), " %02X", data[i]), line += hex;
    Log(line + (size > 24 ? " ..." : ""));
}

std::string PadLights::Report()
{
    auto Names = [](const std::vector<std::string>& v) {
        std::string s;
        for (const auto& n : v) s += (s.empty() ? "" : " | ") + n;
        return s.empty() ? std::string("none") : s;
    };
    std::string r = "SampleCloud Beats " SCBEATS_VERSION ", pad lights\ninputs:  " + Names(m_io->Inputs()) + "\noutputs: " + Names(m_io->Outputs());
    std::lock_guard<std::mutex> lock(m_mutex);
    r += "\nsettings: " + std::string(m_wanted.on ? "on" : "off") + ", output " + (m_wanted.output.empty() ? "by name" : m_wanted.output) + ", " +
         PadDeviceName(m_wanted.device) + ", preset " + std::to_string(m_wanted.preset + 1) + ", " + PadEffectName(m_wanted.effect) + "\nstatus: " + m_status.text + "\n";
    for (const auto& line : m_log) r += line + "\n";
    return r;
}

template <typename Until>
bool PadLights::Receive(double seconds, Until until)
{
    const double end = Now() + seconds;
    for (;;)
    {
        std::vector<Mail> inbox;
        bool quit;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            inbox.swap(m_inbox);
            quit = m_quit;
        }
        if (m_device)
            for (const auto& m : inbox)
            {
                uint8_t command;
                std::vector<uint8_t> data;
                if (smc::Parse(m.bytes.data(), m.bytes.size(), command, data)) m_ownAnswers = true;
                if (m_logInput) LogMessage(m.port, m.bytes.data(), m.bytes.size());
                m_device->Receive(m.bytes.data(), m.bytes.size(), Now());
            }
        for (uint32_t r = m_sysexRead.load(std::memory_order_relaxed); r != m_sysexWrite.load(std::memory_order_acquire); ++r)
        {
            const SysexSlot& slot = m_sysex[r % m_sysex.size()];
            if (m_device && m_logInput) LogMessage("the host", slot.bytes.data(), slot.size);
            if (m_device) m_device->Receive(slot.bytes.data(), slot.size, Now());
            m_sysexRead.store(r + 1, std::memory_order_release);
        }
        if (until()) return true;
        if (quit && seconds > 0.1) return false;
        if (Now() >= end) return false;
        std::unique_lock<std::mutex> lock(m_mutex);
        m_wake.wait_for(lock, std::chrono::milliseconds(1), [this] { return !m_inbox.empty(); });
    }
}

bool PadLights::Connect(const PadLightsSettings& s)
{
    if (!m_fresh)
    {
        m_io->CloseAll();
        m_ownInputs.clear();
        m_ownAnswers = false;
    }
    m_fresh = false;
    const auto outputs = m_io->Outputs();
    const bool chosen = !s.output.empty();
    if (chosen && std::find(outputs.begin(), outputs.end(), s.output) == outputs.end())
    {
        SetStatus(State::Looking, "Waiting for " + s.output + ".");
        return false;
    }

    PadDevice kind = s.device;
    if (kind == PadDevice::Auto)
        for (const auto& name : outputs)
        {
            if (chosen && name != s.output) continue;
            if (IsSmc(name)) kind = PadDevice::SmcPad;
            else if (IsPush1(name)) kind = PadDevice::Push1;
            else if (IsPush(name)) kind = PadDevice::Push2;
            if (kind != PadDevice::Auto) break;
        }
    if (kind == PadDevice::Auto)
    {
        SetStatus(State::Looking, chosen ? "Which controller is on this output? Choose it above." : "No controller with lights found. Connect it by USB.");
        return false;
    }

    std::vector<std::string> ports;
    if (chosen) ports.push_back(s.output);
    if (kind == PadDevice::SmcPad)
    {
        for (const bool service : {true, false})
            for (const auto& name : outputs)
                if (IsSmc(name) && IsSmcService(name) == service && name != s.output) ports.push_back(name);
    }
    else if (!chosen)
        for (const auto& name : outputs)
            if (kind == PadDevice::Push1 ? IsPush1(name) : IsPush(name) && !IsPush1(name)) ports.push_back(name);
    if (ports.empty())
    {
        SetStatus(State::Looking, std::string("No ") + PadDeviceName(kind) + " found. Connect it by USB.");
        return false;
    }

    std::vector<int> open;
    std::string openName;
    if (kind != PadDevice::SmcPad)
    {
        for (const auto& name : ports)
            if (const int o = m_io->OpenOutput(name); o >= 0) open.push_back(o);
        if (open.empty())
        {
            SetStatus(State::Problem, "Another program uses the Push. Close Ableton Live.");
            return false;
        }
        m_device = std::make_unique<Push>(*m_io, open, kind);
        if (kind == PadDevice::Push2)
        {
            auto& push = static_cast<Push&>(*m_device);
            for (int i = 0; i < 128; ++i)
            {
                push.AskPalette(i);
                if (i % 4 == 3) Receive(0.01, [] { return false; });
            }
            Receive(0.15, [] { return false; });
        }
        SetStatus(State::Connected, "Connected: " + ports.front(), kind);
        return true;
    }

    // the SMC-PAD: which of its ports answers, then its whole configuration, which it wants read
    // before it takes colours
    OpenInputs(m_silent >= 2);
    bool opened = false;
    SmcPad* pad = nullptr;
    for (const auto& name : ports)
    {
        const int o = m_io->OpenOutput(name);
        Log("output " + name + (o < 0 ? ": another program has it" : ": asked who it is"));
        if (o < 0) continue;
        opened = true;
        m_logInput = true;
        auto device = std::make_unique<SmcPad>(*m_io, o, s.preset);
        pad = device.get();
        m_device = std::move(device);
        if (pad->Ask(smc::Packet(0x11, {})) && Receive(0.8, [&] { return !pad->name.empty(); }))
        {
            openName = name;
            break;
        }
        pad = nullptr;
        m_device.reset();
    }
    m_logInput = false;
    if (!pad)
    {
        if (opened) ++m_silent;
        Log(opened ? "no answer" : "no output could be opened");
        SetStatus(State::Problem, opened ? "The SMC-PAD does not answer. Close MidiSuite and other music programs, and plug it in again."
                                         : "Another program uses the SMC-PAD. Close MidiSuite and other music programs.");
        return false;
    }
    m_silent = 0;
    if (m_ownAnswers) pad->Direct();
    Log("answered: " + pad->name + " at " + openName + (m_ownAnswers ? ", directly" : ", through the host"));
    SetStatus(State::Looking, "Reading the SMC-PAD...");
    auto ReadPart = [&](uint8_t region, uint32_t address, uint32_t length, auto done) {
        for (int attempt = 0; attempt < 3; ++attempt)
            if (pad->Ask(smc::Read(region, address, length)) && Receive(0.7, done)) return true;
        return false;
    };
    bool ok = ReadPart(4, 0, 12, [&] { return pad->state; });
    while (ok && pad->config.size() < size_t(smc::kConfig))
    {
        const size_t at = pad->config.size();
        ok = ReadPart(5, uint32_t(at), uint32_t(std::min<size_t>(smc::kChunk, smc::kConfig - at)), [&] { return pad->config.size() > at; });
    }
    if (!ok)
    {
        Log("reading stopped at " + std::to_string(pad->config.size()) + (pad->state ? "" : ", no state"));
        m_device.reset();
        SetStatus(State::Problem, "Reading the SMC-PAD failed. Plug it in again.");
        return false;
    }
    pad->CheckNotes();
    Log("read, ready; " + pad->NotesText());
    m_notesLogged = 0;
    for (int i = 0; i < smc::kPadsPerPreset; ++i) pad->sent[size_t(i)] = LightDevice::Key(pad->Own(i));
    SetStatus(State::Connected, "Connected: " + pad->name + ", " + openName, kind);
    return true;
}

void PadLights::Disconnect(bool quitting)
{
    if (m_device)
    {
        // its own colours again, the bank in front first. When the program closes, the host may pass
        // on no more answers: then they go out a few milliseconds apart
        const int cells = int(m_device->sent.size());
        const double end = Now() + 1.5, wait = quitting && !m_ownAnswers ? 0.004 : 0.06;
        for (int i = 0; i < cells && Now() < end; ++i)
        {
            const int cell = (m_device->from + i) % cells;
            const Rgb own = m_device->Own(cell);
            if (m_device->sent[size_t(cell)] == LightDevice::Key(own)) continue;
            if (!Receive(wait, [&] { return m_device->Ready(Now()); }) && m_device->kind == PadDevice::SmcPad)
                static_cast<SmcPad&>(*m_device).Forget(false);
            if (!m_device->Send(cell, own, Now())) break;
        }
        Receive(0.05, [] { return false; });
        m_device.reset();
    }
    m_io->CloseAll();
    m_ownInputs.clear();
    m_ownAnswers = false;
    m_silent = 0;
}

void PadLights::MapPads(const Looks& looks)
{
    m_padOf.assign(m_device->sent.size(), -1);
    for (size_t c = 0; c < m_padOf.size(); ++c)
        for (size_t p = 0; p < looks.size(); ++p)
            if (looks[p].note == m_device->NoteOf(int(c)) && (m_padOf[c] < 0 || (looks[p].sound && !looks[size_t(m_padOf[c])].sound))) m_padOf[c] = int(p);
}

void PadLights::AddHit(int cell, int velocity, double now)
{
    if (cell < 0) return;
    const float strength = 0.25f + 0.75f * float(velocity) / 127.0f;
    for (auto& h : m_hits)
        if (h.cell == cell && now - h.at < 0.04) // the same hit: as a note and as the pad's
        {
            h.strength = std::max(h.strength, strength);
            return;
        }
    m_hits.push_back({cell, strength, now, ++m_hitSerial});
    if (m_hits.size() > 24) m_hits.pop_front();
}

void PadLights::TakeHits(const PadLightsSettings& s, double now)
{
    const uint32_t w = m_noteWrite.load(std::memory_order_acquire);
    if (w - m_noteRead > m_notes.size()) m_noteRead = w - uint32_t(m_notes.size());
    for (; m_noteRead != w; ++m_noteRead)
    {
        const uint32_t n = m_notes[m_noteRead % m_notes.size()].load(std::memory_order_relaxed);
        const int first = m_device->NoteOf(m_device->from), cell = m_device->CellOf(int(n & 127), int(n >> 16));
        if (m_device->NoteOf(m_device->from) != first) m_remap = true; // another bank, or other notes than it said
        if (m_notesLogged++ < 60)
            Log("note " + std::to_string(n & 127) + ", channel " + std::to_string((n >> 16) + 1) + ": " + (cell < 0 ? "none of its pads" : "pad " + std::to_string(cell - m_device->from + 1)));
        AddHit(cell, int(n >> 8 & 127), now);
    }
    // pads played in the window, from the keyboard, or started by Live
    for (size_t p = 0; p < m_seenHits.size(); ++p)
    {
        const uint32_t hits = m_engine.Hits(int(p));
        if (hits == m_seenHits[p]) continue;
        m_seenHits[p] = hits;
        for (int c = m_device->from; c < m_device->from + m_device->width * m_device->width; ++c)
            if (m_padOf[size_t(c)] == int(p)) AddHit(c, 90, now);
    }
    if (const uint32_t tests = m_tests.load(std::memory_order_relaxed); tests != m_testSeen)
    {
        // corners and the middle, each with time to be seen
        m_testSeen = tests;
        m_testHits.clear();
        const int row = m_device->width, e = row - 1, m = row / 2;
        double at = now;
        for (const int cell : {0, e, e * row + e, e * row, m * row + m, (m - 1) * row + m - 1})
        {
            m_testHits.push_back({cell, at});
            at += std::max(0.25, s.lengthMs * 0.0006);
        }
    }
    while (!m_testHits.empty() && m_testHits.front().at <= now)
    {
        AddHit(m_device->from + m_testHits.front().cell, 127, now);
        m_testHits.pop_front();
    }
    while (!m_hits.empty() && now - m_hits.front().at > s.lengthMs / 1000.0) m_hits.pop_front();
}

namespace
{
struct Light
{
    float r = 0, g = 0, b = 0;
};
Light Hue(float h)
{
    h = (h - std::floor(h)) * 6;
    const float x = 255 * (1 - std::fabs(std::fmod(h, 2.0f) - 1));
    switch (int(h) % 6)
    {
    case 0: return {255, x, 0};
    case 1: return {x, 255, 0};
    case 2: return {0, 255, x};
    case 3: return {0, x, 255};
    case 4: return {x, 0, 255};
    default: return {255, 0, x};
    }
}
/// A screen colour for an LED: as strong as it can be, with most of its white taken out.
Light Led(uint32_t rgb)
{
    Light l{float(rgb >> 16 & 255), float(rgb >> 8 & 255), float(rgb & 255)};
    const float white = 0.7f * std::min({l.r, l.g, l.b});
    l = {l.r - white, l.g - white, l.b - white};
    const float k = 255 / std::max(1.0f, std::max({l.r, l.g, l.b}));
    return {l.r * k, l.g * k, l.b * k};
}
Light Blend(Light a, Light b, float k) { return {a.r + (b.r - a.r) * k, a.g + (b.g - a.g) * k, a.b + (b.b - a.b) * k}; }
} // namespace

Rgb PadLights::Colour(const PadLightsSettings& s, const Looks& looks, int cell, double now) const
{
    const int w = m_device->width, bank = w * w;
    auto LookOf = [&](int c) -> const Look* { return m_padOf[size_t(c)] < 0 ? nullptr : &looks[size_t(m_padOf[size_t(c)])]; };
    Light c;
    if (const Look* look = LookOf(cell); look && look->sound)
    {
        // what Live does is always shown: lit while it plays, blinking until it starts or stops
        const bool lit = std::fmod(now, 0.25) < 0.125;
        float level = s.sounds ? 0.16f : 0;
        switch (m_engine.Live(m_padOf[size_t(cell)]))
        {
        case LiveState::Playing: level = 0.7f; break;
        case LiveState::Waiting: level = lit ? 0.5f : 0.04f; break;
        case LiveState::Stopping: level = lit ? 0.7f : 0.16f; break;
        default:
            if (look->latch && m_engine.Playhead(m_padOf[size_t(cell)]) >= 0) level = 0.7f;
            break;
        }
        c = Blend({}, Led(look->color), level);
    }
    if (s.effect != PadEffect::None && cell >= m_device->from && cell < m_device->from + bank)
    {
        const int x = cell % w, y = cell % bank / w;
        for (const Hit& h : m_hits)
        {
            const float a = float((now - h.at) * 1000 / s.lengthMs);
            if (a < 0 || a >= 1 || h.cell < m_device->from || h.cell >= m_device->from + bank) continue;
            const int hx = h.cell % w, hy = h.cell % bank / w;
            const bool self = cell == h.cell;
            const float d = std::hypot(float(x - hx), float(y - hy)), size = float(w), own = float(h.cell % bank) / float(bank);
            float k = 0;
            Light col{255, 255, 255};
            switch (s.effect)
            {
            case PadEffect::Flash: k = self ? (1 - a) * (1 - a) : 0; break;
            case PadEffect::Sound:
                k = self ? 1 - a : 0;
                if (const Look* look = LookOf(h.cell); look && look->sound) col = Led(look->color);
                break;
            case PadEffect::Rings:
                k = std::max(0.0f, 1 - std::fabs(d - a * size * 1.2f)) * (1 - a);
                col = Hue(own + a * 0.3f);
                break;
            case PadEffect::Cross:
                if (x == hx || y == hy) k = std::pow(std::max(0.0f, 1 - a * (1 + 0.35f * float(std::abs(x - hx) + std::abs(y - hy)))), 1.5f);
                col = Hue(own);
                break;
            case PadEffect::Sparks:
            {
                uint32_t n = uint32_t(cell % bank + 1) * 2654435761u ^ h.serial * 40503u;
                n = (n ^ n >> 15) * 2246822519u;
                const float q = float((n ^ n >> 13) & 0xFFFF) / 65536.0f;
                if (self) k = (1 - a) * (1 - a);
                else
                {
                    if (q > 0.55f) k = std::max(0.0f, 1 - std::fabs(a - (q - 0.35f)) * 5);
                    col = Hue(q * 7);
                }
                break;
            }
            case PadEffect::Rainbow:
                if (d <= a * size * 1.6f) k = 1 - a;
                col = Hue(d / size - a);
                break;
            case PadEffect::None: break;
            }
            c = Blend(c, col, k * h.strength);
        }
    }
    auto Byte = [](float v) { return uint8_t(std::clamp(v + 0.5f, 0.0f, 255.0f)); };
    return {Byte(c.r), Byte(c.g), Byte(c.b)};
}

void PadLights::Send(const PadLightsSettings& s, const Looks& looks, double now)
{
    // the largest change first; the banks behind when the one in front is done
    const int cells = int(m_device->sent.size()), bank = m_device->width * m_device->width;
    for (int n = 0; n < 16; ++n)
    {
        if (!Receive(0.003, [&] { return m_device->Ready(Now()); })) return;
        int best = -1, change = 4;
        Rgb color;
        for (int i = 0; i < cells; ++i)
        {
            const int cell = (m_device->from + i) % cells;
            if (i == bank && best >= 0) break;
            const Rgb c = Colour(s, looks, cell, now);
            const int32_t has = m_device->sent[size_t(cell)];
            int d = has == LightDevice::kUnknown ? 1000 : std::abs((has >> 16) - c.r) + std::abs((has >> 8 & 255) - c.g) + std::abs((has & 255) - c.b);
            if (d && !(c.r | c.g | c.b)) d = std::max(d, 5); // dark is dark, not nearly
            if (d > change) change = d, best = cell, color = c;
        }
        if (best < 0 || !m_device->Send(best, color, now)) return;
    }
}

void PadLights::Run()
{
    PadLightsSettings s;
    Looks looks{};
    double retryAt = 0;
    bool first = true;
    for (;;)
    {
        PadLightsSettings wanted;
        Looks newLooks;
        bool quit;
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            if (!m_device)
            {
                const auto wait = !s.on && !first ? std::chrono::milliseconds(500) : std::chrono::milliseconds(int(std::clamp((retryAt - Now()) * 1000, 0.0, 2000.0)));
                m_wake.wait_for(lock, wait, [&] { return m_quit || !(m_wanted == s); });
            }
            wanted = m_wanted;
            newLooks = m_looks;
            quit = m_quit;
        }
        if (quit)
        {
            Disconnect(true);
            return;
        }
        const bool reconnect = first || wanted.on != s.on || wanted.output != s.output || wanted.device != s.device || wanted.preset != s.preset;
        if (reconnect)
        {
            if (!first) Disconnect(false);
            retryAt = 0;
            if (!wanted.on) SetStatus(State::Off, {});
        }
        s = wanted;
        first = false;
        if (!s.on) continue;
        if (!m_device)
        {
            if (Now() < retryAt) continue;
            if (!Connect(s))
            {
                m_io->CloseAll();
                m_ownInputs.clear();
                m_ownAnswers = false;
                retryAt = Now() + 2;
                continue;
            }
            for (size_t p = 0; p < m_seenHits.size(); ++p) m_seenHits[p] = m_engine.Hits(int(p));
            m_noteRead = m_noteWrite.load(std::memory_order_acquire);
            m_hits.clear();
            m_testHits.clear();
            m_testSeen = m_tests.load(std::memory_order_relaxed);
            looks = newLooks;
            MapPads(looks);
        }
        else if (!std::equal(looks.begin(), looks.end(), newLooks.begin(),
                             [](const Look& a, const Look& b) { return a.note == b.note && a.color == b.color && a.sound == b.sound && a.latch == b.latch; }))
        {
            looks = newLooks;
            MapPads(looks);
        }
        Receive(0.004, [&] { return m_device->Ready(Now()); });
        const double now = Now();
        if (!m_device->Alive(now))
        {
            SetStatus(State::Looking, m_device->error.empty() ? "The connection to the controller was lost. Looking for it..." : m_device->error);
            Log("lost: " + (m_device->error.empty() ? std::string("no answer any more") : m_device->error));
            m_device.reset();
            m_io->CloseAll();
            m_ownInputs.clear();
            m_ownAnswers = false;
            retryAt = Now() + 1;
            continue;
        }
        TakeHits(s, now);
        if (std::exchange(m_remap, false)) MapPads(looks);
        Send(s, looks, now);
        // nothing moves faster than this on a pad
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

} // namespace scbeats
