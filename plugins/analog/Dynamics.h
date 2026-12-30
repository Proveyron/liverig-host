#pragma once
// LiveRig's analog-style dynamics: compressors and limiters modeled on the behaviour of classic studio
// units (their control sets, ranges, time constants and colour), plus a split-band de-esser.
#include "AnalogKit.h"

namespace lr
{
// stereo-linked peak of a sample across the channels
inline double linkedPeak (const float* const* io, int channels, int i)
{
    double p = std::abs (io[0][i]);
    if (channels > 1) p = std::max (p, (double) std::abs (io[1][i]));
    return p;
}
}

//==============================================================================
// LR Opto Leveler: a tube opto leveler. Peak Reduction drives an optical cell (about 10 ms attack, a
// fast release to half and then a slow one of 0.5-5 s that grows with how long it has been working),
// Gain sets the tube make-up stage, Compress/Limit sets the curve, Emphasis brightens the key.
struct OptoLeveler : lr::Unit<OptoLeveler>
{
    enum { gain, peak, mode, emphasis, meter, numIds };
    static constexpr int numParams = numIds;
    static constexpr bool hasSidechain = false;
    static constexpr char stateTag[5] = "LROP";
    static const std::vector<lr::Param>& table()
    {
        static const std::vector<lr::Param> t = {
            { "Gain", "", 0.0, 100.0, 50.0 },
            { "Peak Reduction", "", 0.0, 100.0, 30.0 },
            { "Mode", "", 0, 0, 0, lr::Param::choice, { "Compress", "Limit" } },
            { "Emphasis", "", 0.0, 100.0, 0.0 },
            { "Meter", "", 0, 0, 0, lr::Param::choice, { "Gain Reduction", "+10", "+4" } },
        };
        return t;
    }

    void prepare (double r, int) { rate = r > 0 ? r : 48000.0; s.dirty = true; reset(); }
    void reset() { fast = slow = memory = 0.0; dc.reset(); for (auto& b : emph) b.reset(); }
    void setParam (int id, double n) { s.n[(size_t) id] = n; s.dirty = true; }

    void process (float* const* io, int channels, const float* const*, int, int n)
    {
        if (s.dirty) update();
        meters.in = lr::blockPeakDb (io, channels, n);
        for (int i = 0; i < n; ++i)
        {
            double key = 0.0;
            for (int ch = 0; ch < channels && ch < 2; ++ch)
                key = std::max (key, std::abs (emphOn ? emph[0].tick (io[ch][i], ch) : (double) io[ch][i]));
            const double target = lr::reduction (lr::gainToDb (key) + prDb, 0.0, ratio, knee);
            // the cell: both parts follow an attack together, then release at their own pace
            if (target > fast) fast = target + att * (fast - target); else fast = target + relFast * (fast - target);
            if (target > slow) slow = target + att * (slow - target);
            else slow = target + (lr::timeCoeff (500.0 + 4500.0 * memory, rate)) * (slow - target);
            memory = std::min (1.0, (fast + slow) * 0.05) + memCoeff * (memory - std::min (1.0, (fast + slow) * 0.05));
            const double gr = 0.5 * fast + 0.5 * slow;
            const double g = lr::dbToGain (makeup - gr);
            for (int ch = 0; ch < channels && ch < 2; ++ch)
                io[ch][i] = (float) dc.run (lr::triode (io[ch][i] * g, 0.7), ch);
            grNow = gr;
        }
        meters.gr = (float) grNow;
        meters.out = lr::blockPeakDb (io, channels, n);
    }

    lr::Meters meters;

private:
    void update()
    {
        makeup = s.v (gain) * 0.4 - 20.0;
        prDb = s.v (peak) * 0.6;
        const bool limit = s.choice (mode) == 1;
        ratio = limit ? 12.0 : 3.0;
        knee = limit ? 6.0 : 12.0;
        const double e = s.v (emphasis) * 0.1;
        emphOn = e > 0.05;
        emph[0].c = lr::design (lr::Shape::highShelf, rate, 3000.0, e, 0.7);
        att = lr::timeCoeff (10.0, rate);
        relFast = lr::timeCoeff (60.0, rate);
        memCoeff = lr::timeCoeff (5000.0, rate);
        dc.set (rate);
        s.dirty = false;
    }

    lr::Store<OptoLeveler, numIds> s;
    lr::Biquad emph[1];
    lr::DcBlock dc;
    double rate = 48000.0, fast = 0, slow = 0, memory = 0, makeup = 0, prDb = 0, ratio = 3, knee = 12;
    double att = 0, relFast = 0, memCoeff = 0, grNow = 0;
    bool emphOn = false;
};

//==============================================================================
// LR FET 76: a FET limiting amplifier. Input pushes the signal into a fixed threshold, Output sets the
// level after it. Attack 20-800 us and release 50-1100 ms on 1-7 dials (7 = fastest), ratio buttons
// 4/8/12/20 and "All" (every button in: harder, faster, dirtier). Class-A colour grows with gain reduction.
struct Fet76 : lr::Unit<Fet76>
{
    enum { input, output, attack, release, ratio, meter, numIds };
    static constexpr int numParams = numIds;
    static constexpr bool hasSidechain = false;
    static constexpr char stateTag[5] = "LR76";
    static const std::vector<lr::Param>& table()
    {
        static const std::vector<lr::Param> t = {
            { "Input", "dB", -12.0, 36.0, 0.0 },
            { "Output", "dB", -24.0, 12.0, 0.0 },
            { "Attack", "", 1.0, 7.0, 3.0 },
            { "Release", "", 1.0, 7.0, 5.0 },
            { "Ratio", "", 0, 0, 0, lr::Param::choice, { "4", "8", "12", "20", "All" } },
            { "Meter", "", 0, 0, 0, lr::Param::choice, { "GR", "+8", "+4", "Off" } },
        };
        return t;
    }

