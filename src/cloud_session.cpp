#include "cloud_session.h"

#include "plugin_info.h"
#include "stretch.h"
#ifdef SCBEATS_ORANGATOR
#include "win32/orangator.h"
#endif
#include <samplecloud/sha256.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <chrono>
#include <thread>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>

namespace scbeats
{

namespace sc = samplecloud;
namespace fs = std::filesystem;

// --- job threads ---------------------------------------------------------------------------------

void LatestJobThread::Post(std::function<void()> job)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_quit) return;
    m_pending = std::move(job);
    if (!m_thread.joinable()) m_thread = std::thread([this] { Run(); });
    m_cv.notify_one();
}

void LatestJobThread::Stop()
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_quit = true;
        m_pending = nullptr;
        m_cv.notify_one();
    }
    if (m_thread.joinable()) m_thread.join();
}

void LatestJobThread::Run()
{
    for (;;)
    {
        std::function<void()> job;
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            m_cv.wait(lock, [this] { return m_quit || m_pending; });
            if (m_quit) return;
            job = std::move(m_pending);
            m_pending = nullptr;
        }
        job();
    }
}

void JobQueue::Post(std::function<void()> job)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_quit) return;
    m_jobs.push_back(std::move(job));
    if (!m_thread.joinable()) m_thread = std::thread([this] { Run(); });
    m_cv.notify_one();
}

void JobQueue::Stop()
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_quit = true;
        m_jobs.clear();
        m_cv.notify_one();
    }
    if (m_thread.joinable()) m_thread.join();
}

void JobQueue::Run()
{
    for (;;)
    {
        std::function<void()> job;
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            m_cv.wait(lock, [this] { return m_quit || !m_jobs.empty(); });
            if (m_quit) return;
            job = std::move(m_jobs.front());
            m_jobs.pop_front();
        }
        job();
    }
}

// --- helpers -------------------------------------------------------------------------------------

namespace
{
std::shared_ptr<sc::Client> SharedClient()
{
    // One client per process while any instance uses it; it goes away with the last instance
    // (not at DLL unload, where WinHTTP must not be shut down).
    static std::mutex mutex;
    static std::weak_ptr<sc::Client> weak;
    std::lock_guard<std::mutex> lock(mutex);
    if (auto c = weak.lock()) return c;
    sc::ClientConfig cfg;
    if (const char* api = std::getenv("SAMPLECLOUD_API"); api && *api) cfg.apiBase = api; // development servers
    cfg.clientId = SCBEATS_OAUTH_CLIENT_ID;
    cfg.userAgent = "SampleCloudBeats/" SCBEATS_VERSION;
    cfg.tokenStore = sc::MakeDefaultTokenStore(SCBEATS_TOKEN_STORE_NAME);
    auto c = std::make_shared<sc::Client>(cfg);
    weak = c;
    return c;
}

std::shared_ptr<sc::HttpTransport> SharedTransport()
{
    static std::mutex mutex;
    static std::weak_ptr<sc::HttpTransport> weak;
    std::lock_guard<std::mutex> lock(mutex);
    if (auto t = weak.lock()) return t;
    auto t = sc::MakeDefaultTransport();
    weak = t;
    return t;
}

std::string Friendly(const sc::Error& e)
{
    switch (e.kind)
    {
    case sc::Error::Kind::Network: return "Cannot reach sample.cloud (" + e.message + ")";
    case sc::Error::Kind::NotSignedIn: return "Sign in to sample.cloud first";
    case sc::Error::Kind::Cancelled: return "Cancelled";
    default: break;
    }
    if (e.Is("not_available")) return "This sound is not available for download";
    if (e.Is("revoked")) return "Access to this sound was revoked";
    if (e.Is("library_locked")) return "The library folder is busy (another download is running)";
    if (e.status == 404) return "Not found, or it is private";
    return e.message.empty() ? e.ToString() : e.message;
}

bool SafeId(const std::string& id)
{
    if (id.empty() || id.size() > 64) return false;
    for (unsigned char c : id)
        if (!std::isalnum(c) && c != '_' && c != '-') return false;
    return true;
}

fs::path DataFolder() { return sc::LocalLibrary::DefaultRoot().parent_path() / "Beats"; }

std::string Lower(std::string s)
{
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return s;
}

/// Downloads a public URL to a file (through a .part file).
bool DownloadTo(const std::string& url, const fs::path& file, std::string& error,
                const std::function<void(int64_t)>& onBytes = nullptr)
{
    int64_t got = 0, told = 0;
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    fs::path part = file;
    part += ".part";
    {
        std::ofstream out(part, std::ios::binary | std::ios::trunc);
        if (!out)
        {
            error = "cannot write to the cache folder";
            return false;
        }
        sc::HttpRequest rq;
        rq.url = url;
        rq.timeoutSeconds = 60;
        auto resp = SharedTransport()->Execute(
            rq,
            [&](const char* data, size_t size) {
                out.write(data, std::streamsize(size));
                got += int64_t(size);
                if (onBytes && got - told >= 256 * 1024)
                {
                    told = got;
                    onBytes(got);
                }
                return bool(out);
            },
            nullptr);
        if (!resp)
        {
            error = "cannot reach sample.cloud (" + resp.error().message + ")";
            return false;
        }
        if (!resp->IsSuccess())
        {
            error = "the server answered " + std::to_string(resp->status);
            return false;
        }
        if (!out)
        {
            error = "cannot write to the cache folder";
            return false;
        }
    }
    fs::rename(part, file, ec);
    if (ec)
    {
        fs::remove(file, ec);
        fs::rename(part, file, ec);
    }
    if (ec)
    {
        error = "cannot write to the cache folder";
        return false;
    }
    return true;
}

/// A sound downloaded into the shared library before, if its file is still there.
std::optional<fs::path> LibraryFile(const sc::LocalLibrary& lib, const std::string& assetId)
{
    const sc::TargetState* st = lib.Find(sc::Target::Asset(assetId));
    if (!st) return std::nullopt;
    for (const auto& [path, sha] : st->files)
    {
        if (!IsAudioFileName(path)) continue;
        auto p = lib.FilePath(*st, path);
        std::error_code ec;
        if (p && fs::is_regular_file(*p, ec)) return *p;
    }
    return std::nullopt;
}

std::string KitInfoLine(const sc::KitSummary& k, bool mine)
{
    std::string who = mine ? k.visibility : "by " + (k.owner.handle.empty() ? k.owner.name : k.owner.handle);
    return who + " \xC2\xB7 " + std::to_string(k.padCount) + " pads";
}

std::string FileNameFor(const std::string& title)
{
    std::string s;
    for (unsigned char c : title)
        s += (std::isalnum(c) || c == ' ' || c == '-' || c == '_' || c == '(' || c == ')' || c >= 0x80) ? char(c) : '_';
    while (!s.empty() && (s.back() == ' ' || s.back() == '.')) s.pop_back();
    if (s.empty()) s = "Untitled kit";
    return s.substr(0, 80);
}
} // namespace

// --- CloudSession --------------------------------------------------------------------------------

CloudSession::CloudSession(std::function<void()> requestMainThread)
    : m_client(SharedClient()), m_requestMainThread(std::move(requestMainThread))
{
    m_accountJobs.Post([this] { CheckAccount(); });
}

