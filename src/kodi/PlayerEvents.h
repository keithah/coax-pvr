// SPDX-License-Identifier: GPL-2.0-or-later
// Listens to Kodi's JSON-RPC player events (core/DrmWatch.h) and opens a channel again, on its next stream, when
// its protected one did not play. From the same events, and by asking Kodi about its player, it reports to coax what
// plays (core/Playing.h); the reports go out on a thread of their own.

#pragma once

#include "CurlTransport.h"
#include "core/DrmWatch.h"
#include "core/Playing.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <set>
#include <string>
#include <thread>

namespace coax::kodi
{

class PlayerEvents
{
public:
  ~PlayerEvents();

  void start();
  // Every stream handed to Kodi. stream is "" when none could be; tappedMs is now() when Kodi asked for it.
  // entry: which protected stream of the channel (TranslatedStream::entry).
  void handed(std::uint32_t uid, bool fallback, const std::string& stream, const std::string& entry,
              const core::PlayingServer& server, std::int64_t tappedMs);
  void endPlay(); // the server or the account changed
  static std::int64_t now(); // ms, never goes back
  core::DrmFailed failed();
  void forget(); // another server: the same uid is another channel

private:
  void run();
  void send();

  core::DrmWatch m_watch;
  std::mutex m_mutex; // m_watch, m_playing and the files
  core::Playing m_playing;
  std::uint64_t m_tuned = 0; // our last hand-over among every instance's
  std::atomic<bool> m_stop{false};
  std::thread m_thread;

  std::mutex m_queueMutex; // the four below; never held while taking m_mutex
  std::condition_variable m_queued;
  std::deque<core::PlayingReport> m_queue;
  bool m_closing = false;
  bool m_drained = false;
  std::atomic<bool> m_abort{false};
  CurlTransport m_reportTransport{10, &m_abort};
  std::thread m_sender;
};

} // namespace coax::kodi
