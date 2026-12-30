#pragma once
// LiveRig's analog-style equalizers and preamp: passive tube program/midrange EQs, British and American
// console EQs (stepped frequencies, proportional Q), a full console channel and a tube preamp.
#include "AnalogKit.h"

namespace lr
{
// a fixed chain of biquads per channel, rebuilt when a control moves
template <int N>
struct EqChain
{
    Biquad b[N];
    bool on[N] {};
    void reset() { for (auto& q : b) q.reset(); }
    void set (int i, Shape shape, double rate, double f, double gain, double q, bool enabled = true)
    {
        on[i] = enabled && (std::abs (gain) > 0.01 || shape == Shape::highPass || shape == Shape::lowPass);
        b[i].c = design (shape, rate, f, gain, q);
    }
    double tick (double x, int ch) { for (int i = 0; i < N; ++i) if (on[i]) x = b[i].tick (x, ch); return x; }
    double magnitudeDb (double f, double rate) const
    {
        double db = 0.0;
        for (int i = 0; i < N; ++i) if (on[i]) db += lr::magnitudeDb (b[i].c, f, rate);
        return db;
    }
};
}

//==============================================================================
// LR Passive EQ 1A: a passive tube program equalizer. Low boost and attenuation at the same frequency
// (boost and cut together give the classic bump with a dip above it), a high boost with bandwidth, a
// high-shelf attenuation and the tube make-up amplifier.
struct PassiveEq1A : lr::Unit<PassiveEq1A>
{
    enum { lowFreq, lowBoost, lowAtten, highFreq, highBoost, bandwidth, attenSel, highAtten, eqIn, numIds };
    static constexpr int numParams = numIds;
    static constexpr bool hasSidechain = false;
    static constexpr char stateTag[5] = "LRP1";
    static const std::vector<lr::Param>& table()
    {
        static const std::vector<lr::Param> t = {
            { "Low Frequency", "", 0, 0, 2, lr::Param::choice, { "20", "30", "60", "100" } },
            { "Low Boost", "", 0.0, 10.0, 0.0 },
            { "Low Atten", "", 0.0, 10.0, 0.0 },
            { "High Frequency", "", 0, 0, 4, lr::Param::choice, { "3", "4", "5", "8", "10", "12", "16" } },
            { "High Boost", "", 0.0, 10.0, 0.0 },
            { "Bandwidth", "", 0.0, 10.0, 5.0 },
            { "Atten Select", "", 0, 0, 1, lr::Param::choice, { "5", "10", "20" } },
            { "High Atten", "", 0.0, 10.0, 0.0 },
            { "EQ", "", 0, 0, 1, lr::Param::choice, { "Out", "In" } },
        };
        return t;
    }

    void prepare (double r, int) { rate = r > 0 ? r : 48000.0; s.dirty = true; reset(); }
    void reset() { eq.reset(); dc.reset(); }
    void setParam (int id, double n) { s.n[(size_t) id] = n; s.dirty = true; }

    void process (float* const* io, int channels, const float* const*, int, int n)
    {
        if (s.dirty) update();
        meters.in = lr::blockPeakDb (io, channels, n);
        for (int ch = 0; ch < channels && ch < 2; ++ch)
            for (int i = 0; i < n; ++i)
            {
                const double x = active ? eq.tick (io[ch][i], ch) : (double) io[ch][i];
                io[ch][i] = (float) dc.run (lr::triode (x, 0.35, 0.1), ch);
            }
        meters.out = lr::blockPeakDb (io, channels, n);
    }

