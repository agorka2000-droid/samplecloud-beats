#define IMGUI_DEFINE_MATH_OPERATORS
#include "editor_ui.h"
#include "loop_render.h"

#include "beats_plugin.h"
#include "editor_platform.h"
#include "embedded_files.h"
#include "fx.h"
#include "mcp/mcp_hub.h"
#include "mcp/mcp_server.h"
#include "params.h"
#include "plugin_info.h"
#include "settings.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cctype>
#include <cfloat>
#include <utility>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>

namespace scbeats
{

namespace
{
constexpr float kPi = 3.14159265358979f;

// the site's pads page (apps/web/src/pages/pads.astro)
constexpr uint32_t kChassisTop = 0x2c2e32, kChassisBottom = 0x18191b;
constexpr uint32_t kWellColor = 0x141516;
constexpr uint32_t kEngraveColor = 0x8d939a;
constexpr uint32_t kTextColor = 0xe4e7ea;
constexpr uint32_t kDimColor = 0x6c727a;
constexpr uint32_t kLcdText = 0x9fdcff, kLcdTop = 0x0d1a23, kLcdBottom = 0x08121a;
constexpr uint32_t kAccent = 0x7cc4ff;
constexpr uint32_t kPadTop = 0x3b3e43, kPadBottom = 0x2b2d31;
constexpr uint32_t kPadLoadedTop = 0x3e4955, kPadLoadedBottom = 0x2e3742;
constexpr uint32_t kLocalColor = 0xc7a6ff;
constexpr uint32_t kRedColor = 0xff7a7a;
constexpr uint32_t kWarnColor = 0xffc46b;
constexpr uint32_t kButtonTop = 0x3a3d42, kButtonBottom = 0x26282c;

ImU32 Col(uint32_t rgb, float a = 1.0f)
{
    return IM_COL32((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF, int(std::clamp(a, 0.0f, 1.0f) * 255.0f + 0.5f));
}

ImVec4 Col4(uint32_t rgb, float a = 1.0f) { return ImGui::ColorConvertU32ToFloat4(Col(rgb, a)); }

uint32_t Mix(uint32_t a, uint32_t b, float t)
{
    auto ch = [&](int s) {
        const float x = float((a >> s) & 0xFF), y = float((b >> s) & 0xFF);
        return uint32_t(std::lround(x + (y - x) * t)) << s;
    };
    return ch(16) | ch(8) | ch(0);
}

/// A rounded rectangle with a vertical gradient.
void GradRect(ImDrawList* dl, ImVec2 a, ImVec2 b, uint32_t top, uint32_t bottom, float rounding, float alpha = 1.0f)
{
    const int v0 = dl->VtxBuffer.Size;
    dl->AddRectFilled(a, b, IM_COL32_WHITE, rounding);
    const int v1 = dl->VtxBuffer.Size;
    ImGui::ShadeVertsLinearColorGradientKeepAlpha(dl, v0, v1, ImVec2(a.x, a.y), ImVec2(a.x, b.y), Col(top, alpha), Col(bottom, alpha));
}

std::string Fmt(const char* f, double v)
{
    char b[64];
    std::snprintf(b, sizeof b, f, v);
    return b;
}

std::string Duration(int64_t ms)
{
    if (ms <= 0) return {};
    if (ms < 10000) return Fmt("%.1f s", double(ms) / 1000.0);
    char b[32];
    std::snprintf(b, sizeof b, "%d:%02d", int(ms / 60000), int((ms / 1000) % 60));
    return b;
}

const char* const kModeNames[] = {"One shot", "Mono", "Gate", "Loop"};
const char* const kSyncNames[] = {"Off", "Pitch", "Slice", "Stretch"};
const char* const kFxNames[] = {"Off", "Distort", "Crush", "Flanger"};
const char* const kBankNames[] = {"A", "B", "C", "D"};
const char* const kSlotTitles[] = {"BANK A", "BANK B", "BANK C", "BANK D", "MASTER"};

// pad knob mappings (0..1 <-> the pad's field)
float GainToNorm(float db) { return (db + 60.0f) / 72.0f; }
float NormToGain(float n) { return std::round((n * 72.0f - 60.0f) * 10.0f) / 10.0f; }
float PanToNorm(float p) { return (p + 1.0f) * 0.5f; }
float NormToPan(float n) { return std::round((n * 2.0f - 1.0f) * 100.0f) / 100.0f; }
float TuneToNorm(float t) { return (t + 48.0f) / 96.0f; }
// in semitones; with Shift held finer, in tenths
float NormToTune(float n)
{
    const float t = n * 96.0f - 48.0f;
    return ImGui::GetIO().KeyShift ? std::round(t * 10.0f) / 10.0f : std::round(t);
}
float Same(float v) { return v; }
// filter cutoff: across 20 Hz ... 20 kHz on a log scale; resonance: the peak's height in dB
float HzToNorm(float hz) { return std::log(std::clamp(hz, kFilterMinHz, kFilterMaxHz) / kFilterMinHz) / std::log(kFilterMaxHz / kFilterMinHz); }
float NormToHz(float n)
{
    const float hz = kFilterMinHz * std::pow(kFilterMaxHz / kFilterMinHz, std::clamp(n, 0.0f, 1.0f));
    return hz < 100 ? std::round(hz * 10) / 10 : hz < 1000 ? std::round(hz) : std::round(hz / 10) * 10;
}
constexpr float kQMinDb = -6.0f, kQMaxDb = 20.0f; // 20 log10 of kFilterMinQ, kFilterMaxQ
float QToNorm(float q) { return (20 * std::log10(std::clamp(q, kFilterMinQ, kFilterMaxQ)) - kQMinDb) / (kQMaxDb - kQMinDb); }
float NormToQ(float n)
{
    const float q = std::pow(10.0f, (kQMinDb + std::clamp(n, 0.0f, 1.0f) * (kQMaxDb - kQMinDb)) / 20);
    return std::clamp(std::fabs(q - kFilterFlatQ) < 0.03f ? kFilterFlatQ : std::round(q * 100) / 100, kFilterMinQ, kFilterMaxQ);
}
std::string HzText(float hz) { return hz >= 1000 ? Fmt("%.1f kHz", hz / 1000) : Fmt("%.0f Hz", hz); }
std::string QText(float q)
{
    const float db = std::round(20 * std::log10(q / kFilterFlatQ));
    return db == 0 ? std::string("0 dB") : Fmt("%+.0f dB", db);
}
float TimeToNorm(float s) { return std::cbrt(std::clamp(s, 0.0f, 10.0f) / 10.0f); }
float NormToTime(float n) { return std::round(10.0f * n * n * n * 1000.0f) / 1000.0f; }

std::string TimeText(float s) { return s < 1.0f ? Fmt("%.0f ms", s * 1000.0) : Fmt("%.2f s", s); }

bool EndsWith(std::string s, const char* tail)
{
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    const size_t n = std::strlen(tail);
    return s.size() >= n && s.compare(s.size() - n, n, tail) == 0;
}

/// The keys that play this bank's pads, laid out like the pads: bottom row first.
const ImGuiKey kPadKeys[kPadsPerBank] = {ImGuiKey_Z, ImGuiKey_X, ImGuiKey_C, ImGuiKey_V, ImGuiKey_A, ImGuiKey_S, ImGuiKey_D, ImGuiKey_F,
                                         ImGuiKey_Q, ImGuiKey_W, ImGuiKey_E, ImGuiKey_R, ImGuiKey_1, ImGuiKey_2, ImGuiKey_3, ImGuiKey_4};
const char* const kPadKeyNames = "ZXCVASDFQWER1234";

#ifdef __APPLE__
constexpr const char* kUndoTip = "Undo (Cmd+Z)";
constexpr const char* kRedoTip = "Redo (Cmd+Shift+Z)";
#else
constexpr const char* kUndoTip = "Undo (Ctrl+Z)";
constexpr const char* kRedoTip = "Redo (Ctrl+Shift+Z or Ctrl+Y)";
#endif

/// Popups and dialogs are lighter than the window behind them, with an outline and a shadow.
constexpr uint32_t kPopupColor = 0x2d3138, kPopupBorder = 0x6b7683;
constexpr float kDialogPadY = 9; ///< above and below a dialog button's text

/// A button in a dialog: taller than ImGui's own.
bool DialogButton(const char* label, float scale)
{
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(14 * scale, kDialogPadY * scale));
    const bool clicked = ImGui::Button(label);
    ImGui::PopStyleVar();
    return clicked;
}

/// The outline and shadow of every popup, menu and tooltip that is open, after all are drawn.
void OutlinePopups(float scale)
{
    for (ImGuiWindow* w : ImGui::GetCurrentContext()->Windows)
    {
        if (!w->Active || w->Hidden || !(w->Flags & (ImGuiWindowFlags_Popup | ImGuiWindowFlags_Tooltip))) continue;
        const ImVec2 a = w->Pos, b(w->Pos.x + w->Size.x, w->Pos.y + w->Size.y);
        ImDrawList* dl = w->DrawList;
        dl->PushClipRectFullScreen();
        constexpr int kRings = 10;
        for (int i = 1; i <= kRings; ++i)
        {
            const float d = float(i) * 1.5f * scale, fade = 1.0f - float(i) / float(kRings + 1);
            dl->AddRect(ImVec2(a.x - d, a.y - d), ImVec2(b.x + d, b.y + d), Col(0x000000, 0.35f * fade * fade), w->WindowRounding + d, 0, 2.0f * scale);
        }
        dl->AddRect(a, b, Col(kPopupBorder), w->WindowRounding, 0, std::max(1.0f, scale));
        dl->PopClipRect();
    }
}

/// A gear with eight teeth, r to their tips.
void GearIcon(ImDrawList* dl, ImVec2 c, float r, ImU32 col, float thickness)
{
    constexpr float kTooth = 6.2831853f / 8;
    for (int i = 0; i < 8; ++i)
        for (const auto& [turn, radius] : {std::pair{-0.32f, 0.72f}, {-0.2f, 1.0f}, {0.2f, 1.0f}, {0.32f, 0.72f}})
        {
            const float a = (float(i) + turn) * kTooth;
            dl->PathLineTo(ImVec2(c.x + r * radius * std::cos(a), c.y + r * radius * std::sin(a)));
        }
    dl->PathStroke(col, ImDrawFlags_Closed, thickness);
    dl->AddCircle(c, r * 0.32f, col, 0, thickness);
}

/// A curved arrow back (undo) or, mirrored, forward (redo), in a box of `size` around c.
void HistoryArrow(ImDrawList* dl, ImVec2 c, float size, ImU32 col, bool redo, float thickness)
{
    const float d = redo ? -1.0f : 1.0f;
    auto P = [&](float x, float y) { return ImVec2(c.x + d * x * size, c.y + y * size); };
    dl->PathLineTo(P(-0.32f, -0.22f));
    for (int k = 0; k <= 14; ++k)
    {
        const float a = -1.5707963f + 3.1415927f * float(k) / 14.0f;
        dl->PathLineTo(P(0.08f + 0.27f * std::cos(a), 0.05f + 0.27f * std::sin(a)));
    }
    dl->PathLineTo(P(-0.22f, 0.32f));
    dl->PathStroke(col, 0, thickness);
    if (redo)
        dl->AddTriangleFilled(P(-0.5f, -0.22f), P(-0.28f, -0.03f), P(-0.28f, -0.41f), col);
    else
        dl->AddTriangleFilled(P(-0.5f, -0.22f), P(-0.28f, -0.41f), P(-0.28f, -0.03f), col);
}
} // namespace

#define PX(v) ((v) * m_scale)

EditorUi::EditorUi(BeatsPlugin& plugin, void* nativeWindow) : m_plugin(plugin), m_native(nativeWindow)
{
    for (int i = 0; i < kPads; ++i) m_seenHits[size_t(i)] = plugin.GetEngine().Hits(i);
    for (auto& f : m_flash) f = -10;
    // development aid: SCBEATS_EDITOR_VIEW=fx opens on the effects (screenshots)
    // and SCBEATS_EDITOR_VIEW=upload with the question Save asks about the pads' own files
    if (const char* view = std::getenv("SCBEATS_EDITOR_VIEW"); view && std::strcmp(view, "fx") == 0) m_view = View::Fx;
    if (const char* view = std::getenv("SCBEATS_EDITOR_VIEW"); view && std::strcmp(view, "upload") == 0) m_uploadAsk = true;
    if (const char* view = std::getenv("SCBEATS_EDITOR_VIEW"); view && std::strcmp(view, "favorites") == 0) m_filters.mine = 2;
    if (const char* view = std::getenv("SCBEATS_EDITOR_VIEW"); view && std::strncmp(view, "settings", 8) == 0)
    {
        m_settingsOpen = true; // settings:1 the assistants, settings:2 help, settings:3 the pad lights, settings:4 audio and MIDI
        if (view[8] == ':') m_settingsTab = SettingsTab(std::clamp(std::atoi(view + 9), 0, m_plugin.Setup() ? 4 : 2));
    }
    if (const char* view = std::getenv("SCBEATS_EDITOR_VIEW"); view && std::strncmp(view, "filter", 6) == 0)
    {
        m_showFilter = true;
        if (view[6] == ':') m_plugin.Select(std::atoi(view + 7));
    }
    if (const nlohmann::json all = ReadSetting("pads_8x8"); all.is_boolean()) m_allBanks = all.get<bool>();
#ifdef SCBEATS_ORANGATOR
    if (const nlohmann::json large = ReadSetting("orangator_large"); large.is_boolean()) m_orangatorLarge = large.get<bool>();
    // for screenshots: orangator beside the pads, orangator:1 larger
    if (const char* view = std::getenv("SCBEATS_EDITOR_VIEW"); view && std::strncmp(view, "orangator", 9) == 0) m_orangatorPad = 0, m_orangatorLarge = view[9] == ':';
#endif
    // for screenshots, nothing saved: 8x8, 4x4
    if (const char* view = std::getenv("SCBEATS_EDITOR_VIEW"); view && (std::strcmp(view, "8x8") == 0 || std::strcmp(view, "4x4") == 0))
        m_allBanks = view[0] == '8';
    if (const char* view = std::getenv("SCBEATS_EDITOR_VIEW"); view && std::strncmp(view, "generate", 8) == 0)
    {
        m_genTab = true;
        if (view[8] == ':') ApplyGenRecipe(std::atoi(view + 9));
    }
}

// =====================================================================================
// fonts, style
// =====================================================================================

void EditorUi::SetupFontsAndStyle(float scale, float rasterizerDensity)
{
    m_scale = scale;
    ImGuiIO& io = ImGui::GetIO();
    io.Fonts->Clear();
    ImFontConfig cfg;
    cfg.FontDataOwnedByAtlas = false;
    cfg.RasterizerDensity = rasterizerDensity; // glyphs at the display's pixel density (Retina)
    auto addFont = [&](EmbeddedFile file, float px) -> ImFont* {
        ImFont* f = io.Fonts->AddFontFromMemoryTTF(const_cast<unsigned char*>(file.data), int(file.size), px * scale, &cfg,
                                                   io.Fonts->GetGlyphRangesCyrillic());
        if (!f)
        {
            ImFontConfig def;
            def.SizePixels = px * scale;
            def.RasterizerDensity = rasterizerDensity;
            f = io.Fonts->AddFontDefault(&def);
        }
        return f;
    };
    m_fontRegular = addFont(embedded::FontRegular(), 16.0f);
    m_fontSmall = addFont(embedded::FontRegular(), 14.0f);
    m_fontSettings = addFont(embedded::FontRegular(), 18.0f);
    m_fontTitle = addFont(embedded::FontMedium(), 22.0f);
    m_fontLabel = addFont(embedded::FontSemiBold(), 12.5f);
    m_fontLcd = addFont(embedded::FontMedium(), 18.0f);
    io.FontDefault = m_fontRegular;
    io.Fonts->Build();

    ImGuiStyle& st = ImGui::GetStyle();
    st = ImGuiStyle();
    st.WindowRounding = 6;
    st.PopupRounding = 6;
    st.FrameRounding = 5;
    st.GrabRounding = 4;
    st.ScrollbarRounding = 4;
    st.WindowBorderSize = 1;
    st.PopupBorderSize = 1;
    st.FrameBorderSize = 1;
    st.FramePadding = ImVec2(8, 5);
    st.ItemSpacing = ImVec2(8, 6);
    st.WindowPadding = ImVec2(10, 10);
    st.ScrollbarSize = 10;
    ImVec4* c = st.Colors;
    c[ImGuiCol_Text] = Col4(kTextColor);
    c[ImGuiCol_TextDisabled] = Col4(0x8d949c);
    c[ImGuiCol_WindowBg] = Col4(0x1d1f22);
    c[ImGuiCol_ChildBg] = Col4(0, 0);
    c[ImGuiCol_PopupBg] = Col4(kPopupColor);
    c[ImGuiCol_Border] = Col4(0x0b0c0d);
    c[ImGuiCol_FrameBg] = Col4(kWellColor);
    c[ImGuiCol_FrameBgHovered] = Col4(0x1a1c1e);
    c[ImGuiCol_FrameBgActive] = Col4(0x1a1c1e);
    c[ImGuiCol_Button] = Col4(0x434951);
    c[ImGuiCol_ButtonHovered] = Col4(0x535a64);
    c[ImGuiCol_ButtonActive] = Col4(0x363b42);
    c[ImGuiCol_ModalWindowDimBg] = Col4(0x000000, 0.5f);
    c[ImGuiCol_Header] = Col4(0x2b4a63);
    c[ImGuiCol_HeaderHovered] = Col4(0x40474f);
    c[ImGuiCol_HeaderActive] = Col4(0x2b4a63);
    c[ImGuiCol_Separator] = Col4(0x0b0c0d);
    c[ImGuiCol_ScrollbarBg] = Col4(0, 0);
    c[ImGuiCol_ScrollbarGrab] = Col4(0x3a3d42);
    c[ImGuiCol_ScrollbarGrabHovered] = Col4(0x4a4e54);
    c[ImGuiCol_ScrollbarGrabActive] = Col4(kAccent);
    c[ImGuiCol_TextSelectedBg] = Col4(kAccent, 0.35f);
    c[ImGuiCol_CheckMark] = Col4(kAccent);
    c[ImGuiCol_NavHighlight] = Col4(kAccent, 0.5f);
    c[ImGuiCol_DragDropTarget] = Col4(kAccent);
    st.ScaleAllSizes(scale);
}

// =====================================================================================
// small widgets
// =====================================================================================

float EditorUi::TextWidth(ImFont* f, const char* text) const { return f->CalcTextSizeA(f->FontSize, FLT_MAX, 0, text).x; }

void EditorUi::TextClipped(ImFont* f, float x, float y, float maxW, uint32_t color, const std::string& text)
{
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (maxW <= 0) return;
    if (TextWidth(f, text.c_str()) <= maxW)
    {
        dl->AddText(f, f->FontSize, ImVec2(x, y), Col(color), text.c_str());
        return;
    }
    std::string s = text;
    while (!s.empty() && TextWidth(f, (s + "...").c_str()) > maxW)
    {
        s.pop_back();
        while (!s.empty() && (static_cast<unsigned char>(s.back()) & 0xC0) == 0x80) s.pop_back(); // whole UTF-8 characters
        if (!s.empty() && static_cast<unsigned char>(s.back()) >= 0xC0) s.pop_back();
    }
    s += "...";
    dl->AddText(f, f->FontSize, ImVec2(x, y), Col(color), s.c_str());
}

void EditorUi::Engrave(float x, float y, const char* text)
{
    ImGui::GetWindowDrawList()->AddText(m_fontLabel, m_fontLabel->FontSize, ImVec2(x, y), Col(kEngraveColor), text);
}

void EditorUi::Well(float x, float y, float w, float h, float rounding)
{
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(ImVec2(x, y), ImVec2(x + w, y + h), Col(kWellColor), PX(rounding));
    // inset: dark top edge, a faint light bottom edge
    dl->AddRect(ImVec2(x, y), ImVec2(x + w, y + h), Col(0x000000, 0.55f), PX(rounding));
    dl->AddLine(ImVec2(x + PX(rounding), y + h + 0.5f), ImVec2(x + w - PX(rounding), y + h + 0.5f), Col(0xffffff, 0.05f));
}

void EditorUi::Chassis(float x, float y, float w, float h)
{
    ImDrawList* dl = ImGui::GetWindowDrawList();
    GradRect(dl, ImVec2(x, y), ImVec2(x + w, y + h), 0x26282b, 0x1b1c1e, PX(10));
    dl->AddRect(ImVec2(x, y), ImVec2(x + w, y + h), Col(0x000000, 0.6f), PX(10));
    dl->AddLine(ImVec2(x + PX(10), y + 1), ImVec2(x + w - PX(10), y + 1), Col(0xffffff, 0.06f));
}

bool EditorUi::Button(const char* id, const char* label, float x, float y, float w, float h, bool active, bool enabled)
{
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGui::SetCursorScreenPos(ImVec2(x, y));
    ImGui::PushID(id);
    const bool clicked = ImGui::InvisibleButton("##b", ImVec2(w, h)) && enabled;
    const bool hovered = enabled && ImGui::IsItemHovered();
    const bool held = enabled && ImGui::IsItemActive();
    ImGui::PopID();
    uint32_t top = kButtonTop, bottom = kButtonBottom;
    if (held)
        top = 0x26282c, bottom = 0x303338;
    else if (hovered)
        top = 0x44484e, bottom = 0x2d3034;
    GradRect(dl, ImVec2(x, y), ImVec2(x + w, y + h), top, bottom, PX(5), enabled ? 1.0f : 0.55f);
    dl->AddRect(ImVec2(x, y), ImVec2(x + w, y + h), active ? Col(kAccent, 0.8f) : Col(0x000000, 0.7f), PX(5));
    const float tw = TextWidth(m_fontRegular, label);
    const uint32_t tc = !enabled ? kDimColor : active ? kAccent : kTextColor;
    dl->AddText(m_fontRegular, m_fontRegular->FontSize, ImVec2(std::round(x + (w - tw) * 0.5f), std::round(y + (h - m_fontRegular->FontSize) * 0.5f)),
                Col(tc), label);
    return clicked;
}

int EditorUi::Segmented(const char* id, const char* const* labels, int count, int current, float x, float y, float w, float h, ImFont* font)
{
    ImDrawList* dl = ImGui::GetWindowDrawList();
    Well(x, y, w, h, 5);
    const float sw = w / float(count);
    int clicked = -1;
    ImGui::PushID(id);
    for (int i = 0; i < count; ++i)
    {
        const float sx = x + sw * float(i);
        ImGui::SetCursorScreenPos(ImVec2(sx, y));
        ImGui::PushID(i);
        if (ImGui::InvisibleButton("##s", ImVec2(sw, h))) clicked = i;
        const bool hovered = ImGui::IsItemHovered();
        ImGui::PopID();
        const ImVec2 a(sx + PX(2), y + PX(2)), b(sx + sw - PX(2), y + h - PX(2));
        if (i == current)
        {
            GradRect(dl, a, b, 0x2f5470, 0x223e54, PX(4));
            dl->AddRect(a, b, Col(kAccent, 0.45f), PX(4));
        }
        else if (hovered)
            dl->AddRectFilled(a, b, Col(0xffffff, 0.05f), PX(4));
        ImFont* f = font ? font : m_fontSmall;
        const float tw = TextWidth(f, labels[i]);
        dl->AddText(f, f->FontSize, ImVec2(std::round(sx + (sw - tw) * 0.5f), std::round(y + (h - f->FontSize) * 0.5f)),
                    Col(i == current ? kAccent : hovered ? kTextColor : 0xaab0b7), labels[i]);
    }
    ImGui::PopID();
    return clicked;
}

float EditorUi::KnobCellHeight(float diameter) const { return diameter + m_fontLabel->FontSize + m_fontSmall->FontSize + PX(6); }

bool EditorUi::KnobCore(const char* id, float& v, float def, float x, float y, float w, float diameter, const char* label,
                        const std::string& valueText, bool* activated, bool* deactivated, bool lit, float wheelStep)
{
    ImGuiIO& io = ImGui::GetIO();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float r = diameter * 0.5f;
    const ImVec2 c(std::round(x + w * 0.5f), std::round(y + r));
    ImGui::SetCursorScreenPos(ImVec2(c.x - std::max(r, w * 0.35f), y));
    ImGui::InvisibleButton(id, ImVec2(std::max(diameter, w * 0.7f), diameter + m_fontLabel->FontSize));
    ImGuiStorage* st = ImGui::GetStateStorage();
    const ImGuiID sid = ImGui::GetItemID();
    bool changed = false;
    if (ImGui::IsItemActivated())
    {
        st->SetFloat(sid, v);
        *activated = true;
    }
    if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
    {
        v = def;
        st->SetFloat(sid, def);
        changed = true;
    }
    else if (ImGui::IsItemActive())
    {
        const float start = st->GetFloat(sid, v);
        const float dy = (io.MouseClickedPos[0].y - io.MousePos.y) / m_scale;
        const float nv = std::clamp(start + dy * (io.KeyShift ? 0.001f : 0.005f), 0.0f, 1.0f);
        if (nv != v)
        {
            v = nv;
            changed = true;
        }
    }
    if (ImGui::IsItemDeactivated()) *deactivated = true;
    if (ImGui::IsItemHovered() && !ImGui::IsItemActive() && io.MouseWheel != 0)
    {
        v = std::clamp(v + io.MouseWheel * (io.KeyShift ? 0.005f : wheelStep), 0.0f, 1.0f);
        changed = true;
        *activated = *deactivated = true; // one gesture
    }
    const bool hot = ImGui::IsItemHovered() || ImGui::IsItemActive();

    // the dial: a track from 7 to 5 o'clock, the value in the accent
    const float a0 = 0.75f * kPi, a1 = 2.25f * kPi;
    const float av = a0 + (a1 - a0) * v;
    dl->PathArcTo(c, r - PX(1.5f), a0, a1, 40);
    dl->PathStroke(Col(0x0a0b0c), 0, PX(3.5f));
    if (v > 0.001f)
    {
        dl->PathArcTo(c, r - PX(1.5f), a0, av, 40);
        dl->PathStroke(lit ? Col(kAccent) : Col(0x5c636b), 0, PX(3.0f));
    }
    const float rb = r - PX(5);
    const int v0 = dl->VtxBuffer.Size;
    dl->AddCircleFilled(c, rb, IM_COL32_WHITE, 32);
    ImGui::ShadeVertsLinearColorGradientKeepAlpha(dl, v0, dl->VtxBuffer.Size, ImVec2(c.x, c.y - rb), ImVec2(c.x, c.y + rb),
                                                  Col(hot ? 0x50545a : 0x464a50), Col(0x232528));
    dl->AddCircle(c, rb, Col(0x000000, 0.7f), 32, 1.0f);
    const ImVec2 dir(std::cos(av), std::sin(av));
    dl->AddLine(c + dir * (rb * 0.25f), c + dir * (rb - PX(1.5f)), Col(0xf2f4f6), PX(2.0f));

    // legend and value
    const float ly = y + diameter + PX(2);
    const float lw = TextWidth(m_fontLabel, label);
    dl->AddText(m_fontLabel, m_fontLabel->FontSize, ImVec2(std::round(x + (w - lw) * 0.5f), ly), Col(kEngraveColor), label);
    const float vw = TextWidth(m_fontSmall, valueText.c_str());
    dl->AddText(m_fontSmall, m_fontSmall->FontSize, ImVec2(std::round(x + (w - vw) * 0.5f), ly + m_fontLabel->FontSize + PX(1)),
                Col(hot ? kLcdText : 0xa7adb4), valueText.c_str());
    return changed;
}

void EditorUi::ParamKnob(clap_id param, const char* label, float x, float y, float w, float diameter, const std::string& valueText, bool lit)
{
    const ParamSpec* spec = FindParam(param);
    if (!spec) return;
    const double range = spec->max - spec->min;
    float n = float((m_plugin.ParamValue(param) - spec->min) / range);
    const float def = float((spec->def - spec->min) / range);
    bool act = false, deact = false;
    char id[32];
    std::snprintf(id, sizeof id, "##p%u", unsigned(param));
    const bool changed = KnobCore(id, n, def, x, y, w, diameter, label, valueText, &act, &deact, lit);
    if (act) m_plugin.BeginGesture(param);
    if (changed)
    {
        double val = spec->min + double(n) * range;
        if (spec->stepped) val = std::round(val);
        m_plugin.SetParamFromUi(param, val);
        if (param == kParamVolume) m_plugin.SetVolumeFromUi(val, false);
    }
    if (deact)
    {
        m_plugin.EndGesture(param);
        if (param == kParamVolume) m_plugin.SetVolumeFromUi(m_plugin.ParamValue(param), true);
    }
}

void EditorUi::PadKnob(const char* id, const char* label, float x, float y, float w, float diameter, float value, float def, float (*toNorm)(float),
                       float (*fromNorm)(float), void (*set)(Pad&, float), const std::string& valueText, float wheelStep)
{
    float n = toNorm(value);
    bool act = false, deact = false;
    if (KnobCore(id, n, toNorm(def), x, y, w, diameter, label, valueText, &act, &deact, true, wheelStep))
    {
        const float nv = fromNorm(n);
        m_plugin.EditPad(m_plugin.SelectedPad(), [&](Pad& p) { set(p, nv); });
    }
}

// =====================================================================================
// helpers
// =====================================================================================

std::string EditorUi::PadName(int pad) const
{
    char b[8];
    std::snprintf(b, sizeof b, "%s%02d", kBankNames[pad / kPadsPerBank], pad % kPadsPerBank + 1);
    return b;
}

std::string EditorUi::SoundTitle(const Pad& p) const
{
    return m_plugin.PadTitle(p);
}

const std::vector<float>& EditorUi::Peaks(const std::string& assetId)
{
    static const std::vector<float> kNone;
    if (auto it = m_peaks.find(assetId); it != m_peaks.end()) return it->second;
    const AudioPtr a = m_plugin.Sound(assetId);
    if (!a || a->Frames() == 0) return kNone;
    constexpr size_t kBins = 600;
    std::vector<float> peaks(kBins * 2, 0.0f);
    const size_t n = a->Frames();
    for (size_t b = 0; b < kBins; ++b)
    {
        const size_t from = b * n / kBins, to = std::max(from + 1, (b + 1) * n / kBins);
        float lo = 0, hi = 0;
        for (const auto& ch : a->channels)
            for (size_t i = from; i < to && i < n; ++i)
            {
                lo = std::min(lo, ch[i]);
                hi = std::max(hi, ch[i]);
            }
        peaks[b * 2] = lo;
        peaks[b * 2 + 1] = hi;
    }
    if (m_peaks.size() > 128) m_peaks.clear();
    return m_peaks[assetId] = std::move(peaks);
}

int EditorUi::PadAt(float x, float y) const
{
    if (!m_padRectsValid || m_view != View::Pads) return -1;
    for (int i = 0; i < kPads; ++i)
    {
        const float px = m_padRects[size_t(i) * 3], py = m_padRects[size_t(i) * 3 + 1], s = m_padRects[size_t(i) * 3 + 2];
        if (x >= px && x < px + s && y >= py && y < py + s) return i;
    }
    return -1;
}

void EditorUi::SelectPad(int pad)
{
    m_plugin.SetBank(pad / kPadsPerBank);
    m_plugin.Select(pad % kPadsPerBank);
}

void EditorUi::AssignAsset(int pad, const samplecloud::Asset& a)
{
    m_plugin.StopAudition();
    m_plugin.AssignSound(pad, a.id, CloudSession::InfoFrom(a));
}

namespace
{
std::string NameKey(const std::string& s)
{
    std::string out;
    for (unsigned char c : s)
        if (!std::isspace(c) || (!out.empty() && out.back() != ' ')) out += std::isspace(c) ? ' ' : char(std::tolower(c));
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}
} // namespace

void EditorUi::Save(bool asNew)
{
    m_saveOverId.clear();
    // a new kit on sample.cloud with the name of one the user has: ask first
    const KitMeta& meta = m_plugin.Meta();
    const bool signedIn = m_plugin.Cloud().SignedIn();
    const bool makesNew = asNew || meta.id.empty() || !meta.editable;
    if (signedIn && makesNew && m_v)
    {
        const std::string key = NameKey(meta.title.empty() ? "Untitled kit" : meta.title);
        for (const auto& k : m_v->myKits)
            if (!k.id.empty() && NameKey(k.title.empty() ? "Untitled kit" : k.title) == key)
            {
                m_replaceAsk = k;
                m_replaceAsNew = asNew;
                return;
            }
    }
    SaveNow(asNew);
}

void EditorUi::SaveNow(bool asNew)
{
    if (m_plugin.Cloud().SignedIn() && m_plugin.LocalFilePads() > 0)
    {
        m_uploadAsk = true;
        m_uploadAsNew = asNew;
        m_rightsConfirmed = false;
    }
    else
        m_plugin.SaveKit(asNew, false, m_saveOverId);
}

void EditorUi::DrawReplaceQuestion()
{
    if (!m_replaceAsk.id.empty())
    {
        ImGui::OpenPopup("replace_kit");
        m_replaceTitle = m_replaceAsk.title;
        m_replaceId = m_replaceAsk.id;
        m_replaceAsk = {};
    }
    const ImVec2 size = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowPos(ImVec2(size.x * 0.5f, size.y * 0.5f), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(PX(440), 0));
    if (!ImGui::BeginPopupModal("replace_kit", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize)) return;
    ImGui::PushTextWrapPos(PX(420));
    ImGui::PushFont(m_fontTitle);
    ImGui::Text("Replace \"%s\"?", m_replaceTitle.empty() ? "Untitled kit" : m_replaceTitle.c_str());
    ImGui::PopFont();
    ImGui::Spacing();
    ImGui::TextWrapped("You already have a kit with this name on sample.cloud. Replace it with this one, or keep both "
                       "(rename this kit at the top first to tell them apart).");
    ImGui::Spacing();
    if (DialogButton("Replace", m_scale))
    {
        ImGui::CloseCurrentPopup();
        m_saveOverId = m_replaceId;
        const bool asNew = m_replaceAsNew;
        const std::string over = m_saveOverId;
        SaveNow(asNew);
        m_saveOverId = over; // for the upload question that may follow
    }
    ImGui::SameLine();
    if (DialogButton("Keep both", m_scale))
    {
        ImGui::CloseCurrentPopup();
        m_saveOverId.clear();
        SaveNow(m_replaceAsNew);
    }
    ImGui::SameLine();
    if (DialogButton("Cancel", m_scale)) ImGui::CloseCurrentPopup();
    ImGui::PopTextWrapPos();
    ImGui::EndPopup();
}

void EditorUi::DrawUploadQuestion()
{
    if (m_uploadAsk)
    {
        ImGui::OpenPopup("upload_files");
        m_uploadAsk = false;
    }
    const ImVec2 size = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowPos(ImVec2(size.x * 0.5f, size.y * 0.5f), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(PX(460), 0));
    if (!ImGui::BeginPopupModal("upload_files", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize)) return;
    const int n = m_plugin.LocalFilePads();
    ImGui::PushTextWrapPos(PX(440));
    ImGui::PushFont(m_fontTitle);
    ImGui::Text("Upload your sounds with the kit?");
    ImGui::PopFont();
    ImGui::Spacing();
    ImGui::TextWrapped("%d pad%s play%s files from this computer. To have them in the kit on sample.cloud, they are uploaded to "
                       "your account. They stay unlisted: they play only in kits that use them.",
                       n, n == 1 ? "" : "s", n == 1 ? "s" : "");
    ImGui::Spacing();
    ImGui::Checkbox("I made these sounds or have the right to share them", &m_rightsConfirmed);
    ImGui::Spacing();
    ImGui::BeginDisabled(!m_rightsConfirmed);
    if (DialogButton("Upload and save", m_scale))
    {
        m_plugin.SaveKit(m_uploadAsNew, true, m_saveOverId);
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (DialogButton("Save without them", m_scale))
    {
        m_plugin.SaveKit(m_uploadAsNew, false, m_saveOverId);
        ImGui::CloseCurrentPopup();
    }
    ImGui::SetItemTooltip("Those pads are empty in the kit on sample.cloud; here they keep their files.");
    ImGui::SameLine();
    if (DialogButton("Cancel", m_scale)) ImGui::CloseCurrentPopup();
    ImGui::PopTextWrapPos();
    ImGui::EndPopup();
}

void EditorUi::Tap()
{
    const double now = ImGui::GetTime();
    if (!m_taps.empty() && now - m_taps.back() > 2.0) m_taps.clear();
    m_taps.push_back(now);
    if (m_taps.size() > 5) m_taps.erase(m_taps.begin());
    if (m_taps.size() < 2) return;
    const double interval = (m_taps.back() - m_taps.front()) / double(m_taps.size() - 1);
    if (interval <= 0) return;
    m_plugin.SetFollowHost(false);
    m_plugin.SetKitBpm(std::round(60.0 / interval * 10.0) / 10.0);
}

void EditorUi::OnFilesDropped(const std::vector<std::string>& paths, float x, float y)
{
    // the file just dragged out, let go over the plugin again: the sound stays where it was dragged from
    if (paths.size() == 1 && paths[0] == m_draggedOut && (m_draggingOut || ImGui::GetTime() - m_draggedOutAt < 5)) return;
    // a kit, wherever it is dropped (the first one, should there be more files)
    if (const auto kit = std::find_if(paths.begin(), paths.end(), [](const std::string& p) { return EndsWith(p, ".json"); }); kit != paths.end())
    {
        m_message.clear(); // the status line is for what comes of it
        m_plugin.OpenKitFile(*kit);
        return;
    }
    int pad = PadAt(x, y);
    if (pad < 0) pad = m_plugin.SelectedPad();
    const int placed = m_plugin.AssignFiles(pad, paths);
    if (placed > 0) SelectPad(pad);
    m_message = placed ? std::to_string(placed) + (placed == 1 ? " sound placed on " : " sounds placed from ") + PadName(pad)
                       : std::string("Nothing to place: drop WAV, AIFF, FLAC, MP3 or Ogg files, or a kit (.json).");
    m_messageTime = ImGui::GetTime();
}

void EditorUi::RunDeferredActions()
{
    if (!m_dragOutPath.empty())
    {
        const std::string path = std::exchange(m_dragOutPath, {});
        // ImGui's own drag ends here: the system's takes over, and the button comes up in another program
        ImGui::ClearActiveID();
        ImGui::ClearDragDrop();
        m_dragOutKey.clear();
        m_draggingOut = true;
        m_draggedOut = path;
        std::weak_ptr<int> alive = m_alive;
        const bool started = platform::DragFileOut(m_native, path, [this, alive] {
            if (alive.expired()) return;
            m_draggingOut = false;
            m_draggedOutAt = ImGui::GetCurrentContext() ? ImGui::GetTime() : 0;
        });
        if (!started)
        {
            m_draggingOut = false;
            m_message = "Could not drag the file out. It is in " + CloudSession::ExportsFolder();
            m_messageTime = ImGui::GetTime();
        }
    }
    const Pick pick = m_pick;
    m_pick = Pick::None;
    if (pick == Pick::AudioFiles)
    {
        const auto paths = platform::PickFiles(m_native, "Load sounds onto pads", "Audio files",
                                               {"*.wav", "*.aif", "*.aiff", "*.flac", "*.mp3", "*.ogg"}, true, {});
        if (!paths.empty()) m_plugin.AssignFiles(m_pickPad, paths);
    }
    else if (pick == Pick::KitFile)
    {
        const auto paths = platform::PickFiles(m_native, "Open a kit", "Kits (*.json)", {"*.json"}, false, CloudSession::LocalKitsFolder());
        if (!paths.empty()) m_plugin.OpenKitFile(paths[0]);
    }
}

// =====================================================================================
// the frame
// =====================================================================================

void EditorUi::Frame()
{
    m_plugin.OnMainThread();
    ImGuiIO& io = ImGui::GetIO();
    const ImVec2 size = io.DisplaySize;
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(size);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::Begin("##beats", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus |
                     ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoScrollbar);
    ImGui::PopStyleVar(3);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilledMultiColor(ImVec2(0, 0), size, Col(kChassisTop), Col(kChassisTop), Col(kChassisBottom), Col(kChassisBottom));

    CloudSession::View v;
    m_plugin.Cloud().Read([&](const CloudSession::View& view) { v = view; });
    m_v = &v;
    // a preview that did not play: why, in the status line
    if (v.previewErrors != m_previewErrors)
    {
        if (m_previewErrors >= 0 && !v.previewError.empty())
        {
            m_message = v.previewError;
            m_messageTime = ImGui::GetTime();
        }
        m_previewErrors = v.previewErrors;
    }
    // the user's kits, to know their names when a new one is saved
    if (v.account == CloudSession::Account::SignedIn && !v.kitsLoaded && !v.kitsLoading && ImGui::GetTime() - m_kitsRequested > 30)
    {
        m_kitsRequested = ImGui::GetTime();
        m_plugin.Cloud().LoadKits();
    }
    if (!m_searchedOnce)
    {
        m_searchedOnce = true;
        m_plugin.Cloud().Search(m_filters, false);
    }
    // the search follows typing after a pause
    if (m_queryChanged >= 0 && ImGui::GetTime() - m_queryChanged > 0.35)
    {
        m_queryChanged = -1;
        m_filters.q = m_query;
        m_plugin.Cloud().Search(m_filters, false);
    }

    const float m = PX(12);
    const float topH = PX(58);
    DrawTopBar(v);

    const float W = size.x, H = size.y;
    const float statusH = PX(26);
    const float bodyY = topH + m * 0.5f;
    const float bodyH = H - bodyY - statusH - m * 0.5f;
    const float browserW = std::clamp(W * 0.28f, PX(300), PX(440));
    const float browserX = W - m - browserW;
    const float leftW = browserX - m * 2;
    const float deckW = std::round(leftW * 0.55f);
    const float panelX = m + deckW + m;
    const float panelW = browserX - m - panelX;

#ifdef SCBEATS_ORANGATOR
    const bool overPads = m_orangatorOpen >= 0 && m_view == View::Pads && m_orangatorLarge;
    if (overPads) m_padRectsValid = false;
#else
    const bool overPads = false;
#endif
    if (!overPads) DrawDeck(m, bodyY, deckW, bodyH);
#ifdef SCBEATS_ORANGATOR
    const bool orangator = m_orangatorOpen >= 0 && m_view == View::Pads;
    const float orangatorX = overPads ? m : panelX;
    if (orangator) DrawOrangator(orangatorX, bodyY, W - m - orangatorX, bodyH);
    else m_orangatorPlace.visible = false;
#else
    const bool orangator = false;
#endif
    if (orangator) {}
    else if (m_view == View::Pads)
        DrawPanel(panelX, bodyY, panelW, bodyH);
    else
    {
        m_padRectsValid = false;
        const float headH = PX(70);
        DrawFxView(m, bodyY + headH, browserX - m * 2, bodyH - headH);
    }
    if (!orangator) DrawBrowser(v, browserX, bodyY, browserW, bodyH);
    DrawStatus(v, m, H - statusH, W - m * 2);
    HandleKeys();
    DrawKitsMenu(v);
    DrawSettings();
#ifdef SCBEATS_ORANGATOR
    // its window is in front of everything drawn here
    if (ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel)) m_orangatorPlace.visible = false;
#endif

    // a sound dragged out of the window: into another program once its file is there
    if (const ImGuiPayload* pl = ImGui::GetDragDropPayload(); pl && pl->IsDataType("SCB_ASSET") && !m_dragOutKey.empty())
    {
        const ImVec2 mp = io.MousePos;
        const bool outside = !ImGui::IsMousePosValid(&mp) || mp.x < 0 || mp.y < 0 || mp.x >= W || mp.y >= H;
        const auto e = v.exports.find(m_dragOutKey);
        if (outside && !m_draggingOut && e != v.exports.end() && e->second.ready) m_dragOutPath = e->second.path;
    }
    else if (!pl)
        m_dragOutKey.clear();

    ImGui::End();
    OutlinePopups(m_scale);
    m_v = nullptr;
}

#ifdef SCBEATS_ORANGATOR
void EditorUi::DrawOrangator(float x, float y, float w, float h)
{
    Chassis(x, y, w, h);
    const float m = PX(10), barH = PX(30);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const std::string title = "Orangator: a sound for pad " + PadName(m_orangatorOpen);
    dl->AddText(m_fontRegular, m_fontRegular->FontSize, ImVec2(x + m, y + m + (barH - m_fontRegular->FontSize) * 0.5f), Col(kTextColor), title.c_str());
    const float closeW = PX(170);
    if (Button("orangator-close", "Close without a sound", x + w - m - closeW, y + m, closeW, barH)) m_orangatorClose = true;
    ImGui::SetItemTooltip("Back to the sounds. The pad stays as it was.");
    const float largeW = PX(76);
    if (Button("orangator-large", m_orangatorLarge ? "Smaller" : "Larger", x + w - m * 2 - closeW - largeW, y + m, largeW, barH))
    {
        m_orangatorLarge = !m_orangatorLarge;
        SaveSetting("orangator_large", m_orangatorLarge);
    }
    ImGui::SetItemTooltip(m_orangatorLarge ? "Shows the pads beside it." : "Takes the place of the pads too.");
    m_orangatorPlace = {x + m, y + m * 2 + barH, w - m * 2, h - m * 3 - barH, true};
}
#endif

CloudSession::ExportRequest EditorUi::ExportFor(const samplecloud::Asset& a) const
{
    const DragOutSettings d = m_plugin.DragOut();
    CloudSession::ExportRequest r;
    r.assetId = a.id;
    r.info = CloudSession::InfoFrom(a);
    r.format = d.format;
    r.bpm = d.loopsAtTempo ? m_plugin.EffectiveBpm() : 0;
    return r;
}

std::string EditorUi::DragOutStatus(const CloudSession::View& v, const std::string& key, bool* ready) const
{
    *ready = false;
    const auto e = v.exports.find(key);
    if (e == v.exports.end()) return "Preparing the file...";
    if (e->second.failed) return e->second.message;
    if (!e->second.ready) return e->second.message;
    *ready = true;
    const auto slash = e->second.path.find_last_of("/\\");
    return e->second.path.substr(slash == std::string::npos ? 0 : slash + 1);
}

void EditorUi::DrawDragOutSettings()
{
    DragOutSettings d = m_plugin.DragOut();
    bool changed = false;
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Sounds dragged out:");
    ImGui::SameLine();
    if (ImGui::RadioButton("WAV", !d.format.aiff) && d.format.aiff) d.format.aiff = false, changed = true;
    ImGui::SameLine();
    if (ImGui::RadioButton("AIFF", d.format.aiff) && !d.format.aiff)
    {
        d.format.aiff = true;
        if (d.format.bits == 32) d.format.bits = 24;
        changed = true;
    }
    ImGui::SameLine(0, PX(18));
    for (int bits : {16, 24, 32})
    {
        if (bits == 32 && d.format.aiff) continue;
        if (ImGui::RadioButton(bits == 32 ? "32-bit float" : bits == 16 ? "16-bit" : "24-bit", d.format.bits == bits) && d.format.bits != bits)
            d.format.bits = bits, changed = true;
        ImGui::SameLine();
    }
    ImGui::NewLine();
    const std::string tempo = "Loops at the tempo here (" + Fmt("%.1f", m_plugin.EffectiveBpm()) + " BPM)";
    if (ImGui::Checkbox(tempo.c_str(), &d.loopsAtTempo)) changed = true;
    ImGui::SetItemTooltip("On: a loop whose tempo is known is stretched to the tempo of the plugin (the host's with Host), "
                          "so it fits the project's bars as it is. Off: the loop as it is; its tempo is in the file for DAWs that read it.");
    ImGui::Spacing();
    if (DialogButton("Open the folder", m_scale))
    {
        std::error_code ec;
        std::filesystem::create_directories(samplecloud::PathFromUtf8(CloudSession::ExportsFolder()), ec);
        platform::OpenFolder(CloudSession::ExportsFolder());
    }
    ImGui::SetItemTooltip("The files are kept there: a project that uses them goes on reading them from there.");
    if (changed) m_plugin.SetDragOut(d);
}

void EditorUi::HandleKeys()
{
    ImGuiIO& io = ImGui::GetIO();
    // undo and redo: Ctrl (Cmd on a Mac) + Z, with Shift or Ctrl+Y to redo; a text field keeps its own
    if (!io.WantTextInput && io.KeyCtrl && !io.KeyAlt)
    {
        if (ImGui::IsKeyPressed(ImGuiKey_Z))
            io.KeyShift ? m_plugin.Redo() : m_plugin.Undo();
        else if (ImGui::IsKeyPressed(ImGuiKey_Y))
            m_plugin.Redo();
    }
    if (io.WantTextInput || io.KeyCtrl || io.KeyAlt) return;
    const int bank = m_plugin.Bank();
    for (int i = 0; i < kPadsPerBank; ++i)
    {
        const int pad = bank * kPadsPerBank + i;
        int& held = m_keyPad[size_t(i)];
        if (ImGui::IsKeyPressed(kPadKeys[i], false) && !held)
        {
            held = pad + 1;
            m_plugin.PadDown(pad, 110);
        }
        else if (held && !ImGui::IsKeyDown(kPadKeys[i]))
        {
            m_plugin.PadUp(held - 1); // the pad it played, whatever bank is open now
            held = 0;
        }
    }
}

// =====================================================================================
// top bar
// =====================================================================================

void EditorUi::DrawTopBar(const CloudSession::View& v)
{
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float W = ImGui::GetIO().DisplaySize.x;
    const float h = PX(58);
    dl->AddRectFilledMultiColor(ImVec2(0, 0), ImVec2(W, h), Col(0x303237), Col(0x303237), Col(0x222427), Col(0x222427));
    dl->AddLine(ImVec2(0, h - 0.5f), ImVec2(W, h - 0.5f), Col(0x000000, 0.8f));
    dl->AddLine(ImVec2(0, 0.5f), ImVec2(W, 0.5f), Col(0xffffff, 0.06f));
    const float cy = h * 0.5f;
    float x = PX(16);

    // brand: the LED and the name
    dl->AddCircleFilled(ImVec2(x + PX(5), cy), PX(9), Col(kAccent, 0.12f));
    dl->AddCircleFilled(ImVec2(x + PX(5), cy), PX(4.5f), Col(kAccent));
    x += PX(18);
    Engrave(x, cy - PX(16), "SAMPLECLOUD");
    dl->AddText(m_fontTitle, m_fontTitle->FontSize, ImVec2(x, cy - PX(5)), Col(kTextColor), "Beats");
    x += PX(96);

    // the kit's title and tags
    const KitMeta& meta = m_plugin.Meta();
    if (!m_titleEditing && m_titleFor != meta.title)
    {
        std::snprintf(m_title, sizeof m_title, "%s", meta.title.c_str());
        m_titleFor = meta.title;
    }
    // the right-hand group (visibility, save, share, kits, account, settings) takes this much
    const float rightW = PX(30 + 6 + 114 + 8 + 64 + 6 + 56 + 6 + 94 + 6 + 62 + 6 + 86);
    const float rightX = W - PX(14) - rightW;
    const float bpmW = PX(84 + 5 + 44 + 5 + 42 + 5 + 36);
    const float histW = PX(30 + 4 + 30 + 12); // undo and redo, before the tempo
    const float titleW = std::clamp(rightX - PX(16) - bpmW - histW - x - PX(150), PX(96), PX(280));
    ImGui::SetCursorScreenPos(ImVec2(x, cy - PX(15)));
    ImGui::SetNextItemWidth(titleW);
    ImGui::PushFont(m_fontRegular);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(PX(8), PX(6)));
    ImGui::InputTextWithHint("##title", "Untitled kit", m_title, sizeof m_title, meta.editable ? 0 : ImGuiInputTextFlags_None);
    ImGui::PopStyleVar();
    ImGui::PopFont();
    if (ImGui::IsItemActive()) m_titleEditing = true;
    if (ImGui::IsItemDeactivated())
    {
        m_titleEditing = false;
        m_plugin.SetKitTitle(m_title);
        m_titleFor = m_title;
    }
    float tx = x + titleW + PX(8);
    const float tagsEnd = rightX - PX(16) - bpmW - histW - PX(8);
    auto tag = [&](const std::string& text, uint32_t color) {
        const float tw = TextWidth(m_fontLabel, text.c_str()) + PX(10);
        if (tx + tw > tagsEnd) return; // no room: the tempo box comes first
        dl->AddRect(ImVec2(tx, cy - PX(8)), ImVec2(tx + tw, cy + PX(8)), Col(color, 0.6f), PX(8));
        dl->AddText(m_fontLabel, m_fontLabel->FontSize, ImVec2(tx + PX(5), cy - m_fontLabel->FontSize * 0.5f), Col(color), text.c_str());
        tx += tw + PX(5);
    };
    if (!meta.editable && !meta.owner.empty()) tag("BY " + meta.owner, kEngraveColor);
    if (!meta.id.empty())
        tag("SAMPLE.CLOUD", kAccent);
    else if (!m_plugin.KitFile().empty())
        tag("FILE", kEngraveColor);
    if (m_plugin.Dirty()) tag("UNSAVED", kWarnColor);

