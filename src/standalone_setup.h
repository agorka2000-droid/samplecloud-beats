#pragma once
// The standalone app's audio device and MIDI inputs, for the settings window: what there is, what is
// open, and changes to it. The app (clap-wrapper) opens the devices and keeps the choice.

#include <clap/clap.h>
#include <clapwrapper/standalone_features.h>

#include <cstdint>
#include <string>
#include <vector>

namespace scbeats
{

/// Main thread.
class StandaloneSetup
{
public:
    struct Port
    {
        std::string id, name;
        uint32_t channels = 0;
        bool isDefault = false, open = false;
    };
    struct Audio
    {
        bool running = false, pending = false;
        uint32_t rate = 0, buffer = 0, channels = 0, firstChannel = 0, latency = 0; ///< latency: the device's, frames
        std::string error;
    };

    StandaloneSetup(const clap_host* host, const clap_wrapper_standalone_features_t& app) : m_host(host), m_app(app) {}

    /// False in an app that cannot do this: its own window is all there is then.
    bool Works() const;
    /// Asks for everything again. Calls in between answer from the last time.
    void Refresh();
    Audio Status() const;

    const std::vector<Port>& Systems() const { return m_systems; } ///< WASAPI, ASIO, ...
    const std::vector<Port>& Outputs() const { return m_outputs; }
    const std::vector<uint32_t>& Rates() const { return m_rates; }
    const std::vector<uint32_t>& Buffers() const { return m_buffers; }
    const std::vector<Port>& MidiInputs() const { return m_midi; }

    // each keeps the rest as it is; the app opens the stream again a moment later
    void SetSystem(const std::string& id);
    void SetOutput(const std::string& id); ///< empty: the system's default
    void SetRate(uint32_t rate);
    void SetBuffer(uint32_t frames);
    void SetFirstChannel(uint32_t channel);
    /// taken: inputs this plugin has open itself, which the app cannot show as open. With every one on,
    /// those plugged in later are on too.
    void SetMidiInput(const std::string& id, bool on, const std::vector<std::string>& taken);

private:
    void Request(const char* system, const std::string& output, uint32_t rate, uint32_t buffer, uint32_t first);
    std::string Output() const;
    std::vector<Port> List(uint32_t kind) const;

    const clap_host* m_host;
    const clap_wrapper_standalone_features_t& m_app;
    std::vector<Port> m_systems, m_outputs, m_midi;
    std::vector<uint32_t> m_rates, m_buffers;
};

} // namespace scbeats
