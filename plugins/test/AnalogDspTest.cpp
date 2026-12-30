// AnalogDspTest: checks LiveRig's 20 analog-style processors directly (no host): defaults near unity,
// stability on random settings, parameter text round trips, each unit's own behaviour, and CPU cost.
// Build: cl /O2 /std:c++17 /EHsc AnalogDspTest.cpp   (or any C++17 compiler); exit code = failures.
#include "../analog/Dynamics.h"
#include "../analog/Equalizers.h"
#include "../analog/TapeSpace.h"
#include "../analog/Reverbs.h"
#include <chrono>
#include <cstdio>
#include <functional>
#include <random>
#include <string>

static int failures = 0;
static void check (bool ok, const std::string& what)
{
    std::printf ("  %s %s\n", ok ? "ok  " : "FAIL", what.c_str());
    if (! ok) ++failures;
}

constexpr double kRate = 48000.0;
constexpr int block = 256;

// runs a unit over a generated stereo signal; returns the output
template <class U>
static std::vector<float> run (U& u, int samples, const std::function<double (int)>& gen, int channels = 2, std::vector<float>* right = nullptr)
{
    std::vector<float> L ((size_t) samples), R ((size_t) samples);
    for (int i = 0; i < samples; ++i) L[(size_t) i] = R[(size_t) i] = (float) gen (i);
    for (int pos = 0; pos < samples; pos += block)
    {
        const int n = std::min (block, samples - pos);
        float* io[2] = { L.data() + pos, R.data() + pos };
        u.process (io, channels, nullptr, 0, n);
    }
    if (right) *right = R;
    return L;
}

static double peakDb (const std::vector<float>& x, int from = 0, int to = -1)
{
    if (to < 0) to = (int) x.size();
    double p = 0;
    for (int i = from; i < to; ++i) p = std::max (p, (double) std::abs (x[(size_t) i]));
    return lr::gainToDb (p);
}
static bool finite (const std::vector<float>& x) { for (float v : x) if (! std::isfinite (v)) return false; return true; }
static std::function<double (int)> sine (double hz, double db) { const double a = lr::dbToGain (db); return [=] (int i) { return a * std::sin (2.0 * lr::pi * hz * i / kRate); }; }

template <class U>
static void setValue (U& u, int id, double value) { u.setParam (id, U::fromText (id, value)); }

// steady-state gain of a sine, in dB (second half of a 0.5 s run)
template <class U>
static double gainAt (U& u, double hz, double inDb = -40.0)
{
    u.reset();
    const int n = (int) (kRate * 0.5);
    auto y = run (u, n, sine (hz, inDb));
    return peakDb (y, n / 2) - inDb;
}

// the generic checks every unit gets
template <class U>
static U* generic (const char* name, double defaultLo, double defaultHi)
{
    std::printf ("%s\n", name);
    auto* u = new U();
    u->prepare (kRate, block);
    // text round trip of every continuous control
    bool texts = true;
    for (int id = 0; id < U::numParams; ++id)
    {
        const auto info = U::info (id);
        if (info.steps > 0) continue;
        for (double n : { 0.0, 0.37, 1.0 })
            if (std::abs (U::fromText (id, U::value (id, n)) - n) > 1e-6) texts = false;
    }
    check (texts, "parameter values round-trip");
    // defaults: a -20 dBFS sine comes out near its level
    const double g = gainAt (*u, 1000.0, -20.0);
    check (g >= defaultLo && g <= defaultHi, "defaults: 1 kHz at -20 dBFS -> " + lr::fmt ("%+.2f dB", g));
    // random settings with loud noise stay finite and bounded
    std::mt19937 rng (7);
    std::uniform_real_distribution<double> uni (0.0, 1.0);
    bool stable = true;
    double worst = -200;
    for (int trial = 0; trial < 40; ++trial)
    {
        for (int id = 0; id < U::numParams; ++id) u->setParam (id, uni (rng));
        u->reset();
        std::mt19937 nr (trial);
        auto y = run (*u, (int) (kRate * 0.25), [&] (int) { return (uni (nr) * 2.0 - 1.0) * 0.5; });
        if (! finite (y)) stable = false;
        worst = std::max (worst, peakDb (y));
    }
    check (stable && worst < 30.0, "40 random settings on loud noise: finite, peak " + lr::fmt ("%.1f dBFS", worst));
    // back to defaults
    for (int id = 0; id < U::numParams; ++id) u->setParam (id, U::info (id).defaultValue);
    u->reset();
    // CPU: one second of stereo
    std::vector<float> L ((size_t) kRate), R ((size_t) kRate);
    std::mt19937 nr (1);
    for (size_t i = 0; i < L.size(); ++i) L[i] = R[i] = (float) ((uni (nr) * 2.0 - 1.0) * 0.3);
    const auto t0 = std::chrono::steady_clock::now();
    for (int pos = 0; pos + block <= (int) kRate; pos += block)
    {
        float* io[2] = { L.data() + pos, R.data() + pos };
        u->process (io, 2, nullptr, 0, block);
    }
    const double ms = std::chrono::duration<double, std::milli> (std::chrono::steady_clock::now() - t0).count();
    std::printf ("  cpu  %.2f ms per second of stereo audio (%.2f%% of one core)\n", ms, ms / 10.0);
    return u;
}

