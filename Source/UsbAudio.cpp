#include "UsbAudio.h"
#include "UsbDescriptors.h"
#include "Palette.h"

using namespace juce;

#if JUCE_ANDROID
 #include <jni.h>
 #include <sys/ioctl.h>
 #include <linux/usbdevice_fs.h>
 #include <linux/usb/ch9.h>
 #include <errno.h>
 #include <deque>

namespace juce { JNIEnv* getEnv() noexcept; }

namespace
{
//==============================================================================
// the consoles this was written for (IDs from their Windows drivers); any other USB Audio 2.0 device works the same way
struct KnownMixer { int vid, pid; const char* name; };
constexpr KnownMixer knownMixers[] = {
    { 0x05FC, 0x000A, "Soundcraft Ui24R" },
    { 0x05FC, 0x0010, "Soundcraft MADI-USB Combo" },
    { 0x1397, 0x00D3, "Behringer X-USB" },
    { 0x1397, 0x0006, "Behringer X-UF" },
    { 0x1397, 0x050B, "Behringer WING" },
    { 0x26A0, 0x0500, "Klark Teknik DN32-LIVE" },
    { 0x22F0, 0x0019, "Allen & Heath SQ" },
    // PreSonus and Fender (Fender owns PreSonus; newer units carry its vendor ID): every audio device in their
    // Windows drivers (Universal Control 5.1): StudioLive III / SE / AR / 16.0.2, Quantum, Studio, AudioBox, Revelator
    { 0x194F, 0x0100, "PreSonus AudioBox 22VSL" },
    { 0x194F, 0x0101, "PreSonus AudioBox 22VSL" },
    { 0x194F, 0x0102, "PreSonus AudioBox 44VSL" },
    { 0x194F, 0x0103, "PreSonus AudioBox 1818VSL" },
    { 0x194F, 0x0104, "PreSonus Studio 26" },
    { 0x194F, 0x0105, "PreSonus Studio 68" },
    { 0x194F, 0x0106, "PreSonus Studio 1810" },
    { 0x194F, 0x0107, "PreSonus Studio 1824" },
    { 0x194F, 0x0108, "PreSonus Studio 24" },
    { 0x194F, 0x0109, "PreSonus Studio 24c" },
    { 0x194F, 0x010A, "PreSonus Studio 26c" },
    { 0x194F, 0x010B, "PreSonus Studio 68c" },
    { 0x194F, 0x010C, "PreSonus Studio 1810c" },
    { 0x194F, 0x010D, "PreSonus Studio 1824c" },
    { 0x194F, 0x0208, "PreSonus ioStation 24c" },
    { 0x194F, 0x0301, "PreSonus AudioBox USB" },
    { 0x194F, 0x0302, "PreSonus AudioBox USB" },
    { 0x194F, 0x0303, "PreSonus AudioBox USB 96" },
    { 0x194F, 0x0401, "PreSonus AudioBox USB iOne" },
    { 0x194F, 0x0403, "PreSonus AudioBox USB iTwo" },
    { 0x194F, 0x040B, "PreSonus AudioBox Go" },
    { 0x194F, 0x0407, "PreSonus Revelator IO 24" },
    { 0x194F, 0x0422, "PreSonus Revelator IO 24" },
    { 0x194F, 0x041A, "PreSonus Revelator IO 44" },
    { 0x194F, 0x0424, "PreSonus Revelator IO 44" },
    { 0x194F, 0x0D01, "PreSonus Revelator" },
    { 0x194F, 0x0D08, "PreSonus Revelator" },
    { 0x194F, 0x0D04, "PreSonus Revelator Dynamic" },
    { 0x194F, 0x0D0A, "PreSonus Revelator Dynamic" },
    { 0x194F, 0x0601, "PreSonus Studio 192" },
    { 0x194F, 0x0603, "PreSonus Studio 192 Mobile" },
    { 0x194F, 0x0609, "PreSonus Quantum ES 2" },
    { 0x194F, 0x060B, "PreSonus Quantum ES 4" },
    { 0x194F, 0x060D, "PreSonus Quantum HD 2" },
    { 0x194F, 0x0619, "PreSonus Quantum HD 2" },
    { 0x194F, 0x061B, "PreSonus Quantum HD 2" },
    { 0x194F, 0x060F, "PreSonus Quantum HD 8" },
    { 0x194F, 0x061A, "PreSonus Quantum HD 8" },
    { 0x194F, 0x061C, "PreSonus Quantum HD 8" },
    { 0x1ED8, 0x020C, "Fender Quantum HD 2" },
    { 0x1ED8, 0x020E, "Fender Quantum HD 2" },
    { 0x1ED8, 0x020F, "Fender Quantum HD 2" },
    { 0x1ED8, 0x0210, "Fender Quantum HD 8" },
    { 0x1ED8, 0x0212, "Fender Quantum HD 8" },
    { 0x1ED8, 0x0213, "Fender Quantum HD 8" },
    { 0x1ED8, 0x0214, "Fender AudioBox Go" },
    { 0x194F, 0x0701, "PreSonus StudioLive AR16" },
    { 0x194F, 0x0702, "PreSonus StudioLive AR12" },
    { 0x194F, 0x0703, "PreSonus StudioLive AR8" },
    { 0x194F, 0x0704, "PreSonus StudioLive AR22" },
    { 0x194F, 0x0705, "PreSonus StudioLive AR8c" },
    { 0x194F, 0x0706, "PreSonus StudioLive AR12c" },
    { 0x194F, 0x0707, "PreSonus StudioLive AR16c" },
    { 0x194F, 0x0801, "PreSonus StudioLive 32" },
    { 0x194F, 0x080B, "PreSonus StudioLive 32" },
    { 0x194F, 0x0802, "PreSonus StudioLive 16" },
    { 0x194F, 0x080C, "PreSonus StudioLive 16" },
    { 0x194F, 0x0803, "PreSonus StudioLive 24" },
    { 0x194F, 0x080D, "PreSonus StudioLive 24" },
    { 0x194F, 0x0804, "PreSonus StudioLive 24R" },
    { 0x194F, 0x080E, "PreSonus StudioLive 24R" },
    { 0x194F, 0x0805, "PreSonus StudioLive 16R" },
    { 0x194F, 0x080F, "PreSonus StudioLive 16R" },
    { 0x194F, 0x0806, "PreSonus StudioLive 32R" },
    { 0x194F, 0x0810, "PreSonus StudioLive 32R" },
    { 0x194F, 0x0807, "PreSonus StudioLive 64S" },
    { 0x194F, 0x0811, "PreSonus StudioLive 64S" },
    { 0x194F, 0x0808, "PreSonus StudioLive 32S" },
    { 0x194F, 0x0812, "PreSonus StudioLive 32S" },
    { 0x194F, 0x0809, "PreSonus StudioLive 32SX" },
    { 0x194F, 0x0813, "PreSonus StudioLive 32SX" },
    { 0x194F, 0x080A, "PreSonus StudioLive 32SC" },
    { 0x194F, 0x0814, "PreSonus StudioLive 32SC" },
    { 0x194F, 0x0815, "PreSonus StudioLive SE32" },
    { 0x194F, 0x0818, "PreSonus StudioLive SE32" },
    { 0x194F, 0x0816, "PreSonus StudioLive SE24" },
    { 0x194F, 0x0819, "PreSonus StudioLive SE24" },
    { 0x194F, 0x0817, "PreSonus StudioLive SE16" },
    { 0x194F, 0x081A, "PreSonus StudioLive SE16" },
    { 0x194F, 0x0901, "PreSonus StudioLive 16.0.2 USB" },
};
String knownName (int vid, int pid)
{
    for (auto& k : knownMixers) if (k.vid == vid && k.pid == pid) return k.name;
    return {};
}
// Music Tribe (Behringer, Midas, Klark Teknik): the streaming setting goes in before the sample rate, as Linux does for them
bool musicTribe (int vid) { return vid == 0x1397 || vid == 0x26A0; }
// console makers whose devices are listed even when their interfaces are vendor-specific (the X-UF), to say why
bool mixerVendor (int vid) { return musicTribe (vid) || vid == 0x05FC || vid == 0x22F0 || vid == 0x194F || vid == 0x1ED8; }

String describe (uac::Error e)
{
    switch (e)
    {
        case uac::Error::notAudio:       return "Não é uma interface de áudio USB."_t;
        case uac::Error::uac1:           return "Este aparelho usa USB Audio 1.0; o modo direto suporta USB Audio 2.0 (use o tipo de áudio normal do Android)."_t;
        case uac::Error::noStreams:      return "Não foi encontrado nenhum fluxo de áudio no aparelho."_t;
        case uac::Error::vendorProtocol: return "Este aparelho usa um protocolo USB próprio do fabricante, não o USB Audio padrão; o modo direto não consegue usá-lo."_t;
        case uac::Error::none:           break;
    }
    return {};
}

//==============================================================================
// Java side: UsbManager, permission, opening the device, claiming interfaces (which detaches the kernel's driver)
struct Jni
{
    static JNIEnv* env() { return juce::getEnv(); }

