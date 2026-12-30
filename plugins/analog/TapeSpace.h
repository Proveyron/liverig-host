#pragma once
// LiveRig's analog-style tape and space units: a two-track tape machine, a studio plate, a tape echo with
// its spring, and a spring reverb tank.
#include "AnalogKit.h"

//==============================================================================
// LR Tape 800: a tape machine. Record pre-emphasis, tape saturation (softer and brighter as the bias goes
// down, cleaner and darker as it goes up), playback de-emphasis, the head bump and high-frequency loss of
// each speed, wow and flutter and hiss. The wow/flutter delay adds a fixed 2 ms of latency.
struct Tape800 : lr::Unit<Tape800>
{
    enum { speed, input, output, bias, tape, wowFlutter, hiss, numIds };
    static constexpr int numParams = numIds;
    static constexpr bool hasSidechain = false;
    static constexpr char stateTag[5] = "LRT8";
    static const std::vector<lr::Param>& table()
    {
        static const std::vector<lr::Param> t = {
            { "Speed", "", 0, 0, 1, lr::Param::choice, { "7.5 ips", "15 ips", "30 ips" } },
            { "Input", "dB", -12.0, 18.0, 0.0 },
            { "Output", "dB", -18.0, 12.0, 0.0 },
            { "Bias", "", 0, 0, 1, lr::Param::choice, { "Under", "Nominal", "Over" } },
            { "Tape", "", 0, 0, 0, lr::Param::choice, { "Vintage", "Modern" } },
            { "Wow & Flutter", "", 0.0, 10.0, 2.0 },
            { "Hiss", "", 0.0, 10.0, 0.0 },
        };
        return t;
    }

    void prepare (double r, int)
    {
        rate = r > 0 ? r : 48000.0;
        for (auto& d : line) d.setMax ((int) (rate * 0.006));
        s.dirty = true;
        reset();
    }
    void reset() { pre.reset(); post.reset(); bump.reset(); loss.reset(); for (auto& d : line) d.reset(); dc.reset(); hissHp.reset(); last[0] = last[1] = 0.0; }
    void setParam (int id, double n) { s.n[(size_t) id] = n; s.dirty = true; }
    int latencySamples() const { return (int) std::round (baseDelay()); }

    void process (float* const* io, int channels, const float* const*, int, int n)
    {
        if (s.dirty) update();
        meters.in = lr::blockPeakDb (io, channels, n);
        for (int i = 0; i < n; ++i)
        {
            wowPhase += wowRate / rate;
            flutterPhase += flutterRate / rate;
            if (wowPhase > 1.0) wowPhase -= 1.0;
            if (flutterPhase > 1.0) flutterPhase -= 1.0;
            drift += (noise.next() * 0.02 - drift) * 0.0005;
            const double mod = wowDepth * (std::sin (2.0 * lr::pi * wowPhase) + drift) + flutterDepth * std::sin (2.0 * lr::pi * flutterPhase);
            for (int ch = 0; ch < channels && ch < 2; ++ch)
            {
                double x = pre.tick (io[ch][i] * inGain, ch);
                // a little memory of the last output makes the curve slightly hysteretic
                const double y = lr::soft (x - 0.08 * last[ch], drive) + 0.08 * last[ch] * 0.9;
                last[ch] = y;
                double z = loss.tick (bump.tick (post.tick (y, ch), ch), ch);
                if (hissGain > 0.0) z += hissHp.hp (noise.next() * hissGain, ch);
                line[ch].push (dc.run (z, ch));
                io[ch][i] = (float) (line[ch].read (baseDelay() + mod * rate * 0.001) * outGain);
            }
        }
        meters.out = lr::blockPeakDb (io, channels, n);
    }

    lr::Meters meters;

private:
    double baseDelay() const { return rate * 0.002; }