    // tempo
    const float bpmX = rightX - PX(16) - bpmW;
    DrawBpmBox(bpmX, cy - PX(17), PX(34));

    // undo, redo
    {
        const float hb = PX(30), hy = cy - hb * 0.5f, hx = bpmX - histW;
        for (int i = 0; i < 2; ++i)
        {
            const bool redo = i == 1;
            const bool can = redo ? m_plugin.CanRedo() : m_plugin.CanUndo();
            const float bx = hx + float(i) * (hb + PX(4));
            if (Button(redo ? "redo" : "undo", "", bx, hy, hb, hb, false, can)) redo ? m_plugin.Redo() : m_plugin.Undo();
            ImGui::SetItemTooltip("%s", redo ? kRedoTip : kUndoTip);
            HistoryArrow(dl, ImVec2(bx + hb * 0.5f, hy + hb * 0.5f), PX(20), Col(can ? kTextColor : kDimColor), redo, PX(1.6f));
        }
    }

    // right side, from the right edge
    float rx = W - PX(14);
    const float bh = PX(32), by = cy - bh * 0.5f;
    rx -= PX(30);
    if (Button("settings", "", rx, by, PX(30), bh)) m_settingsOpen = true;
    ImGui::SetItemTooltip("Settings, AI assistants (MCP) and help");
    GearIcon(dl, ImVec2(rx + PX(15), by + bh * 0.5f), PX(8), Col(kTextColor), PX(1.5f));
    rx -= PX(6);
    DrawAccount(v, rx - PX(114), by, PX(114));
    rx -= PX(114) + PX(8);
    rx -= PX(64);
    if (Button("kits", "Kits", rx, by, PX(64), bh))
    {
        m_plugin.Cloud().LoadKits();
        ImGui::OpenPopup("kits");
    }
    // the menu's arrow
    dl->AddTriangleFilled(ImVec2(rx + PX(50), by + bh * 0.5f - PX(2)), ImVec2(rx + PX(57), by + bh * 0.5f - PX(2)),
                          ImVec2(rx + PX(53.5f), by + bh * 0.5f + PX(3)), Col(0xaab0b7));
    rx -= PX(6) + PX(56);
    if (Button("share", "Share", rx, by, PX(56), bh))
    {
        std::string msg;
        if (meta.id.empty())
            msg = !m_plugin.Cloud().SignedIn() ? "Sign in and save the kit on sample.cloud, as unlisted or public, to share it."
                                               : "Save the kit on sample.cloud first, as unlisted or public.";
        else if (meta.visibility == "private" && meta.editable)
            msg = "This kit is private: make it unlisted or public and save it to share it.";
        else
        {
            const std::string url = m_plugin.Cloud().KitUrl(meta.id);
            ImGui::SetClipboardText(url.c_str());
            msg = "Link copied: " + url;
        }
        m_message = msg;
        m_messageTime = ImGui::GetTime();
    }
    rx -= PX(6) + PX(94);
    if (Button("saveas", "Save as new", rx, by, PX(94), bh, false, !v.kitBusy)) Save(true);
    rx -= PX(6) + PX(62);
    if (Button("save", v.kitBusy ? "Saving" : "Save", rx, by, PX(62), bh, m_plugin.Dirty(), !v.kitBusy)) Save(false);
    DrawUploadQuestion();
    DrawReplaceQuestion();
    rx -= PX(6) + PX(86);
    {
        const std::string label = meta.visibility == "public" ? "Public" : meta.visibility == "unlisted" ? "Unlisted" : "Private";
        if (Button("vis", label.c_str(), rx, by, PX(86), bh, false, meta.editable)) ImGui::OpenPopup("visibility");
        ImGui::SetItemTooltip("Who can open the kit on sample.cloud: only you, anyone with the link, or everyone.");
        ImGui::SetNextWindowPos(ImVec2(rx, by + bh + PX(4)));
        if (ImGui::BeginPopup("visibility"))
        {
            const char* keys[] = {"private", "unlisted", "public"};
            const char* names[] = {"Private: only you", "Unlisted: anyone with the link", "Public: listed on sample.cloud"};
            for (int i = 0; i < 3; ++i)
                if (ImGui::Selectable(names[i], meta.visibility == keys[i])) m_plugin.SetKitVisibility(keys[i]);
            ImGui::EndPopup();
        }
    }
}

