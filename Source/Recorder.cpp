#include "Recorder.h"
#include "Palette.h"
#include <thread>

#if LIVERIG_HAS_MP3
extern "C"
{
 #include "../thirdparty/shine/layer3.h"
}
#endif

using namespace juce;

#if LIVERIG_HAS_MP3
// a mono MP3 file through shine (fixed point, fast enough for many files on a phone). Takes floats, encodes 16-bit
// passes of 1152 samples (576 at the MPEG-2 rates); the last partial pass is padded with silence
class Mp3Writer : public AudioFormatWriter
{
public:
    Mp3Writer (OutputStream* out, double rate, int kbps) : AudioFormatWriter (out, "MP3", rate, 1, 16)
    {
        usesFloatingPointData = true;
        shine_config_t config;
        shine_set_config_mpeg_defaults (&config.mpeg);
        config.wave.channels = PCM_MONO;
        config.wave.samplerate = (int) rate;
        config.mpeg.mode = MONO;
        config.mpeg.bitr = kbps;
        encoder = shine_check_config ((int) rate, kbps) >= 0 ? shine_initialise (&config) : nullptr;
        pcm.assign ((size_t) (encoder != nullptr ? shine_samples_per_pass (encoder) : 1152), 0);
    }
    ~Mp3Writer() override
    {
        if (encoder == nullptr) return;
        if (fill > 0)
        {
            std::fill (pcm.begin() + fill, pcm.end(), (int16_t) 0);
            pass();
        }
        int n = 0;
        if (auto* data = shine_flush (encoder, &n); n > 0) output->write (data, (size_t) n);
        shine_close (encoder);
    }
    bool ok() const { return encoder != nullptr; }

    bool write (const int** samples, int numSamples) override
    {
        if (encoder == nullptr) return false;
        const auto* f = reinterpret_cast<const float*> (samples[0]);
        for (int i = 0; i < numSamples; ++i)
        {
            pcm[(size_t) fill++] = (int16_t) jlimit (-32768, 32767, roundToInt ((f != nullptr ? f[i] : 0.0f) * 32767.0f * shineGain));
            if (fill == (int) pcm.size()) pass();
        }
        return true;
    }

private:
    void pass()
    {
        int16_t* channels[1] = { pcm.data() };
        int n = 0;
        if (auto* data = shine_encode_buffer (encoder, channels, &n); n > 0) output->write (data, (size_t) n);
        fill = 0;
    }
    // shine's files play back 9/8 louder than what went in (+1.02 dB, measured with JUCE's decoder and ffmpeg alike);
    // the input goes in at 8/9, so a take plays back at the level it was recorded and a full-scale one doesn't clip
    static constexpr float shineGain = 8.0f / 9.0f;
    shine_t encoder = nullptr;
    std::vector<int16_t> pcm;
    int fill = 0;
};
#endif

struct Recorder::Take
{
    File folder;
    double rate = 48000.0;
    std::vector<int> inputs;
    std::vector<std::unique_ptr<AudioFormatWriter::ThreadedWriter>> writers;
    std::atomic<int64> samples { 0 };
    std::atomic<int> dropped { 0 };
};

Recorder::Recorder()
{
    zeros.assign (8192, 0.0f);
    disk.startThread (Thread::Priority::high);
}

Recorder::~Recorder()
{
    stop();
    disk.stopThread (4000);
}

bool Recorder::hasMp3()
{
   #if LIVERIG_HAS_MP3
    return true;
   #else
    return false;
   #endif
}

String Recorder::extension (Format f) { return f == Format::flac ? ".flac" : f == Format::mp3 ? ".mp3" : ".wav"; }

double Recorder::bytesPerSecond (const Options& o, double rate)
{
    switch (o.format)
    {
        case Format::flac: return rate * 3.0 * 0.6;   // lossless: about 60% of WAV for live sources
        case Format::mp3:  return o.mp3Kbps * 125.0;
        case Format::wav:  break;
    }
    return rate * 3.0;
}

