#include "RemoteLink.h"
#include "Rack.h"
#include "Overlay.h"
#include "BuiltinPlugins.h"
#include "../plugins/common/LrDsp.h"

#include <algorithm>
#include <deque>

#if JUCE_ANDROID
 #include <jni.h>
namespace juce { JNIEnv* getEnv() noexcept; }
#endif

using namespace juce;

// a remote frame may name a channel; never let it make the engine allocate millions of strips
static constexpr int kMaxRemoteChannels = 512;

juce::File savedRecordingFolder (Engine&);   // RecordPanel.cpp
static String settingsSig (Channel& c);
static String slotsSig (Channel& c);
static String busSettingsDescriptor (Engine&);
static String busSlotsDescriptor (Engine&);
static String sendsDescriptor (Engine&);
static String groupsDescriptor (Engine&);
static String busXml (Engine&);
static std::vector<float> paramValues (AudioPluginInstance& p);

namespace
{
// frame types
enum : uint8
{
    fHello = 1, fWelcome, fDenied, fRig, fDevInfo,
    fChanSettings = 10, fChanSlots, fOrder, fParams, fState, fAudio, fRec, fStress, fStressStop, fFlags,
    fMeters = 20, fStressResult, fError, fScope,
    fPing = 30, fBye,
    fGuiOpen = 40, fGuiClose, fGuiInput, fGuiMode, fGuiText, fGuiAck,
    fGuiFrame = 50, fGuiState, fGuiMods,
    fPlugins = 60, fStillAsk, fStill, fBuses, fSends, fBusSettings, fGroups
};

String xmlText (const XmlElement& e) { return e.toString (XmlElement::TextFormat().singleLine().withoutHeader()); }
String text (const MemoryBlock& b) { return String::fromUTF8 ((const char*) b.getData(), (int) b.getSize()); }
int64 slotKey (int ch, int s) { return (int64) ch * 100000 + s; }

uint64 fnv (const MemoryBlock& b)
{
    uint64 h = 1469598103934665603ull;
    for (size_t i = 0; i < b.getSize(); ++i) { h ^= (uint8) b[i]; h *= 1099511628211ull; }
    return h;
}

#if JUCE_ANDROID
// Android drops broadcast packets unless an app holds a Wi-Fi multicast lock: held while this device can be found
void* takeMulticastLock()
{
    auto* e = getEnv();
    jclass at = e->FindClass ("android/app/ActivityThread");
    jobject app = e->CallStaticObjectMethod (at, e->GetStaticMethodID (at, "currentApplication", "()Landroid/app/Application;"));
    e->DeleteLocalRef (at);
    if (app == nullptr) return nullptr;
    jclass ac = e->GetObjectClass (app);
    jstring wifi = e->NewStringUTF ("wifi");
    jobject wm = e->CallObjectMethod (app, e->GetMethodID (ac, "getSystemService", "(Ljava/lang/String;)Ljava/lang/Object;"), wifi);
    e->DeleteLocalRef (wifi); e->DeleteLocalRef (ac); e->DeleteLocalRef (app);
    if (wm == nullptr) { if (e->ExceptionCheck()) e->ExceptionClear(); return nullptr; }
    jclass wc = e->GetObjectClass (wm);
    jstring tag = e->NewStringUTF ("LiveRig:remote");
    jobject lock = e->CallObjectMethod (wm, e->GetMethodID (wc, "createMulticastLock", "(Ljava/lang/String;)Landroid/net/wifi/WifiManager$MulticastLock;"), tag);
    e->DeleteLocalRef (tag); e->DeleteLocalRef (wc); e->DeleteLocalRef (wm);
    if (e->ExceptionCheck()) { e->ExceptionClear(); return nullptr; }
    if (lock == nullptr) return nullptr;
    jclass lc = e->GetObjectClass (lock);
    e->CallVoidMethod (lock, e->GetMethodID (lc, "setReferenceCounted", "(Z)V"), (jboolean) false);
    e->CallVoidMethod (lock, e->GetMethodID (lc, "acquire", "()V"));
    e->DeleteLocalRef (lc);
    if (e->ExceptionCheck()) { e->ExceptionClear(); e->DeleteLocalRef (lock); return nullptr; }
    auto g = e->NewGlobalRef (lock);
    e->DeleteLocalRef (lock);
    return g;
}
void releaseMulticastLock (void* l)
{
    if (l == nullptr) return;
    auto* e = getEnv();
    auto lock = (jobject) l;
    jclass lc = e->GetObjectClass (lock);
    e->CallVoidMethod (lock, e->GetMethodID (lc, "release", "()V"));
    e->DeleteLocalRef (lc);
    if (e->ExceptionCheck()) e->ExceptionClear();
    e->DeleteGlobalRef (lock);
}
#else
void* takeMulticastLock() { return nullptr; }
void releaseMulticastLock (void*) {}
#endif
}

#if JUCE_WINDOWS
namespace wingui { void setSendBuffer (int socketHandle, int bytes); }   // RemoteGuiWin.cpp (tests)
#endif

//==============================================================================
// one connection: frames of [length (4 bytes, little-endian, type + payload)] [type] [payload], read on a thread and
// handed to the message thread
struct RemoteLink::Conn : public Thread
{
    explicit Conn (std::unique_ptr<StreamingSocket> s) : Thread ("LiveRig link"), sock (std::move (s))
    {
       #if JUCE_WINDOWS
        if (const int b = SystemStats::getEnvironmentVariable ("LIVERIG_LINK_SNDBUF", {}).getIntValue(); b > 0 && sock != nullptr)
            wingui::setSendBuffer (sock->getRawSocketHandle(), b);   // tests: big frames go out in parts
       #endif
    }
    ~Conn() override { close(); }

    std::function<void (uint8, const MemoryBlock&)> onFrame;
    std::function<void()> onClosed;
    std::atomic<double> lastHeard { Time::getMillisecondCounterHiRes() }, lastSent { Time::getMillisecondCounterHiRes() };
    String why;   // how it ended, for the message (read after onClosed)

    void begin() { startThread(); }
    bool send (uint8 type, const void* data, size_t n)
    {
        const ScopedLock l (writeLock);
        if (sock == nullptr || ! sock->isConnected()) return false;
        uint8 h[5];
        const uint32 len = ByteOrder::swapIfBigEndian ((uint32) n + 1);
        memcpy (h, &len, 4);
        h[4] = type;
        const bool ok = writeAll (h, 5) && (n == 0 || writeAll (data, n));
        lastSent = Time::getMillisecondCounterHiRes();
        if (! ok)   // part of a frame went out: the stream can't be read any more, so it ends here
        {
            if (why.isEmpty()) why = "a rede não conseguiu enviar os dados"_t;
            sock->close();
        }
        return ok;
    }
    // every byte, or false. The reading side puts the socket in non-blocking mode (JUCE's read does), so a write can
    // take only part of a big frame (a rig, a plugin list) when the Wi-Fi buffer is full: the rest follows once there is
    // room again (up to 20 s without progress)
    bool writeAll (const void* data, size_t n)
    {
        auto* p = (const char*) data;
        size_t done = 0;
        double stuckSince = Time::getMillisecondCounterHiRes();
        while (done < n)
        {
            const int chunk = (int) jmin ((size_t) (1 << 20), n - done);
            const int w = sock->write (p + done, chunk);
            if (w > 0)
            {
                done += (size_t) w;
                stuckSince = Time::getMillisecondCounterHiRes();
                continue;
            }
            if (! sock->isConnected() || Time::getMillisecondCounterHiRes() - stuckSince > 20000.0) return false;
            Thread::sleep (2);   // room to write again soon (not waitUntilReady: the reading thread holds its lock)
        }
        return true;
    }
    bool send (uint8 type, const String& s) { return send (type, s.toRawUTF8(), s.getNumBytesAsUTF8()); }
    bool send (uint8 type, const MemoryBlock& b) { return send (type, b.getData(), b.getSize()); }
    bool send (uint8 type) { return send (type, nullptr, 0); }
    void detach() { *alive = false; }   // no more frames or closing news from it
    void close()
    {
        *alive = false;
        signalThreadShouldExit();
        if (sock != nullptr) sock->close();
        stopThread (3000);
    }

private:
    bool readExact (void* dest, int n)
    {
        auto* p = (char*) dest;
        int got = 0;
        while (got < n)
        {
            if (threadShouldExit()) return false;
            const int ready = sock->waitUntilReady (true, 200);
            if (ready < 0) { why = "erro de rede"_t; return false; }
            if (ready == 0)
            {
                // a ping from here every 2 s, whatever the app is doing: a message thread busy for seconds (a tablet
                // loading a big rig) must not look like a lost connection to the other side
                if (Time::getMillisecondCounterHiRes() - lastSent.load() > 2000.0) send (fPing);
                continue;
            }
            const int k = sock->read (p + got, n - got, false);
            if (k <= 0) { why = k == 0 ? "o outro aparelho fechou a conexão"_t : "erro de rede"_t; return false; }
            got += k;
        }
        return true;
    }
    void run() override
    {
        while (! threadShouldExit())
        {
            uint8 h[5];
            if (! readExact (h, 5)) break;
            uint32 len;
            memcpy (&len, h, 4);
            len = ByteOrder::swapIfBigEndian (len);
            if (len < 1 || len > 64u * 1024u * 1024u) { why = "dados inválidos ("_t + String ((int64) len) + " bytes)"; break; }
            MemoryBlock b (len - 1);
            if (len > 1 && ! readExact (b.getData(), (int) len - 1)) break;
            lastHeard = Time::getMillisecondCounterHiRes();
            const uint8 type = h[4];
            MessageManager::callAsync ([this, a = alive, type, b = std::move (b)] { if (*a && onFrame) onFrame (type, b); });
        }
        MessageManager::callAsync ([this, a = alive] { if (*a && onClosed) onClosed(); });   // why: set above
    }

    std::unique_ptr<StreamingSocket> sock;
    CriticalSection writeLock;
    std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>> (true);
};

// the controlled device: one connection at a time on TCP 8092
struct RemoteLink::Acceptor : public Thread
{
    Acceptor (RemoteLink& l, std::unique_ptr<StreamingSocket> s) : Thread ("LiveRig link listener"), link (l), listener (std::move (s)) { startThread(); }
    ~Acceptor() override { signalThreadShouldExit(); listener->close(); stopThread (3000); }
    void run() override
    {
        while (! threadShouldExit())
        {
            std::unique_ptr<StreamingSocket> c (listener->waitForNextConnection());
            if (threadShouldExit()) break;
            if (c == nullptr) { wait (100); continue; }
            auto* raw = c.release();
            MessageManager::callAsync ([&l = link, a = link.alive, raw]
            {
                std::unique_ptr<StreamingSocket> s (raw);
                if (*a) l.accepted (std::move (s));
            });
        }
    }
    RemoteLink& link;
    std::unique_ptr<StreamingSocket> listener;
};

// the controlled device answers "LIVERIG?" on UDP 8093 with its name, so controllers find it
struct RemoteLink::Responder : public Thread
{
    explicit Responder (String n) : Thread ("LiveRig link finder"), name (std::move (n)) { startThread(); }
    ~Responder() override { signalThreadShouldExit(); udp.shutdown(); stopThread (3000); }
    void run() override
    {
        if (! udp.bindToPort (RemoteLink::udpPort)) return;
        char buf[256];
        while (! threadShouldExit())
        {
            if (udp.waitUntilReady (true, 300) <= 0) continue;
            String from;
            int fromPort = 0;
            const int n = udp.read (buf, (int) sizeof (buf) - 1, false, from, fromPort);
            if (n <= 0) continue;
            if (String::fromUTF8 (buf, n).startsWith ("LIVERIG?"))
            {
                const auto reply = "LIVERIG!" + name + "|" + String (RemoteLink::tcpPort);
                udp.write (from, fromPort, reply.toRawUTF8(), (int) reply.getNumBytesAsUTF8());
            }
        }
    }
    String name;
    DatagramSocket udp { true };
};

//==============================================================================
#if JUCE_WINDOWS
namespace wingui   // RemoteGuiWin.cpp
{
bool capture (void* window, int& w, int& h, std::vector<uint32_t>& pixels);
void clientOrigin (void* window, int& x, int& y);
void makeTopmost (void* window);
void postMouse (void* window, int kind, int x, int y, int value);
void realMouse (void* window, int kind, int x, int y, int value);
void setModifiers (bool shift, bool alt);
void typeText (void* window, const wchar_t* text, bool real);
#if LIVERIG_TURBOJPEG
bool encodeJpeg (const uint32_t* pixels, int stride, int x, int y, int w, int h,
                 int quality, bool fullChroma, bool fastDct, std::vector<uint8_t>& out);
#endif
}
#endif

// the controlled PC: one plugin's own window, open on its screen (on top of the still screen), grabbed 25 times a
// second. Changed 16 x 16 tiles are grouped into a few rectangles and each rectangle becomes its own JPEG: a knob at
// one end and a meter at the other no longer pay for the unchanged window between them. The quality, chroma and
// rectangle budget follow the link (fast while a finger moves, sharp once it stops), and no more than two frames wait
// for the controller, so a slow Wi-Fi (2.4 GHz) gets fewer frames, never a growing delay.
#if JUCE_WINDOWS && ! LIVERIG_TURBOJPEG
// no libjpeg-turbo: JUCE's encoder, the same frames, slower
static bool encodeJpegFallback (const std::vector<uint32_t>& pixels, int stride, int x, int y, int w, int h,
                                int quality, bool, bool, std::vector<uint8_t>& out)
{
    Image img (Image::RGB, w, h, false);
    Image::BitmapData bd (img, Image::BitmapData::writeOnly);
    for (int yy = 0; yy < h; ++yy)
    {
        const auto* src = &pixels[(size_t) (y + yy) * (size_t) stride + (size_t) x];
        for (int xx = 0; xx < w; ++xx)
        {
            const uint32 c = src[xx];
            bd.setPixelColour (xx, yy, Colour ((uint8) (c >> 16), (uint8) (c >> 8), (uint8) c));
        }
    }
    MemoryOutputStream jpg;
    JPEGImageFormat f;
    f.setQuality (jlimit (0.1f, 1.0f, (float) quality / 100.0f));
    f.writeImageToStream (img, jpg);
    out.assign ((const uint8_t*) jpg.getData(), (const uint8_t*) jpg.getData() + jpg.getDataSize());
    return ! out.empty();
}
#endif

struct RemoteLink::GuiStream : private Timer, private ComponentListener
{
    GuiStream (RemoteLink& l, int c, int s, AudioPluginInstance& p) : link (l), ch (c), slot (s), plugin (p)
    {
        editor.reset (p.hasEditor() ? p.createEditorIfNeeded() : nullptr);
        if (editor == nullptr) editor = std::make_unique<GenericAudioProcessorEditor> (p);
        window.setOpaque (true);
        window.addAndMakeVisible (*editor);
        window.setSize (jmax (60, editor->getWidth()), jmax (40, editor->getHeight()));
        editor->addComponentListener (this);
        window.addToDesktop (ComponentPeer::windowIsTemporary);
        if (auto* d = Desktop::getInstance().getDisplays().getPrimaryDisplay())
            window.setCentrePosition (d->userArea.getCentre());
        window.setAlwaysOnTop (true);
        window.setVisible (true);
       #if JUCE_WINDOWS
        wingui::makeTopmost (window.getWindowHandle());
       #endif
        startTimerHz (25);
    }
    ~GuiStream() override
    {
        stopTimer();
       #if JUCE_WINDOWS
        wingui::setModifiers (false, false);
       #endif
        if (editor != nullptr) editor->removeComponentListener (this);
        editor.reset();   // before the window it sits in
        window.removeFromDesktop();
    }
    void setMods (int mods)
    {
       #if JUCE_WINDOWS
        wingui::setModifiers ((mods & 1) != 0, (mods & 2) != 0);
       #else
        ignoreUnused (mods);
       #endif
    }
    void componentMovedOrResized (Component& c, bool, bool resized) override
    {
        if (resized && &c == editor.get()) window.setSize (jmax (60, c.getWidth()), jmax (40, c.getHeight()));
    }
    void ack()
    {
        if (! sentAt.empty())   // frames and acks are in order on one TCP connection
        {
            const double r = Time::getMillisecondCounterHiRes() - sentAt.front();
            sentAt.pop_front();
            rttMs = rttMs <= 0.0 ? r : rttMs * 0.8 + r * 0.2;
        }
        inFlight = jmax (0, inFlight - 1);
    }
    void input (int kind, int x, int y, int value)
    {
       #if JUCE_WINDOWS
        if (real) wingui::realMouse (window.getWindowHandle(), kind, x, y, value);
        else wingui::postMouse (window.getWindowHandle(), kind, x, y, value);
       #else
        ignoreUnused (kind, x, y, value);
       #endif
        lastInput = Time::getMillisecondCounterHiRes();   // 25 a second for a moment: the answer to the touch
    }
    void text (const String& t)
    {
       #if JUCE_WINDOWS
        wingui::typeText (window.getWindowHandle(), t.toWideCharPointer(), real);
       #else
        ignoreUnused (t);
       #endif
    }
    bool real = false;
    int ch, slot;

private:
    struct Rect { int x, y, w, h; };