void EditorUi::DrawBpmBox(float x, float y, float h)
{
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGuiIO& io = ImGui::GetIO();
    const float valueW = PX(84);
    // the LCD with the tempo
    GradRect(dl, ImVec2(x, y), ImVec2(x + valueW, y + h), kLcdTop, kLcdBottom, PX(5));
    dl->AddRect(ImVec2(x, y), ImVec2(x + valueW, y + h), Col(0x000000, 0.8f), PX(5));
    const bool follow = m_plugin.FollowHost() && m_plugin.HostBpm() > 0;
    const double bpm = m_plugin.EffectiveBpm();
    const std::string text = Fmt("%.1f", bpm);
    dl->AddText(m_fontLcd, m_fontLcd->FontSize, ImVec2(x + PX(8), y + (h - m_fontLcd->FontSize) * 0.5f), Col(kLcdText), text.c_str());
    dl->AddText(m_fontLabel, m_fontLabel->FontSize, ImVec2(x + valueW - PX(28), y + (h - m_fontLabel->FontSize) * 0.5f),
                Col(kLcdText, 0.6f), "BPM");
    ImGui::SetCursorScreenPos(ImVec2(x, y));
    ImGui::InvisibleButton("##bpm", ImVec2(valueW, h));
    ImGuiStorage* st = ImGui::GetStateStorage();
    const ImGuiID sid = ImGui::GetItemID();
    if (ImGui::IsItemActivated()) st->SetFloat(sid, float(bpm));
    if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 2.0f))
    {
        const float dy = (io.MouseClickedPos[0].y - io.MousePos.y) / m_scale;
        const double nb = st->GetFloat(sid, float(bpm)) + dy * (io.KeyShift ? 0.02 : 0.25);
        m_plugin.SetFollowHost(false);
        m_plugin.SetKitBpm(io.KeyShift ? nb : std::round(nb));
    }
    if (ImGui::IsItemHovered() && io.MouseWheel != 0)
    {
        m_plugin.SetFollowHost(false);
        m_plugin.SetKitBpm(std::round(bpm) + (io.MouseWheel > 0 ? 1 : -1) * (io.KeyShift ? 0.1 : 1.0));
    }
    if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) ImGui::OpenPopup("bpm_edit");
    ImGui::SetItemTooltip("Tempo the loops follow. Drag or scroll to change it (Shift: finer), double-click to type it.");
    ImGui::SetNextWindowPos(ImVec2(x, y + h + PX(4)));
    if (ImGui::BeginPopup("bpm_edit"))
    {
        static double typed = 120;
        if (ImGui::IsWindowAppearing())
        {
            typed = bpm;
            ImGui::SetKeyboardFocusHere();
        }
        ImGui::SetNextItemWidth(PX(110));
        if (ImGui::InputDouble("BPM", &typed, 0, 0, "%.1f", ImGuiInputTextFlags_EnterReturnsTrue))
        {
            m_plugin.SetFollowHost(false);
            m_plugin.SetKitBpm(typed);
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    float bx = x + valueW + PX(5);
    {
        const std::string& key = m_plugin.Kit().key;
        if (Button("kitkey", key.empty() ? "Key" : key.c_str(), bx, y, PX(44), h, !key.empty())) ImGui::OpenPopup("kitkey_menu");
        ImGui::SetItemTooltip("The kit's key. Pads on Auto are tuned to it: click TUNE under a pad's knob.");
        ImGui::SetNextWindowPos(ImVec2(bx, y + h + PX(4)));
        if (ImGui::BeginPopup("kitkey_menu"))
        {
            if (ImGui::Selectable("No key", key.empty())) m_plugin.SetKitKey("");
            // each major key beside the minor one with the same notes
            const ImVec2 cell(PX(64), 0);
            for (int i = 0; i < 12; ++i)
                for (const bool minor : {false, true})
                {
                    const std::string name = KeyName({(i + (minor ? 9 : 0)) % 12, minor});
                    if (minor) ImGui::SameLine();
                    if (ImGui::Selectable(name.c_str(), key == name, 0, cell)) m_plugin.SetKitKey(name);
                }
            ImGui::Separator();
            if (ImGui::Selectable("Tune all pads to it", false, key.empty() ? ImGuiSelectableFlags_Disabled : 0))
            {
                const int n = m_plugin.TuneAllToKey();
                m_message = n ? std::to_string(n) + (n == 1 ? " pad is" : " pads are") + " tuned to " + key + ". Drums and sounds of unknown key stay as they are."
                              : std::string("No pad has a sound of known key.");
                m_messageTime = ImGui::GetTime();
            }
            ImGui::EndPopup();
        }
        bx += PX(49);
    }
    const bool hostKnown = m_plugin.HostBpm() > 0;
    if (Button("host", "Host", bx, y, PX(42), h, m_plugin.FollowHost())) m_plugin.SetFollowHost(!m_plugin.FollowHost());
    ImGui::SetItemTooltip("%s", hostKnown ? (follow ? "Following the host's tempo. Click to use the kit's own tempo."
                                                    : "Click to follow the host's tempo.")
                                          : "Follow the host's tempo (the host sends none now: the kit's tempo is used).");
    bx += PX(47);
    if (Button("tap", "Tap", bx, y, PX(36), h)) Tap();
    ImGui::SetItemTooltip("Tap the tempo.");
}

void EditorUi::DrawAccount(const CloudSession::View& v, float x, float y, float w)
{
    const float h = PX(32);
    switch (v.account)
    {
    case CloudSession::Account::Checking:
        Button("acct", "Checking...", x, y, w, h, false, false);
        break;
    case CloudSession::Account::SignedOut:
        if (Button("acct", "Sign in", x, y, w, h, true)) m_plugin.Cloud().SignIn();
        ImGui::SetItemTooltip("Sign in to sample.cloud: full-quality sounds and your kits. Shared with SampleCloud Player.");
        break;
    case CloudSession::Account::SigningIn:
        if (Button("acct", "Cancel sign-in", x, y, w, h)) m_plugin.Cloud().CancelSignIn();
        break;
    case CloudSession::Account::SignedIn:
    {
        // SCBEATS_EDITOR_ANONYMOUS: no account name on screen (screenshots for documentation)
        static const bool anonymous = std::getenv("SCBEATS_EDITOR_ANONYMOUS") != nullptr;
        std::string name = v.userName.empty() || anonymous ? std::string("Signed in") : v.userName;
        if (TextWidth(m_fontRegular, name.c_str()) > w - PX(12))
        {
            // a long name ends in "...", between characters of its UTF-8
            while (!name.empty() && TextWidth(m_fontRegular, (name + "...").c_str()) > w - PX(12))
            {
                while (!name.empty() && (static_cast<unsigned char>(name.back()) & 0xC0) == 0x80) name.pop_back();
                if (!name.empty()) name.pop_back();
            }
            name += "...";
        }
        if (Button("acct", name.c_str(), x, y, w, h)) ImGui::OpenPopup("account");
        ImGui::SetNextWindowPos(ImVec2(x, y + h + PX(4)));
        if (ImGui::BeginPopup("account"))
        {
            ImGui::TextDisabled("Signed in to sample.cloud");
            if (ImGui::Selectable("Open sample.cloud/pads")) platform::OpenUrl("https://sample.cloud/pads");
            if (ImGui::Selectable("Sign out")) m_plugin.Cloud().SignOut();
            ImGui::EndPopup();
        }
        break;
    }
    }
}

void EditorUi::DrawKitsMenu(const CloudSession::View& v)
{
    const float W = ImGui::GetIO().DisplaySize.x;
    ImGui::SetNextWindowPos(ImVec2(W - PX(14) - PX(380), PX(52)), ImGuiCond_Appearing); // under Kits, to the right edge
    ImGui::SetNextWindowSize(ImVec2(PX(380), 0));
    if (!ImGui::BeginPopup("kits")) return;
    const KitMeta& meta = m_plugin.Meta();
    if (ImGui::Selectable("New kit")) m_plugin.NewKit();
    if (ImGui::Selectable("Open kit file...")) m_pick = Pick::KitFile;
    ImGui::Separator();

    auto list = [&](const char* title, const std::vector<CloudSession::KitEntry>& kits, const char* empty, bool mine) {
        ImGui::PushFont(m_fontLabel);
        ImGui::TextColored(Col4(kEngraveColor), "%s", title);
        ImGui::PopFont();
        if (kits.empty())
        {
            ImGui::TextDisabled("%s", v.kitsLoading ? "Loading..." : empty);
            return;
        }
        for (size_t i = 0; i < kits.size(); ++i)
        {
            const auto& k = kits[i];
            ImGui::PushID(int(i));
            ImGui::PushID(title);
            const bool current = (!k.id.empty() && k.id == meta.id) || (!k.path.empty() && k.path == m_plugin.KitFile());
            const float rowY = ImGui::GetCursorScreenPos().y;
            if (mine) ImGui::SetNextItemAllowOverlap();
            if (ImGui::Selectable(k.title.empty() ? "Untitled kit" : k.title.c_str(), current))
            {
                if (!k.id.empty())
                    m_plugin.OpenKit(k.id);
                else
                    m_plugin.OpenKitFile(k.path);
            }
            const bool rowHovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenOverlappedByItem);
            if (mine && ImGui::BeginPopupContextItem("##kitctx"))
            {
                if (ImGui::Selectable("Open")) k.id.empty() ? m_plugin.OpenKitFile(k.path) : m_plugin.OpenKit(k.id);
                if (ImGui::Selectable("Delete...")) m_deleteAsk = k, m_deleteOpen = true;
                ImGui::EndPopup();
            }
            if (!k.info.empty())
            {
                ImGui::SameLine(PX(220));
                ImGui::TextDisabled("%s", k.info.c_str());
            }
            if (mine)
            {
                // a delete button on the row under the mouse
                const float bw = PX(22), bx = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x - bw;
                ImGui::SetCursorScreenPos(ImVec2(bx, rowY));
                const bool click = ImGui::InvisibleButton("##del", ImVec2(bw, ImGui::GetTextLineHeight()));
                const bool hov = ImGui::IsItemHovered();
                if (rowHovered || hov)
                {
                    ImDrawList* pdl = ImGui::GetWindowDrawList();
                    const ImVec2 c = (ImGui::GetItemRectMin() + ImGui::GetItemRectMax()) * 0.5f;
                    pdl->AddRectFilled(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), Col(hov ? 0x5a2a2a : 0x2a2d31), PX(3));
                    const float r = PX(3.5f);
                    pdl->AddLine(ImVec2(c.x - r, c.y - r), ImVec2(c.x + r, c.y + r), Col(hov ? kRedColor : 0xaab0b7), PX(1.5f));
                    pdl->AddLine(ImVec2(c.x - r, c.y + r), ImVec2(c.x + r, c.y - r), Col(hov ? kRedColor : 0xaab0b7), PX(1.5f));
                    ImGui::SetItemTooltip("Delete this kit");
                    if (click) m_deleteAsk = k, m_deleteOpen = true;
                }
            }
            ImGui::PopID();
            ImGui::PopID();
        }
    };

    ImGui::BeginChild("##kitlist", ImVec2(0, PX(360)), ImGuiChildFlags_None);
    if (v.account != CloudSession::Account::SignedIn)
    {
        ImGui::PushFont(m_fontLabel);
        ImGui::TextColored(Col4(kEngraveColor), "MY KITS ON SAMPLE.CLOUD");
        ImGui::PopFont();
        ImGui::TextDisabled("Sign in to see your kits.");
    }
    else
        list("MY KITS ON SAMPLE.CLOUD", v.myKits, "No kits yet.", true);
    ImGui::Spacing();
    list("ON THIS COMPUTER", v.localKits, "No kit files yet.", true);
    if (ImGui::Button("Save as a file")) m_plugin.SaveKitFile();
    ImGui::SetItemTooltip("Save this kit as a file on this computer (sounds from your computer stay on their pads).");
    ImGui::SameLine();
    if (ImGui::Button("Show folder")) platform::OpenFolder(CloudSession::LocalKitsFolder());
    ImGui::Spacing();
    list("PUBLIC KITS", v.publicKits, "None found.", false);
    if (!v.kitsError.empty()) ImGui::TextColored(Col4(kRedColor), "%s", v.kitsError.c_str());
    ImGui::EndChild();

    const bool canDelete = (!meta.id.empty() && meta.editable) || !m_plugin.KitFile().empty();
    if (canDelete)
    {
        ImGui::Separator();
        if (ImGui::Selectable("Delete this kit...", false, ImGuiSelectableFlags_NoAutoClosePopups))
        {
            m_deleteAsk = {};
            m_deleteAsk.id = meta.editable ? meta.id : std::string();
            m_deleteAsk.path = m_plugin.KitFile();
            m_deleteAsk.title = meta.title;
            m_deleteOpen = true;
        }
    }
    if (m_deleteOpen)
    {
        ImGui::OpenPopup("delete_kit");
        m_deleteOpen = false;
    }
    if (ImGui::BeginPopupModal("delete_kit", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar))
    {
        ImGui::Text("Delete \"%s\"%s?", m_deleteAsk.title.empty() ? "Untitled kit" : m_deleteAsk.title.c_str(),
                    !m_deleteAsk.id.empty() ? " from sample.cloud" : " (the file on this computer)");
        ImGui::TextDisabled("This cannot be undone.");
        if (DialogButton("Delete", m_scale))
        {
            m_plugin.DeleteKit(m_deleteAsk.id, m_deleteAsk.path);
            m_deleteAsk = {};
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (DialogButton("Cancel", m_scale))
        {
            m_deleteAsk = {};
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    ImGui::EndPopup();
}

// =====================================================================================
// the deck: banks, view, master, pads
// =====================================================================================

void EditorUi::DrawDeck(float x, float y, float w, float h)
{
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float headH = PX(62);
    Chassis(x, y, w, m_view == View::Pads ? h : headH);
    const float pad = PX(12);
    float cx = x + pad;
    const float by = y + PX(24), bh = PX(30);

    // banks
    Engrave(cx, y + PX(8), "BANK");
    for (int b = 0; b < kBanks; ++b)
    {
        char id[8];
        std::snprintf(id, sizeof id, "bank%d", b);
        if (Button(id, kBankNames[b], cx, by, PX(32), bh, m_plugin.Bank() == b)) m_plugin.SetBank(b);
        // dragging a sound over a bank opens it, so the sound can go to a pad there
        if (const ImGuiPayload* drag = ImGui::GetDragDropPayload();
            drag && (drag->IsDataType("SCB_PAD") || drag->IsDataType("SCB_ASSET") || drag->IsDataType("SCB_GEN")) && m_plugin.Bank() != b &&
            ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem))
            m_plugin.SetBank(b);
        // a dot when a bank has sounds
        bool any = false;
        for (int i = 0; i < kPadsPerBank; ++i) any |= m_plugin.Kit().At(b, i).HasSound();
        if (any) dl->AddCircleFilled(ImVec2(cx + PX(26), by + PX(6)), PX(2), Col(kAccent, 0.8f));
        cx += PX(36);
    }
    cx += PX(8);

    // view
    Engrave(cx, y + PX(8), "VIEW");
    const char* views[] = {"Pads", "FX"};
    const int vsel = Segmented("view", views, 2, m_view == View::Pads ? 0 : 1, cx, by, PX(104), bh);
    if (vsel == 0) m_view = View::Pads;
    if (vsel == 1) m_view = View::Fx;
    cx += PX(116);

    // stop
    if (Button("stop", "Stop", cx, by, PX(56), bh))
    {
        m_plugin.StopAll();
        m_plugin.StopAudition();
    }
    ImGui::SetItemTooltip(m_plugin.Setup() ? "Stops every sound. Right-click to give it a button of your controller." : "Stops every sound.");
    if (m_plugin.Setup())
    {
        if (ImGui::BeginPopupContextItem("##stopmenu"))
        {
            DrawStopControl();
            ImGui::EndPopup();
        }
        if (m_plugin.LearningStop() && ImGui::GetTime() - m_stopDrawn > 0.3) m_plugin.LearnStop(false); // its window was closed
    }

    // master volume and meter at the right end
    const float knobD = PX(34);
    const float kx = x + w - pad - PX(58) - PX(14);
    const double vol = m_plugin.ParamValue(kParamVolume);
    ParamKnob(kParamVolume, "MASTER", kx, y + PX(4), PX(58), knobD, vol <= 0 ? std::string("-inf") : Fmt("%.1f dB", 20.0 * std::log10(vol)));
    const float mx = x + w - pad - PX(8), my = y + PX(10), mh = headH - PX(20);
    const float now = float(ImGui::GetTime());
    const float dt = std::clamp(now - float(m_lastFrame), 0.0f, 0.2f);
    m_lastFrame = now;
    const float peaks[2] = {m_plugin.GetEngine().PeakL(), m_plugin.GetEngine().PeakR()};
    for (int c = 0; c < 2; ++c)
    {
        m_meter[c] = std::max(peaks[c], m_meter[c] * std::exp(-dt * 6.0f));
        const float db = 20.0f * std::log10(std::max(m_meter[c], 1e-5f));
        const float t = std::clamp((db + 48.0f) / 48.0f, 0.0f, 1.0f);
        const float bx = mx + float(c) * PX(4);
        dl->AddRectFilled(ImVec2(bx, my), ImVec2(bx + PX(3), my + mh), Col(kWellColor));
        dl->AddRectFilled(ImVec2(bx, my + mh * (1 - t)), ImVec2(bx + PX(3), my + mh), Col(db > -0.5f ? kRedColor : kAccent));
    }

    if (m_view == View::Pads)
    {
        // the pads, and under them what their DELAY and REVERB sends go to
        const float stripH = m_fontLabel->FontSize + PX(6) + KnobCellHeight(PX(28));
        const float liveH = m_fontLabel->FontSize + PX(3) + PX(28) + PX(12);
        DrawLiveRow(x + pad, y + headH, w - pad * 2);
        DrawPads(x + pad, y + headH + liveH, w - pad * 2, h - headH - liveH - pad - stripH - PX(10));
        DrawSendStrip(x + pad, y + h - pad - stripH, w - pad * 2, stripH);
    }
}

/// How many bars a pad plays, in 4/4 and at any tempo; 0 when its sound's tempo is not known.
double EditorUi::PadBars(int pad)
{
    const Pad& p = m_plugin.Kit().pads[size_t(pad)];
    const SoundInfo* s = p.HasSound() ? m_plugin.Info(p.assetId) : nullptr;
    if (!s || s->bpm <= 0) return 0;
    const AudioPtr sound = m_plugin.Sound(p.assetId);
    if (!sound) return 0;
    const double bars = std::fabs(double(p.end) - double(p.start)) * sound->Seconds() * FeltBpm(PadAsPlayed(m_plugin.Kit(), pad, s), s->bpm) / 240;
    return bars > 0.9 && std::fabs(bars - std::round(bars)) < 0.05 ? std::round(bars) : bars; // files are seldom exact
}

/// Where a pad plays: a segment for each bar of what it plays (for 2, 4... bars when there are more
/// than `most`), one line when its tempo is not known or it is shorter than a bar.
void EditorUi::DrawProgress(int pad, float playhead, float x, float y, float w, float h, int most, uint32_t color)
{
    const Pad& p = m_plugin.Kit().pads[size_t(pad)];
    const double from = std::min(p.start, p.end), part = std::fabs(double(p.end) - double(p.start));
    const double bars = std::max(1.0, PadBars(pad));
    double each = 1;
    while (bars / each > most) each *= 2;
    const double segments = bars / each;
    const double at = part > 0 ? std::clamp((double(playhead) - from) / part, 0.0, 1.0) * segments : 0;
    const int n = int(std::ceil(segments - 1e-6));
    const float gap = PX(2), unit = (w - gap * float(n - 1)) / float(segments);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    for (int i = 0; i < n; ++i)
    {
        const double length = std::min(1.0, segments - i);
        const float sx = x + float(i) * (unit + gap), sw = unit * float(length), done = float(std::clamp((at - i) / length, 0.0, 1.0));
        dl->AddRectFilled(ImVec2(sx, y), ImVec2(sx + sw, y + h), Col(0x101214, 0.75f), h * 0.5f);
        dl->AddRectFilled(ImVec2(sx, y), ImVec2(sx + sw, y + h), Col(0xffffff, 0.22f), h * 0.5f);
        if (done > 0) dl->AddRectFilled(ImVec2(sx, y), ImVec2(sx + sw * done, y + h), Col(Mix(color, 0xffffff, 0.6f)), h * 0.5f);
    }
}

void EditorUi::DrawPads(float x, float y, float w, float h)
{
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) m_padDragFrom = -1;
    m_padRects.fill(0);
    auto draw = [&](int bank, float gx, float gy, float size, float gap) {
        for (int i = 0; i < kPadsPerBank; ++i)
        {
            const int col = i % 4, row = 3 - i / 4; // pad 1 bottom left
            const int pad = bank * kPadsPerBank + i;
            const float px = gx + float(col) * (size + gap), py = gy + float(row) * (size + gap);
            m_padRects[size_t(pad) * 3] = px;
            m_padRects[size_t(pad) * 3 + 1] = py;
            m_padRects[size_t(pad) * 3 + 2] = size;
            DrawPad(pad, px, py, size);
        }
    };
    if (!m_allBanks)
    {
        const float gap = PX(10);
        const float size = std::floor(std::min((w - gap * 3) / 4, (h - gap * 3) / 4));
        draw(m_plugin.Bank(), x + std::floor((w - (size * 4 + gap * 3)) * 0.5f), y + std::floor((h - (size * 4 + gap * 3)) * 0.5f), size, gap);
    }
    else
    {
        // the banks as on a Launchpad in drum mode, in the order of their notes: A bottom left, B
        // above it, C and D to the right
        const float gap = PX(4), between = PX(12);
        const float size = std::floor((std::min(w, h) - gap * 6 - between) / 8);
        const float quad = size * 4 + gap * 3, all = quad * 2 + between;
        const float gx = x + std::floor((w - all) * 0.5f), gy = y + std::floor((h - all) * 0.5f);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const int open = m_plugin.Bank(); // the one the computer's keys play
        for (int b = 0; b < kBanks; ++b)
        {
            const float qx = gx + float(b / 2) * (quad + between), qy = gy + float(1 - b % 2) * (quad + between);
            if (b == open)
                dl->AddRect(ImVec2(qx - PX(4), qy - PX(4)), ImVec2(qx + quad + PX(4), qy + quad + PX(4)), Col(kAccent, 0.45f), PX(8), 0, PX(1.5f));
            draw(b, qx, qy, size, gap);
        }
    }
    m_padRectsValid = true;
}

namespace
{
const char* LiveStepName(LiveStep s)
{
    static const char* const names[int(LiveStep::Count)] = {"Auto", "At once", "1/8 note", "1/4 note", "1/2 note", "1 bar", "2 bars", "4 bars", "8 bars"};
    return names[int(s)];
}
} // namespace

LiveStep EditorUi::LiveStepButton(const char* id, LiveStep current, bool forPad, float x, float y, float w, float h)
{
    LiveStep picked = LiveStep::Count;
    std::string label = LiveStepName(current);
    if (current == LiveStep::Auto)
    {
        const LiveStep now = m_plugin.LiveStepOfPad(m_plugin.SelectedPad());
        label += now == LiveStep::Off ? ": at once" : std::string(": ") + LiveStepName(now);
    }
    if (Button(id, label.c_str(), x, y, w, h, current != LiveStep::Auto)) ImGui::OpenPopup(id);
    ImGui::SetNextWindowPos(ImVec2(x, y + h + PX(4)));
    if (ImGui::BeginPopup(id))
    {
        for (int s = forPad ? 0 : int(LiveStep::Eighth); s < int(LiveStep::Count); ++s)
            if (ImGui::Selectable(s == 0 ? "Auto: loops as the kit, other sounds at once" : LiveStepName(LiveStep(s)), int(current) == s)) picked = LiveStep(s);
        ImGui::EndPopup();
    }
    return picked;
}

void EditorUi::DrawLiveRow(float x, float y, float w)
{
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float h = PX(28), by = y + m_fontLabel->FontSize + PX(3);
    const bool live = m_plugin.Kit().live;

    Engrave(x, y, "LOOP SYNC");
    if (Button("live", "     Live", x, by, PX(74), h, live)) m_plugin.SetLive(!live);
    ImGui::SetItemTooltip("Live: press a loop and it starts on the next bar of the song, and repeats until you press it again.\n"
                          "When the song is not running, the first loop starts at once and the others follow its bars.");
    // its light goes with the beat, brighter on the bar
    const float inBar = live ? m_plugin.GetEngine().LiveInBar() : -1;
    const ImVec2 led(x + PX(16), by + h * 0.5f);
    const float beat = inBar < 0 ? 0 : std::max(0.0f, 1 - (inBar - std::floor(inBar)) * 2) * (inBar < 1 ? 1.0f : 0.55f);
    if (beat > 0) dl->AddCircleFilled(led, PX(7), Col(kAccent, 0.3f * beat));
    dl->AddCircleFilled(led, PX(4), live ? Col(Mix(0x35566e, 0xd6edff, beat)) : Col(0x1b1d20));

    if (live)
    {
        Engrave(x + PX(80), y, "START EVERY");
        const LiveStep s = LiveStepButton("livestep", m_plugin.Kit().liveStart, false, x + PX(80), by, PX(84), h);
        if (s != LiveStep::Count) m_plugin.SetLiveStart(s);
        ImGui::SetItemTooltip("Loops start and stop on every: the kit's step. A pad can have its own (on the right).");

        // the time all loops share: the bar, the beat, and a cell for each beat of the bar
        const Engine& engine = m_plugin.GetEngine();
        const float cx = x + PX(172), cw = std::min(PX(150), w - PX(112) - PX(8) - PX(172));
        if (cw >= PX(60))
        {
            const int beats = std::clamp(int(std::lround(engine.LiveBarBeats())), 1, 12), now = inBar < 0 ? -1 : std::min(beats - 1, int(inBar));
            Engrave(cx, y, cw >= PX(84) ? "BAR . BEAT" : "BAR");
            GradRect(dl, ImVec2(cx, by), ImVec2(cx + cw, by + h), kLcdTop, kLcdBottom, PX(5));
            dl->AddRect(ImVec2(cx, by), ImVec2(cx + cw, by + h), Col(0x000000, 0.8f), PX(5));
            const std::string at = now < 0 ? std::string("-.-") : std::to_string(engine.LiveBar()) + "." + std::to_string(now + 1);
            dl->AddText(m_fontRegular, m_fontRegular->FontSize, ImVec2(cx + PX(7), by + (h - m_fontRegular->FontSize) * 0.5f), Col(kLcdText, now < 0 ? 0.5f : 1.0f), at.c_str());
            const float from = cx + PX(44), gap = PX(2), cell = (cx + cw - PX(7) - from - gap * float(beats - 1)) / float(beats);
            for (int i = 0; i < beats && cell > 1; ++i)
            {
                const float bx = from + float(i) * (cell + gap);
                const ImVec2 lo(bx, by + PX(9)), hi(bx + cell, by + h - PX(9));
                dl->AddRectFilled(lo, hi, Col(kLcdText, 0.15f), PX(2));
                const float part = i < now ? 1.0f : i == now ? inBar - float(now) : 0.0f;
                if (part > 0) dl->AddRectFilled(lo, ImVec2(bx + cell * std::min(1.0f, part), hi.y), Col(i == 0 ? 0xffffff : kLcdText, i == now ? 1.0f : 0.6f), PX(2));
            }
            ImGui::SetCursorScreenPos(ImVec2(cx, by));
            ImGui::InvisibleButton("##livetime", ImVec2(cw, h));
            ImGui::SetItemTooltip("The bar and the beat all loops share: the song's while it runs, else counted from the first loop.");
        }
    }

    const char* views[] = {"4 x 4", "8 x 8"};
    const float vw = PX(112);
    Engrave(x + w - vw, y, "PADS");
    const int v = Segmented("grid", views, 2, m_allBanks ? 1 : 0, x + w - vw, by, vw, h);
    if (v >= 0 && m_allBanks != (v == 1))
    {
        m_allBanks = v == 1;
        SaveSetting("pads_8x8", m_allBanks);
    }
}

void EditorUi::DrawPadLive(int pad, float x, float y, float size, uint32_t color)
{
    const Engine& engine = m_plugin.GetEngine();
    const LiveState s = engine.Live(pad);
    if (s == LiveState::None) return;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 a(x, y), b(x + size, y + size);
    const float r = PX(size < PX(72) ? 5.0f : 8.0f);
    // waiting pads blink twice a beat, together
    const float inBar = engine.LiveInBar();
    const bool lit = s == LiveState::Playing || inBar < 0 || std::fmod(inBar * 2, 1.0f) < 0.5f;
    dl->AddRectFilled(a, b, Col(color, s == LiveState::Waiting ? (lit ? 0.22f : 0.0f) : lit ? 0.34f : 0.12f), r);
    if (lit) dl->AddRect(a + ImVec2(PX(2), PX(2)), b - ImVec2(PX(2), PX(2)), Col(Mix(color, 0xffffff, 0.3f), 0.9f), r, 0, PX(2));
    if (s == LiveState::Playing) return;
    // the beats left
    const std::string left = std::to_string(std::max(1, int(std::ceil(engine.LiveLeft(pad) - 0.01f))));
    const float tw = TextWidth(m_fontRegular, left.c_str());
    const ImVec2 at(b.x - tw - PX(7), y + PX(5));
    dl->AddRectFilled(at - ImVec2(PX(4), PX(1)), at + ImVec2(tw + PX(4), m_fontRegular->FontSize + PX(1)), Col(0x101214, 0.85f), PX(4));
    dl->AddText(m_fontRegular, m_fontRegular->FontSize, at, Col(0xffffff), left.c_str());
}

void EditorUi::DrawPad(int pad, float x, float y, float size)
{
    const int index = pad % kPadsPerBank;
    const bool small = size < PX(72); // 8x8: only the number and the name
    ImDrawList* dl = ImGui::GetWindowDrawList();
    Engine& engine = m_plugin.GetEngine();
    const Pad& p = m_plugin.Kit().pads[size_t(pad)];
    const double now = ImGui::GetTime();
    const uint32_t hits = engine.Hits(pad);
    if (hits != m_seenHits[size_t(pad)])
    {
        m_seenHits[size_t(pad)] = hits;
        m_flash[size_t(pad)] = now;
    }
    const float flash = std::clamp(1.0f - float(now - m_flash[size_t(pad)]) / 0.3f, 0.0f, 1.0f);
    const float playhead = engine.Playhead(pad);
    const bool selected = pad == m_plugin.SelectedPad();
    const bool local = p.IsLocalFile();
    // the colour of what it plays (kick red, hats blue, ...), as on the site; 0: none known
    const uint32_t typeColor = m_plugin.PadColor(pad);

    // the rubber pad
    ImGui::SetCursorScreenPos(ImVec2(x, y));
    ImGui::PushID(pad);
    ImGui::InvisibleButton("##pad", ImVec2(size, size));
    const bool hovered = ImGui::IsItemHovered();
    const ImGuiIO& io = ImGui::GetIO();
    if (ImGui::IsItemActivated())
    {
        SelectPad(pad);
        if (io.KeyAlt || io.KeyCtrl || io.KeySuper)
        {
            // as on the site: Alt moves the sound to another pad, Ctrl (Cmd) copies it; it does not play
            m_padDragFrom = pad;
            if (!p.HasSound())
            {
                m_message = "This pad is empty: there is no sound to move or copy.";
                m_messageTime = ImGui::GetTime();
            }
        }
        else
        {
            m_mouseHeldPad = pad;
            // velocity from where it is hit: louder towards the top, as on a velocity-sensitive pad
            const float rel = std::clamp((io.MousePos.y - y) / size, 0.0f, 1.0f);
            m_plugin.PadDown(pad, std::clamp(int(std::lround(127.0f - rel * 50.0f)), 1, 127));
        }
    }
    if (ImGui::IsItemDeactivated() && m_mouseHeldPad == pad)
    {
        m_plugin.PadUp(pad);
        m_mouseHeldPad = -1;
    }
    if (m_padDragFrom == pad && p.HasSound() && ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceNoDisableHover))
    {
        ImGui::SetDragDropPayload("SCB_PAD", &pad, sizeof(int));
        const bool copy = io.KeyCtrl || io.KeySuper;
        ImGui::Text("%s %s  %s", copy ? "Copy" : "Move", PadName(pad).c_str(), SoundTitle(p).c_str());
        ImGui::TextDisabled(copy ? "Drop on a pad to copy it there (Alt: move)" : "Drop on a pad: the two trade sounds (Ctrl: copy)");
        ImGui::EndDragDropSource();
    }
    if (ImGui::BeginDragDropTarget())
    {
        if (const ImGuiPayload* pl = ImGui::AcceptDragDropPayload("SCB_PAD"))
        {
            m_plugin.MovePad(*static_cast<const int*>(pl->Data), pad, io.KeyCtrl || io.KeySuper);
            SelectPad(pad);
        }
        if (const ImGuiPayload* pl = ImGui::AcceptDragDropPayload("SCB_GEN"))
        {
            m_plugin.Cloud().UseGeneration(std::string(static_cast<const char*>(pl->Data), size_t(pl->DataSize)), pad);
            SelectPad(pad);
        }
        if (const ImGuiPayload* pl = ImGui::AcceptDragDropPayload("SCB_ASSET"))
        {
            const std::string id(static_cast<const char*>(pl->Data), size_t(pl->DataSize));
            if (m_v)
                for (const auto& a : m_v->results)
                    if (a.id == id)
                    {
                        AssignAsset(pad, a);
                        SelectPad(pad);
                        break;
                    }
        }
        ImGui::EndDragDropTarget();
    }
    if (ImGui::BeginPopupContextItem("##padmenu"))
    {
        ImGui::TextDisabled("Pad %s", PadName(pad).c_str());
#ifdef SCBEATS_ORANGATOR
        const SoundInfo* source = m_plugin.Info(p.assetId);
        if (ImGui::Selectable(source && !source->orangatorPatch.empty() ? "Edit in Orangator..." : "Orangator..."))
            m_orangatorPad = pad;
#endif
        if (ImGui::Selectable("Load files from this computer..."))
        {
            m_pick = Pick::AudioFiles;
            m_pickPad = pad;
        }
        if (p.HasSound() && !local && ImGui::Selectable("Open on sample.cloud")) platform::OpenUrl(CloudSession::SoundPageUrl(p.assetId).c_str());
        if (p.HasSound() && ImGui::Selectable("Clear pad")) m_plugin.ClearPad(pad);
        if (ImGui::BeginMenu("Make it a Stop pad"))
        {
            auto Stop = [&](const char* label, StopPad stop, int group) {
                const bool is = !p.HasSound() && p.stop == stop && (stop != StopPad::Group || p.choke == group);
                if (!ImGui::MenuItem(label, nullptr, is)) return;
                m_plugin.EditPad(pad, [=](Pad& q) {
                    SetSound(q, {});
                    q.stop = stop;
                    if (stop == StopPad::Group) q.choke = group;
                }, true);
                m_plugin.GetEngine().Hush(pad);
            };
            if (p.HasSound()) ImGui::TextDisabled("Its sound is taken off.");
            Stop("Stops everything", StopPad::All, 0);
            for (int g = 1; g <= 8; ++g) Stop(("Stops choke group " + std::to_string(g)).c_str(), StopPad::Group, g);
            if (p.stop != StopPad::None) Stop("No Stop pad", StopPad::None, 0);
            ImGui::EndMenu();
        }
        ImGui::EndPopup();
    }
    ImGui::PopID();

    const ImVec2 a(x, y), b(x + size, y + size);
    const float r = PX(small ? 5.0f : 8.0f);
    // shadow, body, highlight
    dl->AddRectFilled(a + ImVec2(0, PX(2)), b + ImVec2(0, PX(3)), Col(0x000000, 0.45f), r);
    if (typeColor)
        GradRect(dl, a, b, Mix(kPadLoadedTop, typeColor, 0.24f), Mix(kPadLoadedBottom, typeColor, 0.10f), r);
    else if (p.HasSound())
        GradRect(dl, a, b, local ? Mix(kPadLoadedTop, 0x4a3e5c, 0.6f) : kPadLoadedTop, local ? Mix(kPadLoadedBottom, 0x352d42, 0.6f) : kPadLoadedBottom, r);
    else
        GradRect(dl, a, b, kPadTop, kPadBottom, r);
    if (hovered) dl->AddRectFilled(a, b, Col(0xffffff, 0.035f), r);
    if (flash > 0)
    {
        // the hit: light from the middle, in the pad's colour (light blue without one)
        const ImVec2 c = (a + b) * 0.5f;
        dl->AddRectFilled(a, b, Col(typeColor ? typeColor : kAccent, (typeColor ? 0.3f : 0.18f) * flash), r);
        const uint32_t glow = typeColor ? Mix(typeColor, 0xffffff, 0.25f) : 0xbfe3ff;
        for (int k = 4; k >= 1; --k) dl->AddCircleFilled(c, size * 0.14f * float(k), Col(glow, 0.09f * flash), 32);
    }
    DrawPadLive(pad, x, y, size, typeColor ? typeColor : local ? kLocalColor : kAccent);
    dl->AddRect(a, b, selected ? Col(kAccent, 0.95f) : Col(0x000000, 0.75f), r, 0, selected ? PX(2) : 1.0f);
    dl->AddLine(ImVec2(x + r, y + 1.5f), ImVec2(x + size - r, y + 1.5f), Col(0xffffff, 0.08f));

    // LED, number, key
    const bool playing = playhead >= 0;
    const uint32_t ledColor = typeColor ? typeColor : local ? kLocalColor : kAccent;
    if (small)
    {
        dl->AddText(m_fontLabel, m_fontLabel->FontSize, ImVec2(x + PX(4), y + PX(3)), Col(Mix(kEngraveColor, 0xffffff, p.HasSound() ? 0.35f : 0.0f)), PadName(pad).c_str());
        if (p.HasSound())
        {
            // its name on two lines, parted between words
            const std::string title = SoundTitle(p);
            const float w = size - PX(7), lh = m_fontLabel->FontSize + PX(1), ty = y + PX(6) + lh;
            const bool two = ty + lh * 2 <= y + size - PX(3); // the smallest window has room for one
            size_t cut = title.size();
            if (two && TextWidth(m_fontLabel, title.c_str()) > w)
            {
                cut = 0;
                for (size_t k = title.find_first_of(" _-"); k != std::string::npos && TextWidth(m_fontLabel, title.substr(0, k).c_str()) <= w; k = title.find_first_of(" _-", k + 1)) cut = k;
                if (!cut) // one long word
                    for (cut = title.size(); cut > 1 && ((static_cast<unsigned char>(title[cut - 1]) & 0x80) || TextWidth(m_fontLabel, title.substr(0, cut).c_str()) > w); --cut) {}
            }
            TextClipped(m_fontLabel, x + PX(4), ty, w, kTextColor, title.substr(0, cut));
            const size_t rest = title.find_first_not_of(" _-", cut);
            if (cut < title.size() && rest != std::string::npos) TextClipped(m_fontLabel, x + PX(4), ty + lh, w, kTextColor, title.substr(rest));
        }
        else if (p.stop != StopPad::None)
            TextClipped(m_fontLabel, x + PX(4), y + PX(7) + m_fontLabel->FontSize, size - PX(7), kTextColor, p.stop == StopPad::Group && p.choke ? "STOP " + std::to_string(p.choke) : "STOP");
        if (playing && p.HasSound())
        {
            const float bw = size - PX(8);
            DrawProgress(pad, playhead, x + PX(4), y + size - PX(5), bw, PX(3), 8, ledColor);
        }
        return;
    }
    // on a pad lit by Live the small print needs more light
    const LiveState liveState = engine.Live(pad);
    const uint32_t dim = liveState == LiveState::None ? kDimColor : Mix(kTextColor, ledColor, 0.25f);
    const ImVec2 led(x + size - PX(11), y + PX(11));
    if (liveState == LiveState::Waiting || liveState == LiveState::Stopping) {} // the beats left are there
    else if (playing || flash > 0)
    {
        dl->AddCircleFilled(led, PX(6), Col(ledColor, 0.25f));
        dl->AddCircleFilled(led, PX(3), Col(ledColor));
    }
    else
        dl->AddCircleFilled(led, PX(3), p.HasSound() ? Col(ledColor, 0.35f) : Col(0x1b1d20));
    Engrave(x + PX(9), y + PX(6), PadName(pad).c_str());
    const char key[2] = {kPadKeyNames[index], 0};
    dl->AddText(m_fontLabel, m_fontLabel->FontSize, ImVec2(x + PX(9), y + size - PX(8) - m_fontLabel->FontSize), Col(dim), key);
    const std::string note = NoteName(p.note);
    const float nw = TextWidth(m_fontLabel, note.c_str());
    dl->AddText(m_fontLabel, m_fontLabel->FontSize, ImVec2(x + size - PX(9) - nw, y + size - PX(8) - m_fontLabel->FontSize), Col(dim),
                note.c_str());

    // the sound
    if (p.HasSound())
    {
        const std::string title = SoundTitle(p);
        const float ty = y + size * 0.5f - m_fontSmall->FontSize;
        TextClipped(m_fontSmall, x + PX(9), ty, size - PX(18), local ? 0xe2d4ff : kTextColor, title);
        std::string sub;
        if (m_v)
            if (const auto it = m_v->sounds.find(p.assetId); it != m_v->sounds.end() && it->second.state != CloudSession::SoundState::Ready)
                sub = it->second.state == CloudSession::SoundState::Loading ? "loading..." : (it->second.needsSignIn ? "sign in" : "failed");
        if (sub.empty())
        {
            if (const SoundInfo* s = m_plugin.Info(p.assetId); s && !s->unavailable.empty()) sub = "unavailable";
            else if (const LiveStep step = m_plugin.LiveStepOfPad(pad); step != LiveStep::Off) sub = std::string("sync ") + LiveStepName(step);
            else if (p.sync != SyncMode::Off) sub = std::string("sync ") + kSyncNames[int(p.sync)];
            else if (p.mode == PadMode::Loop && p.latch) sub = "Loop on/off";
            else if (p.mode != PadMode::OneShot) sub = kModeNames[int(p.mode)];
        }
        if (!sub.empty())
            TextClipped(m_fontLabel, x + PX(9), ty + m_fontSmall->FontSize + PX(2), size - PX(18),
                        sub == "failed" || sub == "unavailable" || sub == "sign in" ? kWarnColor : dim, sub);
    }
    else if (p.stop != StopPad::None)
    {
        const float ty = y + size * 0.5f - m_fontSmall->FontSize;
        dl->AddRectFilled(ImVec2(x + PX(9), ty + PX(2)), ImVec2(x + PX(19), ty + PX(12)), Col(typeColor), PX(1));
        TextClipped(m_fontSmall, x + PX(25), ty, size - PX(34), kTextColor, "STOP");
        TextClipped(m_fontLabel, x + PX(9), ty + m_fontSmall->FontSize + PX(2), size - PX(18), dim,
                    p.stop == StopPad::Group && p.choke ? "group " + std::to_string(p.choke) : "everything");
    }
    // where it plays
    if (playing && p.HasSound())
    {
        const float bw = size - PX(18);
        DrawProgress(pad, playhead, x + PX(9), y + size - PX(8), bw, PX(4), 16, ledColor);
    }
}

