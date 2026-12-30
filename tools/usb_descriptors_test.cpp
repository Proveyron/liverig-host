// Checks Source/UsbDescriptors.h against configuration descriptors laid out like the consoles' USB cards
// (Thesycon USB Audio 2.0 layout: clock selector, read-only console clock, several channel-count settings,
// feedback endpoints), a 48x48 high-bandwidth one, a float one, a vendor-protocol one and a USB Audio 1.0 one.
// Build: cl /std:c++17 /EHsc /I Source tools\usb_descriptors_test.cpp
#include "UsbDescriptors.h"
#include <cstdio>
#include <initializer_list>

using Bytes = std::vector<uint8_t>;
static int failures = 0;
#define CHECK(c) do { if (! (c)) { std::printf ("  FAIL line %d: %s\n", __LINE__, #c); ++failures; } } while (0)

static void add (Bytes& d, std::initializer_list<int> b) { for (int v : b) d.push_back ((uint8_t) v); }
static void iface (Bytes& d, int n, int alt, int cls, int sub, int proto, int eps) { add (d, { 9, 4, n, alt, eps, cls, sub, proto, 0 }); }
static void ep (Bytes& d, int addr, int attr, int size, int interval) { add (d, { 7, 5, addr, attr, size & 0xff, size >> 8, interval }); }
// AS_GENERAL (UAC2) and FORMAT_TYPE I
static void asGeneral (Bytes& d, int terminal, int channels, int formats = 1) { add (d, { 16, 0x24, 1, terminal, 0, 1, formats, 0, 0, 0, channels, 0, 0, 0, 0, 0 }); }
static void formatI (Bytes& d, int subslot, int bits) { add (d, { 6, 0x24, 2, 1, subslot, bits }); }
static int highBandwidth (int bytesPerTransaction, int transactions) { return bytesPerTransaction | ((transactions - 1) << 11); }

// a console card: AC with clock source(s) + optional selector, terminals, then OUT and IN streaming interfaces
static Bytes console (int channels, int subslot, bool selector, bool readOnlyClock, int maxPacketField, int formats = 1, int acClass = 1, int proto = 0x20)
{
    Bytes d;
    add (d, { 9, 2, 0, 0, 4, 1, 0, 0x80, 250 });            // configuration
    add (d, { 8, 0x0B, 0, 3, 1, 0, 0x20, 0 });              // interface association
    iface (d, 0, 0, acClass, 1, proto, 0);
    add (d, { 9, 0x24, 1, 0, 2, 8, 0, 0, 0 });              // AC header, bcdADC 2.00
    add (d, { 8, 0x24, 0x0A, 0x29, 3, readOnlyClock ? 0x01 : 0x03, 0, 0 });   // internal clock
    add (d, { 8, 0x24, 0x0A, 0x2A, 0, 0x01, 0, 0 });        // external (word clock), read-only
    const int clock = selector ? 0x28 : 0x29;
    if (selector) add (d, { 9, 0x24, 0x0B, 0x28, 2, 0x29, 0x2A, 0x03, 0 });
    add (d, { 17, 0x24, 0x02, 0x02, 0x01, 0x01, 0, clock, channels, 0, 0, 0, 0, 0, 0, 0, 0 });   // USB streaming in (playback)
    add (d, { 12, 0x24, 0x03, 0x03, 0x01, 0x03, 0, 0x02, clock, 0, 0, 0 });                    // to the console
    add (d, { 17, 0x24, 0x02, 0x04, 0x01, 0x02, 0, clock, channels, 0, 0, 0, 0, 0, 0, 0, 0 });   // from the console
    add (d, { 12, 0x24, 0x03, 0x05, 0x01, 0x01, 0, 0x04, clock, 0, 0, 0 });                    // USB streaming out (capture)
    for (int dir = 0; dir < 2; ++dir)   // 1: playback (terminal 2, ep 0x01 + feedback 0x81); 2: capture (terminal 5, ep 0x82)
    {
        const int n = 1 + dir, term = dir == 0 ? 0x02 : 0x05, addr = dir == 0 ? 0x01 : 0x82;
        iface (d, n, 0, acClass, 2, proto, 0);
        for (int alt = 1; alt <= 3; ++alt)
        {
            const int ch = alt == 1 ? 2 : alt == 2 ? channels / 2 : channels;
            iface (d, n, alt, acClass, 2, proto, dir == 0 ? 2 : 1);
            asGeneral (d, term, ch, formats);
            formatI (d, subslot, subslot == 4 ? (formats == 4 ? 32 : 24) : subslot * 8);
            ep (d, addr, dir == 0 ? 0x05 : 0x05, alt == 3 ? maxPacketField : 512, 1);   // async iso
            add (d, { 8, 0x25, 1, 0, 0, 0, 0, 0 });
            if (dir == 0) ep (d, 0x81, 0x11, 4, 4);   // explicit feedback
        }
    }
    iface (d, 3, 0, 1, 3, 0, 2);   // MIDI streaming, must be ignored
    ep (d, 0x03, 0x02, 512, 0);
    ep (d, 0x83, 0x02, 512, 0);
    return d;
}

