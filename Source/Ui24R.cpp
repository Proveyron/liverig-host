#include "Ui24R.h"
#include <vector>
#include <cmath>
#include <limits>

using namespace juce;

namespace
{
    String randomKey()
    {
        MemoryBlock key (16);
        Random::getSystemRandom().fillBitsRandomly (key.getData(), key.getSize());
        return Base64::toBase64 (key.getData(), key.getSize());
    }
}

Ui24RClient::Ui24RClient (File settingsFile) : Thread ("LiveRig Ui24R"), settings (std::move (settingsFile))
{
    for (auto& g : gains) g.store (std::numeric_limits<float>::quiet_NaN());
    if (settings.existsAsFile())
        saved = settings.loadFileAsString().trim();
    if (saved.isEmpty()) saved = "192.168.1.27";   // the console we use on this network
}

Ui24RClient::~Ui24RClient()
{
    disconnect();
}

void Ui24RClient::connectTo (const String& ip)
{
    const auto target = ip.trim();
    if (target.isEmpty()) return;
    disconnect();
    ipNow = target;
    saveIp (target);
    wanted = true;
    {
        const ScopedLock sl (queueLock);
        queued.clear();
    }
    for (auto& g : gains) g.store (std::numeric_limits<float>::quiet_NaN());
    setStatus ("conectando a " + target + "...");
    startThread (Thread::Priority::normal);
}

void Ui24RClient::disconnect()
{
    wanted = false;
    socket.close();
    signalThreadShouldExit();
    stopThread (2500);
    connected = false;
    {
        const ScopedLock sl (queueLock);
        queued.clear();
    }
    setStatus ("UI24R desconectado");
}

String Ui24RClient::currentIp() const { return ipNow; }

String Ui24RClient::status() const
{
    const ScopedLock sl (statusLock);
    return statusText;
}

void Ui24RClient::setStatus (const String& s)
{
    const ScopedLock sl (statusLock);
    statusText = s;
}

void Ui24RClient::saveIp (const String& ip)
{
    saved = ip;
    settings.getParentDirectory().createDirectory();
    settings.replaceWithText (ip);
}

void Ui24RClient::setGainDb (int hwInput, float db)
{
    if (hwInput < 1 || hwInput > maxInputs) return;
    const float clamped = (float) juce::roundToInt (jlimit (minGainDb, maxGainDb, db));
    gains[(size_t) (hwInput - 1)].store (clamped);
    // never let a comma decimal separator from a localised Windows locale reach the console
    String value = String (valueForDb (clamped), 5);
    value = value.replaceCharacter (',', '.');
    const auto msg = "3:::SETD^hw." + String (hwInput - 1) + ".gain^" + value;
    if (! sendText (msg))
        setStatus ("falha ao enviar ganho para o UI24R");
}

float Ui24RClient::gainDb (int hwInput) const
{
    if (hwInput < 1 || hwInput > maxInputs) return std::numeric_limits<float>::quiet_NaN();
    return gains[(size_t) (hwInput - 1)].load();
}

bool Ui24RClient::hasGain (int hwInput) const
{
    const float g = gainDb (hwInput);
    return std::isfinite (g);
}

bool Ui24RClient::writeAll (StreamingSocket& s, const void* data, int n)
{
    const auto* p = static_cast<const char*> (data);
    int left = n;
    while (left > 0 && ! threadShouldExit())
    {
        if (s.waitUntilReady (false, 1000) <= 0) return false;
        const int wrote = s.write (p, left);
        if (wrote <= 0) return false;
        p += wrote;
        left -= wrote;
    }
    return left == 0;
}

bool Ui24RClient::sendText (const String& text)
{
    if (! socket.isConnected()) return false;
    const ScopedLock sl (queueLock);
    queued.push_back (text);
    return true;
}

void Ui24RClient::sendNow (const String& text)
{
    const ScopedLock sl (sendLock);
    sendFrame (1, text.toRawUTF8(), text.getNumBytesAsUTF8());
}

void Ui24RClient::flushQueue()
{
    for (;;)
    {
        String next;
        {
            const ScopedLock sl (queueLock);
            if (queued.empty()) break;
            next = queued.front();
            queued.erase (queued.begin());
        }
        sendNow (next);
    }
}

bool Ui24RClient::sendRaw (const String& text)
{
    return sendText (text);
}