// =====================================================================================
// the panel: the selected pad's sound
// =====================================================================================

void EditorUi::DrawPanel(float x, float y, float w, float h)
{
    Chassis(x, y, w, h);
    const int pad = m_plugin.SelectedPad();
    const Pad& p = m_plugin.Kit().pads[size_t(pad)];
    const float m = PX(12);
    float cy = y + m;
    const float iw = w - m * 2;
    const float ix = x + m;

    DrawLcd(ix, cy, iw, PX(92));
    cy += PX(92) + PX(8);
    DrawWaveform(ix, cy, iw, PX(96));
    cy += PX(96) + PX(8);

    // load / clear / page
    const float bh = PX(26);
    float bx = ix;
    if (Button("load", "Load file...", bx, cy, PX(92), bh))
    {
        m_pick = Pick::AudioFiles;
        m_pickPad = pad;
    }
    ImGui::SetItemTooltip("Put audio files from this computer on this pad (and the ones after it). You can also drop files on the pads.");
    bx += PX(98);
#ifdef SCBEATS_ORANGATOR
    const auto* source = m_plugin.Info(p.assetId);
    const bool editable = source && !source->orangatorPatch.empty();
    if (Button("orangator", "Orangator", bx, cy, PX(88), bh, editable)) m_orangatorPad = pad;
    ImGui::SetItemTooltip(editable ? "Edit this sound in Orangator" : "Design a new sound for this pad in Orangator");
    bx += PX(94);
#endif
    if (Button("clear", "Clear", bx, cy, PX(54), bh, false, p.HasSound())) m_plugin.ClearPad(pad);
    bx += PX(60);
    if (p.HasSound() && !p.IsLocalFile())
    {
        const float pageW = std::min(PX(90), ix + iw - bx);
        if (Button("page", pageW < PX(86) ? "Page" : "Sound page", bx, cy, pageW, bh))
            platform::OpenUrl(CloudSession::SoundPageUrl(p.assetId).c_str());
    }
    cy += bh + PX(10);

    // note and mode
    Engrave(ix, cy, "NOTE");
    Engrave(ix + PX(150), cy, "MODE");
    cy += m_fontLabel->FontSize + PX(3);
    const float rowH = PX(28);
    if (Button("note-", "-", ix, cy, PX(24), rowH)) m_plugin.EditPad(pad, [](Pad& q) { q.note = std::max(0, q.note - 1); });
    {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        GradRect(dl, ImVec2(ix + PX(26), cy), ImVec2(ix + PX(76), cy + rowH), kLcdTop, kLcdBottom, PX(4));
        const std::string n = m_learn ? std::string("...") : NoteName(p.note);
        const float nw = TextWidth(m_fontRegular, n.c_str());
        dl->AddText(m_fontRegular, m_fontRegular->FontSize, ImVec2(ix + PX(51) - nw * 0.5f, cy + (rowH - m_fontRegular->FontSize) * 0.5f),
                    Col(kLcdText), n.c_str());
    }
    if (Button("note+", "+", ix + PX(78), cy, PX(24), rowH)) m_plugin.EditPad(pad, [](Pad& q) { q.note = std::min(127, q.note + 1); });
    if (Button("learn", "Learn", ix + PX(106), cy, PX(38), rowH, m_learn))
    {
        m_learn = !m_learn;
        m_learnSeen = m_plugin.GetEngine().LastNote();
    }
    ImGui::SetItemTooltip("Play a note on your MIDI keyboard to set this pad's note.");
    if (m_learn && m_plugin.GetEngine().LastNote() != m_learnSeen)
    {
        const int note = int(m_plugin.GetEngine().LastNote() & 0xFF);
        m_plugin.EditPad(pad, [note](Pad& q) { q.note = note; });
        m_learn = false;
    }
    const int mode = Segmented("mode", kModeNames, 4, int(p.mode), ix + PX(150), cy, iw - PX(150), rowH);
    if (mode >= 0)
        m_plugin.EditPad(pad, [mode](Pad& q) {
            // a loop starts and stops with a hit, unless it is set to play while held
            if (PadMode(mode) == PadMode::Loop && q.mode != PadMode::Loop) q.latch = true;
            q.mode = PadMode(mode);
        });
    const bool loopMode = p.mode == PadMode::Loop && !m_plugin.Kit().live; // in Live every loop is on/off
    cy += rowH + PX(10);

    // choke and velocity curve
    Engrave(ix, cy, "CHOKE GROUP");
    if (m_plugin.Kit().live) Engrave(ix + iw * 0.5f + PX(4), cy, "LIVE: STARTS EVERY");
    else if (loopMode) Engrave(ix + iw * 0.5f + PX(4), cy, "THE LOOP PLAYS");
    cy += m_fontLabel->FontSize + PX(3);
    if (m_plugin.Kit().live || loopMode)
    {
        // half the width for each
        const float half = iw * 0.5f - PX(4);
        if (Button("chokemenu", p.choke ? ("Group " + std::to_string(p.choke)).c_str() : "Off", ix, cy, half, PX(24), p.choke > 0)) ImGui::OpenPopup("choke");
        ImGui::SetItemTooltip("Pads in one group cut each other off. In Live the next one takes over on its bar, like clips on one track.");
        ImGui::SetNextWindowPos(ImVec2(ix, cy + PX(28)));
        if (ImGui::BeginPopup("choke"))
        {
            for (int c = 0; c <= 8; ++c)
                if (ImGui::Selectable(c ? ("Group " + std::to_string(c)).c_str() : "Off", p.choke == c)) m_plugin.EditPad(pad, [c](Pad& q) { q.choke = c; });
            ImGui::EndPopup();
        }
        if (loopMode)
        {
            const char* plays[] = {"On / off", "While held"};
            const int held = Segmented("latch", plays, 2, p.latch ? 0 : 1, ix + half + PX(8), cy, half, PX(24));
            if (held >= 0) m_plugin.EditPad(pad, [held](Pad& q) { q.latch = held == 0; });
            ImGui::SetItemTooltip("On / off: a hit starts the loop, the next one stops it. A choke group, a Stop pad or Stop end it too.");
        }
        const LiveStep s = loopMode ? LiveStep::Count : LiveStepButton("padstep", p.liveStart, true, ix + half + PX(8), cy, half, PX(24));
        if (s != LiveStep::Count) m_plugin.EditPad(pad, [s](Pad& q) { q.liveStart = s; });
    }
    else
    {
        const char* chokes[] = {"Off", "1", "2", "3", "4", "5", "6", "7", "8"};
        const int c = Segmented("choke", chokes, 9, std::min(p.choke, 8), ix, cy, iw, PX(24));
        if (c >= 0) m_plugin.EditPad(pad, [c](Pad& q) { q.choke = c; });
        ImGui::SetItemTooltip("Pads in one group cut each other off, like open and closed hi-hats.");
    }
    cy += PX(24) + PX(10);

    // level, pan, tune, velocity, and the sends to the delay and the reverb
    const float kd = PX(34);
    const float kw6 = iw / 6;
    {
        const float kw = kw6;
    PadKnob("##gain", "LEVEL", ix, cy, kw, kd, p.gainDb, 0, GainToNorm, NormToGain, [](Pad& q, float v) { q.gainDb = v; },
            p.gainDb <= -59.9f ? std::string("-inf") : Fmt("%+.1f dB", p.gainDb));
    PadKnob("##pan", "PAN", ix + kw, cy, kw, kd, p.pan, 0, PanToNorm, NormToPan, [](Pad& q, float v) { q.pan = v; },
            std::fabs(p.pan) < 0.005f ? std::string("C") : Fmt(p.pan < 0 ? "L%.0f" : "R%.0f", std::fabs(p.pan) * 100));
    // semitones (a turn of the wheel is one); Shift: tenths
    {
        const SoundInfo* s = p.HasSound() ? m_plugin.Info(p.assetId) : nullptr;
        const bool autoOn = AutoKeyWorks(m_plugin.Kit(), pad, s);
        const std::string key = PadKey(m_plugin.Kit(), pad, s, m_plugin.EffectiveBpm());
        const float tx = ix + kw * 2;
        // the heading has the key the pad sounds in, and switches Auto; before the knob, which reaches down to it
        MusicalKey known;
        if (s && ParseKey(s->key, known))
        {
            ImGui::SetCursorScreenPos(ImVec2(tx, cy + kd + PX(1)));
            if (ImGui::InvisibleButton("##autokey", ImVec2(kw, m_fontLabel->FontSize + PX(5))))
            {
                // without a key yet, the kit takes this pad's
                if (!p.autoKey && m_plugin.Kit().key.empty()) m_plugin.SetKitKey(key.empty() ? s->key : key);
                const bool on = !(p.autoKey && autoOn);
                m_plugin.EditPad(pad, [on](Pad& q) { q.autoKey = on; }, true);
            }
            if (ImGui::IsItemHovered())
            {
                ImGui::GetWindowDrawList()->AddRectFilled(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), Col(0xffffff, 0.08f), PX(3));
                ImGui::SetTooltip("%s", autoOn ? ("Auto: tuned to the kit's key, " + m_plugin.Kit().key + ". Click to tune it by hand.").c_str()
                                               : ("The sound is in " + KeyName(known) + ". Click for Auto: tuned to the kit's key.").c_str());
            }
        }
        const Pad played = autoOn ? PadAsPlayed(m_plugin.Kit(), pad, s) : p;
        const float tune = autoOn ? played.tune + float(played.shift) : p.tune;
        const std::string label = std::string(autoOn ? "AUTO" : "TUNE") + (key.empty() ? "" : " " + key);
        PadKnob("##tune", label.c_str(), tx, cy, kw, kd, tune, 0, TuneToNorm, NormToTune, [](Pad& q, float v) { q.tune = v, q.autoKey = false; },
                tune == std::round(tune) ? Fmt("%+.0f st", tune) : Fmt("%+.1f st", tune), 1.0f / 96.0f);
    }
    PadKnob("##vel", "VELOCITY", ix + kw * 3, cy, kw, kd, p.velocity, 1, Same, Same, [](Pad& q, float v) { q.velocity = v; },
            Fmt("%.0f%%", p.velocity * 100));
    PadKnob("##dsend", "DELAY", ix + kw * 4, cy, kw, kd, p.delaySend, 0, Same, Same, [](Pad& q, float v) { q.delaySend = std::round(v * 100) / 100; },
            p.delaySend <= 0 ? std::string("off") : Fmt("%.0f%%", p.delaySend * 100));
    PadKnob("##rsend", "REVERB", ix + kw * 5, cy, kw, kd, p.reverbSend, 0, Same, Same, [](Pad& q, float v) { q.reverbSend = std::round(v * 100) / 100; },
            p.reverbSend <= 0 ? std::string("off") : Fmt("%.0f%%", p.reverbSend * 100));
    }
    const float kw = iw / 4;
    cy += KnobCellHeight(kd) + PX(8);

    // tempo sync
    Engrave(ix, cy, "TEMPO SYNC");
    cy += m_fontLabel->FontSize + PX(3);
    const int sync = Segmented("sync", kSyncNames, 4, int(p.sync), ix, cy, iw, PX(26));
    if (sync >= 0) m_plugin.EditPad(pad, [sync](Pad& q) { q.sync = SyncMode(sync); });
    cy += PX(26) + PX(4);
    {
        std::string info;
        const SoundInfo* s = p.HasSound() ? m_plugin.Info(p.assetId) : nullptr;
        const double bpm = m_plugin.EffectiveBpm();
        const Pad played = PadAsPlayed(m_plugin.Kit(), pad, s);
        const SyncMode used = played.sync; // in Live a loop that is off is stretched, and so is one on Auto
        if (!p.HasSound())
            info = "";
        else if (!s || s->bpm <= 0)
            info = "The sound's tempo is not known: it plays at its own speed.";
        else if (used == SyncMode::Off)
            info = Fmt("%.1f BPM, plays at its own speed.", s->bpm);
        else
        {
            info = Fmt("%.1f", s->bpm) + Fmt(" BPM -> %.1f BPM", bpm);
            info += used == SyncMode::Pitch ? Fmt(", %.2fx speed", bpm / s->bpm) : Fmt(", %.2fx length", s->bpm / (bpm * double(p.feel)));
            if (used == SyncMode::Stretch && played.shift) info += Fmt(", %+.0f st", double(played.shift)); // Auto, or from the Loop Mixer
            if (used == SyncMode::Slice)
                if (const int n = m_plugin.SliceCount(p.assetId); n > 0) info += ", " + std::to_string(n) + " slices";
            if (used != p.sync) info += AutoKeyWorks(m_plugin.Kit(), pad, s) ? " (Auto: stretched)" : " (Live: stretched)";
        }
        TextClipped(m_fontSmall, ix, cy, iw, kDimColor, info);
    }
    cy += m_fontSmall->FontSize + PX(10);

    // the envelope or the filter: two headings, the one shown lit
    {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        float hx = ix;
        for (int t = 0; t < 2; ++t)
        {
            const char* name = t == 0 ? "ENVELOPE" : "FILTER";
            const float tw = TextWidth(m_fontLabel, name);
            const bool shown = (t == 1) == m_showFilter;
            ImGui::SetCursorScreenPos(ImVec2(hx - PX(2), cy - PX(2)));
            ImGui::PushID(t);
            if (ImGui::InvisibleButton("##lowergraph", ImVec2(tw + PX(4), m_fontLabel->FontSize + PX(4)))) m_showFilter = t == 1;
            const bool hov = ImGui::IsItemHovered();
            ImGui::PopID();
            dl->AddText(m_fontLabel, m_fontLabel->FontSize, ImVec2(hx, cy), Col(shown || hov ? kTextColor : kEngraveColor, shown || !hov ? 1.0f : 0.75f), name);
            if (shown) dl->AddLine(ImVec2(hx, cy + m_fontLabel->FontSize + PX(1)), ImVec2(hx + tw, cy + m_fontLabel->FontSize + PX(1)), Col(kAccent), PX(1.5f));
            // the filter at work on this pad: a dot after its heading
            if (t == 1 && (p.HpOn() || p.LpOn())) dl->AddCircleFilled(ImVec2(hx + tw + PX(6), cy + m_fontLabel->FontSize * 0.5f), PX(2.5f), Col(kAccent));
            hx += tw + PX(18);
        }
    }
    cy += m_fontLabel->FontSize + PX(5);
    const float envH = std::max(PX(40), y + h - m - cy - KnobCellHeight(PX(32)) - PX(8));
    const float ed = PX(32);
    if (m_showFilter)
    {
        DrawFilter(ix, cy, iw, envH);
        cy += envH + PX(8);
        PadKnob("##hpf", "LOW CUT", ix, cy, kw, ed, p.hpHz, kFilterMinHz, HzToNorm, NormToHz, [](Pad& q, float v) { q.hpHz = v; },
                p.HpOn() ? HzText(p.hpHz) : "off");
        PadKnob("##hpq", "RESONANCE", ix + kw, cy, kw, ed, p.hpQ, kFilterFlatQ, QToNorm, NormToQ, [](Pad& q, float v) { q.hpQ = v; }, QText(p.hpQ));
        PadKnob("##lpf", "HIGH CUT", ix + kw * 2, cy, kw, ed, p.lpHz, kFilterMaxHz, HzToNorm, NormToHz, [](Pad& q, float v) { q.lpHz = v; },
                p.LpOn() ? HzText(p.lpHz) : "off");
        PadKnob("##lpq", "RESONANCE", ix + kw * 3, cy, kw, ed, p.lpQ, kFilterFlatQ, QToNorm, NormToQ, [](Pad& q, float v) { q.lpQ = v; }, QText(p.lpQ));
        return;
    }
    DrawEnvelope(ix, cy, iw, envH);
    cy += envH + PX(8);
    PadKnob("##att", "ATTACK", ix, cy, kw, ed, p.attack, 0, TimeToNorm, NormToTime, [](Pad& q, float v) { q.attack = v; }, TimeText(p.attack));
    PadKnob("##dec", "DECAY", ix + kw, cy, kw, ed, p.decay, 0.3f, TimeToNorm, NormToTime, [](Pad& q, float v) { q.decay = v; }, TimeText(p.decay));
    PadKnob("##sus", "SUSTAIN", ix + kw * 2, cy, kw, ed, p.sustain, 1, Same, Same, [](Pad& q, float v) { q.sustain = std::round(v * 100) / 100; },
            Fmt("%.0f%%", p.sustain * 100));
    PadKnob("##rel", "RELEASE", ix + kw * 3, cy, kw, ed, p.release, 0.05f, TimeToNorm, NormToTime, [](Pad& q, float v) { q.release = v; },
            TimeText(p.release));
}

void EditorUi::DrawLcd(float x, float y, float w, float h)
{
    m_lcdRect[0] = x, m_lcdRect[1] = y, m_lcdRect[2] = w, m_lcdRect[3] = h; // the waveform's close-up covers it while a marker moves
    ImDrawList* dl = ImGui::GetWindowDrawList();
    GradRect(dl, ImVec2(x, y), ImVec2(x + w, y + h), kLcdTop, kLcdBottom, PX(6));
    dl->AddRect(ImVec2(x, y), ImVec2(x + w, y + h), Col(0x000000, 0.9f), PX(6));
    dl->AddRectFilledMultiColor(ImVec2(x + 1, y + 1), ImVec2(x + w - 1, y + h * 0.45f), Col(0xffffff, 0.04f), Col(0xffffff, 0.04f), Col(0xffffff, 0),
                                Col(0xffffff, 0));
    const int pad = m_plugin.SelectedPad();
    const Pad& p = m_plugin.Kit().pads[size_t(pad)];
    const float m = PX(10);
    std::string head = "PAD " + PadName(pad) + "  ·  " + NoteName(p.note) + "  ·  " + kModeNames[int(p.mode)];
    for (auto& c : head) c = char(std::toupper(static_cast<unsigned char>(c)));
    dl->AddText(m_fontLabel, m_fontLabel->FontSize, ImVec2(x + m, y + PX(8)), Col(kLcdText, 0.65f), head.c_str());
    if (!p.HasSound())
    {
        dl->AddText(m_fontLcd, m_fontLcd->FontSize, ImVec2(x + m, y + PX(28)), Col(kLcdText, 0.5f), "Empty pad");
#ifdef SCBEATS_ORANGATOR
        TextClipped(m_fontSmall, x + m, y + PX(52), w - m * 2, 0x5d8aa6, "Open Orangator, load a file or drag a sound here.");
#else
        TextClipped(m_fontSmall, x + m, y + PX(52), w - m * 2, 0x5d8aa6,
                    "Drag a sound from the browser, drop files here, or double-click a sound in the list.");
#endif
        return;
    }
    const SoundInfo* s = m_plugin.Info(p.assetId);
    TextClipped(m_fontLcd, x + m, y + PX(26), w - m * 2, kLcdText, SoundTitle(p));
    std::string by;
    if (s && !s->orangatorPatch.empty())
    {
        by = "Orangator 3  ·  Local patch";
        if (p.IsLocalFile() && ImGui::IsWindowHovered() &&
            ImGui::IsMouseHoveringRect(ImVec2(x + m, y + PX(46)), ImVec2(x + w - m, y + PX(66))))
        {
            ImGui::BeginTooltip();
            ImGui::TextUnformatted("Rendered WAV");
            ImGui::PushTextWrapPos(PX(460));
            ImGui::TextUnformatted(p.assetId.c_str() + 5);
            ImGui::PopTextWrapPos();
            ImGui::EndTooltip();
        }
    }
    else if (p.IsLocalFile())
        by = p.assetId.substr(5);
    else if (s)
        by = s->packTitle.empty() ? s->publisher : s->publisher.empty() ? s->packTitle : s->packTitle + "  ·  " + s->publisher;
    TextClipped(m_fontSmall, x + m, y + PX(48), w - m * 2, 0x6fa7c8, by);
    std::string line;
    auto add = [&](const std::string& t) {
        if (t.empty()) return;
        if (!line.empty()) line += "  ·  ";
        line += t;
    };
    if (s)
    {
        add(s->sampleType == "loop" ? "Loop" : s->sampleType == "one_shot" ? "One-shot" : "");
        if (s->bpm > 0) add(Fmt("%.0f BPM", s->bpm));
        add(s->key);
        // of what is between the start and the end; a piece shorter than a bar in beats
        if (const double bars = PadBars(m_plugin.SelectedPad()); bars > 0 && (s->sampleType == "loop" || p.IsLocalFile()))
        {
            const double n = bars > 0.9 ? bars : bars * 4;
            const bool whole = std::fabs(n - std::round(n)) < 0.05;
            add(Fmt(whole ? "%.0f" : "%.1f", n) + (bars > 0.9 ? " bar" : " beat") + (whole && std::lround(n) == 1 ? "" : "s"));
        }
    }
    if (const AudioPtr a = m_plugin.Sound(p.assetId))
    {
        add(Duration(int64_t(a->Seconds() * 1000)));
        add(Fmt("%.0f Hz", a->sampleRate) + (a->Channels() > 1 ? ", stereo" : ", mono"));
    }
    uint32_t statusColor = 0x6fa7c8;
    if (m_v)
        if (const auto it = m_v->sounds.find(p.assetId); it != m_v->sounds.end() && it->second.state != CloudSession::SoundState::Ready)
        {
            line = it->second.message;
            statusColor = it->second.state == CloudSession::SoundState::Failed ? kWarnColor : 0x6fa7c8;
        }
    if (s && !s->unavailable.empty())
    {
        line = s->unavailable == "sign_in" ? "Sign in to play this sound." : s->unavailable == "missing" ? "The file is not there any more."
                                                                                                        : "This sound is not available any more.";
        statusColor = kWarnColor;
    }
    bool failed = false;
    if (m_v && p.HasSound() && !p.IsLocalFile())
        if (const auto it = m_v->sounds.find(p.assetId); it != m_v->sounds.end() && it->second.state == CloudSession::SoundState::Failed &&
                                                          !it->second.needsSignIn)
            failed = true;
    TextClipped(m_fontSmall, x + m, y + PX(68), w - m * 2 - (failed ? PX(64) : 0), statusColor, line);
    if (failed && Button("retrysound", "Retry", x + w - m - PX(58), y + PX(64), PX(58), PX(22)))
    {
        const SoundInfo* si = m_plugin.Info(p.assetId);
        m_plugin.Cloud().RequestSound(p.assetId, si ? *si : SoundInfo{}, true);
    }
}

