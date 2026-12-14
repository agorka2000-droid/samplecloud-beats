#pragma once
// CloudSession: the sample.cloud side of one plugin instance. Sign-in, the sound search, getting
// sounds onto this computer and decoding them, previews and kits run on background threads; the
// editor reads a snapshot (View) under a lock. Finished work (a decoded sound, a loaded kit) waits
// in an outbox the plugin empties on the main thread (TakeResults), after requestMainThread.
//
// All instances in a process share one samplecloud::Client, and the credential store of
// SampleCloud Player: signing in once signs in every instance of both plugins.
//
// Where a pad's sound comes from, first match:
//   1. the shared sample.cloud library folder, where it was downloaded before;
//   2. this plugin's cache of the site's web copies (FLAC);
//   3. signed in: get it into the user's library (free) and download the original, like Player;
//   4. a sound of a kit opened without signing in: the site's web copy, as the pads page plays it.

#include "audio_file.h"
#include "kit.h"

#include <samplecloud/samplecloud.h>

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace scbeats
{

/// One background thread for one kind of job; a new job replaces one that has not started yet.
class LatestJobThread
{
public:
    LatestJobThread() = default;
    ~LatestJobThread() { Stop(); }
    LatestJobThread(const LatestJobThread&) = delete;
    LatestJobThread& operator=(const LatestJobThread&) = delete;
    void Post(std::function<void()> job);
    void Stop();

private:
    void Run();
    std::mutex m_mutex;
    std::condition_variable m_cv;
    std::function<void()> m_pending;
    bool m_quit = false;
    std::thread m_thread;
};

/// One background thread that runs jobs in the order they were posted.
class JobQueue
{
public:
    JobQueue() = default;
    ~JobQueue() { Stop(); }
    JobQueue(const JobQueue&) = delete;
    JobQueue& operator=(const JobQueue&) = delete;
    void Post(std::function<void()> job);
    void Stop();

private:
    void Run();
    std::mutex m_mutex;
    std::condition_variable m_cv;
    std::deque<std::function<void()>> m_jobs;
    bool m_quit = false;
    std::thread m_thread;
};

class CloudSession
{
public:
    enum class Account
    {
        Checking,
        SignedOut,
        SigningIn,
        SignedIn,
    };

    struct SearchFilters
    {
        std::string q;
        std::string sampleType; ///< "", "one_shot", "loop"
        std::string instrument;
        std::string character;
        std::string genre;
        bool operator==(const SearchFilters& o) const
        {
            return q == o.q && sampleType == o.sampleType && instrument == o.instrument && character == o.character && genre == o.genre;
        }
        bool operator!=(const SearchFilters& o) const { return !(*this == o); }
    };

    struct Term
    {
        std::string value;
        std::string label;
        int depth = 0;
    };

    /// A kit in a menu: on sample.cloud, or a file on this computer.
    struct KitEntry
    {
        std::string id;   ///< "kit_..." for a sample.cloud kit
        std::string path; ///< UTF-8, for a kit file on this computer
        std::string title;
        std::string info; ///< "private · 12 pads", "by oleg · 9 pads"
    };

    enum class SoundState
    {
        Loading,
        Ready,
        Failed,
    };

    struct SoundStatus
    {
        SoundState state = SoundState::Loading;
        std::string message; ///< what is happening or what went wrong
        bool needsSignIn = false;
    };

    struct View
    {
        Account account = Account::Checking;
        std::string userName;
        std::string userCode;
        std::string verificationUrl;
        std::string accountMessage;

        // sound search
        SearchFilters filters;
        std::vector<Term> instrumentTerms, characterTerms, genreTerms;
        bool searching = false;
        bool searched = false;
        std::vector<samplecloud::Asset> results;
        bool hasMore = false;
        std::string nextCursor;
        int64_t total = -1;
        std::string searchError;

        // sounds getting onto this computer
        std::map<std::string, SoundStatus> sounds;

        // terms the user has to accept before the first download
        bool termsNeeded = false;
        std::string termsUrl;

        // kits
        bool kitsLoading = false;
        bool kitsLoaded = false;
        std::vector<KitEntry> myKits, publicKits, localKits;
        std::string kitsError;
        bool kitBusy = false; ///< loading or saving one
        std::string kitMessage;

        // listening in the browser
        std::string previewId; ///< the sound whose preview is loading or playing

        // generating sounds (needs the "generate" scope and a confirmed email)
        std::vector<samplecloud::GenerationModel> genModels; ///< empty until loaded
        bool genModelsLoading = false;
        std::string genModelsError;
        std::vector<samplecloud::Generation> generations; ///< newest first
        samplecloud::GenerationUsage genUsage;
        bool genListLoading = false, genListLoaded = false;
        bool genStarting = false;
        std::string genError;
        /// The session was signed in without the "generate" scope: sign in again to generate.
        bool genNeedsScope = false;
        std::string genFetchingId; ///< a generation getting onto a pad
        /// generation id -> the packs it was put in during this session (titles)
        std::map<std::string, std::vector<std::string>> genPacks;

        // the user's own packs on sample.cloud
        std::vector<samplecloud::UserPack> myPacks; ///< last changed first
        bool myPacksLoading = false, myPacksLoaded = false;
        std::string packsMessage; ///< what the last pack action did, or why it failed
    };

    /// Work done in the background, for the main thread.
    struct Result
    {
        enum class Type
        {
            Sound,   ///< a pad's sound decoded (or failed)
            Preview, ///< a preview decoded, to listen to
            Kit,     ///< a kit opened
            KitSaved,
            Generated, ///< a generation ready for a pad: assetId and info go on pad
        } type;
        std::string assetId;
        AudioPtr audio;
        std::optional<samplecloud::Kit> kit;
        std::string kitId;     ///< KitSaved: its id on sample.cloud (empty for a file)
        std::string kitPath;   ///< KitSaved / Kit: the file on this computer
        /// KitSaved: pads' files uploaded to sample.cloud, "file:<path>" -> the new "ast_..."
        std::map<std::string, std::string> uploaded;
        nlohmann::json kitFile; ///< Kit from a file
        SoundInfo info;         ///< Generated: what the pad shows
        int pad = -1;           ///< Generated: where it goes
    };

    explicit CloudSession(std::function<void()> requestMainThread);
    ~CloudSession();
    CloudSession(const CloudSession&) = delete;
    CloudSession& operator=(const CloudSession&) = delete;

    template <class F>
    void Read(F&& f)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        f(static_cast<const View&>(m_view));
    }

    void SignIn();
    void CancelSignIn();
    void SignOut();
    bool SignedIn();

    void Search(const SearchFilters& filters, bool more);

    /// Gets a sound onto this computer and decodes it (once per id, unless retry).
    void RequestSound(const std::string& assetId, const SoundInfo& info, bool retry = false);
    /// A file on this computer (a pad with "file:<path>").
    void RequestLocalFile(const std::string& assetId);
    void AcceptTerms();
    void DeclineTerms();
    /// Decodes a sound's MP3 preview to listen to.
    void RequestPreview(const std::string& assetId, const std::string& url);

    void LoadKits();
    void OpenKit(const std::string& id);
    void OpenKitFile(const std::string& path);
    struct SaveRequest
    {
        std::string id; ///< the user's kit on sample.cloud to save over; empty = a new one
        std::string title, visibility;
        KitData kit;
        nlohmann::json fileContents; ///< what a kit file holds
        bool toFile = false;         ///< a file on this computer instead of sample.cloud
        /// Upload the files of pads with "file:" sounds first (the user confirmed they made them or
        /// may share them); without, those pads are empty on sample.cloud.
        bool uploadFiles = false;
    };
    /// Saves the kit on sample.cloud (signed in) or to a file on this computer.
    void SaveKit(SaveRequest request);
    void DeleteKit(const std::string& id, const std::string& path);
    void ClearKitMessage();

    // generating
    void LoadGenerationModels();
    void LoadGenerations();
    /// Queues a generation; when packId is set, the sound goes into that pack of the user's once done.
    void Generate(const samplecloud::GenerationRequest& request, const std::string& packId = {});
    void DeleteGeneration(const std::string& id);
    /// Gets a finished generation onto this computer and posts it for a pad (Result::Generated).
    void UseGeneration(const std::string& id, int pad);
    void ClearGenerationError();

    // the user's packs
    void LoadMyPacks();
    /// A new pack of the user's; with generationId, that sound goes into it.
    void CreateMyPack(const std::string& title, const std::string& visibility, const std::string& generationId = {});
    void AddGenerationToPack(const std::string& packId, const std::string& generationId);
    static std::string MyPacksUrl();

    std::vector<Result> TakeResults();

    static std::string SoundPageUrl(const std::string& assetId);
    static std::string RightsUrl(const std::string& assetId);
    std::string KitUrl(const std::string& kitId) const;
    /// Where kits saved on this computer go.
    static std::string LocalKitsFolder();

private:
    void CheckAccount();
    void Update(const std::function<void(View&)>& f);
    void Post(Result r);
    void HandleSignedOutError(const samplecloud::Error& e);
    void LoadSoundNow(const std::string& assetId, const SoundInfo& info, bool acceptTerms);
    void SetSound(const std::string& id, SoundState state, const std::string& message, bool needsSignIn = false);
    void ScanLocalKits(View& v);
    void SetGenerationError(View& v, const samplecloud::Error& e);
    void StartGenerationPolling();
    void PollGenerations();
    /// Puts a finished generation into a pack; returns what to tell the user.
    std::string AddToPackNow(const std::string& packId, const std::string& generationId);

    std::shared_ptr<samplecloud::Client> m_client;
    std::function<void()> m_requestMainThread;

    std::mutex m_mutex;
    View m_view;
    std::vector<Result> m_outbox;
    std::set<std::string> m_requested;
    std::vector<std::pair<std::string, SoundInfo>> m_waitingForTerms;

    std::atomic<bool> m_cancelSignIn{false};
    std::atomic<bool> m_stopping{false};
    bool m_polling = false;                       ///< under m_mutex
    std::map<std::string, std::string> m_genAutoPack; ///< generation id -> pack id, under m_mutex

    // Last members: destroyed (stopped and joined) first.
    LatestJobThread m_accountJobs, m_searchJobs, m_previewJobs, m_kitListJobs, m_genModelJobs, m_genPollJobs, m_packListJobs;
    JobQueue m_soundJobs, m_kitJobs, m_genJobs;
};

} // namespace scbeats
