// SPDX-License-Identifier: GPL-2.0-or-later
// The sign-in to coax. A transport that adds this device's token to requests
// for the server the user typed, and signs in when that server asks for it.

#pragma once

#include "CoaxClient.h"

#include <ctime>
#include <functional>
#include <string>

namespace coax::core
{

// This device's token with the server and the account it is for.
struct SavedToken
{
  std::string base;
  std::string user;
  std::string token;
};

std::string saved_token_json(const SavedToken& saved);
SavedToken parse_saved_token(const std::string& body); // empty token: none

// "Kodi (<host>)", at most 64 bytes.
std::string device_name(const std::string& host);

// Every sign-in makes a new device in coax's list, so one happens only when
// coax answers 401. The password and the token go to the typed server only,
// never to an address found by mDNS: anyone on the LAN can answer that.
class Session : public ITransport
{
public:
  explicit Session(ITransport& transport) : m_transport(transport) {}

  // Set by the adapter before use.
  std::string deviceName{"Kodi"};
  std::function<void(const SavedToken&)> save = [](const SavedToken&) {}; // empty token: forget it
  // attention: something only the user can fix.
  std::function<void(bool attention, const std::string& text)> log = [](bool, const std::string&) {};
  std::function<std::time_t()> now = [] { return std::time(nullptr); };

  // The token kept from an earlier run. Call before the first configure().
  void restore(const SavedToken& saved) { m_saved = saved; }

  // The settings. When one differs from before, the token in use is given up
  // (signed out with the next request) and a refused sign-in may be tried again.
  void configure(const std::string& base, const std::string& user, const std::string& password);

  HttpResponse get(const std::string& url, const Headers& headers) override;
  // A request for a manifest, to a source's own server or to coax's copy of it (a WARP entry, authorized by the t=
  // in its address): no token, and its 401 is not coax asking for a sign-in.
  // Follows a few redirects, which the transport does not.
  HttpResponse get_source(const std::string& url)
  {
    HttpResponse out = m_transport.get(url, {});
    for (int hop = 0; hop < 5 && out.status / 100 == 3 &&
                      (out.location.rfind("http://", 0) == 0 || out.location.rfind("https://", 0) == 0);
         ++hop)
      out = m_transport.get(out.location, {});
    return out;
  }
  // A plain pass-through: it adds no token. The sign-out sends the old one itself.
  HttpResponse post(const std::string& url, const std::string& body,
                    const Headers& headers) override;

  // A JSON POST to coax's client API. It signs in as get() does when coax answers 401.
  HttpResponse post_api(const std::string& url, const std::string& body);

  // "Bearer <token>" for a request to base, or "".
  std::string authorization(const std::string& base) const;
  // Whether base is the typed server and there is a token or an account for it.
  bool has_account(const std::string& base) const;

private:
  // Sends with the token when url is the typed server's client API; on a 401 signs in and sends again.
  HttpResponse signed_in(const std::string& url, const Headers& headers,
                         const std::function<HttpResponse(const Headers&)>& transport);
  bool sign_in();
  void forget_token();
  void sign_out_old();
  void ask_user(const std::string& text);

  ITransport& m_transport;
  bool m_configured{false};
  std::string m_base; // the typed server, "" when the address comes from mDNS
  std::string m_user;
  std::string m_password;
  SavedToken m_saved;
  SavedToken m_old; // given up, not signed out yet
  std::time_t m_retry{0};
  // coax refused the account: asking again cannot work, and every try counts
  // toward coax's lockout of this address (10 in 15 minutes).
  bool m_refused{false};
  bool m_asked{false}; // the user was told once
};

} // namespace coax::core