CloudSession::~CloudSession()
{
    m_cancelSignIn = true;
    m_stopping = true;
    m_exportJobs.Stop();
    m_kitJobs.Stop();
    m_soundJobs.Stop();
    m_kitListJobs.Stop();
    m_previewJobs.Stop();
    m_searchJobs.Stop();
    m_accountJobs.Stop();
}

void CloudSession::Update(const std::function<void(View&)>& f)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    f(m_view);
}

void CloudSession::Post(Result r)
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_outbox.push_back(std::move(r));
    }
    if (m_requestMainThread) m_requestMainThread();
}

std::vector<CloudSession::Result> CloudSession::TakeResults()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<Result> out;
    out.swap(m_outbox);
    return out;
}

void CloudSession::HandleSignedOutError(const sc::Error& e)
{
    if (e.kind != sc::Error::Kind::NotSignedIn) return;
    Update([](View& v) {
        v.account = Account::SignedOut;
        v.userName.clear();
    });
}

bool CloudSession::SignedIn()
{
    bool in = false;
    Read([&](const View& v) { in = v.account == Account::SignedIn; });
    return in;
}

void CloudSession::CheckAccount()
{
    if (!m_client->IsSignedIn())
    {
        Update([](View& v) { v.account = Account::SignedOut; });
        return;
    }
    auto me = m_client->Me();
    Update([&](View& v) {
        if (me)
        {
            v.account = Account::SignedIn;
            v.userName = me->name.empty() ? me->handle : me->name;
            v.accountMessage.clear();
            v.genNeedsScope = !me->scopes.empty() && std::find(me->scopes.begin(), me->scopes.end(), "generate") == me->scopes.end();
        }
        else if (me.error().kind == sc::Error::Kind::NotSignedIn)
            v.account = Account::SignedOut;
        else
        {
            v.account = Account::SignedIn; // a session is stored; the server is just not reachable now
            v.accountMessage = Friendly(me.error());
        }
    });
    if (me) LoadMarks();
}

void CloudSession::SignIn()
{
    m_cancelSignIn = false;
    Update([](View& v) {
        v.account = Account::SigningIn;
        v.userCode.clear();
        v.verificationUrl.clear();
        v.accountMessage.clear();
    });
    m_accountJobs.Post([this] {
        // with "generate"; a server that does not give it to this app gets the plain sign-in
        auto da = m_client->StartDeviceAuthorization(sc::ClientConfig{}.scopes + " generate");
        if (!da && da.error().Is("invalid_scope")) da = m_client->StartDeviceAuthorization();
        if (!da)
        {
            Update([&](View& v) {
                v.account = Account::SignedOut;
                v.accountMessage = Friendly(da.error());
            });
            return;
        }
        Update([&](View& v) {
            v.userCode = da->userCode;
            v.verificationUrl = da->verificationUriComplete;
        });
        auto r = m_client->WaitForDeviceAuthorization(*da, &m_cancelSignIn);
        Update([&](View& v) {
            v.userCode.clear();
            v.verificationUrl.clear();
            if (!r)
            {
                v.account = Account::SignedOut;
                if (r.error().kind != sc::Error::Kind::Cancelled)
                    v.accountMessage = r.error().Is("access_denied") ? "Sign-in was refused" :
                                       r.error().Is("expired_token") ? "The code expired. Try again." : Friendly(r.error());
            }
            v.kitsLoaded = false; // the user's kits come with the session
            v.genListLoaded = false;
            v.genError.clear();
        });
        if (!r) return;
        CheckAccount();
        // sounds that waited for a session: try again
        std::vector<std::string> retry;
        Update([&](View& v) {
            for (auto& [id, st] : v.sounds)
                if (st.needsSignIn) retry.push_back(id);
        });
        if (!retry.empty())
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            for (const auto& id : retry) m_requested.erase(id);
        }
        if (m_requestMainThread) m_requestMainThread(); // the plugin asks for missing sounds again
    });
}

void CloudSession::CancelSignIn() { m_cancelSignIn = true; }

void CloudSession::SignOut()
{
    m_cancelSignIn = true;
    m_accountJobs.Post([this] {
        (void)m_client->SignOut();
        Update([](View& v) {
            v.account = Account::SignedOut;
            v.userName.clear();
            v.accountMessage.clear();
            v.myKits.clear();
            v.kitsLoaded = false;
            v.favoriteIds.clear();
            v.favorites.clear();
            v.liked.clear();
            v.disliked.clear();
            v.marksLoaded = false;
            v.markError.clear();
        });
    });
}

// --- search --------------------------------------------------------------------------------------

void CloudSession::Search(const SearchFilters& filters, bool more)
{
    std::string cursor;
    bool needTaxonomy = false;
    Update([&](View& v) {
        if (more) cursor = v.nextCursor;
        v.filters = filters;
        v.searching = true;
        v.searchError.clear();
        needTaxonomy = v.instrumentTerms.empty();
    });
    m_searchJobs.Post([this, filters, more, cursor, needTaxonomy] {
        bool marks = true;
        if (filters.mine != 0)
        {
            Read([&](const View& v) { marks = v.marksLoaded; });
            if (!marks) marks = LoadMarksNow();
        }
        if (needTaxonomy)
            if (auto tx = m_client->GetTaxonomy("en"))
            {
                auto terms = [&](const char* slug) {
                    std::vector<Term> out;
                    for (const auto& f : *tx)
                        if (f.slug == slug)
                            for (const auto& t : f.terms) out.push_back({t.value, t.label, t.depth});
                    return out;
                };
                auto inst = terms("instrument"), character = terms("character"), genre = terms("genre");
                Update([&](View& v) {
                    v.instrumentTerms = std::move(inst);
                    v.characterTerms = std::move(character);
                    v.genreTerms = std::move(genre);
                });
            }
        if (filters.mine == 2)
        {
            SearchFavorites(filters, more, cursor);
            return;
        }
        // samples only, like the pads page: one-shots and loops
        sc::AssetQuery q;
        q.q = filters.q;
        q.kind = "sample";
        q.sampleType = filters.sampleType;
        if (!filters.instrument.empty()) q.instruments = {filters.instrument};
        if (!filters.character.empty()) q.attributes = {filters.character};
        if (!filters.genre.empty()) q.genres = {filters.genre};
        q.sort = filters.q.empty() ? "newest" : "";
        // what a pad can load (a web copy), and, as the site's pad picker, one take per multisampled
        // hit or note, so the list shows different sounds
        q.webAudioOnly = true;
        q.extra = {{"components", "representatives"}, {"variants", "one"}};
        // the site tags a full mix with every instrument in it: leave those out
        if (!filters.instrument.empty() && !filters.mixes)
        {
            const std::string own = filters.instrument.substr(0, filters.instrument.find('/'));
            if (filters.sampleType == "loop")
            {
                std::string others;
                Read([&](const View& v) {
                    for (const auto& t : v.instrumentTerms)
                        if (t.depth == 0 && OtherInstrument(own, t.value)) others += (others.empty() ? "" : ",") + t.value;
                });
                if (!others.empty()) q.extra.push_back({"exclude_instrument", others});
            }
            else if (filters.sampleType.empty() && own != "drums")
                q.extra.push_back({"exclude_attribute", "drums:with"}); // single sounds have second tags of their own
        }
        q.limit = 50;
        q.cursor = cursor;
        auto page = m_client->SearchAssets(q);
        Update([&](View& v) {
            if (v.filters != filters) return; // a newer search is on its way
            v.searching = false;
            v.searched = true;
            if (!page)
            {
                v.searchError = Friendly(page.error());
                return;
            }
            if (!more) v.results.clear();
            for (auto& a : page->items) a.bpm = LoopTempo(a.title, a.sampleType, a.bpm, a.durationMs);
            for (auto& a : page->items)
                if (filters.mine != 1 || !v.disliked.count(a.id)) v.results.push_back(std::move(a)); // without the disliked
            v.hasMore = page->hasMore && !page->nextCursor.empty();
            v.nextCursor = page->nextCursor;
            v.total = page->total ? *page->total : -1;
        });
    });
}