    static jobject context()
    {
        auto* e = env();
        jclass at = e->FindClass ("android/app/ActivityThread");
        jmethodID cur = e->GetStaticMethodID (at, "currentApplication", "()Landroid/app/Application;");
        jobject app = e->CallStaticObjectMethod (at, cur);
        e->DeleteLocalRef (at);
        return app;
    }

    static jobject manager()
    {
        auto* e = env();
        jobject ctx = context();
        if (ctx == nullptr) return nullptr;
        jclass c = e->GetObjectClass (ctx);
        jmethodID gs = e->GetMethodID (c, "getSystemService", "(Ljava/lang/String;)Ljava/lang/Object;");
        jstring usb = e->NewStringUTF ("usb");
        jobject m = e->CallObjectMethod (ctx, gs, usb);
        e->DeleteLocalRef (usb);
        e->DeleteLocalRef (c);
        e->DeleteLocalRef (ctx);
        return m;
    }

    static String str (jstring s)
    {
        if (s == nullptr) return {};
        const char* utf = env()->GetStringUTFChars (s, nullptr);
        String r = String::fromUTF8 (utf);
        env()->ReleaseStringUTFChars (s, utf);
        return r;
    }

    static int callInt (jobject o, const char* name)
    {
        auto* e = env();
        jclass c = e->GetObjectClass (o);
        const int v = e->CallIntMethod (o, e->GetMethodID (c, name, "()I"));
        e->DeleteLocalRef (c);
        return v;
    }

    static String callString (jobject o, const char* name)
    {
        auto* e = env();
        jclass c = e->GetObjectClass (o);
        jmethodID m = e->GetMethodID (c, name, "()Ljava/lang/String;");
        if (e->ExceptionCheck() || m == nullptr) { e->ExceptionClear(); e->DeleteLocalRef (c); return {}; }
        auto s = (jstring) e->CallObjectMethod (o, m);
        e->DeleteLocalRef (c);
        String r = str (s);
        if (s != nullptr) e->DeleteLocalRef (s);
        return r;
    }

    struct Device { String path, product; int vid = 0, pid = 0; jobject obj = nullptr; };   // obj: a global ref

