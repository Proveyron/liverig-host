#pragma once
// LiveRig's classic reverbs: ten units inspired by famous studio reverberators (digital halls and rooms of the
// 70s-2000s, a gated/non-linear unit and a real echo chamber). They share one engine: an 8-line feedback delay
// network (Hadamard mixing, per-line bass/mid decay with a crossover, treble damping, modulated delays) fed
// through input diffusion, with early reflections, pre-delay and, for the vintage units, converter grit.
// The gated and reverse programs use a tap cloud instead (dense taps under an envelope).
#include "AnalogKit.h"

namespace lr
{
struct ReverbSettings
{
    double rt = 2.0;            // mid decay time (s)
    double lowMult = 1.0;       // bass decay = rt * lowMult
    double crossover = 500.0;   // between bass and mid decay (Hz)
    double damp = 8000.0;       // treble damping in the loop (Hz)
    double size = 1.0;          // delay lengths x (0.3 small room .. 2.5 huge hall)
    double diffusion = 0.7;     // 0..1
    double modDepth = 0.3;      // ms
    double modRate = 0.7;       // Hz
    double predelay = 20.0;     // ms
    double lowCut = 20.0;       // Hz, on the send
    double highCut = 16000.0;   // Hz, on the send (bandwidth)
    double early = 0.5;         // early reflections level
    double late = 1.0;          // reverb tail level
    double erSize = 1.0;        // early pattern spread
    double width = 1.0;         // 0 mono .. 1 full
    int lofiBits = 0;           // converter grit: 0 = clean, else bits of the wet signal
    double lofiRate = 0.0;      // and its sample rate (Hz), 0 = full
    bool freeze = false;        // infinite hold, no new input
    int cloud = 0;              // 0 = network; 1 = gated (flat); 2 = reverse (rising); 3 = falling
    double cloudMs = 300.0;     // tap cloud length
};

class ReverbEngine
{
public:
    static constexpr int N = 8;

    void prepare (double r)
    {
        rate = r;
        for (auto& d : lines) d.setMax ((int) (r * 0.25 * 2.6) + 64);
        pre.setMax ((int) (r * 0.52) + 8);
        cloudLine.setMax ((int) (r * 1.1) + 8);
        static const double apMs[2][4] = { { 4.71, 3.59, 12.73, 9.31 }, { 5.13, 3.31, 11.87, 8.69 } };
        for (int c = 0; c < 2; ++c)
            for (int k = 0; k < 4; ++k)
                diff[c][k].set ((int) (apMs[c][k] * 0.001 * r), 0.6);
        for (int c = 0; c < 2; ++c)
            for (int k = 0; k < 2; ++k)
                cloudDiff[c][k].set ((int) (apMs[c][k + 2] * 0.0007 * r), 0.6);
        reset();
    }

    void reset()
    {
        for (auto& d : lines) d.reset();
        pre.reset();
        cloudLine.reset();
        for (auto& c : diff) for (auto& a : c) a.reset();
        for (auto& c : cloudDiff) for (auto& a : c) a.reset();
        for (auto& v : lowState) v = 0.0;
        for (auto& v : dampState) v = 0.0;
        inHp.reset(); inLp.reset();
        holdL = holdR = 0.0;
        holdCount = 0.0;
    }

