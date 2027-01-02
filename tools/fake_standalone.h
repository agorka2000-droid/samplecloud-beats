#pragma once
// A standalone app's audio and MIDI settings with nothing behind them, for tests and screenshots: two
// audio outputs and the three inputs of an SMC-PAD.

#include <clap/clap.h>
#include <clapwrapper/standalone_features.h>

#include <cstdio>
#include <cstring>
#include <set>
#include <string>
#include <vector>

namespace fake_standalone
{
struct State
{
    std::string system = "wasapi", output = "speakers";
    uint32_t rate = 48000, buffer = 256, first = 0;
    std::set<std::string> midi{"SMC-PAD", "MIDIIN3 (SMC-PAD)"};
    bool bindAll = false;
};
inline State g;
inline const std::vector<const char*> kMidi{"SMC-PAD", "MIDIIN2 (SMC-PAD)", "MIDIIN3 (SMC-PAD)"};

inline const clap_wrapper_standalone_features_t* Features()
{
    static const clap_wrapper_standalone_features_t features = [] {
        clap_wrapper_standalone_features_t f{};
        f.supports_listing = f.supports_binding = [](const clap_host_t*, uint32_t) { return true; };
        f.count_audio_apis = [](const clap_host_t*) { return 2u; };
        f.get_audio_api = [](const clap_host_t*, uint32_t i, clap_wrapper_standalone_audio_api_t* a) {
            const char* ids[] = {"wasapi", "asio"};
            const char* names[] = {"WASAPI", "ASIO"};
            std::snprintf(a->id, sizeof(a->id), "%s", ids[i]);
            std::snprintf(a->name, sizeof(a->name), "%s", names[i]);
            a->flags = (i == 0 ? CLAP_WRAPPER_STANDALONE_IS_DEFAULT : 0) | (g.system == ids[i] ? CLAP_WRAPPER_STANDALONE_IS_BOUND : 0);
            return true;
        };
        f.count_endpoints = [](const clap_host_t*, uint32_t kind) {
            return kind == CLAP_WRAPPER_STANDALONE_AUDIO_OUTPUT ? 2u : kind == CLAP_WRAPPER_STANDALONE_MIDI_INPUT ? uint32_t(kMidi.size()) : 0u;
        };
        f.get_endpoint = [](const clap_host_t*, uint32_t kind, uint32_t i, clap_wrapper_standalone_endpoint_t* e) {
            const bool midi = kind == CLAP_WRAPPER_STANDALONE_MIDI_INPUT;
            const char* ids[] = {"speakers", "interface"};
            const char* names[] = {"Speakers", "Audio interface"};
            std::snprintf(e->id, sizeof(e->id), "%s", midi ? kMidi[i] : ids[i]);
            std::snprintf(e->name, sizeof(e->name), "%s", midi ? kMidi[i] : names[i]);
            e->channel_count = midi ? 0 : i ? 4 : 2;
            const bool open = midi ? g.midi.count(kMidi[i]) > 0 : g.output == ids[i];
            e->flags = (!midi && i == 0 ? CLAP_WRAPPER_STANDALONE_IS_DEFAULT : 0) | (open ? CLAP_WRAPPER_STANDALONE_IS_BOUND : 0);
            return true;
        };
        f.count_sample_rates = f.count_buffer_sizes = [](const clap_host_t*, const char*, const char*) { return 2u; };
        f.get_sample_rate = [](const clap_host_t*, uint32_t i) { return i ? 48000u : 44100u; };
        f.get_buffer_size = [](const clap_host_t*, uint32_t i) { return i ? 256u : 128u; };
        f.get_audio_status = [](const clap_host_t*, clap_wrapper_standalone_audio_status_t* s) {
            *s = {};
            s->running = true;
            s->sample_rate = g.rate;
            s->buffer_size = g.buffer;
            s->output_channels = 2;
            s->output_first_channel = g.first;
            return true;
        };
        f.request_audio_config = [](const clap_host_t*, const clap_wrapper_standalone_audio_config_t* c) {
            if (c->api_id) g.system = c->api_id;
            g.output = c->output_id && *c->output_id ? c->output_id : "speakers";
            g.rate = c->sample_rate ? c->sample_rate : 48000;
            g.buffer = c->buffer_size ? c->buffer_size : 256;
            g.first = c->output_first_channel;
            return true;
        };
        f.request_midi_bindings = [](const clap_host_t*, uint32_t, const char* const* ids, uint32_t count, bool all) {
            g.bindAll = all;
            g.midi.clear();
            for (uint32_t i = 0; i < count; ++i) g.midi.insert(ids[i]);
            return true;
        };
        return f;
    }();
    return &features;
}
} // namespace fake_standalone
