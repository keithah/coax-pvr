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

std::string jsonEscape(const std::string& s)
{
  static const char* HEX = "0123456789abcdef";
  std::string out = "\"";
  for (const unsigned char c : s)
  {
    if (c == '"')
      out += "\\\"";
    else if (c == '\\')
      out += "\\\\";
    else if (c < 0x20)
    {
      out += "\\u00";
      out.push_back(HEX[(c >> 4) & 0xF]);
      out.push_back(HEX[c & 0xF]);
    }
    else
      out.push_back(static_cast<char>(c));
  }
  out.push_back('"');
  return out;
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

// Returns "coax_session=<value>" from a response's Set-Cookie header.
std::string sessionCookieFromHeaders(const std::string& headers)
{
  std::size_t pos = 0;
  while (pos < headers.size())
  {
    const std::size_t nl = headers.find('\n', pos);
    const std::size_t end = nl == std::string::npos ? headers.size() : nl;
    std::string line = headers.substr(pos, end - pos);
    if (!line.empty() && line.back() == '\r')
      line.pop_back();
    const std::string lower = lowerOf(line);
    const std::string prefix = "set-cookie:";
    if (lower.compare(0, prefix.size(), prefix) == 0)
    {
      std::size_t p = prefix.size();
      while (p < line.size() && (line[p] == ' ' || line[p] == '\t'))
        ++p;
      std::string pair = line.substr(p);
      const std::size_t semi = pair.find(';');
      if (semi != std::string::npos)
        pair = pair.substr(0, semi);
      if (pair.compare(0, 13, "coax_session=") == 0)
        return pair;
    }
    if (nl == std::string::npos)
      break;
    pos = nl + 1;
  }
  return "";
}

void globalInitOnce()
{
  static std::once_flag flag;
  std::call_once(flag, []() { curl_global_init(CURL_GLOBAL_DEFAULT); });
}

// RAII owners for the two C resources get() allocates. Every exit path
// below (normal return, early return, exception unwinding into the
// catch(...) that preserves the never-throws -> status 0 contract)
// runs these deleters; nothing relies on reaching an explicit cleanup
// call at the bottom. Null-guarded so a default-constructed guard and
// a failed curl_easy_init are both safe to destroy.
struct CurlHandleDeleter
{
  void operator()(CURL* curl) const
  {
    if (curl != nullptr)
      curl_easy_cleanup(curl);
  }
};

struct CurlSlistDeleter
{
  void operator()(curl_slist* list) const
  {
    if (list != nullptr)
      curl_slist_free_all(list);
  }
};

using CurlHandle = std::unique_ptr<CURL, CurlHandleDeleter>;
using CurlSlist = std::unique_ptr<curl_slist, CurlSlistDeleter>;

} // namespace