    void prepare (double r, int) { rate = r > 0 ? r : 48000.0; s.dirty = true; reset(); }
    void reset() { env.reset(); dc.reset(); }
    void setParam (int id, double n) { s.n[(size_t) id] = n; s.dirty = true; }

    void process (float* const* io, int channels, const float* const*, int, int n)
    {
        if (s.dirty) update();
        meters.in = lr::blockPeakDb (io, channels, n);
        for (int i = 0; i < n; ++i)
        {
            const double level = lr::gainToDb (lr::linkedPeak (io, channels, i) * inGain) + keyBoost;
            const double target = lr::reduction (level, -10.0, rat, knee);
            // program-dependent release: deeper reduction lets go more slowly
            env.r = target < env.v ? lr::timeCoeff (relMs * (1.0 + env.v * 0.04), rate) : env.r;
            const double gr = env.run (target);
            const double g = inGain * lr::dbToGain (-gr);
            const double drive = 0.25 + gr * colour;
            for (int ch = 0; ch < channels && ch < 2; ++ch)
                io[ch][i] = (float) (dc.run (lr::soft (lr::triode (io[ch][i] * g, drive, 0.08), 0.35), ch) * outGain);
        }
        meters.gr = (float) env.v;
        meters.out = lr::blockPeakDb (io, channels, n);
    }

    lr::Meters meters;

private:
    void update()
    {
        inGain = lr::dbToGain (s.v (input));
        outGain = lr::dbToGain (s.v (output));
        const double a = s.v (attack), r = s.v (release);
        const double attMs = 0.8 * std::pow (0.02 / 0.8, (a - 1.0) / 6.0);   // 800 us .. 20 us
        relMs = 1100.0 * std::pow (50.0 / 1100.0, (r - 1.0) / 6.0);        // 1100 ms .. 50 ms
        static const double ratios[] = { 4.0, 8.0, 12.0, 20.0, 20.0 }, knees[] = { 6.0, 4.0, 3.0, 2.0, 0.0 };
        const int rc = s.choice (ratio);
        rat = ratios[rc];
        knee = knees[rc];
        const bool all = rc == 4;
        keyBoost = all ? 3.0 : 0.0;
        colour = all ? 0.09 : 0.03;
        if (all) relMs *= 0.7;
        env.set (attMs, relMs, rate);
        dc.set (rate);
        s.dirty = false;
    }

    lr::Store<Fet76, numIds> s;
    lr::Ballistics env;
    lr::DcBlock dc;
    double rate = 48000.0, inGain = 1, outGain = 1, relMs = 100, rat = 4, knee = 6, keyBoost = 0, colour = 0.03;
};

//==============================================================================
// LR VariMu 670: a stereo variable-mu tube limiter. The ratio grows with level (a wide knee whose slope
// the DC Threshold sets), six time constants (5 and 6 with program-dependent release), Left/Right or
// Lateral/Vertical (mid/side) operation and a heavy tube-and-transformer signal path.
struct VariMu670 : lr::Unit<VariMu670>
{
    enum { inputGain, threshold, dcThreshold, timeConstant, mode, output, numIds };
    static constexpr int numParams = numIds;
    static constexpr bool hasSidechain = false;
    static constexpr char stateTag[5] = "LR67";
    static const std::vector<lr::Param>& table()
    {
        static const std::vector<lr::Param> t = {
            { "Input Gain", "dB", -20.0, 20.0, 0.0 },
            { "Threshold", "", 0.0, 10.0, 3.0 },
            { "DC Threshold", "", 0.0, 10.0, 5.0 },
            { "Time Constant", "", 0, 0, 1, lr::Param::choice, { "1", "2", "3", "4", "5", "6" } },
            { "Mode", "", 0, 0, 0, lr::Param::choice, { "Left/Right", "Lat/Vert" } },
            { "Output", "dB", -20.0, 10.0, 0.0 },
        };
        return t;
    }

    void prepare (double r, int) { rate = r > 0 ? r : 48000.0; s.dirty = true; reset(); }
    void reset() { for (auto& e : fastEnv) e.reset(); for (auto& e : slowEnv) e.reset(); dc.reset(); }
    void setParam (int id, double n) { s.n[(size_t) id] = n; s.dirty = true; }

