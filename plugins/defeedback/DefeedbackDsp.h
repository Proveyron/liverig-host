#pragma once
// LiveRig DeFeedback: adaptive feedback (howling) suppression, live-sound AFS class. A C++ port of audiojs/defeedback
// (MIT, Copyright (c) Dmitry Iv; https://github.com/audiojs/defeedback):
// - the audio path is only a bank of narrow IIR notches (zero latency, no lookahead);
// - every hop the post-notch signal is analysed on the side: spectral peaks scored by the classical howl criteria
//   (van Waterschoot & Moonen 2011) -- PNPR (feedback is far narrower than music) and PHPR (a howl is a bare sine,
//   musical tones carry harmonics) -- plus a gate that drops peaks sitting on a harmonic of a strong lower peak;
// - a tracker confirms a howl when a candidate persists at a stable frequency and isn't decaying;
// - a confirmed howl deploys a notch, or deepens its notch if it's still there (the residual howl cuts harder).
//   Coefficients morph over 256 samples, so nothing clicks.
// Stereo is linked: one analysis of (L+R)/2, the same notches on both channels.
#include "../common/LrDsp.h"
#include <complex>
#include <vector>

struct Defeedback
{
    enum { sensitivity, depth, maxDepth, width, notches, mode, numIds };
    static constexpr int numParams = numIds;
    static constexpr bool hasSidechain = false;
    static constexpr char stateTag[5] = "DFBK";
    static constexpr int maxSlots = 24;

    static lr::ParamInfo info (int id)
    {
        switch (id)
        {
            case sensitivity: return { "Sensitivity", "%", 0.5 };
            case depth:       return { "Depth", "dB", lr::linTo (-9.0, -3.0, -15.0) };
            case maxDepth:    return { "Max Depth", "dB", lr::linTo (-24.0, -6.0, -40.0) };
            case width:       return { "Q", "", lr::logTo (30.0, 10.0, 100.0) };
            case notches:     return { "Notches", "", 11.0 / 23.0, 23 };
            default:          return { "Mode", "", 0.0, 2 };
        }
    }

    static double value (int id, double n)
    {
        switch (id)
        {
            case sensitivity: return n * 100.0;
            case depth:       return lr::linFrom (n, -3.0, -15.0);
            case maxDepth:    return lr::linFrom (n, -6.0, -40.0);
            case width:       return lr::logFrom (n, 10.0, 100.0);
            case notches:     return 1.0 + std::round (n * 23.0);
            default:          return std::round (n * 2.0);
        }
    }

    static std::string toText (int id, double n)
    {
        const double v = value (id, n);
        switch (id)
        {
            case sensitivity: return lr::fmt ("%.0f %%", v);
            case depth: case maxDepth: return lr::fmt ("%.1f dB", v);
            case width:       return lr::fmt ("%.0f", v);
            case notches:     return lr::fmt ("%.0f", v);
            default:          return v < 0.5 ? "Auto" : v < 1.5 ? "Travar" : "Limpar";
        }
    }

    static double fromText (int id, double v)
    {
        switch (id)
        {
            case sensitivity: return lr::clamp01 (v / 100.0);
            case depth:       return lr::linTo (v, -3.0, -15.0);
            case maxDepth:    return lr::linTo (v, -6.0, -40.0);
            case width:       return lr::logTo (v, 10.0, 100.0);
            case notches:     return lr::clamp01 ((std::round (v) - 1.0) / 23.0);
            default:          return lr::clamp01 (std::round (v) / 2.0);
        }
    }

    void prepare (double r, int)
    {
        rate = r > 0 ? r : 48000.0;
        // the original's 2048 / 1024 at 44.1 or 48 kHz; twice that at 88.2 kHz and up, for the same resolution in Hz
        window = rate > 60000.0 ? 4096 : 2048;
        hop = window / 2;
        ring.assign ((size_t) window, 0.0f);
        fftBuf.assign ((size_t) window, {});
        mag.assign ((size_t) window / 2 + 1, 0.0);
        // the analysis' lists, sized once: the audio thread only clears and refills them
        cands.clear(); cands.reserve ((size_t) window / 2 + 8);
        fundamentals.clear(); fundamentals.reserve (16);
        howls.clear(); howls.reserve (72);
        tracks.reserve (72);
        dirty = true;
        reset();
    }