    void timerCallback() override
    {
       #if JUCE_WINDOWS
        if (link.conn == nullptr || inFlight >= maxInFlight) return;
        const double now = Time::getMillisecondCounterHiRes();
        const bool idle = now - lastInput > 2000.0;
        if (idle && (++ticks & 1) != 0) return;   // untouched: 12 a second (meters still move)

        int w = 0, h = 0;
        if (! wingui::capture (window.getWindowHandle(), w, h, pixels)) return;

        if (! stillSaved && now - openedAt > 600.0)   // the window has settled: this is its still
        {
            stillSaved = true;
            Image img (Image::RGB, w, h, false);
            Image::BitmapData bd (img, Image::BitmapData::writeOnly);
            for (int yy = 0; yy < h; ++yy)
            {
                const auto* src = &pixels[(size_t) yy * (size_t) w];
                for (int xx = 0; xx < w; ++xx)
                {
                    const uint32 c = src[xx];
                    bd.setPixelColour (xx, yy, Colour ((uint8) (c >> 16), (uint8) (c >> 8), (uint8) c));
                }
            }
            link.saveStill (ch, slot, img);
        }

        // which 16 x 16 tiles changed since the last grab (or every tile, on the first frame / a resize)
        const int tw = (w + tilePx - 1) / tilePx, th = (h + tilePx - 1) / tilePx;
        if (w != pw || h != ph || (int) pending.size() != tw * th)
        {
            pw = w; ph = h;
            pending.assign ((size_t) tw * (size_t) th, 1);
        }
        else
        {
            for (int ty = 0; ty < th; ++ty)
            {
                const int y0 = ty * tilePx, y1 = jmin (h, y0 + tilePx);
                for (int tx = 0; tx < tw; ++tx)
                {
                    const int x0 = tx * tilePx, x1 = jmin (w, x0 + tilePx);
                    bool same = true;
                    for (int y = y0; y < y1 && same; ++y)
                        same = memcmp (&pixels[(size_t) y * (size_t) w + (size_t) x0],
                                       &prev[(size_t) y * (size_t) w + (size_t) x0],
                                       (size_t) (x1 - x0) * 4) == 0;
                    if (! same) pending[(size_t) ty * (size_t) tw + (size_t) tx] = 1;
                }
            }
        }
        prev = pixels;   // pending keeps what was not sent, so a budgeted frame still arrives later

        // the pending tiles as a few disjoint rectangles: grow each one right, then down while the whole row is pending
        std::vector<Rect> rects;
        std::vector<uint8_t> work = pending;
        for (int n = 0; n < 24; ++n)
        {
            int bx = -1, by = -1;
            for (int ty = 0; ty < th && bx < 0; ++ty)
                for (int tx = 0; tx < tw; ++tx)
                    if (work[(size_t) ty * (size_t) tw + (size_t) tx]) { bx = tx; by = ty; break; }
            if (bx < 0) break;
            int ex = bx;
            while (ex + 1 < tw && work[(size_t) by * (size_t) tw + (size_t) ex + 1]) ++ex;
            int ey = by;
            for (;;)
            {
                const int ny = ey + 1;
                if (ny >= th) break;
                bool all = true;
                for (int tx = bx; tx <= ex && all; ++tx) all = work[(size_t) ny * (size_t) tw + (size_t) tx] != 0;
                if (! all) break;
                ey = ny;
            }
            for (int ty = by; ty <= ey; ++ty)
                for (int tx = bx; tx <= ex; ++tx) work[(size_t) ty * (size_t) tw + (size_t) tx] = 0;
            rects.push_back ({ bx * tilePx, by * tilePx,
                               jmin (w, (ex + 1) * tilePx) - bx * tilePx,
                               jmin (h, (ey + 1) * tilePx) - by * tilePx });
        }
        if (rects.empty()) return;

        // a big or fragmented repaint becomes one rectangle, so every changed pixel lands in the same frame (no
        // trails); two or three well separated areas (a knob and a meter) stay separate and small
        Rectangle<int> all;
        int total = 0;
        for (auto& r : rects)
        {
            total += r.w * r.h;
            all = all.isEmpty() ? Rectangle<int> (r.x, r.y, r.w, r.h) : all.getUnion ({ r.x, r.y, r.w, r.h });
        }
        if (rects.size() > 4 || (rects.size() > 1 && all.getWidth() * all.getHeight() <= total * 3 / 2))
        {
            rects.clear();
            rects.push_back ({ all.getX(), all.getY(), all.getWidth(), all.getHeight() });
        }
        std::sort (rects.begin(), rects.end(), [] (const Rect& a, const Rect& b) { return a.w * a.h > b.w * b.h; });

        // 4:4:4 keeps text and coloured edges clean; the moving frame is a little softer to stay small on 2.4 GHz
        const bool moving = now - lastInput < 400.0;
        int quality = moving ? 80 : (idle ? 92 : 90);
        if (rttMs > 150.0) quality -= 12;
        else if (rttMs > 90.0) quality -= 6;
        quality = jlimit (60, 95, quality);

        const int maxRects = moving ? 8 : 12;
        const int budget = moving ? 300000 : 900000;
        int used = 0, sent = 0;
        for (auto& r : rects)
        {
            if (inFlight >= maxInFlight || sent >= maxRects) break;
            const int area = r.w * r.h;
            if (sent > 0 && used + area > budget && area < (w * h) / 2) break;   // the rest goes next tick

            std::vector<uint8_t> jpg;
           #if LIVERIG_TURBOJPEG
            const bool encoded = wingui::encodeJpeg (pixels.data(), w, r.x, r.y, r.w, r.h, quality, true, moving, jpg);
           #else
            const bool encoded = encodeJpegFallback (pixels, w, r.x, r.y, r.w, r.h, quality, true, moving, jpg);
           #endif
            if (! encoded || jpg.empty()) continue;

            MemoryOutputStream out;
            out.writeInt (ch); out.writeInt (slot);
            out.writeInt (w); out.writeInt (h);
            out.writeInt (r.x); out.writeInt (r.y);
            out.writeFloat ((float) (Time::getMillisecondCounterHiRes() - now));   // grab + encode, ms
            out.writeInt ((int) jpg.size());
            out.write (jpg.data(), jpg.size());

            if (! link.conn->send (fGuiFrame, out.getMemoryBlock())) break;
            for (int ty = r.y / tilePx; ty <= (r.y + r.h - 1) / tilePx; ++ty)
                for (int tx = r.x / tilePx; tx <= (r.x + r.w - 1) / tilePx; ++tx)
                    pending[(size_t) ty * (size_t) tw + (size_t) tx] = 0;
            sentAt.push_back (Time::getMillisecondCounterHiRes());
            ++inFlight;
            ++sent;
            used += area;
        }
       #endif
    }

    RemoteLink& link;
    AudioPluginInstance& plugin;
    Component window;
    std::unique_ptr<AudioProcessorEditor> editor;
    std::vector<uint32_t> pixels, prev;
    std::vector<uint8_t> pending;
    std::deque<double> sentAt;
    static constexpr int tilePx = 16, maxInFlight = 8;
    int pw = 0, ph = 0, inFlight = 0, ticks = 0;
    double lastInput = 0.0, rttMs = 0.0;
    double openedAt = Time::getMillisecondCounterHiRes();
    bool stillSaved = false;
};

void RemoteLink::releaseGui (int ch, int slot, const String& why)
{
    if (gui == nullptr || gui->ch != ch || (slot >= 0 && gui->slot != slot)) return;
    gui.reset();
    if (conn != nullptr) conn->send (fGuiState, why);
}

void RemoteLink::startGui (int ch, int slot)
{
    gui.reset();
    if (owner.rack.editorKey == (int64) ch * 1000000 + slot) owner.rack.closeAllEditors();   // open on this PC too: it moves to the stream
    auto& engine = owner.engine;
    auto send = [this] (const String& t) { if (conn != nullptr) conn->send (fGuiState, t); };
   #if ! JUCE_WINDOWS
    ignoreUnused (ch, slot);
    send ("A tela deste plugin só pode ser mostrada quando o aparelho controlado é um PC com Windows."_t);
   #else
    if (ch < 0 || ch >= engine.numChannels() || slot < 0 || slot >= engine.channel (ch).slots.size()
        || engine.channel (ch).slots[slot].plugin == nullptr)
    {
        send ("Este plugin também não está carregado no aparelho controlado (OFFLINE lá)."_t);
        return;
    }
    gui = std::make_unique<GuiStream> (*this, ch, slot, *engine.channel (ch).slots[slot].plugin);
   #endif
}

// a change to the rig from the other side (both ways: the controller's edits, and the controlled PC's own when it's used
// at the same time). After it, what this side last sent is updated too, so the change isn't sent back
bool RemoteLink::applyRigFrame (uint8 type, const MemoryBlock& b)
{
    auto& engine = owner.engine;
    switch (type)
    {
        case fChanSettings:
        {
            if (auto x = parseXML (text (b)))
            {
                const int ch = x->getIntAttribute ("index", -1);
                if (ch >= 0 && ch < kMaxRemoteChannels) { engine.applyChannelSettings (ch, *x); rebase (ch, false); }
            }
            break;
        }
        case fChanSlots:
        {
            if (auto x = parseXML (text (b)))
            {
                const int ch = x->getIntAttribute ("index", -1);
                if (ch < 0 || ch >= kMaxRemoteChannels) break;
                StringArray errors;
                int guiSlot = -1;
                if (gui != nullptr && gui->ch == ch) { guiSlot = gui->slot; gui.reset(); }
                engine.applyChannelSlots (ch, *x, errors);
                if (guiSlot >= 0) startGui (ch, guiSlot);
                rebase (ch, true);
                owner.rack.changed();
                if (controlling)   // a slot the PC added: its still, if this device doesn't have it
                    for (auto& sl : engine.channel (ch).slots)
                        if (sl.plugin == nullptr && sl.offline != nullptr)
                            requestStill (sl.desc);
                if (! errors.isEmpty() && controlled) conn->send (fError, errors.joinIntoString ("\n"));
            }
            break;
        }
        case fBusSettings:
            if (auto x = parseXML (text (b)))
            {
                engine.applyBusSettings (*x);
                busSetSig = busSettingsDescriptor (engine);
                owner.mixer.repaint();
            }
            break;
        case fBuses:
            if (auto x = parseXML (text (b)))
            {
                StringArray errors;
                engine.applyBuses (*x, errors);
                busSetSig = busSettingsDescriptor (engine);
                busSlotSig = busSlotsDescriptor (engine);
                sendsSig = sendsDescriptor (engine);
                busFullHash = fnv (b);
                owner.tracksChanged();
                owner.mixer.repaint();
            }
            break;
        case fSends:
            if (auto x = parseXML (text (b)))
            {
                engine.applySends (*x);
                sendsSig = sendsDescriptor (engine);
                owner.mixer.repaint();
            }
            break;
        case fGroups:
            if (auto x = parseXML (text (b)))
            {
                engine.applyGroups (*x);
                groupsSig = groupsDescriptor (engine);
                owner.mixer.repaint();
            }
            break;
        case fOrder:
        {
            MemoryInputStream in (b, false);
            const int visible = in.readInt(), n = in.readInt();
            if (n < 0 || n > kChannelCapacity) break;
            engine.ensureChannels (n);
            std::vector<int> order;
            std::vector<bool> seen ((size_t) engine.numChannels(), false);
            for (int i = 0; i < n; ++i)
            {
                const int ch = in.readInt();
                if (ch >= 0 && ch < engine.numChannels() && ! seen[(size_t) ch]) { order.push_back (ch); seen[(size_t) ch] = true; }
            }
            for (int ch = 0; ch < engine.numChannels(); ++ch)
                if (! seen[(size_t) ch]) order.push_back (ch);
            engine.order = order;
            engine.visibleChannels = jlimit (0, engine.numChannels(), visible);
            orderSig = currentOrderSig();
            owner.tracksChanged();
            break;
        }
        case fParams:
        {
            MemoryInputStream in (b, false);
            const int ch = in.readInt(), s = in.readInt(), count = in.readInt();
            if (ch < 0 || ch >= engine.numChannels()) break;
            auto& slots = engine.channel (ch).slots;
            if (s < 0 || s >= slots.size() || slots[s].plugin == nullptr) break;
            auto& ps = slots[s].plugin->getParameters();
            for (int i = 0; i < count && ! in.isExhausted(); ++i)
            {
                const int idx = in.readInt();
                const float v = in.readFloat();
                if (idx >= 0 && idx < ps.size())
                {
                    ps[idx]->setValueNotifyingHost (v);
                    auto& last = params[slotKey (ch, s)];
                    if ((int) last.size() == ps.size()) last[(size_t) idx] = v;
                }
            }
            break;
        }
        case fState:
        {
            MemoryInputStream in (b, false);
            const int ch = in.readInt(), s = in.readInt();
            if (ch < 0 || ch >= engine.numChannels()) break;
            auto& slots = engine.channel (ch).slots;
            if (s < 0 || s >= slots.size() || slots[s].isEmpty()) break;
            const int size = in.readInt();
            if (size < 0 || size > 32 * 1024 * 1024) break;
            MemoryBlock state;
            in.readIntoMemoryBlock (state, size);
            if (auto* p = slots[s].plugin.get())
            {
                p->setStateInformation (state.getData(), (int) state.getSize());
                stateHash[slotKey (ch, s)] = fnv (state);
                params[slotKey (ch, s)] = paramValues (*p);
            }
            else if (auto* x = slots[s].offline.get())   // a plugin that only runs there: its saved state kept current here
            {
                auto* st = x->getChildByName ("STATE");
                if (st == nullptr) st = x->createNewChildElement ("STATE");
                st->deleteAllTextElements();
                st->addTextElement (state.toBase64Encoding());
            }
            break;
        }
        default:
            return false;
    }
    return true;
}

String RemoteLink::currentOrderSig()
{
    auto& engine = owner.engine;
    MemoryOutputStream o;
    o.writeInt (engine.visibleChannels);
    for (int i = 0; i < engine.numChannels(); ++i) o.writeInt (engine.order[(size_t) i]);
    return String::toHexString (o.getData(), (int) o.getDataSize(), 0);
}

//==============================================================================
// the controlling device's "audio device": the controlled device's, by name, channels, rate and buffer. It never runs
// a callback -- the controlling device processes nothing -- but every screen that lists inputs and outputs (routing,
// I/O matrix, recording) shows the controlled device's
class RemoteLink::RemoteDevice : public AudioIODevice
{
public:
    RemoteDevice (const String& name, const var& info) : AudioIODevice (name, "LiveRig Remoto")
    {
        if (auto* a = info["inNames"].getArray()) for (auto& v : *a) ins.add (v.toString());
        if (auto* a = info["outNames"].getArray()) for (auto& v : *a) outs.add (v.toString());
        rate = (double) info["rate"];
        buffer = (int) info["buffer"];
        if (rate <= 0.0) rate = 48000.0;
        if (buffer <= 0) buffer = 512;
    }
    ~RemoteDevice() override { close(); }
    StringArray getOutputChannelNames() override { return outs; }
    StringArray getInputChannelNames() override { return ins; }
    Array<double> getAvailableSampleRates() override { return { rate }; }
    Array<int> getAvailableBufferSizes() override { return { buffer }; }
    int getDefaultBufferSize() override { return buffer; }
    String open (const BigInteger& in, const BigInteger& out, double, int) override
    {
        activeIn = in; activeOut = out;
        activeIn.setRange (ins.size(), 4096, false);
        activeOut.setRange (outs.size(), 4096, false);
        opened = true;
        return {};
    }
    void close() override { stop(); opened = false; }
    bool isOpen() override { return opened; }
    void start (AudioIODeviceCallback* cb) override
    {
        if (cb != nullptr && callback == nullptr) { callback = cb; cb->audioDeviceAboutToStart (this); }
    }
    void stop() override
    {
        if (auto* cb = std::exchange (callback, nullptr)) cb->audioDeviceStopped();
    }
    bool isPlaying() override { return callback != nullptr; }
    String getLastError() override { return {}; }
    int getCurrentBufferSizeSamples() override { return buffer; }
    double getCurrentSampleRate() override { return rate; }
    int getCurrentBitDepth() override { return 24; }
    BigInteger getActiveOutputChannels() const override { return activeOut; }
    BigInteger getActiveInputChannels() const override { return activeIn; }
    int getOutputLatencyInSamples() override { return 0; }
    int getInputLatencyInSamples() override { return 0; }

private:
    StringArray ins, outs;
    double rate = 48000.0;
    int buffer = 512;
    BigInteger activeIn, activeOut;
    bool opened = false;
    AudioIODeviceCallback* callback = nullptr;
};