    void process (float* const* io, int channels, const float* const*, int, int n)
    {
        if (s.dirty) update();
        meters.in = lr::blockPeakDb (io, channels, n);
        const bool ms = s.choice (mode) == 1 && channels > 1;
        double grMax = 0.0;
        for (int i = 0; i < n; ++i)
        {
            double x[2] = { io[0][i] * inGain, channels > 1 ? io[1][i] * inGain : 0.0 };
            if (ms) { const double m = 0.5 * (x[0] + x[1]), d = 0.5 * (x[0] - x[1]); x[0] = m; x[1] = d; }
            for (int ch = 0; ch < std::min (channels, 2); ++ch)
            {
                const double target = lr::reduction (lr::gainToDb (std::abs (x[ch])), thr, rat, knee);
                double gr = fastEnv[ch].run (target);
                if (programDependent) gr = std::max (gr, slowEnv[ch].run (target) * 0.8);
                x[ch] = lr::triode (x[ch] * lr::dbToGain (-gr), 0.9, 0.1);
                grMax = std::max (grMax, gr);
            }
            if (ms) { const double l = x[0] + x[1], r = x[0] - x[1]; x[0] = l; x[1] = r; }
            for (int ch = 0; ch < channels && ch < 2; ++ch)
                io[ch][i] = (float) (dc.run (lr::soft (x[ch], 0.4), ch) * outGain);
        }
        meters.gr = (float) grMax;
        meters.out = lr::blockPeakDb (io, channels, n);
    }

    lr::Meters meters;

private:
    void update()
    {
        inGain = lr::dbToGain (s.v (inputGain));
        outGain = lr::dbToGain (s.v (output));
        thr = -s.v (threshold) * 3.0;
        const double bias = s.v (dcThreshold);
        rat = 2.0 + bias * 1.6;
        knee = 24.0 - bias * 1.6;
        // attack (ms) and release (ms) of the six positions; 5 and 6 add a slow program-dependent release
        static const double att[] = { 0.2, 0.2, 0.4, 0.8, 0.2, 0.4 }, rel[] = { 300, 800, 2000, 5000, 2000, 300 }, slowRel[] = { 0, 0, 0, 0, 10000, 25000 };
        const int tc = s.choice (timeConstant);
        programDependent = tc >= 4;
        for (auto& e : fastEnv) e.set (att[tc], rel[tc], rate);
        for (auto& e : slowEnv) e.set (400.0, slowRel[tc] > 0 ? slowRel[tc] : 1000.0, rate);
        dc.set (rate);
        s.dirty = false;
    }

    lr::Store<VariMu670, numIds> s;
    lr::Ballistics fastEnv[2], slowEnv[2];
    lr::DcBlock dc;
    double rate = 48000.0, inGain = 1, outGain = 1, thr = -9, rat = 10, knee = 16;
    bool programDependent = false;
};

//==============================================================================
// LR VariMu Master: a mastering variable-mu tube compressor. Compress (about 1.5:1) or Limit (about 4:1)
// with a very soft knee, attack 25-70 ms, five recovery times, a 100 Hz high-pass on the key and linked or
// dual-mono operation.
struct VariMuMaster : lr::Unit<VariMuMaster>
{
    enum { input, threshold, attack, recovery, mode, hpKey, link, output, numIds };
    static constexpr int numParams = numIds;
    static constexpr bool hasSidechain = false;
    static constexpr char stateTag[5] = "LRVM";
    static const std::vector<lr::Param>& table()
    {
        static const std::vector<lr::Param> t = {
            { "Input", "dB", -20.0, 20.0, 0.0 },
            { "Threshold", "", 0.0, 10.0, 3.0 },
            { "Attack", "ms", 25.0, 70.0, 40.0, lr::Param::log },
            { "Recovery", "", 0, 0, 1, lr::Param::choice, { "0.2 s", "0.4 s", "0.6 s", "2 s", "8 s" } },
            { "Mode", "", 0, 0, 0, lr::Param::choice, { "Compress", "Limit" } },
            { "HP Sidechain", "", 0, 0, 0, lr::Param::choice, { "Off", "On" } },
            { "Link", "", 0, 0, 0, lr::Param::choice, { "Linked", "Dual" } },
            { "Output", "dB", -20.0, 10.0, 0.0 },
        };
        return t;
    }

    void prepare (double r, int) { rate = r > 0 ? r : 48000.0; s.dirty = true; reset(); }
    void reset() { for (auto& e : env) e.reset(); hp.reset(); dc.reset(); }
    void setParam (int id, double n) { s.n[(size_t) id] = n; s.dirty = true; }

    void process (float* const* io, int channels, const float* const*, int, int n)
    {
        if (s.dirty) update();
        meters.in = lr::blockPeakDb (io, channels, n);
        const bool linked = s.choice (link) == 0;
        double grMax = 0.0;
        for (int i = 0; i < n; ++i)
        {
            double key[2] = { 0.0, 0.0 };
            for (int ch = 0; ch < channels && ch < 2; ++ch)
            {
                const double x = io[ch][i] * inGain;
                key[ch] = std::abs (hpOn ? hp.tick (x, ch) : x);
            }
            if (linked) key[0] = key[1] = std::max (key[0], key[1]);
            for (int ch = 0; ch < channels && ch < 2; ++ch)
            {
                const double level = lr::gainToDb (key[ch]);
                // variable mu: the further over, the steeper
                const double over = std::max (0.0, level - thr);
                const double gr = env[ch].run (lr::reduction (level, thr, rat * (1.0 + over / 30.0), 18.0));
                io[ch][i] = (float) (dc.run (lr::triode (io[ch][i] * inGain * lr::dbToGain (-gr), 0.5, 0.1), ch) * outGain);
                grMax = std::max (grMax, gr);
            }
        }
        meters.gr = (float) grMax;
        meters.out = lr::blockPeakDb (io, channels, n);
    }