void EditorUi::DrawWaveform(float x, float y, float w, float h)
{
    ImDrawList* dl = ImGui::GetWindowDrawList();
    Well(x, y, w, h, 6);
    const int pad = m_plugin.SelectedPad();
    const Pad& p = m_plugin.Kit().pads[size_t(pad)];
    const ImVec2 a(x + PX(4), y + PX(4)), b(x + w - PX(4), y + h - PX(4));
    const float ww = b.x - a.x, mid = (a.y + b.y) * 0.5f, amp = (b.y - a.y) * 0.5f;
    dl->AddLine(ImVec2(a.x, mid), ImVec2(b.x, mid), Col(0xffffff, 0.06f));
    const std::vector<float>& peaks = p.HasSound() ? Peaks(p.assetId) : std::vector<float>();
    if (peaks.empty())
    {
        const char* t = p.HasSound() ? "Loading the sound..." : "No sound";
        if (p.HasSound() && m_v)
            if (const auto it = m_v->sounds.find(p.assetId); it != m_v->sounds.end() && it->second.state == CloudSession::SoundState::Failed)
                t = "The sound did not load: see why above";
        const float tw = TextWidth(m_fontSmall, t);
        dl->AddText(m_fontSmall, m_fontSmall->FontSize, ImVec2(x + (w - tw) * 0.5f, mid - m_fontSmall->FontSize * 0.5f), Col(kDimColor), t);
        return;
    }
    const size_t bins = peaks.size() / 2;
    const float xs = a.x + ww * p.start, xe = a.x + ww * p.end;
    const uint32_t wave = p.IsLocalFile() ? kLocalColor : kAccent;
    const int cols = std::max(1, int(ww));
    for (int c = 0; c < cols; ++c)
    {
        const size_t bi = std::min(bins - 1, size_t(float(c) / float(cols) * float(bins)));
        const float lo = peaks[bi * 2], hi = peaks[bi * 2 + 1];
        const float px = a.x + float(c);
        const bool in = px >= xs && px <= xe;
        dl->AddLine(ImVec2(px + 0.5f, mid - hi * amp), ImVec2(px + 0.5f, mid - lo * amp + 1), Col(wave, in ? 0.85f : 0.25f));
    }
    // the bars of a sound of known tempo, faint until Alt makes the markers keep to them; a sound of
    // one bar or less has its beats
    double bar = 0;
    if (const AudioPtr whole = m_plugin.Sound(p.assetId))
        if (const SoundInfo* s = m_plugin.Info(p.assetId); s && s->bpm > 0 && whole->Seconds() > 0)
        {
            bar = 240 / (FeltBpm(PadAsPlayed(m_plugin.Kit(), pad, s), s->bpm) * whole->Seconds());
            if (bar > 0.9) bar /= 4;
            while (bar * ww < PX(5)) bar *= 2; // a long recording: every 2, 4... bars
        }
    const bool snaps = bar > 0 && ImGui::GetIO().KeyAlt;
    if (bar > 0)
        for (int i = 1; i * bar < 1 - bar * 0.1; ++i)
        {
            const float lx = std::round(a.x + ww * float(i * bar)) + 0.5f;
            dl->AddLine(ImVec2(lx, a.y), ImVec2(lx, b.y), Col(0xffffff, snaps ? 0.5f : 0.16f));
        }
    // markers: what a press grabs, as on the site: a marker near it (or outside the kept part, on its
    // side), else the whole kept part. Only how far the mouse goes after the press counts; markers
    // move at a quarter of the mouse (Shift: a sixteenth) so the close-up can be hit exactly, the
    // whole part follows the mouse (Shift: a sixteenth). Alt: they go to the bar line nearest the mouse.
    ImGuiIO& io = ImGui::GetIO();
    ImGui::SetCursorScreenPos(a);
    ImGui::InvisibleButton("##wave", ImVec2(ww, b.y - a.y));
    const float mx = io.MousePos.x;
    auto grabAt = [&](float px) {
        if (px <= xs) return 0;
        if (px >= xe) return 1;
        const float ds = std::fabs(px - xs), de = std::fabs(px - xe);
        if (std::min(ds, de) <= PX(8)) return ds < de ? 0 : 1;
        return 2;
    };
    const AudioPtr audio = m_plugin.Sound(p.assetId);
    const double seconds = audio ? audio->Seconds() : 0;
    const float gap = seconds > 0 ? float(std::min(0.5, 0.005 / seconds)) : 0.002f; // 5 ms apart
    if (ImGui::IsItemActivated())
    {
        m_plugin.StopAudition();
        m_dragMarker = grabAt(mx);
        m_dragF = m_dragMarker == 1 ? p.end : p.start;
        m_dragX = mx;
    }
    if (ImGui::IsItemActive() && m_dragMarker >= 0)
    {
        const float speed = io.KeyShift ? 1.0f / 16.0f : m_dragMarker == 2 ? 1.0f : 0.25f;
        m_dragF += (mx - m_dragX) / ww * speed;
        m_dragX = mx;
        if (snaps && m_dragMarker == 2)
        {
            // the part keeps its length; m_dragF goes on with the mouse, between the lines too
            const float len = p.end - p.start, s0 = std::clamp(SnapToBar(m_dragF, bar, 0, 1), 0.0f, 1.0f - len);
            m_plugin.EditPad(pad, [s0, len](Pad& q) {
                q.start = s0;
                q.end = std::min(1.0f, s0 + len);
            });
        }
        else if (snaps)
        {
            const bool first = m_dragMarker == 0;
            const float f = SnapToBar((mx - a.x) / ww, bar, first ? 0.0f : p.start + gap, first ? p.end - gap : 1.0f);
            if (io.MouseClickedPos[0].x != mx) // not by the press alone
                m_plugin.EditPad(pad, [first, f](Pad& q) { (first ? q.start : q.end) = f; });
            const Pad& now = m_plugin.Kit().pads[size_t(pad)];
            m_dragF = first ? now.start : now.end;
        }
        else if (m_dragMarker == 2)
        {
            const float len = p.end - p.start;
            const float s0 = std::clamp(m_dragF, 0.0f, 1.0f - len);
            m_plugin.EditPad(pad, [s0, len](Pad& q) {
                q.start = s0;
                q.end = std::min(1.0f, s0 + len);
            });
            m_dragF = s0;
        }
        else
        {
            m_dragF = std::clamp(m_dragF, 0.0f, 1.0f);
            const int which = m_dragMarker;
            const float f = m_dragF;
            m_plugin.EditPad(pad, [which, f, gap](Pad& q) {
                if (which == 0)
                    q.start = std::min(f, q.end - gap);
                else
                    q.end = std::max(f, q.start + gap);
            });
            // the marker stops at the other one: follow where it really is
            const Pad& now = m_plugin.Kit().pads[size_t(pad)];
            m_dragF = which == 0 ? now.start : now.end;
        }
    }
    if (ImGui::IsItemDeactivated() && m_dragMarker >= 0)
    {
        m_dragMarker = -1;
        m_plugin.PreviewPad(pad); // hear the new cut
    }
    const int hoverGrab = ImGui::IsItemActive() ? m_dragMarker : ImGui::IsItemHovered() ? grabAt(mx) : -1;
    if (hoverGrab >= 0) ImGui::SetMouseCursor(hoverGrab == 2 ? ImGuiMouseCursor_ResizeAll : ImGuiMouseCursor_ResizeEW);
    if (m_dragMarker < 0)
        ImGui::SetItemTooltip("Drag a marker to cut the sound, or the middle to move the whole part. Shift: finer. Alt: bar by bar, when its tempo is known.");
    // the kept part, lit while it is grabbed
    if (hoverGrab == 2) dl->AddRectFilled(ImVec2(xs, a.y), ImVec2(xe, b.y), Col(0xffffff, ImGui::IsItemActive() ? 0.06f : 0.03f));

    // the close-up of the marker that moves, over the display above
    // (development aid: SCBEATS_EDITOR_VIEW=zoom shows it for a screenshot)
    static const bool zoomShot = [] {
        const char* v = std::getenv("SCBEATS_EDITOR_VIEW");
        return v && std::strcmp(v, "zoom") == 0;
    }();
    if (((ImGui::IsItemActive() && m_dragMarker >= 0) || zoomShot) && audio && audio->Frames() > 1 && m_lcdRect[2] > 0)
    {
        const Pad& now = m_plugin.Kit().pads[size_t(pad)];
        const int which = m_dragMarker == 1 ? 1 : 0;
        const float f = which == 0 ? now.start : now.end;
        const float win = float(std::min(1.0, std::max(1.0 / 16.0, 0.01 / seconds)));
        const float z0 = std::clamp(f - win * 0.5f, 0.0f, 1.0f - win);
        const ImVec2 za(m_lcdRect[0], m_lcdRect[1]), zb(m_lcdRect[0] + m_lcdRect[2], m_lcdRect[1] + m_lcdRect[3]);
        GradRect(dl, za, zb, kLcdTop, kLcdBottom, PX(6));
        dl->AddRect(za, zb, Col(0x000000, 0.9f), PX(6));
        const float zx = za.x + PX(6), zw = zb.x - za.x - PX(12);
        const float zTop = za.y + PX(22), zMid = (zTop + zb.y - PX(6)) * 0.5f, zAmp = (zb.y - PX(6) - zTop) * 0.5f;
        dl->AddLine(ImVec2(zx, zMid), ImVec2(zx + zw, zMid), Col(0xffffff, 0.06f));
        const size_t n = audio->Frames();
        const int zcols = std::max(1, int(zw));
        for (int c = 0; c < zcols; ++c)
        {
            const double t0 = double(z0) + double(win) * c / zcols, t1 = double(z0) + double(win) * (c + 1) / zcols;
            const size_t from = std::min(n - 1, size_t(t0 * double(n)));
            const size_t to = std::min(n, std::max(from + 1, size_t(t1 * double(n))));
            float lo = 0, hi = 0;
            for (const auto& ch : audio->channels)
                for (size_t k = from; k < to; ++k)
                {
                    lo = std::min(lo, ch[k]);
                    hi = std::max(hi, ch[k]);
                }
            const float tf = float(t0);
            const bool in = tf >= now.start && tf <= now.end;
            const float px = zx + float(c);
            dl->AddLine(ImVec2(px + 0.5f, zMid - hi * zAmp), ImVec2(px + 0.5f, zMid - lo * zAmp + 1), Col(wave, in ? 0.85f : 0.25f));
        }
        const float mxz = zx + zw * (f - z0) / win;
        dl->AddLine(ImVec2(mxz, zTop), ImVec2(mxz, zb.y - PX(6)), Col(kTextColor, 0.95f), PX(1.5f));
        const std::string label = std::string(which == 0 ? "Start " : "End ") + Fmt("%.3f s", double(f) * seconds) + "  ·  x" +
                                  std::to_string(int(std::lround(1.0 / win))) + "  ·  Shift: finer";
        dl->AddText(m_fontSmall, m_fontSmall->FontSize, ImVec2(za.x + PX(10), za.y + PX(5)), Col(0x6fa7c8), label.c_str());
    }
    for (int k = 0; k < 2; ++k)
    {
        const float px = k == 0 ? xs : xe;
        dl->AddLine(ImVec2(px, a.y), ImVec2(px, b.y), Col(kTextColor, 0.9f), PX(1.5f));
        const float d = k == 0 ? 1.0f : -1.0f;
        dl->AddTriangleFilled(ImVec2(px, a.y), ImVec2(px + d * PX(7), a.y), ImVec2(px, a.y + PX(7)), Col(kTextColor));
    }
    const float ph = m_plugin.GetEngine().Playhead(pad);
    if (ph >= 0) dl->AddLine(ImVec2(a.x + ww * ph, a.y), ImVec2(a.x + ww * ph, b.y), Col(0xffffff, 0.8f));
}

void EditorUi::DrawEnvelope(float x, float y, float w, float h)
{
    ImDrawList* dl = ImGui::GetWindowDrawList();
    Well(x, y, w, h, 6);
    const Pad& p = m_plugin.Kit().pads[size_t(m_plugin.SelectedPad())];
    const float hold = 0.25f;
    const float total = std::max(0.2f, p.attack + p.decay + hold + p.release);
    const ImVec2 a(x + PX(8), y + PX(6)), b(x + w - PX(8), y + h - PX(6));
    const float tw = b.x - a.x, th = b.y - a.y;
    auto pt = [&](float t, float v) { return ImVec2(a.x + tw * (t / total), b.y - th * v); };
    std::vector<ImVec2> pts;
    pts.push_back(pt(0, 0));
    pts.push_back(pt(p.attack, 1));
    const int n = 24;
    for (int i = 1; i <= n; ++i)
    {
        const float t = p.decay * float(i) / float(n);
        const float tau = std::max(1e-4f, p.decay / 4.0f);
        pts.push_back(pt(p.attack + t, p.sustain + (1 - p.sustain) * std::exp(-t / tau)));
    }
    pts.push_back(pt(p.attack + p.decay + hold, p.sustain));
    pts.push_back(pt(total, 0));
    for (size_t i = 1; i < pts.size(); ++i)
    {
        const ImVec2 q0 = pts[i - 1], q1 = pts[i];
        dl->AddQuadFilled(ImVec2(q0.x, b.y), q0, q1, ImVec2(q1.x, b.y), Col(kAccent, 0.10f));
    }
    dl->AddPolyline(pts.data(), int(pts.size()), Col(kAccent), 0, PX(1.8f));
    if (p.PlaysToEnd())
    {
        const char* t = "plays to the end: release after the sound";
        dl->AddText(m_fontLabel, m_fontLabel->FontSize, ImVec2(x + PX(10), y + h - PX(6) - m_fontLabel->FontSize), Col(kDimColor), t);
    }
}

void EditorUi::LoadingArc(ImDrawList* dl, float cx, float cy)
{
    // a turning arc on the play button's ring: the preview is on its way
    const float t = float(ImGui::GetTime()) * 5.0f;
    dl->PathArcTo(ImVec2(cx, cy), PX(10), t, t + 2.2f, 16);
    dl->PathStroke(Col(kAccent), 0, PX(2.2f));
}

void EditorUi::DrawFilter(float x, float y, float w, float h)
{
    ImDrawList* dl = ImGui::GetWindowDrawList();
    Well(x, y, w, h, 6);
    const int pad = m_plugin.SelectedPad();
    const Pad& p = m_plugin.Kit().pads[size_t(pad)];
    const ImVec2 a(x + PX(8), y + PX(6)), b(x + w - PX(8), y + h - PX(6));
    const float tw = b.x - a.x, th = b.y - a.y;
    // up: +24 dB ... down: -30 dB
    constexpr float kTop = 24, kBottom = -30;
    auto fx = [&](float hz) { return a.x + tw * HzToNorm(hz); };
    auto fy = [&](float db) { return a.y + th * (kTop - std::clamp(db, kBottom, kTop)) / (kTop - kBottom); };
    auto hzAt = [&](float px) { return NormToHz((px - a.x) / tw); };
    // the grid: 100 Hz, 1 kHz, 10 kHz and 0 dB
    for (float g : {100.0f, 1000.0f, 10000.0f})
    {
        dl->AddLine(ImVec2(fx(g), a.y), ImVec2(fx(g), b.y), Col(0xffffff, 0.05f));
        const char* t = g == 100 ? "100" : g == 1000 ? "1k" : "10k";
        dl->AddText(m_fontLabel, m_fontLabel->FontSize, ImVec2(fx(g) + PX(3), b.y - m_fontLabel->FontSize), Col(kDimColor, 0.6f), t);
    }
    dl->AddLine(ImVec2(a.x, fy(0)), ImVec2(b.x, fy(0)), Col(0xffffff, 0.08f));

    // the response, as the engine's filters have it at 48 kHz
    Biquad hp, lp;
    const double sr = 48000;
    hp.Set(true, p.hpHz, p.hpQ, sr);
    lp.Set(false, p.lpHz, p.lpQ, sr);
    auto mag = [&](const Biquad& f, double hz) {
        const double wv = 2 * 3.14159265358979 * hz / sr;
        const std::complex<double> z1 = std::polar(1.0, -wv), z2 = z1 * z1;
        return std::abs((double(f.b0) + double(f.b1) * z1 + double(f.b2) * z2) / (1.0 + double(f.a1) * z1 + double(f.a2) * z2));
    };
    std::vector<ImVec2> pts;
    const int n = std::max(32, int(tw / PX(2)));
    for (int i = 0; i <= n; ++i)
    {
        const float px = a.x + tw * float(i) / float(n);
        const double hz = kFilterMinHz * std::pow(double(kFilterMaxHz / kFilterMinHz), double(i) / n);
        double g = 1;
        if (p.HpOn()) g *= mag(hp, hz);
        if (p.LpOn()) g *= mag(lp, hz);
        pts.push_back(ImVec2(px, fy(float(20 * std::log10(std::max(g, 1e-6))))));
    }
    for (size_t i = 1; i < pts.size(); ++i)
        dl->AddQuadFilled(ImVec2(pts[i - 1].x, b.y), pts[i - 1], pts[i], ImVec2(pts[i].x, b.y), Col(kAccent, 0.10f));
    dl->PushClipRect(ImVec2(x, y), ImVec2(x + w, y + h), true);
    dl->AddPolyline(pts.data(), int(pts.size()), Col(kAccent), 0, PX(1.8f));

    // the two points: where the cutoff is, as high as the resonance
    const ImVec2 pt[2] = {ImVec2(fx(p.hpHz), fy(20 * std::log10(p.hpQ / kFilterFlatQ))), ImVec2(fx(p.lpHz), fy(20 * std::log10(p.lpQ / kFilterFlatQ)))};
    ImGui::SetCursorScreenPos(ImVec2(x, y));
    ImGui::InvisibleButton("##filter", ImVec2(w, h));
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    int near = -1;
    bool onPoint = false;
    {
        float best = PX(18) * PX(18);
        for (int k = 0; k < 2; ++k)
        {
            const float dx = mouse.x - pt[k].x, dy = mouse.y - pt[k].y;
            if (dx * dx + dy * dy < best) best = dx * dx + dy * dy, near = k;
        }
        onPoint = near >= 0;
        // no point close: the nearer one across
        if (near < 0) near = std::fabs(mouse.x - pt[0].x) <= std::fabs(mouse.x - pt[1].x) ? 0 : 1;
    }
    if (ImGui::IsItemActivated())
    {
        // a point taken where it was grabbed; a click away from both moves the nearer one there
        m_filterDrag = near;
        m_filterGrab[0] = onPoint ? pt[near].x - mouse.x : 0;
        m_filterGrab[1] = onPoint ? pt[near].y - mouse.y : 0;
    }
    if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
    {
        // a double-click switches the point's filter off
        m_plugin.EditPad(pad, [near](Pad& q) {
            if (near == 0) q.hpHz = kFilterMinHz, q.hpQ = kFilterFlatQ;
            else q.lpHz = kFilterMaxHz, q.lpQ = kFilterFlatQ;
        });
        m_filterDrag = -1;
    }
    else if (ImGui::IsItemActive() && m_filterDrag >= 0 &&
             ((ImGui::IsItemActivated() && !onPoint) || ImGui::GetIO().MouseDelta.x != 0 || ImGui::GetIO().MouseDelta.y != 0))
    {
        const float mx = mouse.x + m_filterGrab[0], my = mouse.y + m_filterGrab[1];
        const float hz = hzAt(std::clamp(mx, a.x, b.x));
        const float db = kTop - (std::clamp(my, a.y, b.y) - a.y) / th * (kTop - kBottom);
        const float q = NormToQ(QToNorm(kFilterFlatQ * std::pow(10.0f, std::clamp(db, kQMinDb - 3, kQMaxDb + 3) / 20)));
        const int k = m_filterDrag;
        m_plugin.EditPad(pad, [k, hz, q](Pad& f) {
            if (k == 0) f.hpHz = hz, f.hpQ = q;
            else f.lpHz = hz, f.lpQ = q;
        });
    }
    if (!ImGui::IsItemActive()) m_filterDrag = -1;
    const int lit = m_filterDrag >= 0 ? m_filterDrag : ImGui::IsItemHovered() ? near : -1;
    for (int k = 0; k < 2; ++k)
    {
        const bool on = k == 0 ? p.HpOn() : p.LpOn();
        const float r = PX(k == lit ? 6.0f : 5.0f);
        dl->AddCircleFilled(pt[k], r, Col(on ? kAccent : kDimColor));
        dl->AddCircle(pt[k], r, Col(0x000000, 0.6f), 0, PX(1));
    }
    dl->PopClipRect();
    // what the points are set to
    {
        const std::string l = p.HpOn() ? "low cut " + HzText(p.hpHz) : "low cut off";
        const std::string r = p.LpOn() ? "high cut " + HzText(p.lpHz) : "high cut off";
        dl->AddText(m_fontLabel, m_fontLabel->FontSize, ImVec2(x + PX(8), y + PX(5)), Col(kDimColor), l.c_str());
        dl->AddText(m_fontLabel, m_fontLabel->FontSize, ImVec2(x + w - PX(8) - TextWidth(m_fontLabel, r.c_str()), y + PX(5)), Col(kDimColor), r.c_str());
    }
    if (ImGui::IsItemHovered() && m_filterDrag < 0)
        ImGui::SetTooltip("Drag a point: left-right sets where it cuts, up-down its resonance.\nThe left point cuts the lows, the right one the highs. "
                          "Double-click a point to switch it off.");
}

// =====================================================================================
// the browser
// =====================================================================================

namespace
{
/// A heart, as the site's favorites button, in a box of `size` around c.
void Heart(ImDrawList* dl, ImVec2 c, float size, ImU32 col, bool filled)
{
    const float k = size / 16.0f;
    auto P = [&](float x, float y) { return ImVec2(c.x + (x - 8) * k, c.y + (y - 8) * k); };
    dl->PathLineTo(P(8, 14));
    dl->PathBezierCubicCurveTo(P(8, 14), P(1.5f, 9.8f), P(1.5f, 5.6f));
    dl->PathBezierCubicCurveTo(P(1.5f, 3.5f), P(3.1f, 2), P(5, 2));
    dl->PathBezierCubicCurveTo(P(6.3f, 2), P(7.4f, 2.7f), P(8, 3.8f));
    dl->PathBezierCubicCurveTo(P(8.6f, 2.7f), P(9.7f, 2), P(11, 2));
    dl->PathBezierCubicCurveTo(P(12.9f, 2), P(14.5f, 3.5f), P(14.5f, 5.6f));
    dl->PathBezierCubicCurveTo(P(14.5f, 9.8f), P(8, 14), P(8, 14));
    if (filled)
        dl->PathFillConcave(col);
    else
        dl->PathStroke(col, ImDrawFlags_Closed, std::max(1.0f, 1.3f * k));
}

/// A thumb up (or down), as the site's like and dislike buttons.
void Thumb(ImDrawList* dl, ImVec2 c, float size, ImU32 col, bool up, bool filled)
{
    const float k = size / 16.0f;
    auto P = [&](float x, float y) {
        if (!up) x = 16 - x, y = 16 - y;
        return ImVec2(c.x + (x - 8) * k, c.y + (y - 8) * k);
    };
    const float lw = std::max(1.0f, 1.2f * k);
    // the cuff
    dl->PathLineTo(P(1.5f, 7));
    dl->PathLineTo(P(4.1f, 7));
    dl->PathLineTo(P(4.1f, 14.5f));
    dl->PathLineTo(P(1.5f, 14.5f));
    if (filled)
        dl->PathFillConvex(col);
    else
        dl->PathStroke(col, ImDrawFlags_Closed, lw);
    // the hand
    dl->PathLineTo(P(5.3f, 14.5f));
    dl->PathLineTo(P(5.3f, 7.2f));
    dl->PathLineTo(P(8.4f, 1.8f));
    dl->PathBezierCubicCurveTo(P(9.4f, 1.8f), P(10.1f, 2.6f), P(9.9f, 3.6f));
    dl->PathLineTo(P(9.4f, 6));
    dl->PathLineTo(P(13.2f, 6));
    dl->PathBezierCubicCurveTo(P(14.1f, 6), P(14.8f, 6.9f), P(14.6f, 7.8f));
    dl->PathLineTo(P(13.3f, 13.3f));
    dl->PathBezierCubicCurveTo(P(13.1f, 14.0f), P(12.5f, 14.5f), P(11.8f, 14.5f));
    if (filled)
        dl->PathFillConcave(col);
    else
        dl->PathStroke(col, ImDrawFlags_Closed, lw);
}

constexpr uint32_t kFavoriteColor = 0xff6f91;
} // namespace

void EditorUi::DrawBrowser(const CloudSession::View& v, float x, float y, float w, float h)
{
    Chassis(x, y, w, h);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float m = PX(12);
    const float ix = x + m, iw = w - m * 2;
    float cy = y + PX(10);
    Engrave(ix, cy, m_genTab ? "GENERATE WITH SAMPLE.CLOUD" : "SOUNDS FROM SAMPLE.CLOUD");
    if (v.total >= 0 && !m_genTab)
    {
        const std::string t = std::to_string(v.total) + " found";
        dl->AddText(m_fontLabel, m_fontLabel->FontSize, ImVec2(ix + iw - TextWidth(m_fontLabel, t.c_str()), cy), Col(kDimColor), t.c_str());
    }
    cy += m_fontLabel->FontSize + PX(6);

    // signing in: the code to confirm on the site
    if (v.account == CloudSession::Account::SigningIn)
    {
        const float ch = PX(92);
        GradRect(dl, ImVec2(ix, cy), ImVec2(ix + iw, cy + ch), kLcdTop, kLcdBottom, PX(6));
        dl->AddText(m_fontSmall, m_fontSmall->FontSize, ImVec2(ix + PX(10), cy + PX(8)), Col(0x6fa7c8), "Confirm this code on sample.cloud:");
        dl->AddText(m_fontTitle, m_fontTitle->FontSize, ImVec2(ix + PX(10), cy + PX(28)), Col(kLcdText),
                    v.userCode.empty() ? "..." : v.userCode.c_str());
        if (!v.verificationUrl.empty() && Button("openverify", "Open page", ix + iw - PX(100), cy + PX(26), PX(90), PX(28)))
            platform::OpenUrl(v.verificationUrl.c_str());
        TextClipped(m_fontSmall, ix + PX(10), cy + ch - PX(22), iw - PX(20), kDimColor, v.accountMessage);
        cy += ch + PX(8);
    }
    else if (v.account == CloudSession::Account::SignedOut && !m_genTab)
    {
        TextClipped(m_fontSmall, ix, cy, iw, kDimColor, "Sign in for the full-quality sounds; previews play without.");
        cy += m_fontSmall->FontSize + PX(6);
    }

    // find sounds, or make new ones
    {
        const char* tabs[] = {"Find sounds", "Generate"};
        const int tab = Segmented("browsetab", tabs, 2, m_genTab ? 1 : 0, ix, cy, iw, PX(26));
        if (tab >= 0) m_genTab = tab == 1;
        cy += PX(26) + PX(8);
    }
    if (m_genTab)
    {
        DrawGenerate(v, ix, cy, iw, y + h - PX(10) - cy);
        return;
    }

    // the terms, before the first download
    if (v.termsNeeded)
    {
        const float th = PX(64);
        dl->AddRectFilled(ImVec2(ix, cy), ImVec2(ix + iw, cy + th), Col(0x3a2f1a), PX(6));
        TextClipped(m_fontSmall, ix + PX(8), cy + PX(6), iw - PX(16), kWarnColor, "Downloading sounds needs the sample.cloud terms.");
        if (Button("terms_read", "Read", ix + PX(8), cy + PX(28), PX(60), PX(26))) platform::OpenUrl(v.termsUrl.c_str());
        if (Button("terms_ok", "Accept", ix + PX(74), cy + PX(28), PX(70), PX(26), true)) m_plugin.Cloud().AcceptTerms();
        if (Button("terms_no", "Decline", ix + PX(150), cy + PX(28), PX(70), PX(26))) m_plugin.Cloud().DeclineTerms();
        cy += th + PX(8);
    }

    // search
    ImGui::SetCursorScreenPos(ImVec2(ix, cy));
    ImGui::SetNextItemWidth(iw);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(PX(8), PX(6)));
    if (ImGui::InputTextWithHint("##q", "Search sounds", m_query, sizeof m_query)) m_queryChanged = ImGui::GetTime();
    ImGui::PopStyleVar();
    cy += PX(32) + PX(6);
    const char* types[] = {"All", "One-shots", "Loops"};
    const int cur = m_filters.sampleType == "one_shot" ? 1 : m_filters.sampleType == "loop" ? 2 : 0;
    const int t = Segmented("types", types, 3, cur, ix, cy, iw, PX(26));
    if (t >= 0 && t != cur)
    {
        m_filters.sampleType = t == 1 ? "one_shot" : t == 2 ? "loop" : "";
        m_filters.q = m_query;
        m_plugin.Cloud().Search(m_filters, false);
    }
    cy += PX(26) + PX(6);

    // facets
    auto facet = [&](const char* id, const char* any, const std::vector<CloudSession::Term>& terms, std::string& value, float fx, float fw) {
        std::string label = any;
        for (const auto& term : terms)
            if (term.value == value) label = term.label;
        ImGui::SetCursorScreenPos(ImVec2(fx, cy));
        ImGui::SetNextItemWidth(fw);
        ImGui::PushFont(m_fontSmall);
        if (ImGui::BeginCombo(id, label.c_str(), ImGuiComboFlags_HeightLargest))
        {
            auto pick = [&](const std::string& picked) {
                value = picked;
                m_filters.q = m_query;
                m_plugin.Cloud().Search(m_filters, false);
            };
            // Columns, as in Finder: a term with narrower ones filters by itself and shows them in the next
            // column; one without closes the list, and so does a second click. What is open follows the value.
            const int count = int(terms.size());
            auto hasNarrower = [&](int i) { return i + 1 < count && terms[size_t(i) + 1].depth > terms[size_t(i)].depth; };
            auto narrower = [&](int parent) { // the terms right under it, -1: the top ones
                std::vector<int> rows;
                const int depth = parent < 0 ? 0 : terms[size_t(parent)].depth + 1;
                for (int i = parent + 1; i < count && terms[size_t(i)].depth >= depth; ++i)
                    if (terms[size_t(i)].depth == depth) rows.push_back(i);
                return rows;
            };
            std::vector<int> path; // the chosen term after those it is under
            for (int i = 0; i < count && !value.empty(); ++i)
                if (terms[size_t(i)].value == value)
                {
                    int depth = terms[size_t(i)].depth;
                    path.push_back(i);
                    for (int k = i - 1; k >= 0 && depth > 0; --k)
                        if (terms[size_t(k)].depth < depth) depth = terms[size_t(k)].depth, path.insert(path.begin(), k);
                    break;
                }
            const float rowH = ImGui::GetTextLineHeightWithSpacing(), arrowW = PX(18);
            size_t most = narrower(-1).size() + 1; // one height for all columns, so that the list stays in place
            for (int i = 0; i < count; ++i)
                if (hasNarrower(i)) most = std::max(most, narrower(i).size());
            const float colH = rowH * float(std::min<size_t>(most, 18)) + PX(4);
            const std::string before = value;
            bool close = false;
            for (size_t col = 0; col <= path.size(); ++col)
            {
                const int parent = col == 0 ? -1 : path[col - 1];
                if (parent >= 0 && !hasNarrower(parent)) break;
                const std::vector<int> rows = narrower(parent);
                float w = col == 0 ? std::max(ImGui::CalcTextSize(any).x, fw - PX(40)) : 0;
                for (const int i : rows) w = std::max(w, ImGui::CalcTextSize(terms[size_t(i)].label.c_str()).x);
                w += arrowW + (float(rows.size()) * rowH > colH ? ImGui::GetStyle().ScrollbarSize : 0.0f) + PX(6);
                if (col > 0)
                {
                    ImGui::SameLine(0, PX(13));
                    const ImVec2 at = ImGui::GetCursorScreenPos();
                    ImGui::GetWindowDrawList()->AddLine(ImVec2(at.x - PX(7), at.y), ImVec2(at.x - PX(7), at.y + colH), Col(kPopupBorder));
                }
                ImGui::PushID(parent);
                ImGui::BeginChild("##column", ImVec2(w, colH));
                if (col == 0 && ImGui::Selectable(any, before.empty())) pick(""), close = true;
                for (const int i : rows)
                {
                    const auto& term = terms[size_t(i)];
                    const bool open = col < path.size() && path[col] == i;
                    ImGui::PushID(i);
                    if (ImGui::Selectable(term.label.c_str(), open))
                    {
                        close = !hasNarrower(i) || term.value == before;
                        if (term.value != before) pick(term.value);
                    }
                    if (open && ImGui::IsWindowAppearing()) ImGui::SetScrollHereY();
                    if (hasNarrower(i))
                    {
                        const ImVec2 lo = ImGui::GetItemRectMin(), hi = ImGui::GetItemRectMax();
                        const float ax = hi.x - PX(9), ay = (lo.y + hi.y) * 0.5f, r = PX(3.5f);
                        ImGui::GetWindowDrawList()->AddTriangleFilled(ImVec2(ax - r * 0.6f, ay - r), ImVec2(ax + r * 0.7f, ay), ImVec2(ax - r * 0.6f, ay + r), ImGui::GetColorU32(ImGuiCol_TextDisabled));
                    }
                    ImGui::PopID();
                }
                ImGui::EndChild();
                ImGui::PopID();
            }
            // loops only: single sounds are hardly ever mixes
            if (&value == &m_filters.instrument && m_filters.sampleType != "one_shot")
            {
                ImGui::Separator();
                if (ImGui::Checkbox("Mixes with it too", &m_filters.mixes) && !value.empty()) pick(std::string(value));
                ImGui::SetItemTooltip("Off: loops of this instrument alone. On: also full loops that have it in them.");
            }
            if (close) ImGui::CloseCurrentPopup();
            ImGui::EndCombo();
        }
        ImGui::PopFont();
    };
    const float fw = (iw - PX(8)) / 3;
    facet("##inst", "Instrument", v.instrumentTerms, m_filters.instrument, ix, fw);
    facet("##char", "Character", v.characterTerms, m_filters.character, ix + fw + PX(4), fw);
    facet("##genre", "Genre", v.genreTerms, m_filters.genre, ix + (fw + PX(4)) * 2, fw);
    cy += PX(30) + PX(6);

    // whose: everything, without what the user disliked, or only their favorites
    const bool signedIn = v.account == CloudSession::Account::SignedIn;
    if (signedIn)
    {
        const char* mine[] = {"All sounds", "No dislikes", "Favorites"};
        const int mc = Segmented("mine", mine, 3, m_filters.mine, ix, cy, iw, PX(26));
        if (mc >= 0 && mc != m_filters.mine)
        {
            m_filters.mine = mc;
            m_filters.q = m_query;
            m_plugin.Cloud().Search(m_filters, false);
        }
        cy += PX(26) + PX(6);
        if (!v.markError.empty())
        {
            TextClipped(m_fontSmall, ix, cy, iw - PX(24), kRedColor, v.markError);
            ImGui::SetCursorScreenPos(ImVec2(ix + iw - PX(20), cy - PX(2)));
            if (ImGui::SmallButton("x##markerr")) m_plugin.Cloud().ClearMarkError();
            cy += m_fontSmall->FontSize + PX(6);
        }
    }
    else if (m_filters.mine != 0 && v.account == CloudSession::Account::SignedOut)
        m_filters.mine = 0;

    // results
    const float listH = y + h - PX(10) - cy;
    Well(ix, cy, iw, listH, 6);
    ImGui::SetCursorScreenPos(ImVec2(ix + PX(2), cy + PX(2)));
    ImGui::BeginChild("##results", ImVec2(iw - PX(4), listH - PX(4)), ImGuiChildFlags_None);
    ImDrawList* cdl = ImGui::GetWindowDrawList();
    const float rowH = PX(46);
    const float rw = ImGui::GetContentRegionAvail().x;
    if (!v.searchError.empty()) ImGui::TextColored(Col4(kRedColor), "%s", v.searchError.c_str());
    if (v.searched && v.results.empty() && !v.searching)
        ImGui::TextDisabled(v.filters.mine == 2 && v.favorites.empty() ? "  No favorites yet: the heart on a sound saves it here." : "  Nothing found.");
    const int selPad = m_plugin.SelectedPad();
    for (size_t i = 0; i < v.results.size(); ++i)
    {
        const auto& a = v.results[i];
        ImGui::PushID(a.id.c_str());
        const ImVec2 rp = ImGui::GetCursorScreenPos();
        const bool selected = m_selectedResult == a.id;
        const bool previewing = v.previewId == a.id;
        const float marksW = signedIn ? PX(72) : 0; // heart, like, dislike
        ImGui::InvisibleButton("##row", ImVec2(rw - PX(34) - marksW, rowH));
        const bool hovered = ImGui::IsItemHovered();
        if (ImGui::IsItemClicked(ImGuiMouseButton_Left))
        {
            m_selectedResult = a.id;
            if (previewing)
                m_plugin.StopAudition();
            else
                m_plugin.Audition(a.id, a.previewMp3Url);
        }
        if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) AssignAsset(selPad, a);
        if (ImGui::BeginDragDropSource())
        {
            ImGui::SetDragDropPayload("SCB_ASSET", a.id.data(), a.id.size());
            // its file for other programs, made while the pointer is still over the plugin
            const CloudSession::ExportRequest rq = ExportFor(a);
            const std::string key = CloudSession::ExportKey(rq);
            if (key != m_dragOutKey)
            {
                m_dragOutKey = key;
                m_plugin.Cloud().RequestExport(rq);
            }
            ImGui::Text("%s", a.title.c_str());
            ImGui::TextDisabled("Drop on a pad, or out of the window into your DAW or a folder");
            bool ready = false;
            const std::string status = DragOutStatus(v, key, &ready);
            const auto e = v.exports.find(key);
            const bool failed = e != v.exports.end() && e->second.failed;
            ImGui::TextColored(Col4(failed ? kRedColor : ready ? kAccent : 0x8a9099), "%s", status.c_str());
            ImGui::EndDragDropSource();
        }
        ImGui::SetItemTooltip("Click to listen, double-click to put it on pad %s, or drag it onto a pad, or out into your DAW. Right-click for more.",
                              PadName(selPad).c_str());
        if (ImGui::BeginPopupContextItem("##resultmenu"))
        {
            m_selectedResult = a.id;
            ImGui::TextDisabled("%s", a.title.c_str());
            if (ImGui::Selectable("Open on sample.cloud")) platform::OpenUrl(CloudSession::SoundPageUrl(a.id).c_str());
            if (ImGui::Selectable("Copy the link")) ImGui::SetClipboardText(CloudSession::SoundPageUrl(a.id).c_str());
            if (ImGui::Selectable(("Put it on pad " + PadName(selPad)).c_str())) AssignAsset(selPad, a);
            if (signedIn)
            {
                const bool fav = v.favorites.count(a.id) > 0;
                if (ImGui::Selectable(fav ? "Take out of favorites" : "Add to favorites")) m_plugin.Cloud().SetFavorite(a.id, !fav);
            }
            ImGui::EndPopup();
        }
        if (selected || hovered)
            cdl->AddRectFilled(rp, ImVec2(rp.x + rw, rp.y + rowH), Col(selected ? 0x1f3344 : 0x1d2023), PX(4));
        // play / stop sign
        const ImVec2 c(rp.x + PX(16), rp.y + rowH * 0.5f);
        cdl->AddCircle(c, PX(10), Col(previewing && !v.previewLoading ? kAccent : 0x4a5057), 24, PX(1.5f));
        if (previewing && v.previewLoading) LoadingArc(cdl, c.x, c.y);
        if (previewing)
            cdl->AddRectFilled(ImVec2(c.x - PX(3.5f), c.y - PX(3.5f)), ImVec2(c.x + PX(3.5f), c.y + PX(3.5f)), Col(kAccent));
        else
            cdl->AddTriangleFilled(ImVec2(c.x - PX(3), c.y - PX(5)), ImVec2(c.x - PX(3), c.y + PX(5)), ImVec2(c.x + PX(5), c.y), Col(0xaab0b7));
        const float tx = rp.x + PX(34);
        const float tmax = rw - PX(34) - PX(40) - marksW;
        TextClipped(m_fontRegular, tx, rp.y + PX(5), tmax, kTextColor, a.title);
        std::string sub;
        auto add = [&](const std::string& s) {
            if (s.empty()) return;
            if (!sub.empty()) sub += "  ·  ";
            sub += s;
        };
        add(a.sampleType == "loop" ? "Loop" : a.sampleType == "one_shot" ? "One-shot" : "");
        if (a.bpm > 0) add(Fmt("%.0f BPM", a.bpm));
        add(a.key);
        add(Duration(a.durationMs));
        add(a.pack ? a.pack->title : a.publisherName);
        TextClipped(m_fontSmall, tx, rp.y + PX(25), tmax, kDimColor, sub);
        // favorite, like, dislike
        if (signedIn)
        {
            const bool fav = v.favorites.count(a.id) > 0, liked = v.liked.count(a.id) > 0, disliked = v.disliked.count(a.id) > 0;
            const float bs = PX(24), bx0 = rp.x + rw - PX(34) - marksW;
            const float by = rp.y + (rowH - bs) * 0.5f;
            auto mark = [&](const char* id, int k, bool on, uint32_t onCol, const char* tip) {
                ImGui::SetCursorScreenPos(ImVec2(bx0 + float(k) * bs, by));
                const bool click = ImGui::InvisibleButton(id, ImVec2(bs, bs));
                const bool hov = ImGui::IsItemHovered();
                if (hov) cdl->AddRectFilled(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), Col(0xffffff, 0.06f), PX(4));
                ImGui::SetItemTooltip("%s", tip);
                const ImVec2 c = (ImGui::GetItemRectMin() + ImGui::GetItemRectMax()) * 0.5f;
                const uint32_t col = on ? onCol : hov ? 0xc4c9ce : 0x6a7077;
                if (k == 0)
                    Heart(cdl, c, PX(15), Col(col), on);
                else
                    Thumb(cdl, ImVec2(c.x, c.y + (k == 1 ? -PX(0.5f) : PX(0.5f))), PX(14), Col(col), k == 1, on);
                return click;
            };
            if (mark("##fav", 0, fav, kFavoriteColor, fav ? "In your favorites: click to take it out" : "Add to your favorites"))
                m_plugin.Cloud().SetFavorite(a.id, !fav);
            if (mark("##like", 1, liked, kAccent, liked ? "You like it: click to take the like back" : "Like: a public vote, as on the site"))
                m_plugin.Cloud().SetVote(a.id, liked ? 0 : 1);
            if (mark("##dislike", 2, disliked, kRedColor,
                     disliked ? "You dislike it: click to take it back" : "Dislike: a public vote; \"No dislikes\" hides these"))
                m_plugin.Cloud().SetVote(a.id, disliked ? 0 : -1);
        }
        // to the selected pad
        ImGui::SetCursorScreenPos(ImVec2(rp.x + rw - PX(32), rp.y + PX(9)));
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0, 0));
        if (ImGui::Button("##to", ImVec2(PX(28), PX(28)))) AssignAsset(selPad, a);
        ImGui::PopStyleVar();
        {
            const ImVec2 bmin = ImGui::GetItemRectMin(), bmax = ImGui::GetItemRectMax();
            const ImVec2 bc = (bmin + bmax) * 0.5f;
            cdl->AddLine(ImVec2(bc.x - PX(6), bc.y), ImVec2(bc.x + PX(5), bc.y), Col(kTextColor), PX(1.6f));
            cdl->AddTriangleFilled(ImVec2(bc.x + PX(1), bc.y - PX(4)), ImVec2(bc.x + PX(1), bc.y + PX(4)), ImVec2(bc.x + PX(6), bc.y), Col(kTextColor));
        }
        ImGui::SetItemTooltip("Put it on pad %s", PadName(selPad).c_str());
        ImGui::SetCursorScreenPos(ImVec2(rp.x, rp.y + rowH + PX(2)));
        ImGui::PopID();
    }
    if (v.searching) ImGui::TextDisabled("  Searching...");
    else if (v.hasMore)
    {
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + PX(6));
        if (ImGui::Button("More", ImVec2(rw - PX(12), PX(28)))) m_plugin.Cloud().Search(m_filters, true);
    }
    ImGui::Dummy(ImVec2(1, PX(4)));
    ImGui::EndChild();
}

