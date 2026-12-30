#pragma once
#include <juce_audio_formats/juce_audio_formats.h>
#include <array>
#include <atomic>
#include <functional>

// Multitrack recording of the audio device's inputs: one mono file per chosen input (24-bit WAV or FLAC, or MP3 when
// the build has the encoder: LIVERIG_HAS_MP3), in a new folder per take
// ("LiveRig 2026-11-03 21-14-05"). The audio thread hands each block to the files' disk thread (a FIFO of a few
// seconds per file) and never waits on storage. While a take runs the engine runs no plugins, no mixing and sends
// silence out (Engine.cpp), so the whole machine is for the recording.
class Recorder
{
public:
    Recorder();
    ~Recorder();

    enum class Format { wav, flac, mp3 };
    struct Options
    {
        Format format = Format::wav;
        int mp3Kbps = 320;
    };
    static bool hasMp3();                                     // this build has the MP3 encoder
    static juce::String extension (Format);                   // ".wav", ".flac", ".mp3"
    static double bytesPerSecond (const Options&, double rate);   // per file, for the time-left estimate (FLAC: a guess)
    static juce::String describe (const Options&);            // "WAV 24 bits", "FLAC 24 bits", "MP3 320 kbps"
    static juce::String check (const Options&, double rate);  // why it can't record at this rate, or empty

    // message thread. inputs: indices into the device's active inputs (the callback's order), names: their file names
    juce::String start (const juce::File& folder, const juce::Array<int>& inputs, const juce::StringArray& names, double rate,
                        const Options&);   // error, or empty
    juce::String start (const juce::File& folder, const juce::Array<int>& inputs, const juce::StringArray& names, double rate)
    {
        return start (folder, inputs, names, rate, Options());   // WAV
    }
    void stop();   // finishes the files (what's left in the FIFOs goes to disk first)
    bool isRecording() const { return take.load() != nullptr || (mirror.active && mirror.recording); }
    juce::int64 samplesRecorded() const;
    int droppedBlocks() const;   // blocks the disk couldn't keep up with (lost)
    juce::File takeFolder() const;
    double takeRate() const;

    // input levels for the meters, while metering is on (the recording panel is open, or a take runs)
    std::atomic<bool> metering { false };
    float takePeak (int input) { return input >= 0 && input < (int) peaks.size() ? peaks[(size_t) input].exchange (0.0f) : 0.0f; }
    float peekPeak (int input) const { return input >= 0 && input < (int) peaks.size() ? peaks[(size_t) input].load() : 0.0f; }   // without taking it

    // audio thread: every block, before anything else
    void write (const float* const* in, int numIn, int numSamples);

    // remote control: on the controlling device the takes run on the controlled one. start() and stop() go there, and
    // what the recorder reports (recording, time, folder, space, input levels) is what that device sent
    struct Mirror
    {
        bool active = false, recording = false;
        juce::int64 samples = 0, freeBytes = 0;
        double rate = 0.0;
        int dropped = 0;
        juce::String takeFolder, folder;   // on the controlled device
        std::function<juce::String (const juce::Array<int>&, const juce::StringArray&, const Options&)> start;
        std::function<void()> stop;
    } mirror;
    void setMirrorPeak (int input, float v)
    {
        if (input >= 0 && input < (int) peaks.size() && v > peaks[(size_t) input].load()) peaks[(size_t) input].store (v);
    }

    // a folder that can be written to (made if missing); false = read-only, missing permission or not a folder
    static bool canWriteTo (const juce::File& folder);

    // --test-recorder <folder>: takes fed from a thread standing in for the audio callback, read back; returns failures
    static int selfTest (const juce::File& folder);

private:
    struct Take;
    std::atomic<Take*> take { nullptr };
    mutable std::atomic<int> users { 0 };   // the audio thread inside write(): stop() waits for it to leave
    juce::TimeSliceThread disk { "LiveRig recorder" };
    std::array<std::atomic<float>, 256> peaks {};
    std::vector<float> zeros;       // an input that went away records silence
};
