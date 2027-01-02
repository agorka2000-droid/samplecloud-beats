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
        bool mixes = false; ///< with an instrument: loops of several instruments too, not it alone
        std::string character;
        std::string genre;
        int mine = 0; ///< 0 all sounds, 1 without the ones the user disliked, 2 only the user's favorites
        bool operator==(const SearchFilters& o) const
        {
            return q == o.q && sampleType == o.sampleType && instrument == o.instrument && mixes == o.mixes && character == o.character && genre == o.genre &&
                   mine == o.mine;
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

        // the user's own marks, kept apart as on the site: favorites are what they saved for
        // themselves; a like or dislike is a public vote (the site's private stars are not here)
        std::vector<std::string> favoriteIds; ///< newest first
        std::set<std::string> favorites, liked, disliked;
        bool marksLoaded = false;
        std::string markError;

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
        std::string previewId;       ///< the sound whose preview is loading or playing
        bool previewLoading = false; ///< previewId's preview is still being downloaded
        std::string previewError;    ///< why the last preview did not play
        int previewErrors = 0;       ///< counts them, so each is shown once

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

        // sounds written as files to drag into other programs, by ExportKey
        struct Export
        {
            bool ready = false, failed = false;
            std::string path;    ///< UTF-8, when ready
            std::string message; ///< what it is doing, or why it failed
        };
        std::map<std::string, Export> exports;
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
            Orangator, ///< locally rendered sample, ready to assign if the target has not changed
            Generated, ///< a generation ready for a pad: assetId and info go on pad
            Info,      ///< a sound's tempo and key, asked for again: info.bpm, info.key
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
        int pad = -1;           ///< Generated / Orangator: where it goes
        uint64_t kitGeneration = 0;
        std::string expectedAsset;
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

    // favorites and votes on sounds
    void LoadMarks();
    void SetFavorite(const std::string& assetId, bool favorite);
    void SetVote(const std::string& assetId, int vote); ///< 1 like, -1 dislike, 0 none
    void ClearMarkError();

    /// Gets a sound onto this computer and decodes it (once per id, unless retry).
    void RequestSound(const std::string& assetId, const SoundInfo& info, bool retry = false);
    /// A file on this computer (a pad with "file:<path>").
    void RequestLocalFile(const std::string& assetId, const SoundInfo* info = nullptr);
    void StoreOrangator(int pad, uint64_t generation, std::string previous, AudioPtr audio, SoundInfo info);
    void AcceptTerms();
    void DeclineTerms();
    /// Decodes a sound's MP3 preview to listen to.
    void RequestPreview(const std::string& assetId, const std::string& url);
    /// The preview stopped or played to its end: its row shows play again. Empty id = whichever.
    void EndPreview(const std::string& assetId = {});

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
    /// Queues a generation; its sound is polled until done.
    void Generate(const samplecloud::GenerationRequest& request);
    void DeleteGeneration(const std::string& id);
    /// Gets a finished generation onto this computer and posts it for a pad (Result::Generated).
    void UseGeneration(const std::string& id, int pad);
    void ClearGenerationError();

    /// A sound as a file for other programs (dragged out of the plugin): WAV or AIFF, a loop at a tempo.
    struct ExportRequest
    {
        std::string assetId;
        SoundInfo info;
        FileFormat format;
        double bpm = 0; ///< a loop with a known tempo is stretched to this one; 0 = as it is
    };
    static std::string ExportKey(const ExportRequest& r);
    /// Writes the file in the background (once per key); View::exports[ExportKey] says when it is there.
    void RequestExport(const ExportRequest& r);
    /// Where those files are kept: a DAW goes on reading them from there.
    static std::string ExportsFolder();

    std::vector<Result> TakeResults();
    /// A kit as JSON (KitFileFromJson's forms) opened like a file. False when it is not a kit.
    bool OpenKitJson(nlohmann::json kit);
    static std::vector<KitEntry> LocalKits();

    /// The shared client, for one-off calls outside the editor (MCP). Its calls block.
    std::shared_ptr<samplecloud::Client> Client() const { return m_client; }
    /// What went wrong, in words for the user.
    static std::string Describe(const samplecloud::Error& e);
    /// UTF-8, "Beats" beside the sample.cloud library: the cache, kits, dragged files.
    static std::string DataFolderPath();
    /// What a pad keeps about a sound of the catalog.
    static SoundInfo InfoFrom(const samplecloud::Asset& a);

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
    bool LoadMarksNow(); ///< on a job thread
    void SearchFavorites(const SearchFilters& filters, bool more, const std::string& cursor);
    static bool OtherInstrument(const std::string& own, const std::string& other);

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
    std::map<std::string, samplecloud::Asset> m_favoriteAssets; ///< details of favorites; on m_searchJobs only

    // Last members: destroyed (stopped and joined) first.
    LatestJobThread m_accountJobs, m_searchJobs, m_previewJobs, m_kitListJobs, m_genModelJobs, m_genPollJobs;
    JobQueue m_soundJobs, m_kitJobs, m_genJobs, m_markJobs, m_exportJobs;
};

} // namespace scbeats
