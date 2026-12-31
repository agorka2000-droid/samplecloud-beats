#pragma once
// McpHub: Beats' MCP tools (mcp_server.h carries them). An AI assistant searches sample.cloud's
// sounds, puts them on pads, opens and saves kits, writes the kit's pattern and renders it: the
// assistant cannot listen, so a render comes back as numbers, a picture and a WAV file.
//
// One hub per process. Every Beats instance registers; a call names one by its number ("instance"),
// or goes to the default one (the only one, or the one whose editor is open, or the newest). Main
// thread only: instances call Pump from on_main_thread, which the hub's ticker and the server ask
// the hosts for while there is work.

#include "offline_render.h"

#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace scbeats
{

class BeatsPlugin;

class McpHub
{
public:
    static McpHub& Instance();

    /// wake: asks the host for the instance's on_main_thread; called on any thread until Unregister.
    void Register(BeatsPlugin* plugin, std::function<void()> wake);
    /// Answers the instance's calls. The last one stops the server and waits for the hub's threads.
    void Unregister(BeatsPlugin* plugin);
    /// Starts or stops the server to match the settings (after the ? window changed them).
    void ApplySettings();
    /// Takes the server's calls and moves the running ones on.
    void Pump();

    /// The tools/list array and the server's instructions.
    static nlohmann::json Tools();
    static const char* Instructions();

private:
    McpHub() = default;

    using Clock = std::chrono::steady_clock;
    using Reply = std::function<void(nlohmann::json)>;

    struct Entry
    {
        uint32_t id = 0;
        BeatsPlugin* plugin = nullptr;
    };
    /// A call that takes more than one Pump. step returns true when it is done.
    struct Op
    {
        uint32_t instance = 0;
        Clock::time_point deadline;
        Reply reply;
        std::function<bool(bool timedOut)> step;
    };
    struct Worker
    {
        std::thread thread;
        std::shared_ptr<std::atomic<bool>> done;
    };

    Entry* ById(uint32_t id);
    Entry& Find(const nlohmann::json& args);
    void Dispatch(const std::string& name, const nlohmann::json& args, Reply reply);
    void AddOp(Entry& e, Reply reply, int timeoutMs, std::function<bool(bool timedOut)> step);
    /// work on a thread; then, on the main thread with its result, then(e, value). Without then the
    /// value is the answer.
    void Background(Entry& e, Reply reply, int timeoutMs, std::function<nlohmann::json()> work,
                    std::function<void(Entry& e, nlohmann::json value)> then = nullptr);
    /// Goes on when these sounds are loaded or failed, or the time is up.
    void WhenLoaded(Entry& e, std::vector<std::string> assetIds, Reply reply, int timeoutMs, std::function<void(Entry& e)> then);

    // tools
    nlohmann::json GetStatus();
    nlohmann::json GetKit(Entry& e, const nlohmann::json& args);
    void ListKits(Entry& e, const nlohmann::json& args, Reply reply);
    void OpenKit(Entry& e, const nlohmann::json& args, Reply reply);
    nlohmann::json NewKit(Entry& e, const nlohmann::json& args);
    nlohmann::json EditKit(Entry& e, const nlohmann::json& args);
    void SaveKit(Entry& e, const nlohmann::json& args, Reply reply);
    void DeleteKit(Entry& e, const nlohmann::json& args, Reply reply);
    void SearchSounds(Entry& e, const nlohmann::json& args, Reply reply);
    void ListSearchTerms(Entry& e, const nlohmann::json& args, Reply reply);
    void GetSound(Entry& e, const nlohmann::json& args, Reply reply);
    void SetPads(Entry& e, const nlohmann::json& args, Reply reply);
    nlohmann::json MovePad(Entry& e, const nlohmann::json& args);
    nlohmann::json SetPattern(Entry& e, const nlohmann::json& args);
    nlohmann::json GetEffects(Entry& e);
    nlohmann::json SetEffects(Entry& e, const nlohmann::json& args);
    nlohmann::json UndoRedo(Entry& e, const nlohmann::json& args);
    void Play(Entry& e, const nlohmann::json& args, Reply reply);
    void RenderPattern(Entry& e, const nlohmann::json& args, Reply reply);
    void RenderNotes(Entry& e, const nlohmann::json& args, Reply reply);
    void RenderPad(Entry& e, const nlohmann::json& args, Reply reply);
    nlohmann::json ReadRender(const nlohmann::json& args);
    void Listen(Entry& e, const nlohmann::json& args, Reply reply);

    struct RenderPlan
    {
        OfflineJob job;
        nlohmann::json info;        ///< goes into the answer
        bool effects = true;        ///< the bank and master effects and the sends
        bool padLevels = false;     ///< each pad alone too
        std::vector<PadHit> once;   ///< for padLevels: the hits of one time through
        double onceSeconds = 0;
        bool spectrogram = true;
        double loopBeats = 0;       ///< into the WAV's acid chunk
    };
    void RunRender(Entry& e, const nlohmann::json& args, RenderPlan plan, Reply reply);

    void StartTicker();
    void StopTicker();
    void WakeAll();

    std::vector<std::unique_ptr<Entry>> m_entries;
    uint32_t m_nextId = 1;
    bool m_toolsSet = false;
    std::vector<Op> m_ops;
    std::vector<Worker> m_workers;
    std::shared_ptr<std::atomic<bool>> m_cancel = std::make_shared<std::atomic<bool>>(false);
    int m_renderCount = 0;
    std::deque<AudioPtr> m_played; ///< renders played lately: a voice may still hold one
    Clock::time_point m_lastTry;

    std::mutex m_wakeMutex;
    std::map<uint32_t, std::function<void()>> m_wakes;

    std::thread m_ticker;
    std::mutex m_tickMutex;
    std::condition_variable m_tickCv;
    bool m_tickQuit = false;
    std::atomic<bool> m_busy{false};  ///< calls are running
    std::atomic<bool> m_retry{false}; ///< the port was taken: try it again now and then
};

} // namespace scbeats
