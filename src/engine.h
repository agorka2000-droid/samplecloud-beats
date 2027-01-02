#pragma once
// Engine: the voices and the effect buses. It plays what the main thread publishes as a Program
// (the 64 pads' settings and the sounds they play) and never allocates or frees on the audio
// thread:
//
// - Programs go from the main thread to the audio thread through one atomic slot; the audio thread
//   hands the one it stops using back through a small lock-free queue, and the main thread deletes
//   it (CollectGarbage).
// - Sounds are shared_ptr<const AudioBuffer>. The main thread keeps every sound a program may use
//   alive (the plugin's sound registry) and frees one only when nobody else holds it, so a voice
//   dropping its reference never frees memory on the audio thread.
// - The editor's pad hits reach the audio thread through a lock-free command queue.
//
// - Live (engine_live.cpp): pads that start, repeat and stop on the song's grid, or on their own.
//
// Voices follow the site's Web Audio voice: buffer -> envelope x level x velocity -> pan -> bus.

#include "audio_file.h"
#include "fx.h"
#include "kit.h"
#include "params.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

namespace scbeats
{

/// What the audio thread plays. Built on the main thread, read-only after Publish().
struct Program
{
    std::array<Pad, kPads> pads;
    /// What a hit of the pad plays: its sound, or the sound rendered at the kit's tempo.
    std::array<AudioPtr, kPads> play;
    /// The sound itself (the playhead is shown as a fraction of it).
    std::array<AudioPtr, kPads> base;
    /// The sound's own tempo, 0 if unknown.
    std::array<double, kPads> soundBpm{};
    /// The tempo `play` was rendered for, 0 when it is the sound itself.
    std::array<double, kPads> renderedBpm{};
    /// False while `play` is a stand-in: the render for this tempo is not ready yet.
    std::array<bool, kPads> fits;
    Program() { fits.fill(true); }
    /// Live: the step each pad waits for (Off: none), whether it repeats, and the length of a repeat
    /// in beats (0: not known, it goes round by itself).
    bool live = false;
    std::array<LiveStep, kPads> liveStep{};
    std::array<bool, kPads> liveLoop{};
    std::array<double, kPads> liveBeats{};
    /// A sound being listened to in the browser.
    AudioPtr audition;
    uint32_t auditionSerial = 0;
};

/// A pad filter (an RBJ biquad, transposed direct form II), for up to two channels.
struct Biquad
{
    float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
    float z1[2] = {}, z2[2] = {};
    void Clear() { z1[0] = z1[1] = z2[0] = z2[1] = 0; }
    float Run(float x, int ch)
    {
        const float y = b0 * x + z1[ch];
        z1[ch] = b1 * x - a1 * y + z2[ch];
        z2[ch] = b2 * x - a2 * y;
        return y;
    }
    /// 12 dB/octave high- or low-pass at hz with resonance q.
    void Set(bool highPass, double hz, double q, double sampleRate);
};

/// Every effect setting, as the parameters hold them (0..1 knobs, indexes).
struct FxSettings
{
    float volume = 0.8f;
    FxType slotType[kSlots] = {};
    float slotKnobs[kSlots][4] = {};
    int delayDivision = 6;
    float delayFeedback = 0.35f, delayTone = 0.6f, delayMix = 0;
    float reverbSize = 0.5f, reverbTone = 0.6f, reverbPreDelay = 0.1f, reverbMix = 0;
    float compThreshold = 1, compRatio = 0.35f, compRelease = 0.45f, compMakeup = 0;
};

/// Where the song is at the start of a block, in beats (quarter notes), while it runs.
struct SongGrid
{
    bool running = false;
    double beat = 0;
    double barBeats = 4;
    double origin = 0; ///< a bar line from which steps of several bars count
};

/// A pad in Live, for the editor.
enum class LiveState : uint8_t
{
    None,
    Waiting, ///< starts at its next grid line
    Playing,
    Stopping ///< plays until its next grid line
};

class Engine
{
public:
    Engine();
    ~Engine();
    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;

    // ---- main thread ----
    /// Allocates for this sample rate and block size (plugin inactive).
    void Prepare(double sampleRate, uint32_t maxFrames);
    /// Hands a new program to the audio thread (it takes it at its next block).
    void Publish(std::unique_ptr<Program> program);
    /// Deletes programs the audio thread no longer uses. Call often.
    void CollectGarbage();
    /// The program published last (main thread's view); nullptr before the first.
    const Program* Latest() const { return m_latest; }

