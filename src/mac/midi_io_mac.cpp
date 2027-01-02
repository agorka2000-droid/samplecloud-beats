// MIDI ports through CoreMIDI (midi_io.h).

#include "../midi_io.h"

#include <CoreMIDI/CoreMIDI.h>

#include <map>

namespace scbeats
{
namespace
{
std::string NameOf(MIDIObjectRef object)
{
    CFStringRef s = nullptr;
    if (MIDIObjectGetStringProperty(object, kMIDIPropertyDisplayName, &s) != noErr || !s) return {};
    char text[512] = {};
    CFStringGetCString(s, text, sizeof(text), kCFStringEncodingUTF8);
    CFRelease(s);
    return text;
}

struct Listed
{
    std::string name;
    MIDIEndpointRef endpoint;
};

std::vector<Listed> List(bool input)
{
    std::vector<Listed> res;
    std::map<std::string, int> seen;
    const ItemCount count = input ? MIDIGetNumberOfSources() : MIDIGetNumberOfDestinations();
    for (ItemCount i = 0; i < count; ++i)
    {
        const MIDIEndpointRef e = input ? MIDIGetSource(i) : MIDIGetDestination(i);
        const std::string name = NameOf(e);
        const int n = ++seen[name];
        res.push_back({n == 1 ? name : name + " (" + std::to_string(n) + ")", e});
    }
    return res;
}

std::vector<std::string> Names(bool input)
{
    std::vector<std::string> res;
    for (auto& l : List(input)) res.push_back(l.name);
    return res;
}

struct Input
{
    MIDIPortRef port = 0;
    SysexCollector sysex;
    MidiIo::Receiver receiver;
};

void OnPackets(const MIDIPacketList* list, void* refCon, void*)
{
    Input& in = *static_cast<Input*>(refCon);
    const MIDIPacket* p = &list->packet[0];
    for (UInt32 i = 0; i < list->numPackets; ++i, p = MIDIPacketNext(p)) in.sysex.Take(p->data, p->length, in.receiver);
}

class MacMidiIo final : public MidiIo
{
public:
    MacMidiIo() { MIDIClientCreate(CFSTR("SampleCloud Beats pad lights"), nullptr, nullptr, &m_client); }
    ~MacMidiIo() override
    {
        CloseAll();
        if (m_client) MIDIClientDispose(m_client);
    }
    std::vector<std::string> Inputs() override { return Names(true); }
    std::vector<std::string> Outputs() override { return Names(false); }

    int OpenOutput(const std::string& name) override
    {
        if (!m_out && MIDIOutputPortCreate(m_client, CFSTR("out"), &m_out) != noErr) return -1;
        for (auto& l : List(false))
            if (l.name == name)
            {
                m_outputs.push_back(l.endpoint);
                return int(m_outputs.size()) - 1;
            }
        return -1;
    }

    bool OpenInput(const std::string& name, Receiver receiver) override
    {
        for (auto& l : List(true))
        {
            if (l.name != name) continue;
            auto in = std::make_unique<Input>();
            in->receiver = std::move(receiver);
            if (MIDIInputPortCreate(m_client, CFSTR("in"), OnPackets, in.get(), &in->port) != noErr) return false;
            if (MIDIPortConnectSource(in->port, l.endpoint, nullptr) != noErr)
            {
                MIDIPortDispose(in->port);
                return false;
            }
            m_inputs.push_back(std::move(in));
            return true;
        }
        return false;
    }

    bool Send(int output, const uint8_t* data, size_t size) override
    {
        if (output < 0 || size_t(output) >= m_outputs.size() || !data || !size) return false;
        std::vector<Byte> buffer(sizeof(MIDIPacketList) + size + 64);
        auto* list = reinterpret_cast<MIDIPacketList*>(buffer.data());
        MIDIPacket* p = MIDIPacketListInit(list);
        p = MIDIPacketListAdd(list, buffer.size(), p, 0, size, data);
        return p && MIDISend(m_out, m_outputs[size_t(output)], list) == noErr;
    }

    void CloseAll() override
    {
        for (auto& in : m_inputs) MIDIPortDispose(in->port);
        m_inputs.clear();
        m_outputs.clear();
    }

private:
    MIDIClientRef m_client = 0;
    MIDIPortRef m_out = 0;
    std::vector<MIDIEndpointRef> m_outputs;
    std::vector<std::unique_ptr<Input>> m_inputs;
};
} // namespace

std::unique_ptr<MidiIo> MakeMidiIo() { return std::make_unique<MacMidiIo>(); }

} // namespace scbeats