    void update()
    {
        const int sp = s.choice (speed), b = s.choice (bias);
        const bool vintage = s.choice (tape) == 0;
        inGain = lr::dbToGain (s.v (input));
        outGain = lr::dbToGain (s.v (output));
        drive = (vintage ? 1.6 : 1.1) * (b == 0 ? 1.25 : b == 2 ? 0.8 : 1.0);
        static const double emphHz[] = { 2000, 3000, 4000 }, bumpHz[] = { 40, 55, 90 }, bumpDb[] = { 2.5, 2.0, 1.5 }, lossHz[] = { 12000, 18000, 22000 };
        pre.c = lr::design (lr::Shape::highShelf, rate, emphHz[sp], 6.0, 0.7);
        post.c = lr::design (lr::Shape::highShelf, rate, emphHz[sp], -6.0, 0.7);
        bump.c = lr::design (lr::Shape::peak, rate, bumpHz[sp], bumpDb[sp], 1.2);
        loss.c = lr::design (lr::Shape::lowPass, rate, lossHz[sp] * (b == 0 ? 1.15 : b == 2 ? 0.8 : 1.0), 0.0, 0.6);
        const double wf = s.v (wowFlutter) / 10.0;
        wowDepth = 0.5 * wf * (sp == 0 ? 1.6 : sp == 2 ? 0.6 : 1.0);   // ms
        flutterDepth = 0.06 * wf;
        wowRate = 0.6 * (sp == 0 ? 0.5 : sp == 2 ? 2.0 : 1.0);
        flutterRate = 7.0;
        const double h = s.v (hiss);
        hissGain = h > 0.05 ? lr::dbToGain (-84.0 + h * 3.0) : 0.0;
        hissHp.setLowPass (400.0, rate);
        dc.set (rate);
        s.dirty = false;
    }

    lr::Store<Tape800, numIds> s;
    lr::Biquad pre, post, bump, loss;
    lr::Delay line[2];
    lr::DcBlock dc;
    lr::OnePole hissHp;
    lr::Noise noise;
    double rate = 48000.0, inGain = 1, outGain = 1, drive = 1.6, wowDepth = 0, flutterDepth = 0, wowRate = 0.6, flutterRate = 7;
    double wowPhase = 0, flutterPhase = 0.3, drift = 0, hissGain = 0, last[2] {};
};

//==============================================================================
// the figure-eight plate tank (Dattorro's topology), mono in, stereo out
struct PlateTank
{
    void prepare (double r)
    {
        rate = r;
        const double k = r / 29761.0;
        auto L = [k] (int n) { return std::max (1, (int) std::round (n * k)); };
        static const int diff[] = { 142, 107, 379, 277 };
        static const double diffG[] = { 0.75, 0.75, 0.625, 0.625 };
        for (int i = 0; i < 4; ++i) in[i].set (L (diff[i]), diffG[i]);
        modLen[0] = L (672); modLen[1] = L (908);
        for (int t = 0; t < 2; ++t) mod[t].setMax (modLen[t] + L (40));
        d1[0].setMax (L (4453)); d1[1].setMax (L (4217));
        ap2[0].set (L (1800), 0.5); ap2[1].set (L (2656), 0.5);
        d2[0].setMax (L (3720)); d2[1].setMax (L (3163));
        len1[0] = L (4453); len1[1] = L (4217); len2[0] = L (3720); len2[1] = L (3163);
        excursion = 16.0 * k;
        for (int i = 0; i < 7; ++i) { tapL[i] = L (tapsL[i]); tapR[i] = L (tapsR[i]); }
        predelay.setMax ((int) (r * 0.25) + 8);
        reset();
    }
    void reset()
    {
        for (auto& a : in) a.reset();
        for (int t = 0; t < 2; ++t) { mod[t].reset(); d1[t].reset(); ap2[t].reset(); d2[t].reset(); damp[t] = 0.0; }
        predelay.reset();
        bw = 0.0;
        fb[0] = fb[1] = 0.0;
    }
    void set (double decaySeconds, double dampHz, double preMs)
    {
        const double loop = (len1[0] + len1[1] + len2[0] + len2[1] + modLen[0] + modLen[1]) / rate;
        decay = std::pow (10.0, -3.0 * loop / (decayScale * std::max (0.1, decaySeconds)));
        decay = std::min (decay, 0.985);
        dampA = std::exp (-2.0 * lr::pi * dampHz / rate);
        pre = std::max (1.0, preMs * 0.001 * rate);
    }

