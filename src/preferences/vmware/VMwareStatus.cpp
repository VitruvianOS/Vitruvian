// Copyright 2026, Angelo Scarnà. All rights reserved.
// Distributed under the terms of the MIT License.

// The entry under "Desktop applets": brings back the VMware icon in the
// Deskbar after "Remove from Deskbar".


#include <Application.h>

#include "GuestSettings.h"
#include "VMwareCommon.h"
#include "VMwareDetect.h"


int
main()
{
	if (!VMware::IsGuest())
		return 0;

	BApplication app("application/x-vnd.vos-VMwareStatus");

	std::string path = VMware::GuestSettings::Path(home_directory());
	VMware::GuestSettings settings;
	settings.Load(path);
	settings.deskbarIcon = true;
	if (!settings.Save(path))
		return 1;

	// The preferences program holds the icon: let it install its own.
	return succeeds("/system/add-ons/VMware/VMware --deskbar") ? 0 : 1;
}