    lr::Meters meters;

private:
    void update()
    {
        inGain = lr::dbToGain (s.v (input));
        outGain = lr::dbToGain (s.v (output));
        thr = -s.v (threshold) * 3.0;
        rat = s.choice (mode) == 0 ? 1.5 : 4.0;
        static const double rec[] = { 200, 400, 600, 2000, 8000 };
        for (auto& e : env) e.set (s.v (attack), rec[s.choice (recovery)], rate);
        hpOn = s.choice (hpKey) == 1;
        hp.set (true, rate, 100.0, 2);
        dc.set (rate);
        s.dirty = false;
    }

    lr::Store<VariMuMaster, numIds> s;
    lr::Ballistics env[2];
    lr::Butterworth hp;
    lr::DcBlock dc;
    double rate = 48000.0, inGain = 1, outGain = 1, thr = -9, rat = 1.5;
    bool hpOn = false;
};

//==============================================================================
// LR Bus G: a console bus compressor. VCA, fast RMS detection, ratios 2/4/10, six attacks, four releases
// plus Auto (a fast release that slows down on sustained compression), make-up.
struct BusG : lr::Unit<BusG>
{
    enum { threshold, ratio, attack, release, makeup, numIds };
    static constexpr int numParams = numIds;
    static constexpr bool hasSidechain = false;
    static constexpr char stateTag[5] = "LRBG";
    static const std::vector<lr::Param>& table()
    {
        static const std::vector<lr::Param> t = {
            { "Threshold", "dB", -30.0, 10.0, -10.0 },
            { "Ratio", "", 0, 0, 1, lr::Param::choice, { "2", "4", "10" } },
            { "Attack", "", 0, 0, 4, lr::Param::choice, { "0.1", "0.3", "1", "3", "10", "30" } },
            { "Release", "", 0, 0, 4, lr::Param::choice, { "0.1", "0.3", "0.6", "1.2", "Auto" } },
            { "Make Up", "dB", -5.0, 15.0, 0.0 },
        };
        return t;
    }

    void prepare (double r, int) { rate = r > 0 ? r : 48000.0; s.dirty = true; reset(); }
    void reset() { rms.reset(); env.reset(); slowEnv.reset(); }
    void setParam (int id, double n) { s.n[(size_t) id] = n; s.dirty = true; }

    void process (float* const* io, int channels, const float* const*, int, int n)
    {
        if (s.dirty) update();
        meters.in = lr::blockPeakDb (io, channels, n);
        for (int i = 0; i < n; ++i)
        {
            const double level = lr::gainToDb (rms.run (lr::linkedPeak (io, channels, i)) * 1.414);
            const double target = lr::reduction (level, thr, rat, 4.0);
            double gr = env.run (target);
            if (autoRelease) gr = std::max (gr, slowEnv.run (target) * 0.85);
            const double g = lr::dbToGain (makeupDb - gr);
            for (int ch = 0; ch < channels && ch < 2; ++ch)
                io[ch][i] = (float) lr::soft (io[ch][i] * g, 0.15);
            grNow = gr;
        }
        meters.gr = (float) grNow;
        meters.out = lr::blockPeakDb (io, channels, n);
    }

    lr::Meters meters;

private:
    void update()
    {
        thr = s.v (threshold);
        static const double ratios[] = { 2.0, 4.0, 10.0 }, att[] = { 0.1, 0.3, 1, 3, 10, 30 }, rel[] = { 100, 300, 600, 1200, 100 };
        rat = ratios[s.choice (ratio)];
        const int r = s.choice (release);
        autoRelease = r == 4;
        env.set (att[s.choice (attack)], rel[r], rate);
        slowEnv.set (300.0, 1200.0, rate);
        rms.set (5.0, rate);
        makeupDb = s.v (makeup);
        s.dirty = false;
    }

    lr::Store<BusG, numIds> s;
    lr::Rms rms;
    lr::Ballistics env, slowEnv;
    double rate = 48000.0, thr = -10, rat = 4, makeupDb = 0, grNow = 0;
    bool autoRelease = true;
};

//==============================================================================
// LR OverEasy 160: a VCA compressor with true-RMS detection, an attack that follows the program, a
// release of 120 dB/s, ratio from 1:1 to infinity and the soft "over easy" knee.
struct OverEasy160 : lr::Unit<OverEasy160>
{
    enum { threshold, compression, overEasy, output, meter, numIds };
    static constexpr int numParams = numIds;
    static constexpr bool hasSidechain = false;
    static constexpr char stateTag[5] = "LR16";
    static const std::vector<lr::Param>& table()
    {
        static const std::vector<lr::Param> t = {
            { "Threshold", "dB", -40.0, 10.0, -10.0 },
            { "Compression", ":1", 1.0, 40.0, 4.0, lr::Param::log },
            { "OverEasy", "", 0, 0, 1, lr::Param::choice, { "Off", "On" } },
            { "Output Gain", "dB", -20.0, 20.0, 0.0 },
            { "Meter", "", 0, 0, 2, lr::Param::choice, { "Input", "Output", "GR" } },
        };
        return t;
    }
    static std::string toText (int id, double n)
    {
        if (id == compression && value (id, n) >= 39.0) return "inf:1";
        return lr::Unit<OverEasy160>::toText (id, n);
    }

