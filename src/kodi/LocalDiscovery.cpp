// SPDX-License-Identifier: GPL-2.0-or-later
#include "LocalDiscovery.h"

#include "core/Mdns.h"

#include <kodi/AddonBase.h>

#include <chrono>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
using coax_socket = SOCKET;
static const coax_socket kInvalidSocket = INVALID_SOCKET;
static void close_socket(coax_socket s) { closesocket(s); }
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
using coax_socket = int;
static const coax_socket kInvalidSocket = -1;
static void close_socket(coax_socket s) { close(s); }
#endif

namespace coax::kodi
{
namespace
{

void socketInitOnce()
{
#ifdef _WIN32
  static std::once_flag flag;
  std::call_once(flag, []() {
    WSADATA data;
    WSAStartup(MAKEWORD(2, 2), &data);
  });
#endif
}

std::string strip_slash(std::string url)
{
  while (!url.empty() && url.back() == '/')
    url.pop_back();
  return url;
}

} // namespace

std::string discoverCoaxUrl(int timeoutMs)
{
  coax_socket sock = kInvalidSocket;
  try
  {
    socketInitOnce();
    sock = ::socket(AF_INET, SOCK_DGRAM, 0);
    if (sock == kInvalidSocket)
      return "";

    int ttl = 1;
    ::setsockopt(sock, IPPROTO_IP, IP_MULTICAST_TTL,
                 reinterpret_cast<const char*>(&ttl), sizeof(ttl));
#ifdef _WIN32
    DWORD waitMs = timeoutMs > 0 ? static_cast<DWORD>(timeoutMs) : 1;
    ::setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO,
                 reinterpret_cast<const char*>(&waitMs), sizeof(waitMs));
#else
    struct timeval tv;
    tv.tv_sec = timeoutMs / 1000;
    tv.tv_usec = (timeoutMs % 1000) * 1000;
    ::setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
#endif

    struct sockaddr_in target;
    std::memset(&target, 0, sizeof(target));
    target.sin_family = AF_INET;
    target.sin_port = htons(5353);
    ::inet_pton(AF_INET, "224.0.0.251", &target.sin_addr);

    const std::string query = core::mdns_query("_coax._tcp.local");
    if (::sendto(sock, query.data(), static_cast<int>(query.size()), 0,
                 reinterpret_cast<const struct sockaddr*>(&target), sizeof(target)) < 0)
    {
      ::kodi::Log(ADDON_LOG_WARNING, "pvr.coax: mDNS query send failed");
      close_socket(sock);
      return "";
    }

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (std::chrono::steady_clock::now() < deadline)
    {
      std::vector<char> buffer(9000);
      struct sockaddr_in from;
      socklen_t fromLen = sizeof(from);
      const int got = ::recvfrom(sock, buffer.data(), static_cast<int>(buffer.size()), 0,
                                 reinterpret_cast<struct sockaddr*>(&from), &fromLen);
      if (got <= 0)
        continue;
      const std::vector<std::string> urls = core::mdns_urls(std::string(buffer.data(), got));
      if (!urls.empty())
      {
        ::kodi::Log(ADDON_LOG_INFO, "pvr.coax: found coax by mDNS: %s", urls.front().c_str());
        close_socket(sock);
        return strip_slash(urls.front());
      }
    }
    close_socket(sock);
    ::kodi::Log(ADDON_LOG_WARNING, "pvr.coax: no local coax answered mDNS (_coax._tcp.local)");
    return "";
  }
  catch (...)
  {
    if (sock != kInvalidSocket)
      close_socket(sock);
    return "";
  }
}

} // namespace coax::kodi