// =====================================================================================
// generating sounds
// =====================================================================================

namespace
{
const char* const kKeyTonics[] = {"C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B"};

/// Word wrap for a one-paragraph field (this ImGui's text boxes do not wrap): the spaces where lines
/// break become line breaks. The text keeps its length, so the cursor stays; what is sent has spaces
/// again. Returns whether anything changed.
bool WrapSpaces(char* buf, int len, float width)
{
    ImFont* font = ImGui::GetFont();
    const float size = ImGui::GetFontSize();
    bool changed = false;
    auto set = [&](int i, char c) {
        if (buf[i] != c) buf[i] = c, changed = true;
    };
    int lineStart = 0, lastSpace = -1;
    for (int i = 0; i <= len; ++i)
    {
        if (i < len && buf[i] != ' ' && buf[i] != '\n') continue;
        if (i < len) set(i, ' ');
        const float wd = font->CalcTextSizeA(size, FLT_MAX, 0.0f, buf + lineStart, buf + i).x;
        if (wd > width && lastSpace >= lineStart)
        {
            set(lastSpace, '\n');
            lineStart = lastSpace + 1;
        }
        lastSpace = i;
    }
    return changed;
}

int WrapCallback(ImGuiInputTextCallbackData* d)
{
    if (WrapSpaces(d->Buf, d->BufTextLen, *static_cast<const float*>(d->UserData))) d->BufDirty = true;
    return 0;
}

/// The lengths offered for a model that takes seconds: up to five within its range.
std::vector<float> GenSecondsOptions(const samplecloud::GenerationModel& m)
{
    std::vector<float> out;
    for (float s : {1.0f, 2.0f, 4.0f, 6.0f, 10.0f, 15.0f, 20.0f, 30.0f})
        if (s >= m.minSeconds - 1e-6 && s <= m.maxSeconds + 1e-6 && out.size() < 5) out.push_back(s);
    if (out.empty()) out.push_back(float(std::clamp(m.defaultSeconds, m.minSeconds, m.maxSeconds)));
    return out;
}

/// The offered length nearest to what is wanted (0: the model's default).
int GenSecondsPick(const std::vector<float>& options, float want)
{
    int best = 0;
    for (int i = 1; i < int(options.size()); ++i)
        if (std::fabs(options[size_t(i)] - want) < std::fabs(options[size_t(best)] - want)) best = i;
    return best;
}

std::string KeyLabel(int key) { return key < 0 ? std::string("Any key") : std::string(kKeyTonics[key % 12]) + (key >= 12 ? " minor" : " major"); }

std::string ReplaceAll(std::string s, const std::string& from, const std::string& to)
{
    for (size_t at = s.find(from); at != std::string::npos; at = s.find(from, at + to.size())) s.replace(at, from.size(), to);
    return s;
}

/// Starting points for what people put on pads; the prompt stays editable.
struct GenRecipe
{
    const char* name;
    const char* model;
    const char* prompt; ///< {note}: the note picked beside it
    float seconds;      ///< 0: the model's default
    int bars;           ///< loop models
    int note;           ///< -1: no note
    const char* lyrics;
    const char* params = nullptr; ///< the model's own parameters, JSON: {"delivery": "shout"}
};
const GenRecipe kGenRecipes[] = {
    {"bass note", "sa3-sfx", "Deep electric bass guitar, one sustained note {note}, clean, dry, no reverb", 2.0f, 0, 36, nullptr},
    {"808", "sa3-sfx", "808 sub bass hit, note {note}, long smooth decay, clean, no distortion", 2.5f, 0, 36, nullptr},
    {"pad chord", "sa3-sfx", "Warm analog synth pad chord, root note {note}, slow attack, lush, wide stereo, sustained", 6.0f, 0, 48, nullptr},
    {"vocal hook", "ace-vocal", "Soulful female R&B vocal hook, intimate, dry, no instruments", 10.0f, 0, -1, "Hold me close tonight\nOoh, don't let go"},
    {"sax lick", "ace-music", "Solo tenor saxophone lick, jazzy, expressive, dry, no accompaniment", 10.0f, 0, -1, nullptr},
    {"drum loop", "sa3-loop", "Dusty boom bap drum loop, punchy kick, crisp snare, swung hats", 0.0f, 2, -1, nullptr},
    {"MC shout", "tts-voice", "Big up the whole crew!", 0.0f, 0, -1, nullptr, R"({"voice": "marcus", "delivery": "shout"})"},
    {"whisper", "tts-voice", "Can you feel it?", 0.0f, 0, -1, nullptr, R"({"voice": "nadia", "delivery": "whisper"})"},
};
constexpr int kGenRecipeCount = int(sizeof kGenRecipes / sizeof kGenRecipes[0]);

/// Parameters the panel draws its own way (the prompt box, lyrics, tempo, key, length, seed);
/// anything else a model lists gets a field of its own (DrawGenParams).
bool GenFixedParam(const std::string& name)
{
    static const char* const fixed[] = {"prompt", "seconds", "bpm", "bars", "key", "time_signature", "lyrics", "seed"};
    for (const char* f : fixed)
        if (name == f) return true;
    return name.rfind("zones", 0) == 0; // instruments are for SampleCloud Player
}

/// Characters in UTF-8 text, as the server counts them (a Russian letter is one, not two bytes)
size_t Utf8Length(const std::string& s)
{
    size_t n = 0;
    for (unsigned char c : s) n += (c & 0xC0) != 0x80 ? 1 : 0;
    return n;
}

/// A value as a field shows it
std::string GenValueText(const samplecloud::GenerationParam& p, const nlohmann::json& value)
{
    if (value.is_null()) return p.type == "number" ? "auto" : "";
    if (value.is_string())
    {
        const std::string s = value.get<std::string>();
        if (const auto* o = p.Option(s)) return o->label;
        return s;
    }
    if (value.is_boolean()) return value.get<bool>() ? "on" : "off";
    if (value.is_number()) return Fmt("%g", value.get<double>()) + (p.unit.empty() || p.unit == "midi" ? "" : " " + p.unit);
    return value.dump();
}

const samplecloud::GenerationModel* FindModel(const CloudSession::View& v, const std::string& id)
{
    for (const auto& m : v.genModels)
        if (m.id == id) return &m;
    return v.genModels.empty() || !id.empty() ? nullptr : &v.genModels.front();
}

std::string GenStatus(const samplecloud::Generation& g)
{
    if (g.status == "queued") return g.queuePosition > 0 ? "#" + std::to_string(g.queuePosition) + " in the queue" : "queued";
    if (g.status == "running")
    {
        if (g.typicalMs > 0 && g.elapsedMs >= 0)
            return "generating " + std::to_string(std::clamp(int(g.elapsedMs * 100 / g.typicalMs), 1, 99)) + "%";
        return "generating...";
    }
    if (g.status == "failed") return g.error.empty() ? "failed" : "failed: " + g.error;
    if (g.status == "expired") return "expired";
    return {};
}
} // namespace

int EditorUi::GenBpm() const { return int(std::lround(std::clamp(m_plugin.EffectiveBpm(), 40.0, 220.0))); }

void EditorUi::ApplyGenRecipe(int recipe)
{
    if (recipe < 0 || recipe >= kGenRecipeCount) return;
    const GenRecipe& r = kGenRecipes[recipe];
    m_genRecipe = recipe;
    m_genModel = r.model;
    std::snprintf(m_genPrompt, sizeof m_genPrompt, "%s", r.prompt);
    m_genSeconds = r.seconds;
    if (r.bars > 0) m_genBars = r.bars;
    if (r.note >= 0) m_genNote = r.note;
    if (r.lyrics) std::snprintf(m_genLyrics, sizeof m_genLyrics, "%s", r.lyrics);
    if (r.params)
    {
        const nlohmann::json values = nlohmann::json::parse(r.params, nullptr, false);
        if (values.is_object())
            for (const auto& [name, value] : values.items()) m_genValues[r.model][name] = value;
    }
}

nlohmann::json EditorUi::GenValue(const samplecloud::GenerationModel& model, const samplecloud::GenerationParam& p) const
{
    if (const auto m = m_genValues.find(model.id); m != m_genValues.end())
        if (const auto it = m->second.find(p.name); it != m->second.end())
        {
            // a choice the server no longer offers (a voice taken away): its default
            if (p.type != "choice" || (it->second.is_string() && p.Option(it->second.get<std::string>()))) return it->second;
        }
    return p.defaultValue;
}

void EditorUi::DrawGenParams(const CloudSession::View& v, const samplecloud::GenerationModel& model, float x, float& cy, float w)
{
    std::vector<const samplecloud::GenerationParam*> own;
    for (const auto& p : model.params)
        if (!GenFixedParam(p.name)) own.push_back(&p);
    if (own.empty()) return;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float rowH = PX(26), gap = PX(4);
    // up to three on a row
    const int perRow = std::min(3, int(own.size()));
    const float cw = (w - gap * float(perRow - 1)) / float(perRow);
    for (size_t i = 0; i < own.size(); ++i)
    {
        const auto& p = *own[i];
        const float cx = x + float(int(i) % perRow) * (cw + gap);
        if (i > 0 && int(i) % perRow == 0) cy += rowH + gap;
        ImGui::PushID(p.name.c_str());
        nlohmann::json value = GenValue(model, p);
        auto set = [&](nlohmann::json nv) { m_genValues[model.id][p.name] = std::move(nv); };
        const std::string tip = p.description.empty() ? p.label : p.label + ": " + p.description;
        ImGui::SetCursorScreenPos(ImVec2(cx, cy));
        if (p.type == "choice")
        {
            const std::string cur = value.is_string() ? value.get<std::string>() : std::string();
            const auto* curOpt = p.Option(cur);
            // a voice can be listened to: a play button at the right of its field
            const bool previews = curOpt && !curOpt->previewUrl.empty();
            const float playW = previews ? rowH : 0;
            ImGui::SetNextItemWidth(cw - playW - (previews ? PX(2) : 0));
            const std::string shown = curOpt ? curOpt->label : cur.empty() ? p.label : cur;
            if (ImGui::BeginCombo("##choice", shown.c_str(), ImGuiComboFlags_HeightLarge))
            {
                for (const auto& o : p.options)
                {
                    if (ImGui::Selectable(o.label.c_str(), o.value == cur)) set(o.value);
                    if (!o.description.empty()) ImGui::SetItemTooltip("%s", o.description.c_str());
                }
                ImGui::EndCombo();
            }
            ImGui::SetItemTooltip("%s", (curOpt && !curOpt->description.empty() ? p.label + ": " + curOpt->label + ", " + curOpt->description : tip).c_str());
            if (previews)
            {
                // the clip's file name is its id in the preview cache ("marcus-52f53169")
                std::string id = curOpt->previewUrl.substr(curOpt->previewUrl.find_last_of('/') + 1);
                id = "param-" + id.substr(0, id.find('.'));
                const float bx = cx + cw - playW;
                ImGui::SetCursorScreenPos(ImVec2(bx, cy));
                const bool playing = v.previewId == id;
                if (ImGui::InvisibleButton("##listen", ImVec2(playW, rowH)))
                {
                    if (playing)
                        m_plugin.StopAudition();
                    else
                        m_plugin.Audition(id, curOpt->previewUrl);
                }
                const bool hov = ImGui::IsItemHovered();
                ImGui::SetItemTooltip("Listen to %s", curOpt->label.c_str());
                const ImVec2 c(bx + playW * 0.5f, cy + rowH * 0.5f);
                dl->AddCircle(c, PX(9), Col(playing && !v.previewLoading ? kAccent : hov ? 0x6c727a : 0x4a5057), 24, PX(1.5f));
                if (playing && v.previewLoading) LoadingArc(dl, c.x, c.y);
                if (playing)
                    dl->AddRectFilled(ImVec2(c.x - PX(3), c.y - PX(3)), ImVec2(c.x + PX(3), c.y + PX(3)), Col(kAccent));
                else
                    dl->AddTriangleFilled(ImVec2(c.x - PX(2.5f), c.y - PX(4.5f)), ImVec2(c.x - PX(2.5f), c.y + PX(4.5f)), ImVec2(c.x + PX(4.5f), c.y),
                                          Col(hov ? kTextColor : 0xaab0b7));
            }
        }
        else if (p.type == "toggle")
        {
            bool on = value.is_boolean() && value.get<bool>();
            if (ImGui::Checkbox(p.label.c_str(), &on)) set(on);
            ImGui::SetItemTooltip("%s", tip.c_str());
        }
        else if (p.type == "number")
        {
            const double lo = p.min.value_or(0), hi = p.max.value_or(lo + 100);
            const bool whole = p.step && std::fabs(*p.step - std::round(*p.step)) < 1e-9;
            float f = float(value.is_number() ? value.get<double>() : lo);
            ImGui::SetNextItemWidth(cw);
            const std::string fmt = p.label + ": " + (value.is_null() ? std::string("auto") : whole ? "%.0f" : "%.2f") + (p.unit.empty() || p.unit == "midi" ? "" : " " + p.unit);
            if (ImGui::DragFloat("##num", &f, float(p.step.value_or((hi - lo) / 100)), float(lo), float(hi), fmt.c_str(), ImGuiSliderFlags_AlwaysClamp))
                set(whole ? nlohmann::json(std::llround(f)) : nlohmann::json(double(f)));
            if (!p.required && !value.is_null() && ImGui::IsItemClicked(ImGuiMouseButton_Right)) set(nullptr);
            ImGui::SetItemTooltip("%s%s", tip.c_str(), p.required ? "" : "\nRight-click: back to auto");
        }
        else // text, and a type this version doesn't know
        {
            char buf[256] = {};
            const std::string s = value.is_string() ? value.get<std::string>() : value.is_null() ? std::string() : value.dump();
            std::snprintf(buf, sizeof buf, "%s", s.c_str());
            ImGui::SetNextItemWidth(cw);
            if (ImGui::InputTextWithHint("##text", p.label.c_str(), buf, sizeof buf))
            {
                if (p.type == "text" || p.type.empty())
                    set(std::string(buf));
                else // unknown: JSON if it reads as JSON, else a string
                {
                    nlohmann::json j = nlohmann::json::parse(buf, nullptr, false);
                    set(j.is_discarded() ? nlohmann::json(std::string(buf)) : j);
                }
            }
            ImGui::SetItemTooltip("%s", tip.c_str());
        }
        ImGui::PopID();
    }
    cy += rowH + gap;
}