// --- favorites and votes -----------------------------------------------------------------------

namespace
{
bool Has(const std::string& text, const std::string& lowerNeedle) { return lowerNeedle.empty() || Lower(text).find(lowerNeedle) != std::string::npos; }

bool AnyHas(const std::vector<std::string>& texts, const std::string& lowerNeedle)
{
    for (const auto& t : texts)
        if (Has(t, lowerNeedle)) return true;
    return false;
}

std::string TermLabel(const std::vector<CloudSession::Term>& terms, const std::string& value)
{
    for (const auto& t : terms)
        if (t.value == value) return Lower(t.label);
    auto slash = value.find_last_of("/:");
    return Lower(slash == std::string::npos ? value : value.substr(slash + 1));
}

std::string MarkProblem(const sc::Error& e)
{
    if (e.code == "email_not_verified") return "Confirm your email address on sample.cloud to vote.";
    if (e.code == "rate_limited") return "Too many votes at once: wait a minute.";
    if (e.code == "not_votable") return "Only public sounds take votes.";
    return Friendly(e);
}
} // namespace

bool CloudSession::LoadMarksNow()
{
    auto favs = m_client->ListFavoriteIds("asset", 1000);
    auto rates = m_client->ListRatings("asset", 0, 5000);
    if (!favs || !rates)
    {
        const sc::Error& e = !favs ? favs.error() : rates.error();
        Update([&](View& v) { v.markError = Friendly(e); });
        return false;
    }
    Update([&](View& v) {
        v.favoriteIds = *favs;
        v.favorites = std::set<std::string>(favs->begin(), favs->end());
        v.liked.clear();
        v.disliked.clear();
        for (const auto& r : *rates)
            if (r.vote == 1)
                v.liked.insert(r.targetId);
            else if (r.vote == -1)
                v.disliked.insert(r.targetId);
        v.marksLoaded = true;
        v.markError.clear();
    });
    return true;
}

void CloudSession::LoadMarks()
{
    m_markJobs.Post([this] { LoadMarksNow(); });
}

void CloudSession::SetFavorite(const std::string& assetId, bool favorite)
{
    Update([&](View& v) {
        auto& ids = v.favoriteIds;
        ids.erase(std::remove(ids.begin(), ids.end(), assetId), ids.end());
        if (favorite)
        {
            ids.insert(ids.begin(), assetId);
            v.favorites.insert(assetId);
        }
        else
            v.favorites.erase(assetId);
        v.markError.clear();
    });
    m_markJobs.Post([this, assetId, favorite] {
        auto r = m_client->SetFavorite("asset", assetId, favorite);
        if (r) return;
        Update([&](View& v) { // back as it was
            auto& ids = v.favoriteIds;
            ids.erase(std::remove(ids.begin(), ids.end(), assetId), ids.end());
            if (favorite)
                v.favorites.erase(assetId);
            else
            {
                ids.insert(ids.begin(), assetId);
                v.favorites.insert(assetId);
            }
            v.markError = MarkProblem(r.error());
        });
        HandleSignedOutError(r.error());
    });
}

void CloudSession::SetVote(const std::string& assetId, int vote)
{
    int was = 0;
    Update([&](View& v) {
        was = v.liked.count(assetId) ? 1 : v.disliked.count(assetId) ? -1 : 0;
        v.liked.erase(assetId);
        v.disliked.erase(assetId);
        if (vote == 1) v.liked.insert(assetId);
        if (vote == -1) v.disliked.insert(assetId);
        v.markError.clear();
    });
    m_markJobs.Post([this, assetId, vote, was] {
        auto r = m_client->SetVote("asset", assetId, vote);
        if (r) return;
        Update([&](View& v) {
            v.liked.erase(assetId);
            v.disliked.erase(assetId);
            if (was == 1) v.liked.insert(assetId);
            if (was == -1) v.disliked.insert(assetId);
            v.markError = MarkProblem(r.error());
        });
        HandleSignedOutError(r.error());
    });
}

void CloudSession::ClearMarkError()
{
    Update([](View& v) { v.markError.clear(); });
}

/// Whether a loop tagged with both is a mix. Electric basses are tagged as guitars as well.
bool CloudSession::OtherInstrument(const std::string& own, const std::string& other)
{
    return other != own && !(own == "bass" && other == "guitar");
}

/// The user's favorites as a search: the API has no such filter, so the sounds are fetched one by
/// one (and kept), and the words, type and facets are matched here. The cursor is an index.
void CloudSession::SearchFavorites(const SearchFilters& filters, bool more, const std::string& cursor)
{
    std::vector<std::string> ids;
    std::string inst, character, genre;
    Read([&](const View& v) {
        ids = v.favoriteIds;
        if (!filters.instrument.empty()) inst = TermLabel(v.instrumentTerms, filters.instrument);
        if (!filters.character.empty()) character = TermLabel(v.characterTerms, filters.character);
        if (!filters.genre.empty()) genre = TermLabel(v.genreTerms, filters.genre);
    });
    std::vector<std::string> words;
    {
        std::string w;
        for (char c : Lower(filters.q) + " ")
            if (std::isspace(static_cast<unsigned char>(c)))
            {
                if (!w.empty()) words.push_back(w);
                w.clear();
            }
            else
                w += c;
    }
    auto matches = [&](const sc::Asset& a) {
        if (!filters.sampleType.empty() && a.sampleType != filters.sampleType) return false;
        for (const auto& w : words)
            if (!Has(a.title, w) && !(a.pack && Has(a.pack->title, w)) && !Has(a.publisherName, w) && !AnyHas(a.tags, w) &&
                !AnyHas(a.instruments, w) && !AnyHas(a.genres, w) && !AnyHas(a.moods, w))
                return false;
        if (!inst.empty() && !filters.mixes && a.sampleType == "loop")
        {
            const std::string own = filters.instrument.substr(0, filters.instrument.find('/'));
            for (const auto& path : a.instruments)
                if (OtherInstrument(own, path.substr(0, path.find('/')))) return false;
        }
        if (!inst.empty() && !AnyHas(a.instruments, inst) && !AnyHas(a.tags, inst)) return false;
        if (!genre.empty() && !AnyHas(a.genres, genre) && !AnyHas(a.tags, genre)) return false;
        if (!character.empty() && !AnyHas(a.moods, character) && !AnyHas(a.tags, character)) return false;
        return true;
    };
    size_t at = more && !cursor.empty() ? size_t(std::max(0, std::atoi(cursor.c_str()))) : 0;
    if (!more)
        Update([&](View& v) {
            if (v.filters != filters) return;
            v.results.clear();
            v.total = -1;
        });
    constexpr int kPage = 30;
    int found = 0;
    std::string error;
    for (; at < ids.size() && found < kPage && !m_stopping; ++at)
    {
        bool stale = false;
        Read([&](const View& v) { stale = v.filters != filters; });
        if (stale) return; // a newer search took over
        auto it = m_favoriteAssets.find(ids[at]);
        if (it == m_favoriteAssets.end())
        {
            auto a = m_client->GetAsset(ids[at]);
            if (!a)
            {
                if (a.error().kind == sc::Error::Kind::Network)
                {
                    error = Friendly(a.error());
                    break;
                }
                continue; // gone or hidden: left out
            }
            it = m_favoriteAssets.emplace(ids[at], std::move(*a)).first;
        }
        if (it->second.kind != "sample" || !matches(it->second)) continue;
        ++found;
        sc::Asset copy = it->second;
        Update([&](View& v) {
            if (v.filters == filters) v.results.push_back(std::move(copy));
        });
    }
    Update([&](View& v) {
        if (v.filters != filters) return;
        v.searching = false;
        v.searched = true;
        v.searchError = error;
        v.hasMore = error.empty() && at < ids.size();
        v.nextCursor = std::to_string(at);
        v.total = v.hasMore ? -1 : int64_t(v.results.size()); // the count is known at the end
    });
}