    double responseDb (double f) const { return active ? eq.magnitudeDb (f, rate) : 0.0; }
    lr::Meters meters;

private:
    void update()
    {
        static const double lows[] = { 20, 30, 60, 100 }, highs[] = { 3000, 4000, 5000, 8000, 10000, 12000, 16000 }, atts[] = { 5000, 10000, 20000 };
        const double lf = lows[s.choice (lowFreq)];
        eq.set (0, lr::Shape::lowShelf, rate, lf * 1.6, s.v (lowBoost) * 1.35, 0.8);
        eq.set (1, lr::Shape::lowShelf, rate, lf * 5.0, -s.v (lowAtten) * 0.8, 0.5);
        const double q = 2.5 * std::pow (0.16, s.v (bandwidth) / 10.0);
        eq.set (2, lr::Shape::peak, rate, highs[s.choice (highFreq)], s.v (highBoost) * 1.8, q);
        eq.set (3, lr::Shape::highShelf, rate, atts[s.choice (attenSel)], -s.v (highAtten) * 2.0, 0.7);
        active = s.choice (eqIn) == 1;
        dc.set (rate);
        s.dirty = false;
    }

    lr::Store<PassiveEq1A, numIds> s;
    lr::EqChain<4> eq;
    lr::DcBlock dc;
    double rate = 48000.0;
    bool active = true;
};

//==============================================================================
// LR Passive Mid 5: a passive tube midrange equalizer: a low-mid peak, a dip over a wide range and a
// high-mid peak, each with stepped frequencies, up to 10 dB.
struct PassiveMid5 : lr::Unit<PassiveMid5>
{
    enum { lowPeakFreq, lowPeak, dipFreq, dip, highPeakFreq, highPeak, eqIn, numIds };
    static constexpr int numParams = numIds;
    static constexpr bool hasSidechain = false;
    static constexpr char stateTag[5] = "LRM5";
    static const std::vector<lr::Param>& table()
    {
        static const std::vector<lr::Param> t = {
            { "Low Peak Freq", "", 0, 0, 1, lr::Param::choice, { "200", "300", "500", "700", "1000" } },
            { "Low Peak", "", 0.0, 10.0, 0.0 },
            { "Dip Freq", "", 0, 0, 4, lr::Param::choice, { "200", "300", "500", "700", "1000", "1500", "2000", "3000", "4000", "5000", "7000" } },
            { "Dip", "", 0.0, 10.0, 0.0 },
            { "High Peak Freq", "", 0, 0, 2, lr::Param::choice, { "1.5", "2", "3", "4", "5" } },
            { "High Peak", "", 0.0, 10.0, 0.0 },
            { "EQ", "", 0, 0, 1, lr::Param::choice, { "Out", "In" } },
        };
        return t;
    }

    void prepare (double r, int) { rate = r > 0 ? r : 48000.0; s.dirty = true; reset(); }
    void reset() { eq.reset(); dc.reset(); }
    void setParam (int id, double n) { s.n[(size_t) id] = n; s.dirty = true; }

    void process (float* const* io, int channels, const float* const*, int, int n)
    {
        if (s.dirty) update();
        meters.in = lr::blockPeakDb (io, channels, n);
        for (int ch = 0; ch < channels && ch < 2; ++ch)
            for (int i = 0; i < n; ++i)
            {
                const double x = active ? eq.tick (io[ch][i], ch) : (double) io[ch][i];
                io[ch][i] = (float) dc.run (lr::triode (x, 0.3, 0.1), ch);
            }
        meters.out = lr::blockPeakDb (io, channels, n);
    }

    double responseDb (double f) const { return active ? eq.magnitudeDb (f, rate) : 0.0; }
    lr::Meters meters;

private:
    void update()
    {
        static const double lp[] = { 200, 300, 500, 700, 1000 }, dp[] = { 200, 300, 500, 700, 1000, 1500, 2000, 3000, 4000, 5000, 7000 }, hp[] = { 1500, 2000, 3000, 4000, 5000 };
        eq.set (0, lr::Shape::peak, rate, lp[s.choice (lowPeakFreq)], s.v (lowPeak), 1.0);
        eq.set (1, lr::Shape::peak, rate, dp[s.choice (dipFreq)], -s.v (dip), 1.2);
        eq.set (2, lr::Shape::peak, rate, hp[s.choice (highPeakFreq)], s.v (highPeak), 1.0);
        active = s.choice (eqIn) == 1;
        dc.set (rate);
        s.dirty = false;
    }