String Recorder::describe (const Options& o)
{
    switch (o.format)
    {
        case Format::flac: return "FLAC 24 bits";
        case Format::mp3:  return "MP3 " + String (o.mp3Kbps) + " kbps";
        case Format::wav:  break;
    }
    return "WAV 24 bits";
}

String Recorder::check (const Options& o, double rate)
{
    if (o.format != Format::mp3) return {};
    if (! hasMp3()) return "Esta versão não grava MP3."_t;
   #if LIVERIG_HAS_MP3
    if (shine_check_config ((int) rate, o.mp3Kbps) < 0)
        return "MP3 grava em 32, 44,1 ou 48 kHz; o áudio está em "_t + String (rate / 1000.0, 1) + " kHz. Use WAV ou FLAC."_t;
   #else
    ignoreUnused (rate);
   #endif
    return {};
}

bool Recorder::canWriteTo (const File& folder)
{
    if (folder == File() || ! folder.createDirectory()) return false;
    const auto probe = folder.getChildFile (".liverig-write-test.wav");   // an audio file: Android 11+ refuses other kinds in Music
    const bool ok = probe.replaceWithText ("x");
    probe.deleteFile();
    return ok;
}

String Recorder::start (const File& folder, const Array<int>& inputs, const StringArray& names, double rate, const Options& options)
{
    if (mirror.active)
        return inputs.isEmpty() ? "Escolha pelo menos uma entrada para gravar."_t : mirror.start ? mirror.start (inputs, names, options) : String();
    stop();
    if (inputs.isEmpty()) return "Escolha pelo menos uma entrada para gravar."_t;
    if (const auto why = check (options, rate); why.isNotEmpty()) return why;
    if (! canWriteTo (folder)) return "Não foi possível gravar na pasta:\n"_t + folder.getFullPathName();
    auto t = std::make_unique<Take>();
    t->rate = rate > 0.0 ? rate : 48000.0;
    t->folder = folder.getNonexistentChildFile ("LiveRig " + Time::getCurrentTime().formatted ("%Y-%m-%d %H-%M-%S"), {}, true);   // two takes in a second: " (2)"
    if (! t->folder.createDirectory()) return "Não foi possível criar a pasta da gravação:\n"_t + t->folder.getFullPathName();
    WavAudioFormat wav;
    FlacAudioFormat flac;
    const int fifo = roundToInt (t->rate * 6.0);   // about 6 s of audio waits for the disk, per file
    for (int k = 0; k < inputs.size(); ++k)
    {
        const auto name = String (k + 1).paddedLeft ('0', 2) + " - " + File::createLegalFileName (names[k].isNotEmpty() ? names[k] : "In " + String (inputs[k] + 1)).replace ("  ", " ").trim() + extension (options.format);
        const auto file = t->folder.getChildFile (name);
        std::unique_ptr<OutputStream> out = std::make_unique<FileOutputStream> (file);
        if (! static_cast<FileOutputStream&> (*out).openedOk())
            return "Não foi possível criar o arquivo:\n"_t + file.getFullPathName();
        std::unique_ptr<AudioFormatWriter> writer;
        const auto opts = AudioFormatWriterOptions{}.withSampleRate (t->rate).withNumChannels (1).withBitsPerSample (24);
        if (options.format == Format::flac)
            writer = flac.createWriterFor (out, opts.withQualityOptionIndex (3));   // light compression: many files at once
       #if LIVERIG_HAS_MP3
        else if (options.format == Format::mp3)
        {
            auto mp3 = std::make_unique<Mp3Writer> (out.release(), t->rate, options.mp3Kbps);
            if (mp3->ok()) writer = std::move (mp3);
        }
       #endif
        else
            writer = wav.createWriterFor (out, opts);
        if (writer == nullptr)
            return "Não foi possível criar o arquivo:\n"_t + file.getFullPathName();
        t->inputs.push_back (inputs[k]);
        t->writers.push_back (std::make_unique<AudioFormatWriter::ThreadedWriter> (writer.release(), disk, fifo));
    }
    metering = true;
    take.store (t.release());
    return {};
}