// --- sounds --------------------------------------------------------------------------------------

void CloudSession::SetSound(const std::string& id, SoundState state, const std::string& message, bool needsSignIn)
{
    Update([&](View& v) {
        auto& s = v.sounds[id];
        s.state = state;
        s.message = message;
        s.needsSignIn = needsSignIn;
    });
}

void CloudSession::RequestSound(const std::string& assetId, const SoundInfo& info, bool retry)
{
    if (!SafeId(assetId)) return;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        // asked for before: again only if it was loaded (the plugin let it go when no pad used it,
        // and a kit that uses it is back); one loading or failed is not asked for again
        if (!retry && m_requested.count(assetId))
        {
            const auto it = m_view.sounds.find(assetId);
            if (it == m_view.sounds.end() || it->second.state != SoundState::Ready) return;
        }
        m_requested.insert(assetId);
    }
    SetSound(assetId, SoundState::Loading, "Loading...");
    m_soundJobs.Post([this, assetId, info] {
        // a loop put on a pad before 0.3.15 kept no tempo (the API had moved it to music.tempo): ask for it again
        if (info.sampleType == "loop" && info.bpm <= 0 && assetId.rfind("ast_", 0) == 0 && !m_stopping)
            if (auto a = m_client->GetAsset(assetId); a && a->bpm > 0)
            {
                Result r{Result::Type::Info};
                r.assetId = assetId;
                r.info.bpm = LoopTempo(a->title, a->sampleType, a->bpm, a->durationMs);
                r.info.key = a->key;
                Post(std::move(r));
            }
        LoadSoundNow(assetId, info, false);
    });
}

void CloudSession::StoreOrangator(int pad, uint64_t generation, std::string previous, AudioPtr audio, SoundInfo info)
{
    m_soundJobs.Post([this, pad, generation, previous = std::move(previous), audio = std::move(audio), info = std::move(info)]() mutable {
        if (m_stopping) return;
        Result r{Result::Type::Orangator};
        r.pad = pad;
        r.kitGeneration = generation;
        r.expectedAsset = std::move(previous);
        try
        {
            // One immutable file per distinct source and render. Editing one copy of
            // a pad must not change its neighbours, older kits or undo history.
            sc::Sha256 hash;
            hash.Update(info.orangatorPatch.data(), info.orangatorPatch.size());
            hash.Update(&audio->sampleRate, sizeof(audio->sampleRate));
            for (const auto& ch : audio->channels) hash.Update(ch.data(), ch.size() * sizeof(float));
            fs::path folder = DataFolder() / "Orangator";
            if (const char* dir = std::getenv("SCBEATS_ORANGATOR_DIR"); dir && *dir)
                folder = fs::absolute(sc::PathFromUtf8(dir));
            fs::create_directories(folder);
            const fs::path file = folder / (hash.FinishHex() + ".wav");
            const auto ready = [&] { return fs::is_regular_file(file) && fs::file_size(file) == 44 + 8 * audio->Frames(); };
            if (!ready())
            {
                // Distinct temporary names for concurrent DAW instances.
                auto tmp = file;
                tmp += "." + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) +
                       "." + std::to_string(std::hash<std::thread::id>{}(std::this_thread::get_id())) + ".part";
                std::error_code ec;
                if (WriteWavFloat(sc::PathToUtf8(tmp), *audio) && fs::file_size(tmp, ec) == 44 + 8 * audio->Frames())
                    fs::rename(tmp, file, ec);
                fs::remove(tmp, ec);
            }
            if (ready())
            {
                r.assetId = "file:" + sc::PathToUtf8(file);
                info.orangatorRate = int(audio->sampleRate);
                info.orangatorFrames = int(audio->Frames());
                r.info = std::move(info);
                r.audio = std::move(audio);
                SetSound(r.assetId, SoundState::Ready, {});
            }
        }
        catch (const std::exception&) { r.audio.reset(); }
        Post(std::move(r));
    });
}

void CloudSession::RequestLocalFile(const std::string& assetId, const SoundInfo* info)
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_requested.count(assetId))
        {
            // Undo can bring back a local file whose decoded buffer was evicted.
            const auto it = m_view.sounds.find(assetId);
            if (it == m_view.sounds.end() || it->second.state != SoundState::Ready) return;
        }
        m_requested.insert(assetId);
    }
    SetSound(assetId, SoundState::Loading, "Loading...");
    m_soundJobs.Post([this, assetId, source = info ? *info : SoundInfo{}] {
        if (m_stopping) return;
        std::string err;
        AudioPtr a = DecodeAudioFile(assetId.substr(5), err, !source.orangatorPatch.empty());
#ifdef SCBEATS_ORANGATOR
        // Moving a project can leave the original WAV behind. Rebuild in memory
        // only. Never write to a path supplied by a kit or host state.
        if (!a && !source.orangatorPatch.empty()) a = OrangatorWindow::Restore(source, err);
#endif
        if (!a)
        {
            SetSound(assetId, SoundState::Failed, "Local file: " + err);
            return;
        }
        SetSound(assetId, SoundState::Ready, {});
        Result r{Result::Type::Sound};
        r.assetId = assetId;
        r.audio = std::move(a);
        Post(std::move(r));
    });
}