    void tick (double x, double& outL, double& outR)
    {
        predelay.push (x);
        x = predelay.read (pre);
        bw = x * 0.9995 + bw * 0.0005;
        x = bw;
        for (auto& a : in) x = a.run (x);
        phase += 1.0 / rate;
        if (phase > 1.0) phase -= 1.0;
        for (int t = 0; t < 2; ++t)
        {
            double v = x + fb[t];
            // modulated decay diffuser (allpass with a moving length)
            const double m = modLen[t] + excursion * std::sin (2.0 * lr::pi * (phase + t * 0.25));
            const double delayed = mod[t].read (m);
            const double w = v + 0.7 * delayed;   // the decay diffusers use -0.7
            mod[t].push (w);
            v = delayed - 0.7 * w;
            d1[t].push (v);
            v = d1[t].tap (len1[t] - 1);
            damp[t] = v * (1.0 - dampA) + damp[t] * dampA;
            v = ap2[t].run (damp[t] * decay);
            d2[t].push (v);
            out[t] = d2[t].tap (len2[t] - 1) * decay;
        }
        fb[0] = out[1];   // figure eight: each half feeds the other
        fb[1] = out[0];
        // output taps (left from both halves, right likewise)
        outL = 0.6 * (d1[1].tap (tapL[0]) + d1[1].tap (tapL[1]) - ap2[1].d.tap (tapL[2]) + d2[1].tap (tapL[3]) - d1[0].tap (tapL[4]) - ap2[0].d.tap (tapL[5]) - d2[0].tap (tapL[6]));
        outR = 0.6 * (d1[0].tap (tapR[0]) + d1[0].tap (tapR[1]) - ap2[0].d.tap (tapR[2]) + d2[0].tap (tapR[3]) - d1[1].tap (tapR[4]) - ap2[1].d.tap (tapR[5]) - d2[1].tap (tapR[6]));
    }

private:
    static constexpr int tapsL[7] = { 266, 2974, 1913, 1996, 1990, 187, 1066 };
    static constexpr int tapsR[7] = { 353, 3627, 1228, 2673, 2111, 335, 121 };
    double rate = 48000.0, decayScale = 3.2, decay = 0.5, dampA = 0.3, pre = 1, bw = 0, phase = 0, excursion = 16;
    lr::Allpass in[4], ap2[2];
    lr::Delay mod[2], d1[2], d2[2], predelay;
    int modLen[2] {}, len1[2] {}, len2[2] {}, tapL[7] {}, tapR[7] {};
    double damp[2] {}, fb[2] {}, out[2] {};
};

// LR Plate 140: a studio plate. Decay 0.4-6 s, pre-delay, high-frequency damping, low cut on the send,
// width and its own wet/dry mix.
struct Plate140 : lr::Unit<Plate140>
{
    enum { decay, predelay, damping, lowCut, width, mix, numIds };
    static constexpr int numParams = numIds;
    static constexpr bool hasSidechain = false;
    static constexpr char stateTag[5] = "LRPL";
    static const std::vector<lr::Param>& table()
    {
        static const std::vector<lr::Param> t = {
            { "Decay", "s", 0.4, 6.0, 2.0, lr::Param::log },
            { "Pre-Delay", "ms", 0.0, 200.0, 20.0 },
            { "Damping", "Hz", 2000.0, 16000.0, 7000.0, lr::Param::log },
            { "Low Cut", "Hz", 20.0, 600.0, 100.0, lr::Param::log },
            { "Width", "%", 0.0, 100.0, 100.0 },
            { "Mix", "%", 0.0, 100.0, 30.0 },
        };
        return t;
    }

    void prepare (double r, int) { rate = r > 0 ? r : 48000.0; tank.prepare (rate); s.dirty = true; reset(); }
    void reset() { tank.reset(); lowCutF.reset(); }
    void setParam (int id, double n) { s.n[(size_t) id] = n; s.dirty = true; }