    void set (const ReverbSettings& s)
    {
        st = s;
        static const double baseMs[N] = { 31.13, 37.33, 41.91, 47.53, 53.87, 59.29, 67.73, 73.09 };
        const double rt = std::max (0.1, s.rt), lowRt = std::max (0.1, s.rt * s.lowMult);
        for (int i = 0; i < N; ++i)
        {
            len[i] = std::max (8.0, baseMs[i] * std::clamp (s.size, 0.2, 2.6) * 0.001 * rate);
            const double sec = len[i] / rate;
            gMid[i] = s.freeze ? 1.0 : std::min (0.9995, std::pow (10.0, -3.0 * sec / rt));
            gLow[i] = s.freeze ? 1.0 : std::min (0.9995, std::pow (10.0, -3.0 * sec / lowRt));
            phase[i] = (double) i / N;
        }
        xoverA = std::exp (-2.0 * pi * std::clamp (s.crossover, 40.0, 4000.0) / rate);
        dampA = s.freeze ? 0.0 : std::exp (-2.0 * pi * std::clamp (s.damp, 500.0, rate * 0.45) / rate);
        const double g = std::clamp (s.diffusion, 0.0, 1.0) * 0.72;
        for (auto& c : diff) for (auto& a : c) a.g = g;
        inHp.set (true, rate, std::max (20.0, s.lowCut), 2);
        inLp.set (false, rate, std::min (rate * 0.45, s.highCut), 2);
        preSamples = std::max (1.0, s.predelay * 0.001 * rate);
        modSamples = s.modDepth * 0.001 * rate;
        static const double erMs[12] = { 7.1, 11.3, 14.9, 19.7, 23.3, 29.9, 33.7, 41.3, 47.9, 53.1, 61.7, 71.9 };
        for (int k = 0; k < 12; ++k) erTap[k] = std::max (1.0, erMs[k] * s.erSize * 0.001 * rate);
        // the tap cloud: 48 taps spread over its length, under its envelope
        const double cl = std::clamp (s.cloudMs, 20.0, 1000.0) * 0.001 * rate;
        uint32_t seed = 12345;
        for (int k = 0; k < 48; ++k)
        {
            seed = seed * 1664525u + 1013904223u;
            const double t = ((double) k + (double) (seed >> 8) / 16777216.0) / 48.0;   // 0..1, jittered
            cloudTap[k] = std::max (1.0, t * cl);
            const double env = s.cloud == 2 ? t : (s.cloud == 3 ? 1.0 - t : 1.0);
            cloudGain[k] = env * (k % 2 == 0 ? 1.0 : -1.0) / std::sqrt (48.0) * 1.6;
        }
        holdStep = s.lofiRate > 0.0 ? std::min (1.0, s.lofiRate / rate) : 1.0;
        quant = s.lofiBits > 0 ? std::pow (2.0, s.lofiBits - 1) : 0.0;
    }

    void tick (double inL, double inR, double& outL, double& outR)
    {
        // the send: band-limited, then pre-delay
        double sendL = st.freeze ? 0.0 : inLp.tick (inHp.tick (inL, 0), 0);
        double sendR = st.freeze ? 0.0 : inLp.tick (inHp.tick (inR, 1), 1);
        pre.push (0.5 * (sendL + sendR));
        const double mono = pre.read (preSamples);

        // early reflections from the pre-delayed send
        double erL = 0.0, erR = 0.0, g = 1.0;
        for (int k = 0; k < 12; ++k)
        {
            const double v = pre.read (preSamples + erTap[k]) * g;
            (k % 2 == 0 ? erL : erR) += v;
            (k % 2 == 0 ? erR : erL) += v * 0.35;
            g *= 0.86;
        }
        erL *= 0.8 * st.early;
        erR *= 0.8 * st.early;

        double lateL = 0.0, lateR = 0.0;
        if (st.cloud > 0)
        {
            cloudLine.push (mono);
            for (int k = 0; k < 48; ++k)
            {
                const double v = cloudLine.read (cloudTap[k]) * cloudGain[k];
                (k % 2 == 0 ? lateL : lateR) += v;
            }
            for (auto& a : cloudDiff[0]) lateL = a.run (lateL);
            for (auto& a : cloudDiff[1]) lateR = a.run (lateR);
        }
        else
        {
            // diffusion, then into the network: left feeds the even lines, right the odd ones
            const double dl = pre.read (preSamples + 0.0) , dr = mono;
            double a = dl, b = dr;
            for (auto& ap : diff[0]) a = ap.run (a);
            for (auto& ap : diff[1]) b = ap.run (b);
            double y[N];
            for (int i = 0; i < N; ++i)
            {
                phase[i] += st.modRate * (0.7 + 0.08 * i) / rate;
                if (phase[i] >= 1.0) phase[i] -= 1.0;
                const double d = len[i] + modSamples * std::sin (2.0 * pi * phase[i]);
                double v = lines[i].read (std::max (2.0, d));
                // bass/mid decay around the crossover, then treble damping
                lowState[i] = v + xoverA * (lowState[i] - v);
                v = lowState[i] * gLow[i] + (v - lowState[i]) * gMid[i];
                dampState[i] = v + dampA * (dampState[i] - v);
                y[i] = dampState[i];
            }
            lateL = (y[0] - y[2] + y[4] - y[6]) * 0.9;
            lateR = (y[1] - y[3] + y[5] - y[7]) * 0.9;
            // Hadamard mixing (fast Walsh-Hadamard, normalised)
            for (int h = 1; h < N; h <<= 1)
                for (int i = 0; i < N; i += h << 1)
                    for (int j = i; j < i + h; ++j)
                    {
                        const double p = y[j], q = y[j + h];
                        y[j] = p + q;
                        y[j + h] = p - q;
                    }
            const double norm = 1.0 / std::sqrt ((double) N);
            for (int i = 0; i < N; ++i)
                lines[i].push (y[i] * norm + (i % 2 == 0 ? a : b) * 0.5);
        }
        lateL *= st.late;
        lateR *= st.late;

        double wl = erL + lateL, wr = erR + lateR;
        const double m = 0.5 * (wl + wr), s = 0.5 * (wl - wr) * st.width;
        wl = m + s;
        wr = m - s;
        // converter grit of the vintage units: sample-and-hold at their rate, fewer bits
        if (holdStep < 1.0)
        {
            holdCount += holdStep;
            if (holdCount >= 1.0) { holdCount -= 1.0; holdL = wl; holdR = wr; }
            wl = holdL;
            wr = holdR;
        }
        if (quant > 0.0)
        {
            wl = std::round (wl * quant) / quant;
            wr = std::round (wr * quant) / quant;
        }
        outL = wl;
        outR = wr;
    }

private:
    double rate = 48000.0;
    ReverbSettings st;
    Delay lines[N], pre, cloudLine;
    Allpass diff[2][4], cloudDiff[2][2];
    Butterworth inHp, inLp;
    double len[N] {}, gMid[N] {}, gLow[N] {}, phase[N] {}, lowState[N] {}, dampState[N] {};
    double xoverA = 0, dampA = 0, preSamples = 1, modSamples = 0, erTap[12] {}, cloudTap[48] {}, cloudGain[48] {};
    double holdStep = 1, holdCount = 0, holdL = 0, holdR = 0, quant = 0;
};

// the part every reverb unit shares: settings from its controls, the engine, dry/wet
template <class Derived, int NumParams>
struct ReverbUnit : Unit<Derived>
{
    static constexpr int numParams = NumParams;
    static constexpr bool hasSidechain = false;