void CloudSession::LoadSoundNow(const std::string& assetId, const SoundInfo& info, bool acceptTerms)
{
    if (m_stopping) return;
    auto decode = [&](const fs::path& file) {
        std::string err;
        AudioPtr a = DecodeAudioFile(sc::PathToUtf8(file), err);
        if (!a)
        {
            SetSound(assetId, SoundState::Failed, "Could not decode: " + err);
            return true;
        }
        SetSound(assetId, SoundState::Ready, {});
        Result r{Result::Type::Sound};
        r.assetId = assetId;
        r.audio = std::move(a);
        Post(std::move(r));
        return true;
    };

    sc::LocalLibrary lib(sc::LocalLibrary::DefaultRoot(), m_client->ApiBase());
    (void)lib.Load();
    // 1. downloaded before
    if (auto f = LibraryFile(lib, assetId)) return (void)decode(*f);
    // 2. a generation of the user's, fetched when it went onto a pad
    if (const fs::path gen = DataFolder() / "cache" / "generated" / (assetId + ".wav"); fs::is_regular_file(gen)) return (void)decode(gen);
    // 3. the site's web copy, cached
    const fs::path web = DataFolder() / "cache" / "web" / (assetId + ".flac");
    std::error_code ec;
    if (fs::is_regular_file(web, ec)) return (void)decode(web);

    // 4. the site's web copy: lossless (FLAC), what the site's pads play, and no bigger than it has
    // to be; the original only when there is none
    std::string webError;
    if (!info.audioUrl.empty())
    {
        SetSound(assetId, SoundState::Loading, "Downloading...");
        auto progress = [&](int64_t got) {
            char b[64];
            std::snprintf(b, sizeof b, "Downloading... %.1f MB", double(got) / (1024.0 * 1024.0));
            SetSound(assetId, SoundState::Loading, b);
        };
        if (DownloadTo(info.audioUrl, web, webError, progress)) return (void)decode(web);
    }

    // 5. signed in: the original, into the user's library (shared with Player)
    if (m_client->IsSignedIn())
    {
        SetSound(assetId, SoundState::Loading, "Downloading the original...");
        auto acquired = m_client->Acquire(sc::Target::Asset(assetId), acceptTerms);
        if (!acquired && acquired.error().Is("terms_not_accepted"))
        {
            Update([&](View& v) {
                v.termsNeeded = true;
                v.termsUrl = sc::TermsUrl(acquired.error()).empty() ? "https://sample.cloud/terms" : sc::TermsUrl(acquired.error());
                auto& s = v.sounds[assetId];
                s.state = SoundState::Failed;
                s.message = "Accept sample.cloud's terms to download";
            });
            std::lock_guard<std::mutex> lock(m_mutex);
            m_waitingForTerms.emplace_back(assetId, info);
            return;
        }
        if (!acquired)
        {
            HandleSignedOutError(acquired.error());
            SetSound(assetId, SoundState::Failed, webError.empty() ? Friendly(acquired.error()) : "Could not download: " + webError);
            return;
        }
        auto installed = m_client->Install(sc::Target::Asset(assetId), lib, {});
        if (!installed)
        {
            HandleSignedOutError(installed.error());
            SetSound(assetId, SoundState::Failed, webError.empty() ? Friendly(installed.error()) : "Could not download: " + webError);
            return;
        }
        fs::path main = installed->MainFile();
        if (main.empty())
            for (const auto& f : installed->manifest.files)
                if (IsAudioFileName(f.path) && installed->report.files.count(f.path))
                    if (auto p = lib.FilePath(installed->state, f.path))
                    {
                        main = *p;
                        break;
                    }
        if (!main.empty()) return (void)decode(main);
        SetSound(assetId, SoundState::Failed, "The download has no audio file");
        return;
    }
    if (!webError.empty())
    {
        SetSound(assetId, SoundState::Failed, "Could not download: " + webError);
        return;
    }
    SetSound(assetId, SoundState::Failed, "Sign in to play", true);
}

void CloudSession::AcceptTerms()
{
    std::vector<std::pair<std::string, SoundInfo>> waiting;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        waiting.swap(m_waitingForTerms);
        m_view.termsNeeded = false;
    }
    for (auto& [id, info] : waiting)
    {
        SetSound(id, SoundState::Loading, "Loading...");
        m_soundJobs.Post([this, id = id, info = info] { LoadSoundNow(id, info, true); });
    }
}

void CloudSession::DeclineTerms()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_waitingForTerms.clear();
    m_view.termsNeeded = false;
}

void CloudSession::RequestPreview(const std::string& assetId, const std::string& url)
{
    if (!SafeId(assetId) || url.empty()) return;
    bool generation = false;
    Update([&](View& v) {
        v.previewId = assetId;
        v.previewLoading = true;
        for (const auto& g : v.generations) generation = generation || g.id == assetId;
    });
    m_previewJobs.Post([this, assetId, url, generation] {
        const fs::path file = DataFolder() / "cache" / "previews" / (assetId + ".mp3");
        std::error_code ec;
        std::string err;
        // one that does not come is said, and its row shows play again
        auto fail = [&](const std::string& why) {
            Update([&](View& v) {
                if (v.previewId == assetId) v.previewId.clear(), v.previewLoading = false;
                v.previewError = "Could not play it: " + why;
                ++v.previewErrors;
            });
        };
        if (!fs::is_regular_file(file, ec) && !DownloadTo(url, file, err))
        {
            // a generation's link is signed for an hour: a fresh one, and once more (a moment later,
            // for one that has only just been made)
            if (!generation) return fail(err.empty() ? "the download failed" : err);
            std::this_thread::sleep_for(std::chrono::milliseconds(800));
            auto g = m_client->GetGeneration(assetId);
            if (!g || g->audioUrl.empty()) return fail(err.empty() ? "the download failed" : err);
            Update([&](View& v) {
                for (auto& x : v.generations)
                    if (x.id == assetId) x.audioUrl = g->audioUrl;
            });
            err.clear();
            if (!DownloadTo(g->audioUrl, file, err)) return fail(err.empty() ? "the download failed" : err);
        }
        AudioPtr a = DecodeAudioFile(sc::PathToUtf8(file), err);
        if (!a)
        {
            fs::remove(file, ec); // not kept: the next try downloads it again
            return fail(err.empty() ? "the file could not be read" : err);
        }
        Update([&](View& v) {
            if (v.previewId == assetId) v.previewLoading = false;
        });
        Result r{Result::Type::Preview};
        r.assetId = assetId;
        r.audio = std::move(a);
        Post(std::move(r));
    });
}

void CloudSession::EndPreview(const std::string& assetId)
{
    Update([&](View& v) {
        if (assetId.empty() || v.previewId == assetId) v.previewId.clear(), v.previewLoading = false;
    });
}

// --- generating ----------------------------------------------------------------------------------

void CloudSession::SetGenerationError(View& v, const sc::Error& e)
{
    if (e.kind == sc::Error::Kind::Api && e.status == 403 && e.message.find("scope") != std::string::npos)
    {
        v.genNeedsScope = true;
        v.genError.clear();
        return;
    }
    v.genError = e.Is("email_not_verified") || e.Is("email_unverified") ? "Confirm your email on sample.cloud to generate sounds." : Friendly(e);
}

void CloudSession::ClearGenerationError()
{
    Update([](View& v) { v.genError.clear(); });
}

void CloudSession::LoadGenerationModels()
{
    Update([](View& v) {
        v.genModelsLoading = true;
        v.genModelsError.clear();
    });
    m_genModelJobs.Post([this] {
        auto r = m_client->GenerationModels();
        // development aid: the list from a file (GET /v1/generation-models as JSON), for models the
        // server doesn't offer yet
        if (const char* file = std::getenv("SCBEATS_GEN_MODELS_FILE"); file && *file)
        {
            std::ifstream in(sc::PathFromUtf8(file), std::ios::binary);
            const nlohmann::json j = nlohmann::json::parse(in, nullptr, false);
            if (j.is_object() && j.contains("data") && j["data"].is_array())
            {
                std::vector<sc::GenerationModel> models;
                for (const auto& m : j["data"]) models.push_back(sc::ParseGenerationModel(m));
                r = std::move(models);
            }
        }
        Update([&](View& v) {
            v.genModelsLoading = false;
            if (r)
                v.genModels = std::move(*r);
            else
                v.genModelsError = Friendly(r.error());
        });
    });
}

