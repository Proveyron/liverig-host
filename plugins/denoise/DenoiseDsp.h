#pragma once
// LiveRig Denoise: voice noise suppression with Xiph's RNNoise (BSD, thirdparty/rnnoise), after the controls of
// werman's noise-suppression-for-voice (its GPL wrapper isn't used: this is LiveRig's own):
// - RNNoise denoises 480-sample frames at 48 kHz (other rates are resampled in and out) and says, per frame, how
//   likely it is that the frame is voice;
// - VAD Threshold: a frame less likely than that to be voice is silenced (0 % = never);
// - VAD Grace: after the last voiced frame the output stays open this long (ends of words aren't cut);
// - Retro Grace: the output is delayed this long, so a word's start opens the gate before it's heard (starts aren't
//   cut) -- it adds that much latency;
// - Mix: against the dry signal, delayed to match.
// The gate ramps over 3 ms, so it never clicks. Stereo: one denoiser per channel, the voice detection linked.
// Latency: one frame (10 ms) plus Retro Grace plus the resamplers' few samples, reported to the host.
#include "../common/LrDsp.h"
#include "../../thirdparty/rnnoise/rnnoise.h"
#include <vector>

struct Denoise
{
    enum { threshold, grace, retro, mix, numIds };
    static constexpr int numParams = numIds;
    static constexpr bool hasSidechain = false;
    static constexpr char stateTag[5] = "LRDN";
    static constexpr int frame = 480;          // RNNoise's frame at 48 kHz (10 ms)
    static constexpr int maxRetroFrames = 20;  // up to 200 ms of retroactive grace

    static lr::ParamInfo info (int id)
    {
        switch (id)
        {
            case threshold: return { "VAD Threshold", "%", 0.5 };
            case grace:     return { "VAD Grace", "ms", 0.2 };     // 200 ms of 1000
            case retro:     return { "Retro Grace", "ms", 0.0 };
            default:        return { "Mix", "%", 1.0 };
        }
    }
    static double value (int id, double n)
    {
        switch (id)
        {
            case threshold: return std::round (n * 99.0);                          // %
            case grace:     return std::round (n * 100.0) * 10.0;                  // 0..1000 ms in 10 ms steps
            case retro:     return std::round (n * maxRetroFrames) * 10.0;         // 0..200 ms in frames
            default:        return n * 100.0;
        }
    }
    static std::string toText (int id, double n)
    {
        const double v = value (id, n);
        switch (id)
        {
            case threshold: return v < 0.5 ? std::string ("Off") : lr::fmt ("%.0f %%", v);
            case grace: case retro: return lr::fmt ("%.0f ms", v);
            default:        return lr::fmt ("%.0f %%", v);
        }
    }
    static double fromText (int id, double v)
    {
        switch (id)
        {
            case threshold: return lr::clamp01 (v / 99.0);
            case grace:     return lr::clamp01 (v / 1000.0);
            case retro:     return lr::clamp01 (v / (10.0 * maxRetroFrames));
            default:        return lr::clamp01 (v / 100.0);
        }
    }

    Denoise() = default;
    Denoise (const Denoise&) = delete;
    ~Denoise() { for (auto*& st : states) if (st != nullptr) { rnnoise_destroy (st); st = nullptr; } }

    void prepare (double r, int maxBlock)
    {
        rate = r > 0 ? r : 48000.0;
        for (auto*& st : states)
            if (st == nullptr) st = rnnoise_create (nullptr);
        resample = std::abs (rate - 48000.0) > 0.5;
        const int cap48 = 4 * frame + (int) std::ceil ((double) std::max (maxBlock, 64) * 48000.0 / rate) * 2 + 64;
        const int capHost = (int) std::ceil ((double) cap48 * rate / 48000.0) * 2 + 4 * std::max (maxBlock, 64) + 64;
        for (int ch = 0; ch < 2; ++ch)
        {
            in48[ch].init (cap48);
            out48[ch].init (cap48);
            outHost[ch].init (capHost);
            down[ch].set (rate, 48000.0);
            up[ch].set (48000.0, rate);
        }
        for (auto& f : ring) for (int ch = 0; ch < 2; ++ch) { f.dry[ch].assign ((size_t) frame, 0.0f); f.wet[ch].assign ((size_t) frame, 0.0f); }
        scratchIn.assign ((size_t) frame, 0.0f);
        scratchOut.assign ((size_t) frame, 0.0f);
        tmp.assign ((size_t) cap48 + capHost, 0.0f);
        dirty = true;
        reset();
    }

