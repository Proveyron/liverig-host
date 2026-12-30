#include "Aes67.h"
#include <chrono>
#include <map>

using namespace juce;

bool aes67JoinGroup (int socket, const char* group, const char* localInterface);   // Aes67Net.cpp
bool aes67SendFrom (int socket, const char* localInterface, int ttl);

namespace
{
constexpr int rate = Aes67DeviceType::sampleRate;
constexpr int packetSamples = 48;          // 1 ms packets (AES67's default ptime)
constexpr const char* sapGroup = "239.255.255.255";
constexpr int sapPort = 9875;

//==============================================================================
// One audio stream announced on the network.
struct StreamInfo
{
    String name, group, origin;
    int port = 0, payloadType = 0, channels = 0, bytesPerSample = 3;
    double lastSeen = 0;
    bool valid() const { return group.isNotEmpty() && port > 0 && channels > 0; }
};

StreamInfo parseSdp (const String& sdp)
{
    StreamInfo s;
    for (auto line : StringArray::fromLines (sdp))
    {
        line = line.trim();
        if (line.startsWith ("s=")) s.name = line.substring (2).trim();
        else if (line.startsWith ("o=")) s.origin = StringArray::fromTokens (line.substring (2), " ", {})[5];
        else if (line.startsWith ("c=IN IP4 ")) s.group = line.substring (9).upToFirstOccurrenceOf ("/", false, false).trim();
        else if (line.startsWith ("m=audio "))
        {
            auto t = StringArray::fromTokens (line.substring (8), " ", {});
            s.port = t[0].getIntValue();
            s.payloadType = t[2].getIntValue();
        }
        else if (line.startsWith ("a=rtpmap:"))
        {
            // a=rtpmap:97 L24/48000/8
            const auto enc = line.fromFirstOccurrenceOf (" ", false, false);
            auto parts = StringArray::fromTokens (enc, "/", {});
            if (parts[1].getIntValue() != rate)
                return {};   // 48 kHz only
            s.bytesPerSample = parts[0].equalsIgnoreCase ("L16") ? 2 : (parts[0].equalsIgnoreCase ("L24") ? 3 : 0);
            s.channels = parts.size() > 2 ? parts[2].getIntValue() : 1;
            if (s.bytesPerSample == 0)
                return {};
        }
    }
    if (s.name.isEmpty()) s.name = s.group;
    return s;
}

//==============================================================================
// Listens for SAP announcements on every local interface.
class Discovery : private Thread
{
public:
    Discovery() : Thread ("AES67 discovery")
    {
        socket.setEnablePortReuse (true);
        if (socket.bindToPort (sapPort))
        {
            for (auto& ip : IPAddress::getAllAddresses (false))
                if (! ip.isNull() && ip.toString() != "127.0.0.1")
                    aes67JoinGroup (socket.getRawSocketHandle(), sapGroup, ip.toString().toRawUTF8());
            startThread();
        }
    }

    ~Discovery() override
    {
        signalThreadShouldExit();
        socket.shutdown();
        stopThread (2000);
    }