    void prepare (double r, int) { rate = r > 0 ? r : 48000.0; engine.prepare (rate); s.dirty = true; reset(); }
    void reset() { engine.reset(); drive.reset(); }
    void setParam (int id, double n) { s.n[(size_t) id] = n; s.dirty = true; }

    void process (float* const* io, int channels, const float* const*, int, int n)
    {
        if (s.dirty)
        {
            ReverbSettings rs;
            static_cast<Derived*> (this)->settings (rs);
            engine.set (rs);
            s.dirty = false;
        }
        meters.in = blockPeakDb (io, channels, n);
        // balance like the hardware's: the dry stays at full up to 50 %, the reverb comes up to full by 50 %
        const double m = static_cast<Derived*> (this)->wetMix();
        const double wet = std::min (1.0, 2.0 * m), dry = std::min (1.0, 2.0 * (1.0 - m));
        const double sendDrive = static_cast<Derived*> (this)->sendDrive();
        for (int i = 0; i < n; ++i)
        {
            const double l = io[0][i], r = channels > 1 ? io[1][i] : l;
            double sl = l, sr = r;
            if (sendDrive > 0.0) { sl = drive.run (triode (sl, sendDrive), 0); sr = drive.run (triode (sr, sendDrive), 1); }
            double wl, wr;
            engine.tick (sl, sr, wl, wr);
            io[0][i] = (float) (l * dry + wl * wet);
            if (channels > 1) io[1][i] = (float) (r * dry + wr * wet);
            else io[0][i] = (float) (l * dry + 0.5 * (wl + wr) * wet);
        }
        meters.out = blockPeakDb (io, channels, n);
    }

    double sendDrive() const { return 0.0; }
    Meters meters;

protected:
    Store<Derived, NumParams> s;
    ReverbEngine engine;
    DcBlock drive;
    double rate = 48000.0;
};
}

