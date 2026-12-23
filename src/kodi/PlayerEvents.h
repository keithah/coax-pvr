// SPDX-License-Identifier: GPL-2.0-or-later
// Listens to Kodi's JSON-RPC player events (core/DrmWatch.h) and opens a channel again, on its clear stream, when
// its protected one did not play.

#pragma once

#include "core/DrmWatch.h"

#include <atomic>
#include <cstdint>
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
  void handed(std::uint32_t uid, bool fallback);
  std::set<std::uint32_t> failed();
  void forget(); // another server: the same uid is another channel

private:
  void run();

  core::DrmWatch m_watch;
  std::mutex m_mutex; // m_watch and the files
  std::atomic<bool> m_stop{false};
  std::thread m_thread;
};

} // namespace coax::kodi