    void prepare (double r, int) { rate = r > 0 ? r : 48000.0; s.dirty = true; reset(); }
    void reset() { rms.reset(); gr = 0.0; }
    void setParam (int id, double n) { s.n[(size_t) id] = n; s.dirty = true; }

    void process (float* const* io, int channels, const float* const*, int, int n)
    {
        if (s.dirty) update();
        meters.in = lr::blockPeakDb (io, channels, n);
        const double releaseStep = 120.0 / rate;
        for (int i = 0; i < n; ++i)
        {
            const double level = lr::gainToDb (rms.run (lr::linkedPeak (io, channels, i)));   // true RMS
            const double target = lr::reduction (level, thr, rat, knee);
            if (target > gr) gr = target + att * (gr - target);
            else gr = std::max (target, gr - releaseStep);
            const double g = lr::dbToGain (outDb - gr);
            for (int ch = 0; ch < channels && ch < 2; ++ch)
                io[ch][i] = (float) (io[ch][i] * g);
        }
        meters.gr = (float) gr;
        meters.out = lr::blockPeakDb (io, channels, n);
    }

    lr::Meters meters;

private:
    void update()
    {
        thr = s.v (threshold);
        rat = s.v (compression) >= 39.0 ? 1000.0 : s.v (compression);
        knee = s.choice (overEasy) == 1 ? 12.0 : 0.0;
        outDb = s.v (output);
        rms.set (12.0, rate);
        att = lr::timeCoeff (5.0, rate);
        s.dirty = false;
    }

    lr::Store<OverEasy160, numIds> s;
    lr::Rms rms;
    double rate = 48000.0, thr = -10, rat = 4, knee = 12, outDb = 0, att = 0, gr = 0;
};

//==============================================================================
// LR Distress: a character compressor. Input into a fixed threshold, attack and release on 0-10 dials,
// eight ratios from 1:1 (colour only) to Nuke (brick-wall), second- or third-harmonic distortion, and a
// high-pass on the detector.
struct Distress : lr::Unit<Distress>
{
    enum { input, attack, release, output, ratio, dist, detectorHp, numIds };
    static constexpr int numParams = numIds;
    static constexpr bool hasSidechain = false;
    static constexpr char stateTag[5] = "LRDS";
    static const std::vector<lr::Param>& table()
    {
        static const std::vector<lr::Param> t = {
            { "Input", "", 0.0, 10.0, 3.0 },
            { "Attack", "", 0.0, 10.0, 5.0 },
            { "Release", "", 0.0, 10.0, 5.0 },
            { "Output", "", 0.0, 10.0, 5.0 },
            { "Ratio", "", 0, 0, 3, lr::Param::choice, { "1:1", "2:1", "3:1", "4:1", "6:1", "10:1", "20:1", "Nuke" } },
            { "Distortion", "", 0, 0, 0, lr::Param::choice, { "Off", "Dist 2", "Dist 3" } },
            { "Detector HP", "", 0, 0, 0, lr::Param::choice, { "Off", "On" } },
        };
        return t;
    }

    void prepare (double r, int) { rate = r > 0 ? r : 48000.0; s.dirty = true; reset(); }
    void reset() { env.reset(); hp.reset(); dc.reset(); }
    void setParam (int id, double n) { s.n[(size_t) id] = n; s.dirty = true; }

    void process (float* const* io, int channels, const float* const*, int, int n)
    {
        if (s.dirty) update();
        meters.in = lr::blockPeakDb (io, channels, n);
        for (int i = 0; i < n; ++i)
        {
            double key = 0.0;
            for (int ch = 0; ch < channels && ch < 2; ++ch)
            {
                const double x = io[ch][i] * inGain;
                key = std::max (key, std::abs (hpOn ? hp.tick (x, ch) : x));
            }
            const double gr = compress ? env.run (lr::reduction (lr::gainToDb (key), -14.0, rat, knee)) : 0.0;
            const double g = inGain * lr::dbToGain (-gr);
            for (int ch = 0; ch < channels && ch < 2; ++ch)
            {
                double y = io[ch][i] * g;
                if (distMode == 1) y = lr::triode (y, 1.6, 0.2);
                else if (distMode == 2) y = lr::soft (lr::cubic (y, 0.35), 1.2);
                io[ch][i] = (float) (dc.run (y, ch) * outGain);
            }
        }
        meters.gr = (float) env.v;
        meters.out = lr::blockPeakDb (io, channels, n);
    }

    lr::Meters meters;

private:
    void update()
    {
        inGain = lr::dbToGain (s.v (input) * 4.0 - 12.0);    // 0..10 = -12..+28 dB
        outGain = lr::dbToGain (s.v (output) * 4.0 - 20.0);  // 0..10 = -20..+20 dB
        const double attMs = 0.05 * std::pow (30.0 / 0.05, s.v (attack) / 10.0);
        double relMs = 50.0 * std::pow (3500.0 / 50.0, s.v (release) / 10.0);
        static const double ratios[] = { 1, 2, 3, 4, 6, 10, 20, 100 }, knees[] = { 0, 10, 8, 6, 5, 2, 1, 0 };
        const int r = s.choice (ratio);
        compress = r > 0;
        rat = ratios[r];
        knee = knees[r];
        if (r == 7) relMs *= 0.5;
        env.set (r == 7 ? 0.05 : attMs, relMs, rate);
        distMode = s.choice (dist);
        hpOn = s.choice (detectorHp) == 1;
        hp.set (true, rate, 100.0, 2);
        dc.set (rate);
        s.dirty = false;
    }