    void reset()
    {
        for (auto& s : slots) s = Slot();
        tracks.clear();
        fill = 0;
        due = std::max (window, hop);
        publish();
    }

    void setParam (int id, double n) { params[(size_t) id] = n; dirty = true; }

    void process (float* const* io, int channels, const float* const*, int, int n)
    {
        if (dirty) update();
        channels = std::min (channels, 2);
        meters.in = lr::blockPeakDb (io, channels, n);
        if (modeNow == 2)   // Limpar: every notch gone, the signal passes untouched
        {
            meters.out = meters.in.load();
            meters.pushScope (io, channels, n);
            return;
        }
        for (int i = 0; i < n;)
        {
            const int len = std::min (n - i, (int) (due - fill));
            processBank (io, i, len, channels);   // the zero-latency direct path
            for (int j = 0; j < len; ++j)
                ring[(size_t) (fill++ % (uint64_t) window)] = channels > 1 ? 0.5f * (io[0][i + j] + io[1][i + j]) : io[0][i + j];
            i += len;
            if (fill < due) continue;
            due += (uint64_t) hop;   // the side chain: the post-notch signal, every hop
            if (modeNow == 0)
                for (const auto& howl : track (analyze()))
                    deploy (howl);
            publish();
        }
        meters.pushScope (io, channels, n);
        meters.out = lr::blockPeakDb (io, channels, n);
    }

    lr::Meters meters;   // for LiveRig's panel: the spectrum, the deepest notch as "gr", and the notches themselves

    int activeNotches() const { int k = 0; for (auto& s : slots) k += s.active ? 1 : 0; return k; }
    double deepestNotchDb() const { double d = 0.0; for (auto& s : slots) if (s.active) d = std::min (d, s.gain); return d; }

private:
    struct Candidate { double freq, level, pnpr, phpr, kc; };
    struct Track { double freq, level, trend = 0.0; int count = 1, missed = 0; bool seen = true; };
    struct Slot
    {
        bool active = false;
        double freq = 0.0, gain = 0.0, t = 1.0;
        lr::Coeffs cur, from, to;   // cur starts as a pass-through
        double x1[2] {}, x2[2] {}, y1[2] {}, y2[2] {};
    };

    void update()
    {
        // 50 % is the original's thresholds (PNPR 18 dB, PHPR 15 dB); more sensitive asks less of a peak
        const double s = params[sensitivity];
        pnprMin = 26.0 - 16.0 * s;
        phprMin = 21.0 - 12.0 * s;
        stepDb = value (depth, params[depth]);
        floorDb = value (maxDepth, params[maxDepth]);
        const double q = value (width, params[width]);
        const int count = (int) value (notches, params[notches]);
        const int newMode = (int) value (mode, params[mode]);
        dirty = false;

        if (newMode == 2 && modeNow != 2)
            reset();
        modeNow = newMode;
        // fewer notches allowed: the shallowest go
        while (activeNotches() > count)
        {
            Slot* shallow = nullptr;
            for (auto& sl : slots) if (sl.active && (shallow == nullptr || sl.gain > shallow->gain)) shallow = &sl;
            *shallow = Slot();
        }
        slotCount = count;
        // a new Q or a shallower floor: the notches there now morph to it
        const bool qChanged = std::abs (q - Q) > 1e-6;
        Q = q;
        for (auto& sl : slots)
            if (sl.active && (qChanged || sl.gain < floorDb))
            {
                sl.gain = std::max (sl.gain, floorDb);
                morph (sl, lr::design (lr::Shape::peak, rate, sl.freq, sl.gain, Q));
            }
        publish();
    }

    //--------------------------------------------------------------------------
    // notch bank
    void morph (Slot& s, const lr::Coeffs& c) { s.from = s.cur; s.to = c; s.t = 0.0; }