    // commands from the editor (main thread; reach the audio thread with its next block)
    /// hit: a number for this hit, so that PadUp can end it alone; 0: none.
    void PadDown(int pad, int velocity, uint32_t hit = 0);
    /// Lets the pad go: the hit with this number, or (0) every one.
    void PadUp(int pad, uint32_t hit = 0);
    /// Stops the pad's sounds quickly (before listening to a new cut).
    void Hush(int pad);
    void StopAll();
    void PlayAudition(uint32_t serial, bool loop = false);
    void PauseAudition(bool paused);
    void StopAudition();
    /// Live: how long after a grid line a hit still counts for it (0..0.1 s). More where a touch takes
    /// its time to arrive.
    void SetLiveLate(double seconds) { m_liveLate.store(seconds < 0 ? 0 : seconds > 0.1 ? 0.1 : seconds, std::memory_order_relaxed); }

    // ---- audio thread ----
    /// Starts a block: takes a newer program and the editor's commands, clears the buses.
    void BeginBlock(uint32_t frames, double bpm, const SongGrid& song = {});
    /// Renders the voices for frames [from, to) of the block into the buses.
    void RenderVoices(uint32_t from, uint32_t to);
    /// A note from the host: every pad set to it, in any bank. velocity 0..127; 0 = note off.
    void NoteOn(int key, int velocity);
    void NoteOff(int key);
    void AllNotesOff();
    /// Runs the effects and writes the block.
    void EndBlock(float* outL, float* outR, uint32_t frames, const FxSettings& fx, double bpm);
    void ResetFx();

    // ---- for the editor (any thread) ----
    /// Hits of a pad so far (wraps): the editor flashes the pad when it changes.
    uint32_t Hits(int pad) const { return m_hits[size_t(pad)].load(std::memory_order_relaxed); }
    /// Where the newest voice of a pad is in its sound (0..1), -1 when none plays.
    float Playhead(int pad) const { return m_playhead[size_t(pad)].load(std::memory_order_relaxed); }
    /// The last note-on from the host: note | serial << 8.
    uint32_t LastNote() const { return m_lastNote.load(std::memory_order_relaxed); }
    /// The serial of the last audition that started, and whether an audition sounds now.
    uint32_t AuditionStarted() const { return m_auditionStarted.load(std::memory_order_acquire); }
    bool AuditionSounding() const { return m_auditionSounding.load(std::memory_order_relaxed); }
    /// Live: what a pad does, and the beats left until it starts or stops.
    LiveState Live(int pad) const { return m_liveState[size_t(pad)].load(std::memory_order_relaxed); }
    float LiveLeft(int pad) const { return m_liveLeft[size_t(pad)].load(std::memory_order_relaxed); }
    /// Live: beats since the last bar line, -1 while nothing runs.
    float LiveInBar() const { return m_liveInBar.load(std::memory_order_relaxed); }
    /// Live: the bar it is in, from 1 (the song's, or since the first loop), and the beats of a bar.
    int LiveBar() const { return m_liveBarNumber.load(std::memory_order_relaxed); }
    float LiveBarBeats() const { return m_liveBarBeats.load(std::memory_order_relaxed); }
    float PeakL() { return m_peak[0].exchange(0, std::memory_order_relaxed); }
    float PeakR() { return m_peak[1].exchange(0, std::memory_order_relaxed); }
    FxSlot& Slot(int s) { return m_slots[size_t(s)]; }
    Compressor& Comp() { return m_comp; }

private:
    struct Voice
    {
        bool active = false;
        int pad = -1; ///< -1: the audition
        AudioPtr buf;
        double pos = 0;  ///< frames into buf
        double from = 0, to = 0;
        bool loop = false, paused = false;
        bool cutFade = false; ///< ends before the sound's end: fades over the last 4 ms
        enum class Stage : uint8_t { Attack, Decay, Release } stage = Stage::Attack;
        float env = 0, level = 0, attackStep = 0, decayCoef = 0, sustain = 1, releaseStep = 0;
        uint64_t serial = 0;
        uint32_t hit = 0; ///< PadDown's number
        bool live = false;     ///< started by the grid
        bool latched = false;  ///< plays until the pad is hit again
        double anchor = 0;     ///< live: the beat this time round began
        const void* sound = nullptr; ///< live: which sound it plays, rendered or not
        double lenBeats = 0;   ///< live: a loop that repeats on the grid, after so many beats
        float fade = 1, fadeStep = 0; ///< live: taking over from another voice
        Biquad hp, lp;
        bool hpOn = false, lpOn = false;
        float hpHz = 0, hpQ = 0, lpHz = 0, lpQ = 0; ///< what the coefficients were made for
    };

    struct Command
    {
        enum class Type : uint8_t { PadDown, PadUp, Hush, StopAll, Audition, PauseAudition, StopAudition } type;
        int pad;
        int value;
        bool loop = false;
        uint32_t hit = 0;
    };