class RemoteLink::RemoteType : public AudioIODeviceType
{
public:
    explicit RemoteType (RemoteLink& l) : AudioIODeviceType ("LiveRig Remoto"), link (l) {}
    void scanForDevices() override {}
    StringArray getDeviceNames (bool) const override { return { link.remoteName }; }
    int getDefaultDeviceIndex (bool) const override { return 0; }
    int getIndexOfDevice (AudioIODevice* d, bool) const override { return d != nullptr ? 0 : -1; }
    bool hasSeparateInputsAndOutputs() const override { return false; }
    AudioIODevice* createDevice (const String&, const String&) override { return new RemoteDevice (link.remoteName, link.devInfo); }
private:
    RemoteLink& link;
};

// a connection let go from inside its own callbacks: silenced now, closed and deleted a moment later
static void retire (std::unique_ptr<RemoteLink::Conn>& c)
{
    if (c == nullptr) return;
    c->detach();
    MessageManager::callAsync ([sp = std::shared_ptr<RemoteLink::Conn> (c.release())] {});
}

//==============================================================================
RemoteLink::RemoteLink (MainComponent& o) : owner (o) {}

RemoteLink::~RemoteLink()
{
    *alive = false;
    stopTimer();
    if (controlling) endControlling ({});
    conn.reset();
    stopHosting();
}

String RemoteLink::thisDeviceName()
{
   #if JUCE_ANDROID
    auto n = SystemStats::getDeviceManufacturer() + " " + SystemStats::getDeviceDescription();
    return n.trim().isNotEmpty() ? n.trim() : String ("Android");
   #else
    return SystemStats::getComputerName();
   #endif
}

StringArray RemoteLink::localAddresses()
{
    StringArray out;
    for (auto& a : IPAddress::getAllAddresses (false))
    {
        const auto s = a.toString();
        const int b1 = s.upToFirstOccurrenceOf (".", false, false).getIntValue();
        const int b2 = s.fromFirstOccurrenceOf (".", false, false).getIntValue();
        const bool local = b1 == 10 || (b1 == 192 && b2 == 168) || (b1 == 172 && b2 >= 16 && b2 <= 31);
        if (local && ! s.endsWith (".255") && ! s.endsWith (".0")) out.addIfNotAlreadyThere (s);
    }
    // the usual Wi-Fi first (192.168.x.x), virtual adapters' 172.x last
    std::stable_sort (out.begin(), out.end(), [] (const String& x, const String& y) { return x.startsWith ("192.168.") && ! y.startsWith ("192.168."); });
    return out;
}

//==============================================================================
// ---- the controlled side
bool RemoteLink::startHosting (const String& bindAddress, int port)
{
    if (isHosting()) return true;
    auto l = std::make_unique<StreamingSocket>();
    if (! l->createListener (port, bindAddress)) return false;
    acceptor = std::make_unique<Acceptor> (*this, std::move (l));
    if (bindAddress.isEmpty())
    {
        multicastLock = takeMulticastLock();
        responder = std::make_unique<Responder> (thisDeviceName());
    }
    event ("hosting on " + String (port));
    return true;
}

void RemoteLink::stopHosting()
{
    if (controlled) dropController();
    responder.reset();
    acceptor.reset();
    releaseMulticastLock (std::exchange (multicastLock, nullptr));
}

void RemoteLink::accepted (std::unique_ptr<StreamingSocket> s)
{
    if (conn != nullptr || controlling)   // one controller at a time
    {
        Conn busy (std::move (s));
        busy.send (fDenied, String::fromUTF8 ("Este aparelho já está sendo controlado por outro."));
        return;
    }
    conn = std::make_unique<Conn> (std::move (s));
    conn->onFrame = [this] (uint8 t, const MemoryBlock& b) { hostFrame (t, b); };
    conn->onClosed = [this] { hostClosed(); };
    welcomed = false;
    conn->begin();
}

void RemoteLink::dropController()
{
    if (conn != nullptr) conn->send (fBye, "o aparelho controlado desconectou"_t);
    hostClosed();
}

void RemoteLink::hostClosed()
{
    retire (conn);
    gui.reset();
    const bool was = controlled;
    controlled = welcomed = false;
    watchCh = watchSlot = -1;
    owner.engine.recorder.metering = false;
    stopTimer();
    owner.engine.deviceManager.removeChangeListener (this);
    if (was)
    {
        owner.setControlledUi (false, {});
        halted = false;
        if (! MainComponent::skipAutosave)
            owner.engine.saveRig()->writeTo (owner.engine.dataDir.getChildFile ("last.liverig"));
        event ("controller gone");
    }
}

void RemoteLink::hostFrame (uint8 type, const MemoryBlock& b)
{
    auto& engine = owner.engine;
    if (! welcomed)
    {
        if (type != fHello) return;
        welcomed = controlled = true;   // any LiveRig on the network that asks (one at a time)
        controllerName = text (b).trim();
        conn->send (fWelcome, thisDeviceName());
        sendDevInfo();
        if (auto pl = engine.knownPlugins.createXml()) conn->send (fPlugins, xmlText (*pl));   // its plugins, for the controller's picker
        conn->send (fRig, xmlText (*engine.saveRig()));
        engine.deviceManager.addChangeListener (this);
        halted = false;   // the controlled device's own window stays live (and usable) while it is controlled
        owner.setControlledUi (true, controllerName);
        baseline();
        lastPing = Time::getMillisecondCounterHiRes();
        startTimerHz (30);
        event ("controlled by " + controllerName);
        return;
    }
    if (applyRigFrame (type, b)) return;
    switch (type)
    {
        case fAudio:
        {
            const auto lines = StringArray::fromLines (text (b));
            applyAudio (lines[0], lines[1]);
            break;
        }
        case fRec:
        {
            auto x = parseXML (text (b));
            if (x == nullptr) break;
            if (! x->getBoolAttribute ("on"))
            {
                engine.recorder.stop();
                break;
            }
            Recorder::Options o;
            const auto f = x->getStringAttribute ("format");
            o.format = f == "flac" ? Recorder::Format::flac : f == "mp3" && Recorder::hasMp3() ? Recorder::Format::mp3 : Recorder::Format::wav;
            o.mp3Kbps = x->getIntAttribute ("kbps", 320);
            Array<int> inputs;
            for (auto t : StringArray::fromTokens (x->getStringAttribute ("inputs"), ",", {})) inputs.add (t.getIntValue());
            const auto names = StringArray::fromLines (x->getStringAttribute ("names"));
            auto* d = engine.deviceManager.getCurrentAudioDevice();
            const auto error = engine.recorder.start (savedRecordingFolder (engine), inputs, names, d != nullptr ? d->getCurrentSampleRate() : 48000.0, o);
            if (error.isNotEmpty()) conn->send (fError, "Gravar: "_t + error);
            freeAt = 0.0;
            break;
        }
        case fStress:
            gui.reset();
            owner.remoteStress (text (b));
            break;
        case fStressStop:
            if (owner.stressStop) owner.stressStop();
            break;
        case fFlags:
        {
            MemoryInputStream in (b, false);
            engine.recorder.metering = in.readBool();
            watchCh = in.readInt();
            watchSlot = in.readInt();
            scopeSent = 0;
            break;
        }
        case fGuiOpen:
        {
            MemoryInputStream in (b, false);
            int ch = in.readInt();
            const int s = in.readInt();
            if (ch == -1000) ch = engine.masterChannel();
            else if (ch < 0) ch = engine.busChannel (-1 - ch);
            startGui (ch, s);
            break;
        }
        case fGuiClose: gui.reset(); break;
        case fGuiAck: if (gui != nullptr) gui->ack(); break;
        case fGuiInput:
        {
            MemoryInputStream in (b, false);
            const int kind = in.readInt(), x = in.readInt(), y = in.readInt(), v = in.readInt();
            if (gui != nullptr) gui->input (kind, x, y, v);
            break;
        }
        case fGuiMode: if (gui != nullptr) gui->real = b.getSize() > 0 && b[0] != 0; break;
        case fGuiMods: if (gui != nullptr && b.getSize() > 0) gui->setMods ((int) b[0]); break;
        case fGuiText: if (gui != nullptr) gui->text (text (b)); break;
        case fStillAsk:   // the controller wants a plugin's still: the same one this rack shows
        {
            const auto id = text (b);
            PluginDescription d;
            bool found = false;
            for (auto& t : engine.knownPlugins.getTypes())
                if (t.createIdentifierString() == id) { d = t; found = true; break; }
            if (! found || d.pluginFormatName == LiveRigPluginFormat::formatName) break;
            sendStill (d, owner.thumbs.get (d));
            break;
        }
        case fBye:
            hostClosed();
            break;
        default:
            break;
    }
}

var RemoteLink::buildDevInfo()
{
    auto& dm = owner.engine.deviceManager;
    auto* o = new DynamicObject();
    o->setProperty ("name", thisDeviceName());
    o->setProperty ("type", dm.getCurrentAudioDeviceType());
    Array<var> types, outs, ins, rates, buffers, inNames, outNames;
    for (auto* t : dm.getAvailableDeviceTypes()) types.add (t->getTypeName());
    if (auto* t = dm.getCurrentDeviceTypeObject())
    {
        for (auto& n : t->getDeviceNames (false)) outs.add (n);
        for (auto& n : t->getDeviceNames (true)) ins.add (n);
    }
    const auto setup = dm.getAudioDeviceSetup();
    o->setProperty ("output", setup.outputDeviceName);
    o->setProperty ("input", setup.inputDeviceName);
    if (auto* d = dm.getCurrentAudioDevice())
    {
        o->setProperty ("device", d->getName());
        o->setProperty ("rate", d->getCurrentSampleRate());
        o->setProperty ("buffer", d->getCurrentBufferSizeSamples());
        for (double r : d->getAvailableSampleRates()) rates.add (r);
        for (int s : d->getAvailableBufferSizes()) buffers.add (s);
        // only the active channels, in the callback's order: the indices routing uses
        const auto inAll = d->getInputChannelNames(), outAll = d->getOutputChannelNames();
        const auto inBits = d->getActiveInputChannels(), outBits = d->getActiveOutputChannels();
        for (int i = 0; i < inAll.size(); ++i) if (inBits[i]) inNames.add (inAll[i]);
        for (int i = 0; i < outAll.size(); ++i) if (outBits[i]) outNames.add (outAll[i]);
        o->setProperty ("inTotal", inAll.size());
        o->setProperty ("outTotal", outAll.size());
    }
    o->setProperty ("types", types);
    o->setProperty ("outputs", outs);
    o->setProperty ("inputs", ins);
    o->setProperty ("rates", rates);
    o->setProperty ("buffers", buffers);
    o->setProperty ("inNames", inNames);
    o->setProperty ("outNames", outNames);
    o->setProperty ("recFolder", savedRecordingFolder (owner.engine).getFullPathName());
    return var (o);
}

void RemoteLink::sendDevInfo()
{
    if (conn != nullptr) conn->send (fDevInfo, JSON::toString (buildDevInfo(), true));
}

void RemoteLink::changeListenerCallback (ChangeBroadcaster*)
{
    if (controlled) sendDevInfo();
}

// the touch audio settings' steps, asked by the controller
void RemoteLink::applyAudio (const String& op, const String& value)
{
    auto& dm = owner.engine.deviceManager;
    if (op == "type") dm.setCurrentAudioDeviceType (value, true);
    else if (op == "output" || op == "input")
    {
        auto s = dm.getAudioDeviceSetup();
        (op == "input" ? s.inputDeviceName : s.outputDeviceName) = value;
        s.useDefaultInputChannels = s.useDefaultOutputChannels = true;
        dm.setAudioDeviceSetup (s, true);
    }
    else if (op == "rate" || op == "buffer")
    {
        auto s = dm.getAudioDeviceSetup();
        if (op == "rate") s.sampleRate = value.getDoubleValue();
        else s.bufferSize = value.getIntValue();
        dm.setAudioDeviceSetup (s, true);
    }
    else if (op == "allChannels")
    {
        auto s = dm.getAudioDeviceSetup();
        s.useDefaultInputChannels = s.useDefaultOutputChannels = false;
        s.inputChannels.setRange (0, 256, true);
        s.outputChannels.setRange (0, 256, true);
        dm.setAudioDeviceSetup (s, true);
    }
    if (! MainComponent::skipAutosave) owner.engine.saveSettings();
    sendDevInfo();
}

void RemoteLink::sendStressResult (const String& t)
{
    if (conn != nullptr) conn->send (fStressResult, t.upToFirstOccurrenceOf ("\n\n[test:", false, false));
}

// the levels: every channel's input and output peaks since the last time (the controller's meters show them), the
// load, the recording, the inputs' levels while the recorder is open there, and the built-in plugins' meters
void RemoteLink::sendMeters()
{
    auto& engine = owner.engine;
    MemoryOutputStream out;
    const int n = engine.numChannels();
    out.writeInt (n);
    for (int ch = 0; ch < n; ++ch)
    {
        auto& c = engine.channel (ch);
        auto take = [this] (std::atomic<float>& a) { return halted ? a.exchange (0.0f) : a.load(); };
        out.writeFloat (take (c.peakL));
        out.writeFloat (take (c.peakR));
        out.writeFloat (take (c.outPeakL));
        out.writeFloat (take (c.outPeakR));
    }
    auto* d = engine.deviceManager.getCurrentAudioDevice();
    out.writeFloat ((float) engine.deviceManager.getCpuUsage());
    out.writeInt (d != nullptr ? d->getXRunCount() : 0);
    auto& rec = engine.recorder;
    const bool recording = rec.isRecording();
    const double now = Time::getMillisecondCounterHiRes();
    if (now - freeAt > 2000.0)   // the disk asked every 2 s
    {
        freeAt = now;
        const auto where = recording ? rec.takeFolder() : savedRecordingFolder (engine);
        freeBytes = where.getBytesFreeOnVolume();
    }
    out.writeBool (recording);
    out.writeInt64 (rec.samplesRecorded());
    out.writeDouble (rec.takeRate());
    out.writeInt (rec.droppedBlocks());
    out.writeInt64 (freeBytes);
    out.writeString (rec.takeFolder().getFullPathName());
    const int inputs = rec.metering && d != nullptr ? jmin (256, d->getActiveInputChannels().countNumberOfSetBits()) : 0;
    out.writeInt (inputs);
    for (int i = 0; i < inputs; ++i) out.writeFloat (halted ? rec.takePeak (i) : rec.peekPeak (i));
    // plugin meters
    MemoryOutputStream pm;
    int count = 0;
    for (int ch = 0; ch < n; ++ch)
    {
        auto& slots = engine.channel (ch).slots;
        for (int s = 0; s < slots.size(); ++s)
            if (auto* m = builtinMeters (slots[s].plugin.get()))
            {
                ++count;
                pm.writeInt (ch);
                pm.writeInt (s);
                pm.writeFloat (m->gr.load());
                pm.writeFloat (m->out.load());
                pm.writeFloat (m->in.load());
                const int notches = jlimit (0, lr::Meters::maxNotches, m->notchCount.load());
                pm.writeInt (notches);
                for (int k = 0; k < notches; ++k) { pm.writeFloat (m->notchHz[(size_t) k].load()); pm.writeFloat (m->notchDb[(size_t) k].load()); }
            }
    }
    out.writeInt (count);
    out.write (pm.getData(), pm.getDataSize());
    conn->send (fMeters, out.getMemoryBlock());

    // the open panel's spectrum: the samples since the last time
    if (watchCh >= 0 && watchCh < n)
    {
        auto& slots = engine.channel (watchCh).slots;
        if (watchSlot >= 0 && watchSlot < slots.size())
            if (auto* m = builtinMeters (slots[watchSlot].plugin.get()))
            {
                const uint32 at = m->scopeAt.load (std::memory_order_acquire);
                const uint32 fresh = jmin ((uint32) lr::Meters::scopeSize, at - scopeSent);
                scopeSent = at;
                if (fresh > 0)
                {
                    MemoryOutputStream sc;
                    sc.writeInt (watchCh);
                    sc.writeInt (watchSlot);
                    sc.writeInt ((int) fresh);
                    for (uint32 k = at - fresh; k != at; ++k) sc.writeFloat (m->scope[k % (uint32) lr::Meters::scopeSize].load (std::memory_order_relaxed));
                    conn->send (fScope, sc.getMemoryBlock());
                }
            }
    }
}