void CloudSession::LoadGenerations()
{
    Update([](View& v) { v.genListLoading = true; });
    m_genJobs.Post([this] {
        auto r = m_client->ListGenerations(50);
        if (!r) HandleSignedOutError(r.error());
        bool pending = false;
        Update([&](View& v) {
            v.genListLoading = false;
            v.genListLoaded = true;
            if (!r)
            {
                SetGenerationError(v, r.error());
                return;
            }
            v.generations = std::move(r->items);
            v.genUsage = r->usage;
            for (const auto& g : v.generations) pending = pending || g.Pending();
        });
        if (pending) StartGenerationPolling();
    });
}

void CloudSession::Generate(const sc::GenerationRequest& request)
{
    Update([](View& v) {
        v.genStarting = true;
        v.genError.clear();
    });
    m_genJobs.Post([this, request] {
        auto r = m_client->CreateGeneration(request);
        if (!r) HandleSignedOutError(r.error());
        Update([&](View& v) {
            v.genStarting = false;
            if (!r)
            {
                SetGenerationError(v, r.error());
                return;
            }
            v.generations.insert(v.generations.begin(), *r);
            v.genUsage.usedToday++;
            v.genUsage.pending++;
        });
        if (r) StartGenerationPolling();
    });
}

void CloudSession::DeleteGeneration(const std::string& id)
{
    m_genJobs.Post([this, id] {
        auto r = m_client->DeleteGeneration(id);
        Update([&](View& v) {
            if (!r && r.error().status != 404)
            {
                SetGenerationError(v, r.error());
                return;
            }
            v.generations.erase(std::remove_if(v.generations.begin(), v.generations.end(), [&](const sc::Generation& g) { return g.id == id; }),
                                v.generations.end());
        });
    });
}

namespace
{
/// What a pad shows for a generated sound.
SoundInfo GenerationInfo(const sc::Generation& g)
{
    SoundInfo s;
    s.title = g.prompt.size() > 80 ? g.prompt.substr(0, 77) + "..." : g.prompt;
    s.packTitle = "Generated: " + g.modelLabel;
    s.publisher = "sample.cloud";
    const bool loop = g.bars > 0 || g.raw.value("params", nlohmann::json::object()).value("mode", std::string()) == "loop";
    s.sampleType = loop ? "loop" : g.bpm > 0 ? "" : "one_shot";
    s.bpm = loop ? double(g.bpm) : 0; // a loop's tempo is exact; a phrase's is only asked for
    s.durationMs = g.durationMs;
    s.sizeBytes = g.sizeBytes;
    return s;
}
} // namespace

void CloudSession::UseGeneration(const std::string& id, int pad)
{
    std::optional<sc::Generation> gen;
    Update([&](View& v) {
        for (const auto& g : v.generations)
            if (g.id == id && g.Done()) gen = g;
        if (gen) v.genFetchingId = id;
        v.genError.clear();
    });
    if (!gen) return;
    m_genJobs.Post([this, g = *gen, pad] {
        // the private copy on sample.cloud is what a kit saves; without one (older generations) a
        // file of this computer's
        const bool cloud = !g.privateAssetId.empty() && SafeId(g.privateAssetId);
        const fs::path file = cloud ? DataFolder() / "cache" / "generated" / (g.privateAssetId + ".wav")
                                    : DataFolder() / "Generated" / (g.id + ".wav");
        std::error_code ec;
        sc::Result<void> r;
        if (!fs::is_regular_file(file, ec)) r = m_client->DownloadGenerationAudio(g, file, &m_stopping);
        Update([&](View& v) {
            v.genFetchingId.clear();
            if (!r) SetGenerationError(v, r.error());
        });
        if (!r) return;
        Result res{Result::Type::Generated};
        res.assetId = cloud ? g.privateAssetId : "file:" + sc::PathToUtf8(file);
        res.info = GenerationInfo(g);
        res.pad = pad;
        {
            // decoded again from the file, not from a request made before it was there
            std::lock_guard<std::mutex> lock(m_mutex);
            m_requested.erase(res.assetId);
        }
        Post(std::move(res));
    });
}

void CloudSession::StartGenerationPolling()
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_polling) return;
        m_polling = true;
    }
    m_genPollJobs.Post([this] { PollGenerations(); });
}

void CloudSession::PollGenerations()
{
    for (;;)
    {
        for (int i = 0; i < 20; ++i) // two seconds, a quick exit when the plugin goes away
        {
            if (m_stopping) return;
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        std::vector<std::string> pending;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            for (const auto& g : m_view.generations)
                if (g.Pending()) pending.push_back(g.id);
            if (pending.empty() || m_view.account != Account::SignedIn)
            {
                m_polling = false;
                return;
            }
        }
        bool finished = false;
        for (const auto& id : pending)
        {
            if (m_stopping) return;
            auto r = m_client->GetGeneration(id);
            if (!r)
            {
                HandleSignedOutError(r.error());
                if (r.error().status == 404) // deleted elsewhere
                    Update([&](View& v) {
                        v.generations.erase(std::remove_if(v.generations.begin(), v.generations.end(), [&](const sc::Generation& g) { return g.id == id; }),
                                            v.generations.end());
                    });
                continue;
            }
            finished = finished || !r->Pending();
            Update([&](View& v) {
                for (auto& g : v.generations)
                    if (g.id == id) g = *r;
            });
        }
        if (finished) // the usage counts changed
            if (auto list = m_client->ListGenerations(1)) Update([&](View& v) { v.genUsage = list->usage; });
    }
}

// --- kits ----------------------------------------------------------------------------------------

// --- files for other programs ---------------------------------------------------------------------

namespace
{
/// A title as a file name on every system: no reserved characters, not too long, never empty.
std::string FileNameFrom(const std::string& title, const std::string& fallback)
{
    std::string s;
    for (unsigned char c : title)
        s.push_back(c < 0x20 || std::strchr("<>:\"/\\|?*", int(c)) ? ' ' : char(c));
    // collapse spaces, trim
    std::string t;
    for (char c : s)
        if (!(c == ' ' && (t.empty() || t.back() == ' '))) t.push_back(c);
    while (!t.empty() && (t.back() == ' ' || t.back() == '.')) t.pop_back();
    if (t.size() > 90)
    {
        size_t n = 90;
        while (n > 0 && (static_cast<unsigned char>(t[n]) & 0xC0) == 0x80) --n; // not inside a UTF-8 character
        t.resize(n);
        while (!t.empty() && (t.back() == ' ' || t.back() == '.')) t.pop_back();
    }
    return t.empty() ? fallback : t;
}

std::string BpmText(double bpm)
{
    char b[32];
    std::snprintf(b, sizeof b, std::fabs(bpm - std::round(bpm)) < 0.05 ? "%.0f" : "%.1f", bpm);
    return b;
}

bool Stretches(const CloudSession::ExportRequest& r)
{
    return r.info.sampleType == "loop" && r.info.bpm > 0 && r.bpm > 0 && std::fabs(r.info.bpm / r.bpm - 1.0) >= 0.0005;
}
} // namespace

std::string CloudSession::ExportsFolder() { return sc::PathToUtf8(DataFolder() / "Dragged"); }

std::string CloudSession::ExportKey(const ExportRequest& r)
{
    std::string k = r.assetId + "|" + (r.format.aiff ? "aif" : "wav") + std::to_string(r.format.bits);
    if (Stretches(r)) k += "|" + BpmText(r.bpm);
    return k;
}