    lr::Store<Distress, numIds> s;
    lr::Ballistics env;
    lr::Butterworth hp;
    lr::DcBlock dc;
    double rate = 48000.0, inGain = 1, outGain = 1, rat = 4, knee = 6;
    int distMode = 0;
    bool compress = true, hpOn = false;
};

//==============================================================================
// LR Tube Leveler 100: a tube leveling amplifier. Threshold, attack 0.5-80 ms, release 0.05-5 s that
// stretches on deep reduction, a soft fixed ratio and a tube gain stage.
struct TubeLeveler100 : lr::Unit<TubeLeveler100>
{
    enum { gain, threshold, attack, release, meter, numIds };
    static constexpr int numParams = numIds;
    static constexpr bool hasSidechain = false;
    static constexpr char stateTag[5] = "LRTL";
    static const std::vector<lr::Param>& table()
    {
        static const std::vector<lr::Param> t = {
            { "Gain", "dB", -20.0, 20.0, 0.0 },
            { "Threshold", "dB", -40.0, 0.0, -12.0 },
            { "Attack", "ms", 0.5, 80.0, 5.0, lr::Param::log },
            { "Release", "s", 0.05, 5.0, 0.3, lr::Param::log },
            { "Meter", "", 0, 0, 0, lr::Param::choice, { "GR", "Output" } },
        };
        return t;
    }

    void prepare (double r, int) { rate = r > 0 ? r : 48000.0; s.dirty = true; reset(); }
    void reset() { gr = 0.0; dc.reset(); }
    void setParam (int id, double n) { s.n[(size_t) id] = n; s.dirty = true; }

    void process (float* const* io, int channels, const float* const*, int, int n)
    {
        if (s.dirty) update();
        meters.in = lr::blockPeakDb (io, channels, n);
        for (int i = 0; i < n; ++i)
        {
            const double target = lr::reduction (lr::gainToDb (lr::linkedPeak (io, channels, i)), thr, 4.0, 10.0);
            if (target > gr) gr = target + att * (gr - target);
            else gr = target + lr::timeCoeff (relMs * (1.0 + gr / 8.0), rate) * (gr - target);
            const double g = lr::dbToGain (gainDb - gr);
            for (int ch = 0; ch < channels && ch < 2; ++ch)
                io[ch][i] = (float) dc.run (lr::triode (io[ch][i] * g, 0.8, 0.15), ch);
        }
        meters.gr = (float) gr;
        meters.out = lr::blockPeakDb (io, channels, n);
    }

    lr::Meters meters;

private:
    void update()
    {
        gainDb = s.v (gain);
        thr = s.v (threshold);
        att = lr::timeCoeff (s.v (attack), rate);
        relMs = s.v (release) * 1000.0;
        dc.set (rate);
        s.dirty = false;
    }

    lr::Store<TubeLeveler100, numIds> s;
    lr::DcBlock dc;
    double rate = 48000.0, gr = 0, gainDb = 0, thr = -12, att = 0, relMs = 300;
};

//==============================================================================
// LR Bus 33: a British console compressor/limiter. A compressor (threshold, ratios 1.5-6, recovery
// 100 ms-1.5 s or the two auto settings) followed by a fast limiter, a diode-bridge colour and stepped
// make-up gain.
struct Bus33 : lr::Unit<Bus33>
{
    enum { compThreshold, compRatio, compRecovery, compIn, limitThreshold, limitRecovery, limitIn, gain, numIds };
    static constexpr int numParams = numIds;
    static constexpr bool hasSidechain = false;
    static constexpr char stateTag[5] = "LR33";
    static const std::vector<lr::Param>& table()
    {
        static const std::vector<lr::Param> t = {
            { "Comp Threshold", "dB", -30.0, 0.0, -10.0 },
            { "Ratio", "", 0, 0, 1, lr::Param::choice, { "1.5", "2", "3", "4", "6" } },
            { "Comp Recovery", "", 0, 0, 1, lr::Param::choice, { "100", "400", "800", "1500", "A1", "A2" } },
            { "Compressor", "", 0, 0, 1, lr::Param::choice, { "Out", "In" } },
            { "Limit Level", "dB", -12.0, 0.0, -3.0 },
            { "Limit Recovery", "", 0, 0, 1, lr::Param::choice, { "50", "100", "200", "800", "A1", "A2" } },
            { "Limiter", "", 0, 0, 0, lr::Param::choice, { "Out", "In" } },
            { "Gain", "dB", 0.0, 20.0, 0.0 },
        };
        return t;
    }

    void prepare (double r, int) { rate = r > 0 ? r : 48000.0; s.dirty = true; reset(); }
    void reset() { comp.reset(); compSlow.reset(); lim.reset(); limSlow.reset(); }
    void setParam (int id, double n) { s.n[(size_t) id] = n; s.dirty = true; }