//==============================================================================
// ---- the controlling side
void RemoteLink::discover (std::function<void (std::vector<Found>)> done)
{
    Thread::launch ([done]
    {
        std::vector<Found> found;
        DatagramSocket udp (true);
        if (udp.bindToPort (0))
        {
            StringArray targets { "255.255.255.255" };
            for (auto a : localAddresses())   // and each network's own broadcast (a /24, the usual Wi-Fi)
                if (a.containsChar ('.')) targets.addIfNotAlreadyThere (a.upToLastOccurrenceOf (".", true, false) + "255");
            const String ask ("LIVERIG?");
            for (int round = 0; round < 2; ++round)
                for (auto& t : targets) udp.write (t, udpPort, ask.toRawUTF8(), ask.length());
            const double t0 = Time::getMillisecondCounterHiRes();
            char buf[512];
            while (Time::getMillisecondCounterHiRes() - t0 < 1500.0)
            {
                if (udp.waitUntilReady (true, 100) <= 0) continue;
                String from;
                int port = 0;
                const int n = udp.read (buf, (int) sizeof (buf) - 1, false, from, port);
                if (n <= 0) continue;
                const auto reply = String::fromUTF8 (buf, n);
                if (! reply.startsWith ("LIVERIG!")) continue;
                Found f;
                f.name = reply.fromFirstOccurrenceOf ("!", false, false).upToLastOccurrenceOf ("|", false, false);
                f.port = reply.fromLastOccurrenceOf ("|", false, false).getIntValue();
                f.address = from;
                if (f.port <= 0) f.port = tcpPort;
                auto rank = [] (const String& a) { return a.startsWith ("192.168.") ? 0 : a.startsWith ("10.") ? 1 : 2; };
                bool dup = false;
                for (auto& g : found)
                    if (g.name == f.name)
                    {
                        dup = true;
                        if (rank (f.address) < rank (g.address)) g = f;
                    }
                if (! dup) found.push_back (f);
            }
        }
        MessageManager::callAsync ([done, found] { done (found); });
    });
}

void RemoteLink::connect (const String& address, int port, std::function<void (String)> done)
{
    if (controlling) { done ("Já conectado a "_t + remoteName + "."); return; }
    if (conn != nullptr || connecting) { done ("Conectando... aguarde."_t); return; }
    connecting = true;
    Thread::launch ([this, a = alive, address, port, done]
    {
        auto s = std::make_unique<StreamingSocket>();
        const bool ok = s->connect (address, port, 4000);
        auto* raw = ok ? s.release() : nullptr;
        MessageManager::callAsync ([this, a, raw, done]
        {
            std::unique_ptr<StreamingSocket> sock (raw);
            if (! *a) return;
            connecting = false;
            if (sock == nullptr) { done ("Não foi possível conectar. Confira se o outro aparelho está na mesma rede, com \"Permitir ser controlado\" ligado."_t); return; }
            if (conn != nullptr || controlling) { done ("Já conectado."_t); return; }
            connecting = true;   // until the rig is here
            conn = std::make_unique<Conn> (std::move (sock));
            conn->onFrame = [this] (uint8 t, const MemoryBlock& b) { controllerFrame (t, b); };
            conn->onClosed = [this] { controllerClosed(); };
            pendingDone = done;
            conn->begin();
            conn->send (fHello, thisDeviceName());
        });
    });
}

void RemoteLink::disconnect()
{
    if (conn != nullptr) conn->send (fBye);
    controllerClosed();
}

void RemoteLink::controllerClosed()
{
    connecting = false;
    String why = byeReason.isNotEmpty() ? byeReason : conn != nullptr ? conn->why : String();
    byeReason.clear();
    retire (conn);
    const auto tail = why.isNotEmpty() ? " (" + why + ")." : String (".");
    if (controlling) endControlling ("Conexão encerrada com "_t + remoteName + tail);
    else if (auto d = std::exchange (pendingDone, nullptr)) d ("A conexão foi encerrada"_t + tail);
}

void RemoteLink::controllerFrame (uint8 type, const MemoryBlock& b)
{
    if (controlling && applyRigFrame (type, b)) return;
    switch (type)
    {
        case fDenied:
        {
            auto d = std::exchange (pendingDone, nullptr);
            const auto why = text (b);
            retire (conn);
            connecting = false;
            if (d) d (why);
            break;
        }
        case fWelcome:
            remoteName = text (b);
            break;
        case fPlugins:
            remotePlugins = parseXML (text (b));
            break;
        case fDevInfo:
            devInfo = JSON::parse (text (b));
            if (controlling) openRemoteDevice();
            devInfoChanged.sendChangeMessage();
            break;
        case fRig:
            if (auto x = parseXML (text (b)))
            {
                if (const int slow = SystemStats::getEnvironmentVariable ("LIVERIG_LINK_SLOW", {}).getIntValue(); slow > 0)
                    Thread::sleep (slow);   // tests: a slow device loading the rig (the message thread busy meanwhile)
                beginControlling (*x);
                connecting = false;
                if (auto d = std::exchange (pendingDone, nullptr)) d ({});
            }
            else
            {
                if (auto d = std::exchange (pendingDone, nullptr)) d ("O rig recebido não pôde ser lido."_t);
                disconnect();
            }
            break;
        case fStill:   // a still from the controlled device: kept here, so the rack and mixer cards show it
        {
            MemoryInputStream in (b, false);
            const auto descXml = in.readString();
            const int n = in.readInt();
            if (n <= 0 || n > 32 * 1024 * 1024 || in.getNumBytesRemaining() < n) break;
            MemoryBlock data;
            in.readIntoMemoryBlock (data, n);
            auto img = ImageFileFormat::loadFrom (data.getData(), data.getSize());
            if (auto x = parseXML (descXml))
            {
                PluginDescription d;
                if (d.loadFromXml (*x) && img.isValid())
                {
                    owner.thumbs.put (d, img);
                    owner.repaint();
                }
            }
            break;
        }
        case fMeters:
            applyMeters (b);
            break;
        case fScope:
            applyScope (b);
            break;
        case fGuiFrame:
            ++guiFrames;
            guiBytes += (int64) b.getSize();
            if (onGuiFrame) onGuiFrame (b);
            else guiAck();
            break;
        case fGuiState:
            if (onGuiState) onGuiState (text (b));
            break;
        case fError:
            Overlay::message ("Aparelho controlado"_t, text (b));
            break;
        case fStressResult:
            if (auto* w = owner.stressWaiting.getComponent()) w->close();
            Overlay::message ("Teste de carga - resultado"_t, remoteName + "\n" + text (b));
            event ("stress result");
            break;
        case fBye:
            byeReason = text (b);
            controllerClosed();
            break;
        default:
            break;
    }
}

void RemoteLink::openRemoteDevice()
{
    auto& dm = owner.engine.deviceManager;
    if (remoteType == nullptr)
    {
        auto t = std::make_unique<RemoteType> (*this);
        remoteType = t.get();
        dm.addAudioDeviceType (std::move (t));
    }
    dm.closeAudioDevice();
    dm.setCurrentAudioDeviceType ("LiveRig Remoto", false);
    AudioDeviceManager::AudioDeviceSetup s;
    s.outputDeviceName = s.inputDeviceName = remoteName;
    s.sampleRate = (double) devInfo["rate"];
    s.bufferSize = (int) devInfo["buffer"];
    s.useDefaultInputChannels = s.useDefaultOutputChannels = false;
    s.inputChannels.setRange (0, jmax (0, devInfo["inNames"].size()), true);
    s.outputChannels.setRange (0, jmax (0, devInfo["outNames"].size()), true);
    dm.setAudioDeviceSetup (s, false);
}

void RemoteLink::beginControlling (const XmlElement& rig)
{
    auto& engine = owner.engine;
    owner.rack.closeAllEditors();
    ownRig = engine.saveRig();
    ownSkip = MainComponent::skipAutosave;
    MainComponent::skipAutosave = true;   // the copy is never saved over this device's own rig or audio settings
    if (engine.recorder.isRecording()) engine.recorder.stop();
    controlling = true;
    ownPlugins = engine.knownPlugins.createXml();
    if (remotePlugins != nullptr)
    {
        engine.knownPlugins.clear();
        engine.knownPlugins.recreateFromXml (*remotePlugins);
    }
    openRemoteDevice();
    StringArray errors;
    engine.loadRig (rig, errors);
    stillAsked.clear();
    for (int row = 0; row < engine.visibleChannels; ++row)   // the PC's stills for what the rig already has
        for (auto& s : engine.channel (engine.order[(size_t) row]).slots)
            if (s.plugin == nullptr && s.offline != nullptr)
                requestStill (s.desc);
    engine.recorder.mirror.active = true;
    engine.recorder.mirror.folder = devInfo["recFolder"].toString();
    engine.recorder.mirror.start = [this] (const Array<int>& inputs, const StringArray& names, const Recorder::Options& o)
    {
        XmlElement x ("REC");
        x.setAttribute ("on", true);
        StringArray in;
        for (int i : inputs) in.add (String (i));
        x.setAttribute ("inputs", in.joinIntoString (","));
        x.setAttribute ("names", names.joinIntoString ("\n"));
        x.setAttribute ("format", o.format == Recorder::Format::flac ? "flac" : o.format == Recorder::Format::mp3 ? "mp3" : "wav");
        x.setAttribute ("kbps", o.mp3Kbps);
        if (conn != nullptr) conn->send (fRec, xmlText (x));
        return String();
    };
    engine.recorder.mirror.stop = [this]
    {
        XmlElement x ("REC");
        x.setAttribute ("on", false);
        if (conn != nullptr) conn->send (fRec, xmlText (x));
    };
    owner.tracksChanged();
    owner.setControllingUi (true);
    baseline();
    lastPing = Time::getMillisecondCounterHiRes();
    startTimerHz (30);
    event ("controlling " + remoteName + ", " + String (engine.visibleChannels) + " tracks");
}

void RemoteLink::endControlling (const String& why)
{
    auto& engine = owner.engine;
    stopTimer();
    controlling = false;
    stillAsked.clear();
    busSetSig.clear();
    busSlotSig.clear();
    sendsSig.clear();
    busFullHash = 0;
    owner.rack.closeAllEditors();
    engine.recorder.mirror = {};
    auto& dm = engine.deviceManager;
    dm.closeAudioDevice();
    if (remoteType != nullptr)
    {
        dm.removeAudioDeviceType (std::exchange (remoteType, nullptr));
        engine.reopenAudio();   // this device's own audio, as saved
    }
    if (ownPlugins != nullptr)
    {
        engine.knownPlugins.clear();
        engine.knownPlugins.recreateFromXml (*ownPlugins);
        ownPlugins.reset();
    }
    if (ownRig != nullptr)
    {
        StringArray errors;
        engine.loadRig (*ownRig, errors);
        ownRig.reset();
    }
    MainComponent::skipAutosave = ownSkip;
    owner.tracksChanged();
    owner.setControllingUi (false);
    event ("disconnected");
    if (why.isNotEmpty() && ! onEvent) Overlay::message ("Controle remoto"_t, why + "\n\nEste aparelho voltou a ter o seu próprio rig."_t);
}

//==============================================================================
// the copy: what is compared, per channel
static String settingsSig (Channel& c)
{
    String s;
    s << c.name << "|" << c.colour << "|" << (int) c.stereo << (int) c.dualOut << "|" << c.chain << "|" << c.inL.load() << "," << c.inR.load() << ","
      << c.outL.load() << "," << c.outR.load() << "|" << String (c.gain.load(), 6) << "|" << String (c.pan.load(), 5) << "|" << (int) c.mute.load();
    return s;
}

static String slotsSig (Channel& c)
{
    String s;
    for (int i = 0; i < c.slots.size(); ++i)
    {
        auto& sl = c.slots[i];
        if (sl.isEmpty()) continue;
        s << i << ":" << sl.desc.createIdentifierString() << ":" << (int) sl.bypass.load() << ":" << String (sl.mix.load(), 5) << ":"
          << sl.sidechain << ":" << sl.preset << ";";
    }
    return s;
}

static std::vector<float> paramValues (AudioPluginInstance& p)
{
    std::vector<float> v;
    for (auto* q : p.getParameters()) v.push_back (q->getValue());
    return v;
}

static String busSettingsDescriptor (Engine& e)
{
    String s;
    s << e.numBuses();
    for (int b = 0; b < e.numBuses(); ++b)
    {
        const int ch = e.busChannel (b);
        if (ch < 0) continue;
        auto& c = e.channel (ch);
        s << "|" << c.name << "," << (int) c.stereo << "," << (int) (c.pan.load() * 1000.0f) << ","
          << (int) (c.gain.load() * 1000.0f) << "," << (int) c.mute.load() << "," << (int) c.busPre.load()
          << "," << c.outL.load() << "," << c.outR.load() << "," << c.colour;
    }
    if (const int mch = e.masterChannel(); mch >= 0)
    {
        auto& m = e.channel (mch);
        s << "|M," << (int) m.stereo << "," << (int) (m.pan.load() * 1000.0f) << ","
          << (int) (m.gain.load() * 1000.0f) << "," << (int) m.mute.load()
          << "," << m.outL.load() << "," << m.outR.load() << "," << m.colour;
    }
    return s;
}

static String busSlotsDescriptor (Engine& e)
{
    String s;
    s << e.numBuses();
    for (int b = 0; b < e.numBuses(); ++b)
    {
        const int ch = e.busChannel (b);
        if (ch >= 0) s << "|" << slotsSig (e.channel (ch));
    }
    if (const int mch = e.masterChannel(); mch >= 0)
        s << "|M" << slotsSig (e.channel (mch));
    return s;
}

static String sendsDescriptor (Engine& e)
{
    String s;
    s << e.numBuses() << "|" << e.visibleChannels;
    for (int row = 0; row < e.visibleChannels; ++row)
    {
        const int ch = e.order[(size_t) row];
        s << "|" << ch;
        for (int b = 0; b < e.numBuses(); ++b)
            s << "," << (int) (e.sendLevel (ch, b) * 1000.0f) << (e.sendPre (ch, b) ? "p" : "q");
    }
    return s;
}

static String groupsDescriptor (Engine& e)
{
    String s;
    s << e.numGroups();
    for (int g = 0; g < e.numGroups(); ++g)
    {
        auto& grp = e.group (g);
        s << "|" << grp.name << "," << (int) (grp.db * 100.0f) << "," << grp.colour << ":";
        for (int ch : grp.members)
            s << ch << ",";
    }
    return s;
}

static String busXml (Engine& e)
{
    XmlElement buses ("BUSES");
    e.writeBuses (buses);
    return xmlText (buses);
}

void RemoteLink::baseline()
{
    auto& engine = owner.engine;
    const int n = engine.numChannels();
    MemoryOutputStream o;
    o.writeInt (engine.visibleChannels);
    for (int i = 0; i < n; ++i) o.writeInt (engine.order[(size_t) i]);
    orderSig = String::toHexString (o.getData(), (int) o.getDataSize(), 0);
    setSig.assign ((size_t) n, {});
    slotSig.assign ((size_t) n, {});
    params.clear();
    stateHash.clear();
    movedSinceState.clear();
    for (int ch = 0; ch < n; ++ch)
    {
        auto& c = engine.channel (ch);
        setSig[(size_t) ch] = settingsSig (c);
        slotSig[(size_t) ch] = slotsSig (c);
        for (int s = 0; s < c.slots.size(); ++s)
            if (auto* p = c.slots[s].plugin.get())
            {
                params[slotKey (ch, s)] = paramValues (*p);
                MemoryBlock st;
                p->getStateInformation (st);
                stateHash[slotKey (ch, s)] = fnv (st);
            }
    }
    busSetSig = busSettingsDescriptor (engine);
    busSlotSig = busSlotsDescriptor (engine);
    sendsSig = sendsDescriptor (engine);
    groupsSig = groupsDescriptor (engine);
    const auto xml = busXml (engine);
    busFullHash = fnv (MemoryBlock (xml.toRawUTF8(), xml.getNumBytesAsUTF8()));
}