    std::vector<StreamInfo> streams (const StringArray& ownAddresses) const
    {
        const ScopedLock sl (lock);
        std::vector<StreamInfo> out;
        const double now = Time::getMillisecondCounterHiRes() / 1000.0;
        for (auto& [key, s] : found)
            if (now - s.lastSeen < 300.0 && ! ownAddresses.contains (s.origin))   // not our own streams
                out.push_back (s);
        return out;
    }

private:
    void run() override
    {
        HeapBlock<uint8> buf (2048);
        while (! threadShouldExit())
        {
            if (socket.waitUntilReady (true, 200) != 1)
                continue;
            String from;
            int fromPort = 0;
            const int n = socket.read (buf, 2048, false, from, fromPort);
            if (n < 8 || (buf[0] >> 5) != 1)
                continue;   // SAP version 1
            const bool deletion = (buf[0] & 0x04) != 0, ipv6 = (buf[0] & 0x10) != 0;
            int pos = 4 + (ipv6 ? 16 : 4) + buf[1] * 4;   // header, origin, auth
            if (pos >= n)
                continue;
            String text (CharPointer_UTF8 ((const char*) buf.get() + pos), CharPointer_UTF8 ((const char*) buf.get() + n));
            if (! text.startsWith ("v=0"))   // optional payload type ("application/sdp\0") first
                text = text.fromFirstOccurrenceOf ("v=0", true, false);
            const auto key = from + "/" + String ((int) buf[2] << 8 | buf[3]);
            const ScopedLock sl (lock);
            if (deletion)
            {
                found.erase (key);
                continue;
            }
            auto info = parseSdp (text);
            if (! info.valid())
                continue;
            info.lastSeen = Time::getMillisecondCounterHiRes() / 1000.0;
            found[key] = info;
        }
    }

    DatagramSocket socket;
    CriticalSection lock;
    std::map<String, StreamInfo> found;
};

std::shared_ptr<Discovery> sharedDiscovery()
{
    static std::weak_ptr<Discovery> instance;
    auto d = instance.lock();
    if (d == nullptr)
    {
        d = std::make_shared<Discovery>();
        instance = d;
    }
    return d;
}

//==============================================================================
// Receives one stream into a ring buffer indexed by RTP timestamp, and plays it out at the
// sender's rate: the read position keeps a fixed distance behind the newest packet, nudged
// slowly (resampling) so the two clocks never drift apart.
class Receiver : private Thread
{
public:
    Receiver (const StreamInfo& s, const String& iface) : Thread ("AES67 receive"), info (s)
    {
        ring.assign ((size_t) (info.channels * ringSize), 0.0f);
        socket.setEnablePortReuse (true);
       #if JUCE_WINDOWS
        const bool bound = socket.bindToPort (info.port);
       #else
        const bool bound = socket.bindToPort (info.port, info.group);   // only this group's packets
       #endif
        if (bound && aes67JoinGroup (socket.getRawSocketHandle(), info.group.toRawUTF8(), iface.toRawUTF8()))
            startThread (Priority::highest);
    }

    ~Receiver() override
    {
        signalThreadShouldExit();
        socket.shutdown();
        stopThread (2000);
    }

    int channels() const { return info.channels; }
    bool hasData() const { return started.load(); }
    uint32 newest() const { return latest.load(); }

    // n samples of every channel into dest[firstChannel...], playing out target samples behind the newest packet
    void read (float* const* dest, int firstChannel, int numDest, int n, int target)
    {
        if (! started)
        {
            for (int c = 0; c < info.channels && firstChannel + c < numDest; ++c)
                if (dest[firstChannel + c] != nullptr)
                    FloatVectorOperations::clear (dest[firstChannel + c], n);
            return;
        }
        const double newestTs = (double) latest.load();
        double distance = newestTs - readPos;
        if (! primed || distance < n || distance > ringSize - 2 * n)
        {
            readPos = newestTs - target;   // first read, or the buffer ran dry / overflowed: start again
            primed = true;
            distance = target;
        }
        // keep the distance at the target: at most +-0.2% speed change
        ratio = 1.0 + jlimit (-0.002, 0.002, (distance - target) / (double) target * 0.002);
        for (int i = 0; i < n; ++i)
        {
            const double p = readPos + i * ratio;
            const auto i0 = (uint32) (int64) std::floor (p);
            const float frac = (float) (p - std::floor (p));
            const size_t a = (size_t) (i0 & (ringSize - 1)), b = (size_t) ((i0 + 1) & (ringSize - 1));
            for (int c = 0; c < info.channels && firstChannel + c < numDest; ++c)
                if (auto* d = dest[firstChannel + c])
                {
                    const float* r = ring.data() + (size_t) c * ringSize;
                    d[i] = r[a] + frac * (r[b] - r[a]);
                }
        }
        readPos += n * ratio;
    }

private:
    static constexpr int ringSize = 1 << 14;   // samples per channel (~340 ms)