    void process (float* const* io, int channels, const float* const*, int, int n)
    {
        if (s.dirty) update();
        meters.in = lr::blockPeakDb (io, channels, n);
        for (int i = 0; i < n; ++i)
        {
            const double dryL = io[0][i], dryR = channels > 1 ? io[1][i] : dryL;
            const double send = lowCutF.tick (0.5 * (dryL + dryR), 0);
            double l, r;
            tank.tick (send, l, r);
            const double m = 0.5 * (l + r), sd = 0.5 * (l - r) * w;
            l = m + sd; r = m - sd;
            if (channels > 1)
            {
                io[0][i] = (float) (dryL * (1.0 - wet) + l * wet);
                io[1][i] = (float) (dryR * (1.0 - wet) + r * wet);
            }
            else
                io[0][i] = (float) (dryL * (1.0 - wet) + m * wet);
        }
        meters.out = lr::blockPeakDb (io, channels, n);
    }

    lr::Meters meters;

private:
    void update()
    {
        tank.set (s.v (decay), s.v (damping), s.v (predelay));
        lowCutF.set (true, rate, s.v (lowCut), 2);
        w = s.v (width) / 100.0;
        wet = s.v (mix) / 100.0;
        s.dirty = false;
    }

    lr::Store<Plate140, numIds> s;
    PlateTank tank;
    lr::Butterworth lowCutF;
    double rate = 48000.0, w = 1, wet = 0.3;
};

//==============================================================================
// a spring tank: per spring, a cascade of stretched allpasses (the dispersion that makes the chirp) in a
// feedback delay with damping. Mono in, stereo out (the springs spread across the field).
struct SpringEngine
{
    static constexpr int springs = 3, stages = 10;
    void prepare (double r)
    {
        rate = r;
        static const double ms[springs] = { 37.0, 41.3, 44.9 };
        for (int k = 0; k < springs; ++k) { len[k] = ms[k] * 0.001 * r; line[k].setMax ((int) len[k] + 8); }
        reset();
    }
    void reset()
    {
        for (int k = 0; k < springs; ++k) { line[k].reset(); lp[k] = 0.0; for (auto& st : ap[k]) st = {}; }
        hp.reset();
    }
    void set (double decaySeconds, double toneHz, double lowCutHz)
    {
        for (int k = 0; k < springs; ++k)
            g[k] = std::min (0.95, std::pow (10.0, -3.0 * (len[k] / rate) / std::max (0.2, decaySeconds)));
        lpA = std::exp (-2.0 * lr::pi * toneHz / rate);
        hp.set (true, rate, lowCutHz, 2);
    }
    void tick (double x, double& outL, double& outR)
    {
        x = hp.tick (x, 0);
        static const double pan[springs] = { 0.2, 0.8, 0.5 };
        outL = outR = 0.0;
        for (int k = 0; k < springs; ++k)
        {
            double v = x + line[k].tap ((int) len[k] - 1) * g[k];
            for (auto& st : ap[k])   // H(z) = (a + z^-2) / (1 + a z^-2)
            {
                const double y = a * v + st.x2 - a * st.y2;
                st.x2 = st.x1; st.x1 = v; st.y2 = st.y1; st.y1 = y;
                v = y;
            }
            lp[k] = v * (1.0 - lpA) + lp[k] * lpA;
            line[k].push (lp[k]);
            outL += lp[k] * (1.0 - pan[k]);
            outR += lp[k] * pan[k];
        }
    }

private:
    struct Stage { double x1 = 0, x2 = 0, y1 = 0, y2 = 0; };
    double rate = 48000.0, a = 0.62, lpA = 0.5, len[springs] {}, g[springs] {}, lp[springs] {};
    Stage ap[springs][stages] {};
    lr::Delay line[springs];
    lr::Butterworth hp;
};

// LR Spring Tank: a spring reverb. Dwell drives the tank's input, Decay, Tone (high damping), Low Cut and
// its own mix.
struct SpringTank : lr::Unit<SpringTank>
{
    enum { dwell, decay, tone, lowCut, mix, numIds };
    static constexpr int numParams = numIds;
    static constexpr bool hasSidechain = false;
    static constexpr char stateTag[5] = "LRSP";
    static const std::vector<lr::Param>& table()
    {
        static const std::vector<lr::Param> t = {
            { "Dwell", "", 0.0, 10.0, 5.0 },
            { "Decay", "s", 1.0, 5.0, 2.5, lr::Param::log },
            { "Tone", "Hz", 1500.0, 8000.0, 4000.0, lr::Param::log },
            { "Low Cut", "Hz", 50.0, 800.0, 150.0, lr::Param::log },
            { "Mix", "%", 0.0, 100.0, 35.0 },
        };
        return t;
    }