    void reset()
    {
        for (auto* st : states) if (st != nullptr) rnnoise_init (st, nullptr);
        for (int ch = 0; ch < 2; ++ch) { in48[ch].clear(); out48[ch].clear(); outHost[ch].clear(); down[ch].reset(); up[ch].reset(); }
        head = held = 0;
        frameIndex = 0;
        lastVoice = -1000000;
        gain = 0.0f;
        primed = false;
    }

    void setParam (int id, double n) { params[(size_t) id] = n; dirty = true; }

    // the latency for the current settings, in samples at the host's rate
    int latencySamples() const
    {
        const int retroFrames = (int) std::round (params[retro] * maxRetroFrames);
        const double at48 = (double) frame * (1 + retroFrames) + (resample ? 8.0 : 0.0);
        return (int) std::ceil (at48 * rate / 48000.0) + (resample ? 4 : 0);
    }

    void process (float* const* io, int channels, const float* const*, int, int n)
    {
        if (dirty) update();
        channels = std::min (channels, 2);
        meters.in = lr::blockPeakDb (io, channels, n);
        // the output line starts as far behind as the latency, so it never runs dry
        if (! primed)
        {
            // (the resamplers add their own ~4 samples, counted in the latency reported)
            for (int ch = 0; ch < 2; ++ch) outHost[ch].pushZeros (latency - (resample ? 4 : 0));
            primed = true;
        }
        // into 48 kHz
        for (int ch = 0; ch < channels; ++ch)
        {
            if (resample) { const int m = down[ch].run (io[ch], n, tmp.data()); in48[ch].push (tmp.data(), m); }
            else in48[ch].push (io[ch], n);
        }
        // whole frames through RNNoise, then the gate and the mix, frames delayed by the retroactive grace
        while (in48[0].size() >= frame)
        {
            auto& f = ring[(size_t) ((head + held) % (int) ring.size())];   // the next slot of the ring (allocated once)
            float vad = 0.0f;
            for (int ch = 0; ch < channels; ++ch)
            {
                in48[ch].pop (scratchIn.data(), frame);
                std::copy (scratchIn.begin(), scratchIn.end(), f.dry[ch].begin());
                for (auto& v : scratchIn) v *= 32768.0f;   // RNNoise works on 16-bit scaled samples
                vad = std::max (vad, rnnoise_process_frame (states[(size_t) ch], scratchOut.data(), scratchIn.data()));
                for (int i = 0; i < frame; ++i) f.wet[ch][(size_t) i] = scratchOut[(size_t) i] / 32768.0f;
            }
            if (vad * 100.0f >= thresholdPct || thresholdPct <= 0.0f) lastVoice = frameIndex;
            ++held;
            meters.gr = (float) (gain < 1e-4f ? 60.0f : -lr::gainToDb (gain));
            voice.store (vad, std::memory_order_relaxed);
            ++frameIndex;
            while (held > retroFrames)
                emitFrame (channels);
        }
        // back to the host's rate, out
        for (int ch = 0; ch < channels; ++ch)
        {
            const int m48 = out48[ch].size();
            if (m48 > 0)
            {
                out48[ch].pop (tmp.data(), m48);
                if (resample)
                {
                    float* hostBuf = tmp.data() + m48;
                    const int m = up[ch].run (tmp.data(), m48, hostBuf);
                    outHost[ch].push (hostBuf, m);
                }
                else outHost[ch].push (tmp.data(), m48);
            }
            outHost[ch].popOrZero (io[ch], n);
        }
        meters.out = lr::blockPeakDb (io, channels, n);
    }