int main()
{
    std::puts ("32x32 card, 24-bit in 4 bytes, clock selector, read-only console clock (X-USB, DN32-LIVE, SQ):");
    {
        const auto L = uac::parse (console (32, 4, true, true, 32 * 4 * 7));
        CHECK (L.error == uac::Error::none);
        CHECK (L.uac2 && L.acIface == 0);
        CHECK (L.out.iface == 1 && L.out.alt == 3 && L.out.channels == 32 && L.out.subslot == 4 && L.out.bits == 24);
        CHECK (L.out.ep == 0x01 && L.out.fbEp == 0x81 && L.out.fbMaxPacket == 4 && L.out.maxPacket == 896);
        CHECK (L.in.iface == 2 && L.in.alt == 3 && L.in.channels == 32 && L.in.ep == 0x82 && L.in.fbEp == -1);
        CHECK (L.out.terminal == 0x02 && L.in.terminal == 0x05);
        CHECK (L.clockFor (L.out) == 0x28 && L.clockFor (L.in) == 0x28);
        CHECK (L.clocks.at (0x28).kind == uac::Clock::selector && L.clocks.at (0x28).inputs.size() == 2);
        CHECK (L.clocks.at (0x28).inputs[0] == 0x29 && L.clocks.at (0x28).inputs[1] == 0x2A);
        CHECK ((L.clocks.at (0x29).controls & 3) == 1 && L.clocks.at (0x29).ac == 0);
        CHECK (! L.in.isFloat);
    }
    std::puts ("48x48, high bandwidth packets (WING):");
    {
        const auto L = uac::parse (console (48, 4, false, false, highBandwidth (672, 2)));
        CHECK (L.error == uac::Error::none);
        CHECK (L.in.channels == 48 && L.out.channels == 48 && L.in.maxPacket == 1344 && L.out.maxPacket == 1344);
        CHECK (L.clockFor (L.in) == 0x29 && (L.clocks.at (0x29).controls & 3) == 3);
    }
    std::puts ("32x32, 3-byte samples (Ui24R-style):");
    {
        const auto L = uac::parse (console (32, 3, false, false, 32 * 3 * 7));
        CHECK (L.error == uac::Error::none && L.in.subslot == 3 && L.in.bits == 24 && L.out.subslot == 3);
    }
    std::puts ("64x64, 32-bit float:");
    {
        const auto L = uac::parse (console (64, 4, false, false, highBandwidth (896, 2), 4));
        CHECK (L.error == uac::Error::none && L.in.channels == 64 && L.in.isFloat && L.out.isFloat);
    }
    std::puts ("vendor-specific class carrying audio descriptors:");
    {
        const auto L = uac::parse (console (32, 4, true, true, 896, 1, 0xFF, 0));
        CHECK (L.error == uac::Error::none && L.uac2 && L.in.channels == 32);   // bcdADC 2.00 says UAC2
    }
    std::puts ("vendor protocol, no audio descriptors (X-UF-style):");
    {
        Bytes d;
        add (d, { 9, 2, 0, 0, 1, 1, 0, 0x80, 250 });
        iface (d, 0, 0, 0xFF, 0, 0, 0);
        iface (d, 0, 1, 0xFF, 0, 0, 2);
        ep (d, 0x02, 0x05, 1024, 1);
        ep (d, 0x86, 0x05, 1024, 1);
        CHECK (uac::parse (d).error == uac::Error::vendorProtocol);
    }
    std::puts ("USB Audio 1.0:");
    {
        Bytes d;
        add (d, { 9, 2, 0, 0, 2, 1, 0, 0x80, 50 });
        iface (d, 0, 0, 1, 1, 0, 0);
        add (d, { 9, 0x24, 1, 0, 1, 30, 0, 1, 1 });   // header, bcdADC 1.00
        iface (d, 1, 0, 1, 2, 0, 0);
        iface (d, 1, 1, 1, 2, 0, 1);
        add (d, { 7, 0x24, 1, 1, 1, 1, 0 });
        add (d, { 11, 0x24, 2, 1, 2, 2, 16, 1, 0x80, 0xBB, 0 });
        ep (d, 0x01, 0x09, 192, 1);
        CHECK (uac::parse (d).error == uac::Error::uac1);
    }
    std::puts ("not audio:");
    {
        Bytes d;
        add (d, { 9, 2, 0, 0, 1, 1, 0, 0x80, 50 });
        iface (d, 0, 0, 8, 6, 80, 2);   // mass storage
        ep (d, 0x81, 0x02, 512, 0);
        CHECK (uac::parse (d).error == uac::Error::notAudio);
    }
    std::printf (failures == 0 ? "all passed\n" : "%d failed\n", failures);
    return failures == 0 ? 0 : 1;
}
