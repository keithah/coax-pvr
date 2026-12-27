// SPDX-License-Identifier: GPL-2.0-or-later
// Report a problem: what of Kodi's log goes with it, and the calls that send it to coax, where a manager posts it.

#pragma once

#include "Session.h"

#include <cstddef>
#include <string>

namespace coax::core
{

// The lines of kodi.log about this add-on and playback, newest last. Addresses, user names and audio device names
// are taken out here; coax cleans it again.
std::string report_log(const std::string& kodiLog, std::size_t maxLines = 2000);

struct ReportAnswer
{
  bool ok{false};
  std::string text; // the cleaned log, or why it did not work ("" when nothing answered)
};

// Whether this coax takes reports. Signs in first when coax asks for it, so that the two calls below carry the token.
ReportAnswer takes_reports(Session& session, const std::string& base);
ReportAnswer report_preview(Session& session, const std::string& base, const std::string& log);
ReportAnswer send_report(Session& session, const std::string& base, const std::string& what, const std::string& log,
                         const std::string& appVersion, const std::string& device);

} // namespace coax::core