//==============================================================================
// LR Hall 480: the classic large-frame digital hall (random hall and friends), controlled as from its remote:
// decay, size, pre-delay, diffusion, bass multiply with its crossover, treble decay, spin and wander.
struct Hall480 : lr::ReverbUnit<Hall480, 11>
{
    enum { program, decay, size, predelay, diffusion, bassMult, crossover, trebleDecay, spin, wander, mix };
    static constexpr char stateTag[5] = "LRH4";
    static const std::vector<lr::Param>& table()
    {
        static const std::vector<lr::Param> t = {
            { "Program", "", 0, 0, 0, lr::Param::choice, { "Random Hall", "Concert Hall", "Small Hall", "Room", "Plate" } },
            { "Decay", "s", 0.3, 15.0, 2.4, lr::Param::log },
            { "Size", "", 10.0, 80.0, 38.0 },
            { "Pre-Delay", "ms", 0.0, 250.0, 18.0 },
            { "Diffusion", "", 0.0, 100.0, 80.0 },
            { "Bass Mult", "", 0.2, 4.0, 1.2, lr::Param::log },
            { "Crossover", "Hz", 100.0, 2000.0, 600.0, lr::Param::log },
            { "Treble Decay", "Hz", 1000.0, 20000.0, 7000.0, lr::Param::log },
            { "Spin", "", 0.0, 100.0, 40.0 },
            { "Wander", "", 0.0, 100.0, 30.0 },
            { "Mix", "%", 0.0, 100.0, 25.0 },
        };
        return t;
    }
    static std::string toText (int id, double n)
    {
        if (id == size) return lr::fmt ("%.0f m", value (id, n));
        if (id == bassMult) return lr::fmt ("%.2fx", value (id, n));
        return lr::Unit<Hall480>::toText (id, n);
    }
    void settings (lr::ReverbSettings& r) const
    {
        static const double sz[] = { 1.0, 1.1, 0.75, 0.5, 0.7 }, er[] = { 0.35, 0.55, 0.45, 0.7, 0.0 };
        const int p = s.choice (program);
        r.rt = s.v (decay);
        r.size = sz[p] * s.v (size) / 38.0;
        r.predelay = s.v (predelay);
        r.diffusion = p == 4 ? 0.95 : s.v (diffusion) / 100.0;
        r.lowMult = s.v (bassMult);
        r.crossover = s.v (crossover);
        r.damp = s.v (trebleDecay);
        r.modRate = 0.2 + s.v (spin) / 100.0 * 2.0;
        r.modDepth = s.v (wander) / 100.0 * (p == 0 ? 0.9 : 0.5);
        r.early = er[p];
        r.erSize = sz[p];
    }
    double wetMix() const { return s.v (mix) / 100.0; }
};

// LR Vintage 224: the first-generation digital hall/plate/chamber, its separate bass and mid decays, depth,
// treble decay and chorus, with its narrower bandwidth and converter grit.
struct Vintage224 : lr::ReverbUnit<Vintage224, 10>
{
    enum { program, bassDecay, midDecay, crossover, trebleDecay, depth, predelay, diffusion, chorus, mix };
    static constexpr char stateTag[5] = "LR22";
    static const std::vector<lr::Param>& table()
    {
        static const std::vector<lr::Param> t = {
            { "Program", "", 0, 0, 0, lr::Param::choice, { "Concert Hall", "Small Hall", "Plate", "Chamber", "Room" } },
            { "Bass Decay", "s", 0.3, 15.0, 2.8, lr::Param::log },
            { "Mid Decay", "s", 0.3, 15.0, 2.2, lr::Param::log },
            { "Crossover", "Hz", 200.0, 2000.0, 550.0, lr::Param::log },
            { "Treble Decay", "Hz", 1500.0, 12000.0, 5500.0, lr::Param::log },
            { "Depth", "", 0.0, 100.0, 60.0 },
            { "Pre-Delay", "ms", 0.0, 200.0, 12.0 },
            { "Diffusion", "", 0.0, 100.0, 70.0 },
            { "Chorus", "", 0.0, 100.0, 35.0 },
            { "Mix", "%", 0.0, 100.0, 25.0 },
        };
        return t;
    }
    void settings (lr::ReverbSettings& r) const
    {
        static const double sz[] = { 1.2, 0.8, 0.65, 0.7, 0.45 };
        const int p = s.choice (program);
        r.rt = s.v (midDecay);
        r.lowMult = s.v (bassDecay) / s.v (midDecay);
        r.crossover = s.v (crossover);
        r.damp = s.v (trebleDecay);
        r.size = sz[p] * (0.5 + s.v (depth) / 100.0);
        r.predelay = s.v (predelay);
        r.diffusion = p == 2 ? 0.9 : s.v (diffusion) / 100.0;
        r.modDepth = s.v (chorus) / 100.0 * 0.8;
        r.modRate = 0.6;
        r.highCut = 10000.0;    // its bandwidth
        r.lofiBits = 14;
        r.lofiRate = 20000.0;
        r.early = p >= 3 ? 0.5 : 0.25;
    }
    double wetMix() const { return s.v (mix) / 100.0; }
};