    lr::Store<PassiveMid5, numIds> s;
    lr::EqChain<3> eq;
    lr::DcBlock dc;
    double rate = 48000.0;
    bool active = true;
};

//==============================================================================
// LR British 73: a class-A console preamp and EQ. Drive into the class-A stage (the harder, the warmer),
// an 18 dB/oct high-pass, a low shelf, a stepped mid bell and a 12 kHz high shelf, output trim and phase.
struct British73 : lr::Unit<British73>
{
    enum { drive, highPass, lowFreq, lowGain, midFreq, midGain, highGain, eqIn, phase, output, numIds };
    static constexpr int numParams = numIds;
    static constexpr bool hasSidechain = false;
    static constexpr char stateTag[5] = "LR73";
    static const std::vector<lr::Param>& table()
    {
        static const std::vector<lr::Param> t = {
            { "Drive", "dB", -10.0, 20.0, 0.0 },
            { "High Pass", "", 0, 0, 0, lr::Param::choice, { "Off", "50", "80", "160", "300" } },
            { "Low Freq", "", 0, 0, 3, lr::Param::choice, { "Off", "35", "60", "110", "220" } },
            { "Low Gain", "dB", -16.0, 16.0, 0.0 },
            { "Mid Freq", "", 0, 0, 2, lr::Param::choice, { "0.36", "0.7", "1.6", "3.2", "4.8", "7.2" } },
            { "Mid Gain", "dB", -18.0, 18.0, 0.0 },
            { "High Gain", "dB", -16.0, 16.0, 0.0 },
            { "EQ", "", 0, 0, 1, lr::Param::choice, { "Out", "In" } },
            { "Phase", "", 0, 0, 0, lr::Param::choice, { "Normal", "Reverse" } },
            { "Output", "dB", -24.0, 12.0, 0.0 },
        };
        return t;
    }

    void prepare (double r, int) { rate = r > 0 ? r : 48000.0; s.dirty = true; reset(); }
    void reset() { eq.reset(); hp.reset(); hp1.reset(); dc.reset(); }
    void setParam (int id, double n) { s.n[(size_t) id] = n; s.dirty = true; }

    void process (float* const* io, int channels, const float* const*, int, int n)
    {
        if (s.dirty) update();
        meters.in = lr::blockPeakDb (io, channels, n);
        for (int ch = 0; ch < channels && ch < 2; ++ch)
            for (int i = 0; i < n; ++i)
            {
                double x = dc.run (lr::triode (io[ch][i] * driveGain, satAmount, 0.15), ch);
                if (hpOn) x = hp1.hp (hp.tick (x, ch), ch);
                if (active) x = eq.tick (x, ch);
                io[ch][i] = (float) (lr::soft (x, 0.2) * outGain);
            }
        meters.out = lr::blockPeakDb (io, channels, n);
    }

    double responseDb (double f) const
    {
        double db = active ? eq.magnitudeDb (f, rate) : 0.0;
        if (hpOn) db += hp.magnitudeDb (f, rate) + 10.0 * std::log10 (1.0 / (1.0 + (hpHz * hpHz) / (f * f)));
        return db;
    }
    lr::Meters meters;

private:
    void update()
    {
        static const double hps[] = { 0, 50, 80, 160, 300 }, lows[] = { 0, 35, 60, 110, 220 }, mids[] = { 360, 700, 1600, 3200, 4800, 7200 };
        const double d = s.v (drive);
        driveGain = lr::dbToGain (d);
        satAmount = 0.3 + std::max (0.0, d) / 20.0 * 1.4;
        outGain = lr::dbToGain (s.v (output)) * (s.choice (phase) == 1 ? -1.0 : 1.0);
        hpHz = hps[s.choice (highPass)];
        hpOn = hpHz > 0.0;
        if (hpOn) { hp.set (true, rate, hpHz, 2); hp1.setLowPass (hpHz, rate); }
        const double lf = lows[s.choice (lowFreq)], lg = s.v (lowGain);
        eq.set (0, lr::Shape::lowShelf, rate, std::max (lf, 20.0), lg, 0.8, lf > 0.0);
        eq.set (1, lr::Shape::peak, rate, std::max (lf, 20.0) * 2.5, -lg * 0.15, 1.0, lf > 0.0);   // the shelf's dip above it
        eq.set (2, lr::Shape::peak, rate, mids[s.choice (midFreq)], s.v (midGain), 1.2);
        eq.set (3, lr::Shape::highShelf, rate, 12000.0, s.v (highGain), 0.7);
        active = s.choice (eqIn) == 1;
        dc.set (rate);
        s.dirty = false;
    }

