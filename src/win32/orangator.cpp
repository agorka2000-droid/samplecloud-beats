#include "orangator.h"

#include "../beats_plugin.h"
#include <orangator/editor.h>
#include <windows.h>

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <stdexcept>

namespace scbeats
{
namespace
{
struct Module
{
    HMODULE dll = nullptr;
    Module()
    {
        // Relative to this plugin, including in a VST3 bundle. Do not search the host's
        // working directory, PATH, project directory, or a path provided by a preset.
        static const wchar_t anchor[] = L"Beats.Orangator";
        HMODULE self = nullptr;
        wchar_t name[32768];
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, anchor, &self))
            throw std::runtime_error("Cannot locate Beats.");
        const DWORD n = GetModuleFileNameW(self, name, DWORD(std::size(name)));
        if (!n || n >= std::size(name)) throw std::runtime_error("Cannot locate Beats.");
        const auto file = std::filesystem::path(name).parent_path() / "Orangator" / "orangator.dll";
        dll = LoadLibraryExW(file.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!dll) throw std::runtime_error("Install the Orangator folder next to the Beats plugin or EXE.");
    }
    ~Module() { if (dll) FreeLibrary(dll); }
    Module(const Module&) = delete;
    Module& operator=(const Module&) = delete;

    template <class F> F Get(const char* name)
    {
        const auto proc = GetProcAddress(dll, name);
        if (!proc) throw std::runtime_error("Update Orangator. This DLL lacks a required feature.");
        F f;
        static_assert(sizeof(f) == sizeof(proc));
        std::memcpy(&f, &proc, sizeof(f));
        return f;
    }
};

bool ValidSize(uint32_t rate, uint32_t frames)
{
    return rate >= 8000 && rate <= 192000 && frames && frames <= rate * 60u;
}

int Transport(void* user, int event, const int16_t* pcm, uint32_t frames, uint32_t rate)
{
    try
    {
        auto& plugin = *static_cast<BeatsPlugin*>(user);
        switch (event)
        {
        case ORAN_STOP: plugin.StopAudition(); return 0;
        case ORAN_PAUSE:
        case ORAN_RESUME: plugin.GetEngine().PauseAudition(event == ORAN_PAUSE); return 0;
        case ORAN_PLAY:
        case ORAN_LOOP:
        {
            if (!pcm || !ValidSize(rate, frames)) return -1;
            auto audio = std::make_shared<AudioBuffer>();
            audio->sampleRate = rate;
            audio->channels.resize(2);
            for (unsigned c = 0; c < 2; ++c)
            {
                auto& samples = audio->channels[c];
                samples.resize(frames);
                for (uint32_t i = 0; i < frames; ++i) samples[i] = float(pcm[i * 2 + c]) / 32768.0f;
            }
            plugin.AuditionLocal(std::move(audio), event == ORAN_LOOP);
            return 0;
        }
        }
    }
    catch (...) {} // never propagate an exception across the C ABI
    return -1;
}
} // namespace

struct OrangatorWindow::State
{
    BeatsPlugin& plugin;
    const int pad;
    const uint64_t generation;
    const std::string previous;
    Module module;
    decltype(&oran_editor_window) window = module.Get<decltype(window)>("oran_editor_window");
    decltype(&oran_editor_destroy) destroy = module.Get<decltype(destroy)>("oran_editor_destroy");
    decltype(&oran_editor_tick) tick = module.Get<decltype(tick)>("oran_editor_tick");
    decltype(&oran_editor_error) error = module.Get<decltype(error)>("oran_editor_error");
    decltype(&oran_editor_request_apply) apply = module.Get<decltype(apply)>("oran_editor_request_apply");
    decltype(&oran_editor_stop) stop = module.Get<decltype(stop)>("oran_editor_stop");
    oran_editor* editor = nullptr;

    State(BeatsPlugin& b, int target)
        : plugin(b), pad(target), generation(b.KitGeneration()), previous(b.Kit().pads[size_t(pad)].assetId) {}
    ~State() { if (editor) destroy(editor); }
    HWND Handle() const { return static_cast<HWND>(window(editor)); }
};

OrangatorWindow::OrangatorWindow() = default;
OrangatorWindow::~OrangatorWindow() = default;

bool OrangatorWindow::Open(BeatsPlugin& plugin, void* parent, int pad)
{
    if (Active() || pad < 0 || pad >= kPads) return false;
    try
    {
        auto s = std::make_unique<State>(plugin, pad);
        if (s->module.Get<decltype(&oran_editor_version)>("oran_editor_version")() != ORAN_EDITOR_ABI_VERSION)
            throw std::runtime_error("Incompatible Orangator editor version.");
        char caption[32];
        std::snprintf(caption, sizeof caption, "Send to %c%02d", 'A' + pad / kPadsPerBank, pad % kPadsPerBank + 1);
        oran_editor_config config{sizeof(config), parent, caption, Transport, &plugin};
        s->editor = s->module.Get<decltype(&oran_editor_create)>("oran_editor_create")(&config);
        if (!s->editor) throw std::runtime_error(s->error());
        if (const auto* info = plugin.Info(s->previous); info && !info->orangatorPatch.empty())
        {
            const auto& patch = info->orangatorPatch;
            const auto load = s->module.Get<decltype(&oran_editor_load)>("oran_editor_load");
            if (load(s->editor, patch.data(), uint32_t(patch.size()), uint32_t(info->orangatorRate)))
                throw std::runtime_error(s->error());
        }
        plugin.StopAudition();
        SetFocus(s->Handle());
        m_state = std::move(s);
        return true;
    }
    catch (const std::exception& e) { plugin.SetStatus(e.what()); }
    return false;
}

