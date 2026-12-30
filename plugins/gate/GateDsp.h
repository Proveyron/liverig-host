#pragma once
// LiveRig Gate: a noise gate keyed by its own input ("Interno") or by the sidechain ("Externo", fed by
// the host: in LiveRig, another track's input). The key goes through its own high- and low-pass
// filters (so a kick can open the gate without the hi-hat, say); the gate opens above the threshold,
// holds, and closes below threshold minus the hysteresis, fading by the range (how far it closes).
#include "../common/LrDsp.h"

struct Gate
{
    enum { threshold, range, attack, hold, release, hysteresis, source, keyHp, keyLp, numIds };
    static constexpr int numParams = numIds;
    static constexpr bool hasSidechain = true;
    static constexpr char stateTag[5] = "GATE";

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
            case source:     return { "Key Source", "", 0.0, 1 };
            case keyHp:      return { "Key HPF", "Hz", 0.0 };
            default:         return { "Key LPF", "Hz", 1.0 };
        }
    }

    static double value (int id, double n)
    {
        switch (id)
        {
            case threshold:  return lr::linFrom (n, -80.0, 0.0);
            case range:      return lr::linFrom (n, 0.0, 80.0);   // dB of attenuation when closed
            case attack:     return lr::logFrom (n, 0.05, 50.0);
            case hold:       return lr::linFrom (n, 0.0, 500.0);
            case release:    return lr::logFrom (n, 5.0, 2000.0);
            case hysteresis: return lr::linFrom (n, 0.0, 12.0);
            case source:     return n > 0.5 ? 1.0 : 0.0;
            case keyHp:      return lr::logFrom (n, 20.0, 2000.0);
            default:         return lr::logFrom (n, 200.0, 20000.0);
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
            case source:     return v > 0.5 ? "Externo" : "Interno";
            case keyHp:      return v <= 20.5 ? std::string ("Off") : lr::hzText (v);
            default:         return v >= 19950.0 ? std::string ("Off") : lr::hzText (v);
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
            case source:     return v > 0.5 ? 1.0 : 0.0;
            case keyHp:      return lr::logTo (v, 20.0, 2000.0);
            default:         return lr::logTo (v < 100.0 ? v * 1000.0 : v, 200.0, 20000.0);
        }
    }

    void prepare (double r, int) { rate = r > 0 ? r : 48000.0; dirty = true; reset(); }
    void reset() { gain = closedGain; open = false; holdLeft = 0; env = 0.0; hp.reset(); lp.reset(); }
    void setParam (int id, double n) { params[(size_t) id] = n; dirty = true; }

    void process (float* const* io, int channels, const float* const* side, int sideChannels, int n)
    {
        if (dirty) update();
        const bool external = useSide && side != nullptr && sideChannels > 0;
        const float* const* key = external ? side : io;
        const int keyChannels = external ? sideChannels : channels;
        for (int i = 0; i < n; ++i)
        {
            double peak = 0.0;
            for (int ch = 0; ch < keyChannels && ch < 2; ++ch)
            {
                double k = key[ch][i];
                if (hpOn) k = hp.tick (k, ch);
                if (lpOn) k = lp.tick (k, ch);
                peak = std::max (peak, std::abs (k));
            }
            // fast peak follower (1 ms decay) so single cycles don't flicker the gate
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
            for (int ch = 0; ch < channels && ch < 2; ++ch)
                io[ch][i] = (float) (io[ch][i] * gain);
        }
        meters.gr = (float) -lr::gainToDb (std::max (gain, 1e-6));   // attenuation
        meters.out = lr::blockPeakDb (io, channels, n);
    }

    lr::Meters meters;   // for LiveRig's panel

    bool isOpen() const { return open; }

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
        useSide = params[source] > 0.5;
        const double h = value (keyHp, params[keyHp]), l = value (keyLp, params[keyLp]);
        hpOn = h > 20.5;
        lpOn = l < 19950.0;
        hp.set (true, rate, h, 2);
        lp.set (false, rate, l, 2);
        envCoeff = lr::timeCoeff (1.0, rate);
        dirty = false;
    }

    std::array<double, numParams> params = [] { std::array<double, numParams> p {}; for (int i = 0; i < numParams; ++i) p[(size_t) i] = info (i).defaultValue; return p; }();
    lr::Butterworth hp, lp;
    double rate = 48000.0, gain = 0.0, closedGain = 0.0, env = 0.0, thrDb = -40.0, hystDb = 3.0;
    double attackCoeff = 0.0, releaseCoeff = 0.0, envCoeff = 0.0;
    int holdSamples = 0, holdLeft = 0;
    bool open = false, useSide = false, hpOn = false, lpOn = false, dirty = true;
};