    /// A hit: played now, or left to the grid.
    void Trigger(int pad, int velocity, uint32_t hit = 0);
    /// The new voice, or nullptr when the pad has nothing to play.
    Voice* Start(int pad, int velocity, uint32_t hit);
    void Untrigger(int pad, uint32_t hit = 0);
    /// What a stop pad does.
    void StopFrom(const Pad& p);
    void Release(Voice& v, float seconds);
    /// The voice's filters follow its pad (also while it plays); reset clears their memory.
    void UpdateFilters(Voice& v, const Pad& p, bool reset);
    Voice* FreeVoice();
    double RateOf(const Voice& v) const;
    bool PushCommand(const Command& c);
    void RenderSpan(uint32_t from, uint32_t to);

    // Live (engine_live.cpp)
    struct LiveWait
    {
        enum class What : uint8_t { None, Start, Stop } what = What::None;
        double at = 0;   ///< the beat
        double step = 4; ///< beats
        int velocity = 0;
        uint32_t hit = 0;
    };
    void LiveBegin(uint32_t frames, double bpm, const SongGrid& song);
    void LiveJump(double delta, double originBefore);
    bool LiveHit(int pad, int velocity, uint32_t hit);
    bool LiveLetGo(int pad);
    void LiveStop(int pad, double step);
    void LiveStart(int pad, int velocity, uint32_t hit, double line, double late);
    void LiveRepeat(Voice& v);
    void LiveFollow(Voice& v);
    void LiveSeam(Voice& v) const;
    void LiveStopAll();
    uint32_t LiveRun(uint32_t from, uint32_t to);
    void LiveShow();
    bool LiveSounds(int pad) const;
    bool LiveIdle() const;
    long long LiveFrame(double beat) const;
    double LiveNow() const;
    double LiveLine(double beat, double step) const;
    Voice* CrossFade(Voice& v);

    double m_sr = 48000;
    uint32_t m_maxFrames = 0;
    double m_bpm = 120;

    std::atomic<Program*> m_pending{nullptr};
    Program* m_current = nullptr; ///< audio thread's
    Program* m_latest = nullptr;  ///< main thread's view of what it published
    static constexpr size_t kRetired = 64;
    std::array<std::atomic<Program*>, kRetired> m_retired{};
    std::vector<Program*> m_unpublished; ///< main thread: replaced before the audio thread took them

    static constexpr size_t kCommands = 512;
    std::array<Command, kCommands> m_commands{};
    std::atomic<size_t> m_cmdWrite{0}, m_cmdRead{0};

    static constexpr int kVoices = 96;
    std::array<Voice, kVoices> m_voices;
    uint64_t m_serial = 0;

    std::array<LiveWait, kPads> m_waits{};
    std::atomic<double> m_liveLate{0.030};
    bool m_liveOn = false;
    bool m_liveSong = false;     ///< the grid is the song's
    double m_liveBeat = 0;       ///< at the block's first frame
    double m_liveNext = 0;       ///< where the next block should begin
    double m_livePerFrame = 1e-5, m_liveBar = 4, m_liveOrigin = 0;
    uint32_t m_frame = 0, m_blockFrames = 0; ///< rendered up to here, of the block's

    /// banks A-D, the master input (audition), then the pads' sends to the delay and the reverb
    static constexpr int kMasterBus = kBanks, kDelayBus = kBanks + 1, kReverbBus = kBanks + 2;
    std::vector<float> m_bus[kBanks + 3][2];

    std::array<FxSlot, kSlots> m_slots;
    Delay m_delay;
    Reverb m_reverb;
    // the same two on the pads' sends, only their echoes and tail; idle a while after the sends end
    Delay m_delaySend;
    Reverb m_reverbSend;
    uint64_t m_sendQuiet[2] = {~0ull >> 1, ~0ull >> 1}; ///< frames since a send last had sound
    Compressor m_comp;
    Smoothed m_volume;

    std::array<std::atomic<uint32_t>, kPads> m_hits{};
    std::array<std::atomic<float>, kPads> m_playhead{};
    std::array<std::atomic<LiveState>, kPads> m_liveState{};
    std::array<std::atomic<float>, kPads> m_liveLeft{};
    std::atomic<float> m_liveInBar{-1};
    std::atomic<int> m_liveBarNumber{0};
    std::atomic<float> m_liveBarBeats{4};
    std::atomic<uint32_t> m_lastNote{0};
    std::atomic<uint32_t> m_auditionStarted{0};
    std::atomic<bool> m_auditionSounding{false};
    std::atomic<float> m_peak[2] = {};
};

} // namespace scbeats