void Recorder::stop()
{
    if (mirror.active && mirror.recording && mirror.stop) mirror.stop();
    auto* t = take.exchange (nullptr);
    if (t == nullptr) return;
    while (users.load() > 0)   // the audio thread is finishing this take's last block
        Thread::yield();
    delete t;   // each ThreadedWriter writes what's left and closes its file
}

int64 Recorder::samplesRecorded() const
{
    if (mirror.active) return mirror.samples;
    users.fetch_add (1);   // (not the audio thread, but the same guard keeps the take alive while it's read)
    const auto* t = take.load();
    const int64 n = t != nullptr ? t->samples.load() : 0;
    users.fetch_sub (1);
    return n;
}

int Recorder::droppedBlocks() const
{
    if (mirror.active) return mirror.dropped;
    users.fetch_add (1);
    const auto* t = take.load();
    const int n = t != nullptr ? t->dropped.load() : 0;
    users.fetch_sub (1);
    return n;
}

File Recorder::takeFolder() const
{
    if (mirror.active) return File (mirror.takeFolder);
    users.fetch_add (1);
    const auto* t = take.load();
    const File f = t != nullptr ? t->folder : File();
    users.fetch_sub (1);
    return f;
}

double Recorder::takeRate() const
{
    if (mirror.active) return mirror.rate;
    users.fetch_add (1);
    const auto* t = take.load();
    const double r = t != nullptr ? t->rate : 0.0;
    users.fetch_sub (1);
    return r;
}

void Recorder::write (const float* const* in, int numIn, int numSamples)
{
    if (metering.load (std::memory_order_relaxed))
        for (int i = 0; i < jmin (numIn, (int) peaks.size()); ++i)
            if (in[i] != nullptr)
            {
                const auto range = FloatVectorOperations::findMinAndMax (in[i], numSamples);
                const float p = jmax (std::abs (range.getStart()), std::abs (range.getEnd()));
                if (p > peaks[(size_t) i].load (std::memory_order_relaxed)) peaks[(size_t) i].store (p, std::memory_order_relaxed);
            }
    users.fetch_add (1);
    if (auto* t = take.load())
    {
        for (size_t k = 0; k < t->inputs.size(); ++k)
        {
            const int i = t->inputs[k];
            const float* src = i < numIn ? in[i] : nullptr;
            for (int done = 0; done < numSamples;)
            {
                const int n = jmin (numSamples - done, (int) zeros.size());
                const float* p = src != nullptr ? src + done : zeros.data();
                if (! t->writers[k]->write (&p, n)) t->dropped.fetch_add (1, std::memory_order_relaxed);
                done += n;
            }
        }
        t->samples.fetch_add (numSamples, std::memory_order_relaxed);
    }
    users.fetch_sub (1);
}

