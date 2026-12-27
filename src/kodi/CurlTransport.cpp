// SPDX-License-Identifier: GPL-2.0-or-later
// libcurl-backed ITransport (Plan B B3). See CurlTransport.h for why
// <curl/curl.h> + find_package(CURL) instead of a Kodi-provided curl.

#include "CurlTransport.h"

#include <curl/curl.h>
#include <kodi/AddonBase.h>
#ifdef __ANDROID__
#include <kodi/Filesystem.h>
#endif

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
  // Cap the body: coax's answers are small JSON. 16 MiB is far above
  // any real lineup payload and stops a broken/redirected endpoint
  // from growing memory without bound; exceeding it aborts the
  // transfer, which request() reports as status 0.
  constexpr size_t MAX_BODY = 16u * 1024u * 1024u;
  if (body->size() + total > MAX_BODY)
    return 0;
  body->append(ptr, total);
  return total;
}

int abortCallback(void* abort, curl_off_t, curl_off_t, curl_off_t, curl_off_t)
{
  return static_cast<const std::atomic<bool>*>(abort)->load() ? 1 : 0;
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

core::HttpResponse CurlTransport::get(const std::string& url, const core::Headers& headers)
{
  return request(url, nullptr, headers);
}

core::HttpResponse CurlTransport::post(const std::string& url, const std::string& body,
                                       const core::Headers& headers)
{
  return request(url, &body, headers);
}

// A GET, or a POST when there is a body.
core::HttpResponse CurlTransport::request(const std::string& url, const std::string* post,
                                          const core::Headers& headers)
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

    std::string body;
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, writeCallback);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &body);
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headerList.get());
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "pvr.coax");
    curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
    // Never followed: the token must not be sent to another host. A 3xx
    // is an answer (the DRM manifest) or an HTTP-status diagnostic.
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 0L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 5L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, m_timeout);
    if (m_abort != nullptr)
    {
      curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
      curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, abortCallback);
      curl_easy_setopt(curl, CURLOPT_XFERINFODATA, m_abort);
    }
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
#ifdef __ANDROID__
    // The libcurl built into the Android add-on knows no certificate store: use Kodi's.
    static const std::string certificates =
        ::kodi::vfs::TranslateSpecialProtocol("special://xbmc/system/certs/cacert.pem");
    curl_easy_setopt(curl, CURLOPT_CAINFO, certificates.c_str());
#endif
    if (post != nullptr)
    {
      curl_easy_setopt(curl, CURLOPT_POST, 1L);
      curl_easy_setopt(curl, CURLOPT_POSTFIELDS, post->c_str());
      curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(post->size()));
    }

    const CURLcode rc = curl_easy_perform(curl);
    if (rc != CURLE_OK)
    {
      if (m_abort == nullptr)
        ::kodi::Log(ADDON_LOG_WARNING, "pvr.coax: request to %s failed: %s",
                    url.substr(0, url.find('?')).c_str(), // a source's query may be signed
                    curl_easy_strerror(rc));
      return core::HttpResponse{0, ""};
    }
    long status = 0;
    char* location = nullptr;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    curl_easy_getinfo(curl, CURLINFO_REDIRECT_URL, &location);
    return core::HttpResponse{static_cast<int>(status), body, location == nullptr ? "" : location};
  }
  catch (...)
  {
    ::kodi::Log(ADDON_LOG_WARNING, "pvr.coax: request to %s exception swallowed", url.substr(0, url.find('?')).c_str());
    return core::HttpResponse{0, ""};
  }
}

} // namespace coax::kodi
