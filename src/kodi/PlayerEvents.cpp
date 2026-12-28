// SPDX-License-Identifier: GPL-2.0-or-later
#include "PlayerEvents.h"

#include <kodi/AddonBase.h>
#include <kodi/Filesystem.h>

#include <chrono>
#include <ctime>
#include <map>
#include <sstream>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
// windows.h renames these two, and with them Kodi's kodi::vfs functions of the same names.
#undef CreateDirectory
#undef DeleteFile
using player_socket = SOCKET;
static const player_socket kNoSocket = INVALID_SOCKET;
static void close_player_socket(player_socket s) { closesocket(s); }
#else
#include <netdb.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
using player_socket = int;
static const player_socket kNoSocket = -1;
static void close_player_socket(player_socket s) { close(s); }
#endif
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

namespace coax::kodi
{
namespace
{

// A channel Kodi died on is tried again after this long: Kodi or the source may have been fixed.
constexpr std::time_t kCrashMemory = 30 * 24 * 60 * 60;

// Every instance hears the same player: a hand-over by another one ends ours.
std::atomic<std::uint64_t> g_tunes{0};

// shortcut: one pair of files for all instances; name them by instance if two lineups ever share channel numbers.
// The channel handed to Kodi and not stopped yet: still there at the next start, Kodi died playing it.
std::string pendingPath() { return ::kodi::addon::GetUserPath() + "drm_pending"; }
std::string crashedPath() { return ::kodi::addon::GetUserPath() + "drm_crashed"; }

std::string readText(const std::string& path)
{
  std::string out;
  ::kodi::vfs::CFile file;
  if (!::kodi::vfs::FileExists(path) || !file.OpenFile(path))
    return out;
  char buffer[1024];
  for (ssize_t got = 0; (got = file.Read(buffer, sizeof(buffer))) > 0 && out.size() < 65536;)
    out.append(buffer, static_cast<size_t>(got));
  return out;
}

void writeText(const std::string& path, const std::string& text)
{
  ::kodi::vfs::CreateDirectory(::kodi::addon::GetUserPath());
  ::kodi::vfs::CFile file;
  if (!file.OpenFileForWrite(path, true) || file.Write(text.data(), text.size()) != static_cast<ssize_t>(text.size()))
    ::kodi::Log(ADDON_LOG_WARNING, "pvr.coax: could not write %s", path.c_str());
}

void removeFile(const std::string& path)
{
  if (::kodi::vfs::FileExists(path))
    ::kodi::vfs::DeleteFile(path);
}

// Kodi answers a ping; another program that happens to hold the port does not.
bool answersAsKodi(player_socket sock)
{
  const std::string ping = "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"JSONRPC.Ping\"}";
  if (::send(sock, ping.data(), static_cast<int>(ping.size()), MSG_NOSIGNAL) < 0)
    return false;
  std::string answer;
  while (answer.size() < 65536)
  {
    fd_set read;
    FD_ZERO(&read);
    FD_SET(sock, &read);
    timeval wait{1, 0};
    if (::select(static_cast<int>(sock) + 1, &read, nullptr, nullptr, &wait) <= 0)
      return false;
    char chunk[4096];
    const int got = static_cast<int>(::recv(sock, chunk, sizeof(chunk), 0));
    if (got <= 0)
      return false;
    answer.append(chunk, static_cast<size_t>(got));
    if (answer.find("\"pong\"") != std::string::npos)
      return true;
  }
  return false;
}

// shortcut: Kodi's default JSON-RPC port; read advancedsettings.xml if anyone moves it.
// ::1 first: another program may hold the IPv4 loopback port while Kodi has the IPv6 one.
player_socket connectToKodi()
{
  for (const char* host : {"::1", "127.0.0.1"})
  {
    addrinfo hints{};
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* found = nullptr;
    if (::getaddrinfo(host, "9090", &hints, &found) != 0)
      continue;
    player_socket sock = ::socket(found->ai_family, found->ai_socktype, found->ai_protocol);
    const bool connected =
        sock != kNoSocket && ::connect(sock, found->ai_addr, static_cast<int>(found->ai_addrlen)) == 0;
    ::freeaddrinfo(found);
    if (connected)
    {
#ifdef SO_NOSIGPIPE
      const int one = 1;
      ::setsockopt(sock, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
      if (answersAsKodi(sock))
      {
        ::kodi::Log(ADDON_LOG_INFO, "pvr.coax: listening to Kodi's player events on %s", host);
        return sock;
      }
    }
    if (sock != kNoSocket)
      close_player_socket(sock);
  }
  return kNoSocket;
}

} // namespace

PlayerEvents::~PlayerEvents()
{
  if (!m_thread.joinable())
    return;
  m_stop = true;
  m_thread.join();
  endPlay();
  {
    std::unique_lock<std::mutex> lock(m_queueMutex);
    m_closing = true;
    m_queued.notify_all();
    // The last report gets a moment; a server that does not answer does not hold up Kodi.
    m_queued.wait_for(lock, std::chrono::seconds(2), [this] { return m_drained; });
    m_abort = true;
  }
  m_sender.join();
  removeFile(pendingPath()); // Kodi is closing, not crashing
}

void PlayerEvents::start()
{
#ifdef _WIN32
  WSADATA data;
  WSAStartup(MAKEWORD(2, 2), &data);
#endif
  const std::time_t now = std::time(nullptr);
  std::map<std::uint32_t, std::time_t> crashed; // channel, when
  std::istringstream stored(readText(crashedPath()));
  std::uint32_t uid = 0;
  for (long long when = 0; stored >> uid >> when;)
    if (now - static_cast<std::time_t>(when) < kCrashMemory)
      crashed[uid] = static_cast<std::time_t>(when);
  std::istringstream pending(readText(pendingPath()));
  if (pending >> uid)
  {
    crashed[uid] = now;
    ::kodi::Log(ADDON_LOG_WARNING, "pvr.coax: Kodi stopped while playing channel uid=%u over DRM; using its clear stream", uid);
  }
  std::string text;
  for (const auto& [channel, when] : crashed)
  {
    m_watch.failed.insert(channel);
    text += std::to_string(channel) + " " + std::to_string(static_cast<long long>(when)) + "\n";
  }
  if (!text.empty())
    writeText(crashedPath(), text);
  removeFile(pendingPath());
  m_playing.send = [this](const core::PlayingReport& report) {
    std::lock_guard<std::mutex> lock(m_queueMutex);
    // While coax cannot be reached the oldest go: each one says all there is to say of its play.
    if (m_queue.size() >= 10)
      m_queue.pop_front();
    m_queue.push_back(report);
    m_queued.notify_all();
  };
  m_thread = std::thread(&PlayerEvents::run, this);
  m_sender = std::thread(&PlayerEvents::send, this);
}

std::int64_t PlayerEvents::now()
{
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

void PlayerEvents::endPlay()
{
  std::lock_guard<std::mutex> lock(m_mutex);
  m_playing.stop(now());
}

void PlayerEvents::send()
{
  core::PlayingDelivery delivery(m_reportTransport, now);
  std::unique_lock<std::mutex> lock(m_queueMutex);
  while (!m_abort)
  {
    if (m_queue.empty())
    {
      if (m_closing)
        break;
      m_queued.wait(lock);
      continue;
    }
    const core::PlayingReport report = std::move(m_queue.front());
    m_queue.pop_front();
    lock.unlock();
    try
    {
      const int every = delivery.deliver(report);
      std::lock_guard<std::mutex> state(m_mutex);
      m_playing.interval(report.play, every);
    }
    catch (...)
    {
    }
    lock.lock();
  }
  m_drained = true;
  m_queued.notify_all();
}

void PlayerEvents::handed(std::uint32_t uid, bool fallback, const std::string& stream,
                          const core::PlayingServer& server, std::int64_t tappedMs)
{
  std::lock_guard<std::mutex> lock(m_mutex);
  if (!stream.empty())
    m_tuned = ++g_tunes;
  m_playing.tune(uid, m_connected ? stream : "", server, tappedMs, now());
  m_watch.handed(fallback ? uid : 0);
  if (fallback)
    writeText(pendingPath(), std::to_string(uid));
  else
    removeFile(pendingPath());
}

std::set<std::uint32_t> PlayerEvents::failed()
{
  std::lock_guard<std::mutex> lock(m_mutex);
  return m_watch.failed;
}

void PlayerEvents::forget()
{
  std::lock_guard<std::mutex> lock(m_mutex);
  m_watch.handed(0);
  m_watch.failed.clear();
  removeFile(pendingPath());
  removeFile(crashedPath());
}

void PlayerEvents::run()
{
  player_socket sock = kNoSocket;
  std::string buffer;
  bool warned = false;
  std::int64_t asked = 0;
  // Kodi can no longer be heard: the play, if any, is over for coax.
  const auto lost = [this] {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_connected = false;
    m_playing.stop(now());
  };
  while (!m_stop)
  {
    if (sock == kNoSocket)
    {
      sock = connectToKodi();
      buffer.clear();
      if (sock == kNoSocket)
      {
        if (!warned)
          ::kodi::Log(ADDON_LOG_WARNING, "pvr.coax: cannot reach Kodi's control connection, so no DRM fallback");
        warned = true;
        for (int i = 0; i < 20 && !m_stop; ++i)
          std::this_thread::sleep_for(std::chrono::milliseconds(100));
        continue;
      }
      std::lock_guard<std::mutex> lock(m_mutex);
      m_connected = true;
    }
    if (now() - asked >= 1000)
    {
      asked = now();
      bool playing = false;
      {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_tuned != g_tunes)
          m_playing.stop(asked);
        m_playing.tick(asked);
        playing = m_playing.active();
      }
      if (playing)
        for (const std::string& question : core::playing_questions())
          ::send(sock, question.data(), static_cast<int>(question.size()), MSG_NOSIGNAL);
    }
    fd_set read;
    FD_ZERO(&read);
    FD_SET(sock, &read);
    timeval wait{0, 200000};
    if (::select(static_cast<int>(sock) + 1, &read, nullptr, nullptr, &wait) <= 0)
      continue;
    char chunk[4096];
    const int got = static_cast<int>(::recv(sock, chunk, sizeof(chunk), 0));
    if (got <= 0 || buffer.size() > 1u << 20)
    {
      close_player_socket(sock);
      sock = kNoSocket;
      lost();
      continue;
    }
    buffer.append(chunk, static_cast<size_t>(got));
    for (const std::string& message : core::split_json(buffer))
    {
      int channel = 0;
      unsigned handovers = 0;
      {
        std::lock_guard<std::mutex> lock(m_mutex);
        const bool watching = !m_watch.idle();
        channel = m_watch.notification(message);
        if (m_tuned != g_tunes)
          m_playing.stop(now());
        m_playing.kodi(message, channel != 0, now());
        handovers = m_watch.handovers();
        if (watching && m_watch.idle())
          ::kodi::Log(ADDON_LOG_INFO, "pvr.coax: the DRM stream stopped%s", channel ? " by itself" : "");
        // Stopped, whoever stopped it: Kodi lived through this stream. The stop of the one before it leaves
        // the watcher waiting, and the file.
        if (m_watch.idle() && message.find("\"method\":\"Player.OnStop\"") != std::string::npos)
          removeFile(pendingPath());
      }
      if (!channel)
        continue;
      ::kodi::Log(ADDON_LOG_WARNING, "pvr.coax: the DRM stream did not play; opening the channel again");
      // Let Kodi finish closing the failed one.
      std::this_thread::sleep_for(std::chrono::seconds(1));
      {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_watch.handovers() != handovers)
          continue; // the viewer has picked something else meanwhile
      }
      const std::string open = "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"Player.Open\",\"params\":{\"item\":"
                               "{\"channelid\":" +
                               std::to_string(channel) + "}}}";
      ::send(sock, open.data(), static_cast<int>(open.size()), MSG_NOSIGNAL);
    }
  }
  if (sock != kNoSocket)
    close_player_socket(sock);
}

} // namespace coax::kodi
