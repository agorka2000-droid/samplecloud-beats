#pragma once
// MIDI ports of this computer, opened by the plugin itself: the pad lights talk to a controller's own
// port, which no host passes on. Nothing in here throws.

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace scbeats
{

class MidiIo
{
public:
    /// One whole message: a short one, or sysex from F0 to F7. Called on a thread of the system's.
    using Receiver = std::function<void(const uint8_t* data, size_t size)>;

    virtual ~MidiIo() = default;
    /// The ports there are now, by name; a second port of the same name is "Name (2)". Any thread.
    virtual std::vector<std::string> Inputs() = 0;
    virtual std::vector<std::string> Outputs() = 0;
    // The rest from one thread at a time.
    /// A number for the port, -1 when it is not there or another program has it.
    virtual int OpenOutput(const std::string& name) = 0;
    /// False when it cannot be opened (on Windows also when this or another program has it open).
    virtual bool OpenInput(const std::string& name, Receiver receiver) = 0;
    virtual bool Send(int output, const uint8_t* data, size_t size) = 0;
    virtual void CloseAll() = 0;
};

/// nullptr where there is none (Linux). Create it on the main thread (CoreMIDI).
std::unique_ptr<MidiIo> MakeMidiIo();

/// Puts sysex together from pieces; a realtime byte inside one is left out.
class SysexCollector
{
public:
    template <typename Done>
    void Take(const uint8_t* data, size_t size, Done&& done)
    {
        for (size_t i = 0; i < size; ++i)
        {
            const uint8_t b = data[i];
            if (b >= 0xF8) continue;
            if (b == 0xF0)
            {
                m_bytes.assign(1, b);
                continue;
            }
            if (m_bytes.empty()) continue;
            if ((b & 0x80) && b != 0xF7) m_bytes.clear();
            else if (m_bytes.size() < 65536) m_bytes.push_back(b);
            else m_bytes.clear();
            if (b == 0xF7 && !m_bytes.empty())
            {
                done(m_bytes.data(), m_bytes.size());
                m_bytes.clear();
            }
        }
    }
    void Clear() { m_bytes.clear(); }

private:
    std::vector<uint8_t> m_bytes;
};

} // namespace scbeats
