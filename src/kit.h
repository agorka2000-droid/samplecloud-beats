#pragma once
// The kit: 4 banks x 16 pads, the same data the sample.cloud pads page keeps (KitDataSchema in the
// SampleCloud repository, packages/core/src/catalog/kits.ts), so a kit saved here opens on the site
// and the other way round.
//
// Pad numbering follows the MPC: pad 1 is bottom left, pad 16 top right. Default notes are
// 36 + bank * 16 + pad index (bank A starts at C1 = 36, the GM kick).

#include <nlohmann/json.hpp>

#include <array>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace scbeats
{

constexpr int kBanks = 4;
constexpr int kPadsPerBank = 16;
constexpr int kPads = kBanks * kPadsPerBank;
constexpr double kMinBpm = 20.0, kMaxBpm = 300.0;

enum class PadMode : uint8_t
{
    OneShot, ///< plays to the end, hits overlap
    Mono,    ///< plays to the end, a new hit cuts the one before
    Gate,    ///< stops on note off
    Loop,    ///< loops between the markers until note off
};

/// How a loop with a known tempo follows the kit's tempo.
enum class SyncMode : uint8_t
{
    Off,     ///< its own speed
    Pitch,   ///< sped up or slowed down, the pitch moving with it, like a record
    Slice,   ///< cut at its attacks, slices put on the new tempo's grid; pitch kept
    Stretch, ///< time-stretched (WSOLA); pitch kept
};

/// Live: the grid a pad starts and stops on. A part of a bar is a note value, the rest are bars.
enum class LiveStep : uint8_t
{
    Auto, ///< a pad: a loop takes the kit's step, other sounds play at once
    Off,  ///< plays at once
    Eighth,
    Quarter,
    Half,
    Bar1,
    Bar2,
    Bar4,
    Bar8,
    Count
};
/// Its length in beats (quarter notes); 0 for Off and Auto.
double LiveStepBeats(LiveStep s, double barBeats);
const char* LiveStepKey(LiveStep s); ///< in the kit's JSON: "auto", "off", "1/8" .. "1/2", "1" .. "8"
/// def when it is none of them.
LiveStep LiveStepFrom(const std::string& key, LiveStep def);

/// A pad that stops sounds instead of playing one.
enum class StopPad : uint8_t
{
    None,
    All,
    Group, ///< the pads of its choke group; everything when it is in none
};
const char* StopPadKey(StopPad s); ///< in the kit's JSON: "", "all", "group"

constexpr float kFilterMinHz = 20, kFilterMaxHz = 20000;
constexpr float kFilterFlatQ = 0.7071f, kFilterMinQ = 0.5f, kFilterMaxQ = 10;

struct Pad
{
    std::string assetId; ///< "ast_..."; empty = no sound. Local files: "file:<utf-8 path>"
    int note = 36;
    float gainDb = 0;   ///< -60..12
    float pan = 0;      ///< -1..1
    float tune = 0;     ///< semitones, -48..48
    float attack = 0;   ///< seconds, 0..10
    float decay = 0.3f;
    float sustain = 1;  ///< 0..1
    float release = 0.05f;
    PadMode mode = PadMode::OneShot;
    int choke = 0;      ///< 0 none, 1..16
    float velocity = 1; ///< 0: every hit at full level; 1: level follows velocity
    float start = 0;    ///< fraction of the sound
    float end = 1;
    SyncMode sync = SyncMode::Off;
    /// Written by the site's Loop Mixer, so that the loops of a mix stay together in its key and tempo.
    int shift = 0;      ///< with sync Stretch: semitones that leave the loop's length alone, -12..12
    float feel = 1;     ///< the tempo the loop is fitted to, over the kit's: 0.5 is half time; 0.125..8
    /// The pad's filters, 12 dB/octave: a high-pass (low cut) and a low-pass (high cut), each with
    /// a resonance (Q; 0.707 is flat). At the ends of the range they are off.
    float hpHz = kFilterMinHz;
    float hpQ = kFilterFlatQ;
    float lpHz = kFilterMaxHz;
    float lpQ = kFilterFlatQ;
    /// How much of the pad goes to the delay and the reverb (sends, 0..1), on top of their MIX.
    float delaySend = 0;
    float reverbSend = 0;
    LiveStep liveStart = LiveStep::Auto; ///< while the kit is Live
    bool autoKey = false; ///< tuned to the kit's key instead of by `tune` and `shift`, when both keys are known
    bool latch = false; ///< mode Loop: a hit starts it and the next one stops it, no holding
    StopPad stop = StopPad::None; ///< only without a sound

    bool HpOn() const { return hpHz > kFilterMinHz * 1.01f; }
    bool LpOn() const { return lpHz < kFilterMaxHz * 0.99f; }
    bool HasSound() const { return !assetId.empty(); }
    bool IsLocalFile() const { return assetId.rfind("file:", 0) == 0; }
    /// One shots and mono play to the end; note off doesn't stop them.
    bool PlaysToEnd() const { return mode == PadMode::OneShot || mode == PadMode::Mono; }
};

struct KitData
{
    float volume = 0.8f; ///< master level 0..1
    double bpm = 120;    ///< the kit's tempo
    std::string key;     ///< the kit's key, "Em" or "F#"; empty = none
    /// Live: loops start, repeat and stop on the song's grid, or on each other's when it is not running.
    bool live = false;
    LiveStep liveStart = LiveStep::Bar1; ///< never Auto or Off
    std::array<Pad, kPads> pads;
    /// Fields of the site's kit this plugin does not use (the sequencer pattern): kept as they
    /// are, so saving here keeps them.
    nlohmann::json extra = nlohmann::json::object();

    Pad& At(int bank, int index) { return pads[size_t(bank * kPadsPerBank + index)]; }
    const Pad& At(int bank, int index) const { return pads[size_t(bank * kPadsPerBank + index)]; }
};

Pad DefaultPad(int bank, int index);
KitData EmptyKit();

/// The site's KitData JSON. Local files go out as empty pads when forServer is set.
nlohmann::json KitToJson(const KitData& kit, bool forServer);
/// Reads the site's KitData; missing or invalid fields get their defaults.
KitData KitFromJson(const nlohmann::json& j);
/// A .json file as a kit file of this plugin ("kit", "title", "visibility", "id", "sounds"). Takes a
/// kit file, a kit as the sample.cloud API gives it (GET /v1/kits/{id}: the pads are in "data"), the
/// pads alone ("banks") and a saved plugin state. null when it is none of them.
nlohmann::json KitFileFromJson(nlohmann::json j);

/// What a pad's sound is: every field but the trigger note (moving and copying between pads).
void CopySound(const Pad& from, Pad& to);
/// Puts another sound on a pad: it plays whole, and what fitted the old one to a mix goes. An empty
/// id clears the pad.
void SetSound(Pad& pad, const std::string& assetId);

const char* ModeKey(PadMode m);
const char* SyncKey(SyncMode m);

/// What the plugin knows about a sound (from the catalog or the kit's sound list).
struct SoundInfo
{
    std::string title;
    std::string packTitle;
    std::string publisher;
    std::string sampleType; ///< "loop", "one_shot" or empty
    double bpm = 0;
    std::string key;
    int64_t durationMs = 0;
    int64_t sizeBytes = 0;
    std::string audioUrl;   ///< the site's web copy (FLAC), when known
    std::string previewUrl; ///< MP3 preview
    std::vector<std::string> instrumentPaths; ///< "drums/kick": what it plays, the pad's colour
    /// Why it can't be played: "", "sign_in", "unreleased", "removed", "missing" (local file gone).
    std::string unavailable;
    // Local kit / host state only. The server's kit contains asset IDs, never synth state.
    std::string orangatorPatch;
    int orangatorRate = 0, orangatorFrames = 0;
};
nlohmann::json SoundToJson(const SoundInfo& s);
SoundInfo SoundFromJson(const nlohmann::json& j);

/// Live: whether the pad repeats: its mode is Loop, or its sound is a loop (a file: one with a known
/// tempo) that it plays whole. A piece cut out of a loop is a hit, unless the mode says Loop.
bool IsLoopPad(const Pad& p, const SoundInfo* info);
/// The step the pad waits for in this kit; Off: it plays at once.
LiveStep LiveStepOf(const KitData& kit, int pad, const SoundInfo* info);
/// How the pad's loop follows the tempo: as set, but one on the grid that is set not to is stretched.
SyncMode LiveSync(const KitData& kit, int pad, const SoundInfo* info);
/// A key as this plugin writes it ("Em", "F#", "Bb"): a tonic and major or minor.
struct MusicalKey
{
    int tonic = 0; ///< 0 = C
    bool minor = false;
};
/// Reads "Em", "F#", "Ebm", "A minor", "C maj".
bool ParseKey(const std::string& text, MusicalKey& out);
std::string KeyName(const MusicalKey& key);
/// The fewest semitones (-5..6) that bring a sound into the key. A minor key and its relative major
/// have the same notes, so Am fits C as it is.
int SemitonesToKey(const MusicalKey& from, const MusicalKey& to);
/// Whether Auto does something for this pad: it is on, and the sound's key and the kit's are known.
bool AutoKeyWorks(const KitData& kit, int pad, const SoundInfo* info);
/// The pad with what Live and the kit's key make of its sync and its tuning. A loop that follows the
/// tempo is stretched then, so that the transposition leaves its length alone.
Pad PadAsPlayed(const KitData& kit, int pad, const SoundInfo* info);
/// The key the pad sounds in, tuning included; empty when unknown or between two keys.
std::string PadKey(const KitData& kit, int pad, const SoundInfo* info, double bpm);
/// A loop's tempo: the catalog's, but the one in its title when only that gives whole bars.
double LoopTempo(const std::string& title, const std::string& sampleType, double bpm, int64_t durationMs);

/// The bar line nearest to `at` within lo..hi, all fractions of the sound; its end counts as one.
/// `bar` is the length of a bar. `at` itself when there is no line in between.
float SnapToBar(float at, double bar, float lo, float hi);

/// A loop's length on the grid: the nearest whole beat if it is about that long, else the nearest quarter of one.
double LiveLoopBeats(double seconds, double bpm);

/// Where the kit lives on sample.cloud.
struct KitMeta
{
    std::string id; ///< "kit_..."; empty = not saved there
    std::string title;
    std::string visibility = "private"; ///< "private", "unlisted", "public"
    bool editable = true;              ///< the user's own (or a new one)
    std::string owner;                 ///< handle or name of the owner, for someone else's kit
};

std::string NoteName(int note);

/// What a pad plays, for its colour, as on the site's pads (apps/web/src/scripts/pad-colors.ts in
/// the SampleCloud repository): drums in the colours of Native Instruments' kits, one per role for the rest.
enum class PadType
{
    None,
    Kick,
    Snare,
    Clap,
    Hat,
    Cymbal,
    Perc,
    Bass,
    Chords,
    Melody,
    Vocals,
    Fx
};
/// From the sound's instrument paths, else from words in its title (a file from the computer).
PadType PadTypeOf(const std::vector<std::string>& instrumentPaths, const std::string& title);
uint32_t PadTypeColor(PadType t); ///< 0xRRGGBB; 0 for None
const char* PadTypeName(PadType t);

} // namespace scbeats
