// Platforms without an editor yet (Linux): the plugin runs with the host's generic
// parameter view. The editor (EditorUi) is portable Dear ImGui; only a window is missing.

#include "editor_platform.h"
#include "editor_window.h"
#include "midi_io.h"

#include <cstdlib>
#include <string>

namespace scbeats
{

const char* EditorWindow::PlatformApi() { return nullptr; }
bool EditorWindow::UsesPhysicalPixels() { return true; }
std::unique_ptr<EditorWindow> EditorWindow::Create(BeatsPlugin&, uint32_t, uint32_t, double) { return nullptr; }

std::unique_ptr<MidiIo> MakeMidiIo() { return nullptr; }

namespace platform
{
std::vector<std::string> PickFiles(void*, const std::string&, const std::string&, const std::vector<std::string>&, bool, const std::string&)
{
    return {};
}
bool OpenFolder(const std::string&) { return false; }
void OpenUrl(const char*) {}
bool DragFileOut(void*, const std::string&, std::function<void()>) { return false; }
} // namespace platform

} // namespace scbeats