    // every USB device with an audio interface
    static std::vector<Device> list()
    {
        std::vector<Device> out;
        auto* e = env();
        jobject m = manager();
        if (m == nullptr) return out;
        jclass mc = e->GetObjectClass (m);
        jobject map = e->CallObjectMethod (m, e->GetMethodID (mc, "getDeviceList", "()Ljava/util/HashMap;"));
        jclass hm = e->GetObjectClass (map);
        jobject values = e->CallObjectMethod (map, e->GetMethodID (hm, "values", "()Ljava/util/Collection;"));
        jclass coll = e->GetObjectClass (values);
        auto arr = (jobjectArray) e->CallObjectMethod (values, e->GetMethodID (coll, "toArray", "()[Ljava/lang/Object;"));
        const int n = e->GetArrayLength (arr);
        for (int i = 0; i < n; ++i)
        {
            jobject dev = e->GetObjectArrayElement (arr, i);
            jclass dc = e->GetObjectClass (dev);
            const int count = e->CallIntMethod (dev, e->GetMethodID (dc, "getInterfaceCount", "()I"));
            jmethodID getIf = e->GetMethodID (dc, "getInterface", "(I)Landroid/hardware/usb/UsbInterface;");
            const int vid = callInt (dev, "getVendorId");
            bool audio = false;
            for (int k = 0; k < count && ! audio; ++k)
            {
                jobject intf = e->CallObjectMethod (dev, getIf, k);
                const int cls = callInt (intf, "getInterfaceClass");
                audio = cls == 1 || (cls == 0xFF && mixerVendor (vid));
                e->DeleteLocalRef (intf);
            }
            if (audio)
            {
                Device d;
                d.path = callString (dev, "getDeviceName");
                d.product = callString (dev, "getProductName");
                d.vid = callInt (dev, "getVendorId");
                d.pid = callInt (dev, "getProductId");
                if (d.product.isEmpty()) d.product = knownName (d.vid, d.pid);
                if (d.product.isEmpty()) d.product = "USB " + String::toHexString (d.vid) + ":" + String::toHexString (d.pid);
                d.obj = e->NewGlobalRef (dev);
                out.push_back (d);
            }
            e->DeleteLocalRef (dc);
            e->DeleteLocalRef (dev);
        }
        e->DeleteLocalRef (arr);
        e->DeleteLocalRef (coll);
        e->DeleteLocalRef (values);
        e->DeleteLocalRef (hm);
        e->DeleteLocalRef (map);
        e->DeleteLocalRef (mc);
        e->DeleteLocalRef (m);
        return out;
    }

    static void release (std::vector<Device>& devices)
    {
        for (auto& d : devices)
            if (d.obj != nullptr) { env()->DeleteGlobalRef (d.obj); d.obj = nullptr; }
    }

    static bool hasPermission (jobject dev)
    {
        auto* e = env();
        jobject m = manager();
        jclass mc = e->GetObjectClass (m);
        const bool ok = e->CallBooleanMethod (m, e->GetMethodID (mc, "hasPermission", "(Landroid/hardware/usb/UsbDevice;)Z"), dev);
        e->DeleteLocalRef (mc);
        e->DeleteLocalRef (m);
        return ok;
    }

    // Android shows "Allow LiveRig to access <device>?"; the answer is read back with hasPermission
    static void requestPermission (jobject dev)
    {
        auto* e = env();
        jobject ctx = context();
        jclass ctxc = e->GetObjectClass (ctx);
        auto pkg = (jstring) e->CallObjectMethod (ctx, e->GetMethodID (ctxc, "getPackageName", "()Ljava/lang/String;"));
        jclass ic = e->FindClass ("android/content/Intent");
        jstring action = e->NewStringUTF ("online.lucasaudio.liverig.USB_PERMISSION");
        jobject intent = e->NewObject (ic, e->GetMethodID (ic, "<init>", "(Ljava/lang/String;)V"), action);
        jobject same = e->CallObjectMethod (intent, e->GetMethodID (ic, "setPackage", "(Ljava/lang/String;)Landroid/content/Intent;"), pkg);
        if (same != nullptr) e->DeleteLocalRef (same);
        jclass pic = e->FindClass ("android/app/PendingIntent");
        constexpr jint flagMutable = 0x02000000;   // the system adds its extras to the intent
        jobject pi = e->CallStaticObjectMethod (pic, e->GetStaticMethodID (pic, "getBroadcast", "(Landroid/content/Context;ILandroid/content/Intent;I)Landroid/app/PendingIntent;"),
                                                ctx, 0, intent, flagMutable);
        if (e->ExceptionCheck()) e->ExceptionClear();
        jobject m = manager();
        jclass mc = e->GetObjectClass (m);
        if (pi != nullptr)
            e->CallVoidMethod (m, e->GetMethodID (mc, "requestPermission", "(Landroid/hardware/usb/UsbDevice;Landroid/app/PendingIntent;)V"), dev, pi);
        if (e->ExceptionCheck()) e->ExceptionClear();
        for (jobject o : { (jobject) mc, m, pi, (jobject) pic, intent, (jobject) action, (jobject) ic, (jobject) pkg, (jobject) ctxc, ctx })
            if (o != nullptr) e->DeleteLocalRef (o);
    }

    // returns a global ref to the UsbDeviceConnection
    static jobject open (jobject dev)
    {
        auto* e = env();
        jobject m = manager();
        jclass mc = e->GetObjectClass (m);
        jobject conn = e->CallObjectMethod (m, e->GetMethodID (mc, "openDevice", "(Landroid/hardware/usb/UsbDevice;)Landroid/hardware/usb/UsbDeviceConnection;"), dev);
        if (e->ExceptionCheck()) { e->ExceptionClear(); conn = nullptr; }
        jobject global = conn != nullptr ? e->NewGlobalRef (conn) : nullptr;
        if (conn != nullptr) e->DeleteLocalRef (conn);
        e->DeleteLocalRef (mc);
        e->DeleteLocalRef (m);
        return global;
    }