void EditorUi::DrawGenerate(const CloudSession::View& v, float x, float y, float w, float h)
{
    ImDrawList* dl = ImGui::GetWindowDrawList();
    CloudSession& cloud = m_plugin.Cloud();
    const bool signedIn = v.account == CloudSession::Account::SignedIn;
    float cy = y;
    const float bottom = y + h;

    if (v.genModels.empty() && !v.genModelsLoading && v.genModelsError.empty()) cloud.LoadGenerationModels();
    if (signedIn && !v.genNeedsScope && !v.genListLoaded && !v.genListLoading) cloud.LoadGenerations();

    // not signed in, or signed in before generating was asked for (development aid: a screenshot of the panel without that)
    static const bool layoutOnly = std::getenv("SCBEATS_EDITOR_GEN_LAYOUT") != nullptr;
    if ((!signedIn || v.genNeedsScope) && !layoutOnly)
    {
        if (v.account == CloudSession::Account::SigningIn) return; // the code card is above
        TextClipped(m_fontSmall, x, cy, w, kDimColor,
                    v.genNeedsScope ? "Sign in again to allow this plugin to generate sounds." : "Generating is free with a sample.cloud account,");
        cy += m_fontSmall->FontSize + PX(2);
        TextClipped(m_fontSmall, x, cy, w, kDimColor, v.genNeedsScope ? "Your session stays; it only gets one more permission." : "within a daily limit.");
        cy += m_fontSmall->FontSize + PX(8);
        if (Button("gensignin", v.genNeedsScope ? "Sign in again" : "Sign in", x, cy, PX(140), PX(28), true)) cloud.SignIn();
        return;
    }

    // the model
    const samplecloud::GenerationModel* model = FindModel(v, m_genModel);
    ImGui::PushFont(m_fontSmall);
    ImGui::SetCursorScreenPos(ImVec2(x, cy));
    ImGui::SetNextItemWidth(w);
    const std::string modelLabel = model ? model->label + "  (" + model->name + ")" : v.genModelsLoading ? "Loading models..." : "Pick a model";
    if (ImGui::BeginCombo("##genmodel", modelLabel.c_str(), ImGuiComboFlags_HeightLarge))
    {
        for (const auto& m : v.genModels)
        {
            if (m.instrument) continue;
            if (ImGui::Selectable((m.label + "  (" + m.name + ")").c_str(), model && model->id == m.id))
            {
                m_genModel = m.id;
                m_genSeconds = 0;
                m_genRecipe = -1;
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s\nLicense: %s. %s", m.description.c_str(), m.licenseName.c_str(), m.licenseNote.c_str());
        }
        ImGui::EndCombo();
    }
    cy += PX(28) + PX(4);
    if (!v.genModelsError.empty())
    {
        TextClipped(m_fontSmall, x, cy, w, kRedColor, "Models: " + v.genModelsError);
        cy += m_fontSmall->FontSize + PX(4);
    }

    // the prompt (and the lyrics), in the regular size: what is typed should be easy to read
    ImGui::PushFont(m_fontRegular);
    const float promptH = PX(66), lyricsH = PX(52);
    ImGui::SetCursorScreenPos(ImVec2(x, cy));
    {
        const ImGuiStyle& st = ImGui::GetStyle();
        float wrapW = w - st.FramePadding.x * 2 - st.ScrollbarSize - PX(2);
        WrapSpaces(m_genPrompt, int(std::strlen(m_genPrompt)), wrapW); // text put in from outside
        if (ImGui::InputTextMultiline("##genprompt", m_genPrompt, sizeof m_genPrompt, ImVec2(w, promptH),
                                      ImGuiInputTextFlags_CallbackEdit | ImGuiInputTextFlags_CallbackAlways, WrapCallback, &wrapW))
            m_genRecipe = -1;
    }
    const samplecloud::GenerationParam* promptParam = model ? model->Param("prompt") : nullptr;
    if (m_genPrompt[0] == 0)
    {
        // "Text to say, e.g. Big up the whole crew!" where the model names its prompt
        std::string hint = model && !model->examples.empty() ? "e.g. " + model->examples.front() : "Describe any sound you want, in English";
        if (promptParam && !promptParam->label.empty() && model && !model->examples.empty()) hint = promptParam->label + ", " + hint;
        TextClipped(m_fontRegular, x + PX(8), cy + PX(5), w - PX(16), kDimColor, hint);
    }
    cy += promptH + PX(4);
    if (model && model->Takes("lyrics"))
    {
        ImGui::SetCursorScreenPos(ImVec2(x, cy));
        ImGui::InputTextMultiline("##genlyrics", m_genLyrics, sizeof m_genLyrics, ImVec2(w, lyricsH));
        if (m_genLyrics[0] == 0)
            dl->AddText(m_fontRegular, m_fontRegular->FontSize, ImVec2(x + PX(8), cy + PX(5)), Col(kDimColor), "Lyrics");
        cy += lyricsH + PX(4);
    }
    ImGui::PopFont();

    // ideas: hints that fill in the prompt (and pick a model that suits them); anything else goes too
    {
        ImFont* f = m_fontSmall;
        const float chipH = f->FontSize + PX(6);
        float cx = x;
        dl->AddText(f, f->FontSize, ImVec2(cx, cy + PX(3)), Col(kDimColor), "Ideas:");
        cx += TextWidth(f, "Ideas:") + PX(6);
        auto chip = [&](const char* id, const char* label, bool on) {
            const float cw = TextWidth(f, label) + PX(12);
            if (cx + cw > x + w)
            {
                cx = x;
                cy += chipH + PX(4);
            }
            ImGui::SetCursorScreenPos(ImVec2(cx, cy));
            const bool clicked = ImGui::InvisibleButton(id, ImVec2(cw, chipH));
            const bool hov = ImGui::IsItemHovered();
            dl->AddRect(ImVec2(cx, cy), ImVec2(cx + cw, cy + chipH), Col(on ? kAccent : hov ? 0x6c727a : 0x3a3f45, on ? 0.7f : 1.0f), chipH * 0.5f);
            dl->AddText(f, f->FontSize, ImVec2(cx + PX(6), cy + PX(3)), Col(on ? kAccent : hov ? kTextColor : 0xaab0b7), label);
            cx += cw + PX(4);
            return clicked;
        };
        for (int i = 0; i < kGenRecipeCount; ++i)
        {
            // one for a model the server doesn't offer (the Voice model before it is turned on)
            if (!v.genModels.empty() && !FindModel(v, kGenRecipes[i].model)) continue;
            ImGui::PushID(i);
            if (chip("##idea", kGenRecipes[i].name, m_genRecipe == i)) ApplyGenRecipe(i);
            ImGui::SetItemTooltip("%s", kGenRecipes[i].prompt);
            ImGui::PopID();
        }
        if (model && !model->examples.empty())
        {
            if (chip("##more", "more...", false)) ImGui::OpenPopup("##examples");
            ImGui::SetItemTooltip("Prompts that work well with %s", model->label.c_str());
            if (ImGui::BeginPopup("##examples"))
            {
                for (size_t i = 0; i < model->examples.size(); ++i)
                {
                    ImGui::PushID(int(i));
                    if (ImGui::Selectable(model->examples[i].c_str()))
                    {
                        std::snprintf(m_genPrompt, sizeof m_genPrompt, "%s", model->examples[i].c_str());
                        m_genRecipe = -1;
                    }
                    ImGui::PopID();
                }
                ImGui::EndPopup();
            }
        }
        cy += chipH + PX(6);
    }

    // the model's own parameters (the Voice model's voice, delivery and language)
    if (model) DrawGenParams(v, *model, x, cy, w);

    // its settings, on one row
    const bool loopModel = model && (model->loop || (!model->params.empty() && model->Takes("bars")));
    const bool takesSeconds = model && !loopModel && model->Takes("seconds");
    if (model && (std::strstr(m_genPrompt, "{note}") || model->Takes("bpm") || model->Takes("key") || loopModel || takesSeconds))
    {
        const bool hasNote = std::strstr(m_genPrompt, "{note}") != nullptr;
        const bool tempo = model->Takes("bpm");
        const bool key = model->Takes("key");
        const bool length = loopModel || takesSeconds;
        const int cells = std::max(1, (hasNote ? 1 : 0) + (tempo ? 1 : 0) + (key ? 1 : 0) + (length ? 1 : 0));
        const float cw = (w - PX(4) * float(cells - 1)) / float(cells);
        float cx = x;
        if (hasNote)
        {
            ImGui::SetCursorScreenPos(ImVec2(cx, cy));
            ImGui::SetNextItemWidth(cw);
            if (ImGui::BeginCombo("##gennote", ("Note " + NoteName(m_genNote)).c_str(), ImGuiComboFlags_HeightLarge))
            {
                for (int n = 24; n <= 84; ++n)
                    if (ImGui::Selectable(NoteName(n).c_str(), n == m_genNote)) m_genNote = n;
                ImGui::EndCombo();
            }
            ImGui::SetItemTooltip("{note} in the prompt becomes this note");
            cx += cw + PX(4);
        }
        if (tempo)
        {
            // the plugin's tempo (the host's, or the kit's BPM at the top): sounds come at the tempo they play at
            const std::string bpm = std::to_string(GenBpm()) + " BPM";
            Well(cx, cy, cw, PX(26), 4);
            dl->AddText(m_fontSmall, m_fontSmall->FontSize, ImVec2(cx + (cw - TextWidth(m_fontSmall, bpm.c_str())) * 0.5f, cy + (PX(26) - m_fontSmall->FontSize) * 0.5f),
                        Col(kLcdText), bpm.c_str());
            ImGui::SetCursorScreenPos(ImVec2(cx, cy));
            ImGui::InvisibleButton("##genbpm", ImVec2(cw, PX(26)));
            ImGui::SetItemTooltip("The tempo of the plugin (Host, or the BPM at the top); change it there");
            cx += cw + PX(4);
        }
        if (key)
        {
            ImGui::SetCursorScreenPos(ImVec2(cx, cy));
            ImGui::SetNextItemWidth(cw);
            if (ImGui::BeginCombo("##genkey", KeyLabel(m_genKey).c_str(), ImGuiComboFlags_HeightLarge))
            {
                for (int k = -1; k < 24; ++k)
                    if (ImGui::Selectable(KeyLabel(k).c_str(), k == m_genKey)) m_genKey = k;
                ImGui::EndCombo();
            }
            cx += cw + PX(4);
        }
        ImGui::SetCursorScreenPos(ImVec2(cx, cy));
        ImGui::SetNextItemWidth(x + w - cx);
        if (loopModel)
        {
            static const int bars[] = {1, 2, 4};
            static const char* const labels[] = {"1 bar", "2 bars", "4 bars"};
            int cur = 1;
            for (int b = 0; b < 3; ++b)
                if (bars[b] == m_genBars) cur = b;
            const int pick = Segmented("genbars", labels, 3, cur, cx, cy, x + w - cx, PX(26));
            if (pick >= 0) m_genBars = bars[pick];
        }
        else if (takesSeconds)
        {
            const std::vector<float> opts = GenSecondsOptions(*model);
            std::vector<std::string> names;
            for (float o : opts) names.push_back(Fmt("%g s", double(o)));
            std::vector<const char*> labels;
            for (const auto& n : names) labels.push_back(n.c_str());
            const int cur = GenSecondsPick(opts, m_genSeconds > 0 ? m_genSeconds : float(model->defaultSeconds));
            const int pick = Segmented("gensec", labels.data(), int(labels.size()), cur, cx, cy, x + w - cx, PX(26));
            if (pick >= 0) m_genSeconds = opts[size_t(pick)];
        }
        cy += PX(28) + PX(4);
    }

    ImGui::PopFont();

    // generate
    {
        const char* counts[] = {"x1", "x2", "x3"};
        const int c = Segmented("gencount", counts, 3, m_genCount - 1, x, cy, PX(96), PX(30));
        if (c >= 0) m_genCount = c + 1;
        if (ImGui::IsMouseHoveringRect(ImVec2(x, cy), ImVec2(x + PX(96), cy + PX(30))))
            ImGui::SetTooltip("How many takes one Generate makes: x3 makes three different sounds from the same prompt.\n"
                              "Each take counts as one generation of the day.");
        const std::string prompt = ReplaceAll(ReplaceAll(m_genPrompt, "\n", " "), "{note}", NoteName(m_genNote));
        const bool lyricsOk = !(model && model->Takes("lyrics")) || m_genLyrics[0] != 0;
        const bool room = v.genUsage.maxPending <= 0 || v.genUsage.pending + m_genCount <= v.genUsage.maxPending;
        // the prompt's length as the model takes it (the Voice model: 1..200 characters)
        const size_t minPrompt = promptParam && promptParam->minLength > 0 ? size_t(promptParam->minLength) : 3;
        const size_t maxPrompt = promptParam && promptParam->maxLength > 0 ? size_t(promptParam->maxLength) : 300;
        // the model's own parameters: a required one must have a value
        nlohmann::json extra = nlohmann::json::object();
        std::string missing;
        if (model)
            for (const auto& p : model->params)
            {
                if (GenFixedParam(p.name)) continue;
                const nlohmann::json value = GenValue(*model, p);
                const bool empty = value.is_null() || (value.is_string() && value.get<std::string>().empty());
                if (!empty)
                    extra[p.name] = value;
                else if (p.required && missing.empty())
                    missing = p.label;
            }
        const size_t promptChars = Utf8Length(prompt);
        const bool tooLong = promptChars > maxPrompt;
        const bool can = model && promptChars >= minPrompt && !tooLong && lyricsOk && missing.empty() && !v.genStarting && room;
        if (Button("generate", v.genStarting ? "Starting..." : "Generate", x + PX(102), cy, w - PX(102), PX(30), true, can))
        {
            for (int i = 0; i < m_genCount; ++i)
            {
                samplecloud::GenerationRequest rq;
                rq.model = model->id;
                rq.prompt = prompt;
                if (loopModel)
                    rq.bars = m_genBars;
                else
                {
                    const std::vector<float> opts = GenSecondsOptions(*model);
                    rq.seconds = opts[size_t(GenSecondsPick(opts, m_genSeconds > 0 ? m_genSeconds : float(model->defaultSeconds)))];
                }
                if (model->Takes("bpm")) rq.bpm = GenBpm();
                if (model->Takes("key") && m_genKey >= 0)
                {
                    rq.keyTonic = kKeyTonics[m_genKey % 12];
                    rq.keyScale = m_genKey >= 12 ? "minor" : "major";
                }
                if (model->Takes("lyrics")) rq.lyrics = m_genLyrics;
                rq.extra = extra;
                cloud.Generate(rq);
            }
        }
        if (!room)
            ImGui::SetItemTooltip("%d are being made; wait for one to finish", v.genUsage.pending);
        else if (tooLong)
            ImGui::SetItemTooltip("%s takes up to %d characters; this is %d", model->label.c_str(), int(maxPrompt), int(promptChars));
        else if (!missing.empty())
            ImGui::SetItemTooltip("Pick the %s first", missing.c_str());
        cy += PX(30) + PX(6);
    }

    // limits, what happened
    {
        std::string info;
        if (v.genUsage.dailyLimit > 0) info = std::to_string(v.genUsage.usedToday) + " of " + std::to_string(v.genUsage.dailyLimit) + " today";
        if (v.genUsage.pending > 0) info += (info.empty() ? "" : "  ·  ") + std::to_string(v.genUsage.pending) + " in the works";
        if (!v.genError.empty())
            TextClipped(m_fontSmall, x, cy, w, kRedColor, v.genError);
        else
            TextClipped(m_fontSmall, x, cy, w, kDimColor, info);
        cy += m_fontSmall->FontSize + PX(6);
    }

    // the results
    const float listH = bottom - cy;
    if (listH < PX(40)) return;
    Well(x, cy, w, listH, 6);
    ImGui::SetCursorScreenPos(ImVec2(x + PX(2), cy + PX(2)));
    ImGui::BeginChild("##generations", ImVec2(w - PX(4), listH - PX(4)), ImGuiChildFlags_None);
    ImDrawList* cdl = ImGui::GetWindowDrawList();
    const float rowH = PX(46);
    const float rw = ImGui::GetContentRegionAvail().x;
    const int selPad = m_plugin.SelectedPad();
    if (v.genListLoading && v.generations.empty()) ImGui::TextDisabled("  Loading your sounds...");
    else if (v.generations.empty()) ImGui::TextDisabled("  Nothing yet: pick a starting point or describe a sound.");
    for (const auto& g : v.generations)
    {
        if (!g.zones.empty()) continue; // instruments are for SampleCloud Player
        ImGui::PushID(g.id.c_str());
        const ImVec2 rp = ImGui::GetCursorScreenPos();
        const bool done = g.Done() && !g.audioUrl.empty();
        const bool selected = m_selectedGen == g.id;
        const bool previewing = v.previewId == g.id;
        ImGui::InvisibleButton("##row", ImVec2(rw - PX(34), rowH));
        const bool hovered = ImGui::IsItemHovered();
        if (ImGui::IsItemClicked(ImGuiMouseButton_Left))
        {
            m_selectedGen = g.id;
            if (previewing)
                m_plugin.StopAudition();
            else if (done)
                m_plugin.Audition(g.id, g.audioUrl);
        }
        if (done && hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) cloud.UseGeneration(g.id, selPad);
        if (done && ImGui::BeginDragDropSource())
        {
            ImGui::SetDragDropPayload("SCB_GEN", g.id.data(), g.id.size());
            ImGui::Text("%s", g.prompt.c_str());
            ImGui::TextDisabled("Drop on a pad");
            ImGui::EndDragDropSource();
        }
        if (ImGui::BeginPopupContextItem("##genmenu"))
        {
            if (done && ImGui::Selectable(("Put on pad " + PadName(selPad)).c_str())) cloud.UseGeneration(g.id, selPad);
            // packs stay on the site: the sound's page has Add to pack
            const std::string own = g.assetId.empty() ? g.privateAssetId : g.assetId;
            if (done && !own.empty() && ImGui::Selectable("Add to a pack on sample.cloud...")) platform::OpenUrl(CloudSession::SoundPageUrl(own).c_str());
            if (!g.prompt.empty() && ImGui::Selectable("Use this prompt"))
            {
                std::snprintf(m_genPrompt, sizeof m_genPrompt, "%s", g.prompt.c_str());
                // and the model's own choices it was made with (its voice, delivery, language)
                if (const auto* gm = FindModel(v, g.model); gm && g.raw.contains("params") && g.raw["params"].is_object())
                {
                    m_genModel = gm->id;
                    m_genRecipe = -1;
                    for (const auto& p : gm->params)
                        if (!GenFixedParam(p.name) && g.raw["params"].contains(p.name)) m_genValues[gm->id][p.name] = g.raw["params"][p.name];
                }
            }
            ImGui::Separator();
            if (ImGui::Selectable("Delete")) cloud.DeleteGeneration(g.id);
            ImGui::EndPopup();
        }
        if (done) ImGui::SetItemTooltip("Click to listen, double-click to put it on pad %s, drag it onto a pad; right-click for more.", PadName(selPad).c_str());
        if (selected || hovered) cdl->AddRectFilled(rp, ImVec2(rp.x + rw, rp.y + rowH), Col(selected ? 0x1f3344 : 0x1d2023), PX(4));
        // play / stop, or a spinner while it is made
        const ImVec2 c(rp.x + PX(16), rp.y + rowH * 0.5f);
        if (g.Pending())
        {
            const float t = float(ImGui::GetTime()) * 4.0f;
            cdl->PathArcTo(c, PX(9), t, t + 4.2f, 20);
            cdl->PathStroke(Col(kAccent), 0, PX(2));
        }
        else
        {
            cdl->AddCircle(c, PX(10), Col(previewing && !v.previewLoading ? kAccent : done ? 0x4a5057 : 0x5a3a3a), 24, PX(1.5f));
            if (previewing && v.previewLoading) LoadingArc(cdl, c.x, c.y);
            if (previewing)
                cdl->AddRectFilled(ImVec2(c.x - PX(3.5f), c.y - PX(3.5f)), ImVec2(c.x + PX(3.5f), c.y + PX(3.5f)), Col(kAccent));
            else if (done)
                cdl->AddTriangleFilled(ImVec2(c.x - PX(3), c.y - PX(5)), ImVec2(c.x - PX(3), c.y + PX(5)), ImVec2(c.x + PX(5), c.y), Col(0xaab0b7));
        }
        const float tx = rp.x + PX(34);
        const float tmax = rw - PX(34) - PX(40);
        TextClipped(m_fontRegular, tx, rp.y + PX(5), tmax, done ? kTextColor : 0xa7adb4, g.prompt);
        std::string sub = g.modelLabel;
        auto add = [&](const std::string& s) {
            if (s.empty()) return;
            if (!sub.empty()) sub += "  ·  ";
            sub += s;
        };
        // the model's own choices it was made with: "Marcus, Shout"
        if (const auto* gm = FindModel(v, g.model); gm && g.raw.contains("params") && g.raw["params"].is_object())
        {
            std::string own;
            for (const auto& p : gm->params)
            {
                if (GenFixedParam(p.name) || p.type != "choice" || !g.raw["params"].contains(p.name)) continue;
                const std::string text = GenValueText(p, g.raw["params"][p.name]);
                if (!text.empty()) own += (own.empty() ? "" : ", ") + text;
            }
            add(own);
        }
        if (done)
        {
            if (g.bars > 0) add(std::to_string(g.bpm) + " BPM, " + std::to_string(g.bars) + (g.bars == 1 ? " bar" : " bars"));
            add(Duration(g.durationMs));
            if (v.genFetchingId == g.id) add("getting it...");
        }
        else
            add(GenStatus(g));
        TextClipped(m_fontSmall, tx, rp.y + PX(25), tmax, g.status == "failed" ? kWarnColor : kDimColor, sub);
        if (done)
        {
            // to the selected pad
            ImGui::SetCursorScreenPos(ImVec2(rp.x + rw - PX(32), rp.y + PX(9)));
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0, 0));
            if (ImGui::Button("##to", ImVec2(PX(28), PX(28)))) cloud.UseGeneration(g.id, selPad);
            ImGui::PopStyleVar();
            const ImVec2 bmin = ImGui::GetItemRectMin(), bmax = ImGui::GetItemRectMax();
            const ImVec2 bc = (bmin + bmax) * 0.5f;
            cdl->AddLine(ImVec2(bc.x - PX(6), bc.y), ImVec2(bc.x + PX(5), bc.y), Col(kTextColor), PX(1.6f));
            cdl->AddTriangleFilled(ImVec2(bc.x + PX(1), bc.y - PX(4)), ImVec2(bc.x + PX(1), bc.y + PX(4)), ImVec2(bc.x + PX(6), bc.y), Col(kTextColor));
            ImGui::SetItemTooltip("Put it on pad %s", PadName(selPad).c_str());
        }
        ImGui::SetCursorScreenPos(ImVec2(rp.x, rp.y + rowH + PX(2)));
        ImGui::PopID();
    }
    ImGui::Dummy(ImVec2(1, PX(4)));
    ImGui::EndChild();
}

// =====================================================================================
// the effects
// =====================================================================================

void EditorUi::DrawFxView(float x, float y, float w, float h)
{
    const float gap = PX(10);
    const float cw = (w - gap * 3) / 4, ch = (h - gap) / 2;
    for (int s = 0; s < 4; ++s) DrawSlotCard(s, x + float(s) * (cw + gap), y, cw, ch);
    DrawSlotCard(kMasterSlot, x, y + ch + gap, cw, ch);
    DrawDelayCard(x + cw + gap, y + ch + gap, cw, ch);
    DrawReverbCard(x + (cw + gap) * 2, y + ch + gap, cw, ch);
    DrawCompCard(x + (cw + gap) * 3, y + ch + gap, cw, ch);
}

void EditorUi::DrawSlotCard(int slot, float x, float y, float w, float h)
{
    Chassis(x, y, w, h);
    const float m = PX(10);
    const float ix = x + m, iw = w - m * 2;
    float cy = y + PX(9);
    Engrave(ix, cy, kSlotTitles[slot]);
    cy += m_fontLabel->FontSize + PX(5);
    const FxType type = FxType(std::clamp(int(m_plugin.ParamValue(SlotTypeParam(slot)) + 0.5), 0, int(FxType::Count) - 1));
    char id[16];
    std::snprintf(id, sizeof id, "fxtype%d", slot);
    const int sel = Segmented(id, kFxNames, 4, int(type), ix, cy, iw, PX(26));
    if (sel >= 0 && sel != int(type))
    {
        m_plugin.ChangeParamFromUi(SlotTypeParam(slot), sel);
        // each effect starts from its own defaults
        for (int k = 0; k < 4; ++k) m_plugin.ChangeParamFromUi(SlotKnobParam(slot, k), FxKnobs(FxType(sel))[size_t(k)].def);
    }
    cy += PX(26) + PX(8);
    const float kd = PX(34);
    const float knobsH = KnobCellHeight(kd);
    const float vizH = y + h - m - knobsH - PX(6) - cy;
    DrawSlotViz(slot, type, ix, cy, iw, vizH);
    cy += vizH + PX(6);
    if (type == FxType::Off) return;
    const auto& knobs = FxKnobs(type);
    int count = 0;
    for (const auto& k : knobs) count += k.name && *k.name ? 1 : 0;
    const float kw = iw / float(std::max(count, 1));
    int col = 0;
    for (int k = 0; k < 4; ++k)
    {
        if (!knobs[size_t(k)].name || !*knobs[size_t(k)].name) continue;
        const clap_id pid = SlotKnobParam(slot, k);
        std::string label = knobs[size_t(k)].name;
        for (auto& c : label) c = char(std::toupper(static_cast<unsigned char>(c)));
        ParamKnob(pid, label.c_str(), ix + kw * float(col), cy, kw, kd, FxKnobText(type, k, float(m_plugin.ParamValue(pid))));
        ++col;
    }
}

void EditorUi::DrawSlotViz(int slot, FxType type, float x, float y, float w, float h)
{
    ImDrawList* dl = ImGui::GetWindowDrawList();
    GradRect(dl, ImVec2(x, y), ImVec2(x + w, y + h), kLcdTop, kLcdBottom, PX(6));
    dl->AddRect(ImVec2(x, y), ImVec2(x + w, y + h), Col(0x000000, 0.9f), PX(6));
    if (h < PX(10)) return;
    dl->PushClipRect(ImVec2(x + 1, y + 1), ImVec2(x + w - 1, y + h - 1), true);
    const float m = PX(8);
    const ImVec2 a(x + m, y + m), b(x + w - m, y + h - m);
    const float vw = b.x - a.x, vh = b.y - a.y, mid = (a.y + b.y) * 0.5f;
    auto knob = [&](int k) { return float(m_plugin.ParamValue(SlotKnobParam(slot, k))); };
    FxSlot& fx = m_plugin.GetEngine().Slot(slot);
    const float level = std::clamp(fx.inputPeak.load(std::memory_order_relaxed), 0.0f, 1.0f);
    const ImU32 line = Col(kLcdText), faint = Col(kLcdText, 0.18f);
    std::vector<ImVec2> pts;
    switch (type)
    {
    case FxType::Off:
    {
        dl->AddLine(ImVec2(a.x, mid), ImVec2(b.x, mid), faint);
        const char* t = "No effect";
        dl->AddText(m_fontSmall, m_fontSmall->FontSize, ImVec2(x + (w - TextWidth(m_fontSmall, t)) * 0.5f, mid - m_fontSmall->FontSize - PX(4)),
                    Col(kLcdText, 0.45f), t);
        break;
    }
    case FxType::Distort:
    {
        // the transfer curve: input across, output up
        const float drive = std::pow(10.0f, fxmap::DistortDriveDb(knob(0)) / 20.0f);
        const float side = std::min(vw, vh);
        const ImVec2 o(x + w * 0.5f, mid);
        dl->AddLine(ImVec2(o.x - side * 0.5f, o.y), ImVec2(o.x + side * 0.5f, o.y), faint);
        dl->AddLine(ImVec2(o.x, o.y - side * 0.5f), ImVec2(o.x, o.y + side * 0.5f), faint);
        dl->AddLine(ImVec2(o.x - side * 0.5f, o.y + side * 0.5f), ImVec2(o.x + side * 0.5f, o.y - side * 0.5f), Col(kLcdText, 0.12f));
        for (int i = 0; i <= 64; ++i)
        {
            const float in = -1.0f + 2.0f * float(i) / 64.0f;
            const float out = std::tanh(drive * in + 0.08f * drive * in * in);
            pts.push_back(ImVec2(o.x + in * side * 0.5f, o.y - out * side * 0.5f));
        }
        dl->AddPolyline(pts.data(), int(pts.size()), line, 0, PX(1.8f));
        // the input level on the curve
        const float out = std::tanh(drive * level + 0.08f * drive * level * level);
        dl->AddCircleFilled(ImVec2(o.x + level * side * 0.5f, o.y - out * side * 0.5f), PX(3.5f), Col(0xffffff));
        break;
    }
    case FxType::Crush:
    {
        // a sine through the crusher: fewer bits = coarser steps, lower rate = longer holds
        const float bits = fxmap::CrushBits(knob(0));
        const float levels = std::pow(2.0f, bits - 1.0f);
        const float holds = std::clamp(256.0f * std::pow(2.0f, -8.0f * knob(1)), 3.0f, vw / PX(1.0f));
        dl->AddLine(ImVec2(a.x, mid), ImVec2(b.x, mid), faint);
        for (int i = 0; i <= 96; ++i)
        {
            const float t = float(i) / 96.0f;
            pts.push_back(ImVec2(a.x + t * vw, mid - std::sin(t * 2 * kPi) * vh * 0.45f));
        }
        dl->AddPolyline(pts.data(), int(pts.size()), Col(kLcdText, 0.25f), 0, PX(1.0f));
        pts.clear();
        const int steps = int(holds);
        for (int s = 0; s < steps; ++s)
        {
            const float t0 = float(s) / float(steps), t1 = float(s + 1) / float(steps);
            float v = std::sin(t0 * 2 * kPi);
            v = std::round(v * levels) / levels;
            const float yv = mid - v * vh * 0.45f;
            pts.push_back(ImVec2(a.x + t0 * vw, yv));
            pts.push_back(ImVec2(a.x + t1 * vw, yv));
        }
        dl->AddPolyline(pts.data(), int(pts.size()), line, 0, PX(1.6f));
        break;
    }
    case FxType::Flanger:
    {
        // the delay's sweep: the LFO over one cycle, the dot where it is now
        const float depth = knob(1);
        const float fb = fxmap::FlangerFeedback(knob(2));
        dl->AddLine(ImVec2(a.x, mid), ImVec2(b.x, mid), faint);
        for (int i = 0; i <= 96; ++i)
        {
            const float t = float(i) / 96.0f;
            pts.push_back(ImVec2(a.x + t * vw, mid - std::sin(t * 2 * kPi) * vh * 0.45f * std::max(0.05f, depth)));
        }
        dl->AddPolyline(pts.data(), int(pts.size()), fb < 0 ? Col(kLocalColor) : line, 0, PX(1.8f));
        const float ph = fx.lfoPhase.load(std::memory_order_relaxed);
        const float px = a.x + ph * vw;
        const float py = mid - std::sin(ph * 2 * kPi) * vh * 0.45f * std::max(0.05f, depth);
        dl->AddLine(ImVec2(px, a.y), ImVec2(px, b.y), Col(kLcdText, 0.2f));
        dl->AddCircleFilled(ImVec2(px, py), PX(4), Col(0xffffff));
        const std::string t = Fmt("%.2f Hz", fxmap::FlangerRateHz(knob(0)));
        dl->AddText(m_fontLabel, m_fontLabel->FontSize, ImVec2(a.x, a.y - PX(2)), Col(kLcdText, 0.6f), t.c_str());
        break;
    }
    default: break;
    }
    // input level along the bottom
    dl->AddRectFilled(ImVec2(x + PX(3), y + h - PX(4)), ImVec2(x + PX(3) + (w - PX(6)) * level, y + h - PX(2)), Col(kAccent, 0.7f));
    dl->PopClipRect();
}

void EditorUi::DrawSendStrip(float x, float y, float w, float h)
{
    // the delay and the reverb the pads' sends go to (the same as on FX: MIX sends the whole kit)
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float gap = PX(16);
    const float gw = (w - gap) / 2;
    const float kd = PX(28);
    const float ky = y + m_fontLabel->FontSize + PX(6);
    // delay
    {
        const float gx = x;
        Engrave(gx, y, "DELAY");
        const int div = int(m_plugin.ParamValue(kParamDelayTime) + 0.5);
        const std::string info = Fmt("%.0f ms", fxmap::DelayBeats(div) * 60000.0 / m_plugin.EffectiveBpm());
        dl->AddText(m_fontLabel, m_fontLabel->FontSize, ImVec2(gx + gw - TextWidth(m_fontLabel, info.c_str()), y), Col(kDimColor), info.c_str());
        const float kw = gw / 4;
        ParamKnob(kParamDelayTime, "TIME", gx, ky, kw, kd, fxmap::DelayDivisionName(div));
        ParamKnob(kParamDelayFeedback, "FEEDBACK", gx + kw, ky, kw, kd, ParamText(kParamDelayFeedback, m_plugin.ParamValue(kParamDelayFeedback)));
        ParamKnob(kParamDelayTone, "TONE", gx + kw * 2, ky, kw, kd, ParamText(kParamDelayTone, m_plugin.ParamValue(kParamDelayTone)));
        ParamKnob(kParamDelayMix, "MIX", gx + kw * 3, ky, kw, kd, ParamText(kParamDelayMix, m_plugin.ParamValue(kParamDelayMix)));
    }
    dl->AddLine(ImVec2(x + gw + gap * 0.5f, y + PX(2)), ImVec2(x + gw + gap * 0.5f, y + h - PX(4)), Col(0xffffff, 0.06f), PX(1));
    // reverb
    {
        const float gx = x + gw + gap;
        Engrave(gx, y, "REVERB");
        const float size = float(m_plugin.ParamValue(kParamReverbSize));
        const std::string info = Fmt("%.1f s", (300.0f + 3500.0f * size * size) / 1000.0f);
        dl->AddText(m_fontLabel, m_fontLabel->FontSize, ImVec2(gx + gw - TextWidth(m_fontLabel, info.c_str()), y), Col(kDimColor), info.c_str());
        const float kw = gw / 4;
        ParamKnob(kParamReverbSize, "SIZE", gx, ky, kw, kd, ParamText(kParamReverbSize, m_plugin.ParamValue(kParamReverbSize)));
        ParamKnob(kParamReverbTone, "TONE", gx + kw, ky, kw, kd, ParamText(kParamReverbTone, m_plugin.ParamValue(kParamReverbTone)));
        ParamKnob(kParamReverbPreDelay, "PRE-DELAY", gx + kw * 2, ky, kw, kd, ParamText(kParamReverbPreDelay, m_plugin.ParamValue(kParamReverbPreDelay)));
        ParamKnob(kParamReverbMix, "MIX", gx + kw * 3, ky, kw, kd, ParamText(kParamReverbMix, m_plugin.ParamValue(kParamReverbMix)));
    }
}

void EditorUi::DrawDelayCard(float x, float y, float w, float h)
{
    Chassis(x, y, w, h);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float m = PX(10);
    const float ix = x + m, iw = w - m * 2;
    float cy = y + PX(9);
    Engrave(ix, cy, "DELAY");
    const int div = int(m_plugin.ParamValue(kParamDelayTime) + 0.5);
    const double beats = fxmap::DelayBeats(div);
    const double ms = beats * 60000.0 / m_plugin.EffectiveBpm();
    const std::string info = std::string(fxmap::DelayDivisionName(div)) + Fmt("  ·  %.0f ms", ms);
    dl->AddText(m_fontLabel, m_fontLabel->FontSize, ImVec2(ix + iw - TextWidth(m_fontLabel, info.c_str()), cy), Col(kDimColor), info.c_str());
    cy += m_fontLabel->FontSize + PX(8);
    const float kd = PX(34);
    const float knobsH = KnobCellHeight(kd);
    const float vizH = y + h - m - knobsH - PX(6) - cy;
    // the echoes over two bars of the tempo
    GradRect(dl, ImVec2(ix, cy), ImVec2(ix + iw, cy + vizH), kLcdTop, kLcdBottom, PX(6));
    dl->AddRect(ImVec2(ix, cy), ImVec2(ix + iw, cy + vizH), Col(0x000000, 0.9f), PX(6));
    {
        const float fb = fxmap::DelayFeedback(float(m_plugin.ParamValue(kParamDelayFeedback)));
        const float mix = float(m_plugin.ParamValue(kParamDelayMix));
        float dry = 1, wet = 0;
        fxmap::MixGains(mix, dry, wet);
        const float span = 8.0f; // beats shown
        const ImVec2 a(ix + PX(8), cy + PX(8)), b(ix + iw - PX(8), cy + vizH - PX(6));
        for (int q = 0; q <= 8; ++q)
        {
            const float gx = a.x + (b.x - a.x) * float(q) / span;
            dl->AddLine(ImVec2(gx, a.y), ImVec2(gx, b.y), Col(kLcdText, q % 4 == 0 ? 0.16f : 0.07f));
        }
        auto bar = [&](float t, float g, ImU32 c) {
            const float bx = a.x + (b.x - a.x) * t / span;
            dl->AddRectFilled(ImVec2(bx - PX(1.5f), b.y - (b.y - a.y) * std::clamp(g, 0.0f, 1.0f)), ImVec2(bx + PX(1.5f), b.y), c);
        };
        bar(0, dry, Col(kTextColor, 0.8f));
        float g = wet;
        for (int k = 1; k < 64; ++k)
        {
            const float t = float(beats) * float(k);
            if (t > span || g < 0.01f) break;
            bar(t, g, Col(kLcdText));
            g *= fb;
        }
    }
    cy += vizH + PX(6);
    const float kw = iw / 4;
    ParamKnob(kParamDelayTime, "TIME", ix, cy, kw, kd, fxmap::DelayDivisionName(div));
    ParamKnob(kParamDelayFeedback, "FEEDBACK", ix + kw, cy, kw, kd, ParamText(kParamDelayFeedback, m_plugin.ParamValue(kParamDelayFeedback)));
    ParamKnob(kParamDelayTone, "TONE", ix + kw * 2, cy, kw, kd, ParamText(kParamDelayTone, m_plugin.ParamValue(kParamDelayTone)));
    ParamKnob(kParamDelayMix, "MIX", ix + kw * 3, cy, kw, kd, ParamText(kParamDelayMix, m_plugin.ParamValue(kParamDelayMix)));
}

