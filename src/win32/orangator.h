#pragma once

#include "../audio_file.h"

namespace scbeats
{
class BeatsPlugin;
struct SoundInfo;

// The DAW owns the UI thread and message loop. No cross-module C++ objects.
class OrangatorWindow
{
public:
    OrangatorWindow();
    ~OrangatorWindow();
    bool Active() const { return m_state != nullptr; }
    bool Open(BeatsPlugin& plugin, void* parent, int pad);
    void Close();
    void Stop();
    void Resize(int width, int height);
    void Tick();
    bool RequestApply();
    static AudioPtr Restore(const SoundInfo& source, std::string& error);

private:
    struct State;
    std::unique_ptr<State> m_state;
};
} // namespace scbeats