// LR Digital 250: the first studio digital reverberator, famous for its levers: reverb time, bass and treble
// decay factors, pre-delay, and its Space program; dense and dark, with its converters' character.
struct Digital250 : lr::ReverbUnit<Digital250, 6>
{
    enum { program, reverbTime, lowFactor, highFactor, predelay, mix };
    static constexpr char stateTag[5] = "LR25";
    static const std::vector<lr::Param>& table()
    {
        static const std::vector<lr::Param> t = {
            { "Program", "", 0, 0, 0, lr::Param::choice, { "Reverb", "Space" } },
            { "Reverb Time", "s", 0.4, 4.5, 2.0 },
            { "Low Factor", "", 0.5, 2.0, 1.0, lr::Param::log },
            { "High Factor", "", 0.25, 1.0, 0.6 },
            { "Pre-Delay", "ms", 0.0, 160.0, 20.0 },
            { "Mix", "%", 0.0, 100.0, 25.0 },
        };
        return t;
    }
    static std::string toText (int id, double n)
    {
        if (id == lowFactor || id == highFactor) return lr::fmt ("%.2fx", value (id, n));
        return lr::Unit<Digital250>::toText (id, n);
    }
    void settings (lr::ReverbSettings& r) const
    {
        const bool space = s.choice (program) == 1;
        r.rt = s.v (reverbTime) * (space ? 1.6 : 1.0);
        r.lowMult = s.v (lowFactor);
        r.damp = 2000.0 + 10000.0 * s.v (highFactor);
        r.size = space ? 1.5 : 1.0;
        r.predelay = s.v (predelay);
        r.diffusion = 0.9;
        r.modDepth = 0.15;
        r.highCut = 12000.0;
        r.lofiBits = 12;
        r.lofiRate = 24000.0;
        r.early = 0.2;
    }
    double wetMix() const { return s.v (mix) / 100.0; }
};

// LR NonLin 16: the 80s rack reverb of the gated drum sound: ambience, room and hall, plus the non-linear
// (gated) and reverse programs, whose Decay is the length of the burst.
struct NonLin16 : lr::ReverbUnit<NonLin16, 6>
{
    enum { program, decay, predelay, damping, width, mix };
    static constexpr char stateTag[5] = "LRNL";
    static const std::vector<lr::Param>& table()
    {
        static const std::vector<lr::Param> t = {
            { "Program", "", 0, 0, 3, lr::Param::choice, { "Ambience", "Room", "Hall", "NonLin", "Reverse" } },
            { "Decay", "s", 0.1, 10.0, 0.35, lr::Param::log },
            { "Pre-Delay", "ms", 0.0, 300.0, 0.0 },
            { "HF Damping", "Hz", 2000.0, 16000.0, 9000.0, lr::Param::log },
            { "Width", "%", 0.0, 100.0, 100.0 },
            { "Mix", "%", 0.0, 100.0, 25.0 },
        };
        return t;
    }
    void settings (lr::ReverbSettings& r) const
    {
        static const double sz[] = { 0.35, 0.6, 1.3, 1.0, 1.0 };
        const int p = s.choice (program);
        r.rt = s.v (decay);
        r.size = sz[p];
        r.predelay = s.v (predelay);
        r.damp = s.v (damping);
        r.highCut = s.v (damping);
        r.width = s.v (width) / 100.0;
        r.modDepth = 0.2;
        r.early = p == 0 ? 0.8 : 0.3;
        r.cloud = p == 3 ? 1 : (p == 4 ? 2 : 0);
        r.cloudMs = std::min (1000.0, s.v (decay) * 1000.0);
        r.lofiBits = 16;
    }
    double wetMix() const { return s.v (mix) / 100.0; }
};