void RemoteLink::rebase (int ch, bool slots)
{
    auto& engine = owner.engine;
    if (ch < 0 || ch >= engine.numChannels()) return;
    if ((int) setSig.size() < engine.numChannels()) { setSig.resize ((size_t) engine.numChannels()); slotSig.resize ((size_t) engine.numChannels()); }
    auto& c = engine.channel (ch);
    setSig[(size_t) ch] = settingsSig (c);
    if (! slots) return;
    slotSig[(size_t) ch] = slotsSig (c);
    for (auto it = params.begin(); it != params.end();)
        it = it->first / 100000 == ch ? params.erase (it) : std::next (it);
    for (int s = 0; s < c.slots.size(); ++s)
        if (auto* p = c.slots[s].plugin.get())
        {
            params[slotKey (ch, s)] = paramValues (*p);
            MemoryBlock st;
            p->getStateInformation (st);
            stateHash[slotKey (ch, s)] = fnv (st);
        }
}

void RemoteLink::syncTick()
{
    auto& engine = owner.engine;
    const int n = engine.numChannels();
    // the track order and count
    {
        MemoryOutputStream o;
        o.writeInt (engine.visibleChannels);
        for (int i = 0; i < n; ++i) o.writeInt (engine.order[(size_t) i]);
        const auto sig = String::toHexString (o.getData(), (int) o.getDataSize(), 0);
        if (sig != orderSig)
        {
            orderSig = sig;
            MemoryOutputStream f;
            f.writeInt (engine.visibleChannels);
            f.writeInt (n);
            for (int i = 0; i < n; ++i) f.writeInt (engine.order[(size_t) i]);
            conn->send (fOrder, f.getMemoryBlock());
        }
    }
    if ((int) setSig.size() < n) { setSig.resize ((size_t) n); slotSig.resize ((size_t) n); }
    const bool stateRound = ++ticks % 30 == 0;

    // buses: settings are small; slots/state only when they change (or once a second when a plugin's state moved)
    if (const auto d = busSettingsDescriptor (engine); d != busSetSig)
    {
        busSetSig = d;
        XmlElement s ("BUSES");
        engine.writeBusSettings (s);
        conn->send (fBusSettings, xmlText (s));
    }
    if (const auto d = busSlotsDescriptor (engine); d != busSlotSig)
    {
        busSlotSig = d;
        busSetSig = busSettingsDescriptor (engine);
        const auto xml = busXml (engine);
        busFullHash = fnv (MemoryBlock (xml.toRawUTF8(), xml.getNumBytesAsUTF8()));
        conn->send (fBuses, xml);
    }
    else if (stateRound)
    {
        const auto xml = busXml (engine);
        const auto h = fnv (MemoryBlock (xml.toRawUTF8(), xml.getNumBytesAsUTF8()));
        if (h != busFullHash)
        {
            busFullHash = h;
            busSetSig = busSettingsDescriptor (engine);
            busSlotSig = busSlotsDescriptor (engine);
            conn->send (fBuses, xml);
        }
    }
    if (const auto d = sendsDescriptor (engine); d != sendsSig)
    {
        sendsSig = d;
        XmlElement s ("SENDS");
        engine.writeSends (s);
        conn->send (fSends, xmlText (s));
    }
    // control groups: their names, fader dB and member tracks (the member gains themselves go as channel settings)
    if (const auto d = groupsDescriptor (engine); d != groupsSig)
    {
        groupsSig = d;
        XmlElement s ("GROUPS");
        engine.writeGroups (s);
        conn->send (fGroups, xmlText (s));
    }

    for (int ch = 0; ch < n; ++ch)
    {
        if (engine.isBus (ch) || engine.isMatrix (ch)) continue;
        auto& c = engine.channel (ch);
        if (const auto s = settingsSig (c); s != setSig[(size_t) ch])
        {
            setSig[(size_t) ch] = s;
            XmlElement e ("CHANNEL");
            engine.writeChannelSettings (ch, e);
            conn->send (fChanSettings, xmlText (e));
        }
        if (const auto s = slotsSig (c); s != slotSig[(size_t) ch])
        {
            slotSig[(size_t) ch] = s;
            XmlElement e ("CHANNEL");
            e.setAttribute ("index", ch);
            engine.writeChannelSlots (ch, e);   // with every plugin's state
            conn->send (fChanSlots, xmlText (e));
            for (auto it = params.begin(); it != params.end();)
                it = it->first / 100000 == ch ? params.erase (it) : std::next (it);
            for (int s2 = 0; s2 < c.slots.size(); ++s2)
                if (auto* p = c.slots[s2].plugin.get())
                {
                    params[slotKey (ch, s2)] = paramValues (*p);
                    MemoryBlock st;
                    p->getStateInformation (st);
                    stateHash[slotKey (ch, s2)] = fnv (st);
                }
            continue;
        }
        // the parameters that moved
        for (int s = 0; s < c.slots.size(); ++s)
        {
            auto* p = c.slots[s].plugin.get();
            if (p == nullptr) continue;
            const auto key = slotKey (ch, s);
            auto& last = params[key];
            auto& ps = p->getParameters();
            if ((int) last.size() != ps.size()) last.assign ((size_t) ps.size(), -1.0f);
            MemoryOutputStream f;
            int changed = 0;
            MemoryOutputStream pairs;
            for (int i = 0; i < ps.size(); ++i)
            {
                const float v = ps[i]->getValue();
                if (v != last[(size_t) i])
                {
                    last[(size_t) i] = v;
                    pairs.writeInt (i);
                    pairs.writeFloat (v);
                    ++changed;
                }
            }
            if (changed > 0)
            {
                f.writeInt (ch);
                f.writeInt (s);
                f.writeInt (changed);
                f.write (pairs.getData(), pairs.getDataSize());
                conn->send (fParams, f.getMemoryBlock());
                movedSinceState[key] = true;
            }
            // once a second: anything the plugin keeps beyond its parameters (its state changed, its parameters didn't)
            if (stateRound)
            {
                MemoryBlock st;
                p->getStateInformation (st);
                const auto h = fnv (st);
                const bool moved = std::exchange (movedSinceState[key], false);
                if (h != stateHash[key])
                {
                    stateHash[key] = h;
                    if (! moved || controlled)
                    {
                        MemoryOutputStream f2;
                        f2.writeInt (ch);
                        f2.writeInt (s);
                        f2.writeInt ((int) st.getSize());
                        f2.write (st.getData(), st.getSize());
                        conn->send (fState, f2.getMemoryBlock());
                    }
                }
            }
        }
    }
    if (! controlling) return;
    // the recorder's meters wanted, the panel open (its spectrum)
    int wc = -1, ws = -1;
    if (owner.rack.editorKey >= 0) { wc = (int) (owner.rack.editorKey / 1000000); ws = (int) (owner.rack.editorKey % 1000000); }
    const String flags = String ((int) engine.recorder.metering.load()) + "|" + String (wc) + "|" + String (ws);
    if (flags != flagsSig)
    {
        flagsSig = flags;
        MemoryOutputStream f;
        f.writeBool (engine.recorder.metering.load());
        f.writeInt (wc);
        f.writeInt (ws);
        conn->send (fFlags, f.getMemoryBlock());
    }
}

void RemoteLink::applyMeters (const MemoryBlock& b)
{
    if (! controlling) return;
    ++metersReceived;
    auto& engine = owner.engine;
    MemoryInputStream in (b, false);
    const int n = in.readInt();
    auto keepMax = [] (std::atomic<float>& a, float v) { if (v > a.load()) a.store (v); };
    for (int ch = 0; ch < n; ++ch)
    {
        const float a = in.readFloat(), b2 = in.readFloat(), c2 = in.readFloat(), d = in.readFloat();
        if (ch < engine.numChannels())
        {
            auto& c = engine.channel (ch);
            keepMax (c.peakL, a); keepMax (c.peakR, b2); keepMax (c.outPeakL, c2); keepMax (c.outPeakR, d);
        }
    }
    remoteCpu = in.readFloat();
    in.readInt();   // dropouts
    auto& m = engine.recorder.mirror;
    m.recording = in.readBool();
    m.samples = in.readInt64();
    m.rate = in.readDouble();
    m.dropped = in.readInt();
    m.freeBytes = in.readInt64();
    m.takeFolder = in.readString();
    const int inputs = in.readInt();
    for (int i = 0; i < inputs; ++i) engine.recorder.setMirrorPeak (i, in.readFloat());
    const int count = in.readInt();
    for (int k = 0; k < count && ! in.isExhausted(); ++k)
    {
        const int ch = in.readInt(), s = in.readInt();
        const float gr = in.readFloat(), outDb = in.readFloat(), inDb = in.readFloat();
        const int notches = in.readInt();
        lr::Meters* meters = nullptr;
        if (ch >= 0 && ch < engine.numChannels() && s >= 0 && s < engine.channel (ch).slots.size())
            meters = builtinMeters (engine.channel (ch).slots[s].plugin.get());
        if (meters != nullptr) { meters->gr = gr; meters->out = outDb; meters->in = inDb; meters->notchCount = jmin (notches, lr::Meters::maxNotches); }
        for (int q = 0; q < notches; ++q)
        {
            const float hz = in.readFloat(), db = in.readFloat();
            if (meters != nullptr && q < lr::Meters::maxNotches) { meters->notchHz[(size_t) q] = hz; meters->notchDb[(size_t) q] = db; }
        }
    }
}

void RemoteLink::applyScope (const MemoryBlock& b)
{
    if (! controlling) return;
    auto& engine = owner.engine;
    MemoryInputStream in (b, false);
    const int ch = in.readInt(), s = in.readInt(), count = in.readInt();
    if (ch < 0 || ch >= engine.numChannels() || s < 0 || s >= engine.channel (ch).slots.size()) return;
    auto* m = builtinMeters (engine.channel (ch).slots[s].plugin.get());
    if (m == nullptr) return;
    uint32 at = m->scopeAt.load();
    for (int i = 0; i < count && ! in.isExhausted(); ++i, ++at)
        m->scope[at % (uint32) lr::Meters::scopeSize].store (in.readFloat(), std::memory_order_relaxed);
    m->scopeAt.store (at, std::memory_order_release);
}

void RemoteLink::timerCallback()
{
    if (conn == nullptr) { stopTimer(); return; }
    // no inactivity timeout: a plugin loading on the controlled PC can keep its message thread busy for a while, and
    // the link must survive that (and any other quiet period). The socket's own close is what ends the session.
    if (controlling) syncTick();
    else if (controlled)
    {
        syncTick();   // this user's edits go there too, while the window stays live
        if (++meterTick % 3 != 0) sendMeters();
    }
}

void RemoteLink::openGui (int ch, int slot)
{
    int wire = ch;
    if (owner.engine.isMaster (ch)) wire = -1000;   // the master: its channel number differs on each side
    else if (const int bus = owner.engine.busSlotForChannel (ch); bus >= 0) wire = -1 - bus;
    MemoryOutputStream o;
    o.writeInt (wire);
    o.writeInt (slot);
    if (conn != nullptr) conn->send (fGuiOpen, o.getMemoryBlock());
}
void RemoteLink::closeGui() { if (conn != nullptr) conn->send (fGuiClose); }
void RemoteLink::guiAck() { if (conn != nullptr) conn->send (fGuiAck); }
void RemoteLink::guiMods (int mods) { if (conn != nullptr) { const uint8 m = (uint8) mods; conn->send (fGuiMods, &m, 1); } }

void RemoteLink::requestStill (const PluginDescription& d)
{
    if (! controlling || conn == nullptr) return;
    if (d.pluginFormatName == LiveRigPluginFormat::formatName) return;   // drawn here, no still needed
    if (! stillAsked.insert (ThumbStore::stillKey (d)).second) return;   // asked once per session
    conn->send (fStillAsk, d.createIdentifierString());
}

void RemoteLink::sendStill (const PluginDescription& d, const Image& img)
{
    if (conn == nullptr || ! img.isValid()) return;
    auto i = img;
    if (i.getWidth() > 1200)   // a card, not the full editor: enough to look sharp on a tablet
        i = i.rescaled (1200, jmax (1, roundToInt (i.getHeight() * 1200.0 / i.getWidth())),
                        Graphics::highResamplingQuality);
    MemoryOutputStream jpg;
    JPEGImageFormat f;
    f.setQuality (0.9f);
    f.writeImageToStream (i, jpg);
    auto x = d.createXml();
    MemoryOutputStream out;
    out.writeString (x != nullptr ? xmlText (*x) : String());
    out.writeInt ((int) jpg.getDataSize());
    out.write (jpg.getData(), jpg.getDataSize());
    conn->send (fStill, out.getMemoryBlock());
}

void RemoteLink::saveStill (int ch, int slot, const Image& img)
{
    auto& slots = owner.engine.channel (ch).slots;
    if (slot < 0 || slot >= (int) slots.size() || ! img.isValid()) return;
    auto& s = slots[(size_t) slot];
    if (s.desc.name.isEmpty() || s.desc.pluginFormatName == LiveRigPluginFormat::formatName) return;
    if (owner.thumbs.get (s.desc).isValid()) return;   // captured before: keep the first one
    owner.thumbs.put (s.desc, img);
    if (controlled) sendStill (s.desc, img);   // the controller's card can fill in while it watches
}

void MainComponent::requestRemoteStill (const PluginDescription& d)
{
    if (link != nullptr) link->requestStill (d);
}
void RemoteLink::guiInput (int kind, int x, int y, int value)
{
    MemoryOutputStream o;
    o.writeInt (kind); o.writeInt (x); o.writeInt (y); o.writeInt (value);
    if (conn != nullptr) conn->send (fGuiInput, o.getMemoryBlock());
}
void RemoteLink::guiMode (bool realMouse) { const uint8 v = realMouse ? 1 : 0; if (conn != nullptr) conn->send (fGuiMode, &v, 1); }
void RemoteLink::guiText (const String& t) { if (conn != nullptr) conn->send (fGuiText, t); }

void RemoteLink::sendAudio (const String& op, const String& value)
{
    if (conn != nullptr) conn->send (fAudio, op + "\n" + value);
}

void RemoteLink::sendStress (const File& chain)
{
    if (conn != nullptr) conn->send (fStress, chain.existsAsFile() ? chain.loadFileAsString() : String());
}

void RemoteLink::sendStressStop()
{
    if (conn != nullptr) conn->send (fStressStop);
}

//==============================================================================
// the main window's side: the controlled device's badge, the controller's commands
void MainComponent::setControlledUi (bool on, const String& by)
{
    // controlled: the window stays exactly as it is (the PC's user can keep working); the top bar shows a
    // blinking REMOTE badge. The controller's edits and this user's edits both go over the link.
    remoteNote = on ? by : String();
    remoteBlinkOn = false;
    repaint();
    if (! on) tracksChanged();
}

void MainComponent::setControllingUi (bool on)
{
    rack.setRemoteSlots (on);
    remoteNote = on ? "remote" : String();   // the REMOTE badge in this device's top bar too
    remoteBlinkOn = false;
    resized();
    repaint();
}

void MainComponent::remoteStress (const String& chainText)
{
    if (stressing) return;
    stressChain = File();
    if (chainText.isNotEmpty())
    {
        stressChain = engine.dataDir.getChildFile ("remote-stress.lrchain");
        stressChain.replaceWithText (chainText);
    }
    SafePointer<MainComponent> safe (this);
    stressReport = [safe] (const String& t)
    {
        if (safe == nullptr) return;
        if (safe->link != nullptr) safe->link->sendStressResult (t);
        MessageManager::callAsync ([safe] { if (safe != nullptr) { safe->stressReport = nullptr; safe->stressChain = File(); } });
    };
    stressButton();
}

double MainComponent::dspLoad() const
{
    return link != nullptr && link->isControlling() ? (double) link->remoteCpu : engine.deviceManager.getCpuUsage();
}

