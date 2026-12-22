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

#include <map>
#include <mutex>
#include <string>

namespace coax::kodi
{

class CurlTransport : public core::ITransport
{
public:
  CurlTransport() = default;
  ~CurlTransport() override;
  CurlTransport(const CurlTransport&) = delete;
  CurlTransport& operator=(const CurlTransport&) = delete;

  // GET url with headers -> {HTTP status, body}. Transport failures
  // (DNS, connect, TLS, timeout, oversized body) return status 0
  // with an empty body and a kodi::Log warning; the core client turns
  // that into an "http_status:0" diagnostic. Never throws out.
  core::HttpResponse get(const std::string& url,
                         const std::map<std::string, std::string>& headers) override;

  // Sign in to a remote coax (Cloudflare Tunnel): POST /api/auth/login
  // with name and password, keep the coax_session cookie for later
  // GETs. Returns the HTTP status: 2xx means signed in (the cookie is
  // kept), 0 that nothing answered. Never logs the password.
  int login(const std::string& baseUrl, const std::string& username,
            const std::string& password);

  // The cookie pair to add to stream requests ("coax_session=..."),
  // or "" when not signed in.
  std::string cookie() const;
  void clearSession();

private:
  // Serializes easy-handle use. The adapter already holds its own
  // mutex around every client call, so this is defence in depth for
  // any future caller that skips the adapter lock.
  mutable std::mutex m_mutex;
  std::string m_cookie;
  // One handle for every request, so the connection (and its TLS session)
  // to coax is reused. Made on first use; m_mutex held.
  CURL* m_curl = nullptr;
  CURL* handleLocked();
};

} // namespace coax::kodi
