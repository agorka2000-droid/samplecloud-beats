#include "beats_plugin.h"

#include <optional>

#include "editor_window.h"
#include "mcp/mcp_hub.h"
#include "plugin_info.h"
#include "settings.h"
#include "loop_render.h"

#include <clapwrapper/standalone_features.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>

namespace scbeats
{

using nlohmann::json;

namespace
{
double g_uiZoom = 0; // read once per process

double LoadUiZoom()
{
    if (g_uiZoom > 0) return g_uiZoom;
    g_uiZoom = 1;
    if (const json j = ReadSetting("ui_size"); j.is_number()) g_uiZoom = std::clamp(j.get<double>(), 0.75, 2.5);
    return g_uiZoom;
}

void SaveUiZoom(double zoom)
{
    g_uiZoom = zoom;
    SaveSetting("ui_size", zoom);
}

std::optional<DragOutSettings> g_dragOut; // read once per process

DragOutSettings LoadDragOut()
{
    if (g_dragOut) return *g_dragOut;
    DragOutSettings d;
    if (const json o = ReadSetting("drag_out"); o.is_object())
    {
        d.format.aiff = o.value("format", std::string("wav")) == "aiff";
        const int bits = o.value("bits", 24);
        d.format.bits = bits == 16 || (bits == 32 && !d.format.aiff) ? bits : 24;
        d.loopsAtTempo = o.value("loops_at_tempo", true);
    }
    g_dragOut = d;
    return d;
}
} // namespace

namespace
{
const char* const kFeatures[] = {CLAP_PLUGIN_FEATURE_INSTRUMENT, CLAP_PLUGIN_FEATURE_SAMPLER, CLAP_PLUGIN_FEATURE_DRUM_MACHINE,
                                 CLAP_PLUGIN_FEATURE_STEREO, nullptr};

const clap_plugin_descriptor kDescriptor = {
    CLAP_VERSION_INIT,
    SCBEATS_ID,
    SCBEATS_NAME,
    SCBEATS_VENDOR,
    SCBEATS_URL,
    "", // manual_url
    "", // support_url
    SCBEATS_VERSION,
    "64 pads playing sounds from sample.cloud: kits, tempo-synced loops, effects.",
    kFeatures,
};

constexpr const char* kStateFormat = "SampleCloud Beats";

bool SamePad(const Pad& a, const Pad& b)
{
    return a.assetId == b.assetId && a.note == b.note && a.gainDb == b.gainDb && a.pan == b.pan && a.tune == b.tune && a.attack == b.attack &&
           a.decay == b.decay && a.sustain == b.sustain && a.release == b.release && a.mode == b.mode && a.choke == b.choke &&
           a.velocity == b.velocity && a.start == b.start && a.end == b.end && a.sync == b.sync && a.shift == b.shift && a.feel == b.feel && a.hpHz == b.hpHz && a.hpQ == b.hpQ &&
           a.lpHz == b.lpHz && a.lpQ == b.lpQ && a.delaySend == b.delaySend && a.reverbSend == b.reverbSend &&
           a.liveStart == b.liveStart && a.latch == b.latch && a.autoKey == b.autoKey && a.stop == b.stop;
}

double ClampParam(clap_id id, double v)
{
    const ParamSpec* p = FindParam(id);
    if (!p || !std::isfinite(v)) return p ? p->def : 0;
    v = std::clamp(v, p->min, p->max);
    return p->stepped ? std::round(v) : v;
}
} // namespace

// =====================================================================================
// C callbacks -> BeatsPlugin methods
// =====================================================================================

struct PluginCallbacks
{
    static bool init(const clap_plugin* p) { return BeatsPlugin::From(p)->Init(); }
    static void destroy(const clap_plugin* p) { delete BeatsPlugin::From(p); }
    static bool activate(const clap_plugin* p, double sr, uint32_t minFrames, uint32_t maxFrames)
    {
        return BeatsPlugin::From(p)->Activate(sr, minFrames, maxFrames);
    }
    static void deactivate(const clap_plugin* p) { BeatsPlugin::From(p)->Deactivate(); }
    static bool start_processing(const clap_plugin*) { return true; }
    static void stop_processing(const clap_plugin*) {}
    static void reset(const clap_plugin* p)
    {
        BeatsPlugin* self = BeatsPlugin::From(p);
        self->m_engine.AllNotesOff();
        self->m_engine.ResetFx();
    }
    static clap_process_status process(const clap_plugin* p, const clap_process* pr) { return BeatsPlugin::From(p)->Process(pr); }
    static const void* get_extension(const clap_plugin* p, const char* id) { return BeatsPlugin::From(p)->GetExtension(id); }
    static void on_main_thread(const clap_plugin* p) { BeatsPlugin::From(p)->OnMainThread(); }
    // timer-support: under hosts that must not get request_callback (clap_host_requests.h) a host
    // timer stands in for it
    static void timer_on_timer(const clap_plugin* p, clap_id timerId)
    {
        BeatsPlugin* self = BeatsPlugin::From(p);
        bool callback = false;
        if (self->m_hostRequests.OnTimer(timerId, callback) && callback) self->OnMainThread();
    }

    static uint32_t audio_ports_count(const clap_plugin*, bool isInput) { return isInput ? 0 : 1; }
    static bool audio_ports_get(const clap_plugin*, uint32_t index, bool isInput, clap_audio_port_info* info)
    {
        if (isInput || index != 0) return false;
        info->id = 0;
        std::snprintf(info->name, sizeof(info->name), "%s", "Main Out");
        info->flags = CLAP_AUDIO_PORT_IS_MAIN;
        info->channel_count = 2;
        info->port_type = CLAP_PORT_STEREO;
        info->in_place_pair = CLAP_INVALID_ID;
        return true;
    }

    static uint32_t note_ports_count(const clap_plugin*, bool isInput) { return isInput ? 1 : 0; }
    static bool note_ports_get(const clap_plugin*, uint32_t index, bool isInput, clap_note_port_info* info)
    {
        if (!isInput || index != 0) return false;
        info->id = 0;
        info->supported_dialects = CLAP_NOTE_DIALECT_CLAP | CLAP_NOTE_DIALECT_MIDI;
        info->preferred_dialect = CLAP_NOTE_DIALECT_CLAP;
        std::snprintf(info->name, sizeof(info->name), "%s", "Notes In");
        return true;
    }

    static uint32_t params_count(const clap_plugin* p) { return BeatsPlugin::From(p)->ParamsCount(); }
    static bool params_get_info(const clap_plugin* p, uint32_t index, clap_param_info* info)
    {
        return BeatsPlugin::From(p)->ParamsGetInfo(index, info);
    }
    static bool params_get_value(const clap_plugin* p, clap_id id, double* value) { return BeatsPlugin::From(p)->ParamsGetValue(id, value); }
    static bool params_value_to_text(const clap_plugin* p, clap_id id, double value, char* out, uint32_t size)
    {
        return BeatsPlugin::From(p)->ParamsValueToText(id, value, out, size);
    }
    static bool params_text_to_value(const clap_plugin* p, clap_id id, const char* text, double* value)
    {
        return BeatsPlugin::From(p)->ParamsTextToValue(id, text, value);
    }
    static void params_flush(const clap_plugin* p, const clap_input_events* in, const clap_output_events* out)
    {
        BeatsPlugin::From(p)->ParamsFlush(in, out);
    }

    static bool state_save(const clap_plugin* p, const clap_ostream* s) { return BeatsPlugin::From(p)->StateSave(s); }
    static bool state_load(const clap_plugin* p, const clap_istream* s) { return BeatsPlugin::From(p)->StateLoad(s); }