// the remote control dialog: one panel that shows where things stand and the next step -- control another device
// (found on the network: a tap connects; or by its address), or let this one be controlled (its name and address)
namespace
{
class ChoiceCard : public Button
{
public:
    ChoiceCard (String t, String d, Colour c) : Button (t), title (std::move (t)), desc (std::move (d)), accent (c) {}
    void paintButton (Graphics& g, bool over, bool down) override
    {
        const auto r = getLocalBounds().toFloat().reduced (1.0f);
        g.setColour ((down ? Palette::card.brighter (0.08f) : over ? Palette::card.brighter (0.04f) : Palette::card));
        g.fillRoundedRectangle (r, 10.0f);
        g.setColour (accent.withAlpha (over ? 0.9f : 0.55f));
        g.drawRoundedRectangle (r, 10.0f, over ? 2.0f : 1.2f);
        auto t = getLocalBounds().reduced (18, 14);
        g.setColour (accent);
        g.fillEllipse (t.removeFromTop (10).withWidth (10).toFloat());
        t.removeFromTop (8);
        g.setColour (Palette::text);
        g.setFont (FontOptions (17.0f, Font::bold));
        g.drawFittedText (title, t.removeFromTop (26), Justification::centredLeft, 1, 0.8f);
        g.setColour (Palette::dim);
        g.setFont (FontOptions (13.5f));
        g.drawFittedText (desc, t, Justification::topLeft, 4, 0.9f);
    }
private:
    String title, desc;
    Colour accent;
};

class DeviceRow : public Button
{
public:
    DeviceRow (String n, String a) : Button (n), name (std::move (n)), address (std::move (a)) { setClickingTogglesState (false); }
    void paintButton (Graphics& g, bool over, bool) override
    {
        const auto r = getLocalBounds().toFloat().reduced (0.5f);
        g.setColour (getToggleState() ? Palette::blue.withAlpha (0.25f) : over ? Palette::card.brighter (0.05f) : Palette::card);
        g.fillRoundedRectangle (r, 8.0f);
        if (getToggleState()) { g.setColour (Palette::blue); g.drawRoundedRectangle (r, 8.0f, 1.5f); }
        auto t = getLocalBounds().reduced (14, 0);
        g.setColour (Palette::text);
        g.setFont (FontOptions (15.0f, Font::bold));
        g.drawFittedText (name, t.removeFromLeft (t.getWidth() * 2 / 3), Justification::centredLeft, 1, 0.8f);
        g.setColour (Palette::dim);
        g.setFont (FontOptions (13.0f));
        g.drawText (address, t, Justification::centredRight, true);
    }
    String name, address;
};
}

class RemotePanel : public Component, public FitsContent, private Timer
{
public:
    explicit RemotePanel (MainComponent& m) : mc (m)
    {
        controlCard.onClick = [this] { mode = Mode::choosing; rebuild(); search(); };
        hostCard.setInterceptsMouseClicks (false, false);   // information only: this device is always available
        for (auto* e : { &address })
        {
            e->setFont (FontOptions (18.0f));
            e->setJustification (Justification::centredLeft);
            e->setIndents (12, 0);
            e->setColour (TextEditor::backgroundColourId, Colours::transparentBlack);
            e->setColour (TextEditor::outlineColourId, Colours::transparentBlack);
            e->setColour (TextEditor::focusedOutlineColourId, Colours::transparentBlack);
            e->setColour (TextEditor::textColourId, Palette::text);
            e->onFocusLost = [this] { repaint(); };
        }
        address.setTextToShowWhenEmpty ("Endereço  (ex.: 192.168.0.12)"_t, Palette::dim);
        address.setInputRestrictions (40, "0123456789.");
        address.setKeyboardType (TextInputTarget::decimalKeyboard);
        address.onReturnKey = [this] { connectNow(); };
        connectBtn.onClick = [this] { connectNow(); };
        searchBtn.onClick = [this] { search(); };
        backBtn.onClick = [this] { mode = Mode::idle; error.clear(); rebuild(); };
        stopHostBtn.onClick = [this] { link().stopHosting(); rebuild(); };
        dropBtn.onClick = [this] { link().dropController(); rebuild(); };
        disconnectBtn.onClick = [this] { link().disconnect(); rebuild(); };
        connectBtn.setColour (TextButton::buttonColourId, Palette::blue.darker (0.2f));
        for (auto* b : { &connectBtn, &searchBtn, &backBtn, &stopHostBtn, &dropBtn, &disconnectBtn })
            b->setWantsKeyboardFocus (false);
        rebuild();
        startTimerHz (2);
    }

    int heightForWidth (int w) override
    {
        const bool narrow = w < 520;
        switch (current())
        {
            case Mode::idle:        return (touchUi() ? cardH() : (narrow ? 2 * cardH() + 12 : cardH()))
                                          + 64 + (error.isNotEmpty() ? 34 : 0);
            case Mode::hosting:     return 260;
            case Mode::controlled:  return 220;
            case Mode::controlling: return 200;
            case Mode::choosing:
            {
                const int bh = ModalMetrics::buttonHeight;
                return 48 + 26 + jmax (1, (int) rows.size()) * 58 + 30 + bh + 18 + bh + (error.isNotEmpty() ? 34 : 0);
            }
        }
        return 300;
    }

    void paint (Graphics& g) override
    {
        auto r = getLocalBounds();
        // the state, on top
        auto top = r.removeFromTop (40);
        const auto m = current();
        const Colour dot = m == Mode::controlling || m == Mode::controlled ? Palette::meterIn : m == Mode::hosting ? Palette::amber : Palette::dim;
        g.setColour (dot);
        g.fillEllipse (top.removeFromLeft (14).withSizeKeepingCentre (10, 10).toFloat());
        top.removeFromLeft (8);
        g.setColour (Palette::text);
        g.setFont (FontOptions (15.0f, Font::bold));
        g.drawFittedText (stateText(), top, Justification::centredLeft, 1, 0.8f);
        if (m == Mode::hosting)
        {
            auto b = pinArea;
            const auto addrs = RemoteLink::localAddresses();
            b.removeFromTop (6);
            g.setColour (Palette::text);
            g.setFont (FontOptions (26.0f, Font::bold));
            g.drawFittedText (RemoteLink::thisDeviceName(), b.removeFromTop (40), Justification::centred, 1, 0.7f);
            g.setColour (Palette::blue);
            g.setFont (FontOptions (Font::getDefaultMonospacedFontName(), 20.0f, Font::bold));
            g.drawFittedText (addrs.isEmpty() ? "Sem rede Wi-Fi"_t : addrs[0], b.removeFromTop (30), Justification::centred, 1, 0.8f);
            if (addrs.size() > 1)
            {
                g.setColour (Palette::dim);
                g.setFont (FontOptions (12.5f));
                g.drawFittedText ("também "_t + addrs.joinIntoString (", ", 1), b.removeFromTop (20), Justification::centred, 1, 0.8f);
            }
            b.removeFromTop (10);
            g.setColour (Palette::dim);
            g.setFont (FontOptions (13.5f));
            g.drawFittedText ("No outro aparelho: Remoto  >  Controlar outro aparelho, e toque neste."_t, b, Justification::centredTop, 2);
        }
        if (m == Mode::controlled || m == Mode::controlling)
        {
            g.setColour (Palette::dim);
            g.setFont (FontOptions (14.0f));
            g.drawFittedText (m == Mode::controlling
                                  ? "Tudo o que você faz aqui é feito em "_t + link().remoteName + ": canais, plugins (os do PC abrem a janela deles), "
                                    "rotas, áudio, gravação e teste de carga. Ao desconectar, este aparelho volta ao seu próprio rig."_t
                                  : "Este aparelho continua funcionando normalmente: o que você muda aqui aparece lá, e vice-versa."_t,
                              infoArea, Justification::topLeft, 4);
        }
        if (m == Mode::choosing)
        {
            const auto f = address.getBounds().toFloat();
            g.setColour (Palette::bg);
            g.fillRoundedRectangle (f, 7.0f);
            g.setColour (address.hasKeyboardFocus (true) ? Palette::blue : Palette::border);
            g.drawRoundedRectangle (f.reduced (0.5f), 7.0f, 1.2f);
            g.setColour (Palette::dim);
            g.setFont (FontOptions (12.0f, Font::bold));
            g.drawText (searching ? "PROCURANDO NA REDE..."_t : rows.empty() ? "NENHUM APARELHO ENCONTRADO"_t : "APARELHOS NA REDE"_t, listHeading, Justification::centredLeft);
            g.drawText (rows.empty() ? "DIGITE O ENDEREÇO DO OUTRO APARELHO"_t : "OU DIGITE O ENDEREÇO"_t, manualHeading, Justification::centredLeft);
        }
        if (error.isNotEmpty())
        {
            g.setColour (Palette::red);
            g.setFont (FontOptions (13.5f));
            g.drawFittedText (error, errorArea, Justification::centredLeft, 2);
        }
    }

    void resized() override
    {
        auto r = getLocalBounds();
        r.removeFromTop (48);
        errorArea = error.isNotEmpty() && current() != Mode::choosing ? r.removeFromBottom (34) : Rectangle<int>();
        const int bh = ModalMetrics::buttonHeight;
        switch (current())
        {
            case Mode::idle:
            {
                if (touchUi())
                {
                    controlCard.setBounds (r.removeFromTop (cardH()));   // controller only: no host card
                    break;
                }
                const bool narrow = getWidth() < 520;
                auto cards = r.removeFromTop (narrow ? 2 * cardH() + 12 : cardH());
                if (narrow)
                {
                    controlCard.setBounds (cards.removeFromTop (cardH()));
                    cards.removeFromTop (12);
                    hostCard.setBounds (cards.removeFromTop (cardH()));
                }
                else
                {
                    const int w = (cards.getWidth() - 14) / 2;
                    controlCard.setBounds (cards.removeFromLeft (w));
                    cards.removeFromLeft (14);
                    hostCard.setBounds (cards);
                }
                break;
            }
            case Mode::hosting:
                stopHostBtn.setBounds (r.removeFromBottom (bh).withSizeKeepingCentre (jmin (260, r.getWidth()), bh));
                pinArea = r.reduced (0, 4);
                break;
            case Mode::controlled:
            {
                dropBtn.setBounds (r.removeFromBottom (bh).withSizeKeepingCentre (jmin (260, r.getWidth()), bh));
                infoArea = r.reduced (0, 8);
                break;
            }
            case Mode::controlling:
                disconnectBtn.setBounds (r.removeFromBottom (bh).withSizeKeepingCentre (jmin (260, r.getWidth()), bh));
                infoArea = r.reduced (0, 8);
                break;
            case Mode::choosing:
            {
                auto foot = r.removeFromBottom (bh);
                backBtn.setBounds (foot.removeFromLeft (fittedButtonWidth (backBtn, bh)));
                searchBtn.setBounds (foot.removeFromLeft (fittedButtonWidth (searchBtn, bh)).withTrimmedLeft (10));
                listHeading = r.removeFromTop (26);
                for (auto& d : rows)
                {
                    d->setBounds (r.removeFromTop (50));
                    r.removeFromTop (8);
                }
                if (rows.empty()) r.removeFromTop (58);
                manualHeading = r.removeFromTop (30).withTrimmedTop (4);
                const bool narrow = getWidth() < 520;
                auto manual = r.removeFromTop (bh);
                connectBtn.setBounds (manual.removeFromRight (fittedButtonWidth (connectBtn, bh)));
                manual.removeFromRight (8);
                address.setBounds (manual);
                ignoreUnused (narrow);
                if (error.isNotEmpty()) errorArea = r.removeFromTop (38).withTrimmedTop (4);
                break;
            }
        }
    }

private:
public:
    void testChoose() { mode = Mode::choosing; rebuild(); search(); }   // --remote-shots
    void testError (const String& e) { error = e; rebuild(); }
private:
    enum class Mode { idle, choosing, hosting, controlled, controlling };
    RemoteLink& link() { return *mc.link; }
    static int cardH() { return touchUi() ? 136 : 124; }
    Mode current()
    {
        if (link().isControlling()) return Mode::controlling;
        if (link().isControlled()) return Mode::controlled;
        return mode == Mode::choosing ? Mode::choosing : Mode::idle;   // hosting is always on: show the two cards
    }
    String stateText()
    {
        switch (current())
        {
            case Mode::controlling: return "Controlando "_t + link().remoteName;
            case Mode::controlled:  return "Controlado por "_t + link().controllerName;
            case Mode::hosting:     return "Este aparelho pode ser controlado"_t;
            case Mode::choosing:    return connecting ? "Conectando..."_t : "Controlar outro aparelho"_t;
            case Mode::idle:        return touchUi() ? "Não conectado"_t : "Desligado"_t;
        }
        return {};
    }

    void rebuild()
    {
        for (auto* c : std::initializer_list<Component*> { &controlCard, &hostCard, &address, &connectBtn, &searchBtn, &backBtn, &stopHostBtn, &dropBtn, &disconnectBtn })
            removeChildComponent (c);
        for (auto& d : rows) removeChildComponent (d.get());
        const auto m = current();
        lastMode = m;
        if (m == Mode::idle)
        {
            addAndMakeVisible (controlCard);
            if (! touchUi())   // a tablet only controls: it is never exposed to be controlled
                addAndMakeVisible (hostCard);
        }
        if (m == Mode::hosting) addAndMakeVisible (stopHostBtn);
        if (m == Mode::controlled) addAndMakeVisible (dropBtn);
        if (m == Mode::controlling) addAndMakeVisible (disconnectBtn);
        if (m == Mode::choosing)
        {
            for (auto* c : std::initializer_list<Component*> { &address, &connectBtn, &searchBtn, &backBtn }) addAndMakeVisible (c);
            for (auto& d : rows) addAndMakeVisible (*d);
        }
        if (auto* o = findParentComponentOfClass<Overlay>()) { o->resized(); o->repaint(); }
        resized();
        repaint();
    }
    void search()
    {
        searching = true;
        rows.clear();
        rebuild();
        SafePointer<RemotePanel> safe (this);
        RemoteLink::discover ([safe] (std::vector<RemoteLink::Found> found)
        {
            if (safe == nullptr) return;
            safe->searching = false;
            safe->rows.clear();
            for (auto& f : found)
            {
                auto row = std::make_unique<DeviceRow> (f.name, f.address);
                auto* raw = row.get();
                row->onClick = [safe, raw]
                {
                    if (safe == nullptr) return;
                    for (auto& d : safe->rows) d->setToggleState (d.get() == raw, dontSendNotification);
                    safe->address.setText (raw->address, false);
                    safe->connectNow();
                };
                safe->rows.push_back (std::move (row));
            }

            safe->rebuild();
        });
    }
    void connectNow()
    {
        const auto a = address.getText().trim();
        if (a.isEmpty()) { error = "Toque num aparelho da lista ou digite o endereço."_t; rebuild(); return; }
        error.clear();
        connecting = true;
        rebuild();
        SafePointer<RemotePanel> safe (this);
        link().connect (a, RemoteLink::tcpPort, [safe] (String e)
        {
            if (safe == nullptr) return;
            safe->connecting = false;
            safe->error = e;
            safe->rebuild();
            if (e.isEmpty())   // connected: the dialog's done
                if (auto* o = safe->findParentComponentOfClass<Overlay>()) o->close();
        });
    }
    void timerCallback() override
    {
        if (current() != lastMode) rebuild();   // connected or let go meanwhile
        else repaint();
    }

    MainComponent& mc;
    Mode mode = Mode::idle, lastMode = Mode::idle;
    bool searching = false, connecting = false;
    String error;
    ChoiceCard controlCard { "Controlar outro aparelho"_t, "Este aparelho vira o controle do LiveRig de outro (um PC ou outro celular), "
                                                             "com o app inteiro. Os plugins do PC abrem a janela deles aqui."_t, Palette::blue },
               hostCard { "Sempre disponível para controle"_t, "Este aparelho está sempre exposto na rede. No outro aparelho: "
                                                         "Remoto > Controlar outro aparelho, e toque neste."_t, Palette::amber };
    CentredTextEditor address;
    TextButton connectBtn { "Conectar"_t }, searchBtn { "Procurar de novo"_t }, backBtn { "Voltar"_t },
               stopHostBtn { "Não permitir mais"_t }, dropBtn { "Desconectar o controle"_t }, disconnectBtn { "Desconectar"_t };
    std::vector<std::unique_ptr<DeviceRow>> rows;
    Rectangle<int> pinArea, infoArea, listHeading, manualHeading, errorArea;
};

