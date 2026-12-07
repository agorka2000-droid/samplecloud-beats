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

} // namespace scbeats
