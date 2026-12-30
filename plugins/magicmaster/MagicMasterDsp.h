#pragma once
// LiveRig Magic Master: a 60-band graphic EQ for matching stereo systems.
// Press Listen: it measures the loudest band in the input spectrum and cuts that band by 0.5 dB,
// repeating about four times a second. Press Lock to freeze the correction.
#include "../common/LrDsp.h"
#include <array>
#include <atomic>
#include <complex>
#include <functional>
#include <string>
#include <vector>

struct MagicMaster
{
    static constexpr int numBands = 60;
    static constexpr int listenParam = numBands;
    static constexpr int lockParam = numBands + 1;
    // measurement compensation: a 14-band PEQ drawn by the user, correcting the reference mic's response
    static constexpr int curveBands = 14;
    static constexpr int curveParam = numBands + 2;        // first gain (then alternating gain, q)
    static constexpr int curveOnParam = curveParam + curveBands * 2;
    static constexpr int fletcherParam = curveOnParam + 1;
    static constexpr int numParams = fletcherParam + 1;
    static constexpr bool hasSidechain = false;
    static constexpr char stateTag[5] = "MAGM";
    static constexpr double maxGain = 24.0;
    static constexpr double fixedQ = 5.0;
    static constexpr double maxCurveGain = 18.0;

    static int curveGainParam (int b) { return curveParam + b * 2; }
    static int curveQParam (int b) { return curveParam + b * 2 + 1; }

    static double curveFreq (int b)
    {
        return 20.0 * std::pow (1000.0, (double) b / (double) (curveBands - 1));
    }

    static double freq (int b)
    {
        return 20.0 * std::pow (1000.0, (double) b / (double) (numBands - 1));
    }

    static lr::ParamInfo info (int id)
    {
        static std::string names[numParams];
        if (names[0].empty())
        {
            for (int b = 0; b < numBands; ++b)
                names[(size_t) b] = freq (b) >= 1000.0 ? lr::fmt ("%.3gk", freq (b) / 1000.0) + "Hz"
                                                       : lr::fmt ("%.0f", freq (b)) + " Hz";
            names[(size_t) listenParam] = "Listen";
            names[(size_t) lockParam] = "Lock";
            for (int b = 0; b < curveBands; ++b)
            {
                names[(size_t) curveGainParam (b)] = "Curve " + std::to_string (b + 1) + " Gain";
                names[(size_t) curveQParam (b)] = "Curve " + std::to_string (b + 1) + " Q";
            }
            names[(size_t) curveOnParam] = "Compensation";
            names[(size_t) fletcherParam] = "Fletcher-Munson";
        }
        if (id == listenParam || id == lockParam) return { names[(size_t) id].c_str(), "", 0.0, 1 };
        if (id == curveOnParam) return { names[(size_t) id].c_str(), "", 1.0, 1 };
        if (id == fletcherParam) return { names[(size_t) id].c_str(), "", 0.0, 1 };
        if (id >= curveParam)
        {
            const bool gain = ((id - curveParam) % 2) == 0;
            return { names[(size_t) id].c_str(), gain ? "dB" : "", gain ? lr::linTo (0.0, -maxCurveGain, maxCurveGain)
                                                                     : lr::logTo (1.0, 0.3, 10.0) };
        }
        return { names[(size_t) id].c_str(), "dB", lr::linTo (0.0, -maxGain, 12.0) };
    }

    static std::string toText (int id, double n)
    {
        if (id == listenParam) return n > 0.5 ? "Listening" : "Off";
        if (id == lockParam) return n > 0.5 ? "Locked" : "Free";
        if (id == curveOnParam) return n > 0.5 ? "On" : "Off";
        if (id == fletcherParam) return n > 0.5 ? "On" : "Off";
        if (id >= curveParam && ((id - curveParam) % 2) == 0) return lr::fmt ("%+.1f dB", lr::linFrom (n, -maxCurveGain, maxCurveGain));
        if (id >= curveParam) return lr::fmt ("%.2f", lr::logFrom (n, 0.3, 10.0));
        return lr::fmt ("%+.1f dB", lr::linFrom (n, -maxGain, 12.0));
    }

    static double fromText (int id, double v)
    {
        if (id == listenParam || id == lockParam || id == curveOnParam) return v > 0.5 ? 1.0 : 0.0;
        if (id == fletcherParam) return v > 0.5 ? 1.0 : 0.0;
        if (id >= curveParam && ((id - curveParam) % 2) == 0) return lr::linTo (v, -maxCurveGain, maxCurveGain);
        if (id >= curveParam) return lr::logTo (v, 0.3, 10.0);
        return lr::linTo (v, -maxGain, 12.0);
    }

    void prepare (double r, int blockSize)
    {
        rate = r > 0 ? r : 48000.0;
        block = blockSize > 0 ? blockSize : 512;
        window = rate > 70000.0 ? 4096 : 2048;
        ring.assign ((size_t) window, 0.0f);
        fftBuf.assign ((size_t) window, {});
        mag.assign ((size_t) window / 2 + 1, 0.0);
        adjustEvery = std::max (1, (int) (rate * 0.25));
        sinceAdjust = adjustEvery;   // analyze on the first block
        fill = 0;
        dirty = true;
        reset();
    }

    void reset()
    {
        for (auto& b : bands) b.reset();
        fletcherLow.reset();
        fletcherHigh.reset();
        std::fill (ring.begin(), ring.end(), 0.0f);
        fill = 0;
        sinceAdjust = adjustEvery;
        publish (0.0f);
    }

    void setParam (int id, double n) { params[(size_t) id] = n; dirty = true; }