    void process (float* const* io, int channels, const float* const*, int, int n)
    {
        if (s.dirty) update();
        meters.in = lr::blockPeakDb (io, channels, n);
        double grSum = 0.0;
        for (int i = 0; i < n; ++i)
        {
            double gr = 0.0;
            if (compOn)
            {
                const double target = lr::reduction (lr::gainToDb (lr::linkedPeak (io, channels, i)), cThr, cRat, 6.0);
                gr = comp.run (target);
                if (cAuto) gr = std::max (gr, compSlow.run (target) * 0.8);
            }
            const double g1 = lr::dbToGain (-gr);
            double lgr = 0.0;
            if (limOn)
            {
                const double target = lr::reduction (lr::gainToDb (lr::linkedPeak (io, channels, i) * g1), lThr, 50.0, 1.0);
                lgr = lim.run (target);
                if (lAuto) lgr = std::max (lgr, limSlow.run (target) * 0.8);
            }
            const double g = g1 * lr::dbToGain (gainDb - lgr);
            const double colour = 0.2 + (gr + lgr) * 0.04;
            for (int ch = 0; ch < channels && ch < 2; ++ch)
                io[ch][i] = (float) lr::soft (io[ch][i] * g, colour);
            grSum = gr + lgr;
        }
        meters.gr = (float) grSum;
        meters.out = lr::blockPeakDb (io, channels, n);
    }

    lr::Meters meters;

private:
    void update()
    {
        static const double ratios[] = { 1.5, 2, 3, 4, 6 };
        static const double cRec[] = { 100, 400, 800, 1500, 100, 200 }, cSlow[] = { 0, 0, 0, 0, 1500, 5000 };
        static const double lRec[] = { 50, 100, 200, 800, 50, 100 }, lSlow[] = { 0, 0, 0, 0, 1500, 5000 };
        cThr = s.v (compThreshold);
        cRat = ratios[s.choice (compRatio)];
        const int cr = s.choice (compRecovery), lr_ = s.choice (limitRecovery);
        cAuto = cr >= 4;
        lAuto = lr_ >= 4;
        comp.set (3.0, cRec[cr], rate);
        compSlow.set (300.0, cAuto ? cSlow[cr] : 1000.0, rate);
        lim.set (0.5, lRec[lr_], rate);
        limSlow.set (300.0, lAuto ? lSlow[lr_] : 1000.0, rate);
        compOn = s.choice (compIn) == 1;
        limOn = s.choice (limitIn) == 1;
        lThr = s.v (limitThreshold);
        gainDb = std::round (s.v (gain) / 2.0) * 2.0;   // 2 dB steps
        s.dirty = false;
    }

    lr::Store<Bus33, numIds> s;
    lr::Ballistics comp, compSlow, lim, limSlow;
    double rate = 48000.0, cThr = -10, cRat = 2, lThr = -3, gainDb = 0;
    bool cAuto = false, lAuto = false, compOn = true, limOn = false;
};

//==============================================================================
// LR De-Ess 902: a split-band de-esser. A high-passed key at Frequency drives up to Range dB of reduction,
// on the band above the frequency (HF only) or on the whole signal (Wideband). Listen plays the key.
struct DeEss902 : lr::Unit<DeEss902>
{
    enum { threshold, frequency, range, mode, listen, numIds };
    static constexpr int numParams = numIds;
    static constexpr bool hasSidechain = false;
    static constexpr char stateTag[5] = "LRDE";
    static const std::vector<lr::Param>& table()
    {
        static const std::vector<lr::Param> t = {
            { "Threshold", "dB", -50.0, 0.0, -24.0 },
            { "Frequency", "Hz", 800.0, 8000.0, 5000.0, lr::Param::log },
            { "Range", "dB", 0.0, 20.0, 10.0 },
            { "Mode", "", 0, 0, 0, lr::Param::choice, { "HF Only", "Wideband" } },
            { "Listen", "", 0, 0, 0, lr::Param::choice, { "Off", "On" } },
        };
        return t;
    }

    void prepare (double r, int) { rate = r > 0 ? r : 48000.0; s.dirty = true; reset(); }
    void reset() { key.reset(); split.reset(); env.reset(); }
    void setParam (int id, double n) { s.n[(size_t) id] = n; s.dirty = true; }

    void process (float* const* io, int channels, const float* const*, int, int n)
    {
        if (s.dirty) update();
        meters.in = lr::blockPeakDb (io, channels, n);
        for (int i = 0; i < n; ++i)
        {
            double k[2] = { 0, 0 }, level = 0.0;
            for (int ch = 0; ch < channels && ch < 2; ++ch)
            {
                k[ch] = key.tick (io[ch][i], ch);
                level = std::max (level, std::abs (k[ch]));
            }
            const double gr = env.run (std::min (rangeDb, lr::reduction (lr::gainToDb (level), thr, 4.0, 6.0)));
            const double g = lr::dbToGain (-gr);
            for (int ch = 0; ch < channels && ch < 2; ++ch)
            {
                const double x = io[ch][i];
                if (listenOn) { io[ch][i] = (float) k[ch]; continue; }
                if (wide) { io[ch][i] = (float) (x * g); continue; }
                const double low = split.tick (x, ch);   // the band below; the rest is above
                io[ch][i] = (float) (low + (x - low) * g);
            }
        }
        meters.gr = (float) env.v;
        meters.out = lr::blockPeakDb (io, channels, n);
    }

    lr::Meters meters;

private:
    void update()
    {
        thr = s.v (threshold);
        const double f = s.v (frequency);
        rangeDb = s.v (range);
        wide = s.choice (mode) == 1;
        listenOn = s.choice (listen) == 1;
        key.set (true, rate, f, 4);
        split.set (false, rate, f, 2);
        env.set (0.5, 60.0, rate);
        s.dirty = false;
    }

