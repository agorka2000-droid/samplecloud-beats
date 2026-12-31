#include "pattern.h"

#include <algorithm>
#include <cctype>
#include <cmath>

namespace scbeats
{

using nlohmann::json;

namespace
{
constexpr int kHit = 100, kAccent = 127, kSoft = 60; // the first two as on the site

int DigitVelocity(int digit) { return int(std::lround(digit * 12.7)); }

void Trim(std::vector<int>& v)
{
    while (!v.empty() && v.back() == 0) v.pop_back();
}
} // namespace

Pattern PatternFromJson(const json& seq)
{
    Pattern p;
    if (!seq.is_object()) return p;
    if (const auto l = seq.find("length"); l != seq.end() && l->is_number()) p.length = std::clamp(int(l->get<double>()), 1, kMaxSeqSteps);
    if (const auto s = seq.find("swing"); s != seq.end() && s->is_number()) p.swing = std::clamp(s->get<double>(), kMinSwing, kMaxSwing);
    const auto steps = seq.find("steps");
    if (steps == seq.end() || !steps->is_object()) return p;
    for (auto it = steps->begin(); it != steps->end(); ++it)
    {
        // "bank:pad"
        const std::string& key = it.key();
        const size_t colon = key.find(':');
        if (colon != 1 || key.size() < 3 || key.size() > 4 || !it->is_array()) continue;
        if (!std::all_of(key.begin() + 2, key.end(), [](unsigned char c) { return std::isdigit(c); }) || !std::isdigit(static_cast<unsigned char>(key[0]))) continue;
        const int bank = key[0] - '0', index = std::stoi(key.substr(2));
        if (bank >= kBanks || index >= kPadsPerBank) continue;
        std::vector<int> row;
        for (const auto& v : *it)
        {
            if (row.size() >= size_t(kMaxSeqSteps)) break;
            row.push_back(v.is_number() ? std::clamp(int(v.get<double>()), 0, 127) : 0);
        }
        Trim(row);
        if (!row.empty()) p.steps[bank * kPadsPerBank + index] = std::move(row);
    }
    return p;
}

json PatternToJson(const Pattern& p, const json& before)
{
    json j = before.is_object() ? before : json::object();
    j["length"] = p.length;
    j["swing"] = p.swing == std::floor(p.swing) ? json(int(p.swing)) : json(p.swing);
    json steps = json::object();
    for (const auto& [pad, row] : p.steps)
    {
        std::vector<int> v = row;
        Trim(v);
        if (!v.empty()) steps[std::to_string(pad / kPadsPerBank) + ":" + std::to_string(pad % kPadsPerBank)] = v;
    }
    j["steps"] = std::move(steps);
    return j;
}

int PadFromName(const std::string& name)
{
    if (name.size() < 2 || name.size() > 3) return -1;
    const int bank = std::toupper(static_cast<unsigned char>(name[0])) - 'A';
    if (bank < 0 || bank >= kBanks) return -1;
    int n = 0;
    for (size_t i = 1; i < name.size(); ++i)
    {
        if (!std::isdigit(static_cast<unsigned char>(name[i]))) return -1;
        n = n * 10 + (name[i] - '0');
    }
    return n >= 1 && n <= kPadsPerBank ? bank * kPadsPerBank + n - 1 : -1;
}

std::string PadName(int pad) { return std::string(1, char('A' + pad / kPadsPerBank)) + std::to_string(pad % kPadsPerBank + 1); }

bool StepsFromText(const std::string& text, std::vector<int>& steps, std::string& error)
{
    steps.clear();
    for (const char c : text)
    {
        if (c == ' ' || c == '|') continue;
        if (c == '.' || c == '-')
            steps.push_back(0);
        else if (c == 'x')
            steps.push_back(kHit);
        else if (c == 'X')
            steps.push_back(kAccent);
        else if (c == 'o')
            steps.push_back(kSoft);
        else if (c >= '1' && c <= '9')
            steps.push_back(DigitVelocity(c - '0'));
        else
        {
            error = std::string("steps hold x, X, o, 1-9, . and - (spaces and | between them), not '") + c + "'";
            return false;
        }
    }
    return true;
}

std::string StepsToText(const std::vector<int>& steps, int length, bool* exact)
{
    std::string out;
    bool same = true;
    for (int i = 0; i < length; ++i)
    {
        if (i && i % kStepsPerBeat == 0) out += '|';
        const int v = size_t(i) < steps.size() ? steps[size_t(i)] : 0;
        if (v <= 0)
            out += '.';
        else if (v == kHit)
            out += 'x';
        else if (v == kAccent)
            out += 'X';
        else if (v == kSoft)
            out += 'o';
        else
        {
            const int digit = std::clamp(int(std::lround(v / 12.7)), 1, 9);
            same = same && DigitVelocity(digit) == v;
            out += char('0' + digit);
        }
    }
    if (exact) *exact = same;
    return out;
}

double PatternSeconds(const Pattern& p, double bpm) { return p.length * 60.0 / bpm / kStepsPerBeat; }

std::vector<PadHit> PatternHits(const Pattern& p, double bpm, int times)
{
    const double step = 60.0 / bpm / kStepsPerBeat;
    std::vector<PadHit> hits;
    for (int t = 0; t < times; ++t)
        for (int s = 0; s < p.length; ++s)
        {
            const double at = (double(t) * p.length + s) * step + (s % 2 ? (p.swing - 50) / 50 * step : 0);
            for (const auto& [pad, row] : p.steps)
                if (size_t(s) < row.size() && row[size_t(s)] > 0) hits.push_back({pad, row[size_t(s)], at, step * 0.9});
        }
    return hits;
}

} // namespace scbeats