void MainComponent::showRemote()
{
    if (link == nullptr) link = std::make_unique<RemoteLink> (*this);
    if (auto* o = Overlay::panel ("Controle remoto"_t, std::make_unique<RemotePanel> (*this), 680, 400))
        if (touchUi()) o->setAlignTop();
}

// the controlled device's audio settings, on the controller: the touch settings' rows, asked of the other device
class RemoteAudioSettings : public Component, public FitsContent, private ChangeListener
{
public:
    explicit RemoteAudioSettings (RemoteLink& l) : link (l)
    {
        for (auto* b : { &type, &output, &input, &rate, &buffer, &channels })
        {
            b->setWantsKeyboardFocus (false);
            addAndMakeVisible (b);
        }
        type.onClick = [this] { pick ("Tipo de dispositivo"_t, list ("types"), info()["type"], "type"); };
        output.onClick = [this] { auto o = list ("outputs"); o.insert (0, "Nenhum"_t); pick ("Saída"_t, o, info()["output"], "output"); };
        input.onClick = [this] { auto o = list ("inputs"); o.insert (0, "Nenhum"_t); pick ("Entrada"_t, o, info()["input"], "input"); };
        rate.onClick = [this]
        {
            StringArray o;
            if (auto* a = info()["rates"].getArray()) for (auto& v : *a) o.add (String (roundToInt ((double) v)) + " Hz");
            pick ("Taxa de amostragem"_t, o, String (roundToInt ((double) info()["rate"])) + " Hz", "rate");
        };
        buffer.onClick = [this]
        {
            StringArray o;
            const double sr = jmax (1.0, (double) info()["rate"]);
            if (auto* a = info()["buffers"].getArray()) for (auto& v : *a) o.add (String ((int) v) + "  (" + String ((int) v * 1000.0 / sr, 1) + " ms)");
            pick ("Tamanho do buffer"_t, o, {}, "buffer");
        };
        channels.onClick = [this] { link.sendAudio ("allChannels", {}); };
        link.devInfoChanged.addChangeListener (this);
        refresh();
    }
    ~RemoteAudioSettings() override { link.devInfoChanged.removeChangeListener (this); }
    int heightForWidth (int) override { return 6 * (ModalMetrics::buttonHeight + 8); }
    int preferredWidth() override
    {
        int widest = 0;
        for (auto* b : { &type, &output, &input, &rate, &buffer, &channels })
            widest = jmax (widest, b->getBestWidthForHeight (ModalMetrics::buttonHeight));
        return widest + 24;
    }
    void resized() override
    {
        auto r = getLocalBounds();
        const int rowH = jmin (ModalMetrics::buttonHeight + 8, r.getHeight() / 6);
        for (auto* b : { &type, &output, &input, &rate, &buffer, &channels })
            b->setBounds (r.removeFromTop (rowH).reduced (0, 4));
    }
private:
    var info() const { return link.devInfo; }
    StringArray list (const char* key) const
    {
        StringArray o;
        if (auto* a = info()[key].getArray()) for (auto& v : *a) o.add (v.toString());
        return o;
    }
    void pick (const String& title, const StringArray& options, const var& current, const String& op)
    {
        SafePointer<RemoteAudioSettings> safe (this);
        Overlay::choose (title, options, current.toString(), [safe, op] (String v)
        {
            if (safe == nullptr || v.isEmpty()) return;
            safe->link.sendAudio (op, v == "Nenhum"_t ? String() : v);
        });
    }
    void changeListenerCallback (ChangeBroadcaster*) override { refresh(); }
    void refresh()
    {
        const auto i = info();
        const double sr = jmax (1.0, (double) i["rate"]);
        type.setButtonText ("Tipo:  "_t + i["type"].toString());
        output.setButtonText ("Saída:  "_t + (i["output"].toString().isNotEmpty() ? i["output"].toString() : "Nenhum"_t));
        input.setButtonText ("Entrada:  "_t + (i["input"].toString().isNotEmpty() ? i["input"].toString() : "Nenhum"_t));
        rate.setButtonText ("Taxa:  "_t + String (roundToInt ((double) i["rate"])) + " Hz");
        buffer.setButtonText ("Buffer:  "_t + String ((int) i["buffer"]) + " samples  (" + String ((int) i["buffer"] * 1000.0 / sr, 1) + " ms)");
        channels.setButtonText ("Canais:  "_t + String (i["inNames"].size()) + " entradas, "_t + String (i["outNames"].size()) + " saídas   -   ligar todos"_t);
    }
    RemoteLink& link;
    TextButton type, output, input, rate, buffer, channels;
};

// a PC plugin seen from the controller: its own window as the PC draws it; touches go back as its mouse
class RemotePluginView : public Component
{
public:
    RemotePluginView (RemoteLink& l, int c, int s, String t) : link (l), ch (c), slot (s), title (std::move (t))
    {
        setOpaque (true);
        for (auto* b : { &mouseBtn, &keysBtn })
        {
            b->setWantsKeyboardFocus (false);
            bar.addAndMakeVisible (b);
        }
        for (auto* b : { &shiftBtn, &altBtn })
        {
            b->setWantsKeyboardFocus (false);
            b->setClickingTogglesState (false);
            bar.addAndMakeVisible (b);
        }
        bar.setSize (touchUi() ? 330 : 290, 34);
        bar.onResize = [this]
        {
            auto r = bar.getLocalBounds();
            keysBtn.setBounds (r.removeFromRight (touchUi() ? 108 : 88));
            r.removeFromRight (6);
            mouseBtn.setBounds (r.removeFromRight (touchUi() ? 108 : 88));
            r.removeFromRight (6);
            altBtn.setBounds (r.removeFromRight (44));
            r.removeFromRight (4);
            shiftBtn.setBounds (r.removeFromRight (48));
        };
        shiftBtn.onClick = [this] { modifierTap (false); };
        altBtn.onClick = [this] { modifierTap (true); };
        shiftBtn.setTooltip ("Toque: usa no próximo clique. Dois toques: fixa."_t);
        altBtn.setTooltip ("Toque: usa no próximo clique. Dois toques: fixa."_t);
        updateModButtons();
        addAndMakeVisible (bar);
        closeBtn.setColour (TextButton::buttonColourId, Colours::transparentBlack);
        closeBtn.setColour (TextButton::buttonOnColourId, Colours::transparentBlack);
        closeBtn.setColour (TextButton::textColourOffId, Colours::white);
        closeBtn.setColour (TextButton::textColourOnId, Colours::white);
        closeBtn.onClick = [this] { if (onClose) onClose(); };
        addAndMakeVisible (closeBtn);
        mouseBtn.setClickingTogglesState (true);
        mouseBtn.setTooltip ("Para plugins que não respondem ao toque: move o mouse de verdade no PC"_t);
        mouseBtn.onClick = [this] { link.guiMode (mouseBtn.getToggleState()); };
        keysBtn.onClick = [this]
        {
            SafePointer<RemotePluginView> safe (this);
            Overlay::prompt ("Digitar no plugin"_t, {}, "Enviar"_t, [safe] (String t)
            {
                if (safe != nullptr && t.isNotEmpty()) safe->link.guiText (t + "\n");
            });
        };
        link.onGuiFrame = [this] (const MemoryBlock& b) { frame (b); };
        link.onGuiState = [this] (const String& t) { message = t; canvas = {}; repaint(); };
        link.openGui (ch, slot);
    }
    // Mouse real and Teclado, plus the close X: floating over the stream, not a bar that takes its height
    struct Bar : Component { std::function<void()> onResize; void resized() override { if (onResize) onResize(); } } bar;
    std::function<void()> onClosed, onClose;
    ~RemotePluginView() override
    {
        if (onClosed) onClosed();
        link.onGuiFrame = nullptr;
        link.onGuiState = nullptr;
        link.closeGui();
    }
    void resized() override
    {
        auto top = getLocalBounds().withHeight (44).reduced (6, 6);
        closeBtn.setBounds (top.removeFromRight (32));
        top.removeFromRight (6);
        const int bw = jmin (bar.getWidth(), jmax (0, top.getWidth() / 2));
        bar.setBounds (top.removeFromRight (bw));
        top.removeFromRight (8);
        titleArea = top;
    }
    void paint (Graphics& g) override
    {
        g.fillAll (Colours::black);
        if (canvas.isValid())
        {
            g.setImageResamplingQuality (Graphics::highResamplingQuality);
            g.drawImageTransformed (canvas, toView());
        }
        else
        {
            g.setColour (Palette::dim);
            g.setFont (FontOptions (15.0f));
            g.drawFittedText (message.isNotEmpty() ? message : "Abrindo a tela do plugin no "_t + link.remoteName + "...", area().reduced (24), Justification::centred, 4);
        }
        // the name and the controls, floating on a dark translucent strip: the stream uses the whole height
        const auto strip = getLocalBounds().withHeight (44).reduced (6, 6).toFloat();
        g.setColour (Colours::black.withAlpha (0.55f));
        g.fillRoundedRectangle (strip, 8.0f);
        if (! titleArea.isEmpty())
        {
            g.setColour (Colours::white);
            g.setFont (FontOptions (15.0f, Font::bold));
            g.drawFittedText (title, titleArea, Justification::centredLeft, 1, 0.8f);
        }
    }
    void mouseDown (const MouseEvent& e) override { send (e.mods.isPopupMenu() ? 6 : 1, e.position); }
    void mouseDrag (const MouseEvent& e) override { if (! e.mods.isPopupMenu()) send (2, e.position); }
    void mouseUp (const MouseEvent& e) override { if (! e.mods.isPopupMenu()) send (3, e.position); }
    void mouseDoubleClick (const MouseEvent& e) override { send (5, e.position); }
    void mouseWheelMove (const MouseEvent& e, const MouseWheelDetails& w) override
    {
        send (4, e.position, roundToInt ((w.deltaY != 0.0f ? w.deltaY : w.deltaX) * 480.0f));
    }

private:
    Rectangle<int> area() const { return getLocalBounds(); }
    // the PC's pixels fitted into the view, centred
    AffineTransform toView() const
    {
        const auto a = area().toFloat();
        const float k = jmin (a.getWidth() / (float) canvas.getWidth(), a.getHeight() / (float) canvas.getHeight());
        return AffineTransform::scale (k).translated (a.getX() + (a.getWidth() - canvas.getWidth() * k) * 0.5f,
                                                      a.getY() + (a.getHeight() - canvas.getHeight() * k) * 0.5f);
    }
    int heldMods() const { return (shiftLocked ? 1 : 0) | (altLocked ? 2 : 0); }
    int effectiveMods() const { return heldMods() | (shiftOneShot ? 1 : 0) | (altOneShot ? 2 : 0); }
    void updateModButtons()
    {
        auto set = [] (TextButton& b, bool locked, bool one)
        {
            b.setColour (TextButton::buttonColourId, locked ? Palette::blue.darker (0.25f) : one ? Palette::amber.darker (0.25f) : Palette::card);
            b.setColour (TextButton::textColourOffId, locked || one ? Colours::white : Palette::text);
            b.repaint();
        };
        set (shiftBtn, shiftLocked, shiftOneShot);
        set (altBtn, altLocked, altOneShot);
    }
    void modifierTap (bool isAlt)
    {
        auto& last = isAlt ? lastAltTap : lastShiftTap;
        auto& locked = isAlt ? altLocked : shiftLocked;
        auto& one = isAlt ? altOneShot : shiftOneShot;
        const double now = Time::getMillisecondCounterHiRes();
        ++modToken;   // a new tap cancels a pending one-shot clear
        if (now - last < 400.0)
        {
            locked = ! locked;   // two taps: fix it on/off
            one = false;
        }
        else if (! locked)
            one = true;          // one tap: use it on the next touch
        last = now;
        updateModButtons();
        link.guiMods (heldMods());   // a fixed key is held now; a one-shot waits for the plugin touch
    }
    void scheduleModClear()
    {
        if (! shiftOneShot && ! altOneShot) return;
        const int token = ++modToken;
        SafePointer<RemotePluginView> safe (this);
        Timer::callAfterDelay (300, [safe, token]
        {
            if (safe == nullptr || safe->modToken != token) return;
            safe->shiftOneShot = safe->altOneShot = false;
            safe->updateModButtons();
            safe->link.guiMods (safe->heldMods());
        });
    }
    void send (int kind, Point<float> p, int value = 0)
    {
        if (! canvas.isValid()) return;
        link.guiMods (effectiveMods());   // Shift/Alt held on the PC for this touch
        const auto q = p.transformedBy (toView().inverted());
        link.guiInput (kind, jlimit (0, canvas.getWidth() - 1, roundToInt (q.x)), jlimit (0, canvas.getHeight() - 1, roundToInt (q.y)), value);
        if (kind == 3 || kind == 4 || kind == 5 || kind == 6) scheduleModClear();
    }
    void frame (const MemoryBlock& b)
    {
        MemoryInputStream in (b, false);
        in.readInt(); in.readInt();   // channel, slot
        const int w = in.readInt(), h = in.readInt(), x = in.readInt(), y = in.readInt();
        lastMs = in.readFloat();
        const int n = in.readInt();
        lastKb = n / 1024.0;
        if (w > 0 && h > 0 && (! canvas.isValid() || canvas.getWidth() != w || canvas.getHeight() != h))
            canvas = Image (Image::RGB, w, h, true);
        MemoryBlock jpg;
        in.readIntoMemoryBlock (jpg, n);
        const auto part = JPEGImageFormat::loadFrom (jpg.getData(), jpg.getSize());
        if (part.isValid() && canvas.isValid())
        {
            Graphics g (canvas);
            g.drawImageAt (part, x, y);
            repaint (area().toFloat().getIntersection (Rectangle<float> ((float) x, (float) y, (float) part.getWidth(), (float) part.getHeight())
                                                            .transformedBy (toView())).getSmallestIntegerContainer().expanded (2));
        }
        link.guiAck();
    }

    RemoteLink& link;
    int ch, slot;
    Image canvas;
    String message, title;
    double lastKb = 0.0;
    float lastMs = 0.0f;
    Rectangle<int> info, titleArea;
    TextButton mouseBtn { "Mouse real"_t }, keysBtn { "Teclado"_t }, closeBtn { "X" }, shiftBtn { "Shift" }, altBtn { "Alt" };
    bool shiftLocked = false, shiftOneShot = false, altLocked = false, altOneShot = false;
    double lastShiftTap = 0.0, lastAltTap = 0.0;
    int modToken = 0;
};

// an insert the controller can't run, while controlling: its window from the controlled PC
bool MainComponent::openRemotePluginWindow (int ch, int slot)
{
    if (link == nullptr || ! link->isControlling()) return false;
    // one at a time; and none for a moment after one opened or closed: the phone turns then, the rack is laid out
    // again under the finger, and the same touch would land on other inserts
    const double now = Time::getMillisecondCounterHiRes();
    if (remoteWindow != nullptr || now - remoteWindowAt < 1000.0) return true;
    remoteWindowAt = now;
    auto& sl = engine.channel (ch).slots[slot];
    const auto title = engine.channel (ch).name + "  -  " + sl.name;
    auto view = std::make_unique<RemotePluginView> (*link, ch, slot, title);
    auto* raw = view.get();
    view->onClosed = [safe = SafePointer<MainComponent> (this)] { if (safe != nullptr) safe->remoteWindowAt = Time::getMillisecondCounterHiRes(); };
    // the plugin image edge to edge; the name, the input mode and the X float over its top
    if (auto* o = Overlay::panel (title, std::move (view), getWidth(), getHeight()))
    {
        o->setFillScreen();
        o->setContentOnly();
        raw->onClose = [safe = SafePointer<Overlay> (o)] { if (safe != nullptr) safe->close(); };
        remoteWindow = o;
    }
    return true;
}

bool MainComponent::showRemoteAudioSettings()
{
    if (link == nullptr || ! link->isControlling()) return false;
    if (auto* o = Overlay::panel ("Áudio de "_t + link->remoteName, std::make_unique<RemoteAudioSettings> (*link), 720, 460))
        o->addButton ("Concluir"_t, true, {});
    return true;
}