    static bool gui_is_api_supported(const clap_plugin*, const char* api, bool isFloating)
    {
        return !isFloating && api && EditorWindow::PlatformApi() && std::strcmp(api, EditorWindow::PlatformApi()) == 0;
    }
    static bool gui_get_preferred_api(const clap_plugin*, const char** api, bool* isFloating)
    {
        if (!EditorWindow::PlatformApi()) return false;
        *api = EditorWindow::PlatformApi();
        *isFloating = false;
        return true;
    }
    static bool gui_create(const clap_plugin* p, const char* api, bool isFloating) { return BeatsPlugin::From(p)->GuiCreate(api, isFloating); }
    static void gui_destroy(const clap_plugin* p) { BeatsPlugin::From(p)->GuiDestroy(); }
    static bool gui_set_scale(const clap_plugin* p, double scale) { return BeatsPlugin::From(p)->GuiSetScale(scale); }
    static bool gui_get_size(const clap_plugin* p, uint32_t* w, uint32_t* h) { return BeatsPlugin::From(p)->GuiGetSize(w, h); }
    static bool gui_can_resize(const clap_plugin*) { return true; }
    static bool gui_get_resize_hints(const clap_plugin*, clap_gui_resize_hints* hints)
    {
        hints->can_resize_horizontally = true;
        hints->can_resize_vertically = true;
        hints->preserve_aspect_ratio = false;
        hints->aspect_ratio_width = 0;
        hints->aspect_ratio_height = 0;
        return true;
    }
    static bool gui_adjust_size(const clap_plugin* p, uint32_t* w, uint32_t* h) { return BeatsPlugin::From(p)->GuiAdjustSize(w, h); }
    static bool gui_set_size(const clap_plugin* p, uint32_t w, uint32_t h) { return BeatsPlugin::From(p)->GuiSetSize(w, h); }
    static bool gui_set_parent(const clap_plugin* p, const clap_window* window) { return BeatsPlugin::From(p)->GuiSetParent(window); }
    static bool gui_set_transient(const clap_plugin*, const clap_window*) { return false; }
    static void gui_suggest_title(const clap_plugin*, const char*) {}
    static bool gui_show(const clap_plugin* p) { return BeatsPlugin::From(p)->GuiShow(); }
    static bool gui_hide(const clap_plugin* p) { return BeatsPlugin::From(p)->GuiHide(); }
};

namespace
{
const clap_plugin_audio_ports kAudioPorts = {PluginCallbacks::audio_ports_count, PluginCallbacks::audio_ports_get};
const clap_plugin_note_ports kNotePorts = {PluginCallbacks::note_ports_count, PluginCallbacks::note_ports_get};
const clap_plugin_params kParams = {PluginCallbacks::params_count,         PluginCallbacks::params_get_info,
                                    PluginCallbacks::params_get_value,     PluginCallbacks::params_value_to_text,
                                    PluginCallbacks::params_text_to_value, PluginCallbacks::params_flush};
const clap_plugin_state kState = {PluginCallbacks::state_save, PluginCallbacks::state_load};
const clap_plugin_timer_support kTimerSupport = {PluginCallbacks::timer_on_timer};
const clap_plugin_gui kGui = {PluginCallbacks::gui_is_api_supported,
                              PluginCallbacks::gui_get_preferred_api,
                              PluginCallbacks::gui_create,
                              PluginCallbacks::gui_destroy,
                              PluginCallbacks::gui_set_scale,
                              PluginCallbacks::gui_get_size,
                              PluginCallbacks::gui_can_resize,
                              PluginCallbacks::gui_get_resize_hints,
                              PluginCallbacks::gui_adjust_size,
                              PluginCallbacks::gui_set_size,
                              PluginCallbacks::gui_set_parent,
                              PluginCallbacks::gui_set_transient,
                              PluginCallbacks::gui_suggest_title,
                              PluginCallbacks::gui_show,
                              PluginCallbacks::gui_hide};
} // namespace

// =====================================================================================
// lifetime
// =====================================================================================

const clap_plugin_descriptor* BeatsPlugin::Descriptor() { return &kDescriptor; }

const clap_plugin* BeatsPlugin::Create(const clap_host* host)
{
    auto* self = new BeatsPlugin(host);
    return &self->m_plugin;
}

BeatsPlugin::BeatsPlugin(const clap_host* host) : m_host(host)
{
    m_plugin.desc = &kDescriptor;
    m_plugin.plugin_data = this;
    m_plugin.init = PluginCallbacks::init;
    m_plugin.destroy = PluginCallbacks::destroy;
    m_plugin.activate = PluginCallbacks::activate;
    m_plugin.deactivate = PluginCallbacks::deactivate;
    m_plugin.start_processing = PluginCallbacks::start_processing;
    m_plugin.stop_processing = PluginCallbacks::stop_processing;
    m_plugin.reset = PluginCallbacks::reset;
    m_plugin.process = PluginCallbacks::process;
    m_plugin.get_extension = PluginCallbacks::get_extension;
    m_plugin.on_main_thread = PluginCallbacks::on_main_thread;
    for (auto& p : m_params) p.store(0, std::memory_order_relaxed);
    for (int i = 0; i < ParamCount(); ++i) m_params[ParamAt(i).id].store(ParamAt(i).def, std::memory_order_relaxed);
    // each slot's knobs start at the defaults of the first effect they would show
    for (int s = 0; s < kSlots; ++s)
        for (int k = 0; k < 4; ++k) m_params[SlotKnobParam(s, k)].store(FxKnobs(FxType::Distort)[size_t(k)].def, std::memory_order_relaxed);
    m_kitBpmA.store(m_kit.bpm);
}

BeatsPlugin::~BeatsPlugin()
{
    McpHub::Instance().Unregister(this); // its renders end, its calls get an answer
    m_lights.reset();
    m_editor.reset();
    m_renderJobs.Stop();
    m_cloud.reset(); // stops its threads
    m_hostRequests.Shutdown();
}

CloudSession& BeatsPlugin::Cloud()
{
    if (!m_cloud)
    {
        m_cloud = std::make_unique<CloudSession>([this] { m_hostRequests.RequestCallback(); });
        RequestSounds();
    }
    return *m_cloud;
}

bool BeatsPlugin::Init()
{
    m_hostRequests.Init(m_host); // see clap_host_requests.h for the hosts that crash on some requests
    if (m_host && m_host->get_extension)
    {
        m_hostGui = static_cast<const clap_host_gui*>(m_host->get_extension(m_host, CLAP_EXT_GUI));
    }
    m_uiZoom = LoadUiZoom();
    // the pad lights are the standalone app's: in a DAW the controller belongs to the DAW
    const void* standalone = m_host && m_host->get_extension ? m_host->get_extension(m_host, CLAP_WRAPPER_STANDALONE_FEATURES) : nullptr;
    if (standalone)
    {
        m_setup = std::make_unique<StandaloneSetup>(m_host, *static_cast<const clap_wrapper_standalone_features_t*>(standalone));
        if (const auto stop = ReadSetting("stop_control"); stop.is_number_unsigned()) m_stopControl = stop.get<uint32_t>();
    }
    if (standalone)
        if (auto io = MakeMidiIo()) m_lights = std::make_unique<PadLights>(m_engine, std::move(io), LoadPadLights());
    Rebuild();
    McpHub::Instance().Register(this, [this] { m_hostRequests.RequestCallback(); });
    return true;
}

bool BeatsPlugin::Activate(double sampleRate, uint32_t /*minFrames*/, uint32_t maxFrames)
{
    m_sampleRate = sampleRate;
    m_engine.Prepare(sampleRate, maxFrames);
    m_active = true;
    return true;
}

void BeatsPlugin::Deactivate() { m_active = false; }

const void* BeatsPlugin::GetExtension(const char* id)
{
    if (!std::strcmp(id, CLAP_EXT_AUDIO_PORTS)) return &kAudioPorts;
    if (!std::strcmp(id, CLAP_EXT_NOTE_PORTS)) return &kNotePorts;
    if (!std::strcmp(id, CLAP_EXT_PARAMS)) return &kParams;
    if (!std::strcmp(id, CLAP_EXT_STATE)) return &kState;
    if (!std::strcmp(id, CLAP_EXT_TIMER_SUPPORT)) return &kTimerSupport;
    if (!std::strcmp(id, CLAP_EXT_GUI) && EditorWindow::PlatformApi()) return &kGui;
    return nullptr;
}

// =====================================================================================
// audio
// =====================================================================================

double BeatsPlugin::EffectiveBpm() const
{
    const double host = m_hostBpm.load(std::memory_order_relaxed);
    if (m_followHost.load(std::memory_order_relaxed) && host > 0) return std::clamp(host, kMinBpm, kMaxBpm);
    return m_kitBpmA.load(std::memory_order_relaxed);
}

FxSettings BeatsPlugin::CurrentFx() const
{
    FxSettings f;
    auto v = [&](clap_id id) { return float(m_params[id].load(std::memory_order_relaxed)); };
    f.volume = v(kParamVolume);
    for (int s = 0; s < kSlots; ++s)
    {
        f.slotType[s] = FxType(std::clamp(int(v(SlotTypeParam(s)) + 0.5f), 0, int(FxType::Count) - 1));
        for (int k = 0; k < 4; ++k) f.slotKnobs[s][k] = v(SlotKnobParam(s, k));
    }
    f.delayDivision = int(v(kParamDelayTime) + 0.5f);
    f.delayFeedback = v(kParamDelayFeedback);
    f.delayTone = v(kParamDelayTone);
    f.delayMix = v(kParamDelayMix);
    f.reverbSize = v(kParamReverbSize);
    f.reverbTone = v(kParamReverbTone);
    f.reverbPreDelay = v(kParamReverbPreDelay);
    f.reverbMix = v(kParamReverbMix);
    f.compThreshold = v(kParamCompThreshold);
    f.compRatio = v(kParamCompRatio);
    f.compRelease = v(kParamCompRelease);
    f.compMakeup = v(kParamCompMakeup);
    return f;
}

void BeatsPlugin::HandleEvent(const clap_event_header* ev)
{
    if (ev->space_id != CLAP_CORE_EVENT_SPACE_ID) return;
    switch (ev->type)
    {
    case CLAP_EVENT_NOTE_ON:
    {
        const auto* n = reinterpret_cast<const clap_event_note*>(ev);
        if (n->key < 0 || n->key >= 128) break;
        const int velocity = std::max(1, int(std::lround(n->velocity * 127.0)));
        const uint8_t midi[3] = {uint8_t(0x90 | (n->channel & 15)), uint8_t(n->key), uint8_t(velocity)};
        if (TakeControl(midi, 3)) break;
        if (m_lights) m_lights->Note(n->key, velocity, n->channel);
        m_engine.NoteOn(n->key, velocity);
        break;
    }
    case CLAP_EVENT_NOTE_OFF:
    {
        const auto* n = reinterpret_cast<const clap_event_note*>(ev);
        if (n->key >= 0 && n->key < 128) m_engine.NoteOff(n->key);
        break;
    }
    case CLAP_EVENT_NOTE_CHOKE:
    {
        const auto* n = reinterpret_cast<const clap_event_note*>(ev);
        if (n->key < 0) m_engine.AllNotesOff();
        break;
    }
    case CLAP_EVENT_MIDI:
    {
        const auto* m = reinterpret_cast<const clap_event_midi*>(ev);
        const uint8_t status = m->data[0] & 0xF0;
        if (TakeControl(m->data, 3)) break;
        if (status == 0x90)
        {
            if (m_lights && m->data[2]) m_lights->Note(m->data[1] & 0x7F, m->data[2] & 0x7F, m->data[0] & 0x0F);
            m_engine.NoteOn(m->data[1] & 0x7F, m->data[2] & 0x7F); // velocity 0 = note off
        }
        else if (status == 0x80)
            m_engine.NoteOff(m->data[1] & 0x7F);
        else if (status == 0xB0 && (m->data[1] == 120 || m->data[1] == 123))
            m_engine.AllNotesOff();
        break;
    }
    case CLAP_EVENT_MIDI_SYSEX:
    {
        const auto* x = reinterpret_cast<const clap_event_midi_sysex*>(ev);
        if (m_lights) m_lights->Sysex(x->buffer, x->size);
        if (x->buffer) TakeControl(x->buffer, x->size);
        break;
    }
    case CLAP_EVENT_PARAM_VALUE:
    {
        const auto* pv = reinterpret_cast<const clap_event_param_value*>(ev);
        if (pv->param_id < kParamIdEnd && FindParam(pv->param_id))
            m_params[pv->param_id].store(ClampParam(pv->param_id, pv->value), std::memory_order_relaxed);
        break;
    }
    default: break;
    }
}

clap_process_status BeatsPlugin::Process(const clap_process* pr)
{
    FlushUiEvents(pr->out_events);
    const uint32_t frames = pr->frames_count;
    if (pr->audio_outputs_count < 1 || pr->audio_outputs[0].channel_count < 2 || !pr->audio_outputs[0].data32) return CLAP_PROCESS_ERROR;

    // the host's tempo; a change is rendered for on the main thread
    if (pr->transport && (pr->transport->flags & CLAP_TRANSPORT_HAS_TEMPO) && pr->transport->tempo > 0)
    {
        const double t = pr->transport->tempo;
        m_hostBpm.store(t, std::memory_order_relaxed);
        if (std::fabs(t - m_lastHostBpmSeen) > 0.005)
        {
            m_lastHostBpmSeen = t;
            if (m_followHost.load(std::memory_order_relaxed)) m_hostRequests.RequestCallback();
        }
    }
    const double bpm = EffectiveBpm();

    // Live: the song's bars, while it runs and the loops follow its tempo
    SongGrid song;
    constexpr uint32_t kRuns = CLAP_TRANSPORT_IS_PLAYING | CLAP_TRANSPORT_HAS_TEMPO | CLAP_TRANSPORT_HAS_BEATS_TIMELINE;
    if (pr->transport && (pr->transport->flags & kRuns) == kRuns && m_followHost.load(std::memory_order_relaxed))
    {
        const auto& t = *pr->transport;
        song.running = true;
        song.beat = double(t.song_pos_beats) / double(CLAP_BEATTIME_FACTOR);
        if ((t.flags & CLAP_TRANSPORT_HAS_TIME_SIGNATURE) && t.tsig_num > 0 && t.tsig_denom > 0) song.barBeats = 4.0 * t.tsig_num / t.tsig_denom;
        const double bar = double(t.bar_start) / double(CLAP_BEATTIME_FACTOR);
        // clap-wrapper gives no bar number with VST3 (always 0): counted from the song's start then
        const double number = t.bar_number ? double(t.bar_number) : std::round(bar / song.barBeats);
        song.origin = bar - number * song.barBeats;
    }

    m_engine.BeginBlock(frames, bpm, song);
    const uint32_t n = pr->in_events ? pr->in_events->size(pr->in_events) : 0;
    uint32_t pos = 0;
    for (uint32_t i = 0; i < n; ++i)
    {
        const clap_event_header* ev = pr->in_events->get(pr->in_events, i);
        const uint32_t t = std::min(ev->time, frames);
        if (t > pos)
        {
            m_engine.RenderVoices(pos, t);
            pos = t;
        }
        HandleEvent(ev);
    }
    m_engine.RenderVoices(pos, frames);
    m_engine.EndBlock(pr->audio_outputs[0].data32[0], pr->audio_outputs[0].data32[1], frames, CurrentFx(), bpm);
    return CLAP_PROCESS_CONTINUE;
}

// =====================================================================================
// the kit (main thread)
// =====================================================================================

const SoundInfo* BeatsPlugin::Info(const std::string& assetId) const
{
    const auto it = m_info.find(assetId);
    return it == m_info.end() ? nullptr : &it->second;
}

AudioPtr BeatsPlugin::Sound(const std::string& assetId) const
{
    const auto it = m_sounds.find(assetId);
    return it == m_sounds.end() ? nullptr : it->second;
}

int BeatsPlugin::SliceCount(const std::string& assetId) const
{
    const auto it = m_slices.find(assetId);
    return it == m_slices.end() ? 0 : it->second;
}

void BeatsPlugin::SetBank(int bank) { m_bank = std::clamp(bank, 0, kBanks - 1); }
void BeatsPlugin::Select(int index) { m_selected = std::clamp(index, 0, kPadsPerBank - 1); }

void BeatsPlugin::MarkHostDirty()
{
    m_hostRequests.MarkDirty();
}

void BeatsPlugin::MarkDirty()
{
    m_dirty = true;
    MarkHostDirty();
}

void BeatsPlugin::EditPad(int pad, const std::function<void(Pad&)>& edit, bool newStep)
{
    if (pad < 0 || pad >= kPads) return;
    Pad changed = m_kit.pads[size_t(pad)];
    edit(changed);
    if (SamePad(changed, m_kit.pads[size_t(pad)])) return;
    RecordUndo("pad:" + std::to_string(pad), !newStep);
    m_kit.pads[size_t(pad)] = std::move(changed);
    MarkDirty();
    Rebuild();
}

bool BeatsPlugin::ChangeKit(const std::string& key, const std::function<void(KitData&)>& edit, std::map<std::string, SoundInfo> info)
{
    m_kit.volume = float(ParamValue(kParamVolume));
    KitData changed = m_kit;
    edit(changed);
    // the tempo and the master volume have ways of their own (SetKitBpm, SetVolumeFromUi)
    changed.bpm = m_kit.bpm;
    changed.volume = m_kit.volume;
    if (KitToJson(changed, false) == KitToJson(m_kit, false)) return false;
    for (auto& [id, s] : info) m_info[id] = std::move(s);
    RecordUndo(key, false);
    m_kit = std::move(changed);
    MarkDirty();
    Rebuild();
    return true;
}

void BeatsPlugin::AssignSound(int pad, const std::string& assetId, const SoundInfo& info)
{
    if (pad < 0 || pad >= kPads) return;
    m_info[assetId] = info;
    RecordUndo("sound", false);
    SetSound(m_kit.pads[size_t(pad)], assetId);
    MarkDirty();
    Rebuild();
    PreviewPad(pad);
}

int BeatsPlugin::AssignFiles(int pad, const std::vector<std::string>& paths)
{
    if (pad < 0 || pad >= kPads) return 0;
    const int bankEnd = (pad / kPadsPerBank + 1) * kPadsPerBank;
    if (std::any_of(paths.begin(), paths.end(), [](const std::string& f) { return IsAudioFileName(f); })) RecordUndo("files", false);
    int placed = 0;
    for (const auto& path : paths)
    {
        if (!IsAudioFileName(path)) continue;
        const int target = pad + placed;
        if (target >= bankEnd) break;
        const std::string id = "file:" + path;
        SoundInfo info;
        const size_t slash = path.find_last_of("/\\");
        info.title = path.substr(slash == std::string::npos ? 0 : slash + 1);
        if (const size_t dot = info.title.find_last_of('.'); dot != std::string::npos) info.title.resize(dot);
        info.publisher = "Your computer";
        m_info[id] = info;
        SetSound(m_kit.pads[size_t(target)], id);
        ++placed;
    }
    if (placed)
    {
        MarkDirty();
        Rebuild();
        PreviewPad(pad);
    }
    return placed;
}

void BeatsPlugin::ClearPad(int pad)
{
    EditPad(pad, [](Pad& p) { SetSound(p, {}); }, true);
    m_engine.Hush(pad);
}

void BeatsPlugin::MovePad(int from, int to, bool copy)
{
    if (from < 0 || from >= kPads || to < 0 || to >= kPads || from == to) return;
    RecordUndo("move", false);
    Pad& src = m_kit.pads[size_t(from)];
    Pad& dst = m_kit.pads[size_t(to)];
    const Pad moved = src;
    if (copy)
        CopySound(moved, dst);
    else if (dst.HasSound())
    {
        // nothing is lost: the two pads trade sounds
        CopySound(dst, src);
        CopySound(moved, dst);
    }
    else
    {
        CopySound(moved, dst);
        CopySound(DefaultPad(from / kPadsPerBank, from % kPadsPerBank), src);
    }
    MarkDirty();
    Rebuild();
}

void BeatsPlugin::SetKitTitle(const std::string& title)
{
    if (title == m_meta.title) return;
    m_meta.title = title;
    MarkDirty();
}

void BeatsPlugin::SetKitVisibility(const std::string& visibility)
{
    if (visibility == m_meta.visibility) return;
    m_meta.visibility = visibility;
    MarkDirty();
}

void BeatsPlugin::SetVolumeFromUi(double v, bool gestureEnd)
{
    if (ClampParam(kParamVolume, v) != ParamValue(kParamVolume)) RecordUndo("volume", true);
    SetParamFromUi(kParamVolume, v);
    m_kit.volume = float(ParamValue(kParamVolume));
    if (gestureEnd) MarkDirty();
}

void BeatsPlugin::SetKitBpm(double bpm)
{
    if (!std::isfinite(bpm)) return;
    bpm = std::round(std::clamp(bpm, kMinBpm, kMaxBpm) * 10.0) / 10.0;
    if (bpm == m_kit.bpm) return;
    RecordUndo("bpm", true);
    m_kit.bpm = bpm;
    m_kitBpmA.store(bpm, std::memory_order_relaxed);
    MarkDirty();
    Rebuild();
}

void BeatsPlugin::SetFollowHost(bool on)
{
    m_followHost.store(on, std::memory_order_relaxed);
    MarkHostDirty();
    Rebuild();
}

void BeatsPlugin::SetLive(bool on)
{
    if (on == m_kit.live) return;
    RecordUndo("live", false);
    m_kit.live = on;
    MarkDirty();
    Rebuild();
}

void BeatsPlugin::SetLiveStart(LiveStep step)
{
    if (step == m_kit.liveStart || step == LiveStep::Auto || step == LiveStep::Off) return;
    RecordUndo("live_start", true);
    m_kit.liveStart = step;
    MarkDirty();
    Rebuild();
}

void BeatsPlugin::SetKitKey(const std::string& key)
{
    MusicalKey k;
    const std::string name = ParseKey(key, k) ? KeyName(k) : std::string();
    if (name == m_kit.key) return;
    RecordUndo("key", false);
    m_kit.key = name;
    MarkDirty();
    Rebuild();
}

int BeatsPlugin::TuneAllToKey()
{
    std::vector<int> pads;
    for (int i = 0; i < kPads; ++i)
    {
        const Pad& p = m_kit.pads[size_t(i)];
        const SoundInfo* s = p.HasSound() ? Info(p.assetId) : nullptr;
        MusicalKey k;
        if (!s || !ParseKey(s->key, k)) continue;
        switch (PadTypeOf(s->instrumentPaths, s->title))
        {
        case PadType::Kick:
        case PadType::Snare:
        case PadType::Clap:
        case PadType::Hat:
        case PadType::Cymbal:
        case PadType::Perc: continue;
        default: pads.push_back(i);
        }
    }
    ChangeKit("auto_key", [&](KitData& kit) {
        for (const int i : pads) kit.pads[size_t(i)].autoKey = true;
    });
    return int(pads.size());
}

LiveStep BeatsPlugin::LiveStepOfPad(int pad) const { return LiveStepOf(m_kit, pad, Info(m_kit.pads[size_t(pad)].assetId)); }

void BeatsPlugin::PreviewPad(int pad)
{
    // in Live a hit would switch the pad on or off; one that plays takes the change as it repeats
    if (LiveStepOfPad(pad) != LiveStep::Off) return;
    // a latched loop: only one that plays goes on with the change
    const Pad& p = m_kit.pads[size_t(pad)];
    if (p.mode == PadMode::Loop && p.latch && m_engine.Playhead(pad) < 0) return;
    m_engine.Hush(pad);
    m_engine.PadDown(pad, 110);
}

void BeatsPlugin::Audition(const std::string& assetId, const std::string& previewUrl)
{
    m_engine.StopAudition();
    m_auditionId = assetId;
    m_audition.reset();
    Cloud().RequestPreview(assetId, previewUrl);
}

void BeatsPlugin::AuditionLocal(AudioPtr audio, bool loop)
{
    m_auditionId.clear();
    m_audition = std::move(audio);
    ++m_auditionSerial;
    Rebuild();
    m_engine.PlayAudition(m_auditionSerial, loop);
}

void BeatsPlugin::AssignOrangator(int pad, AudioPtr audio, SoundInfo sound)
{
    if (pad < 0 || pad >= kPads || !audio || !audio->Frames() || sound.orangatorPatch.empty()) return;
    m_status = "Saving Orangator sample...";
    Cloud().StoreOrangator(pad, m_kitGeneration, m_kit.pads[size_t(pad)].assetId, std::move(audio), std::move(sound));
}

void BeatsPlugin::StopAudition()
{
    m_auditionId.clear();
    m_audition.reset();
    m_engine.StopAudition();
    if (m_cloud) m_cloud->EndPreview();
}

void BeatsPlugin::NewKit()
{
    KitMeta meta;
    ApplyKitData(EmptyKit(), meta, {});
    m_kitFile.clear();
}

void BeatsPlugin::ApplyKitData(KitData kit, const KitMeta& meta, std::map<std::string, SoundInfo> info)
{
    ++m_kitGeneration;
    m_kit = std::move(kit);
    m_meta = meta;
    for (auto& [id, s] : info) m_info[id] = std::move(s);
    m_kitBpmA.store(m_kit.bpm, std::memory_order_relaxed);
    // the kit's volume is the master volume parameter
    m_params[kParamVolume].store(m_kit.volume, std::memory_order_relaxed);
    PushUiEvent(UiEvent::Value, kParamVolume, m_kit.volume);
    m_hostRequests.RescanParams(CLAP_PARAM_RESCAN_VALUES);
    m_dirty = false;
    MarkHostDirty();
    m_engine.StopAll();
    // another kit: its history starts here
    m_undo.clear();
    m_redo.clear();
    m_undoKey.clear();
    Rebuild();
}

void BeatsPlugin::RecordUndo(const std::string& key, bool merge)
{
    const auto now = std::chrono::steady_clock::now();
    // a knob drag, a paint over pads, quick clicks: one step while the edits keep coming
    if (merge && !m_undo.empty() && key == m_undoKey && now - m_undoAt < std::chrono::milliseconds(1200))
    {
        m_undoAt = now;
        return;
    }
    m_kit.volume = float(ParamValue(kParamVolume));
    m_undo.push_back({m_kit, key});
    while (m_undo.size() > kUndoSteps) m_undo.pop_front();
    m_redo.clear();
    m_undoKey = key;
    m_undoAt = now;
}

void BeatsPlugin::StepHistory(bool redo)
{
    auto& from = redo ? m_redo : m_undo;
    auto& to = redo ? m_undo : m_redo;
    if (from.empty()) return;
    UndoStep step = std::move(from.back());
    from.pop_back();
    m_kit.volume = float(ParamValue(kParamVolume));
    // the pad it changes, to show it (a move changes two: the one in the open bank first)
    int changed = -1;
    for (int i = 0; i < kPads; ++i)
        if (!SamePad(m_kit.pads[size_t(i)], step.kit.pads[size_t(i)]) && (changed < 0 || (changed / kPadsPerBank != m_bank && i / kPadsPerBank == m_bank)))
            changed = i;
    std::string what;
    if (step.key == "auto_key")
        what = "the tuning to the key";
    else if (changed >= 0)
    {
        char name[8];
        std::snprintf(name, sizeof name, "%c%02d", 'A' + changed / kPadsPerBank, changed % kPadsPerBank + 1);
        what = std::string("pad ") + name;
        m_bank = changed / kPadsPerBank;
        m_selected = changed % kPadsPerBank;
    }
    else if (step.kit.bpm != m_kit.bpm)
        what = "the tempo";
    else if (step.key == "volume")
        what = "the master volume";
    else if (step.key == "key")
        what = "the key";
    else if (step.key == "pattern")
        what = "the pattern";
    else if (step.key == "live")
        what = "Live";
    else if (step.key == "live_start")
        what = "the step of Live";
    to.push_back({m_kit, step.key});
    // the master volume comes back only with its own steps: the host may automate it meanwhile
    const float volume = m_kit.volume;
    m_kit = std::move(step.kit);
    if (step.key == "volume" && m_kit.volume != volume)
    {
        ChangeParamFromUi(kParamVolume, m_kit.volume);
        m_kit.volume = float(ParamValue(kParamVolume));
    }
    else
        m_kit.volume = volume;
    m_kitBpmA.store(m_kit.bpm, std::memory_order_relaxed);
    m_undoKey.clear();
    m_status = std::string(redo ? "Redone" : "Undone") + (what.empty() ? "" : ": " + what);
    MarkDirty();
    Rebuild();
}

json BeatsPlugin::KitFileContents() const
{
    json j;
    j["format"] = "sample.cloud kit";
    j["title"] = m_meta.title.empty() ? "Untitled kit" : m_meta.title;
    j["visibility"] = m_meta.visibility;
    if (!m_meta.id.empty()) j["id"] = m_meta.id;
    j["kit"] = KitToJson(m_kit, false);
    json sounds = json::object();
    for (const auto& p : m_kit.pads)
        if (p.HasSound())
            if (const SoundInfo* s = Info(p.assetId)) sounds[p.assetId] = SoundToJson(*s);
    j["sounds"] = std::move(sounds);
    return j;
}

int BeatsPlugin::LocalFilePads() const
{
    int n = 0;
    for (const auto& p : m_kit.pads) n += p.IsLocalFile() ? 1 : 0;
    return n;
}

void BeatsPlugin::SaveKit(bool asNew, bool uploadFiles, const std::string& overId)
{
    m_kit.volume = float(ParamValue(kParamVolume));
    CloudSession::SaveRequest rq;
    rq.id = !overId.empty() ? overId : !asNew && !m_meta.id.empty() && m_meta.editable ? m_meta.id : std::string();
    rq.title = m_meta.title.empty() ? "Untitled kit" : m_meta.title;
    rq.visibility = m_meta.visibility;
    rq.kit = m_kit;
    rq.fileContents = KitFileContents();
    rq.uploadFiles = uploadFiles;
    m_status.clear();
    Cloud().SaveKit(std::move(rq));
}

void BeatsPlugin::SaveKitFile()
{
    m_kit.volume = float(ParamValue(kParamVolume));
    CloudSession::SaveRequest rq;
    rq.title = m_meta.title.empty() ? "Untitled kit" : m_meta.title;
    rq.fileContents = KitFileContents();
    rq.toFile = true;
    m_status.clear();
    Cloud().SaveKit(std::move(rq));
}

void BeatsPlugin::DeleteKit()
{
    if (!m_meta.id.empty() && m_meta.editable)
        Cloud().DeleteKit(m_meta.id, {});
    else if (!m_kitFile.empty())
        Cloud().DeleteKit({}, m_kitFile);
    else
        return;
    NewKit();
}

void BeatsPlugin::DeleteKit(const std::string& id, const std::string& path)
{
    const bool open = (!id.empty() && id == m_meta.id) || (!path.empty() && path == m_kitFile);
    if (open)
        return DeleteKit();
    Cloud().DeleteKit(id, path);
}

// =====================================================================================
// sounds, renders, the program (main thread)
// =====================================================================================

void BeatsPlugin::RequestSounds()
{
    if (!m_cloud) return;
    for (const auto& p : m_kit.pads)
    {
        if (!p.HasSound() || m_sounds.count(p.assetId)) continue;
        if (p.IsLocalFile())
            m_cloud->RequestLocalFile(p.assetId, Info(p.assetId));
        else
        {
            const SoundInfo* info = Info(p.assetId);
            m_cloud->RequestSound(p.assetId, info ? *info : SoundInfo{});
        }
    }
}

uint32_t BeatsPlugin::ControlOf(const uint8_t* d, size_t size)
{
    if (size < 1) return 0;
    if (d[0] == 0xF0) return size == 6 && d[1] == 0x7F && d[3] == 0x06 ? 0xF0u | uint32_t(d[4]) << 8 : 0; // MIDI Machine Control
    if (d[0] == 0xFA || d[0] == 0xFB || d[0] == 0xFC) return d[0];
    if (size < 2) return 0;
    switch (d[0] & 0xF0)
    {
    case 0x90: return size > 2 && d[2] ? uint32_t(d[0]) | uint32_t(d[1] & 127) << 8 : 0;
    case 0xB0: return size > 2 && d[2] && d[1] < 120 ? uint32_t(d[0]) | uint32_t(d[1] & 127) << 8 : 0;
    case 0xC0: return uint32_t(d[0]) | uint32_t(d[1] & 127) << 8;
    default: return 0;
    }
}

std::string BeatsPlugin::ControlName(uint32_t c)
{
    const int number = int(c >> 8 & 127);
    const std::string channel = ", channel " + std::to_string((c & 15) + 1);
    switch (c & 0xFF)
    {
    case 0: return {};
    case 0xF0: return number == 1 ? "MMC Stop" : number == 2 ? "MMC Play" : "MMC " + std::to_string(number);
    case 0xFA: return "MIDI Start";
    case 0xFB: return "MIDI Continue";
    case 0xFC: return "MIDI Stop";
    default: break;
    }
    if ((c & 0xF0) == 0x90) return "Note " + NoteName(number) + channel;
    return ((c & 0xF0) == 0xB0 ? "CC " : "Program ") + std::to_string(number) + channel;
}

bool BeatsPlugin::TakeControl(const uint8_t* data, size_t size)
{
    const bool learn = m_stopLearn.load(std::memory_order_relaxed);
    const uint32_t stop = m_stopControl.load(std::memory_order_relaxed);
    if (!learn && !stop) return false;
    const uint32_t control = ControlOf(data, size);
    if (!control) return false;
    if (learn)
    {
        m_stopControl.store(control, std::memory_order_relaxed);
        m_stopLearn.store(false, std::memory_order_relaxed);
        return true;
    }
    if (control != stop) return false;
    m_engine.AllNotesOff();
    return true;
}

std::string BeatsPlugin::PadTitle(const Pad& p) const
{
    if (p.stop != StopPad::None && !p.HasSound()) return "STOP";
    if (!p.HasSound()) return {};
    if (const SoundInfo* s = Info(p.assetId); s && !s->title.empty()) return s->title;
    if (!p.IsLocalFile()) return p.assetId;
    const std::string name = p.assetId.substr(5);
    const size_t slash = name.find_last_of("/\\");
    return slash == std::string::npos ? name : name.substr(slash + 1);
}

uint32_t BeatsPlugin::PadColor(int pad) const
{
    const Pad& p = m_kit.pads[size_t(pad)];
    if (!p.HasSound()) return p.stop != StopPad::None ? 0xE0463Cu : 0;
    static const std::vector<std::string> kNoPaths;
    const SoundInfo* info = Info(p.assetId);
    return PadTypeColor(PadTypeOf(info ? info->instrumentPaths : kNoPaths, PadTitle(p)));
}

void BeatsPlugin::UpdateLights()
{
    if (!m_lights) return;
    PadLights::Looks looks;
    for (int i = 0; i < kPads; ++i)
    {
        const Pad& p = m_kit.pads[size_t(i)];
        const uint32_t color = PadColor(i);
        looks[size_t(i)] = {p.note, color ? color : 0x4fb3ffu, p.HasSound() || p.stop != StopPad::None, p.mode == PadMode::Loop && p.latch};
    }
    m_lights->SetLooks(looks);
}

void BeatsPlugin::Rebuild()
{
    UpdateLights();
    // the sounds come through the cloud session; a plugin scan (no sounds) never starts it
    if (std::any_of(m_kit.pads.begin(), m_kit.pads.end(), [](const Pad& p) { return p.HasSound(); })) Cloud();
    RequestSounds();
    const double bpm = EffectiveBpm();
    m_renderedForBpm = bpm;
    auto prog = std::make_unique<Program>();
    prog->live = m_kit.live;
    struct Job
    {
        std::string key, id;
        LoopRender render;
        AudioPtr base;
    };
    std::vector<Job> jobs;
    for (int i = 0; i < kPads; ++i)
    {
        const SoundInfo* info = Info(m_kit.pads[size_t(i)].assetId);
        const Pad p = PadAsPlayed(m_kit, i, info);
        const double soundBpm = info ? info->bpm : 0;
        const LiveStep step = LiveStepOf(m_kit, i, info);
        const bool loop = step != LiveStep::Off && IsLoopPad(p, info);
        prog->pads[size_t(i)] = p;
        prog->liveStep[size_t(i)] = step;
        prog->liveLoop[size_t(i)] = loop;
        if (!p.HasSound()) continue;
        AudioPtr base = Sound(p.assetId);
        prog->base[size_t(i)] = base;
        prog->play[size_t(i)] = base;
        // as long on the grid at every tempo: from the sound itself
        if (loop && base) prog->liveBeats[size_t(i)] = LiveLoopBeats(std::fabs(p.end - p.start) * double(base->Frames()) / base->sampleRate, FeltBpm(p, soundBpm));
        prog->soundBpm[size_t(i)] = soundBpm;
        const LoopRender render = LoopRenderFor(p, soundBpm, bpm);
        if (!base || !render) continue;
        const std::string key = RenderKey(p.assetId, render);
        if (auto it = m_renders.find(key); it != m_renders.end())
        {
            prog->play[size_t(i)] = it->second;
            prog->renderedBpm[size_t(i)] = bpm;
            // used again: it moves to the newest end
            m_renderOrder.erase(std::remove(m_renderOrder.begin(), m_renderOrder.end(), key), m_renderOrder.end());
            m_renderOrder.push_back(key);
        }
        else if (!m_renderWanted.count(key))
        {
            // until it is rendered the pad plays the loop at its own tempo, as on the site
            m_renderWanted[key] = true;
            jobs.push_back({key, p.assetId, render, base});
        }
    }
    prog->audition = m_audition;
    prog->auditionSerial = m_auditionSerial;
    m_engine.Publish(std::move(prog));
    m_engine.CollectGarbage();

    if (!jobs.empty())
    {
        // one job renders what this program wants; a newer rebuild replaces it if it has not started
        m_renderJobs.Post([this, jobs] {
            for (const auto& j : jobs)
            {
                int slices = 0;
                AudioPtr out = RenderLoop(*j.base, j.render, &slices);
                {
                    std::lock_guard<std::mutex> lock(m_renderMutex);
                    m_renderDone.push_back({j.key, j.id, out, slices});
                }
                m_hostRequests.RequestCallback();
            }
        });
    }
}

void BeatsPlugin::PurgeUnused()
{
    std::set<std::string> used;
    for (const auto& p : m_kit.pads)
        if (p.HasSound()) used.insert(p.assetId);
    // a buffer goes when no pad uses it and nobody else holds it (a playing voice, a program)
    for (auto it = m_sounds.begin(); it != m_sounds.end();)
    {
        if (!used.count(it->first) && it->second.use_count() == 1)
            it = m_sounds.erase(it);
        else
            ++it;
    }
    // the newest 24 renders are kept
    while (m_renderOrder.size() > 24)
    {
        const std::string key = m_renderOrder.front();
        const auto it = m_renders.find(key);
        if (it != m_renders.end() && it->second.use_count() > 1) break; // still playing: later
        m_renderOrder.erase(m_renderOrder.begin());
        if (it != m_renders.end()) m_renders.erase(it);
    }
}

void BeatsPlugin::OnMainThread()
{
    bool rebuild = false;
    if (m_cloud)
    {
        for (auto& r : m_cloud->TakeResults())
        {
            switch (r.type)
            {
            case CloudSession::Result::Type::Sound:
                if (r.audio)
                {
                    m_sounds[r.assetId] = r.audio;
                    if (SoundInfo* s = m_info.count(r.assetId) ? &m_info[r.assetId] : nullptr)
                        if (s->durationMs <= 0) s->durationMs = int64_t(r.audio->Seconds() * 1000);
                    rebuild = true;
                }
                break;
            case CloudSession::Result::Type::Preview:
                if (r.assetId == m_auditionId && r.audio)
                {
                    m_audition = r.audio;
                    ++m_auditionSerial;
                    rebuild = true;
                    m_engine.PlayAudition(m_auditionSerial); // after the program with it (queued behind Publish)
                }
                break;
            case CloudSession::Result::Type::Info:
                if (auto it = m_info.find(r.assetId); it != m_info.end())
                {
                    it->second.bpm = r.info.bpm;
                    if (it->second.key.empty()) it->second.key = r.info.key;
                    rebuild = true;
                }
                break;
            case CloudSession::Result::Type::Orangator:
            {
                // A different kit can arrive while the WAV is being written.
                if (r.pad < 0 || r.pad >= kPads || r.kitGeneration != m_kitGeneration ||
                    m_kit.pads[size_t(r.pad)].assetId != r.expectedAsset)
                {
                    m_status = "Pad changed. Orangator sample was not assigned.";
                    break;
                }
                if (!r.audio) { m_status = "Could not save Orangator sample. Pad unchanged."; break; }
                m_sounds[r.assetId] = r.audio;
                if (r.assetId == r.expectedAsset)
                {
                    // Re-applying an unchanged patch keeps trim markers and undo history.
                    m_info[r.assetId] = r.info;
                    rebuild = true;
                }
                else AssignSound(r.pad, r.assetId, r.info);
                m_status = "Orangator: " + r.info.title;
                break;
            }
            case CloudSession::Result::Type::Generated:
                // a sound the user generated, onto the pad it was sent to
                m_sounds.erase(r.assetId);
                AssignSound(r.pad, r.assetId, r.info);
                break;
            case CloudSession::Result::Type::Kit:
            {
                KitMeta meta;
                std::map<std::string, SoundInfo> info;
                KitData kit;
                if (r.kit)
                {
                    const auto& k = *r.kit;
                    kit = KitFromJson(k.data);
                    meta.id = k.summary.id;
                    meta.title = k.summary.title;
                    meta.visibility = k.summary.visibility.empty() ? "private" : k.summary.visibility;
                    meta.editable = k.editable;
                    meta.owner = k.summary.owner.handle.empty() ? k.summary.owner.name : k.summary.owner.handle;
                    for (const auto& [id, s] : k.sounds)
                    {
                        SoundInfo si;
                        if (s)
                        {
                            si.title = s->title;
                            si.packTitle = s->packTitle;
                            si.publisher = s->publisher;
                            si.sampleType = s->sampleType;
                            si.key = s->key;
                            si.durationMs = s->durationMs;
                            si.bpm = LoopTempo(s->title, s->sampleType, s->bpm, s->durationMs);
                            si.sizeBytes = s->sizeBytes;
                            si.audioUrl = s->audioUrl;
                            si.previewUrl = s->previewUrl;
                            si.instrumentPaths = s->instrumentPaths;
                        }
                        else
                        {
                            const auto u = k.unavailable.find(id);
                            si.unavailable = u == k.unavailable.end() ? "removed" : u->second;
                        }
                        info[id] = si;
                    }
                    m_kitFile.clear();
                    int missing = 0;
                    for (const auto& [id, s] : k.sounds) missing += s ? 0 : 1;
                    m_status = missing ? std::to_string(missing) + " sound(s) of this kit are not available to you." : "";
                }
                else
                {
                    const json& j = r.kitFile;
                    kit = KitFromJson(j.value("kit", json::object()));
                    meta.title = j.value("title", std::string());
                    meta.visibility = j.value("visibility", std::string("private"));
                    meta.id = j.value("id", std::string());
                    meta.editable = true;
                    if (const auto s = j.find("sounds"); s != j.end() && s->is_object())
                        for (auto it = s->begin(); it != s->end(); ++it) info[it.key()] = SoundFromJson(*it);
                    m_kitFile = r.kitPath;
                    m_status.clear();
                }
                ApplyKitData(std::move(kit), meta, std::move(info));
                break;
            }
            case CloudSession::Result::Type::KitSaved:
                // pads whose files went up play the same sound under its sample.cloud id from now on
                for (auto& p : m_kit.pads)
                {
                    const auto up = r.uploaded.find(p.assetId);
                    if (up == r.uploaded.end()) continue;
                    if (const auto s = m_sounds.find(up->first); s != m_sounds.end()) m_sounds[up->second] = s->second;
                    if (const auto i = m_info.find(up->first); i != m_info.end()) m_info[up->second] = i->second;
                    if (r.kit)
                        if (const auto k = r.kit->sounds.find(up->second); k != r.kit->sounds.end() && k->second)
                        {
                            SoundInfo& si = m_info[up->second];
                            si.audioUrl = k->second->audioUrl;
                            si.previewUrl = k->second->previewUrl;
                            if (k->second->sizeBytes) si.sizeBytes = k->second->sizeBytes;
                        }
                    p.assetId = up->second;
                    rebuild = true;
                }
                // the history plays the uploaded files under their new ids too
                for (auto* steps : {&m_undo, &m_redo})
                    for (auto& st : *steps)
                        for (auto& p : st.kit.pads)
                            if (const auto up = r.uploaded.find(p.assetId); up != r.uploaded.end()) p.assetId = up->second;
                if (r.kitId.empty() && r.kitPath.empty())
                {
                    if (!r.uploaded.empty()) MarkDirty(); // not saved, but the pads changed
                    break;
                }
                if (!r.kitId.empty())
                {
                    m_meta.id = r.kitId;
                    m_meta.editable = true;
                    m_meta.owner.clear();
                }
                if (!r.kitPath.empty()) m_kitFile = r.kitPath;
                ++m_kitSaves;
                m_dirty = false;
                MarkHostDirty();
                break;
            }
        }
        // the preview played to its end: its row shows play again
        if (m_audition && !m_auditionId.empty() && m_engine.AuditionStarted() == m_auditionSerial && !m_engine.AuditionSounding())
        {
            m_cloud->EndPreview(m_auditionId);
            m_auditionId.clear();
            m_audition.reset();
        }
    }
    {
        std::vector<RenderDone> done;
        {
            std::lock_guard<std::mutex> lock(m_renderMutex);
            done.swap(m_renderDone);
        }
        for (auto& d : done)
        {
            m_renderWanted.erase(d.key);
            if (!d.audio) continue;
            m_renders[d.key] = d.audio;
            m_renderOrder.push_back(d.key);
            if (d.slices) m_slices[d.assetId] = d.slices;
            rebuild = true;
        }
    }
    // a new tempo from the host
    if (std::fabs(EffectiveBpm() - m_renderedForBpm) > 0.005) rebuild = true;
    if (rebuild) Rebuild();
    // signed in since: sounds that waited for it
    if (m_cloud) RequestSounds();
    m_engine.CollectGarbage();
    PurgeUnused();
    McpHub::Instance().Pump();
}

// =====================================================================================
// parameters
// =====================================================================================

double BeatsPlugin::ParamValue(clap_id id) const
{
    return id < kParamIdEnd ? m_params[id].load(std::memory_order_relaxed) : 0.0;
}

uint32_t BeatsPlugin::ParamsCount() const { return uint32_t(ParamCount()); }

bool BeatsPlugin::ParamsGetInfo(uint32_t index, clap_param_info* info) const
{
    if (index >= uint32_t(ParamCount())) return false;
    const ParamSpec& p = ParamAt(int(index));
    std::memset(info, 0, sizeof(*info));
    info->id = p.id;
    info->flags = CLAP_PARAM_IS_AUTOMATABLE | (p.stepped ? CLAP_PARAM_IS_STEPPED : 0u);
    if (p.stepped && p.id != kParamDelayTime) info->flags |= CLAP_PARAM_IS_ENUM;
    info->cookie = nullptr;
    std::snprintf(info->name, sizeof(info->name), "%s", p.name);
    std::snprintf(info->module, sizeof(info->module), "%s", p.module);
    info->min_value = p.min;
    info->max_value = p.max;
    info->default_value = p.def;
    return true;
}

bool BeatsPlugin::ParamsGetValue(clap_id id, double* value) const
{
    if (!FindParam(id)) return false;
    *value = ParamValue(id);
    return true;
}

bool BeatsPlugin::ParamsValueToText(clap_id id, double value, char* out, uint32_t size) const
{
    if (!FindParam(id)) return false;
    int slotType = -1;
    if (id >= kParamSlot0 && id < kParamSlot0 + kSlots * 5 && (id - kParamSlot0) % 5 != 0)
        slotType = int(ParamValue(clap_id(kParamSlot0 + (id - kParamSlot0) / 5 * 5)) + 0.5);
    std::snprintf(out, size, "%s", ParamText(id, value, slotType).c_str());
    return true;
}

bool BeatsPlugin::ParamsTextToValue(clap_id id, const char* text, double* value) const
{
    const ParamSpec* p = FindParam(id);
    if (!p || !text) return false;
    char* end = nullptr;
    const double v = std::strtod(text, &end);
    if (end == text) return false;
    *value = ClampParam(id, v);
    return true;
}

void BeatsPlugin::ParamsFlush(const clap_input_events* in, const clap_output_events* out)
{
    const uint32_t n = in ? in->size(in) : 0;
    for (uint32_t i = 0; i < n; ++i)
    {
        const clap_event_header* ev = in->get(in, i);
        if (ev->space_id == CLAP_CORE_EVENT_SPACE_ID && ev->type == CLAP_EVENT_PARAM_VALUE) HandleEvent(ev);
    }
    FlushUiEvents(out);
}

void BeatsPlugin::PushUiEvent(UiEvent::Type type, clap_id param, double value)
{
    const uint32_t w = m_uiWrite.load(std::memory_order_relaxed);
    const uint32_t r = m_uiRead.load(std::memory_order_acquire);
    if (w - r >= kUiQueueSize) return; // full: the host is not processing; drop
    m_uiQueue[w % kUiQueueSize] = UiEvent{type, param, value};
    m_uiWrite.store(w + 1, std::memory_order_release);
}

void BeatsPlugin::FlushUiEvents(const clap_output_events* out)
{
    uint32_t r = m_uiRead.load(std::memory_order_relaxed);
    const uint32_t w = m_uiWrite.load(std::memory_order_acquire);
    for (; r != w; ++r)
    {
        const UiEvent ev = m_uiQueue[r % kUiQueueSize];
        if (!out) continue;
        if (ev.type == UiEvent::Value)
        {
            clap_event_param_value pv{};
            pv.header.size = sizeof(pv);
            pv.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
            pv.header.type = CLAP_EVENT_PARAM_VALUE;
            pv.param_id = ev.param;
            pv.note_id = -1;
            pv.port_index = -1;
            pv.channel = -1;
            pv.key = -1;
            // The value now, not the one queued: the queue can sit for a while (no process, no
            // flush), and the host may have set the parameter since. Sending the queued value
            // would undo the host's change (auval: "did not retain set value when Initialized").
            pv.value = ParamValue(ev.param);
            out->try_push(out, &pv.header);
        }
        else
        {
            clap_event_param_gesture g{};
            g.header.size = sizeof(g);
            g.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
            g.header.type = uint16_t(ev.type == UiEvent::GestureBegin ? CLAP_EVENT_PARAM_GESTURE_BEGIN : CLAP_EVENT_PARAM_GESTURE_END);
            g.param_id = ev.param;
            out->try_push(out, &g.header);
        }
    }
    m_uiRead.store(r, std::memory_order_release);
}

void BeatsPlugin::BeginGesture(clap_id id)
{
    if (!FindParam(id)) return;
    PushUiEvent(UiEvent::GestureBegin, id, 0.0);
    m_hostRequests.RequestParamFlush();
}

void BeatsPlugin::SetParamFromUi(clap_id id, double value)
{
    if (!FindParam(id)) return;
    value = ClampParam(id, value);
    m_params[id].store(value, std::memory_order_relaxed);
    PushUiEvent(UiEvent::Value, id, value);
    m_hostRequests.RequestParamFlush();
}

void BeatsPlugin::EndGesture(clap_id id)
{
    if (!FindParam(id)) return;
    PushUiEvent(UiEvent::GestureEnd, id, 0.0);
    m_hostRequests.RequestParamFlush();
    MarkHostDirty();
}

void BeatsPlugin::ChangeParamFromUi(clap_id id, double value)
{
    BeginGesture(id);
    SetParamFromUi(id, value);
    EndGesture(id);
}

// =====================================================================================
// state
// =====================================================================================

bool BeatsPlugin::StateSaveToString(std::string& out)
{
    m_kit.volume = float(ParamValue(kParamVolume));
    json j;
    j["format"] = kStateFormat;
    j["version"] = 1;
    j["kit"] = KitToJson(m_kit, false);
    j["meta"] = {{"id", m_meta.id}, {"title", m_meta.title}, {"visibility", m_meta.visibility}, {"editable", m_meta.editable}, {"owner", m_meta.owner}};
    json sounds = json::object();
    for (const auto& p : m_kit.pads)
        if (p.HasSound())
            if (const SoundInfo* s = Info(p.assetId)) sounds[p.assetId] = SoundToJson(*s);
    j["sounds"] = std::move(sounds);
    json params = json::object();
    for (int i = 0; i < ParamCount(); ++i) params[ParamAt(i).key] = ParamValue(ParamAt(i).id);
    j["params"] = std::move(params);
    j["follow_host_tempo"] = FollowHost();
    j["unsaved"] = m_dirty;
    j["kit_file"] = m_kitFile;
    j["ui"] = {{"bank", m_bank}, {"selected", m_selected}};
    out = j.dump();
    return true;
}

bool BeatsPlugin::StateLoadFromString(const std::string& text)
{
    const json j = json::parse(text, nullptr, false);
    if (!j.is_object() || j.value("format", std::string()) != kStateFormat) return false;
    for (int i = 0; i < ParamCount(); ++i) m_params[ParamAt(i).id].store(ParamAt(i).def, std::memory_order_relaxed);
    if (const auto p = j.find("params"); p != j.end() && p->is_object())
        for (auto it = p->begin(); it != p->end(); ++it)
            if (const ParamSpec* s = FindParamByKey(it.key()); s && it->is_number())
                m_params[s->id].store(ClampParam(s->id, it->get<double>()), std::memory_order_relaxed);
    m_followHost.store(j.value("follow_host_tempo", true), std::memory_order_relaxed);
    KitMeta meta;
    if (const auto m = j.find("meta"); m != j.end() && m->is_object())
    {
        meta.id = m->value("id", std::string());
        meta.title = m->value("title", std::string());
        meta.visibility = m->value("visibility", std::string("private"));
        meta.editable = m->value("editable", true);
        meta.owner = m->value("owner", std::string());
    }
    std::map<std::string, SoundInfo> info;
    if (const auto s = j.find("sounds"); s != j.end() && s->is_object())
        for (auto it = s->begin(); it != s->end(); ++it) info[it.key()] = SoundFromJson(*it);
    const double volume = ParamValue(kParamVolume);
    KitData kit = KitFromJson(j.value("kit", json::object()));
    kit.volume = float(volume);
    ApplyKitData(std::move(kit), meta, std::move(info));
    m_params[kParamVolume].store(volume, std::memory_order_relaxed); // the parameter's own precision, not the kit's float
    m_dirty = j.value("unsaved", false);
    m_kitFile = j.value("kit_file", std::string());
    if (const auto u = j.find("ui"); u != j.end() && u->is_object())
    {
        SetBank(u->value("bank", 0));
        Select(u->value("selected", 0));
    }
    m_hostRequests.RescanParams(CLAP_PARAM_RESCAN_VALUES);
    return true;
}

bool BeatsPlugin::StateSave(const clap_ostream* stream)
{
    std::string text;
    if (!StateSaveToString(text)) return false;
    size_t done = 0;
    while (done < text.size())
    {
        const int64_t n = stream->write(stream, text.data() + done, text.size() - done);
        if (n <= 0) return false;
        done += size_t(n);
    }
    return true;
}

bool BeatsPlugin::StateLoad(const clap_istream* stream)
{
    std::string text;
    char buf[4096];
    for (;;)
    {
        const int64_t n = stream->read(stream, buf, sizeof(buf));
        if (n < 0) return false;
        if (n == 0) break;
        text.append(buf, size_t(n));
        // Allow a full kit of independent patches with drawn waves and envelopes.
        if (text.size() > (32u << 20)) return false;
    }
    return StateLoadFromString(text);
}

// =====================================================================================
// GUI
// =====================================================================================


double BeatsPlugin::GuiScale() const
{
    const double system = EditorWindow::UsesPhysicalPixels() ? (m_hostScale > 0 ? m_hostScale : m_systemScale) : 1.0;
    return system * m_uiZoom;
}

void BeatsPlugin::SetUiZoom(double zoom)
{
    zoom = std::clamp(zoom, 0.75, 2.5);
    if (std::fabs(zoom - m_uiZoom) < 1e-6) return;
    m_uiZoom = zoom;
    SaveUiZoom(zoom);
    ApplyGuiScale();
}

DragOutSettings BeatsPlugin::DragOut() const { return LoadDragOut(); }

void BeatsPlugin::SetDragOut(const DragOutSettings& d)
{
    g_dragOut = d;
    SaveSetting("drag_out", json{{"format", d.format.aiff ? "aiff" : "wav"}, {"bits", d.format.bits}, {"loops_at_tempo", d.loopsAtTempo}});
}

void BeatsPlugin::OnSystemScale(double scale)
{
    if (scale <= 0 || std::fabs(scale - m_systemScale) < 1e-6) return;
    m_systemScale = scale;
    if (m_hostScale <= 0) ApplyGuiScale();
}

/// A new scale: the editor redraws at it and asks the host for a window as much bigger or smaller.
void BeatsPlugin::ApplyGuiScale()
{
    const double k = GuiScale();
    if (m_editor) m_editor->SetScale(k);
    if (!m_editor || m_sizedScale <= 0 || std::fabs(k - m_sizedScale) < 1e-6) return;
    if (!m_guiWidth || !m_guiHeight)
    {
        m_sizedScale = k; // no size from the host yet: get_size gives the default at this scale
        return;
    }
    uint32_t w = m_guiWidth, h = m_guiHeight;
    const double f = k / m_sizedScale;
    w = uint32_t(std::lround(w * f));
    h = uint32_t(std::lround(h * f));
    GuiAdjustSize(&w, &h);
    m_sizedScale = k;
    m_guiWidth = w;
    m_guiHeight = h;
    if (m_hostGui && m_hostGui->request_resize && m_hostGui->request_resize(m_host, w, h)) return; // the host calls set_size
    m_editor->SetSize(w, h);
}

bool BeatsPlugin::GuiCreate(const char* api, bool isFloating)
{
    if (isFloating || !api || !EditorWindow::PlatformApi() || std::strcmp(api, EditorWindow::PlatformApi()) != 0) return false;
    if (m_editor) return true;
    uint32_t w = 0, h = 0;
    GuiGetSize(&w, &h);
    m_sizedScale = GuiScale();
    m_editor = EditorWindow::Create(*this, w, h, GuiScale());
    return m_editor != nullptr;
}

void BeatsPlugin::GuiDestroy() { m_editor.reset(); }

bool BeatsPlugin::GuiSetScale(double scale)
{
    if (!EditorWindow::UsesPhysicalPixels()) return false;
    if (scale <= 0.0) return false;
    m_hostScale = scale;
    ApplyGuiScale();
    return true;
}

bool BeatsPlugin::GuiGetSize(uint32_t* width, uint32_t* height)
{
    const double k = GuiScale();
    *width = m_guiWidth ? m_guiWidth : uint32_t(EditorWindow::kDefaultWidth * k);
    *height = m_guiHeight ? m_guiHeight : uint32_t(EditorWindow::kDefaultHeight * k);
    return true;
}

bool BeatsPlugin::GuiAdjustSize(uint32_t* width, uint32_t* height)
{
    const double k = GuiScale();
    *width = std::max(*width, uint32_t(EditorWindow::kMinWidth * k));
    *height = std::max(*height, uint32_t(EditorWindow::kMinHeight * k));
    return true;
}

bool BeatsPlugin::GuiSetSize(uint32_t width, uint32_t height)
{
    GuiAdjustSize(&width, &height);
    m_guiWidth = width;
    m_guiHeight = height;
    m_sizedScale = GuiScale();
    if (m_editor) m_editor->SetSize(width, height);
    return true;
}

bool BeatsPlugin::GuiSetParent(const clap_window* window) { return m_editor && m_editor->SetParent(window); }

bool BeatsPlugin::GuiShow()
{
    if (!m_editor) return false;
    m_editor->Show(true);
    return true;
}

bool BeatsPlugin::GuiHide()
{
    if (!m_editor) return false;
    m_editor->Show(false);
    return true;
}

} // namespace scbeats