void EditorUi::DrawReverbCard(float x, float y, float w, float h)
{
    Chassis(x, y, w, h);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float m = PX(10);
    const float ix = x + m, iw = w - m * 2;
    float cy = y + PX(9);
    Engrave(ix, cy, "REVERB");
    cy += m_fontLabel->FontSize + PX(8);
    const float kd = PX(34);
    const float knobsH = KnobCellHeight(kd);
    const float vizH = y + h - m - knobsH - PX(6) - cy;
    GradRect(dl, ImVec2(ix, cy), ImVec2(ix + iw, cy + vizH), kLcdTop, kLcdBottom, PX(6));
    dl->AddRect(ImVec2(ix, cy), ImVec2(ix + iw, cy + vizH), Col(0x000000, 0.9f), PX(6));
    {
        // the tail: pre-delay, then a decay as long as the room is large, brighter with more tone
        const float size = float(m_plugin.ParamValue(kParamReverbSize));
        const float tone = float(m_plugin.ParamValue(kParamReverbTone));
        const float pre = fxmap::ReverbPreDelayMs(float(m_plugin.ParamValue(kParamReverbPreDelay)));
        const float mix = float(m_plugin.ParamValue(kParamReverbMix));
        float dry = 1, wet = 0;
        fxmap::MixGains(mix, dry, wet);
        const float span = 4000.0f; // ms shown
        const float decay = 300.0f + 3500.0f * size * size;
        const ImVec2 a(ix + PX(8), cy + PX(8)), b(ix + iw - PX(8), cy + vizH - PX(6));
        const float tw = b.x - a.x, th = b.y - a.y;
        dl->AddRectFilled(ImVec2(a.x, b.y - th * dry), ImVec2(a.x + PX(3), b.y), Col(kTextColor, 0.8f));
        std::vector<ImVec2> pts;
        const float x0 = a.x + tw * (pre / span);
        pts.push_back(ImVec2(x0, b.y));
        for (int i = 0; i <= 80; ++i)
        {
            const float t = span * float(i) / 80.0f;
            const float g = wet * std::exp(-6.9f * t / decay);
            const float px = x0 + tw * t / span;
            if (px > b.x) break;
            pts.push_back(ImVec2(px, b.y - th * g));
        }
        for (size_t i = 1; i < pts.size(); ++i)
            dl->AddQuadFilled(ImVec2(pts[i - 1].x, b.y), pts[i - 1], pts[i], ImVec2(pts[i].x, b.y), Col(Mix(0x3d6a8a, kLcdText, tone), 0.35f));
        dl->AddPolyline(pts.data(), int(pts.size()), Col(kLcdText), 0, PX(1.6f));
        const std::string t = Fmt("%.1f s", decay / 1000.0);
        dl->AddText(m_fontLabel, m_fontLabel->FontSize, ImVec2(b.x - TextWidth(m_fontLabel, t.c_str()), a.y - PX(2)), Col(kLcdText, 0.6f), t.c_str());
    }
    cy += vizH + PX(6);
    const float kw = iw / 4;
    ParamKnob(kParamReverbSize, "SIZE", ix, cy, kw, kd, ParamText(kParamReverbSize, m_plugin.ParamValue(kParamReverbSize)));
    ParamKnob(kParamReverbTone, "TONE", ix + kw, cy, kw, kd, ParamText(kParamReverbTone, m_plugin.ParamValue(kParamReverbTone)));
    ParamKnob(kParamReverbPreDelay, "PRE-DELAY", ix + kw * 2, cy, kw, kd, ParamText(kParamReverbPreDelay, m_plugin.ParamValue(kParamReverbPreDelay)));
    ParamKnob(kParamReverbMix, "MIX", ix + kw * 3, cy, kw, kd, ParamText(kParamReverbMix, m_plugin.ParamValue(kParamReverbMix)));
}

void EditorUi::DrawCompCard(float x, float y, float w, float h)
{
    Chassis(x, y, w, h);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float m = PX(10);
    const float ix = x + m, iw = w - m * 2;
    float cy = y + PX(9);
    Compressor& comp = m_plugin.GetEngine().Comp();
    const float ratioV = float(m_plugin.ParamValue(kParamCompRatio));
    Engrave(ix, cy, fxmap::CompRatio(ratioV) <= 0 ? "LIMITER" : "COMPRESSOR");
    const float gr = comp.reductionDb.load(std::memory_order_relaxed);
    const std::string info = Fmt("GR %.1f dB", gr);
    dl->AddText(m_fontLabel, m_fontLabel->FontSize, ImVec2(ix + iw - TextWidth(m_fontLabel, info.c_str()), cy), Col(gr > 0.5f ? kWarnColor : kDimColor),
                info.c_str());
    cy += m_fontLabel->FontSize + PX(8);
    const float kd = PX(34);
    const float knobsH = KnobCellHeight(kd);
    const float vizH = y + h - m - knobsH - PX(6) - cy;
    GradRect(dl, ImVec2(ix, cy), ImVec2(ix + iw, cy + vizH), kLcdTop, kLcdBottom, PX(6));
    dl->AddRect(ImVec2(ix, cy), ImVec2(ix + iw, cy + vizH), Col(0x000000, 0.9f), PX(6));
    {
        // the curve (-48..0 dB in and out) and a gain reduction meter beside it
        const float thr = fxmap::CompThresholdDb(float(m_plugin.ParamValue(kParamCompThreshold)));
        const float ratio = fxmap::CompRatio(ratioV);
        const float side = std::min(iw - PX(40), vizH - PX(16));
        const ImVec2 a(ix + PX(10), cy + PX(8));
        const ImVec2 b(a.x + side, a.y + side);
        auto map = [&](float inDb, float outDb) {
            return ImVec2(a.x + side * (inDb + 48.0f) / 48.0f, b.y - side * std::clamp((outDb + 48.0f) / 48.0f, 0.0f, 1.0f));
        };
        dl->AddRect(a, b, Col(kLcdText, 0.12f));
        dl->AddLine(map(-48, -48), map(0, 0), Col(kLcdText, 0.12f));
        const ImVec2 tp = map(thr, thr);
        dl->AddLine(ImVec2(tp.x, a.y), ImVec2(tp.x, b.y), Col(kLcdText, 0.2f));
        std::vector<ImVec2> pts;
        for (int i = 0; i <= 64; ++i)
        {
            const float in = -48.0f + 48.0f * float(i) / 64.0f;
            pts.push_back(map(in, CompCurve(in, thr, ratio)));
        }
        dl->AddPolyline(pts.data(), int(pts.size()), Col(kLcdText), 0, PX(1.8f));
        const float inDb = std::clamp(comp.inputDb.load(std::memory_order_relaxed), -48.0f, 0.0f);
        if (inDb > -47.5f) dl->AddCircleFilled(map(inDb, CompCurve(inDb, thr, ratio)), PX(3.5f), Col(0xffffff));
        // gain reduction, from the top down (0..24 dB)
        const float mx = ix + iw - PX(20), my = a.y, mh = side;
        dl->AddRectFilled(ImVec2(mx, my), ImVec2(mx + PX(8), my + mh), Col(0x000000, 0.5f));
        dl->AddRectFilled(ImVec2(mx, my), ImVec2(mx + PX(8), my + mh * std::clamp(gr / 24.0f, 0.0f, 1.0f)), Col(kWarnColor));
        dl->AddText(m_fontLabel, m_fontLabel->FontSize, ImVec2(mx - PX(3), my + mh + PX(1)), Col(kLcdText, 0.5f), "GR");
    }
    cy += vizH + PX(6);
    const float kw = iw / 4;
    ParamKnob(kParamCompThreshold, "THRESHOLD", ix, cy, kw, kd, ParamText(kParamCompThreshold, m_plugin.ParamValue(kParamCompThreshold)));
    ParamKnob(kParamCompRatio, "RATIO", ix + kw, cy, kw, kd, ParamText(kParamCompRatio, m_plugin.ParamValue(kParamCompRatio)));
    ParamKnob(kParamCompRelease, "RELEASE", ix + kw * 2, cy, kw, kd, ParamText(kParamCompRelease, m_plugin.ParamValue(kParamCompRelease)));
    ParamKnob(kParamCompMakeup, "MAKEUP", ix + kw * 3, cy, kw, kd, ParamText(kParamCompMakeup, m_plugin.ParamValue(kParamCompMakeup)));
}

// =====================================================================================
// status, settings, help
// =====================================================================================

void EditorUi::DrawMcpSettings()
{
    McpSettings s = GetMcpSettings();
    const McpSettings before = s;
    ImGui::TextWrapped("Lets an AI assistant on this computer, such as Claude Code or Codex, work in Beats: search sounds, fill the pads, "
                       "write and render patterns, open and save kits. You see every change at once; changes to the pads and the pattern can be undone.");
    ImGui::Spacing();
    if (ImGui::Checkbox("MCP server", &s.enabled) && s.enabled && s.token.empty()) s.token = mcp::NewToken();
    ImGui::SetItemTooltip("Only programs on this computer that have the token can use it.");
    if (s.enabled)
    {
        ImGui::SameLine(0, PX(18));
        ImGui::TextUnformatted("Port");
        ImGui::SameLine();
        if (m_mcpPortEdit == 0) m_mcpPortEdit = s.port;
        ImGui::SetNextItemWidth(PX(68));
        ImGui::InputInt("##mcp-port", &m_mcpPortEdit, 0, 0);
        if (ImGui::IsItemDeactivatedAfterEdit()) s.port = m_mcpPortEdit = std::clamp(m_mcpPortEdit, 1024, 65535);
        const auto status = mcp::Server::Instance().GetStatus();
        if (!status.running)
            ImGui::TextWrapped("Not running: %s", status.error.empty() ? "starting" : status.error.c_str());
        else if (status.calls == 0)
            ImGui::TextDisabled("Running, no calls yet");
        else
            ImGui::TextDisabled("Running, %llu calls%s%s", static_cast<unsigned long long>(status.calls), status.lastClient.empty() ? "" : ", the last from ",
                                status.lastClient.c_str());

        const std::string url = "http://127.0.0.1:" + std::to_string(s.port) + "/mcp";
        auto Copy = [this](const std::string& text, const char* note) {
            ImGui::SetClipboardText(text.c_str());
            m_mcpNote = note;
        };
        auto Heading = [this](const char* text) {
            ImGui::Dummy(ImVec2(0, PX(6)));
            ImGui::PushFont(m_fontSmall);
            ImGui::TextDisabled("%s", text);
            ImGui::PopFont();
        };
        Heading("CONNECT AN ASSISTANT");
        if (DialogButton("Copy the Claude Code command", m_scale))
            Copy("claude mcp add --transport http beats " + url + " --header \"Authorization: Bearer " + s.token + "\"",
                 "Copied. Run it in a terminal, then start Claude Code.");
        ImGui::SameLine();
        // Codex has no command-line flag for a fixed header: this is the table for its config file
        if (DialogButton("Copy the Codex config", m_scale))
            Copy("[mcp_servers.beats]\nurl = \"" + url + "\"\nhttp_headers = { \"Authorization\" = \"Bearer " + s.token + "\" }\n",
                 "Copied. Paste it at the end of .codex/config.toml in your user folder and restart Codex.");
        Heading("OTHER MCP CLIENTS");
        ImGui::TextWrapped("Streamable HTTP at %s, with the header Authorization: Bearer <token>.", url.c_str());
        if (DialogButton("Copy the token", m_scale)) Copy(s.token, "Copied.");
        ImGui::SameLine();
        if (DialogButton("New token", m_scale))
        {
            s.token = mcp::NewToken();
            m_mcpNote = "The old token no longer works: connect your assistants again.";
        }
        ImGui::SetItemTooltip("Cuts off the assistants that have the old one.");
        if (!m_mcpNote.empty())
        {
            ImGui::Spacing();
            ImGui::TextWrapped("%s", m_mcpNote.c_str());
        }
    }
    if (s.enabled == before.enabled && s.port == before.port && s.token == before.token) return;
    SetMcpSettings(s);
    McpHub::Instance().ApplySettings();
}

void EditorUi::DrawStatus(const CloudSession::View& v, float x, float y, float w)
{
    ImDrawList* dl = ImGui::GetWindowDrawList();
    std::string text;
    uint32_t color = kDimColor;
    if (ImGui::GetTime() - m_messageTime < 8.0 && !m_message.empty())
    {
        text = m_message;
        color = kTextColor;
    }
    else if (!v.kitMessage.empty())
    {
        text = v.kitMessage;
        color = kTextColor;
    }
    else if (!m_plugin.Status().empty())
        text = m_plugin.Status();
    else if (const int loading = int(std::count_if(v.sounds.begin(), v.sounds.end(),
                                                   [](const auto& s) { return s.second.state == CloudSession::SoundState::Loading; }));
             loading > 0)
    {
        // the sounds come one after the other: how many are still to come
        text = "Loading sounds: " + std::to_string(loading) + (loading == 1 ? " is" : " are") + " still to come.";
        color = 0x6fa7c8;
    }
    else if (!v.accountMessage.empty() && v.account != CloudSession::Account::SigningIn)
        text = v.accountMessage;
    else
        text = "Play the pads with the mouse, the keys Z-V, A-F, Q-R, 1-4, or MIDI notes. Drag sounds and files onto pads; Alt-drag a pad to move it, Ctrl-drag to copy.";
    TextClipped(m_fontSmall, x + PX(4), y + PX(5), w * 0.8f, color, text);
    const std::string right = std::string(SCBEATS_NAME " " SCBEATS_VERSION);
    dl->AddText(m_fontLabel, m_fontLabel->FontSize, ImVec2(x + w - TextWidth(m_fontLabel, right.c_str()) - PX(4), y + PX(7)), Col(kDimColor),
                right.c_str());
}

void EditorUi::DrawSettings()
{
    if (m_settingsOpen)
    {
        ImGui::OpenPopup("settings");
        m_settingsOpen = false;
        m_mcpNote.clear();
    }
    const ImVec2 size = ImGui::GetIO().DisplaySize;
    // one size for every page, so the tabs stay where they are; smaller in a small window
    const ImVec2 win(std::min(PX(660), size.x - PX(24)), std::min(PX(580), size.y - PX(24)));
    ImGui::SetNextWindowPos(ImVec2(size.x * 0.5f, size.y * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(win);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(PX(16), PX(14)));
    // modal: the rest of the window is dimmed
    const bool open = ImGui::BeginPopupModal("settings", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                                                                  ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
    if (!open) return;
    // a click beside it or Esc closes it all the same
    const ImVec2 wp = ImGui::GetWindowPos();
    const bool beside = ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !ImGui::IsWindowAppearing() &&
                        !ImGui::IsMouseHoveringRect(wp, ImVec2(wp.x + win.x, wp.y + win.y), false);
    if (beside || (ImGui::IsKeyPressed(ImGuiKey_Escape, false) && !ImGui::IsAnyItemActive())) ImGui::CloseCurrentPopup();
    ImGui::PushFont(m_fontTitle);
    ImGui::TextUnformatted("Settings");
    ImGui::PopFont();
    ImGui::PushFont(m_fontSettings);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float inner = ImGui::GetContentRegionAvail().x, tabH = PX(36);
    static const char* const kTabs[] = {"General", "AI assistants (MCP)", "Help", "Pad lights", "Audio & MIDI"};
    std::vector<SettingsTab> pages{SettingsTab::General, SettingsTab::Mcp, SettingsTab::Help};
    if (m_plugin.Lights()) pages.insert(pages.begin() + 1, SettingsTab::Lights);
    if (m_plugin.Setup()) pages.insert(pages.begin() + 1, SettingsTab::Audio);
    const char* names[5] = {};
    int current = 0;
    for (size_t i = 0; i < pages.size(); ++i)
    {
        names[i] = kTabs[int(pages[i])];
        if (pages[i] == m_settingsTab) current = int(i);
    }
    if (const int tab = Segmented("settings-tabs", names, int(pages.size()), current, at.x, at.y, inner, tabH, m_fontRegular); tab >= 0) m_settingsTab = pages[size_t(tab)];
    ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + tabH + PX(12)));
    const float buttonH = ImGui::GetFontSize() + PX(kDialogPadY) * 2, footer = buttonH + PX(12);
    // a page of its own each, with its own scroll position
    ImGui::BeginChild(kTabs[int(m_settingsTab)], ImVec2(inner, -footer), ImGuiChildFlags_None);
    ImGui::PushTextWrapPos(0.0f); // wrap at the page's edge
    switch (m_settingsTab)
    {
    case SettingsTab::General: DrawGeneralSettings(); break;
    case SettingsTab::Mcp: DrawMcpSettings(); break;
    case SettingsTab::Help: DrawHelp(); break;
    case SettingsTab::Lights: DrawLightsSettings(); break;
    case SettingsTab::Audio: DrawAudioSettings(); break;
    }
    ImGui::PopTextWrapPos();
    ImGui::EndChild();
    ImGui::SetCursorPosY(ImGui::GetWindowHeight() - PX(14) - buttonH);
    if (DialogButton("sample.cloud/pads", m_scale)) platform::OpenUrl("https://sample.cloud/pads");
    ImGui::SameLine();
    if (DialogButton("Source code", m_scale)) platform::OpenUrl("https://github.com/agorka2000-droid/samplecloud-beats");
    ImGui::SameLine();
    if (DialogButton("Close", m_scale)) ImGui::CloseCurrentPopup();
    ImGui::PopFont();
    ImGui::EndPopup();
}

void EditorUi::DrawGeneralSettings()
{
    // the interface size, on top of the screen's scale; the same in every instance
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Interface size:");
    static const double kZooms[] = {1.0, 1.25, 1.5, 1.75, 2.0};
    static const char* const kZoomNames[] = {"100%", "125%", "150%", "175%", "200%"};
    int cur = 0;
    for (int i = 1; i < 5; ++i)
        if (std::fabs(kZooms[i] - m_plugin.UiZoom()) < std::fabs(kZooms[cur] - m_plugin.UiZoom())) cur = i;
    for (int i = 0; i < 5; ++i)
    {
        ImGui::SameLine();
        if (ImGui::RadioButton(kZoomNames[i], cur == i) && cur != i) m_plugin.SetUiZoom(kZooms[i]);
    }
    ImGui::Spacing();
    DrawDragOutSettings();
}

void EditorUi::DrawStopControl()
{
    m_stopDrawn = ImGui::GetTime();
    const uint32_t control = m_plugin.StopControl();
    static uint32_t saved = control;
    if (control != saved)
    {
        saved = control;
        SaveSetting("stop_control", control);
    }
    ImGui::AlignTextToFramePadding();
    if (m_plugin.LearningStop())
    {
        ImGui::TextUnformatted("Press the button on your controller...");
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) m_plugin.LearnStop(false);
        return;
    }
    ImGui::Text("Stop button: %s", control ? BeatsPlugin::ControlName(control).c_str() : "none");
    ImGui::SameLine();
    if (ImGui::Button(control ? "Change..." : "Assign a button...")) m_plugin.LearnStop(true);
    if (!control) return;
    ImGui::SameLine();
    if (ImGui::Button("Remove")) m_plugin.SetStopControl(0);
}

void EditorUi::DrawAudioSettings()
{
    StandaloneSetup* setup = m_plugin.Setup();
    if (!setup) return;
    if (!setup->Works())
    {
        ImGui::TextWrapped("This app has its audio and MIDI settings in a window of its own.");
        return;
    }
    const StandaloneSetup::Audio audio = setup->Status();
    const double now = ImGui::GetTime();
    // asked for when the page opens, after a change and now and then, for what is plugged in meanwhile
    if (now - m_audioSeen > 0.5 || (m_audioPending && !audio.pending) || (now - m_audioListed > 3 && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)))
    {
        setup->Refresh();
        m_audioListed = now;
    }
    m_audioSeen = now;
    m_audioPending = audio.pending;

    const float labels = PX(150), fields = PX(400);
    auto Label = [&](const char* text) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(text);
        ImGui::SameLine(labels);
        ImGui::SetNextItemWidth(fields);
    };
    ImGui::BeginDisabled(audio.pending);
    if (setup->Systems().size() > 1)
    {
        std::string current = "...", chosen;
        for (const auto& a : setup->Systems())
            if (a.open) current = a.name;
        Label("Audio system");
        if (ImGui::BeginCombo("##audio-system", current.c_str()))
        {
            for (const auto& a : setup->Systems())
                if (ImGui::Selectable((a.name + "##" + a.id).c_str(), a.open) && !a.open) chosen = a.id;
            ImGui::EndCombo();
        }
        if (!chosen.empty()) setup->SetSystem(chosen);
    }
    {
        std::string current = "None";
        std::optional<std::string> chosen;
        for (const auto& o : setup->Outputs())
            if (o.open) current = o.name + (o.isDefault ? " (system default)" : "");
        Label("Output");
        if (ImGui::BeginCombo("##audio-output", current.c_str()))
        {
            for (const auto& o : setup->Outputs())
                if (ImGui::Selectable((o.name + (o.isDefault ? " (system default)" : "") + "##" + o.id).c_str(), o.open) && !o.open) chosen = o.isDefault ? std::string() : o.id;
            ImGui::EndCombo();
        }
        if (chosen) setup->SetOutput(*chosen);
    }
    if (audio.running)
    {
        uint32_t channels = 0;
        for (const auto& o : setup->Outputs())
            if (o.open) channels = o.channels;
        auto Pair = [](uint32_t first) { return std::to_string(first + 1) + " + " + std::to_string(first + 2); };
        if (channels > 2)
        {
            Label("Channels");
            if (ImGui::BeginCombo("##audio-channels", Pair(audio.firstChannel).c_str()))
            {
                for (uint32_t c = 0; c + 1 < channels; c += 2)
                    if (ImGui::Selectable(Pair(c).c_str(), c == audio.firstChannel) && c != audio.firstChannel) setup->SetFirstChannel(c);
                ImGui::EndCombo();
            }
        }
        Label("Sample rate");
        if (ImGui::BeginCombo("##audio-rate", (std::to_string(audio.rate) + " Hz").c_str()))
        {
            for (const uint32_t r : setup->Rates())
                if (ImGui::Selectable((std::to_string(r) + " Hz").c_str(), r == audio.rate) && r != audio.rate) setup->SetRate(r);
            ImGui::EndCombo();
        }
        auto Frames = [&](uint32_t n) { return std::to_string(n) + Fmt(" samples, %.1f ms", n * 1000.0 / std::max(1u, audio.rate)); };
        Label("Buffer");
        if (ImGui::BeginCombo("##audio-buffer", Frames(audio.buffer).c_str()))
        {
            for (const uint32_t n : setup->Buffers())
                if (ImGui::Selectable(Frames(n).c_str(), n == audio.buffer) && n != audio.buffer) setup->SetBuffer(n);
            ImGui::EndCombo();
        }
        ImGui::SetItemTooltip("Smaller: a hit sounds sooner. Larger: fewer crackles on a busy computer.");
    }
    ImGui::EndDisabled();
    if (!audio.error.empty())
    {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1, 0.65f, 0.45f, 1));
        ImGui::TextWrapped("%s", audio.error.c_str());
        ImGui::PopStyleColor();
    }
    else if (audio.pending) ImGui::TextDisabled("Opening the device...");
    else if (!audio.running) ImGui::TextDisabled("No sound: no device is open.");
    else ImGui::TextDisabled("%s", Fmt("Latency: %.1f ms", (audio.buffer + audio.latency) * 1000.0 / std::max(1u, audio.rate)).c_str());

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
    ImGui::TextUnformatted("MIDI inputs");
    if (setup->MidiInputs().empty()) ImGui::TextDisabled("None connected.");
    // the lights may have the SMC-PAD's service port: it is on then, only not through the app
    std::vector<std::string> taken;
    if (m_plugin.Lights() && m_plugin.Lights()->Settings().on)
        for (const auto& i : setup->MidiInputs())
            if (!i.open && IsSmcService(i.name)) taken.push_back(i.id);
    std::string change;
    bool on = false;
    for (const auto& i : setup->MidiInputs())
    {
        const bool lights = std::find(taken.begin(), taken.end(), i.id) != taken.end();
        bool open = i.open || lights;
        ImGui::BeginDisabled(lights);
        if (ImGui::Checkbox((i.name + (lights ? " (used by Pad lights)" : "") + "##midi-" + i.id).c_str(), &open)) change = i.id, on = open;
        ImGui::EndDisabled();
    }
    if (!change.empty()) setup->SetMidiInput(change, on, taken);
    ImGui::Spacing();
    DrawStopControl();
    ImGui::SetItemTooltip("A button, pad or transport key of your controller that stops every sound, like Stop in the window.");
}

void EditorUi::DrawLightsSettings()
{
    PadLights* lights = m_plugin.Lights();
    if (!lights) return;
    PadLightsSettings s = lights->Settings();
    const PadLightsSettings before = s;
    const PadLights::Status status = lights->GetStatus();
    ImGui::TextWrapped("The pads of your controller light up in the colours of the sounds, with an effect at every hit. "
                       "For M-VAVE SMC-PAD and Ableton Push, connected by USB.");
    ImGui::Spacing();
    ImGui::Checkbox("Light the controller's pads", &s.on);
    if (s.on && status.state != PadLights::State::Off)
    {
        if (status.state == PadLights::State::Connected) ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.49f, 0.86f, 0.56f, 1));
        else if (status.state == PadLights::State::Problem) ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1, 0.65f, 0.45f, 1));
        else ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("%s", status.text.c_str());
        ImGui::PopStyleColor();
    }
    ImGui::Spacing();
    ImGui::BeginDisabled(!s.on);
    const float labels = PX(150), fields = PX(330);
    auto Label = [&](const char* text) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(text);
        ImGui::SameLine(labels);
        ImGui::SetNextItemWidth(fields);
    };
    Label("MIDI output");
    if (ImGui::BeginCombo("##lights-output", s.output.empty() ? "Found by name" : s.output.c_str()))
    {
        if (ImGui::IsWindowAppearing()) m_lightOutputs = lights->Outputs();
        if (ImGui::Selectable("Found by name", s.output.empty())) s.output.clear();
        for (const auto& name : m_lightOutputs)
            if (ImGui::Selectable(name.c_str(), name == s.output)) s.output = name;
        ImGui::EndCombo();
    }
    Label("Controller");
    if (ImGui::BeginCombo("##lights-device", PadDeviceName(s.device)))
    {
        for (int i = 0; i < kPadDevices; ++i)
            if (ImGui::Selectable(PadDeviceName(PadDevice(i)), i == int(s.device))) s.device = PadDevice(i);
        ImGui::EndCombo();
    }
    if (s.device == PadDevice::SmcPad || status.device == PadDevice::SmcPad)
    {
        Label("SMC-PAD preset");
        if (ImGui::BeginCombo("##lights-preset", std::to_string(s.preset + 1).c_str()))
        {
            for (int i = 0; i < 8; ++i)
                if (ImGui::Selectable(std::to_string(i + 1).c_str(), i == s.preset)) s.preset = i;
            ImGui::EndCombo();
        }
        ImGui::SetItemTooltip("The one chosen on the SMC-PAD with SHIFT and pads 1-8. The lights show in this preset only.");
    }
    Label("Effect at a hit");
    if (ImGui::BeginCombo("##lights-effect", PadEffectName(s.effect)))
    {
        for (int i = 0; i < kPadEffects; ++i)
            if (ImGui::Selectable(PadEffectName(PadEffect(i)), i == int(s.effect))) s.effect = PadEffect(i);
        ImGui::EndCombo();
    }
    {
        ImGui::SameLine();
        ImGui::BeginDisabled(status.state != PadLights::State::Connected || s.effect == PadEffect::None);
        if (ImGui::Button("Test", ImVec2(PX(80), 0))) lights->Test();
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", status.state != PadLights::State::Connected ? "Plays the effect on the controller, once it is connected."
                                                                               : "Plays the effect on the controller, in the bank hit last. Nothing lights on an SMC-PAD? Hit one of its pads, or choose the preset active on it.");
    }
    Label("Length");
    ImGui::SliderInt("##lights-length", &s.lengthMs, 150, 1500, "%d ms", ImGuiSliderFlags_AlwaysClamp);
    const bool dragging = ImGui::IsItemActive();
    ImGui::Checkbox("Show the sounds' colours between hits", &s.sounds);
    ImGui::EndDisabled();
    if (s.on && (s.device == PadDevice::SmcPad || status.device == PadDevice::SmcPad))
    {
        ImGui::Spacing();
        ImGui::TextDisabled("The SMC-PAD gets its own colours back when you turn this off or close Beats. Nothing is saved on it.");
    }
    if (s.on)
    {
        ImGui::Spacing();
        if (DialogButton("Copy the report", m_scale)) ImGui::SetClipboardText(lights->Report().c_str());
        ImGui::SetItemTooltip("The MIDI ports, what Beats asked the controller and what it answered, as text: to find out why it stays dark.");
    }
    if (!(s == before)) lights->Set(s);
    if (!m_savedLights) m_savedLights = before;
    if (!dragging && !(*m_savedLights == s))
    {
        m_savedLights = s;
        SavePadLights(s);
    }
}

void EditorUi::DrawHelp()
{
    auto Point = [](const char* text) { // a bullet point that wraps
        ImGui::Bullet();
        ImGui::TextWrapped("%s", text);
    };
    ImGui::TextDisabled("The pads of sample.cloud/pads as an instrument plugin.");
    ImGui::Spacing();
    Point("Play: click a pad (higher on the pad is louder), the keys Z X C V / A S D F / Q W E R / 1 2 3 4, or MIDI notes. "
                      "Bank A starts at note 36 (C2 here, C1 in some DAWs), the General MIDI kick; a note plays every pad set to it, in any bank.");
    Point("Sounds: click one in the browser to listen, double-click it or press the arrow to put it on the selected pad, "
                      "or drag it onto a pad. Right-click one to open its page on sample.cloud or copy the link. "
                      "Drop audio files from your computer on a pad: several fill the pads after it. A kit (.json) dropped anywhere opens.");
    Point("Into your DAW: drag a sound from the browser out of the window, onto a track in Ableton Live or any program, or into a folder. "
          "It comes as a WAV or AIFF file (set on the General page); a loop at the tempo here, so it fits the bars.");
    Point("Favorites and votes (signed in): the heart saves a sound for you; the thumbs are a public like or dislike. "
                      "Above the list: All sounds, No dislikes (hides what you disliked) or only your Favorites.");
#ifdef __APPLE__
    Point("Undo: the arrows by the tempo, or Cmd+Z; Cmd+Shift+Z redoes. "
#else
    Point("Undo: the arrows by the tempo, or Ctrl+Z; Ctrl+Shift+Z or Ctrl+Y redoes. "
#endif
          "It covers the pads, the tempo and the master volume; a knob turned or a few quick clicks on a pad are one step, "
          "and each undo selects the pad it changed. In a DAW the shortcut may go to the host: the arrows always work.");
    Point("Pads: Alt-drag a pad onto another to move its sound (the two trade), Ctrl-drag (Cmd on a Mac) to copy it; "
                      "over a bank button, that bank opens. Right-click a pad for more.");
    Point("Knobs: drag up or down, or turn the mouse wheel over one; hold Shift for finer steps; a double-click sets it back. "
          "Tune moves in semitones, with Shift in tenths of one.");
    Point("Tempo sync: loops follow the host's tempo (Host) or the kit's own. Pitch speeds the loop up like a record; "
                      "Slice and Stretch keep its pitch.");
    Point("Live: builds music from loops, like clips in Ableton Live. Press a loop: it starts on the next bar and repeats until you press it again, "
          "which stops it on the bar. While the DAW plays (and Host is on) the bars are the song's; otherwise the first loop starts at once and the others follow it. "
          "A pad can have a step of its own, from 1/8 to 8 bars; drum hits play at once. Pads of one choke group take over from each other.");
    Point("8 x 8 shows the four banks at once, as on a Launchpad: A bottom left, B above it, C and D on the right. The keys play the outlined bank.");
    Point("Delay and reverb: each pad sends to them with its DELAY and REVERB knobs; under the pads (and on FX) they are set up, "
          "and their MIX sends the whole kit as well.");
    Point("FX: one effect per bank and one on the master, then delay, reverb and the compressor / limiter. "
                      "Every knob is a host parameter you can automate.");
    Point("Kits: Save keeps the kit on sample.cloud when you are signed in (Private, Unlisted or Public), "
                      "as a file on this computer otherwise; the Kits menu opens both and saves files too. "
                      "Pads with files from your computer can be uploaded with the kit: they stay unlisted and play only in your kits.");
}

} // namespace scbeats