    void run() override
    {
        HeapBlock<uint8> buf (9000);
        const int frameBytes = info.channels * info.bytesPerSample;
        while (! threadShouldExit())
        {
            if (socket.waitUntilReady (true, 200) != 1)
                continue;
            String from;
            int fromPort = 0;
            const int n = socket.read (buf, 9000, false, from, fromPort);
            if (n < 12 || (buf[0] >> 6) != 2 || (buf[1] & 0x7f) != info.payloadType)
                continue;
            int pos = 12 + (buf[0] & 0x0f) * 4;
            if (buf[0] & 0x10)   // header extension
                pos += 4 + ((buf[pos + 2] << 8) | buf[pos + 3]) * 4;
            const uint32 ts = ((uint32) buf[4] << 24) | ((uint32) buf[5] << 16) | ((uint32) buf[6] << 8) | buf[7];
            const uint32 ssrcNow = ((uint32) buf[8] << 24) | ((uint32) buf[9] << 16) | ((uint32) buf[10] << 8) | buf[11];
            if (ssrc != 0 && ssrcNow != ssrc)
                continue;   // another sender on the same group and port
            ssrc = ssrcNow;
            const int frames = (n - pos) / frameBytes;
            for (int f = 0; f < frames; ++f)
            {
                const uint8* p = buf + pos + f * frameBytes;
                const size_t idx = (size_t) ((ts + (uint32) f) & (ringSize - 1));
                for (int c = 0; c < info.channels; ++c, p += info.bytesPerSample)
                {
                    float v;
                    if (info.bytesPerSample == 3)
                        v = (float) (int32) (((uint32) p[0] << 24) | ((uint32) p[1] << 16) | ((uint32) p[2] << 8)) / 2147483648.0f;
                    else
                        v = (float) (int16) (((uint16) p[0] << 8) | p[1]) / 32768.0f;
                    ring[(size_t) c * ringSize + idx] = v;
                }
            }
            const uint32 end = ts + (uint32) frames;
            if (! started || (int32) (end - latest.load()) > 0)
                latest = end;
            started = true;
        }
    }

    StreamInfo info;
    DatagramSocket socket;
    std::vector<float> ring;
    std::atomic<uint32> latest { 0 };
    std::atomic<bool> started { false };
    uint32 ssrc = 0;
    double readPos = 0, ratio = 1.0;
    bool primed = false;
};

//==============================================================================
// One outgoing 8-channel stream: L24, 1 ms packets, to its own multicast group.
class Sender
{
public:
    Sender (int index, const String& iface, const String& hostName) : localIP (iface)
    {
        auto bytes = StringArray::fromTokens (iface, ".", {});
        group = "239.69." + String (bytes[3].getIntValue()) + "." + String (index + 1);
        name = "LiveRig " + hostName + " " + String (index * Aes67DeviceType::channelsPerStream + 1) + "-"
             + String ((index + 1) * Aes67DeviceType::channelsPerStream);
        ssrc = Random::getSystemRandom().nextInt() | 1;
        sessionId = (uint32) Random::getSystemRandom().nextInt (1 << 30);
        socket.bindToPort (0, iface);
        aes67SendFrom (socket.getRawSocketHandle(), iface.toRawUTF8(), 15);
    }

    // n samples of channelsPerStream channels (null = silence), starting at RTP time ts
    void write (const float* const* src, int n, uint32 ts)
    {
        constexpr int ch = Aes67DeviceType::channelsPerStream;
        for (int i = 0; i < n; ++i)
        {
            if (fill == 0)
                packetTs = ts + (uint32) i;
            uint8* p = packet + 12 + fill * ch * 3;
            for (int c = 0; c < ch; ++c, p += 3)
            {
                const float v = src[c] != nullptr ? jlimit (-1.0f, 1.0f, src[c][i]) : 0.0f;
                const auto s = (int32) (v * 8388607.0f);
                p[0] = (uint8) (s >> 16);
                p[1] = (uint8) (s >> 8);
                p[2] = (uint8) s;
            }
            if (++fill == packetSamples)
                flush();
        }
    }