    lr::Meters meters;                  // gr: the gate's attenuation in dB (60 when silenced)
    std::atomic<float> voice { 0.0f };  // the last frame's voice probability, 0..1

private:
    // a FIFO of samples, allocated once
    struct Fifo
    {
        std::vector<float> buf;
        int r = 0, w = 0, count = 0;
        void init (int cap) { buf.assign ((size_t) std::max (16, cap), 0.0f); clear(); }
        void clear() { r = w = count = 0; }
        int size() const { return count; }
        void push (const float* x, int n) { for (int i = 0; i < n && count < (int) buf.size(); ++i) { buf[(size_t) w] = x[i]; w = (w + 1) % (int) buf.size(); ++count; } }
        void pushZeros (int n) { for (int i = 0; i < n && count < (int) buf.size(); ++i) { buf[(size_t) w] = 0.0f; w = (w + 1) % (int) buf.size(); ++count; } }
        void pop (float* x, int n) { for (int i = 0; i < n; ++i) { x[i] = buf[(size_t) r]; r = (r + 1) % (int) buf.size(); --count; } }
        void popOrZero (float* x, int n) { for (int i = 0; i < n; ++i) { if (count > 0) { x[i] = buf[(size_t) r]; r = (r + 1) % (int) buf.size(); --count; } else x[i] = 0.0f; } }
    };
    // a streaming cubic (Catmull-Rom) resampler from one rate to another
    struct Resampler
    {
        double step = 1.0, pos = 0.0;
        float h[4] {};
        void set (double from, double to) { step = from / to; }
        void reset() { pos = 0.0; for (auto& v : h) v = 0.0f; }
        int run (const float* x, int n, float* out)
        {
            int m = 0;
            for (int i = 0; i < n; ++i)
            {
                h[0] = h[1]; h[1] = h[2]; h[2] = h[3]; h[3] = x[i];
                while (pos < 1.0)
                {
                    const float t = (float) pos;
                    const float a = -0.5f * h[0] + 1.5f * h[1] - 1.5f * h[2] + 0.5f * h[3];
                    const float b = h[0] - 2.5f * h[1] + 2.0f * h[2] - 0.5f * h[3];
                    const float c = -0.5f * h[0] + 0.5f * h[2];
                    out[m++] = ((a * t + b) * t + c) * t + h[1];
                    pos += step;
                }
                pos -= 1.0;
            }
            return m;
        }
    };
    struct Frame { std::vector<float> dry[2], wet[2]; };

    void update()
    {
        thresholdPct = (float) value (threshold, params[threshold]);
        graceFrames = (int) std::round (value (grace, params[grace]) / 10.0);
        const int newRetro = (int) std::round (params[retro] * maxRetroFrames);
        wet = (float) params[mix];
        if (newRetro != retroFrames)
        {
            retroFrames = newRetro;
            // a new delay: start the line again at the new length
            for (int ch = 0; ch < 2; ++ch) { in48[ch].clear(); out48[ch].clear(); outHost[ch].clear(); }
            head = held = 0;
            primed = false;
        }
        latency = latencySamples();
        dirty = false;
    }

    // the oldest frame out: open when the latest voiced frame is no more than the grace before it -- or after it, in
    // the retro window (frames up to retroFrames ahead are already analysed)
    void emitFrame (int channels)
    {
        const int64_t m = frameIndex - (int64_t) held;   // this frame's index
        const bool open = thresholdPct <= 0.0f || lastVoice >= m - graceFrames;
        auto& f = ring[(size_t) head];
        const float target = open ? 1.0f : 0.0f, ramp = 1.0f / 144.0f;   // 3 ms
        float g = gain;
        for (int i = 0; i < frame; ++i)
        {
            g = target > g ? std::min (target, g + ramp) : std::max (target, g - ramp);
            for (int ch = 0; ch < channels; ++ch)
            {
                const float y = f.wet[ch][(size_t) i] * g * wet + f.dry[ch][(size_t) i] * (1.0f - wet);
                out48[ch].push (&y, 1);
            }
        }
        gain = g;
        head = (head + 1) % (int) ring.size();
        --held;
    }

    std::array<double, numParams> params = [] { std::array<double, numParams> p {}; for (int i = 0; i < numParams; ++i) p[(size_t) i] = info (i).defaultValue; return p; }();
    std::array<DenoiseState*, 2> states {};
    Fifo in48[2], out48[2], outHost[2];
    Resampler down[2], up[2];
    std::vector<float> scratchIn, scratchOut, tmp;
    std::array<Frame, maxRetroFrames + 2> ring;   // frames waiting out the retroactive grace
    int head = 0, held = 0;
    double rate = 48000.0;
    float thresholdPct = 50.0f, wet = 1.0f, gain = 0.0f;
    int graceFrames = 20, retroFrames = 0, latency = 0;
    int64_t frameIndex = 0, lastVoice = -1000000;
    bool resample = false, dirty = true, primed = false;
};
