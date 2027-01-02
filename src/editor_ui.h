#pragma once
// EditorUi: the Dear ImGui content of the plugin window, in the look of the site's pads page
// (https://sample.cloud/pads): a metal chassis with the pads on the left, the selected pad's sound
// in the middle and the sound browser on the right. The platform EditorWindow owns the ImGui
// context and makes it current before calling in.

#include "cloud_session.h"
#include "kit.h"
#include "pad_lights.h"

#include <clap/clap.h>

#include <array>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

struct ImDrawList;
struct ImFont;
struct ImVec2;

namespace scbeats
{

class BeatsPlugin;
enum class FxType : int;

class EditorUi
{
public:
    EditorUi(BeatsPlugin& plugin, void* nativeWindow);

    /// (Re)builds fonts and style for a DPI scale. Call with the context current, before a frame.
    /// rasterizerDensity: pixels per layout unit where the layout is in points (macOS Retina: 2).
    void SetupFontsAndStyle(float scale, float rasterizerDensity = 1.0f);
    /// One ImGui frame (between NewFrame and Render).
    void Frame();
    /// Actions that run a native modal loop (file dialog). Call after the frame was rendered.
    void RunDeferredActions();
#ifdef SCBEATS_ORANGATOR
    int TakeOrangatorRequest()
    {
        const int pad = m_orangatorPad;
        m_orangatorPad = -1;
        return pad;
    }
#endif
#ifdef SCBEATS_ORANGATOR
    /// Before each frame: the pad Orangator is open for, -1: closed.
    void SetOrangator(int pad)
    {
        if (pad >= 0 && m_orangatorOpen < 0) m_view = View::Pads; // it sits beside the pads
        m_orangatorOpen = pad;
    }
    struct Place
    {
        float x = 0, y = 0, w = 0, h = 0;
        bool visible = false;
    };
    /// After the frame: where its window goes.
    const Place& OrangatorPlace() const { return m_orangatorPlace; }
    bool TakeOrangatorClose()
    {
        const bool close = m_orangatorClose;
        m_orangatorClose = false;
        return close;
    }
#endif
    /// The settings window on its page for audio and MIDI (standalone app).
    void OpenAudioSettings()
    {
        m_settingsTab = SettingsTab::Audio;
        m_settingsOpen = true;
    }
    /// Files dropped onto the window (UTF-8), at a point in window pixels.
    void OnFilesDropped(const std::vector<std::string>& utf8Paths, float x, float y);

private:
#ifdef SCBEATS_ORANGATOR
    int m_orangatorPad = -1;
    int m_orangatorOpen = -1;
    bool m_orangatorClose = false;
    bool m_orangatorLarge = false; ///< over the pads too
    Place m_orangatorPlace;
    void DrawOrangator(float x, float y, float w, float h);
#endif
    enum class View
    {
        Pads,
        Fx,
    };
    enum class Pick
    {
        None,
        AudioFiles,
        KitFile,
    };

    // sections
    void DrawTopBar(const CloudSession::View& v);
    void DrawBpmBox(float x, float y, float h);
    void DrawKitsMenu(const CloudSession::View& v);
    void DrawDeck(float x, float y, float w, float h);
    void DrawPads(float x, float y, float w, float h);
    void DrawPad(int pad, float x, float y, float size);
    /// Live, its step, and one bank or all four.
    void DrawLiveRow(float x, float y, float w);
    /// What a pad in Live does: over its body, and the beats left.
    double PadBars(int pad);
    void DrawProgress(int pad, float playhead, float x, float y, float w, float h, int most, uint32_t color);
    void DrawPadLive(int pad, float x, float y, float size, uint32_t color);
    /// A button with a menu of the steps; the one picked, or Count.
    LiveStep LiveStepButton(const char* id, LiveStep current, bool forPad, float x, float y, float w, float h);
    void DrawPanel(float x, float y, float w, float h);
    void DrawLcd(float x, float y, float w, float h);
    void DrawWaveform(float x, float y, float w, float h);
    void DrawEnvelope(float x, float y, float w, float h);
    /// The pad's filters as a curve with two points: across is the cutoff, up the resonance.
    void DrawFilter(float x, float y, float w, float h);
    /// Under the pads: the delay and reverb their sends go to.
    void DrawSendStrip(float x, float y, float w, float h);
    void LoadingArc(ImDrawList* dl, float cx, float cy);
    void DrawBrowser(const CloudSession::View& v, float x, float y, float w, float h);
    void DrawAccount(const CloudSession::View& v, float x, float y, float w);
    /// The browser's Generate tab: make sounds with sample.cloud's models and put them on pads.
    void DrawGenerate(const CloudSession::View& v, float x, float y, float w, float h);
    void ApplyGenRecipe(int recipe);
    /// The model's own parameters without a fixed control (GenOwnParam), a row of fields
    void DrawGenParams(const CloudSession::View& v, const samplecloud::GenerationModel& model, float x, float& cy, float w);
    /// What one of them is set to: the value picked, else its default (null: none)
    nlohmann::json GenValue(const samplecloud::GenerationModel& model, const samplecloud::GenerationParam& p) const;
    int GenBpm() const; ///< the tempo sounds are made at: the plugin's, 40..220
    void DrawFxView(float x, float y, float w, float h);
    void DrawSlotCard(int slot, float x, float y, float w, float h);
    void DrawSlotViz(int slot, FxType type, float x, float y, float w, float h);
    void DrawDelayCard(float x, float y, float w, float h);
    void DrawReverbCard(float x, float y, float w, float h);
    void DrawCompCard(float x, float y, float w, float h);
    void DrawStatus(const CloudSession::View& v, float x, float y, float w);
    void DrawSettings();
    void DrawGeneralSettings();
    void DrawHelp();
    void HandleKeys();

