// SPDX-License-Identifier: GPL-2.0-or-later
// Minimal DNS/mDNS encoder and response reader for _coax._tcp.local.
#include "Mdns.h"

#include <algorithm>
#include <cstdint>
#include <cstring>

namespace coax::core
{
namespace
{

constexpr std::uint16_t kTypePtr = 12;
constexpr std::uint16_t kTypeTxt = 16;
constexpr std::uint16_t kClassIn = 1;
const char* const kService = "_coax._tcp.local";

void append_u16(std::string& out, std::uint16_t v)
{
  out.push_back(static_cast<char>((v >> 8) & 0xFF));
  out.push_back(static_cast<char>(v & 0xFF));
}

void append_name(std::string& out, const std::string& name)
{
  std::size_t pos = 0;
  while (pos < name.size())
  {
    while (pos < name.size() && name[pos] == '.')
      ++pos;
    if (pos >= name.size())
      break;
    const std::size_t dot = name.find('.', pos);
    const std::size_t end = dot == std::string::npos ? name.size() : dot;
    const std::size_t len = end - pos;
    if (len == 0 || len > 63)
      break;
    out.push_back(static_cast<char>(len));
    out.append(name, pos, len);
    pos = end;
  }
  out.push_back('\0');
}

std::uint16_t get_u16(const std::string& s, std::size_t pos)
{
  return static_cast<std::uint16_t>((static_cast<unsigned char>(s[pos]) << 8) |
                                    static_cast<unsigned char>(s[pos + 1]));
}

std::string lowerOf(std::string s)
{
  for (char& c : s)
  {
    if (c >= 'A' && c <= 'Z')
      c = static_cast<char>(c - 'A' + 'a');
  }
  while (!s.empty() && s.back() == '.')
    s.pop_back();
  return s;
}

// Reads a DNS name. Returns false when malformed or a compression pointer
// loops; end_pos is the position after the name in the packet (a pointer
// consumes its two bytes only) and out (when given) receives the name.
bool read_name(const std::string& s, std::size_t& pos, std::size_t& end_pos,
               std::string* out = nullptr)
{
  std::size_t p = pos;
  end_pos = pos;
  bool jumped = false;
  std::string name;
  std::vector<std::size_t> visited;
  while (p < s.size() && visited.size() < 64)
  {
    if (std::find(visited.begin(), visited.end(), p) != visited.end())
      return false;
    visited.push_back(p);
    const unsigned char len = static_cast<unsigned char>(s[p]);
    if (len == 0)
    {
      if (!jumped)
        end_pos = p + 1;
      if (out != nullptr)
        *out = name;
      return true;
    }
    if ((len & 0xC0) == 0xC0)
    {
      if (p + 1 >= s.size())
        return false;
      if (!jumped)
      {
        end_pos = p + 2;
        jumped = true;
      }
      p = static_cast<std::size_t>(((len & 0x3F) << 8) | static_cast<unsigned char>(s[p + 1]));
      continue;
    }
    if (len > 63 || p + 1 + len > s.size())
      return false;
    if (!name.empty())
      name += '.';
    name.append(s, p + 1, len);
    p += 1 + len;
    if (!jumped)
      end_pos = p;
  }
  return false;
}

// A TXT record belongs to coax only when its owner is the service itself or
// one of its instances ("<instance>._coax._tcp.local").
bool is_coax_name(const std::string& name)
{
  const std::string lower = lowerOf(name);
  const std::string service(kService);
  if (lower == service)
    return true;
  if (lower.size() <= service.size() + 1)
    return false;
  const std::size_t start = lower.size() - service.size();
  return lower[start - 1] == '.' && lower.compare(start, service.size(), service) == 0;
}

bool looks_like_http_url(const std::string& url)
{
  if (url.compare(0, 7, "http://") != 0 && url.compare(0, 8, "https://") != 0)
    return false;
  for (const char c : url)
  {
    if (static_cast<unsigned char>(c) <= 0x20 || static_cast<unsigned char>(c) >= 0x7F)
      return false;
  }
  return true;
}

void collect_txt_urls(const std::string& rdata, std::size_t start, std::size_t end,
                      std::vector<std::string>& out)
{
  std::size_t p = start;
  while (p < end)
  {
    const unsigned char n = static_cast<unsigned char>(rdata[p]);
    ++p;
    if (p + n > end)
      break;
    const std::string item = rdata.substr(p, n);
    p += n;
    const std::string prefix = "url=";
    if (item.compare(0, prefix.size(), prefix) == 0)
    {
      const std::string url = item.substr(prefix.size());
      if (looks_like_http_url(url) &&
          std::find(out.begin(), out.end(), url) == out.end())
        out.push_back(url);
    }
  }
}

} // namespace

std::string mdns_query(const std::string& service)
{
  std::string out;
  append_u16(out, 0);      // id (mDNS uses 0)
  append_u16(out, 0);      // flags: standard query
  append_u16(out, 1);      // qdcount
  append_u16(out, 0);      // ancount
  append_u16(out, 0);      // nscount
  append_u16(out, 0);      // arcount
  append_name(out, service);
  append_u16(out, kTypePtr);
  append_u16(out, kClassIn);
  return out;
}

std::vector<std::string> mdns_urls(const std::string& packet)
{
  std::vector<std::string> out;
  if (packet.size() < 12)
    return out;
  const std::uint16_t flags = get_u16(packet, 2);
  if ((flags & 0x8000) == 0)
    return out; // not a response
  const std::uint16_t qd = get_u16(packet, 4);
  const std::uint16_t an = get_u16(packet, 6);
  const std::uint16_t ns = get_u16(packet, 8);
  const std::uint16_t ar = get_u16(packet, 10);
  std::size_t pos = 12;
  for (std::uint16_t i = 0; i < qd; ++i)
  {
    std::size_t end = 0;
    if (!read_name(packet, pos, end) || end + 4 > packet.size())
      return out;
    pos = end + 4;
  }
  const std::uint32_t total = static_cast<std::uint32_t>(an) + ns + ar;
  for (std::uint32_t i = 0; i < total; ++i)
  {
    std::size_t end = 0;
    std::string owner;
    if (!read_name(packet, pos, end, &owner) || end + 10 > packet.size())
      return out;
    const std::uint16_t type = get_u16(packet, end);
    const std::uint16_t rdlen = get_u16(packet, end + 8);
    const std::size_t rdata = end + 10;
    if (rdata + rdlen > packet.size())
      return out;
    if (type == kTypeTxt && is_coax_name(owner))
      collect_txt_urls(packet, rdata, rdata + rdlen, out);
    pos = rdata + rdlen;
  }
  return out;
}

} // namespace coax::core