    static int fd (jobject conn) { return callInt (conn, "getFileDescriptor"); }

    static std::vector<uint8_t> rawDescriptors (jobject conn)
    {
        auto* e = env();
        jclass c = e->GetObjectClass (conn);
        auto arr = (jbyteArray) e->CallObjectMethod (conn, e->GetMethodID (c, "getRawDescriptors", "()[B"));
        std::vector<uint8_t> out;
        if (arr != nullptr)
        {
            out.resize ((size_t) e->GetArrayLength (arr));
            e->GetByteArrayRegion (arr, 0, (jsize) out.size(), (jbyte*) out.data());
            e->DeleteLocalRef (arr);
        }
        e->DeleteLocalRef (c);
        return out;
    }

    // claim (force = detach the kernel driver) or release interface number `number`
    static bool claim (jobject conn, jobject dev, int number, bool doClaim)
    {
        auto* e = env();
        jclass dc = e->GetObjectClass (dev);
        const int count = e->CallIntMethod (dev, e->GetMethodID (dc, "getInterfaceCount", "()I"));
        jmethodID getIf = e->GetMethodID (dc, "getInterface", "(I)Landroid/hardware/usb/UsbInterface;");
        jclass cc = e->GetObjectClass (conn);
        bool ok = false;
        for (int k = 0; k < count; ++k)
        {
            jobject intf = e->CallObjectMethod (dev, getIf, k);
            if (callInt (intf, "getId") == number && callInt (intf, "getAlternateSetting") == 0)
            {
                ok = doClaim ? e->CallBooleanMethod (conn, e->GetMethodID (cc, "claimInterface", "(Landroid/hardware/usb/UsbInterface;Z)Z"), intf, (jboolean) true)
                             : e->CallBooleanMethod (conn, e->GetMethodID (cc, "releaseInterface", "(Landroid/hardware/usb/UsbInterface;)Z"), intf);
                e->DeleteLocalRef (intf);
                break;
            }
            e->DeleteLocalRef (intf);
        }
        if (e->ExceptionCheck()) { e->ExceptionClear(); ok = false; }
        e->DeleteLocalRef (cc);
        e->DeleteLocalRef (dc);
        return ok;
    }

    static void close (jobject conn)
    {
        auto* e = env();
        jclass c = e->GetObjectClass (conn);
        e->CallVoidMethod (conn, e->GetMethodID (c, "close", "()V"));
        if (e->ExceptionCheck()) e->ExceptionClear();
        e->DeleteLocalRef (c);
    }
};

//==============================================================================
// the device: usbdevfs isochronous streaming, the callback on the capture stream
class UsbAudioDevice : public AudioIODevice, private Thread
{
public:
    UsbAudioDevice (const String& deviceName, const String& devPath)
        : AudioIODevice (deviceName, UsbAudioDeviceType::typeName), Thread ("LiveRig USB audio"), path (devPath)
    {
        // read the layout once, for the channel names and rates (needs the permission, which may not be there yet)
        auto devices = Jni::list();
        for (auto& d : devices)
            if (d.path == path && Jni::hasPermission (d.obj))
                if (jobject conn = Jni::open (d.obj))
                {
                    layout = uac::parse (Jni::rawDescriptors (conn));
                    probeRates (conn);
                    Jni::close (conn);
                    Jni::env()->DeleteGlobalRef (conn);
                }
        Jni::release (devices);
    }

    ~UsbAudioDevice() override { close(); }

    StringArray getOutputChannelNames() override { StringArray s; for (int i = 0; i < jmax (layout.out.channels, 2); ++i) s.add ("USB Out " + String (i + 1)); return s; }
    StringArray getInputChannelNames() override { StringArray s; for (int i = 0; i < jmax (layout.in.channels, 2); ++i) s.add ("USB In " + String (i + 1)); return s; }
    Array<double> getAvailableSampleRates() override { return rates.isEmpty() ? Array<double> { 44100.0, 48000.0, 96000.0 } : rates; }
    Array<int> getAvailableBufferSizes() override { return { 48, 64, 96, 128, 192, 256, 384, 512, 1024 }; }
    int getDefaultBufferSize() override { return 128; }

