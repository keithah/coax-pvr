// SPDX-License-Identifier: GPL-2.0-or-later
// LAN discovery of a coax server through mDNS (_coax._tcp.local), the
// same Zeroconf mechanism Kodi itself uses. Sends one PTR query and
// waits for a response carrying TXT url=http://ip:port.
#pragma once

#include <string>

namespace coax::kodi
{

// The first http:// base URL reported by a coax responder, or "" when
// none answered before timeoutMs. Never throws.
std::string discoverCoaxUrl(int timeoutMs = 1500);

} // namespace coax::kodi