    void deploy (double freq)
    {
        Slot* slot = nullptr;
        for (int k = 0; k < slotCount; ++k)
            if (slots[(size_t) k].active && std::abs (slots[(size_t) k].freq - freq) / freq < 0.03) { slot = &slots[(size_t) k]; break; }
        if (slot != nullptr)
        {
            if (slot->gain <= floorDb + 1.0) return;
            slot->gain = std::max (floorDb, slot->gain + stepDb);
        }
        else
        {
            for (int k = 0; k < slotCount && slot == nullptr; ++k)
                if (! slots[(size_t) k].active) slot = &slots[(size_t) k];
            if (slot == nullptr)   // all in use: the shallowest is taken
            {
                for (int k = 0; k < slotCount; ++k)
                    if (slot == nullptr || slots[(size_t) k].gain > slot->gain) slot = &slots[(size_t) k];
                *slot = Slot();
            }
            slot->active = true;
            slot->freq = freq;
            slot->gain = std::max (floorDb, stepDb);
        }
        morph (*slot, lr::design (lr::Shape::peak, rate, slot->freq, slot->gain, Q));
    }

    // every notch over a stretch of both channels: the coefficients morph once per sample, the channels share them
    void processBank (float* const* io, int offset, int n, int channels)
    {
        for (auto& s : slots)
        {
            if (! s.active) continue;
            for (int i = offset; i < offset + n; ++i)
            {
                if (s.t < 1.0)
                {
                    s.t = std::min (1.0, s.t + 1.0 / 256.0);
                    const double t = s.t;
                    s.cur.b0 = s.from.b0 + (s.to.b0 - s.from.b0) * t;
                    s.cur.b1 = s.from.b1 + (s.to.b1 - s.from.b1) * t;
                    s.cur.b2 = s.from.b2 + (s.to.b2 - s.from.b2) * t;
                    s.cur.a1 = s.from.a1 + (s.to.a1 - s.from.a1) * t;
                    s.cur.a2 = s.from.a2 + (s.to.a2 - s.from.a2) * t;
                }
                const auto& c = s.cur;
                for (int ch = 0; ch < channels; ++ch)
                {
                    const double in = io[ch][i];
                    const double y = c.b0 * in + c.b1 * s.x1[ch] + c.b2 * s.x2[ch] - c.a1 * s.y1[ch] - c.a2 * s.y2[ch];
                    s.x2[ch] = s.x1[ch]; s.x1[ch] = in; s.y2[ch] = s.y1[ch]; s.y1[ch] = y;
                    io[ch][i] = (float) y;
                }
            }
        }
    }

    //--------------------------------------------------------------------------
    // analyzer: one window -> up to six candidates, loudest first
    const std::vector<Candidate>& analyze()
    {
        const int N = window, half = N / 2;
        const uint64_t start = fill % (uint64_t) N;
        for (int j = 0; j < N; ++j)
        {
            const double w = 0.5 - 0.5 * std::cos (2.0 * lr::pi * j / N);
            fftBuf[(size_t) j] = { (float) (ring[(size_t) ((start + (uint64_t) j) % (uint64_t) N)] * w), 0.0f };
        }
        fft (fftBuf);
        for (int k = 0; k <= half; ++k) mag[(size_t) k] = (double) std::norm (fftBuf[(size_t) k]);

        auto db = [] (double p) { return 10.0 * std::log10 (p + 1e-20); };
        auto at = [&] (double kc)
        {
            const int b = (int) std::round (kc);
            double m = 0.0;
            for (int j = std::max (0, b - 1); j <= std::min (half, b + 1); ++j) m = std::max (m, mag[(size_t) j]);
            return m;
        };
        auto& out = cands;
        out.clear();
        const int kMin = std::max (6, (int) std::round (100.0 * N / rate));   // under 100 Hz is rumble
        for (int k = kMin; k < half - 6; ++k)
        {
            if (mag[(size_t) k] <= mag[(size_t) k - 1] || mag[(size_t) k] < mag[(size_t) k + 1]) continue;
            const double level = db (mag[(size_t) k] * 4.0 / ((double) N * N));
            if (level < -70.0) continue;
            // the peak's frequency between bins (a parabola through the log magnitudes)
            const double la = std::log (mag[(size_t) k - 1] + 1e-20), lb = std::log (mag[(size_t) k] + 1e-20), lc = std::log (mag[(size_t) k + 1] + 1e-20);
            const double den = la - 2.0 * lb + lc;
            double off = 0.5 * (la - lc) / (den != 0.0 ? den : 1e-12);
            if (! (off > -1.0 && off < 1.0)) off = 0.0;
            const double kc = k + off;
            const double nb = (mag[(size_t) k - 4] + mag[(size_t) k - 5] + mag[(size_t) k - 6] + mag[(size_t) k + 4] + mag[(size_t) k + 5] + mag[(size_t) k + 6]) / 6.0;
            const double pnpr = db (mag[(size_t) k]) - db (nb);
            const double phpr = db (mag[(size_t) k]) - db (std::max (2.0 * kc <= half ? at (2.0 * kc) : 0.0, 3.0 * kc <= half ? at (3.0 * kc) : 0.0));
            out.push_back ({ kc * rate / N, level, pnpr, phpr, kc });
        }
        // a peak within 1 % of a whole multiple of a strong lower peak is an overtone, not feedback
        fundamentals.clear();
        for (auto& c : out) if (c.level > -45.0) fundamentals.push_back (c);
        std::sort (fundamentals.begin(), fundamentals.end(), [] (auto& a, auto& b) { return a.kc < b.kc; });
        if (fundamentals.size() > 8) fundamentals.resize (8);
        out.erase (std::remove_if (out.begin(), out.end(), [&] (const Candidate& c)
        {
            for (auto& f : fundamentals)
            {
                if (f.kc >= c.kc * 0.75) break;
                const double m = std::round (c.kc / f.kc);
                if (m >= 2.0 && std::abs (c.kc - m * f.kc) / (m * f.kc) < 0.01) return true;
            }
            return false;
        }), out.end());
        std::sort (out.begin(), out.end(), [] (auto& a, auto& b) { return a.level > b.level; });
        if (out.size() > 6) out.resize (6);
        return out;
    }