void CloudSession::RequestExport(const ExportRequest& r)
{
    if (!SafeId(r.assetId)) return;
    const std::string key = ExportKey(r);
    bool start = false;
    Update([&](View& v) {
        auto it = v.exports.find(key);
        if (it != v.exports.end() && !it->second.failed) return; // there, or on its way
        v.exports[key] = View::Export{false, false, {}, "Preparing the file..."};
        start = true;
    });
    if (!start) return;
    m_exportJobs.Post([this, r, key] {
        if (m_stopping) return;
        auto set = [&](bool ready, bool failed, const std::string& path, const std::string& message) {
            Update([&](View& v) { v.exports[key] = View::Export{ready, failed, path, message}; }); // the editor redraws on its own
        };
        const bool stretch = Stretches(r);
        const bool aiff = r.format.aiff;
        const int bits = aiff ? (r.format.bits == 16 ? 16 : 24) : (r.format.bits == 16 || r.format.bits == 32 ? r.format.bits : 24);
        std::string name = FileNameFrom(r.info.title, r.assetId);
        if (stretch) name += " - " + BpmText(r.bpm) + " BPM";
        const fs::path folder = DataFolder() / "Dragged" / r.assetId /
                                ((aiff ? "aif" : "wav") + std::to_string(bits) + (stretch ? "-" + BpmText(r.bpm) + "bpm" : std::string()));
        const fs::path file = folder / (name + (aiff ? ".aif" : ".wav"));
        std::error_code ec;
        if (fs::is_regular_file(file, ec) && fs::file_size(file, ec) > 44) return set(true, false, sc::PathToUtf8(file), {});

        // the sound: downloaded before, a generation of the user's, or the site's lossless web copy
        std::optional<fs::path> src;
        {
            sc::LocalLibrary lib(sc::LocalLibrary::DefaultRoot(), m_client->ApiBase());
            (void)lib.Load();
            src = LibraryFile(lib, r.assetId);
        }
        if (!src)
            if (const fs::path gen = DataFolder() / "cache" / "generated" / (r.assetId + ".wav"); fs::is_regular_file(gen, ec)) src = gen;
        if (!src)
        {
            const fs::path web = DataFolder() / "cache" / "web" / (r.assetId + ".flac");
            if (!fs::is_regular_file(web, ec))
            {
                if (r.info.audioUrl.empty()) return set(false, true, {}, "No file of this sound to download");
                std::string err;
                set(false, false, {}, "Downloading...");
                if (!DownloadTo(r.info.audioUrl, web, err)) return set(false, true, {}, "Could not download: " + err);
            }
            src = web;
        }
        std::string err;
        AudioPtr audio = DecodeAudioFile(sc::PathToUtf8(*src), err);
        if (!audio) return set(false, true, {}, "Could not decode: " + err);
        LoopInfo loop;
        if (stretch)
        {
            set(false, false, {}, "Fitting it to " + BpmText(r.bpm) + " BPM...");
            AudioPtr fitted = WsolaStretch(*audio, r.info.bpm / r.bpm);
            if (!fitted) return set(false, true, {}, "Could not fit it to the tempo");
            audio = fitted;
            loop.bpm = r.bpm;
        }
        else if (r.info.sampleType == "loop" && r.info.bpm > 0)
            loop.bpm = r.info.bpm;
        if (loop.bpm > 0) loop.beats = int(std::lround(audio->Seconds() * loop.bpm / 60.0));
        fs::create_directories(folder, ec);
        FileFormat f;
        f.aiff = aiff;
        f.bits = bits;
        if (!WriteAudioFile(sc::PathToUtf8(file), *audio, f, loop)) return set(false, true, {}, "Could not write " + sc::PathToUtf8(file));
        set(true, false, sc::PathToUtf8(file), {});
    });
}

std::string CloudSession::LocalKitsFolder() { return sc::PathToUtf8(DataFolder() / "Kits"); }

void CloudSession::ScanLocalKits(View& v) { v.localKits = LocalKits(); }

std::vector<CloudSession::KitEntry> CloudSession::LocalKits()
{
    std::vector<KitEntry> kits;
    std::error_code ec;
    for (fs::directory_iterator it(DataFolder() / "Kits", ec), end; !ec && it != end; it.increment(ec))
    {
        if (!it->is_regular_file(ec) || Lower(sc::PathToUtf8(it->path().extension())) != ".json") continue;
        KitEntry e;
        e.path = sc::PathToUtf8(it->path());
        e.title = sc::PathToUtf8(it->path().stem());
        std::ifstream f(it->path(), std::ios::binary);
        const nlohmann::json j = nlohmann::json::parse(f, nullptr, false);
        int pads = 0;
        if (j.is_object())
        {
            if (j.contains("title") && j["title"].is_string()) e.title = j["title"].get<std::string>();
            const KitData k = KitFromJson(j.value("kit", nlohmann::json::object()));
            for (const auto& p : k.pads) pads += p.HasSound() ? 1 : 0;
        }
        e.info = "on this computer \xC2\xB7 " + std::to_string(pads) + " pads";
        kits.push_back(std::move(e));
    }
    std::sort(kits.begin(), kits.end(), [](const KitEntry& a, const KitEntry& b) { return a.title < b.title; });
    return kits;
}

void CloudSession::LoadKits()
{
    Update([](View& v) {
        v.kitsLoading = true;
        v.kitsError.clear();
    });
    m_kitListJobs.Post([this] {
        std::vector<KitEntry> mine, pub;
        std::string error;
        if (m_client->IsSignedIn())
        {
            sc::KitQuery q;
            q.scope = "mine";
            auto r = m_client->ListKits(q);
            if (r)
                for (const auto& k : *r) mine.push_back({k.id, {}, k.title, KitInfoLine(k, true)});
            else
            {
                HandleSignedOutError(r.error());
                error = Friendly(r.error());
            }
        }
        sc::KitQuery q;
        q.scope = "public";
        q.limit = 30;
        auto r = m_client->ListKits(q);
        if (r)
            for (const auto& k : *r) pub.push_back({k.id, {}, k.title, KitInfoLine(k, false)});
        else if (error.empty())
            error = Friendly(r.error());
        Update([&](View& v) {
            v.kitsLoading = false;
            v.kitsLoaded = true;
            v.myKits = std::move(mine);
            v.publicKits = std::move(pub);
            v.kitsError = error;
            ScanLocalKits(v);
        });
    });
}

void CloudSession::OpenKit(const std::string& id)
{
    Update([](View& v) {
        v.kitBusy = true;
        v.kitMessage = "Loading kit...";
    });
    m_kitJobs.Post([this, id] {
        auto kit = m_client->GetKit(id);
        if (!kit)
        {
            HandleSignedOutError(kit.error());
            Update([&](View& v) {
                v.kitBusy = false;
                v.kitMessage = kit.error().status == 404 ? "Kit not found, or it is private." : "Could not load the kit: " + Friendly(kit.error());
            });
            return;
        }
        Update([](View& v) {
            v.kitBusy = false;
            v.kitMessage.clear();
        });
        Result r{Result::Type::Kit};
        r.kit = std::move(*kit);
        Post(std::move(r));
    });
}