// LR Room 2016: the dense stereo room of a classic effects processor: size, decay, position (from the front of
// the room to the back), diffusion, high and low cut.
struct Room2016 : lr::ReverbUnit<Room2016, 9>
{
    enum { program, size, decay, position, diffusion, hfCut, lowCut, predelay, mix };
    static constexpr char stateTag[5] = "LR20";
    static const std::vector<lr::Param>& table()
    {
        static const std::vector<lr::Param> t = {
            { "Program", "", 0, 0, 0, lr::Param::choice, { "Stereo Room", "Room", "Hi-Density Plate" } },
            { "Size", "", 0.0, 100.0, 50.0 },
            { "Decay", "s", 0.2, 10.0, 1.4, lr::Param::log },
            { "Position", "", 0.0, 100.0, 50.0 },
            { "Diffusion", "", 0.0, 100.0, 85.0 },
            { "HF Cut", "Hz", 1000.0, 20000.0, 9000.0, lr::Param::log },
            { "Low Cut", "Hz", 20.0, 500.0, 60.0, lr::Param::log },
            { "Pre-Delay", "ms", 0.0, 200.0, 8.0 },
            { "Mix", "%", 0.0, 100.0, 25.0 },
        };
        return t;
    }
    void settings (lr::ReverbSettings& r) const
    {
        const int p = s.choice (program);
        const double pos = s.v (position) / 100.0;   // front = more early, less tail; rear = the opposite
        r.rt = s.v (decay);
        r.size = (p == 2 ? 0.7 : 0.35) + s.v (size) / 100.0 * 0.9;
        r.predelay = s.v (predelay) + pos * 15.0;
        r.diffusion = p == 2 ? 0.95 : s.v (diffusion) / 100.0;
        r.damp = s.v (hfCut);
        r.highCut = s.v (hfCut);
        r.lowCut = s.v (lowCut);
        r.early = (1.0 - pos) * 0.9 * (p == 2 ? 0.2 : 1.0);
        r.late = 0.6 + 0.6 * pos;
        r.erSize = 0.6 + s.v (size) / 100.0;
        r.modDepth = 0.15;
        r.width = p == 1 ? 0.7 : 1.0;
    }
    double wetMix() const { return s.v (mix) / 100.0; }
};

// LR Room Sim QR: the classic room simulator: room volume from a closet to a cathedral, decay with a bass
// factor, high damping, separate early and reverb levels and the famous Freeze. No modulation: very static.
struct RoomSimQR : lr::ReverbUnit<RoomSimQR, 9>
{
    enum { roomSize, decay, lowRt, damping, predelay, earlyLevel, reverbLevel, freeze, mix };
    static constexpr char stateTag[5] = "LRQR";
    static const std::vector<lr::Param>& table()
    {
        static const std::vector<lr::Param> t = {
            { "Room Size", "", 10.0, 1000000.0, 3000.0, lr::Param::log },
            { "Decay", "s", 0.1, 30.0, 2.5, lr::Param::log },
            { "Low RT", "", 0.5, 2.0, 1.1, lr::Param::log },
            { "High Damping", "Hz", 1000.0, 16000.0, 6000.0, lr::Param::log },
            { "Pre-Delay", "ms", 0.0, 300.0, 15.0 },
            { "Early Level", "dB", -30.0, 6.0, -6.0 },
            { "Reverb Level", "dB", -30.0, 6.0, 0.0 },
            { "Freeze", "", 0, 0, 0, lr::Param::choice, { "Off", "On" } },
            { "Mix", "%", 0.0, 100.0, 25.0 },
        };
        return t;
    }
    static std::string toText (int id, double n)
    {
        if (id == roomSize) { const double v = value (id, n); return v >= 10000.0 ? lr::fmt ("%.0fk m3", v / 1000.0) : lr::fmt ("%.0f m3", v); }
        if (id == lowRt) return lr::fmt ("%.2fx", value (id, n));
        return lr::Unit<RoomSimQR>::toText (id, n);
    }
    void settings (lr::ReverbSettings& r) const
    {
        r.size = std::clamp (std::cbrt (s.v (roomSize)) / 14.0, 0.2, 2.6);   // 3000 m3 = about 1
        r.rt = s.v (decay);
        r.lowMult = s.v (lowRt);
        r.damp = s.v (damping);
        r.predelay = s.v (predelay);
        r.early = lr::dbToGain (s.v (earlyLevel)) * 0.9;
        r.late = lr::dbToGain (s.v (reverbLevel));
        r.erSize = r.size;
        r.diffusion = 0.85;
        r.modDepth = 0.0;
        r.freeze = s.choice (freeze) == 1;
    }
    double wetMix() const { return s.v (mix) / 100.0; }
};

