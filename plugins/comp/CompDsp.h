#pragma once
// LiveRig Comp: a feed-forward compressor. Stereo-linked peak detection on the key (the input, or the
// sidechain when "Sidechain" is on and the host feeds one), a high-pass on the key so lows don't pump
// it, a soft knee, gain reduction smoothed with attack/release, makeup and dry/wet mix.
#include "../common/LrDsp.h"

struct Comp
{
    enum { threshold, ratio, attack, release, knee, makeup, mix, sidechain, keyHp, numIds };
    static constexpr int numParams = numIds;
    static constexpr bool hasSidechain = true;
    static constexpr char stateTag[5] = "COMP";

    static lr::ParamInfo info (int id)
    {
        switch (id)
        {
            case threshold: return { "Threshold", "dB", lr::linTo (-18.0, -60.0, 0.0) };
            case ratio:     return { "Ratio", ":1", lr::logTo (4.0, 1.0, 20.0) };
            case attack:    return { "Attack", "ms", lr::logTo (10.0, 0.1, 100.0) };
            case release:   return { "Release", "ms", lr::logTo (150.0, 10.0, 2000.0) };
            case knee:      return { "Knee", "dB", lr::linTo (6.0, 0.0, 24.0) };
            case makeup:    return { "Makeup", "dB", lr::linTo (0.0, 0.0, 24.0) };
            case mix:       return { "Mix", "%", 1.0 };
            case sidechain: return { "Sidechain", "", 0.0, 1 };
            default:        return { "Key HPF", "Hz", 0.0 };
        }
    }

    static double value (int id, double n)
    {
        switch (id)
        {
            case threshold: return lr::linFrom (n, -60.0, 0.0);
            case ratio:     return lr::logFrom (n, 1.0, 20.0);
            case attack:    return lr::logFrom (n, 0.1, 100.0);
            case release:   return lr::logFrom (n, 10.0, 2000.0);
            case knee:      return lr::linFrom (n, 0.0, 24.0);
            case makeup:    return lr::linFrom (n, 0.0, 24.0);
            case mix:       return n * 100.0;
            case sidechain: return n > 0.5 ? 1.0 : 0.0;
            default:        return lr::logFrom (n, 20.0, 500.0);
        }
    }

    static std::string toText (int id, double n)
    {
        const double v = value (id, n);
        switch (id)
        {
            case threshold: case knee: case makeup: return lr::fmt ("%.1f dB", v);
            case ratio:     return v >= 19.95 ? std::string ("20:1 (limit)") : lr::fmt ("%.1f:1", v);
            case attack: case release: return lr::msText (v);
            case mix:       return lr::fmt ("%.0f %%", v);
            case sidechain: return v > 0.5 ? "Externo" : "Interno";
            default:        return v <= 20.5 ? std::string ("Off") : lr::hzText (v);
        }
    }

    static double fromText (int id, double v)
    {
        switch (id)
        {
            case threshold: return lr::linTo (v, -60.0, 0.0);
            case ratio:     return lr::logTo (v, 1.0, 20.0);
            case attack:    return lr::logTo (v, 0.1, 100.0);
            case release:   return lr::logTo (v, 10.0, 2000.0);
            case knee:      return lr::linTo (v, 0.0, 24.0);
            case makeup:    return lr::linTo (v, 0.0, 24.0);
            case mix:       return lr::clamp01 (v / 100.0);
            case sidechain: return v > 0.5 ? 1.0 : 0.0;
            default:        return lr::logTo (v, 20.0, 500.0);
        }
    }

    void prepare (double r, int) { rate = r > 0 ? r : 48000.0; dirty = true; reset(); }
    void reset() { gr = 0.0; keyFilter.reset(); }
    void setParam (int id, double n) { params[(size_t) id] = n; dirty = true; }

    // gain reduction in dB (positive) for a key level, with a soft knee
    double reductionFor (double levelDb) const
    {
        const double over = levelDb - thr;
        if (kneeDb > 0.0 && std::abs (over) <= kneeDb / 2.0)
        {
            const double x = over + kneeDb / 2.0;
            return (1.0 - 1.0 / rat) * x * x / (2.0 * kneeDb);
        }
        return over > 0.0 ? over * (1.0 - 1.0 / rat) : 0.0;
    }

    void process (float* const* io, int channels, const float* const* side, int sideChannels, int n)
    {
        if (dirty) update();
        meters.in = lr::blockPeakDb (io, channels, n);
        const bool external = useSide && side != nullptr && sideChannels > 0;
        const float* const* key = external ? side : io;
        const int keyChannels = external ? sideChannels : channels;
        for (int i = 0; i < n; ++i)
        {
            double peak = 0.0;
            for (int ch = 0; ch < keyChannels && ch < 2; ++ch)
            {
                double k = key[ch][i];
                if (keyHpOn) k = keyFilter.tick (k, ch);
                peak = std::max (peak, std::abs (k));
            }
            const double target = reductionFor (lr::gainToDb (peak));
            gr = target > gr ? target + attackCoeff * (gr - target) : target + releaseCoeff * (gr - target);
            const double g = lr::dbToGain (makeupDb - gr);
            for (int ch = 0; ch < channels && ch < 2; ++ch)
            {
                const double dry = io[ch][i];
                io[ch][i] = (float) (dry * (1.0 - wet) + dry * g * wet);
            }
        }
        if (gr < 1e-9) gr = 0.0;
        meters.gr = (float) gr;
        meters.out = lr::blockPeakDb (io, channels, n);
    }

    lr::Meters meters;   // for LiveRig's panel

    double gainReductionDb() const { return gr; }

private:
    void update()
    {
        thr = value (threshold, params[threshold]);
        rat = value (ratio, params[ratio]);
        attackCoeff = lr::timeCoeff (value (attack, params[attack]), rate);
        releaseCoeff = lr::timeCoeff (value (release, params[release]), rate);
        kneeDb = value (knee, params[knee]);
        makeupDb = value (makeup, params[makeup]);
        wet = params[mix];
        useSide = params[sidechain] > 0.5;
        const double hp = value (keyHp, params[keyHp]);
        keyHpOn = hp > 20.5;
        keyFilter.set (true, rate, hp, 2);
        dirty = false;
    }

    std::array<double, numParams> params = [] { std::array<double, numParams> p {}; for (int i = 0; i < numParams; ++i) p[(size_t) i] = info (i).defaultValue; return p; }();
    lr::Butterworth keyFilter;
    double rate = 48000.0, gr = 0.0, thr = -18.0, rat = 4.0, attackCoeff = 0.0, releaseCoeff = 0.0, kneeDb = 6.0, makeupDb = 0.0, wet = 1.0;
    bool useSide = false, keyHpOn = false, dirty = true;
};
