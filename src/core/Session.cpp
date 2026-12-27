// SPDX-License-Identifier: GPL-2.0-or-later
#include "Session.h"

#include "Parse.h"

namespace coax::core
{

std::string saved_token_json(const SavedToken& saved)
{
  return "{\"base\":" + json_escape(saved.base) + ",\"user\":" + json_escape(saved.user) +
         ",\"token\":" + json_escape(saved.token) + "}";
}

SavedToken parse_saved_token(const std::string& body)
{
  return {parse_string_field(body, "base"), parse_string_field(body, "user"),
          parse_string_field(body, "token")};
}

std::string device_name(const std::string& host)
{
  if (host.empty())
    return "Kodi";
  std::string name = host;
  constexpr std::size_t room = 64 - 7; // "Kodi ()"
  if (name.size() > room)
  {
    std::size_t end = room;
    while (end > 0 && (static_cast<unsigned char>(name[end]) & 0xC0) == 0x80)
      --end; // not in the middle of a UTF-8 character
    name.resize(end);
  }
  return "Kodi (" + name + ")";
}

void Session::configure(const std::string& base, const std::string& user,
                        const std::string& password)
{
  const std::string typed = typed_server_url(base);
  if (m_configured && typed == m_base && user == m_user && password == m_password)
    return;
  if (!m_saved.token.empty() && (m_configured || m_saved.base != typed || m_saved.user != user))
  {
    m_old = m_saved;
    m_saved = {}; // stored until the sign-out was sent: Kodi may stop before the next request
  }
  m_configured = true;
  m_base = typed;
  m_user = user;
  m_password = password;
  m_retry = 0;
  m_refused = false;
  m_asked = false;
}

std::string Session::authorization(const std::string& base) const
{
  return m_saved.token.empty() || base != m_saved.base ? "" : "Bearer " + m_saved.token;
}

bool Session::has_account(const std::string& base) const
{
  return !m_base.empty() && base == m_base &&
         (!m_saved.token.empty() || (!m_user.empty() && !m_password.empty()));
}

HttpResponse Session::get(const std::string& url, const Headers& headers)
{
  return signed_in(url, headers, [&](const Headers& all) { return m_transport.get(url, all); });
}

HttpResponse Session::signed_in(const std::string& url, const Headers& headers,
                                const std::function<HttpResponse(const Headers&)>& transport)
{
  sign_out_old();
  const bool typed = !m_base.empty() && starts_with(url, m_base + "/client/v1/");
  const auto send = [&]() {
    Headers all = headers;
    const std::string bearer = typed ? authorization(m_base) : "";
    if (!bearer.empty())
      all["Authorization"] = bearer;
    return transport(all);
  };
  const bool hadToken = typed && !m_saved.token.empty();
  HttpResponse out = send();
  if (out.status != 401)
    return out;
  if (!typed)
  {
    ask_user("coax asks for a sign-in: type its Server URL, username and password in the settings");
    return out;
  }
  if (hadToken)
    forget_token();
  // coax answers 401 to a bad token even where none is needed, so without a new one ask again without.
  const bool signedIn = sign_in();
  if (signedIn || hadToken)
    out = send();
  if (signedIn && out.status == 401)
    m_retry = now() + 900; // a fresh token refused: do not make a device per request
  if (out.status == 401 && (m_user.empty() || m_password.empty()))
    ask_user("coax asks for a sign-in: set the username and password in the settings");
  return out;
}

HttpResponse Session::post(const std::string& url, const std::string& body, const Headers& headers)
{
  return m_transport.post(url, body, headers);
}

HttpResponse Session::post_api(const std::string& url, const std::string& body)
{
  return signed_in(url, {{"Content-Type", "application/json"}},
                   [&](const Headers& all) { return m_transport.post(url, body, all); });
}

bool Session::sign_in()
{
  if (m_user.empty() || m_password.empty() || m_refused || now() < m_retry)
    return false;
  const HttpResponse answer = m_transport.post(
      m_base + "/client/v1/login",
      "{\"name\":" + json_escape(m_user) + ",\"password\":" + json_escape(m_password) +
          ",\"device_name\":" + json_escape(deviceName) + ",\"kind\":\"tv\"}",
      {{"Content-Type", "application/json"}});
  const std::string token =
      answer.status == 200 ? parse_string_field(answer.body, "token") : std::string();
  if (!token.empty())
  {
    m_saved = {m_base, m_user, token};
    m_retry = 0;
    m_asked = false;
    save(m_saved);
    log(false, "signed in to " + m_base);
    return true;
  }
  const std::string status = "HTTP " + std::to_string(answer.status);
  if (answer.status == 401 || answer.status == 403)
  {
    m_refused = true;
    ask_user((answer.status == 401
                  ? "coax refused the username or password ("
                  : "coax has no account yet, or this one may not sign in (") +
             status + "); not trying again until a setting changes or Kodi restarts");
  }
  else if (answer.status == 429)
  {
    m_retry = now() + 900;
    ask_user("too many failed sign-ins; coax takes no more for 15 minutes");
  }
  else
  {
    m_retry = now() + 30;
    log(false, "the sign-in to " + m_base + " failed (" + status + "); trying again in 30 seconds");
  }
  return false;
}

void Session::forget_token()
{
  m_saved = {};
  save(m_saved);
}

void Session::sign_out_old()
{
  if (m_old.token.empty())
    return;
  const SavedToken old = m_old;
  m_old = {}; // one try: a server that is gone must not hold up the new one
  m_transport.post(old.base + "/client/v1/logout", "{}",
                   {{"Content-Type", "application/json"}, {"Authorization", "Bearer " + old.token}});
  save(m_saved);
}

void Session::ask_user(const std::string& text)
{
  if (!m_asked)
    log(true, text);
  m_asked = true;
}

} // namespace coax::core
