// Multicast socket options the AES67 code needs and JUCE's DatagramSocket doesn't expose: join a
// group on a given interface, pick the interface multicast goes out of, and the TTL. Kept apart
// from the JUCE code (like ScreenGrab.cpp) so the platform socket headers stay here.
#ifdef _WIN32
 #define WIN32_LEAN_AND_MEAN
 #define NOMINMAX
 #include <winsock2.h>
 #include <ws2tcpip.h>
 using SockOpt = const char*;
#else
 #include <arpa/inet.h>
 #include <netinet/in.h>
 #include <sys/socket.h>
 using SockOpt = const void*;
#endif

bool aes67JoinGroup (int socket, const char* group, const char* localInterface)
{
    ip_mreq req {};
    if (inet_pton (AF_INET, group, &req.imr_multiaddr) != 1)
        return false;
    req.imr_interface.s_addr = htonl (INADDR_ANY);
    if (localInterface != nullptr && localInterface[0] != 0)
        inet_pton (AF_INET, localInterface, &req.imr_interface);
    return setsockopt (socket, IPPROTO_IP, IP_ADD_MEMBERSHIP, (SockOpt) &req, sizeof (req)) == 0;
}

bool aes67SendFrom (int socket, const char* localInterface, int ttl)
{
    in_addr iface {};
    iface.s_addr = htonl (INADDR_ANY);
    if (localInterface != nullptr && localInterface[0] != 0)
        inet_pton (AF_INET, localInterface, &iface);
    bool ok = setsockopt (socket, IPPROTO_IP, IP_MULTICAST_IF, (SockOpt) &iface, sizeof (iface)) == 0;
   #ifdef _WIN32
    const DWORD t = (DWORD) ttl;
   #else
    const unsigned char t = (unsigned char) ttl;
   #endif
    ok = setsockopt (socket, IPPROTO_IP, IP_MULTICAST_TTL, (SockOpt) &t, sizeof (t)) == 0 && ok;
    return ok;
}