    lr::Store<British73, numIds> s;
    lr::EqChain<4> eq;
    lr::Butterworth hp;
    lr::OnePole hp1;
    lr::DcBlock dc;
    double rate = 48000.0, driveGain = 1, satAmount = 0.3, outGain = 1, hpHz = 0;
    bool hpOn = false, active = true;
};

//==============================================================================
// LR Proportional 550: a 3-band American console EQ. Stepped frequencies and gains (2, 4, 6, 9, 12 dB),
// proportional Q (the more gain, the narrower), peak or shelf on the outer bands and a 50 Hz-15 kHz band
// filter.
struct Proportional550 : lr::Unit<Proportional550>
{
    enum { lowFreq, lowGain, lowShape, midFreq, midGain, highFreq, highGain, highShape, filter, eqIn, numIds };
    static constexpr int numParams = numIds;
    static constexpr bool hasSidechain = false;
    static constexpr char stateTag[5] = "LR55";
    static const std::vector<lr::Param>& table()
    {
        static const std::vector<const char*> gains { "-12", "-9", "-6", "-4", "-2", "0", "+2", "+4", "+6", "+9", "+12" };
        static const std::vector<lr::Param> t = {
            { "Low Freq", "", 0, 0, 1, lr::Param::choice, { "50", "100", "200", "300", "400" } },
            { "Low Gain", "", 0, 0, 5, lr::Param::choice, gains },
            { "Low Shape", "", 0, 0, 0, lr::Param::choice, { "Peak", "Shelf" } },
            { "Mid Freq", "", 0, 0, 2, lr::Param::choice, { "400", "800", "1.5k", "3k", "5k" } },
            { "Mid Gain", "", 0, 0, 5, lr::Param::choice, gains },
            { "High Freq", "", 0, 0, 2, lr::Param::choice, { "5k", "7.5k", "10k", "12.5k", "15k" } },
            { "High Gain", "", 0, 0, 5, lr::Param::choice, gains },
            { "High Shape", "", 0, 0, 0, lr::Param::choice, { "Peak", "Shelf" } },
            { "Filter", "", 0, 0, 0, lr::Param::choice, { "Off", "On" } },
            { "EQ", "", 0, 0, 1, lr::Param::choice, { "Out", "In" } },
        };
        return t;
    }
    static double gainDb (int index) { static const double g[] = { -12, -9, -6, -4, -2, 0, 2, 4, 6, 9, 12 }; return g[std::clamp (index, 0, 10)]; }

    void prepare (double r, int) { rate = r > 0 ? r : 48000.0; s.dirty = true; reset(); }
    void reset() { eq.reset(); }
    void setParam (int id, double n) { s.n[(size_t) id] = n; s.dirty = true; }

    void process (float* const* io, int channels, const float* const*, int, int n)
    {
        if (s.dirty) update();
        meters.in = lr::blockPeakDb (io, channels, n);
        for (int ch = 0; ch < channels && ch < 2; ++ch)
            for (int i = 0; i < n; ++i)
                io[ch][i] = (float) lr::soft (active ? eq.tick (io[ch][i], ch) : (double) io[ch][i], 0.25);
        meters.out = lr::blockPeakDb (io, channels, n);
    }

