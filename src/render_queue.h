#pragma once
// Renders the kit's loops for its tempo on a background thread. What is wanted last is what gets
// rendered: every loop of it, however often the kit changes meanwhile.

#include "cloud_session.h"
#include "loop_render.h"

#include <algorithm>
#include <functional>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace scbeats
{

class RenderQueue
{
public:
    struct Job
    {
        std::string key, assetId;
        LoopRender render;
        AudioPtr base;
    };
    struct Done
    {
        std::string key, assetId;
        AudioPtr audio;
        int slices = 0;
    };

    ~RenderQueue() { Stop(); }
    void Stop() { m_thread.Stop(); }

    /// Takes the place of what was wanted before and has not begun. ready: called after each, on the thread.
    void Want(std::vector<Job> jobs, std::function<void()> ready)
    {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_jobs.clear();
            for (auto& j : jobs)
            {
                const auto same = [&](const auto& o) { return o.key == j.key; };
                if (j.key != m_now && std::none_of(m_done.begin(), m_done.end(), same) && std::none_of(m_jobs.begin(), m_jobs.end(), same))
                    m_jobs.push_back(std::move(j));
            }
            if (m_jobs.empty()) return;
        }
        m_thread.Post([this, ready = std::move(ready)] { Run(ready); });
    }

    std::vector<Done> Take()
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        return std::exchange(m_done, {});
    }

private:
    void Run(const std::function<void()>& ready)
    {
        for (;;)
        {
            Job j;
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                if (m_jobs.empty()) return;
                j = std::move(m_jobs.front());
                m_jobs.erase(m_jobs.begin());
                m_now = j.key;
            }
            int slices = 0;
            AudioPtr out = RenderLoop(*j.base, j.render, &slices);
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                m_now.clear();
                m_done.push_back({std::move(j.key), std::move(j.assetId), std::move(out), slices});
            }
            if (ready) ready();
        }
    }

    std::mutex m_mutex;
    std::vector<Job> m_jobs;
    std::string m_now;
    std::vector<Done> m_done;
    LatestJobThread m_thread; ///< last: it ends before the rest goes
};

} // namespace scbeats