    String open (const BigInteger& inputs, const BigInteger& outputs, double sampleRate, int bufferSize) override
    {
        close();
        lastError = {};
        auto devices = Jni::list();
        for (auto& d : devices)
            if (d.path == path) { device = Jni::env()->NewGlobalRef (d.obj); vid = d.vid; break; }
        Jni::release (devices);
        if (device == nullptr) return lastError = "O aparelho USB não está mais conectado."_t;
        if (! Jni::hasPermission (device))
        {
            Jni::requestPermission (device);
            return lastError = "Permita o acesso ao aparelho USB na janela do Android e escolha o aparelho de novo."_t;
        }
        connection = Jni::open (device);
        if (connection == nullptr) return lastError = "Não foi possível abrir o aparelho USB."_t;
        fd = Jni::fd (connection);
        layout = uac::parse (Jni::rawDescriptors (connection));
        if (layout.error != uac::Error::none) { const auto e = describe (layout.error); close(); return lastError = e; }
        probeRates (connection);
       #ifdef USBDEVFS_GET_SPEED
        highSpeed = ioctl (fd, USBDEVFS_GET_SPEED) != 2;   // USB_SPEED_FULL: 1 ms frames instead of 125 us microframes
       #endif

        // take the interfaces from the kernel's driver, choose the streaming settings, set the clock
        for (int i : { layout.acIface, layout.in.iface, layout.out.iface })
            if (i >= 0) claimed.addIfNotAlreadyThere (i);
        for (int i : claimed)
            if (! Jni::claim (connection, device, i, true)) { close(); return lastError = "Não foi possível tomar o controle da interface USB "_t + String (i) + "."; }

        // a console that runs at its own rate (SQ at 96 kHz, an X32 at 44.1 or 48) offers only that one
        rate = sampleRate > 0 ? sampleRate : 48000.0;
        if (! rates.isEmpty() && ! rates.contains (rate)) rate = rates.contains (48000.0) ? 48000.0 : rates[0];
        auto streamsOn = [this]
        {
            if (layout.in.iface >= 0 && ! setAlt (layout.in.iface, layout.in.alt)) return "Falha ao ativar as entradas USB."_t;
            if (layout.out.iface >= 0 && ! setAlt (layout.out.iface, layout.out.alt)) return "Falha ao ativar as saídas USB."_t;
            Thread::sleep (20);   // some take a moment before the first transfer
            return String();
        };
        const bool streamsFirst = musicTribe (vid);
        if (streamsFirst) if (auto e = streamsOn(); e.isNotEmpty()) { close(); return lastError = e; }
        if (! setClocks())
        {
            close();
            return lastError = "O aparelho não aceitou a taxa de "_t + String ((int) rate) + " Hz.";
        }
        if (! streamsFirst) if (auto e = streamsOn(); e.isNotEmpty()) { close(); return lastError = e; }

        block = jlimit (16, 2048, bufferSize > 0 ? bufferSize : 128);
        activeIn = inputs;
        activeIn.setRange (layout.in.channels, 512, false);
        activeOut = outputs;
        activeOut.setRange (layout.out.channels, 512, false);
        // packets per second: bInterval in 125 us microframes (high speed) or 1 ms frames (full speed), 2^(n-1) of them
        packetsPerSecond = (highSpeed ? 8000.0 : 1000.0) / (double) (1 << jlimit (0, 4, layout.in.iface >= 0 ? layout.in.interval - 1 : layout.out.interval - 1));
        nominalFrames = rate / packetsPerSecond;
        inFifo.assign ((size_t) (layout.in.channels * (int) rate), 0.0f);
        outFifo.assign ((size_t) (layout.out.channels * (int) rate), 0.0f);
        inW = inR = outW = outR = 0;
        // a little silence queued for playback, so the first blocks have room
        outW = (size_t) (block * 2) * (size_t) layout.out.channels;
        framesSeq.clear();
        feedback = 0.0;
        opened = true;
        startThread (Thread::Priority::highest);
        return {};
    }

    void close() override
    {
        stop();
        if (isThreadRunning())
        {
            signalThreadShouldExit();
            stopThread (2000);
        }
        if (connection != nullptr)
        {
            if (fd >= 0)
            {
                if (layout.in.iface >= 0) setAlt (layout.in.iface, 0);
                if (layout.out.iface >= 0) setAlt (layout.out.iface, 0);
            }
            for (int i : claimed) Jni::claim (connection, device, i, false);
            Jni::close (connection);
            Jni::env()->DeleteGlobalRef (connection);
            connection = nullptr;
        }
        claimed.clear();
        if (device != nullptr) { Jni::env()->DeleteGlobalRef (device); device = nullptr; }
        fd = -1;
        opened = false;
    }

    bool isOpen() override { return opened; }

    void start (AudioIODeviceCallback* cb) override
    {
        if (cb == nullptr || ! opened) return;
        cb->audioDeviceAboutToStart (this);
        const ScopedLock sl (callbackLock);
        callback = cb;
    }
    void stop() override
    {
        AudioIODeviceCallback* old = nullptr;
        {
            const ScopedLock sl (callbackLock);
            old = callback;
            callback = nullptr;
        }
        if (old != nullptr) old->audioDeviceStopped();
    }
    bool isPlaying() override { return callback != nullptr; }
    String getLastError() override { return lastError; }
    int getCurrentBufferSizeSamples() override { return block; }
    double getCurrentSampleRate() override { return rate; }
    int getCurrentBitDepth() override { return jmax (layout.in.bits, layout.out.bits, 16); }
    BigInteger getActiveOutputChannels() const override { return activeOut; }
    BigInteger getActiveInputChannels() const override { return activeIn; }
    int getOutputLatencyInSamples() override { return block * 2 + (int) (nominalFrames * urbPackets * 2); }
    int getInputLatencyInSamples() override { return (int) (nominalFrames * urbPackets); }

private:
    //==========================================================================
    bool control (int requestType, int request, int value, int index, void* data, int length)
    {
        usbdevfs_ctrltransfer c {};
        c.bRequestType = (uint8_t) requestType;
        c.bRequest = (uint8_t) request;
        c.wValue = (uint16_t) value;
        c.wIndex = (uint16_t) index;
        c.wLength = (uint16_t) length;
        c.timeout = 1000;
        c.data = data;
        return ioctl (fd, USBDEVFS_CONTROL, &c) >= 0;
    }

    int clockRequest (int id) const { const auto& c = layout.clocks.at (id); return (id << 8) | (c.ac >= 0 ? c.ac : layout.acIface); }
    static uint32_t u32 (const uint8_t* b) { return (uint32_t) b[0] | ((uint32_t) b[1] << 8) | ((uint32_t) b[2] << 16) | ((uint32_t) b[3] << 24); }

    // from a stream's clock entity to the clock source it really runs on: a selector's current pin, a multiplier's input
    int clockSource (int id)
    {
        for (int hops = 0; hops < 8 && layout.clocks.count (id); ++hops)
        {
            const auto& c = layout.clocks.at (id);
            if (c.kind == uac::Clock::source) return id;
            if (c.inputs.empty()) break;
            int pin = 1;
            uint8_t v = 0;
            if (c.kind == uac::Clock::selector && control (0xA1, 0x01, 0x0100, clockRequest (id), &v, 1) && v >= 1) pin = v;
            id = c.inputs[(size_t) jlimit (0, (int) c.inputs.size() - 1, pin - 1)];
        }
        return layout.clocks.count (id) && layout.clocks.at (id).kind == uac::Clock::source ? id : -1;
    }