    String sdp() const
    {
        String s;
        s << "v=0\r\n"
          << "o=- " << (int64) sessionId << " 1 IN IP4 " << localIP << "\r\n"
          << "s=" << name << "\r\n"
          << "c=IN IP4 " << group << "/15\r\n"
          << "t=0 0\r\n"
          << "a=clock-domain:PTPv2 0\r\n"
          << "m=audio 5004 RTP/AVP 97\r\n"
          << "a=rtpmap:97 L24/48000/" << Aes67DeviceType::channelsPerStream << "\r\n"
          << "a=ptime:1\r\n"
          << "a=ts-refclk:ptp=traceable\r\n"
          << "a=mediaclk:direct=0\r\n"
          << "a=sendonly\r\n";
        return s;
    }

    uint32 id() const { return sessionId; }

private:
    void flush()
    {
        packet[0] = 0x80;
        packet[1] = 97;
        packet[2] = (uint8) (seq >> 8);
        packet[3] = (uint8) seq;
        for (int b = 0; b < 4; ++b)
        {
            packet[4 + b] = (uint8) (packetTs >> (24 - 8 * b));
            packet[8 + b] = (uint8) ((uint32) ssrc >> (24 - 8 * b));
        }
        socket.write (group, 5004, packet, 12 + packetSamples * Aes67DeviceType::channelsPerStream * 3);
        ++seq;
        fill = 0;
    }

    DatagramSocket socket;
    String localIP, group, name;
    uint8 packet[12 + packetSamples * Aes67DeviceType::channelsPerStream * 3] {};
    int fill = 0;
    uint16 seq = 0;
    int32 ssrc = 0;
    uint32 sessionId = 0, packetTs = 0;
};

//==============================================================================
class Aes67Device : public AudioIODevice, private Thread
{
public:
    Aes67Device (const String& name, const String& ip)
        : AudioIODevice (name, "AES67 (rede)"), Thread ("AES67 clock"), iface (ip), discovery (sharedDiscovery())
    {
        // the streams on the network now become this device's inputs
        StringArray own;
        own.add (iface);
        streams = discovery->streams (own);
        for (auto& s : streams)
            for (int c = 0; c < s.channels && inputNames.size() < Aes67DeviceType::maxInputChannels; ++c)
                inputNames.add (s.name + " " + String (c + 1));
        for (int c = 0; c < Aes67DeviceType::outputChannels; ++c)
            outputNames.add ("AES67 OUT " + String (c + 1));
    }

    ~Aes67Device() override { close(); }

    StringArray getOutputChannelNames() override { return outputNames; }
    StringArray getInputChannelNames() override { return inputNames; }
    Array<double> getAvailableSampleRates() override { return { (double) rate }; }
    Array<int> getAvailableBufferSizes() override { return { 48, 96, 144, 192, 240, 288, 480, 960 }; }
    int getDefaultBufferSize() override { return 240; }