void OrangatorWindow::Stop()
{
    if (m_state) m_state->stop(m_state->editor);
}

void OrangatorWindow::Close()
{
    if (!m_state) return;
    Stop();
    const HWND child = m_state->Handle();
    if (child && GetFocus() == child) SetFocus(GetParent(child));
    m_state.reset();
}

int OrangatorWindow::Pad() const { return m_state ? m_state->pad : -1; }

void OrangatorWindow::Place(int x, int y, int width, int height, bool visible)
{
    if (!m_state || width <= 0 || height <= 0) return;
    const HWND hwnd = m_state->Handle();
    if (!hwnd) return;
    RECT now{};
    GetWindowRect(hwnd, &now);
    MapWindowPoints(nullptr, GetParent(hwnd), reinterpret_cast<POINT*>(&now), 2);
    if (now.left != x || now.top != y || now.right - now.left != width || now.bottom - now.top != height) MoveWindow(hwnd, x, y, width, height, TRUE);
    const bool shown = (GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_VISIBLE) != 0;
    if (shown != visible) ShowWindow(hwnd, visible ? SW_SHOWNA : SW_HIDE);
}

bool OrangatorWindow::RequestApply()
{
    return m_state && m_state->apply(m_state->editor) == 0;
}

void OrangatorWindow::Tick()
{
    if (!m_state) return;
    auto& s = *m_state;
    try
    {
        oran_editor_result r{};
        const int event = s.tick(s.editor, &r);
        if (s.generation != s.plugin.KitGeneration() || s.plugin.Kit().pads[size_t(s.pad)].assetId != s.previous)
            s.plugin.SetStatus("Orangator closed because the target pad changed.");
        else if (event == ORAN_EDITOR_IDLE) return;
        else if (event == ORAN_EDITOR_ERROR) s.plugin.SetStatus(s.error());
        else if (event == ORAN_EDITOR_APPLY)
        {
            if (!r.json || !r.bytes || r.bytes > (1u << 20) || !r.left || !r.right || !ValidSize(r.rate, r.frames))
                throw std::runtime_error("Invalid Orangator render.");
            // Copy the borrowed buffers before making another call into the DLL.
            auto audio = std::make_shared<AudioBuffer>();
            audio->sampleRate = r.rate;
            audio->channels.emplace_back(r.left, r.left + r.frames);
            audio->channels.emplace_back(r.right, r.right + r.frames);
            SoundInfo info;
            info.orangatorPatch.assign(r.json, r.bytes);
            const auto data = nlohmann::json::parse(info.orangatorPatch);
            info.title = data.at("parameters").value("name", "Orangator");
            info.publisher = "Orangator 3";
            info.sampleType = "one_shot";
            info.durationMs = int64_t(r.frames) * 1000 / r.rate;
            s.plugin.AssignOrangator(s.pad, std::move(audio), std::move(info));
        }
    }
    catch (const std::exception& e) { s.plugin.SetStatus(e.what()); }
    Close();
}

AudioPtr OrangatorWindow::Restore(const SoundInfo& source, std::string& error)
{
    try
    {
        const auto& patch = source.orangatorPatch;
        const auto rate = uint32_t(source.orangatorRate), frames = uint32_t(source.orangatorFrames);
        if (patch.empty() || patch.size() > (1u << 20) || !ValidSize(rate, frames)) return {};
        Module m;
        if (m.Get<decltype(&oran_version)>("oran_version")() != ORAN_ABI_VERSION)
            throw std::runtime_error("Incompatible Orangator renderer.");
        const auto create = m.Get<decltype(&oran_create)>("oran_create");
        const auto destroy = m.Get<decltype(&oran_destroy)>("oran_destroy");
        const auto load = m.Get<decltype(&oran_load)>("oran_load");
        const auto preview = m.Get<decltype(&oran_preview)>("oran_preview");
        std::unique_ptr<oran_handle, decltype(destroy)> synth(create(), destroy);
        if (!synth || load(synth.get(), patch.data(), uint32_t(patch.size())))
            throw std::runtime_error("Cannot read the saved Orangator patch.");
        auto audio = std::make_shared<AudioBuffer>();
        audio->sampleRate = rate;
        audio->channels.resize(2);
        for (auto& ch : audio->channels) ch.resize(frames);
        if (preview(synth.get(), rate, frames, audio->channels[0].data(), audio->channels[1].data()))
            throw std::runtime_error("Cannot render the saved Orangator patch.");
        return audio;
    }
    catch (const std::exception& e) { error = e.what(); }
    return {};
}
} // namespace scbeats
