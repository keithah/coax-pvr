// SPDX-License-Identifier: GPL-2.0-or-later
// libcurl-backed ITransport (Plan B B3). See CurlTransport.h for why
// <curl/curl.h> + find_package(CURL) instead of a Kodi-provided curl.

#include "CurlTransport.h"

#include <curl/curl.h>
#include <kodi/AddonBase.h>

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

    std::string body;
    curl_easy_setopt(curl.get(), CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl.get(), CURLOPT_WRITEFUNCTION, writeCallback);
    curl_easy_setopt(curl.get(), CURLOPT_WRITEDATA, &body);
    curl_easy_setopt(curl.get(), CURLOPT_HTTPHEADER, headerList.get());
    curl_easy_setopt(curl.get(), CURLOPT_USERAGENT, "pvr.coax/1.0");
    curl_easy_setopt(curl.get(), CURLOPT_ACCEPT_ENCODING, "");
    // coax URLs are LAN-local; following redirects is harmless and
    // matches what a browser/VLC would do with the same URL.
    curl_easy_setopt(curl.get(), CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl.get(), CURLOPT_MAXREDIRS, 5L);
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

} // namespace coax::kodi
