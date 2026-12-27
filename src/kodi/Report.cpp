// SPDX-License-Identifier: GPL-2.0-or-later
// Report a problem, from the add-on's settings menu or a channel's. It goes to the coax server, where a manager
// posts it; nothing goes to GitHub from here. No picture.

#include "CInstanceCoax.h"
#include "core/Report.h"

#include <kodi/Filesystem.h>
#include <kodi/General.h>
#include <kodi/gui/dialogs/Keyboard.h>
#include <kodi/gui/dialogs/OK.h>
#include <kodi/gui/dialogs/Select.h>
#include <kodi/gui/dialogs/TextViewer.h>

#include <algorithm>
#include <string>
#include <vector>

#ifdef __APPLE__
#include <TargetConditionals.h>
#endif

namespace coax::kodi
{
namespace
{

#if defined(__ANDROID__)
const char* const kSystem = "Android";
#elif defined(_WIN32)
const char* const kSystem = "Windows";
#elif defined(__APPLE__) && TARGET_OS_IPHONE
const char* const kSystem = "iOS or tvOS";
#elif defined(__APPLE__)
const char* const kSystem = "macOS";
#else
const char* const kSystem = "Linux";
#endif

std::string text(int id, const char* fallback)
{
  return ::kodi::addon::GetLocalizedString(id, fallback);
}

// The end of this run's kodi.log: enough for the last lines that matter, also with debug logging on.
std::string logTail()
{
  constexpr int64_t kMost = 2 * 1024 * 1024;
  std::string out;
  ::kodi::vfs::CFile file;
  if (!file.OpenFile("special://logpath/kodi.log", ADDON_READ_NO_CACHE))
    return out;
  const int64_t length = file.GetLength();
  if (length > kMost)
    file.Seek(length - kMost);
  char buffer[16384];
  for (ssize_t got = 0; (got = file.Read(buffer, sizeof(buffer))) > 0 && out.size() < static_cast<size_t>(kMost);)
    out.append(buffer, static_cast<size_t>(got));
  return out;
}

} // namespace

// The dialogs are open without m_mutex: playback and the guide go on under them.
// shortcut: the calls hold it, m_session is not thread safe; give reports their own session if a slow link shows.
void CInstanceCoax::reportProblem()
{
  namespace dialogs = ::kodi::gui::dialogs;
  const std::string title = text(30700, "Report a problem");
  const auto say = [&title](const std::string& words) { dialogs::OK::ShowAndGetInput(title, words); };
  const auto failed = [&say](const core::ReportAnswer& answer) {
    if (answer.tooOld)
      return say(text(30709, "This coax does not take reports. Update coax."));
    say(answer.text.empty() ? text(30701, "The coax server can't be reached.") : answer.text);
  };

  std::string base;
  core::ReportAnswer answer;
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (resolveBaseLocked(base))
      answer = core::takes_reports(m_session, base);
  }
  if (!answer.ok)
    return failed(answer);

  std::string what;
  if (!dialogs::Keyboard::ShowAndGetInput(what, text(30702, "What happened"), true))
    return;

  const std::string log = core::report_log(logTail());
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    answer = core::report_preview(m_session, base, log);
  }
  if (!answer.ok)
    return failed(answer);
  const std::string cleanLog = answer.text;

  say(text(30703, "It goes to your coax server and is posted only after somebody there looks it over. Logins, tokens "
                  "and addresses are removed automatically, which can miss things. The log names the channels you "
                  "watched: read it first."));
  const std::vector<std::string> choices{text(30704, "Send with the log"), text(30705, "Send without the log"),
                                         text(30706, "Read the log")};
  int choice = 2;
  while (choice == 2)
  {
    choice = dialogs::Select::Show(title, choices, -1);
    if (choice == 2)
      dialogs::TextViewer::Show(text(30707, "The log that will be sent"), cleanLog);
  }
  if (choice < 0)
    return;

  const std::string version =
      ::kodi::addon::GetAddonInfo("version") + (kCoaxTarget == core::Target::Piers ? " (Kodi 22)" : " (Kodi 21)");
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    answer = core::send_report(m_session, base, what, choice == 0 ? cleanLog : "", version, kSystem);
  }
  if (!answer.ok)
    return failed(answer);
  say(text(30708, "Sent. The report is waiting on your coax server, to be looked over and posted from its web page."));
}

PVR_ERROR CInstanceCoax::CallSettingsMenuHook(const ::kodi::addon::PVRMenuhook& /*menuhook*/)
{
  try
  {
    reportProblem();
    return PVR_ERROR_NO_ERROR;
  }
  catch (...)
  {
    ::kodi::Log(ADDON_LOG_ERROR, "pvr.coax: report exception swallowed");
    return PVR_ERROR_SERVER_ERROR;
  }
}

PVR_ERROR CInstanceCoax::CallChannelMenuHook(const ::kodi::addon::PVRMenuhook& menuhook,
                                             const ::kodi::addon::PVRChannel& /*channel*/)
{
  return CallSettingsMenuHook(menuhook);
}

} // namespace coax::kodi