// --remote-host: this instance can be controlled (on 127.0.0.1 only: tests); --remote-dump <file> writes its rig
// there when the controller lets go, then quits
void MainComponent::hostForTest (const File& dump)
{
    if (link == nullptr) link = std::make_unique<RemoteLink> (*this);
    skipAutosave = true;
    if (! link->startHosting ("127.0.0.1", RemoteLink::testPort)) { MessageManager::callAsync ([] { JUCEApplication::getInstance()->systemRequestedQuit(); }); return; }
    auto* self = this;
    link->onEvent = [this, self, dump] (const String& e)
    {
        if (e.startsWith ("controlled by"))   // this PC used at the same time: an edit of its own, a few seconds in
            Timer::callAfterDelay (3500, [safe = SafePointer<MainComponent> (self)]
            {
                if (safe == nullptr || safe->engine.visibleChannels < 4) return;
                auto& c = safe->engine.channel (safe->engine.order[3]);
                c.name = "Do PC";
                c.gain = 0.25f;
                safe->rack.changed();
            });
        if (e == "controller gone")
        {
            if (dump != File())
            {
                engine.saveRig()->writeTo (dump);
                String t;   // every plugin's parameters, to compare with what the controller set
                for (int row = 0; row < engine.visibleChannels; ++row)
                {
                    auto& c = engine.channel (engine.order[(size_t) row]);
                    for (int s = 0; s < c.slots.size(); ++s)
                        if (auto* p = c.slots[s].plugin.get())
                        {
                            t << c.name << " / " << s << " " << c.slots[s].name << ":";
                            for (auto* q : p->getParameters()) t << " " << String (q->getValue(), 3);
                            t << newLine;
                        }
                }
                dump.withFileExtension (".params.txt").replaceWithText (t);
            }
            MessageManager::callAsync ([] { JUCEApplication::getInstance()->systemRequestedQuit(); });
        }
    };
}

// --test-link <report>: connect to 127.0.0.1, change the rig as a user would (a track, a plugin, a
// parameter, mute, gain, routing), check meters come back, let go; the host's dump shows what arrived
void MainComponent::testLink (const File& report)
{
    if (link == nullptr) link = std::make_unique<RemoteLink> (*this);
    skipAutosave = true;
    auto log = std::make_shared<String>();
    link->onEvent = [log] (const String& e) { *log << e << "\n"; };
    SafePointer<MainComponent> safe (this);
    Timer::callAfterDelay (1, [safe, report, log]
    {
        if (safe == nullptr) return;
        safe->link->connect ("127.0.0.1", RemoteLink::testPort, [safe, report, log] (String error)
        {
            if (safe == nullptr) return;
            if (error.isNotEmpty()) { report.replaceWithText (*log + "FAIL connect: " + error); JUCEApplication::getInstance()->systemRequestedQuit(); return; }
            auto& e = safe->engine;
            *log << "tracks received: " << e.visibleChannels << ", device: " << (e.deviceManager.getCurrentAudioDevice() != nullptr ? e.deviceManager.getCurrentAudioDevice()->getName() : String ("none")) << "\n";
            Timer::callAfterDelay (800, [safe, report, log]
            {
                if (safe == nullptr) return;
                auto& e = safe->engine;
                const int ch = e.addTrack();
                e.channel (ch).name = "Remoto Teste";
                PluginDescription eq;
                for (auto& d : e.knownPlugins.getTypes()) if (d.name == "LiveRig EQ15") eq = d;
                String err;
                const bool loaded = e.loadPlugin (ch, 0, eq, err);
                e.tidySlots (ch);
                *log << "local plugin: " << (loaded ? "ok" : err) << "\n";
                // the picker's way for a plugin only the controlled PC has: an offline slot here, a real plugin there
                int vst = 0;
                PluginDescription remoteOnly;
                for (auto& d : e.knownPlugins.getTypes())
                    if (d.pluginFormatName != "LiveRig") { ++vst; if (remoteOnly.name.isEmpty() || d.name.containsIgnoreCase ("CLA-2A")) remoteOnly = d; }
                *log << "picker list: " << e.knownPlugins.getNumTypes() << " plugins (" << vst << " not LiveRig's), from the PC\n";
                if (remoteOnly.name.isNotEmpty()) { e.addOfflineSlot (ch, 1, remoteOnly); *log << "remote-only insert: " << remoteOnly.name << "\n"; }
                // exercise the bus/send sync too
                if (const int btest = e.addBus(); btest >= 0)
                {
                    e.setSend (ch, btest, 0.5f);
                    e.setBusPre (btest, false);
                    *log << "bus test: " << btest << "\n";
                }
                safe->tracksChanged();
                Timer::callAfterDelay (600, [safe, report, log, ch]
                {
                    if (safe == nullptr) return;
                    auto& e = safe->engine;
                    if (auto* p = e.channel (ch).slots[0].plugin.get()) p->getParameters()[1]->setValueNotifyingHost (0.25f);
                    e.channel (ch).mute = true;
                    e.channel (ch).gain = 0.5f;
                    e.setIO (ch, 0, -1, 1, -1);
                    if (e.visibleChannels > 1) e.channel (e.order[0]).name = "Renomeado";
                    if (e.visibleChannels > 2) e.deleteTrack (1);   // "Kick Out" goes
                    e.moveRow (0, 2);                               // and the first track moves down two
                    Timer::callAfterDelay (1500, [safe, report, log]
                    {
                        if (safe == nullptr) return;
                        *log << "meters received: " << safe->link->metersReceived << "\n";
                        bool seen = false;
                        for (int row = 0; row < safe->engine.visibleChannels; ++row)
                            if (auto& c = safe->engine.channel (safe->engine.order[(size_t) row]); c.name == "Do PC")
                                seen = std::abs (c.gain.load() - 0.25f) < 1e-4f;
                        *log << "the PC's own edit arrived here: " << (seen ? "yes" : "NO") << "\n";
                        // a take on the controlled device, started and stopped from here
                        auto& rec = safe->engine.recorder;
                        const auto error = rec.start (File(), { 0 }, { "Remote In 1" }, 48000.0, Recorder::Options());
                        *log << "remote take asked: " << (error.isEmpty() ? String ("ok") : error) << "\n";
                        Timer::callAfterDelay (2000, [safe, report, log]
                        {
                            if (safe == nullptr) return;
                            auto& r = safe->engine.recorder;
                            *log << "recording there: " << (r.isRecording() ? "yes" : "no") << ", " << r.samplesRecorded() << " samples, in "
                                 << r.takeFolder().getFullPathName() << "\n";
                            r.stop();
                            auto end = [safe, report, log]
                            {
                                if (safe == nullptr) return;
                                *log << "meters received: " << safe->link->metersReceived << "\n";
                                safe->link->disconnect();
                                *log << "own rig back: " << safe->engine.visibleChannels << " tracks\n";
                                report.replaceWithText (*log);
                                Timer::callAfterDelay (500, [] { JUCEApplication::getInstance()->systemRequestedQuit(); });
                            };
                            // LIVERIG_LINK_GUI=<name>: the window of an insert this instance can't run, streamed from the host:
                            // frames, sizes and times, a drag on it (window messages: the real mouse never moves), the picture
                            auto finish = [safe, report, log, end]
                            {
                                const auto want = SystemStats::getEnvironmentVariable ("LIVERIG_LINK_GUI", {});
                                if (safe == nullptr || want.isEmpty()) { end(); return; }
                                auto& e = safe->engine;
                                int gch = -1, gslot = -1;
                                for (int row = 0; row < e.visibleChannels && gch < 0; ++row)
                                {
                                    auto& c = e.channel (e.order[(size_t) row]);
                                    for (int s = 0; s < c.slots.size(); ++s)
                                        if (! c.slots[s].isEmpty() && c.slots[s].name.containsIgnoreCase (want))   // (on the same PC it loads here too)
                                        { gch = e.order[(size_t) row]; gslot = s; break; }
                                }
                                if (gch < 0) { *log << "gui: no insert named " << want << "\n"; end(); return; }
                                auto canvas = std::make_shared<Image>();
                                auto stats = std::make_shared<Array<float>>();
                                auto link = safe->link.get();
                                link->onGuiState = [log] (const String& t) { *log << "gui state: " << t << "\n"; };
                                link->onGuiFrame = [link, canvas, stats] (const MemoryBlock& b)
                                {
                                    MemoryInputStream in (b, false);
                                    in.readInt(); in.readInt();
                                    const int w = in.readInt(), h = in.readInt(), x = in.readInt(), y = in.readInt();
                                    stats->add (in.readFloat());
                                    const int n = in.readInt();
                                    MemoryBlock jpg;
                                    in.readIntoMemoryBlock (jpg, n);
                                    if (! canvas->isValid() || canvas->getWidth() != w || canvas->getHeight() != h) *canvas = Image (Image::RGB, w, h, true);
                                    const double t0 = Time::getMillisecondCounterHiRes();
                                    const auto part = JPEGImageFormat::loadFrom (jpg.getData(), jpg.getSize());
                                    stats->add ((float) (Time::getMillisecondCounterHiRes() - t0));
                                    Graphics g (*canvas);
                                    g.drawImageAt (part, x, y);
                                    link->guiAck();
                                };
                                *log << "gui: opening " << e.channel (gch).slots[gslot].name << "\n";
                                link->openGui (gch, gslot);
                                Timer::callAfterDelay (3000, [safe, log, link, canvas, stats, end, report]
                                {
                                    if (safe == nullptr) return;
                                    float grab = 0, dec = 0;
                                    for (int i = 0; i + 1 < stats->size(); i += 2) { grab += (*stats)[i]; dec += (*stats)[i + 1]; }
                                    const int n = jmax (1, stats->size() / 2);
                                    *log << "gui: " << link->guiFrames << " frames in 3 s (idle after the first), " << String (link->guiBytes / 1024.0, 1)
                                         << " KB, window " << canvas->getWidth() << "x" << canvas->getHeight()
                                         << ", PC grab+encode " << String (grab / n, 1) << " ms, decode here " << String (dec / n, 1) << " ms\n";
                                    const int f0 = link->guiFrames;
                                    const auto b0 = link->guiBytes;
                                    const auto at = StringArray::fromTokens (SystemStats::getEnvironmentVariable ("LIVERIG_LINK_GUI_AT", {}), ",", {});   // where to drag
                                    const bool real = SystemStats::getEnvironmentVariable ("LIVERIG_LINK_GUI_REAL", {}).isNotEmpty();
                                    link->guiMode (real);
                                    const int cx = at.size() == 2 ? at[0].getIntValue() : canvas->getWidth() / 2, cy = at.size() == 2 ? at[1].getIntValue() : canvas->getHeight() / 2;
                                    link->guiInput (7, cx, cy, 0);
                                    link->guiInput (1, cx, cy, 0);
                                    for (int k = 1; k <= 10; ++k) link->guiInput (2, cx, cy - k * 6, 0);
                                    link->guiInput (3, cx, cy - 60, 0);
                                    Timer::callAfterDelay (1500, [safe, log, link, canvas, f0, b0, end, report]
                                    {
                                        if (safe == nullptr) return;
                                        *log << "gui after a drag: " << (link->guiFrames - f0) << " frames, " << String ((link->guiBytes - b0) / 1024.0, 1) << " KB\n";
                                        if (canvas->isValid())
                                            if (auto out = report.withFileExtension (".gui.png").createOutputStream()) { out->setPosition (0); out->truncate(); PNGImageFormat().writeImageToStream (*canvas, *out); }
                                        link->onGuiFrame = nullptr;
                                        link->closeGui();
                                        Timer::callAfterDelay (500, end);
                                    });
                                });
                            };
                            if (SystemStats::getEnvironmentVariable ("LIVERIG_LINK_STRESS", {}).isEmpty())
                            {
                                Timer::callAfterDelay (800, finish);
                                return;
                            }
                            // the stress test, run there; the result comes back
                            safe->link->onEvent = [log, finish] (const String& ev)
                            {
                                *log << ev << "\n";
                                if (ev == "stress result") Timer::callAfterDelay (500, finish);
                            };
                            safe->link->sendStress (File());
                        });
                    });
                });
            });
        });
    });
}

// --editor-frames <folder> <name1> <name2>: the main window recorded (the app's own window, as the compositor shows it)
// ~60 times a second while plugin 1 opens and closes, then plugin 2: each frame that differs from the one before is
// written with its time, to see what flashes
void MainComponent::recordEditorFrames (const File& folder, const String& first, const String& second)
{
   #if JUCE_WINDOWS
    folder.createDirectory();
    skipAutosave = true;
    struct Rec : Timer
    {
        MainComponent& mc;
        File folder;
        String a, b;
        double t0 = Time::getMillisecondCounterHiRes();
        std::vector<uint32_t> px, last;
        int step = 0, n = 0;
        String log;
        Rec (MainComponent& m, File f, String x, String y) : mc (m), folder (std::move (f)), a (std::move (x)), b (std::move (y)) { startTimer (15); }
        void timerCallback() override
        {
            const double t = Time::getMillisecondCounterHiRes() - t0;
            if (step == 0 && t > 300)  { ++step; log << String (t, 0) << " ms: open " << a << "\n"; mc.openStartupPlugin (a); }
            if (step == 1 && t > 2300) { ++step; log << String (t, 0) << " ms: close\n"; mc.rack.closeAllEditors(); }
            if (step == 2 && t > 3000) { ++step; log << String (t, 0) << " ms: open " << b << "\n"; mc.openStartupPlugin (b); }
            if (step == 3 && t > 5000) { ++step; log << String (t, 0) << " ms: close\n"; mc.rack.closeAllEditors(); }
            if (step == 4 && t > 5800)
            {
                stopTimer();
                folder.getChildFile ("log.txt").replaceWithText (log);
                JUCEApplication::getInstance()->systemRequestedQuit();
                return;
            }
            int w = 0, h = 0;
            if (! wingui::capture (mc.getTopLevelComponent()->getWindowHandle(), w, h, px)) return;
            if (px == last) return;
            last = px;
            Image img (Image::RGB, w / 2, h / 2, false);
            {
                Image::BitmapData bd (img, Image::BitmapData::writeOnly);
                for (int y = 0; y < h / 2; ++y)
                    for (int x = 0; x < w / 2; ++x)
                    {
                        const uint32 c = px[(size_t) (y * 2) * (size_t) w + (size_t) (x * 2)];
                        bd.setPixelColour (x, y, Colour ((uint8) (c >> 16), (uint8) (c >> 8), (uint8) c));
                    }
            }
            const auto f = folder.getChildFile (String (++n).paddedLeft ('0', 3) + "_" + String (roundToInt (t)).paddedLeft ('0', 5) + "ms.png");
            if (auto out = f.createOutputStream()) PNGImageFormat().writeImageToStream (img, *out);
        }
    };
    static std::unique_ptr<Rec> rec;
    rec = std::make_unique<Rec> (*this, folder, first, second);
   #else
    ignoreUnused (folder, first, second);
   #endif
}

// --remote-shots <folder>: the remote dialog in its states, as the app draws it (idle, choosing, allowed)
void MainComponent::remoteShots (const File& folder)
{
    folder.createDirectory();
    skipAutosave = true;
    if (link == nullptr) link = std::make_unique<RemoteLink> (*this);
    SafePointer<MainComponent> safe (this);
    auto shot = [safe, folder] (const String& name)
    {
        if (safe == nullptr) return;
        if (auto out = folder.getChildFile (name + ".png").createOutputStream())
        {
            out->setPosition (0); out->truncate();
            PNGImageFormat().writeImageToStream (safe->createComponentSnapshot (safe->getLocalBounds(), true, 1.0f), *out);
        }
    };
    showRemote();
    Timer::callAfterDelay (600, [safe, shot]
    {
        shot ("remote-1-idle");
        if (safe == nullptr) return;
        RemotePanel* panel = nullptr;
        for (auto* c : safe->getChildren())
            if (auto* o = dynamic_cast<Overlay*> (c))
                for (auto* cc : o->getChildren())
                    if (auto* p = dynamic_cast<RemotePanel*> (cc)) panel = p;
        if (panel == nullptr) return;
        panel->testChoose();
        Timer::callAfterDelay (2200, [safe, shot, panel = SafePointer<RemotePanel> (panel)]
        {
            shot ("remote-2-choose");
            if (panel != nullptr) panel->testError ("A conexão foi encerrada."_t);
            shot ("remote-2b-error");
            if (safe == nullptr) return;
            for (auto* c : safe->getChildren()) if (auto* o = dynamic_cast<Overlay*> (c)) o->close();
            safe->link->startHosting ("127.0.0.1", RemoteLink::testPort);
            Timer::callAfterDelay (300, [safe, shot]
            {
                if (safe == nullptr) return;
                safe->showRemote();
                Timer::callAfterDelay (600, [safe, shot]
                {
                    shot ("remote-3-allowed");
                    if (safe != nullptr) safe->link->stopHosting();
                    JUCEApplication::getInstance()->systemRequestedQuit();
                });
            });
        });
    });
}
