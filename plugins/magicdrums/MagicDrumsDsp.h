#pragma once
// LiveRig Magic Drums: a drum gate keyed by a narrow band-pass around the loudest drum frequency.
// Listen finds the loudest RTA peak and sets the centre; the band-pass (Q 3) is the internal sidechain.
// Disable SC keys the gate from the full input, like a normal gate.
#include "../common/LrDsp.h"
#include <array>
#include <complex>
#include <functional>
#include <string>
#include <vector>

struct MagicDrums
{
    enum { threshold, range, attack, hold, release, hysteresis, freq, listen, disableSc, numIds };
    static constexpr int numParams = numIds;
    static constexpr bool hasSidechain = false;
    static constexpr char stateTag[5] = "MDRM";
    static constexpr double q = 3.0;
    static constexpr int bpStages = 4;   // four cascaded band-passes: 24 dB/oct skirts
    static constexpr double bpMakeup = 4.0;   // the narrow key band is quieter: keep the detector as sensitive

    static lr::ParamInfo info (int id)
    {
        switch (id)
        {
            case threshold:  return { "Threshold", "dB", lr::linTo (-40.0, -80.0, 0.0) };
            case range:      return { "Range", "dB", 1.0 };
            case attack:     return { "Attack", "ms", lr::logTo (0.5, 0.05, 50.0) };
            case hold:       return { "Hold", "ms", lr::linTo (50.0, 0.0, 500.0) };
            case release:    return { "Release", "ms", lr::logTo (100.0, 5.0, 2000.0) };
            case hysteresis: return { "Hysteresis", "dB", lr::linTo (3.0, 0.0, 12.0) };
            case freq:       return { "Centre", "Hz", lr::logTo (120.0, 20.0, 20000.0) };
            case listen:     return { "Listen", "", 0.0, 1 };
            default:         return { "Disable SC", "", 0.0, 1 };
        }
    }

    static double value (int id, double n)
    {
        switch (id)
        {
            case threshold:  return lr::linFrom (n, -80.0, 0.0);
            case range:      return lr::linFrom (n, 0.0, 80.0);
            case attack:     return lr::logFrom (n, 0.05, 50.0);
            case hold:       return lr::linFrom (n, 0.0, 500.0);
            case release:    return lr::logFrom (n, 5.0, 2000.0);
            case hysteresis: return lr::linFrom (n, 0.0, 12.0);
            case freq:       return lr::logFrom (n, 20.0, 20000.0);
            case listen:     return n > 0.5 ? 1.0 : 0.0;
            default:         return n > 0.5 ? 1.0 : 0.0;
        }
    }

    static std::string toText (int id, double n)
    {
        const double v = value (id, n);
        switch (id)
        {
            case threshold: case hysteresis: return lr::fmt ("%.1f dB", v);
            case range:      return v >= 79.95 ? std::string ("-inf dB") : lr::fmt ("-%.1f dB", v);
            case attack: case hold: case release: return lr::msText (v);
            case freq:       return lr::hzText (v);
            case listen:     return v > 0.5 ? "Listening" : "Off";
            default:         return v > 0.5 ? "Disabled" : "Band-pass";
        }
    }

    static double fromText (int id, double v)
    {
        switch (id)
        {
            case threshold:  return lr::linTo (v, -80.0, 0.0);
            case range:      return lr::linTo (std::abs (v), 0.0, 80.0);
            case attack:     return lr::logTo (v, 0.05, 50.0);
            case hold:       return lr::linTo (v, 0.0, 500.0);
            case release:    return lr::logTo (v, 5.0, 2000.0);
            case hysteresis: return lr::linTo (v, 0.0, 12.0);
            case freq:       return lr::logTo (v, 20.0, 20000.0);
            case listen:     return v > 0.5 ? 1.0 : 0.0;
            default:         return v > 0.5 ? 1.0 : 0.0;
        }
    }

    void prepare (double r, int)
    {
        rate = r > 0 ? r : 48000.0;
        window = rate > 70000.0 ? 4096 : 2048;
        ring.assign ((size_t) window, 0.0f);
        fftBuf.assign ((size_t) window, {});
        mag.assign ((size_t) window / 2 + 1, 0.0);
        analyseEvery = std::max (1, (int) (rate * 0.25));
        sinceAnalysis = analyseEvery;
        dirty = true;
        reset();
    }

    void reset()
    {
        gain = closedGain;
        open = false;
        holdLeft = 0;
        env = 0.0;
        for (auto& s : bp) s.reset();
        fill = 0;
        sinceAnalysis = analyseEvery;
    }

    void setParam (int id, double n) { params[(size_t) id] = n; dirty = true; }