    // the clock sources the streams run on (usually one)
    Array<int> streamClocks()
    {
        Array<int> ids;
        for (auto* s : { &layout.in, &layout.out })
            if (s->iface >= 0)
                if (const int id = clockSource (layout.clockFor (*s)); id >= 0) ids.addIfNotAlreadyThere (id);
        return ids;
    }

    // SET CUR the sampling frequency on each clock, then read back what it runs at. A console's clock is often
    // read-only (it follows the console, or its word clock): then its rate is taken, whatever was asked
    bool setClocks()
    {
        const auto ids = streamClocks();
        if (ids.isEmpty()) return true;   // no clock entity: the rate is fixed
        bool ok = false;
        for (int id : ids)
        {
            const auto v = (uint32_t) rate;
            uint8_t data[4] = { (uint8_t) v, (uint8_t) (v >> 8), (uint8_t) (v >> 16), (uint8_t) (v >> 24) };
            const bool set = (layout.clocks.at (id).controls & 3) != 1   // not declared read-only
                             && control (0x21, 0x01, 0x0100, clockRequest (id), data, 4);
            for (int tries = 0; tries < 20; ++tries)   // until the clock says it's valid again
            {
                uint8_t valid = 1;
                if (! control (0xA1, 0x01, 0x0200, clockRequest (id), &valid, 1) || valid != 0) break;
                Thread::sleep (10);
            }
            uint8_t back[4] {};
            const uint32_t got = control (0xA1, 0x01, 0x0100, clockRequest (id), back, 4) ? u32 (back) : 0;
            if (got >= 8000 && got <= 768000) { rate = (double) got; ok = true; }
            else ok = ok || set;
        }
        return ok;
    }

    // the sample rates the clock offers (GET RANGE)
    void probeRates (jobject conn)
    {
        const int saved = fd;
        fd = Jni::fd (conn);
        rates.clear();
        const auto ids = streamClocks();
        if (! ids.isEmpty())
        {
            const int req = clockRequest (ids[0]);
            uint8_t head[2] {};
            if (control (0xA1, 0x02, 0x0100, req, head, 2))
            {
                const int n = head[0] | (head[1] << 8);
                std::vector<uint8_t> buf ((size_t) (2 + 12 * jlimit (1, 32, n)));
                if (control (0xA1, 0x02, 0x0100, req, buf.data(), (int) buf.size()))
                    for (int k = 0; k < jmin (n, 32); ++k)
                    {
                        const size_t o = 2 + (size_t) k * 12;
                        const double lo = u32 (&buf[o]), hi = u32 (&buf[o + 4]);
                        bool any = false;
                        for (double r : { 44100.0, 48000.0, 88200.0, 96000.0, 176400.0, 192000.0 })
                            if (r >= lo && r <= hi) { rates.addIfNotAlreadyThere (r); any = true; }
                        if (! any && lo >= 8000.0 && lo <= 768000.0) rates.addIfNotAlreadyThere (lo);
                    }
            }
        }
        fd = saved;
    }

    bool setAlt (int iface, int alt)
    {
        usbdevfs_setinterface s {};
        s.interface = (unsigned int) iface;
        s.altsetting = (unsigned int) alt;
        return ioctl (fd, USBDEVFS_SETINTERFACE, &s) >= 0;
    }

    //==========================================================================
    // URBs: a few in flight each way, each carrying 1 ms of packets
    static constexpr int urbPackets = 8, urbsPerStream = 6;
    enum Kind { capture, playback, fb };
    struct Urb
    {
        usbdevfs_urb* urb = nullptr;
        std::vector<uint8_t> data;
        Kind kind = capture;
    };
    std::vector<Urb> urbs;

    usbdevfs_urb* makeUrb (Urb& u, Kind kind, int ep, int packetSize)
    {
        const size_t sz = sizeof (usbdevfs_urb) + (size_t) urbPackets * sizeof (usbdevfs_iso_packet_desc);
        u.urb = (usbdevfs_urb*) calloc (1, sz);
        u.data.assign ((size_t) (packetSize * urbPackets), 0);
        u.kind = kind;
        u.urb->type = USBDEVFS_URB_TYPE_ISO;
        u.urb->endpoint = (unsigned char) ep;
        u.urb->flags = USBDEVFS_URB_ISO_ASAP;
        u.urb->buffer = u.data.data();
        u.urb->buffer_length = (int) u.data.size();
        u.urb->number_of_packets = urbPackets;
        u.urb->usercontext = &u;
        for (int i = 0; i < urbPackets; ++i) u.urb->iso_frame_desc[i].length = (unsigned int) packetSize;
        return u.urb;
    }

    bool submit (Urb& u)
    {
        if (u.kind == playback) fillPlayback (u);
        else for (int i = 0; i < urbPackets; ++i) u.urb->iso_frame_desc[i].length = (unsigned int) (u.data.size() / urbPackets);
        u.urb->buffer_length = 0;
        for (int i = 0; i < urbPackets; ++i) u.urb->buffer_length += (int) u.urb->iso_frame_desc[i].length;
        if (u.kind != playback) u.urb->buffer_length = (int) u.data.size();
        return ioctl (fd, USBDEVFS_SUBMITURB, u.urb) >= 0;
    }