// LR Rev 7: the 80s digital reverb of the classic programs: reverb time, high ratio, early/reverb balance,
// diffusion, and its high- and low-pass filters.
struct Rev7 : lr::ReverbUnit<Rev7, 9>
{
    enum { program, revTime, highRatio, predelay, balance, diffusion, lpf, hpf, mix };
    static constexpr char stateTag[5] = "LRR7";
    static const std::vector<lr::Param>& table()
    {
        static const std::vector<lr::Param> t = {
            { "Program", "", 0, 0, 0, lr::Param::choice, { "Hall", "Room", "Vocal", "Plate" } },
            { "Rev Time", "s", 0.3, 30.0, 2.6, lr::Param::log },
            { "High Ratio", "", 0.1, 1.0, 0.6 },
            { "Pre-Delay", "ms", 0.0, 200.0, 20.0 },
            { "ER/Rev", "", 0.0, 100.0, 60.0 },
            { "Diffusion", "", 0.0, 10.0, 8.0 },
            { "LPF", "Hz", 1000.0, 16000.0, 12000.0, lr::Param::log },
            { "HPF", "Hz", 20.0, 1000.0, 32.0, lr::Param::log },
            { "Mix", "%", 0.0, 100.0, 25.0 },
        };
        return t;
    }
    void settings (lr::ReverbSettings& r) const
    {
        static const double sz[] = { 1.3, 0.55, 0.85, 0.75 };
        const int p = s.choice (program);
        const double bal = s.v (balance) / 100.0;   // 0 = early only, 100 = reverb only
        r.rt = s.v (revTime);
        r.size = sz[p];
        r.damp = 1500.0 + 14000.0 * s.v (highRatio) * s.v (highRatio);
        r.predelay = s.v (predelay);
        r.early = (1.0 - bal) * 1.2;
        r.late = 0.4 + bal;
        r.diffusion = p == 3 ? 0.95 : s.v (diffusion) / 10.0;
        r.highCut = s.v (lpf);
        r.lowCut = s.v (hpf);
        r.modDepth = 0.25;
        r.lofiBits = 14;
        r.lofiRate = 31250.0;
        if (p == 2) r.crossover = 900.0, r.lowMult = 0.7;   // vocal: tighter lows
    }
    double wetMix() const { return s.v (mix) / 100.0; }
};

// LR Concert 7: the modern reference hall: smooth, dense, with decay, size, low RT multiply, high frequency
// damping, diffusion and separate early and reverb levels.
struct Concert7 : lr::ReverbUnit<Concert7, 10>
{
    enum { program, decay, size, predelay, lowRt, hfDamp, diffusion, earlyLevel, reverbLevel, mix };
    static constexpr char stateTag[5] = "LRC7";
    static const std::vector<lr::Param>& table()
    {
        static const std::vector<lr::Param> t = {
            { "Program", "", 0, 0, 0, lr::Param::choice, { "Large Hall", "Medium Hall", "Small Hall", "Room", "Chamber", "Plate" } },
            { "Decay", "s", 0.2, 20.0, 2.8, lr::Param::log },
            { "Size", "", 0.0, 100.0, 60.0 },
            { "Pre-Delay", "ms", 0.0, 250.0, 22.0 },
            { "Low RT", "", 0.25, 2.0, 1.1, lr::Param::log },
            { "HF Damp", "Hz", 2000.0, 20000.0, 8000.0, lr::Param::log },
            { "Diffusion", "", 0.0, 100.0, 85.0 },
            { "Early Level", "dB", -30.0, 6.0, -8.0 },
            { "Reverb Level", "dB", -30.0, 6.0, 0.0 },
            { "Mix", "%", 0.0, 100.0, 25.0 },
        };
        return t;
    }
    static std::string toText (int id, double n)
    {
        if (id == lowRt) return lr::fmt ("%.2fx", value (id, n));
        return lr::Unit<Concert7>::toText (id, n);
    }
    void settings (lr::ReverbSettings& r) const
    {
        static const double sz[] = { 1.5, 1.15, 0.85, 0.5, 0.65, 0.75 };
        const int p = s.choice (program);
        r.rt = s.v (decay);
        r.size = sz[p] * (0.6 + s.v (size) / 100.0 * 0.8);
        r.predelay = s.v (predelay);
        r.lowMult = s.v (lowRt);
        r.damp = s.v (hfDamp);
        r.diffusion = p == 5 ? 0.95 : s.v (diffusion) / 100.0;
        r.early = lr::dbToGain (s.v (earlyLevel)) * 1.1;
        r.late = lr::dbToGain (s.v (reverbLevel));
        r.erSize = sz[p];
        r.modDepth = 0.12;
        r.modRate = 0.35;
    }
    double wetMix() const { return s.v (mix) / 100.0; }
};