    // tracker: persistence, stability and growth -- the music discriminator
    const std::vector<double>& track (const std::vector<Candidate>& candidates)
    {
        for (auto& t : tracks) t.seen = false;
        for (auto& c : candidates)
        {
            if (c.pnpr < pnprMin || c.phpr < phprMin) continue;   // musical or broad
            Track* tr = nullptr;
            for (auto& t : tracks) if (std::abs (t.freq - c.freq) / t.freq < 0.02) { tr = &t; break; }
            if (tr != nullptr)
            {
                tr->trend = c.level - tr->level;
                tr->freq = 0.5 * tr->freq + 0.5 * c.freq;
                tr->level = c.level;
                ++tr->count;
                tr->seen = true;
                tr->missed = 0;
            }
            else if (tracks.size() < 64)
                tracks.push_back ({ c.freq, c.level });
        }
        tracks.erase (std::remove_if (tracks.begin(), tracks.end(), [] (Track& t) { return ! t.seen && ++t.missed > 2; }), tracks.end());
        howls.clear();
        for (auto& t : tracks) if (t.count >= 3 && t.trend >= -3.0) howls.push_back (t.freq);
        return howls;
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
            const std::complex<float> step (std::cos ((float) (-2.0 * lr::pi / (double) len)), std::sin ((float) (-2.0 * lr::pi / (double) len)));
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

    // what the panel shows: the notches (frequency and depth), the deepest as gain reduction
    void publish()
    {
        int k = 0;
        for (auto& s : slots)
            if (s.active && k < lr::Meters::maxNotches)
            {
                meters.notchHz[(size_t) k].store ((float) s.freq, std::memory_order_relaxed);
                meters.notchDb[(size_t) k].store ((float) s.gain, std::memory_order_relaxed);
                ++k;
            }
        meters.notchCount.store (k, std::memory_order_release);
        meters.gr = (float) -deepestNotchDb();
    }

    std::array<double, numParams> params = [] { std::array<double, numParams> p {}; for (int i = 0; i < numParams; ++i) p[(size_t) i] = info (i).defaultValue; return p; }();
    std::array<Slot, maxSlots> slots {};
    std::vector<Track> tracks;
    std::vector<Candidate> cands, fundamentals;   // reused every hop
    std::vector<double> howls;
    std::vector<float> ring;
    std::vector<std::complex<float>> fftBuf;
    std::vector<double> mag;
    double rate = 48000.0, Q = 30.0, stepDb = -9.0, floorDb = -24.0, pnprMin = 18.0, phprMin = 15.0;
    int window = 2048, hop = 1024, slotCount = 12, modeNow = 0;
    uint64_t fill = 0, due = 2048;
    bool dirty = true;
};
