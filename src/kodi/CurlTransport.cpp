// SPDX-License-Identifier: GPL-2.0-or-later
// libcurl-backed ITransport (Plan B B3). See CurlTransport.h for why
// <curl/curl.h> + find_package(CURL) instead of a Kodi-provided curl.

#include "CurlTransport.h"

#include <curl/curl.h>
#include <kodi/AddonBase.h>

#include <algorithm>
#include <cctype>
#include <memory>
#include <mutex>
#include <string>

namespace coax::kodi
{
namespace
{

size_t writeCallback(char* ptr, size_t size, size_t nmemb, void* userdata)
{
  const size_t total = size * nmemb;
  auto* body = static_cast<std::string*>(userdata);
  // Cap the body: /pvr/v1 answers are small JSON. 16 MiB is far above
  // any real lineup payload and stops a broken/redirected endpoint
  // from growing memory without bound; exceeding it aborts the
  // transfer, which get() reports as status 0.
  constexpr size_t MAX_BODY = 16u * 1024u * 1024u;
  if (body->size() + total > MAX_BODY)
    return 0;
  body->append(ptr, total);
  return total;
}

std::string lowerOf(std::string s)
{
  for (char& c : s)
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

size_t headerCallback(char* ptr, size_t size, size_t nmemb, void* userdata)
{
  const size_t total = size * nmemb;
  auto* headers = static_cast<std::string*>(userdata);
  if (headers->size() + total > 1024u * 1024u)
    return 0;
  headers->append(ptr, total);
  return total;
}

void globalInitOnce()
{
  static std::once_flag flag;
  std::call_once(flag, []() { curl_global_init(CURL_GLOBAL_DEFAULT); });
}

// RAII owner for the header list: every exit path below (returns and
// exception unwinding into catch(...)) frees it.
struct CurlSlistDeleter
{
  void operator()(curl_slist* list) const
  {
    if (list != nullptr)
      curl_slist_free_all(list);
  }
};

using CurlSlist = std::unique_ptr<curl_slist, CurlSlistDeleter>;

} // namespace

CurlTransport::~CurlTransport()
{
  if (m_curl != nullptr)
    curl_easy_cleanup(m_curl);
}

// The shared handle with every option back at its default (connections are kept).
CURL* CurlTransport::handleLocked()
{
  globalInitOnce();
  if (m_curl == nullptr)
    m_curl = curl_easy_init();
  else
    curl_easy_reset(m_curl);
  return m_curl;
}

core::HttpResponse CurlTransport::get(const std::string& url,
                                      const std::map<std::string, std::string>& headers)
{
  try
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    CURL* const curl = handleLocked();
    if (curl == nullptr)
    {
      ::kodi::Log(ADDON_LOG_WARNING, "pvr.coax: curl_easy_init failed");
      return core::HttpResponse{0, ""};
    }

    CurlSlist headerList;
    for (const auto& [name, value] : headers)
    {
      // release() first: curl_slist_append returns the list head,
      // which is the same pointer when appending to a non-empty
      // list, and unique_ptr::reset(old.get()) would free it.
      // Releasing also keeps ownership unambiguous on the failure
      // path: libcurl returns NULL without freeing the passed list
      // when its allocation fails, so re-acquire it for the guard.
      struct curl_slist* raw = headerList.release();
      struct curl_slist* next = curl_slist_append(raw, (name + ": " + value).c_str());
      if (next == nullptr)
      {
        headerList.reset(raw);
        ::kodi::Log(ADDON_LOG_WARNING, "pvr.coax: curl_slist_append failed");
        return core::HttpResponse{0, ""};
      }
      headerList.reset(next);
    }

    bool hasCookie = false;
    for (const auto& kv : headers)
      if (lowerOf(kv.first) == "cookie")
        hasCookie = true;
    if (!m_cookie.empty() && !hasCookie)
    {
      struct curl_slist* raw = headerList.release();
      struct curl_slist* next = curl_slist_append(raw, ("Cookie: " + m_cookie).c_str());
      if (next == nullptr)
      {
        headerList.reset(raw);
        return core::HttpResponse{0, ""};
      }
      headerList.reset(next);
    }

    std::string body;
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, writeCallback);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &body);
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headerList.get());
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "pvr.coax/1.0");
    curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
    // Never follow redirects on API GETs: the session cookie must not be
    // sent to another host or path a redirect points at. Coax's API
    // answers directly; a 3xx surfaces as an HTTP-status diagnostic.
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 0L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 5L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 15L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);

    const CURLcode rc = curl_easy_perform(curl);
    long status = 0;
    if (rc == CURLE_OK)
      curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    else
      ::kodi::Log(ADDON_LOG_WARNING, "pvr.coax: GET %s failed: %s", url.c_str(),
                curl_easy_strerror(rc));

    if (rc != CURLE_OK)
      return core::HttpResponse{0, ""};
    return core::HttpResponse{static_cast<int>(status), body};
  }
  catch (...)
  {
    ::kodi::Log(ADDON_LOG_WARNING, "pvr.coax: GET %s exception swallowed", url.c_str());
    return core::HttpResponse{0, ""};
  }
}