// LR Studio 6000: the big-studio multi-engine's room types (hall, church, club, arena, studio) with decay, size,
// pre-delay, early and reverb levels, hi/lo cut and modulation.
struct Studio6000 : lr::ReverbUnit<Studio6000, 10>
{
    enum { type, decay, size, predelay, earlyLevel, reverbLevel, hiCut, loCut, modulation, mix };
    static constexpr char stateTag[5] = "LR60";
    static const std::vector<lr::Param>& table()
    {
        static const std::vector<lr::Param> t = {
            { "Type", "", 0, 0, 0, lr::Param::choice, { "Hall", "Church", "Club", "Arena", "Studio" } },
            { "Decay", "s", 0.2, 20.0, 2.2, lr::Param::log },
            { "Size", "", 0.0, 100.0, 55.0 },
            { "Pre-Delay", "ms", 0.0, 250.0, 15.0 },
            { "Early Level", "dB", -30.0, 6.0, -4.0 },
            { "Reverb Level", "dB", -30.0, 6.0, 0.0 },
            { "Hi Cut", "Hz", 1000.0, 20000.0, 10000.0, lr::Param::log },
            { "Lo Cut", "Hz", 20.0, 500.0, 40.0, lr::Param::log },
            { "Modulation", "", 0.0, 100.0, 30.0 },
            { "Mix", "%", 0.0, 100.0, 25.0 },
        };
        return t;
    }
    void settings (lr::ReverbSettings& r) const
    {
        static const double sz[] = { 1.2, 1.9, 0.55, 2.3, 0.45 }, lm[] = { 1.1, 1.4, 0.9, 1.2, 0.9 }, dm[] = { 1.0, 0.7, 1.1, 0.8, 1.2 };
        const int p = s.choice (type);
        r.rt = s.v (decay);
        r.size = sz[p] * (0.6 + s.v (size) / 100.0 * 0.8);
        r.lowMult = lm[p];
        r.predelay = s.v (predelay);
        r.early = lr::dbToGain (s.v (earlyLevel));
        r.late = lr::dbToGain (s.v (reverbLevel));
        r.highCut = s.v (hiCut);
        r.damp = s.v (hiCut) * dm[p];
        r.lowCut = s.v (loCut);
        r.modDepth = s.v (modulation) / 100.0 * 0.7;
        r.modRate = 0.5;
        r.erSize = sz[p];
        r.diffusion = 0.8;
    }
    double wetMix() const { return s.v (mix) / 100.0; }
};

// LR Echo Chamber: a real reverberation chamber under a studio: a speaker and microphones in a tiled room.
// Chamber size, decay, mic distance, the send's low and high cut, and the drive of the send amplifier.
struct EchoChamber : lr::ReverbUnit<EchoChamber, 7>
{
    enum { chamber, decay, distance, lowCut, highCut, drive, mix };
    static constexpr char stateTag[5] = "LREC";
    static const std::vector<lr::Param>& table()
    {
        static const std::vector<lr::Param> t = {
            { "Chamber", "", 0, 0, 1, lr::Param::choice, { "Small", "Medium", "Large" } },
            { "Decay", "s", 0.5, 5.0, 1.8, lr::Param::log },
            { "Mic Distance", "", 0.0, 10.0, 4.0 },
            { "Low Cut", "Hz", 40.0, 600.0, 150.0, lr::Param::log },
            { "High Cut", "Hz", 2000.0, 14000.0, 7000.0, lr::Param::log },
            { "Drive", "", 0.0, 10.0, 2.0 },
            { "Mix", "%", 0.0, 100.0, 25.0 },
        };
        return t;
    }
    void settings (lr::ReverbSettings& r) const
    {
        static const double sz[] = { 0.4, 0.6, 0.85 };
        const int c = s.choice (chamber);
        const double d = s.v (distance) / 10.0;
        r.rt = s.v (decay);
        r.size = sz[c];
        r.predelay = 2.0 + d * 18.0;   // the sound travelling to the microphones
        r.early = 1.0 - d * 0.6;
        r.late = 0.7 + d * 0.5;
        r.erSize = sz[c] * 0.8;
        r.lowCut = s.v (lowCut);
        r.highCut = s.v (highCut);
        r.damp = s.v (highCut) * 1.2;
        r.diffusion = 0.65;   // hard walls: grainier than a plate
        r.modDepth = 0.05;
        r.lowMult = 0.8;
    }
    double sendDrive() const { return s.v (drive) / 10.0 * 1.5; }
    double wetMix() const { return s.v (mix) / 100.0; }
};