    String open (const BigInteger& inputs, const BigInteger& outputs, double, int bufferSize) override
    {
        close();
        block = bufferSize > 0 ? bufferSize : getDefaultBufferSize();
        activeIn = inputs;
        activeIn.setRange (inputNames.size(), jmax (0, activeIn.getHighestBit() + 1 - inputNames.size()), false);
        activeOut = outputs;
        activeOut.setRange (outputNames.size(), jmax (0, activeOut.getHighestBit() + 1 - outputNames.size()), false);

        // a receiver for every stream with an active channel
        int first = 0;
        for (auto& s : streams)
        {
            bool used = false;
            for (int c = 0; c < s.channels; ++c)
                used = used || activeIn[first + c];
            receivers.push_back ({ used ? std::make_unique<Receiver> (s, iface) : nullptr, first });
            first += s.channels;
        }
        // a sender for every group of 8 outputs with an active channel
        for (int g = 0; g < Aes67DeviceType::outputChannels / Aes67DeviceType::channelsPerStream; ++g)
        {
            bool used = false;
            for (int c = 0; c < Aes67DeviceType::channelsPerStream; ++c)
                used = used || activeOut[g * Aes67DeviceType::channelsPerStream + c];
            senders.push_back (used ? std::make_unique<Sender> (g, iface, SystemStats::getComputerName()) : nullptr);
        }
        sap.bindToPort (0, iface);
        aes67SendFrom (sap.getRawSocketHandle(), iface.toRawUTF8(), 15);

        inBuf.setSize (jmax (1, inputNames.size()), block);
        outBuf.setSize (Aes67DeviceType::outputChannels, block);
        isOpen_ = true;
        return {};
    }

    void close() override
    {
        stop();
        sendSap (true);
        receivers.clear();
        senders.clear();
        isOpen_ = false;
    }

    bool isOpen() override { return isOpen_; }
    void start (AudioIODeviceCallback* cb) override
    {
        if (! isOpen_ || cb == nullptr)
            return;
        cb->audioDeviceAboutToStart (this);
        {
            const ScopedLock sl (cbLock);
            callback = cb;
        }
        startThread (Priority::highest);
    }

    void stop() override
    {
        stopThread (2000);
        AudioIODeviceCallback* old = nullptr;
        {
            const ScopedLock sl (cbLock);
            old = callback;
            callback = nullptr;
        }
        if (old != nullptr)
            old->audioDeviceStopped();
    }

    bool isPlaying() override { return isThreadRunning(); }
    String getLastError() override { return {}; }
    int getCurrentBufferSizeSamples() override { return block; }
    double getCurrentSampleRate() override { return rate; }
    int getCurrentBitDepth() override { return 24; }
    BigInteger getActiveOutputChannels() const override { return activeOut; }
    BigInteger getActiveInputChannels() const override { return activeIn; }
    int getOutputLatencyInSamples() override { return block + packetSamples; }
    int getInputLatencyInSamples() override { return targetDelay(); }
    int getXRunCount() const noexcept override { return xruns; }

private:
    int targetDelay() const { return jmax (480, 2 * block); }   // at least 10 ms of network jitter room

    void sendSap (bool deletion)
    {
        for (auto& s : senders)
        {
            if (s == nullptr)
                continue;
            MemoryOutputStream m;
            m.writeByte ((char) (0x20 | (deletion ? 0x04 : 0)));   // V=1, IPv4, announce / delete
            m.writeByte (0);
            m.writeShortBigEndian ((short) (s->id() & 0xffff));
            for (auto b : StringArray::fromTokens (iface, ".", {}))
                m.writeByte ((char) b.getIntValue());
            m.write ("application/sdp", 16);   // with its terminating zero
            m.writeString (s->sdp());
            sap.write (sapGroup, sapPort, m.getData(), (int) m.getDataSize() - 1);
        }
    }