    void run() override
    {
        const int inFrame = layout.in.channels * layout.in.subslot;
        urbs.resize ((size_t) (urbsPerStream * 2 + 2));
        size_t k = 0;
        if (layout.in.iface >= 0)
            for (int i = 0; i < urbsPerStream; ++i) makeUrb (urbs[k++], capture, layout.in.ep, layout.in.maxPacket);
        if (layout.out.iface >= 0)
        {
            for (int i = 0; i < urbsPerStream; ++i) makeUrb (urbs[k++], playback, layout.out.ep, layout.out.maxPacket);   // never past the endpoint's size
            if (layout.out.fbEp >= 0)
                for (int i = 0; i < 2; ++i) makeUrb (urbs[k++], fb, layout.out.fbEp, jmax (4, layout.out.fbMaxPacket));
        }
        urbs.resize (k);
        for (auto& u : urbs)
            if (! submit (u)) { lastError = "Falha ao iniciar o fluxo USB (erro "_t + String (errno) + ")."; break; }

        std::vector<float> inBlock, outBlock;
        while (! threadShouldExit())
        {
            usbdevfs_urb* done = nullptr;
            if (ioctl (fd, USBDEVFS_REAPURB, &done) < 0 || done == nullptr)
            {
                if (errno == ENODEV || errno == ESHUTDOWN) break;   // unplugged
                Thread::sleep (1);
                continue;
            }
            auto& u = *static_cast<Urb*> (done->usercontext);
            if (u.kind == capture && inFrame > 0)
            {
                size_t offset = 0;
                for (int i = 0; i < urbPackets; ++i)
                {
                    const auto& pk = done->iso_frame_desc[i];
                    const int frames = (int) pk.actual_length / inFrame;
                    pushCapture (u.data.data() + offset, frames);
                    framesSeq.push_back (frames);
                    offset += pk.length;
                }
                while (framesSeq.size() > 256) framesSeq.pop_front();   // no playback stream reading them
                runCallbacks();
            }
            else if (u.kind == fb && done->iso_frame_desc[0].actual_length >= 3)
            {
                const uint8_t* b = u.data.data();
                const uint32_t v = (uint32_t) b[0] | ((uint32_t) b[1] << 8) | ((uint32_t) b[2] << 16) | (done->iso_frame_desc[0].actual_length >= 4 ? (uint32_t) b[3] << 24 : 0u);
                double f = done->iso_frame_desc[0].actual_length >= 4 ? v / 65536.0 : v / 16384.0;   // 16.16 (high speed) or 10.14
                if (f > nominalFrames * 3.0) f /= 8.0;   // some devices report per 1 ms frame instead of per microframe
                if (f > nominalFrames * 0.5 && f < nominalFrames * 1.5) feedback = f;   // ignore nonsense
            }
            if (inFrame == 0 && u.kind == playback) runCallbacks();   // output only: the playback stream paces the callback
            if (! threadShouldExit()) submit (u);
        }
        // cancel what's in flight, collect it, free it
        for (auto& u : urbs) ioctl (fd, USBDEVFS_DISCARDURB, u.urb);
        for (int tries = 0; tries < 200; ++tries)
        {
            usbdevfs_urb* done = nullptr;
            if (ioctl (fd, USBDEVFS_REAPURBNDELAY, &done) < 0) { if (errno == EAGAIN) Thread::sleep (2); else break; }
        }
        for (auto& u : urbs) free (u.urb);
        urbs.clear();
    }

    // device samples (little-endian, MSB-aligned in their subslot, or 32-bit float) to float
    static float sampleIn (const uint8_t* p, int subslot, bool isFloat)
    {
        if (isFloat && subslot == 4) { const uint32_t v = u32 (p); float f; memcpy (&f, &v, 4); return f; }
        switch (subslot)
        {
            case 4: return (float) (int32_t) ((uint32_t) p[0] | ((uint32_t) p[1] << 8) | ((uint32_t) p[2] << 16) | ((uint32_t) p[3] << 24)) / 2147483648.0f;
            case 3: return (float) ((int32_t) (((uint32_t) p[0] << 8) | ((uint32_t) p[1] << 16) | ((uint32_t) p[2] << 24)) >> 8) / 8388608.0f;
            case 2: return (float) (int16_t) (p[0] | (p[1] << 8)) / 32768.0f;
            default: return 0.0f;
        }
    }
    static void sampleOut (uint8_t* p, int subslot, bool isFloat, float f)
    {
        f = jlimit (-1.0f, 1.0f, f);
        if (isFloat && subslot == 4) { uint32_t v; memcpy (&v, &f, 4); for (int k = 0; k < 4; ++k) p[k] = (uint8_t) (v >> (8 * k)); }
        else if (subslot == 4) { const auto v = (int32_t) (f * 2147483392.0f); for (int k = 0; k < 4; ++k) p[k] = (uint8_t) (v >> (8 * k)); }
        else if (subslot == 3) { const auto v = (int32_t) (f * 8388607.0f); for (int k = 0; k < 3; ++k) p[k] = (uint8_t) (v >> (8 * k)); }
        else if (subslot == 2) { const auto v = (int16_t) (f * 32767.0f); p[0] = (uint8_t) v; p[1] = (uint8_t) (v >> 8); }
    }

    void pushCapture (const uint8_t* src, int frames)
    {
        const int ch = layout.in.channels, ss = layout.in.subslot;
        const size_t cap = inFifo.size();
        for (int f = 0; f < frames; ++f)
            for (int c = 0; c < ch; ++c)
            {
                inFifo[inW % cap] = sampleIn (src + (size_t) (f * ch + c) * (size_t) ss, ss, layout.in.isFloat);
                ++inW;
            }
        if (inW - inR > cap) inR = inW - cap;   // overrun: drop the oldest
    }