    void prepare (double r, int) { rate = r > 0 ? r : 48000.0; engine.prepare (rate); s.dirty = true; reset(); }
    void reset() { engine.reset(); }
    void setParam (int id, double n) { s.n[(size_t) id] = n; s.dirty = true; }

    void process (float* const* io, int channels, const float* const*, int, int n)
    {
        if (s.dirty) update();
        meters.in = lr::blockPeakDb (io, channels, n);
        for (int i = 0; i < n; ++i)
        {
            const double dryL = io[0][i], dryR = channels > 1 ? io[1][i] : dryL;
            double l, r;
            engine.tick (lr::soft (0.5 * (dryL + dryR) * dwellGain, 1.0) * 0.5, l, r);
            io[0][i] = (float) (dryL * (1.0 - wet) + (channels > 1 ? l : 0.5 * (l + r)) * wet);
            if (channels > 1) io[1][i] = (float) (dryR * (1.0 - wet) + r * wet);
        }
        meters.out = lr::blockPeakDb (io, channels, n);
    }

    lr::Meters meters;

private:
    void update()
    {
        dwellGain = lr::dbToGain (s.v (dwell) * 2.4 - 12.0);
        engine.set (s.v (decay), s.v (tone), s.v (lowCut));
        wet = s.v (mix) / 100.0;
        s.dirty = false;
    }

    lr::Store<SpringTank, numIds> s;
    SpringEngine engine;
    double rate = 48000.0, dwellGain = 1, wet = 0.35;
};

//==============================================================================
// LR Space Tape Echo: a tape echo with three playback heads and a spring. The mode selector picks the
// heads (1-4 echo only, 5-11 echo and reverb, 12 reverb only), Repeat Rate the tape speed (head 1 at
// 60-180 ms, heads 2 and 3 at twice and three times that), Intensity the feedback (past 7 it runs away
// into tape saturation), Bass/Treble the tone of the repeats, then echo and reverb volumes. The dry signal
// passes at unity, as on the original.
struct SpaceEcho : lr::Unit<SpaceEcho>
{
    enum { mode, repeatRate, intensity, bass, treble, echoVolume, reverbVolume, wow, inputVolume, numIds };
    static constexpr int numParams = numIds;
    static constexpr bool hasSidechain = false;
    static constexpr char stateTag[5] = "LRSE";
    static const std::vector<lr::Param>& table()
    {
        static const std::vector<lr::Param> t = {
            { "Mode", "", 0, 0, 3, lr::Param::choice, { "1", "2", "3", "4", "5", "6", "7", "8", "9", "10", "11", "12" } },
            { "Repeat Rate", "", 0.0, 10.0, 5.0 },
            { "Intensity", "", 0.0, 10.0, 4.0 },
            { "Bass", "", -5.0, 5.0, 0.0 },
            { "Treble", "", -5.0, 5.0, 0.0 },
            { "Echo Volume", "", 0.0, 10.0, 5.0 },
            { "Reverb Volume", "", 0.0, 10.0, 3.0 },
            { "Wow", "", 0.0, 10.0, 3.0 },
            { "Input Volume", "dB", -12.0, 12.0, 0.0 },
        };
        return t;
    }

    void prepare (double r, int)
    {
        rate = r > 0 ? r : 48000.0;
        tape.setMax ((int) (rate * 0.6) + 16);
        spring.prepare (rate);
        s.dirty = true;
        reset();
    }
    void reset() { tape.reset(); spring.reset(); tone.reset(); toneHi.reset(); fbFilter.reset(); fbLp.reset(); curT = targetT; }
    void setParam (int id, double n) { s.n[(size_t) id] = n; s.dirty = true; }

