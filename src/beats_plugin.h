#pragma once
// SampleCloud Beats: a CLAP instrument with 64 pads (4 banks of 16) playing sounds from
// sample.cloud, like the site's pads page (https://sample.cloud/pads).
//
// Threads (CLAP terms): main thread = host UI thread (gui, state, params info, activate, the kit
// model); audio thread = process(); CloudSession's threads fetch and decode sounds, a stretch thread
// renders loops at the kit's tempo. The main thread owns the kit and publishes what the audio
// thread plays as an Engine Program.

#include "clap_host_requests.h"
#include "cloud_session.h"
#include "engine.h"
#include "kit.h"
#include "pad_lights.h"
#include "params.h"
#include "standalone_setup.h"

#include <clap/clap.h>

#include <array>
#include <atomic>
#include <chrono>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace scbeats
{

/// How a sound dragged out of the plugin into another program is written.
struct DragOutSettings
{
    FileFormat format;        ///< WAV 24-bit unless the user picks another
    bool loopsAtTempo = true; ///< loops with a known tempo stretched to the plugin's (the host's) tempo
};

class EditorWindow;

class BeatsPlugin
{
public:
    static const clap_plugin_descriptor* Descriptor();
    static const clap_plugin* Create(const clap_host* host);

    // ---- the editor (main thread) ----
    Engine& GetEngine() { return m_engine; }
    CloudSession& Cloud();
    /// Main-thread work: finished downloads, stretched loops, tempo changes. clap on_main_thread;
    /// the editor also calls it every frame.
    void OnMainThread();

    const KitData& Kit() const { return m_kit; }
    const KitMeta& Meta() const { return m_meta; }
    bool Dirty() const { return m_dirty; }
    /// What is known about a sound; nullptr if nothing.
    const SoundInfo* Info(const std::string& assetId) const;
    /// The decoded sound, if loaded.
    AudioPtr Sound(const std::string& assetId) const;
    /// Slice mode: how many slices the sound was cut into (0 if not known yet).
    int SliceCount(const std::string& assetId) const;

    int Bank() const { return m_bank; }
    int SelectedIndex() const { return m_selected; }
    int SelectedPad() const { return m_bank * kPadsPerBank + m_selected; }
    void SetBank(int bank);
    void Select(int index);

    /// Changes a pad (marks the kit unsaved; the change reaches sounds playing now). Quick edits of
    /// the same pad (a knob drag, a few clicks) are one undo step, unless newStep.
    void EditPad(int pad, const std::function<void(Pad&)>& edit, bool newStep = false);
    /// Changes the pads or the pattern (KitData::extra) in one undo step, without playing anything;
    /// info: what is known about sounds that are new. False when nothing changed.
    bool ChangeKit(const std::string& key, const std::function<void(KitData&)>& edit, std::map<std::string, SoundInfo> info = {});
    /// Puts a catalog sound on a pad (markers reset: a new sound plays whole) and plays it.
    void AssignSound(int pad, const std::string& assetId, const SoundInfo& info);
    /// Audio files from this computer fill the pad and the ones after it in its bank. Returns how
    /// many were placed.
    int AssignFiles(int pad, const std::vector<std::string>& utf8Paths);
    void ClearPad(int pad);
    /// Moves (swapping with a pad that has a sound) or copies a pad's sound to another pad.
    void MovePad(int from, int to, bool copy);
    void SetKitTitle(const std::string& title);
    void SetKitVisibility(const std::string& visibility);
    /// The master volume (a host parameter and the kit's volume).
    void SetVolumeFromUi(double v, bool gestureEnd);

    void NewKit();
    void OpenKit(const std::string& id) { Cloud().OpenKit(id); }
    void OpenKitFile(const std::string& path) { Cloud().OpenKitFile(path); }
    /// Saves on sample.cloud (over the user's own kit unless asNew), or to a file on this computer
    /// when signed out. uploadFiles: the user confirmed the rights to the files on pads, which are
    /// uploaded first.
    /// overId: the user's kit on sample.cloud to save over (one of the same name), instead of a new one
    void SaveKit(bool asNew, bool uploadFiles = false, const std::string& overId = {});
    /// Saves the kit as a file on this computer.
    void SaveKitFile();
    /// Counts finished saves (the MCP server waits for one).
    uint64_t KitSaves() const { return m_kitSaves; }
    /// Pads playing files from this computer.
    int LocalFilePads() const;
    void DeleteKit();
    /// A kit from the Kits menu: the open one starts a new kit after it.
    void DeleteKit(const std::string& id, const std::string& path);
    /// The kit file this kit was opened from or saved to, if any.
    const std::string& KitFile() const { return m_kitFile; }

    /// Undo and redo of the kit's content: the pads, the tempo and the master volume (from the
    /// editor; the host's automation is not recorded). Up to kUndoSteps; opening a kit clears it.
    /// Each step selects the pad it changed.
    static constexpr size_t kUndoSteps = 100;
    bool CanUndo() const { return !m_undo.empty(); }
    bool CanRedo() const { return !m_redo.empty(); }
    void Undo() { StepHistory(false); }
    void Redo() { StepHistory(true); }

    // tempo
    double KitBpm() const { return m_kit.bpm; }
    void SetKitBpm(double bpm);
    bool FollowHost() const { return m_followHost.load(std::memory_order_relaxed); }
    void SetFollowHost(bool on);
    /// The host's tempo, 0 when it gives none.
    double HostBpm() const { return m_hostBpm.load(std::memory_order_relaxed); }
    /// The tempo loops follow: the host's (when on and given) or the kit's.
    double EffectiveBpm() const;

    // Live: loops on the song's grid, or on each other's (part of the kit)
    void SetLive(bool on);
    void SetLiveStart(LiveStep step);
    /// "Em"; empty: none. Pads on Auto follow it.
    void SetKitKey(const std::string& key);
    /// Auto on every pad whose sound has a key, but the drums. How many are on it now.
    int TuneAllToKey();
    /// What the pad waits for now; Off: it plays at once.
    LiveStep LiveStepOfPad(int pad) const;

    // playing from the editor
    void PadDown(int pad, int velocity) { m_engine.PadDown(pad, velocity); }
    void PadUp(int pad) { m_engine.PadUp(pad); }
    void StopAll() { m_engine.StopAll(); }
    /// Hears a pad's cut again (after moving a marker).
    void PreviewPad(int pad);
    /// Listens to a catalog sound's preview without putting it on a pad.
    void Audition(const std::string& assetId, const std::string& previewUrl);
    void StopAudition();
    void AuditionLocal(AudioPtr audio, bool loop);
    uint64_t KitGeneration() const { return m_kitGeneration; }
    void AssignOrangator(int pad, AudioPtr audio, SoundInfo sound);

    /// The colour of what a pad plays (kick red, hats blue, ...), as on the site: 0xRRGGBB, 0 when not known.
    uint32_t PadColor(int pad) const;
    /// What the pad is called: the sound's title or the file's name; empty without a sound.
    std::string PadTitle(const Pad& p) const;
    /// Lights on the controller's pads; nullptr outside the standalone app.
    PadLights* Lights() const { return m_lights.get(); }
    /// The standalone app's audio and MIDI ports; nullptr outside it.
    StandaloneSetup* Setup() const { return m_setup.get(); }

    // The controller's button for Stop (standalone app; in a DAW its notes are the project's). The
    // next button, note or transport message after LearnStop(true) is it, and then plays nothing.
    void LearnStop(bool on) { m_stopLearn.store(on, std::memory_order_relaxed); }
    bool LearningStop() const { return m_stopLearn.load(std::memory_order_relaxed); }
    uint32_t StopControl() const { return m_stopControl.load(std::memory_order_relaxed); }
    void SetStopControl(uint32_t control) { m_stopControl.store(control, std::memory_order_relaxed); }
    /// A MIDI message as a control, 0 when it is none (a release, a clock).
    static uint32_t ControlOf(const uint8_t* data, size_t size);
    static std::string ControlName(uint32_t control);

    // status line
    const std::string& Status() const { return m_status; }
    void SetStatus(const std::string& s) { m_status = s; }

    // parameters
    double ParamValue(clap_id id) const;
    void BeginGesture(clap_id id);
    void SetParamFromUi(clap_id id, double value);
    void EndGesture(clap_id id);
    void ChangeParamFromUi(clap_id id, double value);
    FxSettings CurrentFx() const;

    /// The editor's scale: the host's (or, if it gives none, the window's DPI on Windows) times the
    /// user's interface size. On macOS sizes are points, so only the interface size.
    double GuiScale() const;
    /// The user's interface size (1 = 100%), the same for every instance; kept between sessions.
    double UiZoom() const { return m_uiZoom; }
    void SetUiZoom(double zoom);
    /// How sounds dragged out of the plugin are written; the same for every instance, kept between sessions.
    DragOutSettings DragOut() const;
    void SetDragOut(const DragOutSettings& d);
    /// The editor window found its monitor's scale (Windows: DPI / 96).
    void OnSystemScale(double scale);
    const clap_host* Host() const { return m_host; }
    bool EditorOpen() const { return m_editor != nullptr; }
    /// The host's sample rate, 0 before it activated the plugin.
    double SampleRate() const { return m_active ? m_sampleRate : 0; }

    // for the test host and tools
    bool StateSaveToString(std::string& out);
    bool StateLoadFromString(const std::string& text);

private:
    explicit BeatsPlugin(const clap_host* host);
    ~BeatsPlugin();
    static BeatsPlugin* From(const clap_plugin* p) { return static_cast<BeatsPlugin*>(p->plugin_data); }
    friend struct PluginCallbacks;

    bool Init();
    bool Activate(double sampleRate, uint32_t minFrames, uint32_t maxFrames);
    void Deactivate();
    const void* GetExtension(const char* id);
    clap_process_status Process(const clap_process* pr);
    void HandleEvent(const clap_event_header* ev);

    uint32_t ParamsCount() const;
    bool ParamsGetInfo(uint32_t index, clap_param_info* info) const;
    bool ParamsGetValue(clap_id id, double* value) const;
    bool ParamsValueToText(clap_id id, double value, char* out, uint32_t size) const;
    bool ParamsTextToValue(clap_id id, const char* text, double* value) const;
    void ParamsFlush(const clap_input_events* in, const clap_output_events* out);
    bool StateSave(const clap_ostream* stream);
    bool StateLoad(const clap_istream* stream);

    bool GuiCreate(const char* api, bool isFloating);
    void GuiDestroy();
    bool GuiSetScale(double scale);
    bool GuiGetSize(uint32_t* width, uint32_t* height);
    bool GuiAdjustSize(uint32_t* width, uint32_t* height);
    bool GuiSetSize(uint32_t width, uint32_t height);
    bool GuiSetParent(const clap_window* window);
    bool GuiShow();
    bool GuiHide();

    void MarkDirty();
    void MarkHostDirty();
    /// Loads what the pads need, renders loops for the tempo and publishes the program.
    void Rebuild();
    void RequestSounds();
    void ApplyKitData(KitData kit, const KitMeta& meta, std::map<std::string, SoundInfo> info);
    void PurgeUnused();
    nlohmann::json KitFileContents() const;

    /// Before a change to the kit: keeps the kit as it is for undo. A change with the same key soon
    /// after the last one (merge) belongs to the same step.
    void RecordUndo(const std::string& key, bool merge);
    void StepHistory(bool redo);
    struct UndoStep
    {
        KitData kit;
        std::string key; ///< "pad:<n>", "volume", "bpm", "sound", "move", "files", "pads", "pattern"
    };
    std::deque<UndoStep> m_undo, m_redo;
    std::string m_undoKey; ///< the last step's, while edits may still join it
    std::chrono::steady_clock::time_point m_undoAt{};

    struct UiEvent
    {
        enum Type : uint8_t { GestureBegin, Value, GestureEnd } type;
        clap_id param;
        double value;
    };
    void PushUiEvent(UiEvent::Type type, clap_id param, double value);
    void FlushUiEvents(const clap_output_events* out);

    clap_plugin m_plugin{};
    const clap_host* m_host = nullptr;
    clap_host_requests::HostRequests m_hostRequests;

    Engine m_engine;
    std::unique_ptr<CloudSession> m_cloud;
    std::unique_ptr<EditorWindow> m_editor;
    std::unique_ptr<PadLights> m_lights; ///< set in Init, before any audio
    void UpdateLights();
    std::unique_ptr<StandaloneSetup> m_setup;
    std::atomic<bool> m_stopLearn{false};
    std::atomic<uint32_t> m_stopControl{0};
    bool TakeControl(const uint8_t* data, size_t size); ///< audio thread: true when it was the Stop button
    const clap_host_gui* m_hostGui = nullptr;
    double m_hostScale = 0;   ///< from the host's set_scale; 0 if it gave none
    double m_systemScale = 1; ///< the window's monitor (Windows)
    double m_uiZoom = 1;
    double m_sizedScale = 0;  ///< the scale m_guiWidth / m_guiHeight were made for
    void ApplyGuiScale();
    uint32_t m_guiWidth = 0, m_guiHeight = 0;
    bool m_active = false;
    double m_sampleRate = 48000;

    // the kit (main thread)
    KitData m_kit = EmptyKit();
    uint64_t m_kitGeneration = 0;
    uint64_t m_kitSaves = 0;
    KitMeta m_meta;
    std::map<std::string, SoundInfo> m_info;
    bool m_dirty = false;
    int m_bank = 0, m_selected = 0;
    std::string m_status;
    std::string m_kitFile;

    // sounds and loops rendered for the tempo (main thread): every buffer a program may use
    std::map<std::string, AudioPtr> m_sounds;
    std::map<std::string, AudioPtr> m_renders; ///< "id|mode|scale"
    std::map<std::string, int> m_slices;
    std::vector<std::string> m_renderOrder;
    AudioPtr m_audition;
    uint32_t m_auditionSerial = 0;
    std::string m_auditionId;
    double m_renderedForBpm = 0;

    struct RenderDone
    {
        std::string key, assetId;
        AudioPtr audio;
        int slices = 0;
    };
    std::mutex m_renderMutex;
    std::vector<RenderDone> m_renderDone;
    std::map<std::string, bool> m_renderWanted; ///< main thread: keys asked for, not done yet
    LatestJobThread m_renderJobs;

    // parameters and tempo (any thread)
    std::array<std::atomic<double>, kParamIdEnd> m_params{};
    std::atomic<bool> m_followHost{true};
    std::atomic<double> m_kitBpmA{120};
    std::atomic<double> m_hostBpm{0};
    double m_lastHostBpmSeen = 0; ///< audio thread

    static constexpr uint32_t kUiQueueSize = 1024;
    std::array<UiEvent, kUiQueueSize> m_uiQueue{};
    std::atomic<uint32_t> m_uiWrite{0}, m_uiRead{0};
};

} // namespace scbeats
