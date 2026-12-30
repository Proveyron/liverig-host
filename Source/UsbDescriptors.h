#pragma once
#include <cstdint>
#include <map>
#include <vector>

// USB Audio Class 2.0 descriptors: what LiveRig's direct USB driver (UsbAudio.cpp) needs to stream, read from a
// device's raw configuration. Plain C++, so it can be tested without a phone (tools/usb_descriptors_test.cpp).
namespace uac
{
struct Stream
{
    int iface = -1, alt = -1, channels = 0, subslot = 0, bits = 0, terminal = -1;
    bool isFloat = false;
    int ep = -1, maxPacket = 0, interval = 1, fbEp = -1, fbMaxPacket = 4;
};

// clock entities: sources, selectors (the console picks internal/external/word clock) and multipliers
struct Clock
{
    enum Kind { source, selector, multiplier } kind = source;
    int ac = -1;                // the audio control interface it belongs to (requests go there)
    int controls = 0;           // source: bits 0-1 frequency control (1 read-only, 3 programmable)
    std::vector<int> inputs;    // selector: its pins; multiplier: its one source
};

enum class Error { none, notAudio, uac1, noStreams, vendorProtocol };

struct Layout
{
    int acIface = -1;
    bool uac2 = false;
    std::map<int, Clock> clocks;
    std::map<int, int> terminalClock;   // terminal ID -> the clock entity it runs on
    Stream in, out;
    Error error = Error::none;

    // the clock entity a stream's terminal runs on (the first source if the descriptors don't say)
    int clockFor (const Stream& s) const
    {
        const auto t = terminalClock.find (s.terminal);
        if (t != terminalClock.end() && clocks.count (t->second)) return t->second;
        for (auto& [id, c] : clocks) if (c.kind == Clock::source) return id;
        return -1;
    }
};

// interfaces of class audio (1), or vendor-specific (0xFF) ones that still carry audio class descriptors (some
// consoles use those so the computer's own class driver leaves them alone)
inline Layout parse (const std::vector<uint8_t>& d)
{
    Layout L;
    int ifNum = -1, alt = 0, ifClass = 0, ifSub = 0, formatType = 0;
    bool vendorIfaces = false, anyIso = false;
    Stream cur;
    auto finish = [&]
    {
        if (cur.iface < 0 || cur.channels <= 0 || cur.ep < 0 || cur.subslot < 2 || formatType != 1) return;
        auto& slot = (cur.ep & 0x80) ? L.in : L.out;
        if (cur.channels > slot.channels || (cur.channels == slot.channels && cur.bits > slot.bits)) slot = cur;
    };
    for (size_t p = 0; p + 2 <= d.size();)
    {
        const int len = d[p], type = d[p + 1];
        if (len < 2 || p + (size_t) len > d.size()) break;
        const uint8_t* b = &d[p];
        const bool audio = ifClass == 1 || ifClass == 0xFF;
        if (type == 0x04 && len >= 9)   // interface
        {
            finish();
            cur = {};
            formatType = 0;
            ifNum = b[2]; alt = b[3]; ifClass = b[5]; ifSub = b[6];
            if (ifClass == 0xFF) vendorIfaces = true;
            if ((ifClass == 1 || ifClass == 0xFF) && ifSub == 1 && L.acIface < 0) { L.acIface = ifNum; L.uac2 = b[7] == 0x20; }
            if ((ifClass == 1 || ifClass == 0xFF) && ifSub == 2 && alt > 0) { cur.iface = ifNum; cur.alt = alt; }
        }
        else if (type == 0x24 && audio && ifSub == 1 && len >= 4)   // audio control: header, terminals, clocks
        {
            const int id = b[3];
            switch (b[2])
            {
                case 0x01: if (len >= 5 && (b[3] | (b[4] << 8)) >= 0x0200) L.uac2 = true; break;   // header: bcdADC
                case 0x02: if (len >= 8) L.terminalClock[id] = b[7]; break;                         // input terminal
                case 0x03: if (len >= 9) L.terminalClock[id] = b[8]; break;                         // output terminal
                case 0x0A: if (len >= 6) { Clock c; c.ac = ifNum; c.controls = b[5]; L.clocks[id] = c; } break;
                case 0x0B:
                    if (len >= 5)
                    {
                        Clock c; c.kind = Clock::selector; c.ac = ifNum;
                        for (int k = 0; k < b[4] && 5 + k < len; ++k) c.inputs.push_back (b[5 + k]);
                        L.clocks[id] = c;
                    }
                    break;
                case 0x0C: if (len >= 5) { Clock c; c.kind = Clock::multiplier; c.ac = ifNum; c.inputs.push_back (b[4]); L.clocks[id] = c; } break;
                default: break;
            }
        }
        else if (type == 0x24 && audio && ifSub == 2 && cur.iface >= 0)   // audio streaming
        {
            if (b[2] == 0x01 && len >= 11)   // AS_GENERAL
            {
                cur.terminal = b[3];
                const uint32_t formats = (uint32_t) b[6] | ((uint32_t) b[7] << 8) | ((uint32_t) b[8] << 16) | ((uint32_t) b[9] << 24);
                cur.isFloat = (formats & 1u) == 0 && (formats & 4u) != 0;   // IEEE float only when PCM isn't offered
                cur.channels = b[10];
            }
            if (b[2] == 0x02 && len >= 6) { formatType = b[3]; cur.subslot = b[4]; cur.bits = b[5]; }   // FORMAT_TYPE
        }
        else if (type == 0x05 && len >= 7)   // endpoint
        {
            const int addr = b[2], attr = b[3], usage = (attr >> 4) & 3;
            const int wMax = b[4] | (b[5] << 8);
            const int size = (wMax & 0x7ff) * (1 + ((wMax >> 11) & 3));   // high bandwidth: up to 3 transactions per microframe
            if ((attr & 3) == 1)   // isochronous
            {
                anyIso = true;
                if (cur.iface >= 0)
                {
                    if (usage == 1) { cur.fbEp = addr; cur.fbMaxPacket = size; }
                    else if (cur.ep < 0) { cur.ep = addr; cur.maxPacket = size; cur.interval = b[6] > 0 ? b[6] : 1; }
                }
            }
        }
        p += (size_t) len;
    }
    finish();
    if (L.in.channels == 0 && L.out.channels == 0)
    {
        if (L.acIface < 0) L.error = vendorIfaces && anyIso ? Error::vendorProtocol : Error::notAudio;
        else L.error = L.uac2 ? Error::noStreams : Error::uac1;
    }
    else if (! L.uac2) L.error = Error::uac1;
    return L;
}
}