    // as many audio blocks as the captured audio allows
    void runCallbacks()
    {
        const int inCh = layout.in.channels, outCh = layout.out.channels;
        const size_t needIn = (size_t) (block * inCh);
        while (inCh == 0 || inW - inR >= needIn)
        {
            ins.setSize (jmax (1, inCh), block, false, false, true);
            outs.setSize (jmax (1, outCh), block, false, false, true);
            for (int f = 0; f < block && inCh > 0; ++f)
                for (int c = 0; c < inCh; ++c)
                    ins.setSample (c, f, inFifo[(inR++) % inFifo.size()]);
            outs.clear();
            {
                const ScopedLock sl (callbackLock);
                if (callback != nullptr)
                {
                    // only the active channels, in order
                    const float* inPtrs[512];
                    float* outPtrs[512];
                    int ni = 0, no = 0;
                    for (int c = 0; c < inCh; ++c) if (activeIn[c]) inPtrs[ni++] = ins.getReadPointer (c);
                    for (int c = 0; c < outCh; ++c) if (activeOut[c]) outPtrs[no++] = outs.getWritePointer (c);
                    callback->audioDeviceIOCallbackWithContext (inPtrs, ni, outPtrs, no, block, {});
                }
            }
            const size_t cap = outFifo.size();
            for (int f = 0; f < block && outCh > 0; ++f)
                for (int c = 0; c < outCh; ++c)
                    outFifo[(outW++) % cap] = activeOut[c] ? outs.getSample (c, f) : 0.0f;
            if (outW - outR > cap) outR = outW - cap;
            if (inCh == 0) break;
        }
    }

    // one playback URB: frames per packet follow the device (feedback, else the capture rate, else nominal)
    void fillPlayback (Urb& u)
    {
        const int ch = layout.out.channels, ss = layout.out.subslot, frameBytes = ch * ss;
        const size_t cap = outFifo.size();
        size_t offset = 0;
        for (int i = 0; i < urbPackets; ++i)
        {
            int frames;
            if (feedback > 0.5)
            {
                fbAcc += feedback;
                frames = (int) fbAcc;
                fbAcc -= frames;
            }
            else if (! framesSeq.empty())
            {
                frames = framesSeq.front();
                framesSeq.pop_front();
            }
            else
            {
                nomAcc += nominalFrames;
                frames = (int) nomAcc;
                nomAcc -= frames;
            }
            frames = jlimit (0, (int) (u.data.size() / (size_t) urbPackets) / jmax (1, frameBytes), frames);
            uint8_t* dst = u.data.data() + offset;
            for (int f = 0; f < frames; ++f)
                for (int c = 0; c < ch; ++c)
                {
                    const float v = outR < outW ? outFifo[(outR++) % cap] : 0.0f;   // underrun: silence
                    sampleOut (dst + (size_t) (f * ch + c) * (size_t) ss, ss, layout.out.isFloat, v);
                }
            u.urb->iso_frame_desc[i].length = (unsigned int) (frames * frameBytes);
            offset += (size_t) (frames * frameBytes);
        }
        while (framesSeq.size() > 64) framesSeq.pop_front();
    }

    String path, lastError;
    uac::Layout layout;
    Array<double> rates;
    jobject device = nullptr, connection = nullptr;
    int fd = -1, block = 128, vid = 0;
    bool highSpeed = true;
    Array<int> claimed;
    double rate = 48000.0, packetsPerSecond = 8000.0, nominalFrames = 6.0, feedback = 0.0, fbAcc = 0.0, nomAcc = 0.0;
    bool opened = false;
    BigInteger activeIn, activeOut;
    std::vector<float> inFifo, outFifo;
    size_t inW = 0, inR = 0, outW = 0, outR = 0;
    std::deque<int> framesSeq;
    AudioBuffer<float> ins, outs;
    CriticalSection callbackLock;
    AudioIODeviceCallback* callback = nullptr;
};
}

//==============================================================================
UsbAudioDeviceType::UsbAudioDeviceType() : AudioIODeviceType (typeName) {}
UsbAudioDeviceType::~UsbAudioDeviceType() = default;

void UsbAudioDeviceType::scanForDevices()
{
    names.clear();
    paths.clear();
    auto devices = Jni::list();
    for (auto& d : devices)
    {
        names.add (d.product + (Jni::hasPermission (d.obj) ? String() : "  (tocar para permitir)"_t));
        paths.add (d.path);
    }
    Jni::release (devices);
    names.appendNumbersToDuplicates (false, true);
}

StringArray UsbAudioDeviceType::getDeviceNames (bool) const { return names; }
int UsbAudioDeviceType::getDefaultDeviceIndex (bool) const { return names.isEmpty() ? -1 : 0; }
int UsbAudioDeviceType::getIndexOfDevice (AudioIODevice* d, bool) const { return d == nullptr ? -1 : names.indexOf (d->getName()); }

AudioIODevice* UsbAudioDeviceType::createDevice (const String& out, const String& in)
{
    const auto name = out.isNotEmpty() ? out : in;
    const int i = names.indexOf (name);
    return i < 0 ? nullptr : new UsbAudioDevice (name, paths[i]);
}

#else
// not on the desktop: the interface's own driver (ASIO, Core Audio) gives every channel there
UsbAudioDeviceType::UsbAudioDeviceType() : AudioIODeviceType (typeName) {}
UsbAudioDeviceType::~UsbAudioDeviceType() = default;
void UsbAudioDeviceType::scanForDevices() {}
StringArray UsbAudioDeviceType::getDeviceNames (bool) const { return {}; }
int UsbAudioDeviceType::getDefaultDeviceIndex (bool) const { return -1; }
int UsbAudioDeviceType::getIndexOfDevice (AudioIODevice*, bool) const { return -1; }
AudioIODevice* UsbAudioDeviceType::createDevice (const String&, const String&) { return nullptr; }
#endif