//==============================================================================
int Recorder::selfTest (const File& folder)
{
    folder.deleteRecursively();
    folder.createDirectory();
    String report;
    int failures = 0;
    auto check = [&] (bool ok, const String& what) { report << (ok ? "  ok    " : "  FAIL  ") << what << newLine; if (! ok) ++failures; };
    static constexpr double rate = 48000.0;
    static constexpr int block = 256, numIn = 8;
    const Array<int> chosen { 0, 2, 5, 7 };
    const StringArray names { "Kick", "Snare / Top", "Vox: Lead", "" };
    auto tone = [] (int input, int64 i) { return 0.5f * (float) std::sin (MathConstants<double>::twoPi * 100.0 * (input + 1) * (double) i / rate); };

    // a device's blocks, from another thread, as the audio callback would
    auto feed = [&] (Recorder& r, std::atomic<bool>& run, int blocks, std::atomic<int64>& fed)
    {
        std::vector<std::vector<float>> data ((size_t) numIn, std::vector<float> (block));
        const float* in[numIn];
        for (int b = 0; (blocks < 0 || b < blocks) && run.load(); ++b)
        {
            for (int c = 0; c < numIn; ++c)
            {
                for (int i = 0; i < block; ++i) data[(size_t) c][(size_t) i] = tone (c, (int64) b * block + i);
                in[c] = c == 5 && b == 10 ? nullptr : data[(size_t) c].data();   // one block where an input is missing
            }
            r.write (in, numIn, block);
            fed += block;
            if (blocks < 0) Thread::sleep (1);
        }
    };

    {   // a 4 s take of four of eight inputs
        Recorder r;
        const auto error = r.start (folder, chosen, names, rate);
        check (error.isEmpty() && r.isRecording(), "take started" + (error.isEmpty() ? String() : ": " + error));
        std::atomic<bool> run { true };
        std::atomic<int64> fed { 0 };
        std::thread audio ([&] { feed (r, run, 750, fed); });
        audio.join();
        const auto where = r.takeFolder();
        check (r.samplesRecorded() == 750 * block, "counted " + String (r.samplesRecorded()) + " samples (4 s)");
        check (r.droppedBlocks() == 0, "no blocks lost");
        r.stop();
        check (! r.isRecording() && r.samplesRecorded() == 0, "stopped");
        auto files = where.findChildFiles (File::findFiles, false, "*.wav");
        files.sort();
        check (files.size() == 4, String (files.size()) + " files in " + where.getFileName());
        check (files.size() == 4 && files[0].getFileName() == "01 - Kick.wav" && files[1].getFileName() == "02 - Snare Top.wav"
                   && files[3].getFileName() == "04 - In 8.wav", "file names: " + [&] { StringArray n; for (auto& f : files) n.add (f.getFileName()); return n.joinIntoString (", "); }());
        WavAudioFormat wav;
        for (int k = 0; k < files.size() && k < 4; ++k)
        {
            std::unique_ptr<AudioFormatReader> rd (wav.createReaderFor (files[k].createInputStream().release(), true));
            if (rd == nullptr) { check (false, files[k].getFileName() + " reads back"); continue; }
            AudioBuffer<float> b (1, (int) rd->lengthInSamples);
            rd->read (&b, 0, (int) rd->lengthInSamples, 0, true, false);
            float worst = 0.0f;
            for (int i = 0; i < b.getNumSamples(); ++i)
            {
                const bool gap = chosen[k] == 5 && i >= 10 * block && i < 11 * block;   // the missing block is silence
                worst = jmax (worst, std::abs (b.getSample (0, i) - (gap ? 0.0f : tone (chosen[k], i))));
            }
            check (rd->lengthInSamples == 750 * block && rd->bitsPerSample == 24 && rd->numChannels == 1 && rd->sampleRate == rate && worst < 1.0e-5f,
                   files[k].getFileName() + ": " + String (rd->lengthInSamples) + " samples, " + String (rd->bitsPerSample) + " bit, input "
                       + String (chosen[k] + 1) + "'s tone, max error " + String (worst, 7));
        }
    }
    {   // stopped while the audio thread keeps writing: no crash, whole blocks on disk
        Recorder r;
        r.start (folder, chosen, names, rate);
        std::atomic<bool> run { true };
        std::atomic<int64> fed { 0 };
        std::thread audio ([&] { feed (r, run, -1, fed); });
        Thread::sleep (300);
        const auto where = r.takeFolder();
        r.stop();
        Thread::sleep (50);
        const int64 afterStop = fed.load();
        Thread::sleep (50);
        run = false;
        audio.join();
        WavAudioFormat wav;
        auto files = where.findChildFiles (File::findFiles, false, "*.wav");
        bool whole = files.size() == 4;
        int64 len = -1;
        for (auto& f : files)
            if (std::unique_ptr<AudioFormatReader> rd (wav.createReaderFor (f.createInputStream().release(), true)); rd != nullptr)
            {
                whole = whole && rd->lengthInSamples > 0 && rd->lengthInSamples % block == 0 && (len < 0 || rd->lengthInSamples == len);
                len = rd->lengthInSamples;
            }
            else whole = false;
        check (whole && afterStop > len, "stopped mid-stream: 4 files of " + String (len) + " samples, all the same length, the stream went on after");
    }
    {   // FLAC: lossless, so the same tones come back exactly
        Recorder r;
        Options o;
        o.format = Format::flac;
        const auto error = r.start (folder, chosen, names, rate, o);
        check (error.isEmpty(), "FLAC take started" + (error.isEmpty() ? String() : ": " + error));
        std::atomic<bool> run { true };
        std::atomic<int64> fed { 0 };
        std::thread audio ([&] { feed (r, run, 375, fed); });
        audio.join();
        const auto where = r.takeFolder();
        r.stop();
        auto files = where.findChildFiles (File::findFiles, false, "*.flac");
        files.sort();
        FlacAudioFormat flacFormat;
        bool exact = files.size() == 4;
        String detail;
        for (int k = 0; k < files.size() && k < 4; ++k)
        {
            std::unique_ptr<AudioFormatReader> rd (flacFormat.createReaderFor (files[k].createInputStream().release(), true));
            if (rd == nullptr) { exact = false; continue; }
            AudioBuffer<float> b (1, (int) rd->lengthInSamples);
            rd->read (&b, 0, (int) rd->lengthInSamples, 0, true, false);
            float worst = 0.0f;
            for (int i = 0; i < b.getNumSamples(); ++i)
            {
                const bool gap = chosen[k] == 5 && i >= 10 * block && i < 11 * block;
                worst = jmax (worst, std::abs (b.getSample (0, i) - (gap ? 0.0f : tone (chosen[k], i))));
            }
            exact = exact && rd->lengthInSamples == 375 * block && rd->bitsPerSample == 24 && worst < 1.0e-5f;
            detail << files[k].getFileName() << " " << String (files[k].getSize() / 1024) << " KB  ";
        }
        check (exact, "4 FLAC files, 24 bit, each input's tone exactly (" + detail.trim() + ")");
    }
   #if LIVERIG_HAS_MP3 && JUCE_USE_MP3AUDIOFORMAT
    {   // MP3: lossy, so the check is that each file decodes to its input's tone, at about the right level
        Recorder r;
        Options o;
        o.format = Format::mp3;
        o.mp3Kbps = 192;
        const auto error = r.start (folder, chosen, names, rate, o);
        check (error.isEmpty(), "MP3 take started" + (error.isEmpty() ? String() : ": " + error));
        std::atomic<bool> run { true };
        std::atomic<int64> fed { 0 };
        std::thread audio ([&] { feed (r, run, 750, fed); });
        audio.join();
        const auto where = r.takeFolder();
        r.stop();
        auto files = where.findChildFiles (File::findFiles, false, "*.mp3");
        files.sort();
        MP3AudioFormat mp3Format;
        bool good = files.size() == 4;
        String detail;
        for (int k = 0; k < files.size() && k < 4; ++k)
        {
            std::unique_ptr<AudioFormatReader> rd (mp3Format.createReaderFor (files[k].createInputStream().release(), true));
            if (rd == nullptr) { good = false; continue; }
            AudioBuffer<float> b (1, (int) rd->lengthInSamples);
            rd->read (&b, 0, (int) rd->lengthInSamples, 0, true, false);
            // the level of the input's frequency against its neighbours' (Goertzel), over the steady middle
            auto power = [&] (double hz)
            {
                const double w = MathConstants<double>::twoPi * hz / rate, c = 2.0 * std::cos (w);
                double s1 = 0, s2 = 0;
                const int from = b.getNumSamples() / 4, to = b.getNumSamples() * 3 / 4;
                for (int i = from; i < to; ++i) { const double s0 = b.getSample (0, i) + c * s1 - s2; s2 = s1; s1 = s0; }
                return (s1 * s1 + s2 * s2 - c * s1 * s2) / (double) (to - from);
            };
            const double own = power (100.0 * (chosen[k] + 1)), other = power (100.0 * (chosen[k] + 1) + 150.0);
            const double kbps = (double) files[k].getSize() * 8.0 / 4.0 / 1000.0;
            // lossy: the level checked as RMS (0.5 peak = 0.354 RMS) within 0.3 dB; peaks carry the coding noise
            const float rmsDb = Decibels::gainToDecibels (b.getRMSLevel (0, b.getNumSamples() / 4, b.getNumSamples() / 2) / 0.35355f);
            const bool ok = own > other * 1000.0 && std::abs (rmsDb) < 0.3f
                            && kbps > 150.0 && kbps < 240.0 && rd->sampleRate == rate;
            good = good && ok;
            detail << files[k].getFileName() << " " << String (roundToInt (kbps)) << " kbps, tone " << String (10.0 * std::log10 (own / jmax (1.0e-20, other)), 0) << " dB over its neighbour, level "
                   << String (rmsDb, 2) << " dB RMS" << ", " << String (rd->sampleRate) << " Hz, " << String (rd->lengthInSamples) << " samples" << (ok ? "" : " (bad)") << ";  ";
        }
        check (good, "4 MP3 files, each decodes to its input's tone (" + detail.trim() + ")");
        // the gain correction holds across the band: tones from 1 to 12 kHz come back at their level
        {
            String levels;
            bool flat = true;
            for (const double hz : { 1000.0, 6000.0, 12000.0 })
            {
                MemoryBlock encoded;
                {
                    Mp3Writer w (new MemoryOutputStream (encoded, false), rate, 192);
                    std::vector<float> x ((size_t) rate * 2);
                    for (size_t i = 0; i < x.size(); ++i) x[i] = 0.5f * (float) std::sin (MathConstants<double>::twoPi * hz * (double) i / rate);
                    const float* p = x.data();
                    w.write (reinterpret_cast<const int**> (&p), (int) x.size());
                }
                std::unique_ptr<AudioFormatReader> rd (mp3Format.createReaderFor (new MemoryInputStream (encoded, false), true));
                if (rd == nullptr) { flat = false; continue; }
                AudioBuffer<float> b (1, (int) rd->lengthInSamples);
                rd->read (&b, 0, (int) rd->lengthInSamples, 0, true, false);
                const float db = Decibels::gainToDecibels (b.getRMSLevel (0, b.getNumSamples() / 4, b.getNumSamples() / 2) / 0.35355f);
                flat = flat && std::abs (db) < 0.5f;
                levels << String (hz / 1000.0, 0) << " kHz " << String (db, 2) << " dB  ";
            }
            check (flat, "MP3 level across the band within 0.5 dB (" + levels.trim() + ")");
        }        Options at96;
        at96.format = Format::mp3;
        check (Recorder::check (at96, 96000.0).isNotEmpty(), "MP3 at 96 kHz is refused (shine: 32 / 44.1 / 48 kHz)");
    }
   #endif
    {   // a folder that can't be written
        Recorder r;
        const auto error = r.start (File ("Z:\\no\\such\\drive"), chosen, names, rate);
        check (error.isNotEmpty() && ! r.isRecording(), "an unwritable folder is refused");
        check (r.start (folder, {}, {}, rate).isNotEmpty(), "no inputs chosen is refused");
    }
    report << (failures == 0 ? "PASS" : "FAIL") << ": " << failures << " failure(s)" << newLine;
    folder.getChildFile ("report.txt").replaceWithText (report);
    return failures;
}