int CurlTransport::login(const std::string& baseUrl, const std::string& username,
                          const std::string& password)
{
  try
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_cookie.clear();
    if (username.empty() || password.empty())
      return 0;
    const std::string base = core::strip_trailing_slashes(baseUrl);
    const std::string url = base + "/api/auth/login";
    const std::string payload = "{\"name\":" + core::json_escape(username) +
                                ",\"password\":" + core::json_escape(password) + "}";

    CURL* const curl = handleLocked();
    if (curl == nullptr)
      return 0;
    CurlSlist headerList;
    for (const std::string& h : {"Content-Type: application/json", "Accept: application/json"})
    {
      struct curl_slist* raw = headerList.release();
      struct curl_slist* next = curl_slist_append(raw, h.c_str());
      if (next == nullptr)
      {
        headerList.reset(raw);
        return 0;
      }
      headerList.reset(next);
    }

    std::string body, responseHeaders;
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_POST, 1L);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, payload.c_str());
    curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE,
                     static_cast<long>(payload.size()));
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headerList.get());
    curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, headerCallback);
    curl_easy_setopt(curl, CURLOPT_HEADERDATA, &responseHeaders);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, writeCallback);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &body);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "pvr.coax/1.0");
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 5L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 15L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);

    const CURLcode rc = curl_easy_perform(curl);
    long status = 0;
    if (rc == CURLE_OK)
      curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    else
      ::kodi::Log(ADDON_LOG_WARNING, "pvr.coax: sign-in to %s failed: %s", base.c_str(),
                  curl_easy_strerror(rc));
    if (rc != CURLE_OK)
      return 0;
    if (status >= 200 && status < 300)
      m_cookie = core::session_cookie_from_headers(responseHeaders);
    if (m_cookie.empty())
    {
      ::kodi::Log(ADDON_LOG_WARNING,
                  "pvr.coax: sign-in to %s failed (HTTP %ld); check username and password",
                  base.c_str(), status);
      // A 2xx without the cookie is no sign-in either: report it as no answer.
      return status >= 200 && status < 300 ? 0 : static_cast<int>(status);
    }
    ::kodi::Log(ADDON_LOG_INFO, "pvr.coax: signed in to %s", base.c_str());
    return static_cast<int>(status);
  }
  catch (...)
  {
    ::kodi::Log(ADDON_LOG_WARNING, "pvr.coax: sign-in exception swallowed");
    return 0;
  }
}

std::string CurlTransport::cookie() const
{
  std::lock_guard<std::mutex> lock(m_mutex);
  return m_cookie;
}

void CurlTransport::clearSession()
{
  std::lock_guard<std::mutex> lock(m_mutex);
  m_cookie.clear();
}

} // namespace coax::kodi