template <class U>
static double grFor (U& u, double inDb, double hz = 1000.0)
{
    u.reset();
    run (u, (int) (kRate * 1.0), sine (hz, inDb));
    return u.meters.gr.load();
}

int main()
{
    {
        auto* u = generic<OptoLeveler> ("LR Opto Leveler", -1.5, 1.5);
        setValue (*u, OptoLeveler::peak, 80.0);
        const double gr = grFor (*u, -6.0);
        check (gr > 6.0, "Peak Reduction 80 on -6 dBFS: " + lr::fmt ("%.1f dB of reduction", gr));
        setValue (*u, OptoLeveler::mode, 1);
        const double grL = grFor (*u, -6.0);
        check (grL > gr, "Limit reduces more than Compress: " + lr::fmt ("%.1f dB", grL));
        // release: two stages, fast then slow
        u->reset();
        run (*u, (int) kRate, sine (1000, -6));
        run (*u, (int) (kRate * 0.1), [] (int) { return 0.0; });
        const double after100 = u->meters.gr.load();
        run (*u, (int) (kRate * 1.0), [] (int) { return 0.0; });
        const double after1100 = u->meters.gr.load();
        check (after100 < grL * 0.75 && after1100 > 0.05 && after1100 < after100, "two-stage release: " + lr::fmt ("%.1f dB after 0.1 s, ", after100) + lr::fmt ("%.2f dB after 1.1 s", after1100));
    }
    {
        auto* u = generic<Fet76> ("LR FET 76", -1.5, 1.5);
        setValue (*u, Fet76::input, 24.0);
        double prev = 0;
        bool rising = true;
        for (int r = 0; r < 4; ++r)
        {
            setValue (*u, Fet76::ratio, r);
            const double gr = grFor (*u, -12.0);
            if (gr <= prev) rising = false;
            prev = gr;
        }
        check (rising && prev > 10.0, "Input +24 dB: reduction grows with the ratio, 20:1 = " + lr::fmt ("%.1f dB", prev));
        setValue (*u, Fet76::ratio, 4);
        const double all = grFor (*u, -12.0);
        check (all > prev, "All buttons: " + lr::fmt ("%.1f dB", all));
    }
    {
        auto* u = generic<VariMu670> ("LR VariMu 670", -1.5, 1.5);
        setValue (*u, VariMu670::threshold, 8.0);
        const double gr = grFor (*u, -6.0);
        check (gr > 4.0, "Threshold 8 on -6 dBFS: " + lr::fmt ("%.1f dB", gr));
        setValue (*u, VariMu670::mode, 1);
        u->reset();
        std::vector<float> R;
        auto Lout = run (*u, (int) kRate, sine (1000, -6), 2, &R);
        check (finite (Lout) && finite (R), "Lat/Vert mode runs");
    }
    {
        auto* u = generic<VariMuMaster> ("LR VariMu Master", -1.5, 1.5);
        setValue (*u, VariMuMaster::threshold, 6.0);
        const double c = grFor (*u, -6.0);
        setValue (*u, VariMuMaster::mode, 1);
        const double l = grFor (*u, -6.0);
        check (c > 1.0 && l > c, "Compress " + lr::fmt ("%.1f dB", c) + lr::fmt (", Limit %.1f dB", l));
    }
    {
        auto* u = generic<BusG> ("LR Bus G", -1.5, 1.5);
        setValue (*u, BusG::threshold, -20.0);
        setValue (*u, BusG::ratio, 0);
        const double r2 = grFor (*u, -6.0);
        setValue (*u, BusG::ratio, 2);
        const double r10 = grFor (*u, -6.0);
        check (r2 > 3.0 && r10 > r2 * 1.5, "ratio 2: " + lr::fmt ("%.1f dB", r2) + lr::fmt (", ratio 10: %.1f dB", r10));
    }
    {
        auto* u = generic<OverEasy160> ("LR OverEasy 160", -1.5, 1.5);
        setValue (*u, OverEasy160::threshold, -30.0);
        setValue (*u, OverEasy160::compression, 4.0);
        setValue (*u, OverEasy160::overEasy, 0);
        const double gr = grFor (*u, -10.0);
        // RMS of a -10 dBFS sine is -13 dBFS: 17 dB over at 4:1 = 12.75 dB
        check (std::abs (gr - 12.75) < 1.5, "4:1 hard knee, 17 dB over (RMS): " + lr::fmt ("%.2f dB (expect 12.75)", gr));
        check (OverEasy160::toText (OverEasy160::compression, 1.0) == "inf:1", "full ratio reads inf:1");
    }
    {
        auto* u = generic<Distress> ("LR Distress", -1.5, 1.5);
        setValue (*u, Distress::input, 8.0);
        const double gr = grFor (*u, -12.0);
        setValue (*u, Distress::ratio, 7);
        const double nuke = grFor (*u, -12.0);
        check (gr > 3.0 && nuke > gr, "4:1 " + lr::fmt ("%.1f dB", gr) + lr::fmt (", Nuke %.1f dB", nuke));
        setValue (*u, Distress::ratio, 0);
        setValue (*u, Distress::dist, 1);
        u->reset();
        auto y = run (*u, (int) kRate, sine (1000, -6));
        // second harmonic present with Dist 2: correlate with 2 kHz
        double re = 0, im = 0;
        for (int i = (int) kRate / 2; i < (int) kRate; ++i) { re += y[(size_t) i] * std::cos (2 * lr::pi * 2000 * i / kRate); im += y[(size_t) i] * std::sin (2 * lr::pi * 2000 * i / kRate); }
        const double h2 = lr::gainToDb (2.0 * std::sqrt (re * re + im * im) / (kRate / 2));
        check (h2 > -50.0, "Dist 2 adds a 2nd harmonic: " + lr::fmt ("%.1f dBFS", h2));
    }
    {
        auto* u = generic<TubeLeveler100> ("LR Tube Leveler 100", -1.5, 1.5);
        setValue (*u, TubeLeveler100::threshold, -30.0);
        const double gr = grFor (*u, -6.0);
        check (gr > 10.0, "threshold -30 on -6 dBFS: " + lr::fmt ("%.1f dB", gr));
    }
    {
        auto* u = generic<Bus33> ("LR Bus 33", -1.5, 1.5);
        setValue (*u, Bus33::compThreshold, -20.0);
        setValue (*u, Bus33::compRatio, 4);
        const double gr = grFor (*u, -6.0);
        check (gr > 8.0, "compressor 6:1, 14 dB over: " + lr::fmt ("%.1f dB", gr));
        setValue (*u, Bus33::compIn, 0);
        setValue (*u, Bus33::limitIn, 1);
        setValue (*u, Bus33::limitThreshold, -10.0);
        setValue (*u, Bus33::gain, 0.0);
        u->reset();
        auto y = run (*u, (int) kRate, sine (1000, -3));
        check (peakDb (y, (int) kRate / 2) < -8.0, "limiter at -10 dBFS holds a -3 dBFS sine to " + lr::fmt ("%.1f dBFS", peakDb (y, (int) kRate / 2)));
    }
    {
        auto* u = generic<DeEss902> ("LR De-Ess 902", -0.5, 0.5);
        setValue (*u, DeEss902::threshold, -40.0);
        setValue (*u, DeEss902::range, 12.0);
        const double hf = gainAt (*u, 8000.0, -10.0), lf = gainAt (*u, 300.0, -10.0);
        check (hf < -6.0 && std::abs (lf) < 0.6, "8 kHz cut " + lr::fmt ("%.1f dB", hf) + lr::fmt (", 300 Hz %.2f dB", lf));
    }
    {
        auto* u = generic<PassiveEq1A> ("LR Passive EQ 1A", -1.0, 1.0);
        setValue (*u, PassiveEq1A::lowBoost, 10.0);
        const double b60 = gainAt (*u, 60.0);
        setValue (*u, PassiveEq1A::lowAtten, 10.0);
        const double b60a = gainAt (*u, 60.0), d200 = gainAt (*u, 250.0);
        check (b60 > 9.0 && b60a > 2.0 && d200 < -1.5, "low boost 10 at 60 Hz: " + lr::fmt ("%+.1f dB", b60) + lr::fmt ("; boost+atten: %+.1f dB at 60, ", b60a) + lr::fmt ("%+.1f dB at 250 (the dip)", d200));
        setValue (*u, PassiveEq1A::highBoost, 10.0);
        const double h = gainAt (*u, 10000.0);
        check (h > 12.0, "high boost 10 at 10 kHz: " + lr::fmt ("%+.1f dB", h));
    }
    {
        auto* u = generic<PassiveMid5> ("LR Passive Mid 5", -1.0, 1.0);
        setValue (*u, PassiveMid5::dip, 10.0);
        const double d = gainAt (*u, 1000.0);
        check (std::abs (d + 10.0) < 1.0, "dip 10 at 1 kHz: " + lr::fmt ("%+.2f dB", d));
    }
    {
        auto* u = generic<British73> ("LR British 73", -1.0, 1.0);
        setValue (*u, British73::midGain, 18.0);
        const double m = gainAt (*u, 1600.0);
        check (std::abs (m - 18.0) < 1.0, "mid +18 at 1.6 kHz: " + lr::fmt ("%+.2f dB", m));
        setValue (*u, British73::midGain, 0.0);
        setValue (*u, British73::highPass, 4);
        const double h = gainAt (*u, 75.0);
        check (h < -25.0, "high-pass 300 Hz, 2 octaves down (18 dB/oct): " + lr::fmt ("%+.1f dB", h));
    }
    {
        auto* u = generic<Proportional550> ("LR Proportional 550", -1.0, 1.0);
        setValue (*u, Proportional550::midGain, 10);
        const double m = gainAt (*u, 1500.0);
        check (std::abs (m - 12.0) < 0.8, "mid +12 at 1.5 kHz: " + lr::fmt ("%+.2f dB", m));
        // proportional Q: half an octave away, +4 dB keeps relatively more than +12
        setValue (*u, Proportional550::midGain, 7);
        const double q4 = gainAt (*u, 1500.0 * 1.6) / 4.0;
        setValue (*u, Proportional550::midGain, 10);
        const double q12 = gainAt (*u, 1500.0 * 1.6) / 12.0;
        check (q4 > q12, "proportional Q: " + lr::fmt ("%.2f of +4 dB vs ", q4) + lr::fmt ("%.2f of +12 dB off-centre", q12));
    }
    {
        auto* u = generic<ConsoleE> ("LR Console E", -1.0, 1.0);
        setValue (*u, ConsoleE::hpf, 350.0);
        const double h = gainAt (*u, 50.0);
        check (h < -40.0, "HPF 350 Hz at 50 Hz: " + lr::fmt ("%+.1f dB", h));
        setValue (*u, ConsoleE::hpf, 16.0);
        setValue (*u, ConsoleE::hmfGain, -12.0);
        const double c = gainAt (*u, 3000.0);
        check (std::abs (c + 12.0) < 0.8, "HMF -12 at 3 kHz: " + lr::fmt ("%+.2f dB", c));
        setValue (*u, ConsoleE::hmfGain, 0.0);
        setValue (*u, ConsoleE::ratio, 10.0);
        setValue (*u, ConsoleE::threshold, -20.0);
        const double gr = grFor (*u, -6.0);
        check (gr > 10.0, "channel compressor 10:1, 14 dB over: " + lr::fmt ("%.1f dB", gr));
        check (ConsoleE::toText (ConsoleE::hpf, 0.0) == "Off", "HPF at the bottom reads Off");
    }
    {
        auto* u = generic<TubePre> ("LR Tube Pre", -1.0, 1.0);
        setValue (*u, TubePre::lowGain, 6);
        const double l = gainAt (*u, 40.0);
        check (l > 7.0, "low +9 at 70 Hz, at 40 Hz: " + lr::fmt ("%+.1f dB", l));
        setValue (*u, TubePre::lowGain, 3);
        setValue (*u, TubePre::drive, 30.0);
        setValue (*u, TubePre::level, -30.0);
        u->reset();
        auto y = run (*u, (int) kRate, sine (1000, -10));
        check (finite (y) && peakDb (y, (int) kRate / 2) < -2.0, "drive +30 is tamed by saturation and Level -30: " + lr::fmt ("%.1f dBFS", peakDb (y, (int) kRate / 2)));
    }
    {
        auto* u = generic<Tape800> ("LR Tape 800", -1.5, 1.5);
        setValue (*u, Tape800::wowFlutter, 0.0);
        u->reset();
        auto y = run (*u, 4800, [] (int i) { return i == 0 ? 0.5 : 0.0; });
        int at = 0;
        for (int i = 0; i < 4800; ++i) if (std::abs (y[(size_t) i]) > std::abs (y[(size_t) at])) at = i;
        check (std::abs (at - u->latencySamples()) <= 3, "latency " + std::to_string (u->latencySamples()) + " samples, impulse at " + std::to_string (at));
        const double lo = gainAt (*u, 55.0);
        check (lo > 1.0, "15 ips head bump at 55 Hz: " + lr::fmt ("%+.1f dB", lo));
        setValue (*u, Tape800::input, 18.0);
        u->reset();
        auto hot = run (*u, (int) kRate, sine (1000, -6));
        check (peakDb (hot, (int) kRate / 2) < 6.0, "+18 dB into tape saturates: " + lr::fmt ("%.1f dBFS out", peakDb (hot, (int) kRate / 2)));
    }
    {
        auto* u = generic<Plate140> ("LR Plate 140", -4.0, 1.5);
        setValue (*u, Plate140::mix, 100.0);
        setValue (*u, Plate140::predelay, 0.0);
        for (double d : { 1.0, 4.0 })
        {
            setValue (*u, Plate140::decay, d);
            u->reset();
            auto y = run (*u, (int) (kRate * 6), [] (int i) { return i < 64 ? 0.5 : 0.0; });
            // RT60 from the energy envelope: time the tail takes to fall 30 dB (from 0.1 s), times 2
            auto energyDb = [&] (double t) { double e = 0; const int a = (int) (t * kRate); for (int i = a; i < a + 2400; ++i) e += y[(size_t) i] * y[(size_t) i]; return 10 * std::log10 (e / 2400 + 1e-30); };
            const double e0 = energyDb (0.1);
            double t30 = 0;
            for (double t = 0.1; t < 5.9; t += 0.01) if (energyDb (t) < e0 - 30.0) { t30 = t - 0.1; break; }
            check (finite (y) && std::abs (t30 * 2 - d) < d * 0.35, "decay " + lr::fmt ("%.1f s -> ", d) + lr::fmt ("measured RT60 %.2f s", t30 * 2));
        }
    }
    {
        auto* u = generic<SpringTank> ("LR Spring Tank", -6.0, 3.0);
        setValue (*u, SpringTank::mix, 100.0);
        u->reset();
        auto y = run (*u, (int) (kRate * 3), [] (int i) { return i < 16 ? 0.5 : 0.0; });
        check (finite (y) && peakDb (y, (int) (kRate * 0.5), (int) (kRate * 0.7)) > -60.0 && peakDb (y, (int) (kRate * 2.8)) < peakDb (y, (int) (kRate * 0.5), (int) (kRate * 0.7)), "impulse rings and decays");
    }
    {
        auto* u = generic<SpaceEcho> ("LR Space Tape Echo", -1.0, 9.0);
        setValue (*u, SpaceEcho::mode, 0);
        setValue (*u, SpaceEcho::wow, 0.0);
        setValue (*u, SpaceEcho::repeatRate, 5.0);
        setValue (*u, SpaceEcho::intensity, 0.0);
        u->reset();
        auto y = run (*u, (int) (kRate * 0.5), [] (int i) { return i == 0 ? 0.5 : 0.0; });
        int at = 1;
        for (int i = 100; i < (int) (kRate * 0.5); ++i) if (std::abs (y[(size_t) i]) > std::abs (y[(size_t) at])) at = i;
        check (std::abs (at / kRate * 1000.0 - 120.0) < 3.0, "mode 1, kRate 5: echo at " + lr::fmt ("%.1f ms (expect 120)", at / kRate * 1000.0));
        setValue (*u, SpaceEcho::intensity, 10.0);
        u->reset();
        auto run2 = run (*u, (int) (kRate * 4), sine (500, -20));
        check (finite (run2) && peakDb (run2) < 12.0, "intensity 10 runs away but stays bounded: " + lr::fmt ("%.1f dBFS", peakDb (run2)));
    }

    // the level at the defaults on noise (a steady sine rings with the room's modes): dry at full plus a 25 % reverb
    auto noiseGain = [] (auto& u, const char* name)
    {
        u.reset();
        std::mt19937 nr (3);
        std::uniform_real_distribution<double> uni (-1.0, 1.0);
        std::vector<float> in;
        auto y = run (u, (int) (kRate * 3.0), [&] (int) { const double v = uni (nr) * 0.1; in.push_back ((float) v); return v; });
        double ei = 0, eo = 0;
        for (size_t i = (size_t) kRate; i < y.size(); ++i) { ei += in[i] * in[i]; eo += y[i] * y[i]; }
        const double g = 10.0 * std::log10 (eo / ei);
        check (g > -1.0 && g < 4.0, std::string (name) + lr::fmt (" at the defaults on noise: %+.2f dB", g));
        // the reverb alone (100 % wet) should sit near the input level
        const int mixId = u.numParams - 1;
        u.setParam (mixId, 1.0);
        u.reset();
        std::mt19937 nr2 (3);
        std::vector<float> in2;
        auto w = run (u, (int) (kRate * 3.0), [&] (int) { const double v = uni (nr2) * 0.1; in2.push_back ((float) v); return v; });
        double e1 = 0, e2 = 0;
        for (size_t i = (size_t) kRate; i < w.size(); ++i) { e1 += in2[i] * in2[i]; e2 += w[i] * w[i]; }
        const double gw = 10.0 * std::log10 (e2 / e1);
        check (gw > -9.0 && gw < 6.0, std::string (name) + lr::fmt (" 100 %% wet on noise: %+.2f dB", gw));
        u.setParam (mixId, u.info (mixId).defaultValue);
    };
    // the classic reverbs: their decay against the setting (RT60 from the energy envelope of an impulse)
    auto rt60 = [] (auto& u, double seconds) -> double
    {
        u.reset();
        auto y = run (u, (int) (kRate * seconds), [] (int i) { return i < 64 ? 0.5 : 0.0; });
        auto energyDb = [&] (double t) { double e = 0; const int a = (int) (t * kRate); for (int i = a; i < a + 2400 && i < (int) y.size(); ++i) e += y[(size_t) i] * y[(size_t) i]; return 10 * std::log10 (e / 2400 + 1e-30); };
        const double e0 = energyDb (0.15);
        for (double t = 0.15; t < seconds - 0.06; t += 0.01) if (energyDb (t) < e0 - 30.0) return (t - 0.15) * 2.0;
        return seconds * 2.0;
    };
    auto checkDecay = [&] (auto& u, int decayId, int mixId, std::initializer_list<double> times)
    {
        setValue (u, mixId, 100.0);
        for (double d : times)
        {
            setValue (u, decayId, d);
            const double m = rt60 (u, d * 2.5 + 1.0);
            check (std::abs (m - d) < d * 0.4, "decay " + lr::fmt ("%.1f s -> ", d) + lr::fmt ("measured RT60 %.2f s", m));
        }
        setValue (u, mixId, 25.0);
    };
    { auto* u = generic<Hall480> ("LR Hall 480", -8.0, 8.0); noiseGain (*u, "LR Hall 480"); checkDecay (*u, Hall480::decay, Hall480::mix, { 1.0, 4.0 }); }
    {
        auto* u = generic<Vintage224> ("LR Vintage 224", -8.0, 8.0);
        noiseGain (*u, "LR Vintage 224");
        for (double d : { 1.0, 3.0 })   // bass and mid decay together (each has its own control)
        {
            setValue (*u, Vintage224::bassDecay, d);
            checkDecay (*u, Vintage224::midDecay, Vintage224::mix, { d });
        }
        setValue (*u, Vintage224::midDecay, 0.6);
        setValue (*u, Vintage224::bassDecay, 3.0);
        setValue (*u, Vintage224::mix, 100.0);
        const double lowLong = rt60 (*u, 8.0);
        check (lowLong > 1.2, "Bass Decay 3 s over Mid Decay 0.6 s keeps the lows ringing: RT60 " + lr::fmt ("%.2f s", lowLong));
        setValue (*u, Vintage224::mix, 25.0);
    }
    { auto* u = generic<Digital250> ("LR Digital 250", -8.0, 8.0); noiseGain (*u, "LR Digital 250"); checkDecay (*u, Digital250::reverbTime, Digital250::mix, { 1.0, 3.0 }); }
    {
        auto* u = generic<NonLin16> ("LR NonLin 16", -8.0, 8.0);
        noiseGain (*u, "LR NonLin 16");
        // gated: loud for its length, then gone
        setValue (*u, NonLin16::mix, 100.0);
        setValue (*u, NonLin16::decay, 0.3);
        u->reset();
        auto y = run (*u, (int) (kRate * 1.0), [] (int i) { return i < 64 ? 0.5 : 0.0; });
        const double during = peakDb (y, (int) (kRate * 0.05), (int) (kRate * 0.25)), after = peakDb (y, (int) (kRate * 0.45));
        check (during > -40.0 && after < during - 40.0, "NonLin 300 ms: " + lr::fmt ("%.1f dB in the burst, ", during) + lr::fmt ("%.1f dB after it", after));
        setValue (*u, NonLin16::program, 4);
        u->reset();
        auto rv = run (*u, (int) (kRate * 1.0), [] (int i) { return i < 64 ? 0.5 : 0.0; });
        const double early = peakDb (rv, (int) (kRate * 0.02), (int) (kRate * 0.08)), late = peakDb (rv, (int) (kRate * 0.22), (int) (kRate * 0.3));
        check (late > early + 3.0, "Reverse rises: " + lr::fmt ("%.1f dB early, ", early) + lr::fmt ("%.1f dB late", late));
        setValue (*u, NonLin16::program, 2);
        checkDecay (*u, NonLin16::decay, NonLin16::mix, { 1.5 });
    }
    { auto* u = generic<Room2016> ("LR Room 2016", -8.0, 8.0); noiseGain (*u, "LR Room 2016"); checkDecay (*u, Room2016::decay, Room2016::mix, { 0.8, 2.5 }); }
    {
        auto* u = generic<RoomSimQR> ("LR Room Sim QR", -8.0, 8.0);
        noiseGain (*u, "LR Room Sim QR");
        checkDecay (*u, RoomSimQR::decay, RoomSimQR::mix, { 1.0, 4.0 });
        // Freeze holds what's in the room
        setValue (*u, RoomSimQR::mix, 100.0);
        u->reset();
        run (*u, (int) (kRate * 0.5), sine (500, -10));
        setValue (*u, RoomSimQR::freeze, 1);
        auto held = run (*u, (int) (kRate * 3.0), [] (int) { return 0.0; });
        const double a = peakDb (held, (int) (kRate * 0.5), (int) (kRate * 1.0)), b = peakDb (held, (int) (kRate * 2.5));
        check (finite (held) && a > -40.0 && std::abs (a - b) < 6.0, "Freeze holds: " + lr::fmt ("%.1f dB at 0.5 s, ", a) + lr::fmt ("%.1f dB at 3 s", b));
        setValue (*u, RoomSimQR::freeze, 0);
    }
    { auto* u = generic<Rev7> ("LR Rev 7", -8.0, 8.0); noiseGain (*u, "LR Rev 7"); checkDecay (*u, Rev7::revTime, Rev7::mix, { 1.0, 4.0 }); }
    { auto* u = generic<Concert7> ("LR Concert 7", -8.0, 8.0); noiseGain (*u, "LR Concert 7"); checkDecay (*u, Concert7::decay, Concert7::mix, { 1.5, 5.0 }); }
    { auto* u = generic<Studio6000> ("LR Studio 6000", -8.0, 8.0); noiseGain (*u, "LR Studio 6000"); checkDecay (*u, Studio6000::decay, Studio6000::mix, { 1.0, 4.0 }); }
    { auto* u = generic<EchoChamber> ("LR Echo Chamber", -8.0, 8.0); noiseGain (*u, "LR Echo Chamber"); checkDecay (*u, EchoChamber::decay, EchoChamber::mix, { 1.0, 3.0 }); }
    std::printf ("\n%s: %d failure(s)\n", failures == 0 ? "PASS" : "FAIL", failures);
    return failures;
}