    double responseDb (double f) const { return active ? eq.magnitudeDb (f, rate) : 0.0; }
    lr::Meters meters;

private:
    static double proportionalQ (double g) { return 0.4 + 0.12 * std::abs (g); }
    void update()
    {
        static const double lows[] = { 50, 100, 200, 300, 400 }, mids[] = { 400, 800, 1500, 3000, 5000 }, highs[] = { 5000, 7500, 10000, 12500, 15000 };
        const double lg = gainDb (s.choice (lowGain)), mg = gainDb (s.choice (midGain)), hg = gainDb (s.choice (highGain));
        const bool lowShelf = s.choice (lowShape) == 1, highShelf = s.choice (highShape) == 1;
        eq.set (0, lowShelf ? lr::Shape::lowShelf : lr::Shape::peak, rate, lows[s.choice (lowFreq)], lg, lowShelf ? 0.8 : proportionalQ (lg));
        eq.set (1, lr::Shape::peak, rate, mids[s.choice (midFreq)], mg, proportionalQ (mg));
        eq.set (2, highShelf ? lr::Shape::highShelf : lr::Shape::peak, rate, highs[s.choice (highFreq)], hg, highShelf ? 0.8 : proportionalQ (hg));
        const bool f = s.choice (filter) == 1;
        eq.set (3, lr::Shape::highPass, rate, 50.0, 0.0, 0.707, f);
        eq.set (4, lr::Shape::lowPass, rate, 15000.0, 0.0, 0.707, f);
        active = s.choice (eqIn) == 1;
        s.dirty = false;
    }

    lr::Store<Proportional550, numIds> s;
    lr::EqChain<5> eq;
    double rate = 48000.0;
    bool active = true;
};

//==============================================================================
// LR Console E: a British console channel strip. High- and low-pass filters, four-band EQ (shelf/bell on
// the outer bands, Q on the mids), a channel compressor after the EQ, and the output.
struct ConsoleE : lr::Unit<ConsoleE>
{
    enum { hpf, lpf, lfGain, lfFreq, lfBell, lmfGain, lmfFreq, lmfQ, hmfGain, hmfFreq, hmfQ, hfGain, hfFreq, hfBell,
           ratio, threshold, release, fastAttack, eqIn, output, numIds };
    static constexpr int numParams = numIds;
    static constexpr bool hasSidechain = false;
    static constexpr char stateTag[5] = "LRCE";
    static const std::vector<lr::Param>& table()
    {
        static const std::vector<lr::Param> t = {
            { "HPF", "Hz", 16.0, 350.0, 16.0, lr::Param::log },
            { "LPF", "Hz", 3000.0, 22000.0, 22000.0, lr::Param::log },
            { "LF Gain", "dB", -15.0, 15.0, 0.0 },
            { "LF Freq", "Hz", 30.0, 450.0, 100.0, lr::Param::log },
            { "LF Bell", "", 0, 0, 0, lr::Param::choice, { "Shelf", "Bell" } },
            { "LMF Gain", "dB", -15.0, 15.0, 0.0 },
            { "LMF Freq", "Hz", 200.0, 2500.0, 800.0, lr::Param::log },
            { "LMF Q", "", 0.5, 2.5, 1.0, lr::Param::log },
            { "HMF Gain", "dB", -15.0, 15.0, 0.0 },
            { "HMF Freq", "Hz", 600.0, 7000.0, 3000.0, lr::Param::log },
            { "HMF Q", "", 0.5, 2.5, 1.0, lr::Param::log },
            { "HF Gain", "dB", -15.0, 15.0, 0.0 },
            { "HF Freq", "Hz", 1500.0, 16000.0, 8000.0, lr::Param::log },
            { "HF Bell", "", 0, 0, 0, lr::Param::choice, { "Shelf", "Bell" } },
            { "Ratio", ":1", 1.0, 20.0, 1.0, lr::Param::log },
            { "Threshold", "dB", -30.0, 10.0, 0.0 },
            { "Release", "s", 0.1, 4.0, 0.3, lr::Param::log },
            { "Fast Attack", "", 0, 0, 0, lr::Param::choice, { "Off", "On" } },
            { "EQ", "", 0, 0, 1, lr::Param::choice, { "Out", "In" } },
            { "Output", "dB", -20.0, 20.0, 0.0 },
        };
        return t;
    }
    static std::string toText (int id, double n)
    {
        if (id == hpf && value (id, n) <= 16.5) return "Off";
        if (id == lpf && value (id, n) >= 21500.0) return "Off";
        if (id == lmfQ || id == hmfQ) return lr::fmt ("%.2f", value (id, n));
        if (id == ratio && value (id, n) <= 1.02) return "Off";
        return lr::Unit<ConsoleE>::toText (id, n);
    }

