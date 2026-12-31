#pragma once
// The kit's step sequencer pattern, as the site's pads page keeps and plays it (KitData.seq:
// SeqSchema in packages/core/src/catalog/kits.ts, playback in apps/web/src/scripts/sequencer.ts of
// the SampleCloud repository). Beats has no sequencer of its own: the MCP server reads, writes and
// renders patterns.

#include "kit.h"

#include <map>
#include <string>
#include <vector>

namespace scbeats
{

constexpr int kMaxSeqSteps = 64;       ///< a kit's pattern
constexpr int kMaxRenderSteps = 256;   ///< one that is only rendered
constexpr int kStepsPerBeat = 4;       ///< a step is a 16th note
constexpr double kMinSwing = 50, kMaxSwing = 75;

struct Pattern
{
    int length = 16;   ///< steps
    double swing = 50; ///< 50 straight; every second 16th comes later as it grows, 66 is near triplets
    std::map<int, std::vector<int>> steps; ///< pad (0..63) -> velocity of each step, 0 = no note
};

Pattern PatternFromJson(const nlohmann::json& seq);
/// The site's form; before: the seq it replaces, whose other fields stay.
nlohmann::json PatternToJson(const Pattern& p, const nlohmann::json& before = nlohmann::json::object());

/// "A1" .. "D16" (also "a01") to 0..63; -1 when it is none.
int PadFromName(const std::string& name);
std::string PadName(int pad);

/// Steps written as text: x a hit (velocity 100), X an accent (127), o a soft one (60), 1..9 a
/// velocity of 10..90 percent, . or - a rest; spaces and | only for reading. False with error.
bool StepsFromText(const std::string& text, std::vector<int>& steps, std::string& error);
/// The steps as text, | between beats; exact: whether StepsFromText gives the same velocities back.
std::string StepsToText(const std::vector<int>& steps, int length, bool* exact = nullptr);

/// A hit of a pad: seconds from the start; a gate or loop pad is let go after length.
struct PadHit
{
    int pad = 0;
    int velocity = 100;
    double start = 0, length = 0.1;
};
double PatternSeconds(const Pattern& p, double bpm);
/// The pattern played `times` times, in time order. Timing as on the site: a step is a 16th, every
/// second one late by the swing, a note lasts 0.9 of a step.
std::vector<PadHit> PatternHits(const Pattern& p, double bpm, int times);

} // namespace scbeats