    void process (float* const* io, int channels, const float* const*, int, int n)
    {
        if (dirty) update();
        channels = std::min (channels, 2);
        meters.in = lr::blockPeakDb (io, channels, n);
        meters.pushScope (io, channels, n);   // the RTA shows the input, before the gate
        for (int i = 0; i < n; ++i)
        {
            const double mono = channels > 1 ? 0.5 * (io[0][i] + io[1][i]) : io[0][i];
            ring[(size_t) (fill % (uint64_t) window)] = (float) mono;
            ++fill;
            if (params[listen] > 0.5 && ++sinceAnalysis >= analyseEvery)
            {
                sinceAnalysis = 0;
                analyse();
                if (dirty) update();
            }
            double peak = 0.0;
            for (int ch = 0; ch < channels; ++ch)
            {
                double key = io[ch][i];
                if (useSc) { for (auto& s : bp) key = s.tick (key, ch); key *= bpMakeup; }   // 24 dB/oct internal sidechain
                peak = std::max (peak, std::abs (key));
            }
            env = peak > env ? peak : peak + envCoeff * (env - peak);
            const double levelDb = lr::gainToDb (env);
            if (levelDb > thrDb)
            {
                open = true;
                holdLeft = holdSamples;
            }
            else if (open && levelDb < thrDb - hystDb)
            {
                if (holdLeft > 0) --holdLeft;
                else open = false;
            }
            const double target = open ? 1.0 : closedGain;
            gain = target + (target > gain ? attackCoeff : releaseCoeff) * (gain - target);
            for (int ch = 0; ch < channels; ++ch)
                io[ch][i] = (float) (io[ch][i] * gain);
        }
        meters.gr = (float) -lr::gainToDb (std::max (gain, 1e-6));
        meters.out = lr::blockPeakDb (io, channels, n);
    }

    lr::Meters meters;
    std::function<void (float)> onAutoFreq;   // host moves the Centre parameter for the UI

private:
    void update()
    {
        thrDb = value (threshold, params[threshold]);
        const double r = value (range, params[range]);
        closedGain = r >= 79.95 ? 0.0 : lr::dbToGain (-r);
        attackCoeff = lr::timeCoeff (value (attack, params[attack]), rate);
        releaseCoeff = lr::timeCoeff (value (release, params[release]), rate);
        holdSamples = (int) (value (hold, params[hold]) * 0.001 * rate);
        hystDb = value (hysteresis, params[hysteresis]);
        useSc = params[disableSc] <= 0.5;
        for (auto& s : bp) s.c = designBandPass (rate, value (freq, params[freq]), q);
        envCoeff = lr::timeCoeff (1.0, rate);
        dirty = false;
    }

    static lr::Coeffs designBandPass (double r, double f, double qq)
    {
        const double w = 2.0 * lr::pi * std::min (f, r * 0.45) / r;
        const double alpha = std::sin (w) / (2.0 * qq), cw = std::cos (w), a0 = 1.0 + alpha;
        lr::Coeffs c;
        c.b0 = alpha / a0; c.b1 = 0.0; c.b2 = -alpha / a0;
        c.a1 = -2.0 * cw / a0; c.a2 = (1.0 - alpha) / a0;
        return c;
    }

    void analyse()
    {
        if ((int) fill < window || onAutoFreq == nullptr) return;
        const int N = window, half = N / 2;
        const uint64_t start = fill % (uint64_t) N;
        for (int j = 0; j < N; ++j)
        {
            const double w = 0.5 - 0.5 * std::cos (2.0 * lr::pi * j / N);
            fftBuf[(size_t) j] = { (float) (ring[(size_t) ((start + (uint64_t) j) % (uint64_t) N)] * w), 0.0f };
        }
        fft (fftBuf);
        int best = -1;
        double strongest = 0.0;
        const int first = std::max (1, (int) (20.0 * N / rate));
        const int last = std::min (half - 1, (int) (18000.0 * N / rate));
        for (int k = first; k <= last; ++k)
        {
            const double p = (double) std::norm (fftBuf[(size_t) k]);
            if (p > strongest) { strongest = p; best = k; }
        }
        if (best < 1 || strongest < 1e-12) return;
        const double hz = std::clamp ((double) best * rate / N, 20.0, 20000.0);
        const float n = (float) lr::logTo (hz, 20.0, 20000.0);
        params[freq] = n;
        dirty = true;
        onAutoFreq (n);
    }

    static void fft (std::vector<std::complex<float>>& x)
    {
        const size_t n = x.size();
        for (size_t i = 1, j = 0; i < n; ++i)
        {
            size_t bit = n >> 1;
            for (; j & bit; bit >>= 1) j ^= bit;
            j ^= bit;
            if (i < j) std::swap (x[i], x[j]);
        }
        for (size_t len = 2; len <= n; len <<= 1)
        {
            const std::complex<float> step (std::cos ((float) (-2.0 * lr::pi / (double) len)),
                                             std::sin ((float) (-2.0 * lr::pi / (double) len)));
            for (size_t i = 0; i < n; i += len)
            {
                std::complex<float> w (1.0f, 0.0f);
                for (size_t k = 0; k < len / 2; ++k, w *= step)
                {
                    const auto u = x[i + k], v = x[i + k + len / 2] * w;
                    x[i + k] = u + v;
                    x[i + k + len / 2] = u - v;
                }
            }
        }
    }

    std::array<double, numParams> params = [] { std::array<double, numParams> p {}; for (int i = 0; i < numParams; ++i) p[(size_t) i] = info (i).defaultValue; return p; }();
    lr::Biquad bp[bpStages];
    std::vector<float> ring;
    std::vector<std::complex<float>> fftBuf;
    std::vector<double> mag;
    uint64_t fill = 0;
    int window = 2048, analyseEvery = 12000, sinceAnalysis = 12000;
    double rate = 48000.0, gain = 0.0, closedGain = 0.0, env = 0.0, thrDb = -40.0, hystDb = 3.0;
    double attackCoeff = 0.0, releaseCoeff = 0.0, envCoeff = 0.0;
    int holdSamples = 0, holdLeft = 0;
    bool open = false, useSc = true, dirty = true;
};
