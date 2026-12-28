// SPDX-License-Identifier: GPL-2.0-or-later
// Production ITransport behind the adapter boundary (Plan B B3).
//
// Uses system/Kodi-depends libcurl (<curl/curl.h>). The Kodi dev-kit
// exposes NO curl headers to addons (verified 2026-12-14 against the
// xbmc Omega/Piers kodi-dev-kit trees: kodi/tools/ has StringUtils,
// Timer, Thread, EndTime, DllHelper only — no curl). CMake links it
// with find_package(CURL REQUIRED) (see docs/B3-HEADERS.md).

#pragma once

#include "core/CoaxClient.h"

#include <curl/curl.h>

#include <atomic>
#include <mutex>
#include <string>

namespace coax::kodi
{

class CurlTransport : public core::ITransport
{
public:
  CurlTransport() = default;
  // For requests nobody waits for: a failure is not logged, and abort set to true ends one that is on its way.
  CurlTransport(long timeoutSeconds, const std::atomic<bool>* abort) : m_timeout(timeoutSeconds), m_abort(abort) {}
  ~CurlTransport() override;
  CurlTransport(const CurlTransport&) = delete;
  CurlTransport& operator=(const CurlTransport&) = delete;

  // {HTTP status, body, where a redirect points}. Transport failures
  // (DNS, connect, TLS, timeout, oversized body) return status 0
  // with an empty body and a kodi::Log warning; the core client turns
  // that into an "http_status:0" diagnostic. Never throws out, never
  // logs a header or a body.
  core::HttpResponse get(const std::string& url, const core::Headers& headers) override;
  core::HttpResponse post(const std::string& url, const std::string& body,
                          const core::Headers& headers) override;

private:
  // Serializes easy-handle use. The adapter already holds its own
  // mutex around every client call, so this is defence in depth for
  // any future caller that skips the adapter lock.
  std::mutex m_mutex;
  // One handle for every request, so the connection (and its TLS session)
  // to coax is reused. Made on first use; m_mutex held.
  CURL* m_curl = nullptr;
  const long m_timeout = 25; // coax asks the source for a DRM manifest itself and gives that 20 s
  const std::atomic<bool>* m_abort = nullptr;
  CURL* handleLocked();
  core::HttpResponse request(const std::string& url, const std::string* body,
                             const core::Headers& headers);
};

} // namespace coax::kodi
