// SPDX-License-Identifier: GPL-2.0-or-later
// Kodi addon entry point (Plan B B3), per the multi-instance shape
// documented in the dev-kit PVR.h and used by
// kodi-pvr/inputstream.adaptive (src/main.cpp: CMyAddon +
// CreateInstance + ADDONCREATOR): Kodi asks the CAddonBase subclass
// to create one CInstancePVRClient per addon instance (= one coax
// lineup here, the pvr.iptvsimple multi-instance pattern). The
// single-instance shortcut (CInstancePVRClient default ctor +
// ADDONCREATOR(CInstanceCoax)) would forbid more than one lineup
// instance, so it is deliberately not used.
//
// The CAddonBase subclass lives at global scope on purpose:
// ADDONCREATOR(AddonClass) instantiates it by unqualified name in
// ADDON_Create at global scope (dev-kit AddonBase.h macro).

#include "CInstanceCoax.h"

#include <kodi/AddonBase.h>

class CCoaxAddon : public ::kodi::addon::CAddonBase
{
public:
  ADDON_STATUS CreateInstance(const ::kodi::addon::IInstanceInfo& instance,
                              KODI_ADDON_INSTANCE_HDL& hdl) override
  {
    try
    {
      if (instance.IsType(ADDON_INSTANCE_PVR))
      {
        ::kodi::Log(ADDON_LOG_INFO, "Creating pvr.coax PVR client instance");
        hdl = new coax::kodi::CInstanceCoax(instance);
        return ADDON_STATUS_OK;
      }
    }
    catch (...)
    {
      ::kodi::Log(ADDON_LOG_ERROR, "pvr.coax: CreateInstance exception swallowed");
      return ADDON_STATUS_NOT_IMPLEMENTED;
    }
    return ADDON_STATUS_NOT_IMPLEMENTED;
  }
};

ADDONCREATOR(CCoaxAddon);