    void process (float* const* io, int channels, const float* const*, int, int n)
    {
        if (dirty) update();
        channels = std::min (channels, 2);
        meters.in = lr::blockPeakDb (io, channels, n);
        const bool listening = params[(size_t) listenParam] > 0.5 && params[(size_t) lockParam] <= 0.5;
        for (int i = 0; i < n; ++i)
        {
            const float mono = channels > 1 ? 0.5f * (io[0][i] + io[1][i]) : io[0][i];
            ring[(size_t) (fill % (uint64_t) window)] = mono;
            ++fill;
            if (listening && ++sinceAdjust >= adjustEvery)
            {
                sinceAdjust = 0;
                analyseAndCut();
                if (dirty) update();
            }
        }
        for (int ch = 0; ch < channels && ch < 2; ++ch)
        {
            for (int b = 0; b < numBands; ++b)
                if (on[b]) bands[b].run (io[ch], n, ch);
            if (fletcher)
            {
                fletcherLow.run (io[ch], n, ch);
                fletcherHigh.run (io[ch], n, ch);
            }
            if (out != 1.0f)
                for (int i = 0; i < n; ++i) io[ch][i] *= out;
        }
        meters.out = lr::blockPeakDb (io, channels, n);
        meters.pushScope (io, channels, n);
    }

    lr::Meters meters;
    std::function<void (int, float)> onAutoGain;   // host updates the parameter for the UI

private:
    void update()
    {
        for (int b = 0; b < numBands; ++b)
        {
            const double db = lr::linFrom (params[(size_t) b], -maxGain, 12.0);
            const bool now = std::abs (db) > 0.005 && freq (b) < rate * 0.45;
            if (now && ! on[b]) bands[b].reset();
            on[b] = now;
            bands[b].c = lr::design (lr::Shape::peak, rate, freq (b), db, fixedQ);
        }
        out = 1.0f;
        fletcher = params[(size_t) fletcherParam] > 0.5;
        if (fletcher)
        {
            // equal-loudness (Fletcher-Munson) contour: lift the lows and highs heard quieter at low levels
            fletcherLow.c = lr::design (lr::Shape::lowShelf, rate, 120.0, 4.0, 0.707);
            fletcherHigh.c = lr::design (lr::Shape::highShelf, rate, 8000.0, 3.0, 0.707);
        }
        dirty = false;
    }

    // the reference mic's compensation curve at a frequency: the sum of the 14 drawn PEQ bands
    double curveGainDb (double f) const
    {
        double db = 0.0;
        for (int b = 0; b < curveBands; ++b)
        {
            const double gain = lr::linFrom (params[(size_t) curveGainParam (b)], -maxCurveGain, maxCurveGain);
            if (std::abs (gain) < 0.001) continue;
            const double q = lr::logFrom (params[(size_t) curveQParam (b)], 0.3, 10.0);
            db += lr::magnitudeDb (lr::design (lr::Shape::peak, rate, curveFreq (b), gain, q), f, rate);
        }
        return db;
    }

    void analyseAndCut()
    {
        if ((int) fill < window) return;
        const int N = window, half = N / 2;
        const uint64_t start = fill % (uint64_t) N;
        for (int j = 0; j < N; ++j)
        {
            const double w = 0.5 - 0.5 * std::cos (2.0 * lr::pi * j / N);
            fftBuf[(size_t) j] = { (float) (ring[(size_t) ((start + (uint64_t) j) % (uint64_t) N)] * w), 0.0f };
        }
        fft (fftBuf);
        for (int k = 0; k <= half; ++k) mag[(size_t) k] = (double) std::norm (fftBuf[(size_t) k]);

        const bool compOn = params[(size_t) curveOnParam] > 0.5;
        int loudest = -1;
        double strongest = -1e9, rawMax = 0.0;
        for (int b = 0; b < numBands; ++b)
        {
            const double f = freq (b);
            if (f >= rate * 0.45) break;
            const double bin = f * (double) N / rate;
            const double halfBins = std::max (1.0, (f / fixedQ) * (double) N / rate * 0.5);
            const int a = std::max (0, (int) std::floor (bin - halfBins));
            const int z = std::min (half, (int) std::ceil (bin + halfBins));
            double m = 0.0;
            for (int k = a; k <= z; ++k) m = std::max (m, mag[(size_t) k]);
            rawMax = std::max (rawMax, m);
            // remove the reference mic's own response before choosing where the system rings
            double level = 10.0 * std::log10 (std::max (m, 1e-30));
            if (compOn) level -= curveGainDb (f);
            if (level > strongest) { strongest = level; loudest = b; }
        }
        if (loudest < 0 || rawMax < 1e-12) return;
        const double oldDb = lr::linFrom (params[(size_t) loudest], -maxGain, 12.0);
        const double newDb = std::max (-maxGain, oldDb - 0.5);
        if (newDb >= oldDb - 1e-6) return;
        const auto value = (float) lr::linTo (newDb, -maxGain, 12.0);
        params[(size_t) loudest] = value;
        dirty = true;
        publish (0.5f);
        if (onAutoGain) onAutoGain (loudest, value);
    }

    void publish (float reduction)
    {
        meters.gr.store (-reduction, std::memory_order_relaxed);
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
    lr::Biquad bands[numBands];
    lr::Biquad fletcherLow, fletcherHigh;
    bool on[numBands] {};
    bool fletcher = false;
    std::vector<float> ring;
    std::vector<std::complex<float>> fftBuf;
    std::vector<double> mag;
    uint64_t fill = 0;
    int window = 2048, adjustEvery = 12000, sinceAdjust = 12000, block = 512;
    double rate = 48000.0;
    float out = 1.0f;
    bool dirty = true;
};
