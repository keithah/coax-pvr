// SPDX-License-Identifier: GPL-2.0-or-later
// Pure mDNS helpers for local coax discovery (_coax._tcp.local). No
// sockets or Kodi headers here: the adapter sends the query and feeds
// received packets to mdns_urls().
#pragma once

#include <string>
#include <vector>

namespace coax::core
{

// DNS query packet for a PTR browse of service (e.g. "_coax._tcp.local").
std::string mdns_query(const std::string& service);

// The http:// base URLs advertised in TXT records ("url=http://ip:port")
// of one mDNS response packet, in order, duplicates removed. Parses
// compressed names and skips malformed records without throwing.
std::vector<std::string> mdns_urls(const std::string& packet);

} // namespace coax::core