void CloudSession::OpenKitFile(const std::string& path)
{
    m_kitJobs.Post([this, path] {
        std::ifstream f(sc::PathFromUtf8(path), std::ios::binary);
        const fs::path name = sc::PathFromUtf8(path);
        nlohmann::json j = KitFileFromJson(nlohmann::json::parse(f, nullptr, false));
        if (j.is_null())
        {
            Update([&](View& v) { v.kitMessage = sc::PathToUtf8(name.filename()) + " is not a kit."; });
            return;
        }
        if (!j.contains("title") || j["title"] == "") j["title"] = sc::PathToUtf8(name.stem());
        Update([](View& v) { v.kitMessage.clear(); });
        Result r{Result::Type::Kit};
        r.kitPath = path;
        r.kitFile = std::move(j);
        Post(std::move(r));
    });
}

bool CloudSession::OpenKitJson(nlohmann::json kit)
{
    Result r{Result::Type::Kit};
    r.kitFile = KitFileFromJson(std::move(kit));
    if (r.kitFile.is_null()) return false;
    Post(std::move(r));
    return true;
}

std::string CloudSession::Describe(const sc::Error& e) { return Friendly(e); }
std::string CloudSession::DataFolderPath() { return sc::PathToUtf8(DataFolder()); }

SoundInfo CloudSession::InfoFrom(const sc::Asset& a)
{
    SoundInfo s;
    s.title = a.title;
    s.packTitle = a.pack ? a.pack->title : std::string();
    s.publisher = a.publisherName;
    s.sampleType = a.sampleType;
    s.bpm = LoopTempo(a.title, a.sampleType, a.bpm, a.durationMs);
    s.key = a.key;
    s.durationMs = a.durationMs;
    s.sizeBytes = a.downloadSizeBytes;
    s.previewUrl = a.previewMp3Url;
    s.audioUrl = a.webAudioUrl; // the full sound, also without signing in
    s.instrumentPaths = a.instruments; // paths: drums/kick
    return s;
}

void CloudSession::SaveKit(SaveRequest request)
{
    Update([](View& v) {
        v.kitBusy = true;
        v.kitMessage = "Saving...";
    });
    m_kitJobs.Post([this, rq = std::move(request)]() mutable {
        auto toFile = [&](const std::string& why) {
            const fs::path folder = DataFolder() / "Kits";
            std::error_code ec;
            fs::create_directories(folder, ec);
            const fs::path file = folder / sc::PathFromUtf8(FileNameFor(rq.title) + ".json");
            std::ofstream out(file, std::ios::binary | std::ios::trunc);
            out << rq.fileContents.dump(1);
            Update([&](View& v) {
                v.kitBusy = false;
                v.kitMessage = out ? "Saved on this computer" + why + "." : "Could not write " + sc::PathToUtf8(file);
                v.kitsLoaded = false;
            });
            if (!out) return;
            Result r{Result::Type::KitSaved};
            r.kitPath = sc::PathToUtf8(file);
            Post(std::move(r));
        };
        if (rq.toFile) return toFile("");
        if (!m_client->IsSignedIn()) return toFile(" (sign in to save on sample.cloud)");

        // the pads' own files first: each becomes an unlisted sound of the user's
        std::map<std::string, std::string> uploaded;
        std::string uploadError;
        if (rq.uploadFiles)
        {
            std::vector<std::string> files;
            for (const auto& p : rq.kit.pads)
                if (p.IsLocalFile() && std::find(files.begin(), files.end(), p.assetId) == files.end()) files.push_back(p.assetId);
            for (size_t i = 0; i < files.size(); ++i)
            {
                const fs::path path = sc::PathFromUtf8(files[i].substr(5));
                if (!uploadError.empty() && uploaded.empty()) break; // the first failed: the rest would too
                Update([&](View& v) {
                    v.kitMessage = "Uploading " + std::to_string(i + 1) + " of " + std::to_string(files.size()) + ": " +
                                   sc::PathToUtf8(path.filename()) + "...";
                });
                auto up = m_client->UploadKitSound(path, true, &m_stopping);
                if (up)
                    uploaded[files[i]] = up->assetId;
                else
                {
                    HandleSignedOutError(up.error());
                    if (uploadError.empty())
                        uploadError = up.error().status == 403 ? "confirm your email on sample.cloud to upload sounds"
                                                               : sc::PathToUtf8(path.filename()) + ": " + Friendly(up.error());
                }
                if (m_stopping) return;
            }
            for (auto& p : rq.kit.pads)
                if (const auto it = uploaded.find(p.assetId); it != uploaded.end()) p.assetId = it->second;
        }
        int emptyPads = 0;
        for (const auto& p : rq.kit.pads) emptyPads += p.IsLocalFile() ? 1 : 0;

        sc::KitInput in;
        in.title = rq.title;
        in.visibility = rq.visibility;
        in.data = KitToJson(rq.kit, true);
        std::string newId = rq.id;
        sc::Error err;
        bool ok = true;
        if (rq.id.empty())
        {
            auto r = m_client->CreateKit(in);
            if (r)
                newId = *r;
            else
            {
                ok = false;
                err = r.error();
            }
        }
        else if (auto r = m_client->UpdateKit(rq.id, in); !r)
        {
            ok = false;
            err = r.error();
        }
        if (!ok)
        {
            HandleSignedOutError(err);
            Update([&](View& v) {
                v.kitBusy = false;
                v.kitMessage = "Not saved: " + Friendly(err) + ". Kits > Save as a file keeps it on this computer.";
            });
            // what was uploaded stays the user's: the pads use it from now on
            if (!uploaded.empty())
            {
                Result r{Result::Type::KitSaved};
                r.uploaded = std::move(uploaded);
                Post(std::move(r));
            }
            return;
        }
        std::string msg = "Saved on sample.cloud.";
        if (emptyPads)
            msg = "Saved; " + std::to_string(emptyPads) + " pad(s) with files from this computer are empty on sample.cloud" +
                  (uploadError.empty() ? std::string(".") : " (" + uploadError + ").");
        Update([&](View& v) {
            v.kitBusy = false;
            v.kitMessage = msg;
            v.kitsLoaded = false;
        });
        Result r{Result::Type::KitSaved};
        r.kitId = newId;
        r.uploaded = std::move(uploaded);
        // the uploaded sounds' web copies, so they play where the file is not
        if (!r.uploaded.empty())
            if (auto kit = m_client->GetKit(newId)) r.kit = std::move(*kit);
        Post(std::move(r));
    });
}

void CloudSession::DeleteKit(const std::string& id, const std::string& path)
{
    m_kitJobs.Post([this, id, path] {
        std::string msg = "Deleted.";
        if (!path.empty())
        {
            std::error_code ec;
            if (!fs::remove(sc::PathFromUtf8(path), ec)) msg = "Not deleted.";
        }
        else if (auto r = m_client->DeleteKit(id); !r)
            msg = "Not deleted: " + Friendly(r.error());
        Update([&](View& v) {
            v.kitMessage = msg;
            v.kitsLoaded = false;
        });
        LoadKits(); // the menu shows the list without it
    });
}

void CloudSession::ClearKitMessage()
{
    Update([](View& v) { v.kitMessage.clear(); });
}

std::string CloudSession::SoundPageUrl(const std::string& assetId) { return "https://sample.cloud/sounds/" + assetId; }
std::string CloudSession::RightsUrl(const std::string& assetId) { return "https://sample.cloud/rights?asset=" + assetId; }
std::string CloudSession::KitUrl(const std::string& kitId) const { return sc::KitPageUrl(m_client->AuthBase(), kitId); }

} // namespace scbeats