    // widgets
    /// A knob on a 0..1 value at (x, y) (top left of its cell, w wide); drag up/down (Shift: fine),
    /// wheel, double-click resets to def. Returns true while it changes v.
    bool KnobCore(const char* id, float& v, float def, float x, float y, float w, float diameter, const char* label,
                  const std::string& valueText, bool* activated, bool* deactivated, bool lit = true, float wheelStep = 0.025f);
    float KnobCellHeight(float diameter) const;
    /// A knob for a host parameter (with the host's gestures).
    void ParamKnob(clap_id param, const char* label, float x, float y, float w, float diameter, const std::string& valueText, bool lit = true);
    /// A knob for a field of the selected pad, mapped from 0..1 by toValue / fromValue.
    void PadKnob(const char* id, const char* label, float x, float y, float w, float diameter, float value, float def, float (*toNorm)(float),
                 float (*fromNorm)(float), void (*set)(Pad&, float), const std::string& valueText, float wheelStep = 0.025f);
    /// Buttons side by side; returns the index clicked, or -1.
    int Segmented(const char* id, const char* const* labels, int count, int current, float x, float y, float w, float h, ImFont* font = nullptr);
    bool Button(const char* id, const char* label, float x, float y, float w, float h, bool active = false, bool enabled = true);
    /// An engraved section label.
    void Engrave(float x, float y, const char* text);
    void Well(float x, float y, float w, float h, float rounding = 6);
    void Chassis(float x, float y, float w, float h);
    float TextWidth(ImFont* f, const char* text) const;
    void TextClipped(ImFont* f, float x, float y, float maxW, uint32_t color, const std::string& text);

    // helpers
    const std::vector<float>& Peaks(const std::string& assetId);
    std::string PadName(int pad) const;
    std::string SoundTitle(const Pad& p) const;
    int PadAt(float x, float y) const;
    /// Selects a pad, in its bank.
    void SelectPad(int pad);
    void AssignAsset(int pad, const samplecloud::Asset& a);
    void Tap();
    /// Save / Save as new: asks first whether to upload the pads' own files.
    void Save(bool asNew);
    void DrawUploadQuestion();
    void DrawReplaceQuestion();
    void SaveNow(bool asNew);

    BeatsPlugin& m_plugin;
    void* m_native;
    float m_scale = 1.0f;
    ImFont* m_fontRegular = nullptr;
    ImFont* m_fontSmall = nullptr;
    ImFont* m_fontSettings = nullptr; ///< the settings window: a bit larger than the rest
    ImFont* m_fontTitle = nullptr;
    ImFont* m_fontLabel = nullptr;
    ImFont* m_fontLcd = nullptr;

    View m_view = View::Pads;
    Pick m_pick = Pick::None;

    // a sound dragged out of the window into another program
    CloudSession::ExportRequest ExportFor(const samplecloud::Asset& a) const;
    std::string DragOutStatus(const CloudSession::View& v, const std::string& key, bool* ready) const;
    void DrawDragOutSettings();
    void DrawMcpSettings();
    void DrawLightsSettings(); ///< the standalone app's
    void DrawAudioSettings();  ///< the standalone app's
    void DrawStopControl();
    double m_stopDrawn = -10; ///< the line that assigns the Stop button was last seen
    bool m_audioPending = false;
    double m_audioSeen = -10, m_audioListed = -10;
    std::vector<std::string> m_lightOutputs;
    std::optional<PadLightsSettings> m_savedLights; ///< as in settings.json
    std::string m_dragOutKey;     ///< the file the sound being dragged becomes
    std::string m_dragOutPath;    ///< ready, the pointer left the window: dragged out after the frame
    bool m_draggingOut = false;   ///< the system's drag runs
    std::string m_draggedOut;     ///< the last file dragged out, and when it ended
    double m_draggedOutAt = -100;
    std::shared_ptr<int> m_alive = std::make_shared<int>(0); ///< for the end of a drag that outlives the editor
    int m_pickPad = 0;