core::HttpResponse CurlTransport::get(const std::string& url,
                                      const std::map<std::string, std::string>& headers)
{
  try
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    globalInitOnce();

    CurlHandle curl(curl_easy_init());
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
    curl_easy_setopt(curl.get(), CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl.get(), CURLOPT_WRITEFUNCTION, writeCallback);
    curl_easy_setopt(curl.get(), CURLOPT_WRITEDATA, &body);
    curl_easy_setopt(curl.get(), CURLOPT_HTTPHEADER, headerList.get());
    curl_easy_setopt(curl.get(), CURLOPT_USERAGENT, "pvr.coax/1.0");
    curl_easy_setopt(curl.get(), CURLOPT_ACCEPT_ENCODING, "");
    // Never follow redirects on API GETs: the session cookie must not be
    // sent to another host or path a redirect points at. Coax's API
    // answers directly; a 3xx surfaces as an HTTP-status diagnostic.
    curl_easy_setopt(curl.get(), CURLOPT_FOLLOWLOCATION, 0L);
    curl_easy_setopt(curl.get(), CURLOPT_CONNECTTIMEOUT, 5L);
    curl_easy_setopt(curl.get(), CURLOPT_TIMEOUT, 15L);
    curl_easy_setopt(curl.get(), CURLOPT_NOSIGNAL, 1L);

    const CURLcode rc = curl_easy_perform(curl.get());
    long status = 0;
    if (rc == CURLE_OK)
      curl_easy_getinfo(curl.get(), CURLINFO_RESPONSE_CODE, &status);
    else
      ::kodi::Log(ADDON_LOG_WARNING, "pvr.coax: GET %s failed: %s", url.c_str(),
                curl_easy_strerror(rc));

    // No explicit curl_slist_free_all/curl_easy_cleanup here: the
    // CurlHandle/CurlSlist guards above own both resources and free
    // them on every exit from this scope, including the returns
    // below and exception unwinding into catch(...).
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

bool CurlTransport::login(const std::string& baseUrl, const std::string& username,
                          const std::string& password)
{
  try
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_cookie.clear();
    if (username.empty() || password.empty())
      return false;
    globalInitOnce();
    std::string base = baseUrl;
    while (!base.empty() && base.back() == '/')
      base.pop_back();
    const std::string url = base + "/api/auth/login";
    const std::string payload = "{\"name\":" + jsonEscape(username) +
                                ",\"password\":" + jsonEscape(password) + "}";

    CurlHandle curl(curl_easy_init());
    if (curl == nullptr)
      return false;
    CurlSlist headerList;
    for (const std::string& h : {"Content-Type: application/json", "Accept: application/json"})
    {
      struct curl_slist* raw = headerList.release();
      struct curl_slist* next = curl_slist_append(raw, h.c_str());
      if (next == nullptr)
      {
        headerList.reset(raw);
        return false;
      }
      headerList.reset(next);
    }

    std::string body, responseHeaders;
    curl_easy_setopt(curl.get(), CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl.get(), CURLOPT_POST, 1L);
    curl_easy_setopt(curl.get(), CURLOPT_POSTFIELDS, payload.c_str());
    curl_easy_setopt(curl.get(), CURLOPT_POSTFIELDSIZE,
                     static_cast<long>(payload.size()));
    curl_easy_setopt(curl.get(), CURLOPT_HTTPHEADER, headerList.get());
    curl_easy_setopt(curl.get(), CURLOPT_HEADERFUNCTION, headerCallback);
    curl_easy_setopt(curl.get(), CURLOPT_HEADERDATA, &responseHeaders);
    curl_easy_setopt(curl.get(), CURLOPT_WRITEFUNCTION, writeCallback);
    curl_easy_setopt(curl.get(), CURLOPT_WRITEDATA, &body);
    curl_easy_setopt(curl.get(), CURLOPT_USERAGENT, "pvr.coax/1.0");
    curl_easy_setopt(curl.get(), CURLOPT_CONNECTTIMEOUT, 5L);
    curl_easy_setopt(curl.get(), CURLOPT_TIMEOUT, 15L);
    curl_easy_setopt(curl.get(), CURLOPT_NOSIGNAL, 1L);

    const CURLcode rc = curl_easy_perform(curl.get());
    long status = 0;
    if (rc == CURLE_OK)
      curl_easy_getinfo(curl.get(), CURLINFO_RESPONSE_CODE, &status);
    else
      ::kodi::Log(ADDON_LOG_WARNING, "pvr.coax: sign-in to %s failed: %s", base.c_str(),
                  curl_easy_strerror(rc));
    if (rc != CURLE_OK)
      return false;
    m_cookie = sessionCookieFromHeaders(responseHeaders);
    if (status < 200 || status >= 300 || m_cookie.empty())
    {
      m_cookie.clear();
      ::kodi::Log(ADDON_LOG_WARNING,
                  "pvr.coax: sign-in to %s failed (HTTP %ld); check username and password",
                  base.c_str(), status);
      return false;
    }
    ::kodi::Log(ADDON_LOG_INFO, "pvr.coax: signed in to %s", base.c_str());
    return true;
  }
  catch (...)
  {
    ::kodi::Log(ADDON_LOG_WARNING, "pvr.coax: sign-in exception swallowed");
    return false;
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
