#include "standalone_setup.h"

#include <algorithm>

namespace scbeats
{

bool StandaloneSetup::Works() const
{
    return m_app.supports_listing && m_app.supports_binding && m_app.get_audio_status && m_app.supports_listing(m_host, CLAP_WRAPPER_STANDALONE_AUDIO_OUTPUT) &&
           m_app.supports_binding(m_host, CLAP_WRAPPER_STANDALONE_AUDIO_OUTPUT) && m_app.supports_binding(m_host, CLAP_WRAPPER_STANDALONE_MIDI_INPUT);
}

std::vector<StandaloneSetup::Port> StandaloneSetup::List(uint32_t kind) const
{
    std::vector<Port> ports;
    const uint32_t count = m_app.count_endpoints(m_host, kind);
    for (uint32_t i = 0; i < count; ++i)
        if (clap_wrapper_standalone_endpoint_t e{}; m_app.get_endpoint(m_host, kind, i, &e))
            ports.push_back({e.id, e.name, e.channel_count, (e.flags & CLAP_WRAPPER_STANDALONE_IS_DEFAULT) != 0, (e.flags & CLAP_WRAPPER_STANDALONE_IS_BOUND) != 0});
    return ports;
}

void StandaloneSetup::Refresh()
{
    if (!Works()) return;
    m_systems.clear();
    const uint32_t systems = m_app.count_audio_apis(m_host);
    for (uint32_t i = 0; i < systems; ++i)
        if (clap_wrapper_standalone_audio_api_t a{}; m_app.get_audio_api(m_host, i, &a))
            m_systems.push_back({a.id, a.name, 0, (a.flags & CLAP_WRAPPER_STANDALONE_IS_DEFAULT) != 0, (a.flags & CLAP_WRAPPER_STANDALONE_IS_BOUND) != 0});
    m_outputs = List(CLAP_WRAPPER_STANDALONE_AUDIO_OUTPUT);
    m_midi = List(CLAP_WRAPPER_STANDALONE_MIDI_INPUT);
    const std::string output = Output();
    m_rates.clear();
    for (uint32_t i = 0, n = m_app.count_sample_rates(m_host, output.c_str(), nullptr); i < n; ++i) m_rates.push_back(m_app.get_sample_rate(m_host, i));
    m_buffers.clear();
    for (uint32_t i = 0, n = m_app.count_buffer_sizes(m_host, output.c_str(), nullptr); i < n; ++i) m_buffers.push_back(m_app.get_buffer_size(m_host, i));
}

StandaloneSetup::Audio StandaloneSetup::Status() const
{
    Audio a;
    clap_wrapper_standalone_audio_status_t s{};
    if (!m_app.get_audio_status || !m_app.get_audio_status(m_host, &s)) return a;
    a.running = s.running;
    a.pending = s.request_pending;
    a.rate = s.sample_rate;
    a.buffer = s.buffer_size;
    a.channels = s.output_channels;
    a.firstChannel = s.output_first_channel;
    a.latency = s.output_latency;
    a.error = s.last_error;
    return a;
}

/// The open device; empty (the system's default, followed when it changes) when it is that one.
std::string StandaloneSetup::Output() const
{
    for (const auto& o : m_outputs)
        if (o.open) return o.isDefault ? std::string() : o.id;
    return {};
}

void StandaloneSetup::Request(const char* system, const std::string& output, uint32_t rate, uint32_t buffer, uint32_t first)
{
    clap_wrapper_standalone_audio_config_t c{};
    c.api_id = system;
    c.input_id = nullptr; // an instrument
    c.output_id = output.c_str();
    c.sample_rate = rate;
    c.buffer_size = buffer;
    c.output_first_channel = first;
    m_app.request_audio_config(m_host, &c);
}

void StandaloneSetup::SetSystem(const std::string& id) { Request(id.c_str(), {}, 0, 0, 0); }
void StandaloneSetup::SetOutput(const std::string& id) { Request(nullptr, id, 0, Status().buffer, 0); }
void StandaloneSetup::SetRate(uint32_t rate)
{
    const Audio a = Status();
    Request(nullptr, Output(), rate, a.buffer, a.firstChannel);
}
void StandaloneSetup::SetBuffer(uint32_t frames)
{
    const Audio a = Status();
    Request(nullptr, Output(), a.rate, frames, a.firstChannel);
}
void StandaloneSetup::SetFirstChannel(uint32_t channel)
{
    const Audio a = Status();
    Request(nullptr, Output(), a.rate, a.buffer, channel);
}

void StandaloneSetup::SetMidiInput(const std::string& id, bool on, const std::vector<std::string>& taken)
{
    std::vector<const char*> ids;
    for (const auto& p : m_midi)
        if (p.id == id ? on : p.open || std::find(taken.begin(), taken.end(), p.id) != taken.end()) ids.push_back(p.id.c_str());
    m_app.request_midi_bindings(m_host, CLAP_WRAPPER_STANDALONE_MIDI_INPUT, ids.data(), uint32_t(ids.size()), ids.size() == m_midi.size());
    m_midi = List(CLAP_WRAPPER_STANDALONE_MIDI_INPUT);
}

} // namespace scbeats