    void run() override
    {
        using clock = std::chrono::steady_clock;
        const auto period = std::chrono::nanoseconds ((int64) block * 1000000000 / rate);
        auto next = clock::now();
        double lastSap = 0;
        bool txAligned = false;
        uint32 txTs = (uint32) Random::getSystemRandom().nextInt();

        Array<const float*> ins;
        Array<float*> outs;
        while (! threadShouldExit())
        {
            next += period;
            const auto now = clock::now();
            if (now > next + 10 * period)
            {
                next = now;   // fell far behind (device was busy): don't try to catch up
                ++xruns;
            }
            std::this_thread::sleep_until (next);

            // network -> input buffers (only active channels, packed, as AudioIODeviceCallback expects)
            inBuf.clear();
            for (auto& [rx, first] : receivers)
                if (rx != nullptr)
                    rx->read (inBuf.getArrayOfWritePointers(), first, inBuf.getNumChannels(), block, targetDelay());
            ins.clearQuick();
            for (int c = 0; c < inputNames.size(); ++c)
                if (activeIn[c])
                    ins.add (inBuf.getReadPointer (c));
            outBuf.clear();
            outs.clearQuick();
            for (int c = 0; c < Aes67DeviceType::outputChannels; ++c)
                if (activeOut[c])
                    outs.add (outBuf.getWritePointer (c));

            {
                const ScopedLock sl (cbLock);
                if (callback != nullptr)
                    callback->audioDeviceIOCallbackWithContext (ins.getRawDataPointer(), ins.size(), outs.getRawDataPointer(), outs.size(),
                                                                block, {});
            }

            // RTP time follows the first received stream's clock (PTP-based for Dante/AES67 senders)
            for (auto& [rx, first] : receivers)
                if (rx != nullptr && rx->hasData())
                {
                    const uint32 ref = rx->newest();
                    if (! txAligned || std::abs ((int32) (ref - txTs)) > 4 * block + 480)
                    {
                        txTs = ref;
                        txAligned = true;
                    }
                    break;
                }

            // output buffers -> network, 8 channels per stream
            for (size_t g = 0; g < senders.size(); ++g)
                if (senders[g] != nullptr)
                {
                    const float* src[Aes67DeviceType::channelsPerStream] {};
                    for (int c = 0; c < Aes67DeviceType::channelsPerStream; ++c)
                    {
                        const int ch = (int) g * Aes67DeviceType::channelsPerStream + c;
                        src[c] = activeOut[ch] ? outBuf.getReadPointer (ch) : nullptr;
                    }
                    senders[g]->write (src, block, txTs);
                }
            txTs += (uint32) block;

            const double t = Time::getMillisecondCounterHiRes() / 1000.0;
            if (t - lastSap > 30.0)
            {
                sendSap (false);
                lastSap = t;
            }
        }
    }

    String iface;
    std::shared_ptr<Discovery> discovery;
    std::vector<StreamInfo> streams;
    StringArray inputNames, outputNames;
    BigInteger activeIn, activeOut;
    std::vector<std::pair<std::unique_ptr<Receiver>, int>> receivers;   // receiver, its first input channel
    std::vector<std::unique_ptr<Sender>> senders;
    DatagramSocket sap;
    AudioBuffer<float> inBuf, outBuf;
    CriticalSection cbLock;
    AudioIODeviceCallback* callback = nullptr;
    int block = 240, xruns = 0;
    bool isOpen_ = false;
};
}

//==============================================================================
Aes67DeviceType::Aes67DeviceType() : AudioIODeviceType ("AES67 (rede)") {}
Aes67DeviceType::~Aes67DeviceType() = default;

void Aes67DeviceType::scanForDevices()
{
    sharedDiscovery();   // start listening for streams as early as possible
    names.clear();
    addresses.clear();
    for (auto& ip : IPAddress::getAllAddresses (false))
    {
        const auto s = ip.toString();
        if (ip.isNull() || s == "127.0.0.1")
            continue;
        names.add ("AES67 - " + s);
        addresses.add (s);
    }
}

StringArray Aes67DeviceType::getDeviceNames (bool) const { return names; }
int Aes67DeviceType::getDefaultDeviceIndex (bool) const { return 0; }

int Aes67DeviceType::getIndexOfDevice (AudioIODevice* d, bool) const
{
    return d == nullptr ? -1 : names.indexOf (d->getName());
}

AudioIODevice* Aes67DeviceType::createDevice (const String& outputName, const String& inputName)
{
    const int i = names.indexOf (outputName.isNotEmpty() ? outputName : inputName);
    return i >= 0 ? new Aes67Device (names[i], addresses[i]) : nullptr;
}
