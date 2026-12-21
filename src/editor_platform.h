#pragma once
// OS services the editor needs. One implementation per platform (win32/editor_platform_win32.cpp,
// mac/editor_platform_mac.mm; editor_none.cpp on Linux for now).

#include <functional>
#include <string>
#include <vector>

namespace scbeats::platform
{

/// Native "open files" dialog, modal to nativeParent (HWND / NSView* / X11 Window).
/// filterName / patterns: "Audio files", {"*.wav", "*.flac"}. Returns UTF-8 paths; empty if cancelled.
std::vector<std::string> PickFiles(void* nativeParent, const std::string& title, const std::string& filterName,
                                   const std::vector<std::string>& patterns, bool multiple, const std::string& initialUtf8Folder);

/// Shows a folder in the file manager; false if it is not there or could not be opened.
bool OpenFolder(const std::string& utf8Path);

/// Opens a URL in the default browser.
void OpenUrl(const char* url);

/// Drags a file out of the editor into another program (a track in a DAW, a folder), while the left
/// button is held. nativeView: the editor's HWND / NSView*. Windows: returns when it was let go
/// (the system's drag loop); macOS: returns at once. `ended` runs on the main thread when the drag is
/// over, unless it could not start (false).
bool DragFileOut(void* nativeView, const std::string& utf8Path, std::function<void()> ended);

} // namespace scbeats::platform