    lr::Store<DeEss902, numIds> s;
    lr::Butterworth key, split;
    lr::Ballistics env;
    double rate = 48000.0, thr = -24, rangeDb = 10;
    bool wide = false, listenOn = false;
};

//==============================================================================
// LR Riff Comp: a one-knob-style guitar compressor, after the documented behaviour of a well-known three-control
// "guitar renaissance" plugin. Three controls -- Threshold (-60..0 dB), Attack (0..50 ms), Output (-30..0 dB) -- and
// three settings that follow them, never shown:
// - the ratio rises as the threshold comes down, from gentle to limiting (infinite) once it is 18 dB down;
// - the knee hardens as it does (24 dB wide at 0 dB, 3 dB at -18 and below);
// - makeup gain rises with it, so pulling the threshold down sounds denser, not quieter;
// - the release follows the threshold and attack (longer for deeper settings), and recovers faster after a short
//   peak than after held compression (a fast and a slow recovery, the deeper of the two applies).
// A peak limiter at 0 dBFS follows the makeup, then the output level. The detector ignores the lows under ~90 Hz,
// so palm mutes don't pump it -- what's left is mostly the mids, which it brings forward.
struct RiffComp : lr::Unit<RiffComp>
{
    enum { threshold, attack, output, numIds };
    static constexpr int numParams = numIds;
    static constexpr bool hasSidechain = false;
    static constexpr char stateTag[5] = "LRRX";
    static const std::vector<lr::Param>& table()
    {
        static const std::vector<lr::Param> t = {
            { "Threshold", "dB", -60.0, 0.0, -12.0 },
            { "Attack", "ms", 0.0, 50.0, 8.0 },
            { "Output", "dB", -30.0, 0.0, 0.0 },
        };
        return t;
    }

    void prepare (double r, int) { rate = r > 0 ? r : 48000.0; s.dirty = true; reset(); }
    void reset() { fast.reset(); slow.reset(); key.reset(); lim = 1.0; }
    void setParam (int id, double n) { s.n[(size_t) id] = n; s.dirty = true; }

    // the static curve: gain reduction in dB for a key level, at the current threshold
    double reductionFor (double levelDb) const
    {
        const double over = levelDb - thr;
        if (std::abs (over) <= knee * 0.5) { const double x = over + knee * 0.5; return slope * x * x / (2.0 * knee); }
        return over > 0.0 ? over * slope : 0.0;
    }
    double ratio() const { return slope >= 0.999 ? 1000.0 : 1.0 / (1.0 - slope); }
    double makeupDb() const { return makeup; }

    void process (float* const* io, int channels, const float* const*, int, int n)
    {
        if (s.dirty) update();
        channels = std::min (channels, 2);
        meters.in = lr::blockPeakDb (io, channels, n);
        for (int i = 0; i < n; ++i)
        {
            double peak = 0.0;
            for (int ch = 0; ch < channels; ++ch) peak = std::max (peak, std::abs (key.hp (io[ch][i], ch)));
            const double target = reductionFor (lr::gainToDb (peak));
            // two recoveries: the fast one follows short peaks, the slow one only charges on held compression
            const double a = fast.run (target), b = slow.run (target);
            const double gr = std::max (a, b);
            const double g = lr::dbToGain (makeup - gr);
            double outPeak = 0.0;
            for (int ch = 0; ch < channels; ++ch) outPeak = std::max (outPeak, std::abs (io[ch][i] * g));
            // the limiter: instant down to 0 dBFS, back up over 60 ms
            const double need = outPeak > 1.0 ? 1.0 / outPeak : 1.0;
            lim = need < lim ? need : need + limRelease * (lim - need);
            for (int ch = 0; ch < channels; ++ch) io[ch][i] = (float) (io[ch][i] * g * lim * outGain);
            meters.gr = (float) (gr - lr::gainToDb (lim));
        }
        meters.out = lr::blockPeakDb (io, channels, n);
    }

    lr::Meters meters;

private:
    void update()
    {
        thr = s.v (threshold);
        const double depth = std::clamp (-thr / 18.0, 0.0, 1.0);   // 0 at 0 dB, 1 from -18 dB down
        slope = depth;                                              // ratio 1 / (1 - depth): 1:1 .. infinite
        knee = 24.0 - 21.0 * depth;
        makeup = std::min (18.0, 0.5 * depth * -thr);
        const double att = std::max (0.05, s.v (attack));
        const double rel = std::clamp (40.0 + 6.0 * att + 260.0 * depth, 30.0, 700.0);   // follows threshold and attack
        fast.set (att, rel * 0.35, rate);
        slow.set (att * 6.0 + 20.0, rel * 2.2, rate);
        outGain = lr::dbToGain (s.v (output));
        limRelease = lr::timeCoeff (60.0, rate);
        key.setLowPass (90.0, rate);
        s.dirty = false;
    }

    lr::Store<RiffComp, numIds> s;
    lr::Ballistics fast, slow;
    lr::OnePole key;
    double rate = 48000.0, thr = -12, slope = 0.67, knee = 10, makeup = 4, outGain = 1, lim = 1, limRelease = 0.99;
};