    void prepare (double r, int) { rate = r > 0 ? r : 48000.0; s.dirty = true; reset(); }
    void reset() { eq.reset(); hp.reset(); hp1.reset(); lp.reset(); env.reset(); }
    void setParam (int id, double n) { s.n[(size_t) id] = n; s.dirty = true; }

    void process (float* const* io, int channels, const float* const*, int, int n)
    {
        if (s.dirty) update();
        meters.in = lr::blockPeakDb (io, channels, n);
        for (int i = 0; i < n; ++i)
        {
            double x[2] = { io[0][i], channels > 1 ? io[1][i] : 0.0 };
            double peak = 0.0;
            for (int ch = 0; ch < channels && ch < 2; ++ch)
            {
                if (hpOn) x[ch] = hp1.hp (hp.tick (x[ch], ch), ch);
                if (lpOn) x[ch] = lp.tick (x[ch], ch);
                if (active) x[ch] = eq.tick (x[ch], ch);
                peak = std::max (peak, std::abs (x[ch]));
            }
            const double gr = compOn ? env.run (lr::reduction (lr::gainToDb (peak), thr, rat, 3.0)) : 0.0;
            const double g = outGain * lr::dbToGain (-gr);
            for (int ch = 0; ch < channels && ch < 2; ++ch)
                io[ch][i] = (float) lr::soft (x[ch] * g, 0.15);
        }
        meters.gr = (float) env.v;
        meters.out = lr::blockPeakDb (io, channels, n);
    }

    double responseDb (double f) const
    {
        double db = active ? eq.magnitudeDb (f, rate) : 0.0;
        if (hpOn) db += hp.magnitudeDb (f, rate) + 10.0 * std::log10 (1.0 / (1.0 + (hpHz * hpHz) / (f * f)));
        if (lpOn) db += lp.magnitudeDb (f, rate);
        return db;
    }
    lr::Meters meters;

private:
    void update()
    {
        hpHz = s.v (hpf);
        hpOn = hpHz > 16.5;
        if (hpOn) { hp.set (true, rate, hpHz, 2); hp1.setLowPass (hpHz, rate); }
        const double lpHz = s.v (lpf);
        lpOn = lpHz < 21500.0;
        lp.set (false, rate, lpHz, 2);
        const bool lfB = s.choice (lfBell) == 1, hfB = s.choice (hfBell) == 1;
        eq.set (0, lfB ? lr::Shape::peak : lr::Shape::lowShelf, rate, s.v (lfFreq), s.v (lfGain), lfB ? 0.9 : 0.7);
        eq.set (1, lr::Shape::peak, rate, s.v (lmfFreq), s.v (lmfGain), s.v (lmfQ));
        eq.set (2, lr::Shape::peak, rate, s.v (hmfFreq), s.v (hmfGain), s.v (hmfQ));
        eq.set (3, hfB ? lr::Shape::peak : lr::Shape::highShelf, rate, s.v (hfFreq), s.v (hfGain), hfB ? 0.9 : 0.7);
        active = s.choice (eqIn) == 1;
        rat = s.v (ratio);
        compOn = rat > 1.02;
        thr = s.v (threshold);
        env.set (s.choice (fastAttack) == 1 ? 0.1 : 3.0, s.v (release) * 1000.0, rate);
        outGain = lr::dbToGain (s.v (output));
        s.dirty = false;
    }

    lr::Store<ConsoleE, numIds> s;
    lr::EqChain<4> eq;
    lr::Butterworth hp, lp;
    lr::OnePole hp1;
    lr::Ballistics env;
    double rate = 48000.0, hpHz = 16, rat = 1, thr = 0, outGain = 1;
    bool hpOn = false, lpOn = false, active = true, compOn = false;
};

