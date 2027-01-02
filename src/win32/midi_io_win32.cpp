// MIDI ports through WinMM (midi_io.h).

#include "../midi_io.h"

#include <windows.h>
#include <mmsystem.h>

#include <array>
#include <atomic>
#include <map>

namespace scbeats
{
namespace
{
std::string Utf8(const wchar_t* w)
{
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return {};
    std::string s(size_t(n - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
    return s;
}

/// Names by WinMM's index.
std::vector<std::string> List(bool input)
{
    std::vector<std::string> names;
    std::map<std::string, int> seen;
    const UINT count = input ? midiInGetNumDevs() : midiOutGetNumDevs();
    for (UINT i = 0; i < count; ++i)
    {
        std::string name;
        if (input)
        {
            MIDIINCAPSW caps{};
            if (midiInGetDevCapsW(i, &caps, sizeof(caps)) == MMSYSERR_NOERROR) name = Utf8(caps.szPname);
        }
        else
        {
            MIDIOUTCAPSW caps{};
            if (midiOutGetDevCapsW(i, &caps, sizeof(caps)) == MMSYSERR_NOERROR) name = Utf8(caps.szPname);
        }
        const int n = ++seen[name];
        names.push_back(n == 1 ? name : name + " (" + std::to_string(n) + ")");
    }
    return names;
}

int IndexOf(bool input, const std::string& name)
{
    const auto names = List(input);
    for (size_t i = 0; i < names.size(); ++i)
        if (!name.empty() && names[i] == name) return int(i);
    return -1;
}

struct Input
{
    HMIDIIN handle = nullptr;
    std::array<MIDIHDR, 4> headers{};
    std::array<std::array<char, 2048>, 4> buffers{};
    std::atomic<bool> closing{false};
    SysexCollector sysex;
    MidiIo::Receiver receiver;
};

struct Output
{
    HMIDIOUT handle = nullptr;
    HANDLE done = nullptr;
};

void CALLBACK OnInput(HMIDIIN, UINT message, DWORD_PTR instance, DWORD_PTR param, DWORD_PTR)
{
    Input& in = *reinterpret_cast<Input*>(instance);
    if (message == MIM_DATA)
    {
        const uint8_t b[3] = {uint8_t(param), uint8_t(param >> 8), uint8_t(param >> 16)};
        if (b[0] >= 0x80 && b[0] < 0xF0) in.receiver(b, (b[0] & 0xF0) == 0xC0 || (b[0] & 0xF0) == 0xD0 ? 2 : 3);
        return;
    }
    if (message != MIM_LONGDATA && message != MIM_LONGERROR) return;
    auto* header = reinterpret_cast<MIDIHDR*>(param);
    if (message == MIM_LONGDATA) in.sysex.Take(reinterpret_cast<const uint8_t*>(header->lpData), header->dwBytesRecorded, in.receiver);
    else in.sysex.Clear();
    // midiInReset gives every buffer back empty: one put in again then would keep the port open
    if (!in.closing && header->dwBytesRecorded > 0) midiInAddBuffer(in.handle, header, sizeof(MIDIHDR));
}

class WinMidiIo final : public MidiIo
{
public:
    ~WinMidiIo() override { CloseAll(); }
    std::vector<std::string> Inputs() override { return List(true); }
    std::vector<std::string> Outputs() override { return List(false); }

    int OpenOutput(const std::string& name) override
    {
        const int index = IndexOf(false, name);
        if (index < 0) return -1;
        Output out;
        out.done = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!out.done) return -1;
        if (midiOutOpen(&out.handle, UINT(index), reinterpret_cast<DWORD_PTR>(out.done), 0, CALLBACK_EVENT) != MMSYSERR_NOERROR)
        {
            CloseHandle(out.done);
            return -1;
        }
        // short waits between colours: Windows would round them up to 16 ms
        if (m_outputs.empty()) timeBeginPeriod(1);
        m_outputs.push_back(out);
        return int(m_outputs.size()) - 1;
    }

    bool OpenInput(const std::string& name, Receiver receiver) override
    {
        const int index = IndexOf(true, name);
        if (index < 0) return false;
        auto in = std::make_unique<Input>();
        in->receiver = std::move(receiver);
        if (midiInOpen(&in->handle, UINT(index), reinterpret_cast<DWORD_PTR>(&OnInput), reinterpret_cast<DWORD_PTR>(in.get()), CALLBACK_FUNCTION) !=
            MMSYSERR_NOERROR)
            return false;
        for (size_t i = 0; i < in->headers.size(); ++i)
        {
            MIDIHDR& h = in->headers[i];
            h.lpData = in->buffers[i].data();
            h.dwBufferLength = DWORD(in->buffers[i].size());
            if (midiInPrepareHeader(in->handle, &h, sizeof(h)) == MMSYSERR_NOERROR) midiInAddBuffer(in->handle, &h, sizeof(h));
        }
        const bool started = midiInStart(in->handle) == MMSYSERR_NOERROR;
        if (started) m_inputs.push_back(std::move(in));
        else Close(*in);
        return started;
    }

    bool Send(int output, const uint8_t* data, size_t size) override
    {
        if (output < 0 || size_t(output) >= m_outputs.size() || !data || !size) return false;
        const Output& out = m_outputs[size_t(output)];
        if (data[0] != 0xF0)
        {
            DWORD m = 0;
            for (size_t i = 0; i < size && i < 3; ++i) m |= DWORD(data[i]) << (8 * i);
            return midiOutShortMsg(out.handle, m) == MMSYSERR_NOERROR;
        }
        std::vector<char> copy(data, data + size);
        MIDIHDR h{};
        h.lpData = copy.data();
        h.dwBufferLength = h.dwBytesRecorded = DWORD(copy.size());
        if (midiOutPrepareHeader(out.handle, &h, sizeof(h)) != MMSYSERR_NOERROR) return false;
        bool ok = midiOutLongMsg(out.handle, &h, sizeof(h)) == MMSYSERR_NOERROR;
        if (ok)
        {
            const ULONGLONG limit = GetTickCount64() + 1000;
            while (!(static_cast<volatile DWORD&>(h.dwFlags) & MHDR_DONE))
            {
                if (GetTickCount64() > limit)
                {
                    midiOutReset(out.handle); // unplugged: the driver gives the buffer back
                    ok = false;
                    break;
                }
                WaitForSingleObject(out.done, 20);
            }
        }
        midiOutUnprepareHeader(out.handle, &h, sizeof(h));
        return ok;
    }

    void CloseAll() override
    {
        for (auto& in : m_inputs) Close(*in);
        m_inputs.clear();
        for (auto& out : m_outputs)
        {
            midiOutReset(out.handle);
            midiOutClose(out.handle);
            CloseHandle(out.done);
        }
        if (!m_outputs.empty()) timeEndPeriod(1);
        m_outputs.clear();
    }

private:
    static void Close(Input& in)
    {
        in.closing = true;
        midiInReset(in.handle);
        for (auto& h : in.headers)
            if (h.dwFlags & MHDR_PREPARED) midiInUnprepareHeader(in.handle, &h, sizeof(h));
        midiInClose(in.handle);
    }

    std::vector<std::unique_ptr<Input>> m_inputs;
    std::vector<Output> m_outputs;
};
} // namespace

std::unique_ptr<MidiIo> MakeMidiIo() { return std::make_unique<WinMidiIo>(); }

} // namespace scbeats
