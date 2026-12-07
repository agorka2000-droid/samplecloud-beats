#include "../editor_platform.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <filesystem>

namespace fs = std::filesystem;

namespace scbeats::platform
{

namespace
{
std::wstring Utf8ToWide(const std::string& s)
{
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    std::wstring w(size_t(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), n);
    return w;
}

std::string WideToUtf8(const wchar_t* w)
{
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return {};
    std::string s(size_t(n - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
    return s;
}

} // namespace

std::vector<std::string> PickFiles(void* nativeParent, const std::string& title, const std::string& filterName,
                                   const std::vector<std::string>& patterns, bool multiple, const std::string& initialUtf8Folder)
{
    // The host's UI thread is normally STA already; initialize COM only if it is not.
    const HRESULT coInit = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    std::vector<std::string> result;
    IFileOpenDialog* dlg = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg))))
    {
        std::string joined;
        for (const auto& p : patterns) joined += (joined.empty() ? "" : ";") + p;
        const std::wstring name = Utf8ToWide(filterName), spec = Utf8ToWide(joined);
        const COMDLG_FILTERSPEC filters[] = {{name.c_str(), spec.c_str()}, {L"All files (*.*)", L"*.*"}};
        dlg->SetFileTypes(UINT(std::size(filters)), filters);
        dlg->SetTitle(Utf8ToWide(title).c_str());
        DWORD opts = 0;
        dlg->GetOptions(&opts);
        dlg->SetOptions(opts | FOS_FILEMUSTEXIST | FOS_FORCEFILESYSTEM | (multiple ? FOS_ALLOWMULTISELECT : 0));
        if (!initialUtf8Folder.empty())
        {
            IShellItem* item = nullptr;
            if (SUCCEEDED(SHCreateItemFromParsingName(Utf8ToWide(initialUtf8Folder).c_str(), nullptr, IID_PPV_ARGS(&item))))
            {
                dlg->SetFolder(item);
                item->Release();
            }
        }
        if (SUCCEEDED(dlg->Show(static_cast<HWND>(nativeParent))))
        {
            IShellItemArray* items = nullptr;
            if (SUCCEEDED(dlg->GetResults(&items)))
            {
                DWORD n = 0;
                items->GetCount(&n);
                for (DWORD i = 0; i < n; ++i)
                {
                    IShellItem* item = nullptr;
                    if (FAILED(items->GetItemAt(i, &item))) continue;
                    PWSTR path = nullptr;
                    if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)))
                    {
                        result.push_back(WideToUtf8(path));
                        CoTaskMemFree(path);
                    }
                    item->Release();
                }
                items->Release();
            }
        }
        dlg->Release();
    }
    if (SUCCEEDED(coInit)) CoUninitialize();
    return result;
}

bool OpenFolder(const std::string& utf8Path)
{
    const std::wstring path = Utf8ToWide(utf8Path);
    std::error_code ec;
    if (path.empty() || !fs::is_directory(fs::path(path), ec)) return false;
    // ShellExecute needs COM on the calling thread, which a host may not have set up
    const HRESULT coInit = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    AllowSetForegroundWindow(ASFW_ANY); // let the Explorer window come to the front
    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof sei;
    sei.fMask = SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    sei.lpVerb = L"explore";
    sei.lpFile = path.c_str();
    sei.nShow = SW_SHOWNORMAL;
    bool ok = ShellExecuteExW(&sei) != FALSE;
    if (!ok)
    {
        // no "explore" verb registered: start Explorer on the folder
        const std::wstring args = L"\"" + path + L"\"";
        sei.lpVerb = nullptr;
        sei.lpFile = L"explorer.exe";
        sei.lpParameters = args.c_str();
        ok = ShellExecuteExW(&sei) != FALSE;
    }
    if (SUCCEEDED(coInit)) CoUninitialize();
    return ok;
}

void OpenUrl(const char* url) { ShellExecuteW(nullptr, L"open", Utf8ToWide(url).c_str(), nullptr, nullptr, SW_SHOWNORMAL); }

} // namespace scbeats::platform