//==============================================================================
// LR Tube Pre: a two-stage tube preamp with its simple EQ. Drive into the first triode, Level after the
// second, low and high shelves in 3 dB steps, an input impedance switch (Low: fuller lows, softer highs)
// and polarity.
struct TubePre : lr::Unit<TubePre>
{
    enum { drive, level, lowFreq, lowGain, highFreq, highGain, impedance, polarity, numIds };
    static constexpr int numParams = numIds;
    static constexpr bool hasSidechain = false;
    static constexpr char stateTag[5] = "LRTP";
    static const std::vector<lr::Param>& table()
    {
        static const std::vector<const char*> gains { "-9", "-6", "-3", "0", "+3", "+6", "+9" };
        static const std::vector<lr::Param> t = {
            { "Drive", "dB", -10.0, 30.0, 0.0 },
            { "Level", "dB", -30.0, 10.0, 0.0 },
            { "Low Freq", "", 0, 0, 0, lr::Param::choice, { "70", "100" } },
            { "Low Gain", "", 0, 0, 3, lr::Param::choice, gains },
            { "High Freq", "", 0, 0, 1, lr::Param::choice, { "4.5k", "7k", "10k" } },
            { "High Gain", "", 0, 0, 3, lr::Param::choice, gains },
            { "Impedance", "", 0, 0, 1, lr::Param::choice, { "Low", "High" } },
            { "Polarity", "", 0, 0, 0, lr::Param::choice, { "Normal", "Reverse" } },
        };
        return t;
    }

    void prepare (double r, int) { rate = r > 0 ? r : 48000.0; s.dirty = true; reset(); }
    void reset() { eq.reset(); dc.reset(); }
    void setParam (int id, double n) { s.n[(size_t) id] = n; s.dirty = true; }

    void process (float* const* io, int channels, const float* const*, int, int n)
    {
        if (s.dirty) update();
        meters.in = lr::blockPeakDb (io, channels, n);
        for (int ch = 0; ch < channels && ch < 2; ++ch)
            for (int i = 0; i < n; ++i)
            {
                double x = lr::triode (io[ch][i] * driveGain, sat1, 0.18);
                x = eq.tick (x, ch);
                x = lr::triode (x, 0.4, 0.1);
                io[ch][i] = (float) (dc.run (x, ch) * outGain);
            }
        meters.out = lr::blockPeakDb (io, channels, n);
    }

    double responseDb (double f) const { return eq.magnitudeDb (f, rate); }
    lr::Meters meters;

private:
    void update()
    {
        static const double g[] = { -9, -6, -3, 0, 3, 6, 9 }, lows[] = { 70, 100 }, highs[] = { 4500, 7000, 10000 };
        const double d = s.v (drive);
        driveGain = lr::dbToGain (d);
        sat1 = 0.4 + std::max (0.0, d) / 30.0 * 2.0;
        outGain = lr::dbToGain (s.v (level)) * (s.choice (polarity) == 1 ? -1.0 : 1.0);
        eq.set (0, lr::Shape::lowShelf, rate, lows[s.choice (lowFreq)], g[s.choice (lowGain)], 0.7);
        eq.set (1, lr::Shape::highShelf, rate, highs[s.choice (highFreq)], g[s.choice (highGain)], 0.7);
        const bool lowZ = s.choice (impedance) == 0;
        eq.set (2, lr::Shape::peak, rate, 180.0, lowZ ? 1.0 : 0.0, 0.8);
        eq.set (3, lr::Shape::highShelf, rate, 9000.0, lowZ ? -1.5 : 0.0, 0.7);
        dc.set (rate);
        s.dirty = false;
    }

    lr::Store<TubePre, numIds> s;
    lr::EqChain<4> eq;
    lr::DcBlock dc;
    double rate = 48000.0, driveGain = 1, sat1 = 0.4, outGain = 1;
};
