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
    int Pad() const;
    void Resize(int width, int height) { Place(0, 0, width, height, true); }
    /// Where it is in the parent. Hidden while a menu or a window of Beats has to be in front of it.
    void Place(int x, int y, int width, int height, bool visible);
    void Tick();
    bool RequestApply();
    static AudioPtr Restore(const SoundInfo& source, std::string& error);

private:
    struct State;
    std::unique_ptr<State> m_state;
};
} // namespace scbeats