    // pads
    std::array<uint32_t, kPads> m_seenHits{};
    std::array<double, kPads> m_flash{}; ///< time of the last hit seen
    std::array<float, 3 * kPads> m_padRects{}; ///< x, y, size of each pad on screen (last frame); size 0: in another bank
    float m_padRectsValid = false;
    int m_mouseHeldPad = -1;
    int m_padDragFrom = -1; ///< pressed with Alt or Ctrl: a drag to move or copy its sound
    bool m_allBanks = false; ///< 8x8: the four banks at once (the user's setting)
    std::array<int, kPadsPerBank> m_keyPad{}; ///< the pad each held key plays, plus 1
    bool m_learn = false;
    uint32_t m_learnSeen = 0;

    // waveform
    std::map<std::string, std::vector<float>> m_peaks; ///< min/max pairs
    int m_dragMarker = -1; ///< 0 start, 1 end, 2 the whole kept part
    int m_previewErrors = -1; ///< the session's count of failed previews, last seen (-1: none yet)
    bool m_showFilter = false; ///< the pad editor's lower graph: the envelope or the filter
    int m_filterDrag = -1;     ///< 0 the high-pass point, 1 the low-pass point
    float m_filterGrab[2] = {}; ///< where the point is from the mouse that took it
    float m_dragF = 0, m_dragX = 0; ///< where the grabbed marker is (0..1), the mouse's last x
    float m_lcdRect[4] = {0, 0, 0, 0}; ///< the display above the waveform: x, y, w, h

    // browser
    char m_query[128] = {};
    CloudSession::SearchFilters m_filters;
    bool m_searchedOnce = false;
    double m_queryChanged = -1;
    std::string m_selectedResult;
    bool m_genTab = false; ///< the browser shows Generate
    // generate
    int m_genRecipe = -1;
    std::string m_genModel; ///< model id; empty = the first
    char m_genPrompt[1201] = {}; ///< up to 300 characters of any language in UTF-8
    char m_genLyrics[1000] = {};
    float m_genSeconds = 0; ///< 0 = the model's default
    int m_genBars = 2;
    int m_genKey = -1; ///< 0..23: C major .. B minor; -1 = the model chooses
    int m_genNote = 36;
    int m_genCount = 1;
    /// values of the model's own parameters that the panel has no fixed control for (the Voice
    /// model's voice, delivery, language), by model id, then parameter name; left out = its default
    std::map<std::string, std::map<std::string, nlohmann::json>> m_genValues;
    std::string m_selectedGen;

    // top bar
    char m_title[128] = {};
    std::string m_titleFor; ///< the kit title m_title was filled from
    bool m_titleEditing = false;
    std::vector<double> m_taps;
    double m_shareCopied = -10;
    std::string m_message;
    double m_messageTime = -10;
    int m_mcpPortEdit = 0; ///< the port field while it is typed in
    enum class SettingsTab { General, Mcp, Help, Lights, Audio };
    bool m_settingsOpen = false; ///< opens the window with the next frame
    SettingsTab m_settingsTab = SettingsTab::General;
    std::string m_mcpNote; ///< what the last button on the MCP page did
    bool m_uploadAsk = false, m_uploadAsNew = false, m_rightsConfirmed = false;
    std::string m_saveOverId;           ///< saving over the user's kit of the same name
    CloudSession::KitEntry m_replaceAsk; ///< a kit of the same name: replace it? (id empty: no question)
    bool m_replaceAsNew = false;
    std::string m_replaceTitle, m_replaceId; ///< the question that is up
    CloudSession::KitEntry m_deleteAsk;  ///< a kit from the menu to delete, once confirmed
    bool m_deleteOpen = false;
    double m_kitsRequested = -100;      ///< when the user's kits were last asked for (to know names)
    float m_meter[2] = {0, 0};
    double m_lastFrame = 0;
    const CloudSession::View* m_v = nullptr; ///< during a frame
    bool m_titleFocus = false;
};

} // namespace scbeats
