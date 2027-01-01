#include "stretch.h"

#include <algorithm>
#include <cmath>

namespace scbeats
{

namespace
{
constexpr double kPi = 3.14159265358979323846;

std::vector<float> Mono(const AudioBuffer& in)
{
    const size_t n = in.Frames();
    std::vector<float> m(n, 0.0f);
    const float k = 1.0f / float(std::max(1, in.Channels()));
    for (const auto& c : in.channels)
        for (size_t i = 0; i < n; ++i) m[i] += c[i] * k;
    return m;
}

/// The signal with `pad` samples of its own wrap-around on either side, so reads need no modulo.
std::vector<float> Wrapped(const std::vector<float>& x, size_t pad)
{
    const long long n = (long long)x.size();
    std::vector<float> e(x.size() + 2 * pad);
    for (size_t i = 0; i < e.size(); ++i)
    {
        long long k = ((long long)i - (long long)pad) % n;
        if (k < 0) k += n;
        e[i] = x[size_t(k)];
    }
    return e;
}
} // namespace

std::vector<size_t> Onsets(const std::vector<float>& x, double sr)
{
    const size_t hop = std::max<size_t>(64, size_t(std::lround(sr * 0.0058)));
    const size_t win = hop * 4;
    const size_t frames = x.size() > win ? (x.size() - win) / hop + 1 : 1;
    // log energy of the first difference (weights the highs, where attacks show)
    std::vector<float> e(frames, 0.0f);
    for (size_t f = 0; f < frames; ++f)
    {
        double s = 0;
        const size_t a = f * hop;
        for (size_t i = a + 1; i < a + win && i < x.size(); ++i)
        {
            const double d = double(x[i]) - double(x[i - 1]);
            s += d * d;
        }
        e[f] = float(std::log10(1e-10 + s / double(win)) * 10.0);
    }
    std::vector<float> flux(frames, 0.0f);
    for (size_t f = 1; f < frames; ++f) flux[f] = std::max(0.0f, e[f] - e[f - 1]);
    // a peak over its neighbourhood's median plus a margin, at least 45 ms after the last
    const long long minGap = std::llround((0.045 * sr) / double(hop));
    std::vector<size_t> out = {0};
    long long last = -minGap;
    std::vector<float> sorted;
    for (size_t f = 1; f + 1 < frames; ++f)
    {
        sorted.clear();
        const size_t lo = f > 10 ? f - 10 : 1, hi = std::min(frames - 1, f + 10);
        for (size_t j = std::max<size_t>(1, lo); j <= hi; ++j) sorted.push_back(flux[j]);
        std::nth_element(sorted.begin(), sorted.begin() + long(sorted.size() / 2), sorted.end());
        const float median = sorted[sorted.size() / 2];
        const float v = flux[f];
        if (v < 3 || v < median * 1.5f + 2) continue;
        bool peak = true;
        for (size_t j = std::max<size_t>(1, f > 3 ? f - 3 : 1); j <= std::min(frames - 1, f + 3); ++j)
            if (flux[j] > v) peak = false;
        if (!peak || (long long)f - last < minGap) continue;
        last = (long long)f;
        // the attack is somewhere in this frame's window: where the signal first gets loud there,
        // then back to the zero crossing within 2 ms before it, so the slice starts just before it
        const size_t a = f * hop > hop ? f * hop - hop : 0;
        const size_t b = std::min(x.size(), f * hop + win + hop);
        float top = 0;
        for (size_t i = a; i < b; ++i) top = std::max(top, std::fabs(x[i]));
        size_t p = a;
        while (p < b && std::fabs(x[p]) < top * 0.3f) ++p;
        const size_t back2ms = size_t(std::lround(sr * 0.002));
        const size_t back = p > back2ms ? p - back2ms : 0;
        for (size_t i = p; i > back && i < x.size(); --i)
        {
            if ((x[i - 1] <= 0 && x[i] > 0) || (x[i - 1] >= 0 && x[i] < 0))
            {
                p = i;
                break;
            }
        }
        if (p > out.back() + hop) out.push_back(p);
    }
    return out;
}

AudioPtr SliceStretch(const AudioBuffer& in, double scale, int* slices)
{
    const size_t n = in.Frames();
    if (n == 0 || scale <= 0) return nullptr;
    const std::vector<size_t> cuts = Onsets(Mono(in), in.sampleRate);
    const size_t outLen = std::max<size_t>(1, size_t(std::llround(double(n) * scale)));
    auto out = std::make_shared<AudioBuffer>();
    out->sampleRate = in.sampleRate;
    out->channels.assign(in.channels.size(), std::vector<float>(outLen, 0.0f));
    const size_t fadeIn = size_t(std::lround(in.sampleRate * 0.001));
    const size_t fadeOut = size_t(std::lround(in.sampleRate * 0.004));
    for (size_t k = 0; k < cuts.size(); ++k)
    {
        const size_t a = cuts[k];
        const size_t b = k + 1 < cuts.size() ? cuts[k + 1] : n;
        const size_t dst = size_t(std::llround(double(a) * scale));
        if (dst >= outLen) continue;
        const size_t next = k + 1 < cuts.size() ? size_t(std::llround(double(b) * scale)) : outLen;
        const long long room = (long long)next - (long long)dst;
        const long long len = std::min<long long>({(long long)(b - a), room, (long long)(outLen - dst)});
        if (len <= 0) continue;
        const bool cut = len < (long long)(b - a);
        for (size_t c = 0; c < in.channels.size(); ++c)
        {
            const auto& s = in.channels[c];
            auto& o = out->channels[c];
            for (long long i = 0; i < len; ++i)
            {
                float g = 1;
                if (k > 0 && size_t(i) < fadeIn) g = float(i) / float(fadeIn);
                if (cut && i > len - (long long)fadeOut) g *= std::max(0.0f, float(len - i) / float(fadeOut));
                o[dst + size_t(i)] = s[a + size_t(i)] * g;
            }
        }
    }
    if (slices) *slices = int(cuts.size());
    return out;
}

AudioPtr WsolaStretch(const AudioBuffer& in, double scale)
{
    const size_t n = in.Frames();
    if (n == 0 || scale <= 0) return nullptr;
    const size_t N = size_t(1) << int(std::lround(std::log2(in.sampleRate * 0.046)));
    const double Hs = double(N / 2);
    const double Ha = Hs / scale;
    const long long tol = (long long)(N / 4);
    const size_t outLen = std::max<size_t>(1, size_t(std::llround(double(n) * scale)));
    std::vector<std::vector<float>> out(in.channels.size(), std::vector<float>(outLen + N, 0.0f));
    std::vector<float> win(N);
    for (size_t i = 0; i < N; ++i) win[i] = float(0.5 - 0.5 * std::cos(2 * kPi * double(i) / double(N)));
    // positions are kept within 0..n; the padding covers a window plus the search either side
    const size_t pad = 2 * N + size_t(tol) + 2;
    const std::vector<float> x = Wrapped(Mono(in), pad);
    std::vector<std::vector<float>> ext;
    for (const auto& c : in.channels) ext.push_back(Wrapped(c, pad));
    const long long nn = (long long)n;
    auto wrap = [nn](long long i) { return ((i % nn) + nn) % nn; };
    // similarity of the natural continuation and a candidate, on every 4th sample of half a window
    const size_t L = N / 2;
    auto corr = [&](long long p, long long q) {
        double s = 0, ea = 0, eb = 0;
        for (size_t i = 0; i < L; i += 4)
        {
            const double u = x[size_t((long long)pad + p + (long long)i)];
            const double v = x[size_t((long long)pad + q + (long long)i)];
            s += u * v;
            ea += u * u;
            eb += v * v;
        }
        return s / std::sqrt(ea * eb + 1e-12);
    };
    long long prev = 0;
    const size_t hs = N / 2;
    for (size_t m = 0; m * hs < outLen; ++m)
    {
        long long pos = 0;
        if (m > 0)
        {
            const long long target = wrap(prev + (long long)hs);
            // the nominal place, on the same side of the wrap as the target
            long long nominal = wrap(std::llround(double(m) * Ha));
            if (nominal - target > nn / 2)
                nominal -= nn;
            else if (target - nominal > nn / 2)
                nominal += nn;
            long long best = nominal;
            double bestScore = -1e300;
            // coarse search in steps of 2, then the neighbours of the best
            for (long long d = -tol; d <= tol; d += 2)
            {
                const double sc = corr(target, nominal + d);
                if (sc > bestScore)
                {
                    bestScore = sc;
                    best = nominal + d;
                }
            }
            const long long coarse = best;
            for (long long d : {-1LL, 1LL})
            {
                const double sc = corr(target, coarse + d);
                if (sc > bestScore)
                {
                    bestScore = sc;
                    best = coarse + d;
                }
            }
            pos = wrap(best);
        }
        const size_t o0 = m * hs;
        for (size_t c = 0; c < ext.size(); ++c)
        {
            const auto& src = ext[c];
            auto& o = out[c];
            const size_t base = pad + size_t(pos);
            for (size_t i = 0; i < N; ++i) o[o0 + i] += src[base + i] * win[i];
        }
        prev = pos;
    }
    // the first half window had no window before it to add up with, and what ran past the end
    // belongs to the start of the loop's next round
    auto result = std::make_shared<AudioBuffer>();
    result->sampleRate = in.sampleRate;
    for (auto& o : out)
    {
        for (size_t i = 0; i < N && i < outLen; ++i) o[i] += o[outLen + i];
        o.resize(outLen);
        result->channels.push_back(std::move(o));
    }
    return result;
}

namespace
{
/// A loop stretched to outLen samples, its pitch kept. `anchors` are input positions (attacks,
/// ascending) whose surroundings are copied as they are to where they fall in the output, so a hit
/// is neither smeared nor doubled; what lies between them takes all the stretching. The windows are
/// laid evenly around the output, so they add up to the same level at the loop's seam as elsewhere.
std::vector<std::vector<float>> StretchAround(const AudioBuffer& in, size_t outLen, const std::vector<size_t>& anchors)
{
    const long long n = (long long)in.Frames();
    const long long len = (long long)outLen;
    const long long N = 1LL << int(std::lround(std::log2(in.sampleRate * 0.046)));
    const long long H = N / 2;
    const double tol = double(N / 4);
    const double scale = double(len) / double(n);
    // a whole number of windows around the output: the hop is H give or take a little
    const long long frames = std::max<long long>(2, std::llround(double(len) / double(H)));
    std::vector<std::vector<float>> out(in.channels.size(), std::vector<float>(outLen, 0.0f));
    std::vector<float> sum(outLen, 0.0f), win(size_t(N), 0.0f);
    for (long long i = 0; i < N; ++i) win[size_t(i)] = float(0.5 - 0.5 * std::cos(2 * kPi * double(i) / double(N)));
    // positions are window centres within 0..n; the padding covers a window plus the search either side
    const long long pad = 3 * N;
    const std::vector<float> x = Wrapped(Mono(in), size_t(pad));
    std::vector<std::vector<float>> ext;
    for (const auto& c : in.channels) ext.push_back(Wrapped(c, size_t(pad)));
    auto wrap = [](long long i, long long m) { return ((i % m) + m) % m; };
    // similarity of the natural continuation and a candidate (window centres), on every 4th sample
    // of the half window where the two overlap
    auto corr = [&](long long p, long long q) {
        double s = 0, ea = 0, eb = 0;
        for (long long i = -H; i < 0; i += 4)
        {
            const double u = x[size_t(pad + p + i)], v = x[size_t(pad + q + i)];
            s += u * v;
            ea += u * u;
            eb += v * v;
        }
        return s / std::sqrt(ea * eb + 1e-12);
    };
    struct Mark
    {
        double from, to;
    };
    std::vector<Mark> marks;
    if (!anchors.empty())
    {
        // the anchors either side of the seam, a round earlier and later
        const double last = double(anchors.back()), first = double(anchors.front());
        marks.push_back({last - double(n), last * scale - double(len)});
        for (size_t a : anchors) marks.push_back({double(a), double(a) * scale});
        marks.push_back({first + double(n), first * scale + double(len)});
    }
    constexpr double kNone = 1e300;
    struct Place
    {
        double at, tol, lo, hi;
    };
    /// where the window centred at c in the output is read, how far it may shift, and its bounds
    auto place = [&](double c) -> Place {
        if (marks.empty()) return {c / scale, tol, -kNone, kNone};
        size_t k = 0;
        while (k + 1 < marks.size() && marks[k + 1].to <= c) ++k;
        const Mark a = marks[k];
        const Mark b = k + 1 < marks.size() ? marks[k + 1] : Mark{a.from + double(n), a.to + double(len)};
        const double da = c - a.to, db = b.to - c, h = double(H);
        // the two windows that cover an attack read it in place, both by the same small shift
        if (da < h && da <= db) return {a.from + da, in.sampleRate * 0.002, -kNone, kNone};
        if (db < h) return {b.from - db, in.sampleRate * 0.002, -kNone, kNone};
        const double t = (da - h) / std::max(1.0, b.to - a.to - 2 * h);
        const double from = a.from + h, to = b.from - h;
        // between attacks a window must not reach back over one: it would sound twice
        return {from + (to - from) * std::clamp(t, 0.0, 1.0), tol, from, std::max(from, to)};
    };
    long long prev = 0, prevOut = 0;
    for (long long m = 0; m < frames; ++m)
    {
        const long long c = std::llround(double(m) * double(len) / double(frames));
        const Place w = place(double(c));
        long long pos = std::llround(w.at);
        if (m > 0)
        {
            const long long target = wrap(prev + (c - prevOut), n);
            // the nominal place, on the same side of the wrap as the target
            const long long shift = pos - target > n / 2 ? -n : target - pos > n / 2 ? n : 0;
            const double nominal = double(pos + shift);
            const long long lo = (long long)std::max(std::ceil(nominal - w.tol), std::ceil(std::min(w.lo + double(shift), nominal)));
            const long long hi = (long long)std::min(std::floor(nominal + w.tol), std::floor(std::max(w.hi + double(shift), nominal)));
            long long best = pos + shift;
            double bestScore = -kNone;
            auto attempt = [&](long long q) {
                if (q < lo || q > hi) return;
                const double sc = corr(target, q);
                if (sc > bestScore)
                {
                    bestScore = sc;
                    best = q;
                }
            };
            // the untouched continuation first, then a coarse search in steps of 2 and the best's neighbours
            attempt(target);
            for (long long q = lo; q <= hi; q += 2) attempt(q);
            const long long coarse = best;
            attempt(coarse - 1);
            attempt(coarse + 1);
            pos = best;
        }
        pos = wrap(pos, n);
        const size_t base = size_t(pad + pos - H);
        for (size_t ch = 0; ch < ext.size(); ++ch)
        {
            long long j = wrap(c - H, len);
            for (long long i = 0; i < N; ++i)
            {
                out[ch][size_t(j)] += ext[ch][base + size_t(i)] * win[size_t(i)];
                if (++j == len) j = 0;
            }
        }
        long long j = wrap(c - H, len);
        for (long long i = 0; i < N; ++i)
        {
            sum[size_t(j)] += win[size_t(i)];
            if (++j == len) j = 0;
        }
        prev = pos;
        prevOut = c;
    }
    for (auto& o : out)
        for (size_t i = 0; i < outLen; ++i)
            if (sum[i] != 0) o[i] /= sum[i];
    return out;
}

/// A loop resampled to outLen samples with a windowed sinc (Hann, 16 zero crossings a side), read
/// around the seam. Played at the same sample rate it is x.size() / outLen times higher.
std::vector<float> ResampleLoop(const std::vector<float>& x, size_t outLen)
{
    if (x.size() == outLen) return x;
    const double step = double(x.size()) / double(outLen);
    // going up, what would pass half the sample rate is filtered out, from a little below it
    const double cut = step > 1 ? 0.95 / step : 1;
    const long long half = (long long)std::ceil(16 / cut);
    constexpr int kRes = 512;
    std::vector<float> table(size_t(half * kRes + 2));
    for (size_t i = 0; i < table.size(); ++i)
    {
        const double t = double(i) / kRes, a = kPi * t * cut;
        table[i] = t >= double(half) ? 0.0f : float(cut * (a == 0 ? 1 : std::sin(a) / a) * (0.5 + 0.5 * std::cos(kPi * t / double(half))));
    }
    const long long pad = half + 1;
    const std::vector<float> e = Wrapped(x, size_t(pad));
    std::vector<float> out(outLen);
    for (size_t i = 0; i < outLen; ++i)
    {
        const double p = double(i) * step;
        const long long k = (long long)p;
        const double f = p - double(k);
        double s = 0;
        for (long long j = -half + 1; j <= half; ++j)
        {
            const double u = std::fabs(double(j) - f) * kRes;
            const size_t q = size_t(u);
            s += double(e[size_t(pad + k + j)]) * (table[q] + (table[q + 1] - table[q]) * (u - double(q)));
        }
        out[i] = float(s);
    }
    return out;
}
} // namespace

AudioPtr FitLoop(const AudioBuffer& in, double scale, int semitones)
{
    const size_t n = in.Frames();
    if (n == 0 || scale <= 0) return nullptr;
    const size_t outLen = std::max<size_t>(1, size_t(std::llround(double(n) * scale)));
    // stretched to what the transposition then shrinks (or grows) to outLen
    const size_t mid = std::max<size_t>(1, size_t(std::llround(double(outLen) * std::pow(2.0, semitones / 12.0))));
    auto out = std::make_shared<AudioBuffer>();
    out->sampleRate = in.sampleRate;
    if (mid == n)
        out->channels = in.channels;
    else
        out->channels = StretchAround(in, mid, Onsets(Mono(in), in.sampleRate));
    for (auto& c : out->channels) c = ResampleLoop(c, outLen);
    return out;
}

} // namespace scbeats