void Ui24RClient::sendFrame (uint8 opcode, const void* data, int n)
{
    std::vector<uint8> frame;
    frame.push_back ((uint8) (0x80 | opcode));
    if (n < 126)
        frame.push_back ((uint8) (0x80 | n));
    else if (n <= 65535)
    {
        frame.push_back (0x80 | 126);
        frame.push_back ((uint8) (n >> 8));
        frame.push_back ((uint8) (n & 255));
    }
    else
    {
        frame.push_back (0x80 | 127);
        for (int i = 7; i >= 0; --i) frame.push_back ((uint8) ((uint64) n >> (8 * i)));
    }
    uint8 mask[4];
    for (auto& m : mask) m = (uint8) Random::getSystemRandom().nextInt (256);
    frame.insert (frame.end(), mask, mask + 4);
    const auto* p = static_cast<const uint8*> (data);
    for (int i = 0; i < n; ++i) frame.push_back ((uint8) (p[i] ^ mask[i & 3]));
    writeAll (socket, frame.data(), (int) frame.size());
}

bool Ui24RClient::handshake (StreamingSocket& s)
{
    const auto request = "GET / HTTP/1.1\r\nHost: " + ipNow + "\r\n"
                         "Upgrade: websocket\r\nConnection: Upgrade\r\n"
                         "Sec-WebSocket-Key: " + randomKey() + "\r\n"
                         "Sec-WebSocket-Version: 13\r\nOrigin: http://" + ipNow + "\r\n\r\n";
    if (! writeAll (s, request.toRawUTF8(), request.getNumBytesAsUTF8()))
        return false;

    String response;
    char buf[512];
    while (! threadShouldExit() && response.length() < 8192)
    {
        if (s.waitUntilReady (true, 2000) <= 0) return false;
        const int n = s.read (buf, (int) sizeof (buf), false);
        if (n <= 0) return false;
        response += String::fromUTF8 (buf, n);
        if (response.contains ("\r\n\r\n")) break;
    }
    return response.contains ("101");
}

void Ui24RClient::run()
{
    while (! threadShouldExit() && wanted.load())
    {
        socket.close();
        const auto target = ipNow;
        if (target.isEmpty()) { Thread::sleep (500); continue; }
        setStatus ("conectando a " + target + "...");
        if (! socket.connect (target, 80, 3000) || ! handshake (socket))
        {
            setStatus ("sem conexão com " + target);
            socket.close();
            connected = false;
            for (int i = 0; i < 20 && ! threadShouldExit() && wanted.load(); ++i) Thread::sleep (100);
            continue;
        }

        connected = true;
        setStatus ("conectado: " + target);
        rx.clear();
        linePending.clear();
        lastAlive = Time::getMillisecondCounterHiRes();
        sendText ("3:::ALIVE");

        std::vector<uint8> frame;
        while (! threadShouldExit() && wanted.load())
        {
            const int ready = socket.waitUntilReady (true, 50);
            if (ready < 0) break;
            if (ready > 0)
            {
                uint8 buf[8192];
                const int n = socket.read (buf, (int) sizeof (buf), false);
                if (n <= 0) break;
                consume (buf, n);
            }
            flushQueue();
            const double now = Time::getMillisecondCounterHiRes();
            if (now - lastAlive > 3000.0)
            {
                sendText ("3:::ALIVE");
                lastAlive = now;
            }
        }
        connected = false;
        socket.close();
        if (wanted.load() && ! threadShouldExit())
            setStatus ("conexão com " + target + " perdida; tentando de novo...");
    }
    connected = false;
}