    void process (float* const* io, int channels, const float* const*, int, int n)
    {
        if (s.dirty) update();
        meters.in = lr::blockPeakDb (io, channels, n);
        const double glide = std::exp (-1.0 / (0.15 * rate));   // the tape motor takes a moment to change speed
        for (int i = 0; i < n; ++i)
        {
            const double dryL = io[0][i], dryR = channels > 1 ? io[1][i] : dryL;
            const double in = 0.5 * (dryL + dryR) * inGain;
            curT = targetT + glide * (curT - targetT);
            phase += 0.5 / rate;
            if (phase > 1.0) phase -= 1.0;
            const double wobble = 1.0 + wowAmount * (0.6 * std::sin (2.0 * lr::pi * phase) + 0.4 * std::sin (2.0 * lr::pi * phase * 13.7));
            double echo = 0.0;
            for (int h = 0; h < 3; ++h)
                if (heads[h]) echo += tape.read (std::max (2.0, curT * (h + 1) * wobble));
            // the repeats go back onto the tape through the tone and the tape's saturation
            double fb = fbLp.lp (fbFilter.tick (echo, 0), 0);
            tape.push (lr::soft (in + fb * feedback, 1.4));
            echo = toneHi.tick (tone.tick (echo, 0), 0);
            double rl = 0.0, rr = 0.0;
            if (reverbOn) spring.tick (in * 0.5 + echo * 0.3, rl, rr);
            const double wetL = echo * echoGain + rl * reverbGain, wetR = echo * echoGain + rr * reverbGain;
            io[0][i] = (float) (dryL + wetL);
            if (channels > 1) io[1][i] = (float) (dryR + wetR);
        }
        meters.out = lr::blockPeakDb (io, channels, n);
    }

    lr::Meters meters;

private:
    void update()
    {
        // heads (1, 2, 3) and the spring for each of the 12 modes
        static const bool table_[12][4] = {
            { 1, 0, 0, 0 }, { 0, 1, 0, 0 }, { 0, 0, 1, 0 }, { 0, 1, 1, 0 },
            { 1, 0, 0, 1 }, { 0, 1, 0, 1 }, { 0, 0, 1, 1 }, { 1, 1, 0, 1 }, { 0, 1, 1, 1 }, { 1, 0, 1, 1 }, { 1, 1, 1, 1 },
            { 0, 0, 0, 1 } };
        const int m = s.choice (mode);
        for (int h = 0; h < 3; ++h) heads[h] = table_[m][h];
        reverbOn = table_[m][3];
        targetT = rate * 0.001 * (180.0 - s.v (repeatRate) * 12.0);   // rate 0 = 180 ms, 10 = 60 ms
        if (curT <= 0.0) curT = targetT;
        feedback = s.v (intensity) * 0.115;   // past ~8.7 the loop gain passes 1 and saturates
        echoGain = s.v (echoVolume) / 10.0;
        reverbGain = s.v (reverbVolume) / 10.0 * 1.5;
        wowAmount = s.v (wow) / 10.0 * 0.004;
        inGain = lr::dbToGain (s.v (inputVolume));
        tone.c = lr::design (lr::Shape::lowShelf, rate, 250.0, s.v (bass) * 2.0, 0.7);
        toneHi.c = lr::design (lr::Shape::highShelf, rate, 3000.0, s.v (treble) * 2.0, 0.7);
        fbFilter.c = lr::design (lr::Shape::highPass, rate, 120.0, 0.0, 0.7);
        fbLp.setLowPass (4500.0 * std::pow (2.0, s.v (treble) / 5.0), rate);
        spring.set (2.0, 3500.0, 200.0);
        s.dirty = false;
    }

    lr::Store<SpaceEcho, numIds> s;
    lr::Delay tape;
    SpringEngine spring;
    lr::Biquad tone, toneHi, fbFilter;
    lr::OnePole fbLp;
    double rate = 48000.0, targetT = 0, curT = 0, feedback = 0.4, echoGain = 0.5, reverbGain = 0.3, wowAmount = 0, inGain = 1, phase = 0;
    bool heads[3] { false, true, true }, reverbOn = false;
};