void Ui24RClient::consume (const uint8* data, int n)
{
    rx.insert (rx.end(), data, data + n);
    size_t p = 0;
    while (rx.size() - p >= 2)
    {
        const uint8 b0 = rx[p], b1 = rx[p + 1];
        const bool fin = (b0 & 0x80) != 0;
        const int opcode = b0 & 0x0f;
        const bool masked = (b1 & 0x80) != 0;
        uint64 len = b1 & 0x7f;
        size_t hdr = 2;
        if (len == 126)
        {
            if (rx.size() - p < 4) break;
            len = ((uint64) rx[p + 2] << 8) | rx[p + 3];
            hdr = 4;
        }
        else if (len == 127)
        {
            if (rx.size() - p < 10) break;
            len = 0;
            for (int i = 0; i < 8; ++i) len = (len << 8) | rx[p + 2 + i];
            hdr = 10;
        }
        if (len > 8u * 1024u * 1024u) { socket.close(); return; }
        uint8 mask[4] {};
        if (masked)
        {
            if (rx.size() - p < hdr + 4) break;
            for (int i = 0; i < 4; ++i) mask[i] = rx[p + hdr + i];
            hdr += 4;
        }
        if (rx.size() - p < hdr + (size_t) len) break;
        std::vector<uint8> payload ((size_t) len);
        for (size_t i = 0; i < (size_t) len; ++i)
            payload[i] = (uint8) (rx[p + hdr + i] ^ (masked ? mask[i & 3] : 0));
        p += hdr + (size_t) len;

        if (opcode == 1 || opcode == 0)
        {
            if (opcode == 1) message.clear();
            message.insert (message.end(), payload.begin(), payload.end());
            if (fin)
            {
                const String text = String::fromUTF8 ((const char*) message.data(), (int) message.size());
                message.clear();
                linePending += text;
                for (;;)
                {
                    const int split = linePending.indexOfAnyOf ("\r\n");
                    if (split < 0) break;
                    auto line = linePending.substring (0, split);
                    linePending = linePending.substring (split + 1);
                    while (linePending.startsWithChar ('\r') || linePending.startsWithChar ('\n'))
                        linePending = linePending.substring (1);
                    if (line.isNotEmpty()) processLine (line);
                }
            }
        }
        else if (opcode == 8)
        {
            socket.close();
            return;
        }
        else if (opcode == 9)
        {
            const ScopedLock sl (sendLock);
            sendFrame (10, payload.data(), (int) payload.size());
        }
    }
    if (p > 0) rx.erase (rx.begin(), rx.begin() + (long) p);
}

void Ui24RClient::processLine (String line)
{
    line = line.trim();
    if (line.isEmpty()) return;
    // The console concatenates messages and prefixes them with stream markers such as 1::/2::/3:::.
    // Find every hw gain assignment in the text instead of assuming one message per line.
    String rest = line;
    for (;;)
    {
        const int a = rest.indexOf ("SETD^hw.");
        const int b = rest.indexOf ("SETS^hw.");
        int p = -1;
        if (a >= 0 && b >= 0) p = jmin (a, b);
        else p = jmax (a, b);
        if (p < 0) break;
        rest = rest.substring (p + 8);   // after "SETD^hw." / "SETS^hw."
        const int dot = rest.indexOfChar ('.');
        if (dot <= 0) break;
        const int index = rest.substring (0, dot).getIntValue();
        rest = rest.substring (dot);
        if (! rest.startsWith (".gain^")) continue;
        rest = rest.substring (6);
        int end = 0;
        while (end < rest.length())
        {
            const auto ch = rest[end];
            if (! (CharacterFunctions::isDigit (ch) || ch == '.' || ch == '-' || ch == '+' || ch == 'e' || ch == 'E'))
                break;
            ++end;
        }
        if (end > 0 && index >= 0 && index < maxInputs)
        {
            const float db = (float) juce::roundToInt (dbForValue (rest.substring (0, end).getFloatValue()));
            gains[(size_t) index].store (db);
        }
        rest = rest.substring (end);
    }
}

StringArray Ui24RClient::scanLocalNetwork (int timeoutMsPerHost)
{
    StringArray found, prefixes;
    for (auto& a : IPAddress::getAllAddresses (false))
    {
        const auto s = a.toString();
        if (s.startsWith ("127.") || s.startsWith ("169.254.") || ! s.containsChar ('.')) continue;
        auto p = StringArray::fromTokens (s, ".", "");
        if (p.size() != 4) continue;
        const auto prefix = p[0] + "." + p[1] + "." + p[2] + ".";
        prefixes.addIfNotAlreadyThere (prefix);
    }
    for (auto& prefix : prefixes)
        for (int host = 1; host < 255; ++host)
        {
            const auto ip = prefix + String (host);
            StreamingSocket s;
            if (! s.connect (ip, 80, timeoutMsPerHost)) continue;
            const auto req = "GET / HTTP/1.0\r\nHost: " + ip + "\r\n\r\n";
            s.write (req.toRawUTF8(), req.getNumBytesAsUTF8());
            String response;
            char buf[1024];
            if (s.waitUntilReady (true, 250) > 0)
            {
                const int n = s.read (buf, (int) sizeof (buf), false);
                if (n > 0) response = String::fromUTF8 (buf, n);
            }
            const auto lower = response.toLowerCase();
            if (lower.contains ("soundcraft") || lower.contains ("ui24") || lower.contains ("ui16") || lower.contains ("ui12"))
                found.addIfNotAlreadyThere (ip);
        }
    return found;
}
