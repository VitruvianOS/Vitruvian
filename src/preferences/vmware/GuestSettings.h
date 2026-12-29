// Copyright 2026, Angelo Scarnà. All rights reserved.
// Distributed under the terms of the MIT License.

// The settings of the VMware guest features, shared by the preflet, the drag
// and drop plugin and /system/boot/StartGuestAgents. Plain "key=value" lines,
// so that a shell script can read them.
#ifndef VMWARE_GUEST_SETTINGS_H
#define VMWARE_GUEST_SETTINGS_H


#include <fstream>
#include <string>


namespace VMware {


struct GuestSettings {
	bool		clipboard;
	bool		dragAndDrop;
	bool		deskbarIcon;
	bool		sharedFolders;
	// Empty for the Desktop.
	std::string	dropFolder;

	GuestSettings()
		:
		clipboard(true),
		dragAndDrop(true),
		deskbarIcon(true),
		sharedFolders(true)
	{
	}

	static std::string Path(const std::string& home)
	{
		return home + "/config/settings/vmware_guest";
	}

	// A missing file or key keeps the default.
	void Load(const std::string& path)
	{
		std::ifstream file(path.c_str());
		std::string line;
		while (std::getline(file, line)) {
			size_t separator = line.find('=');
			if (separator == std::string::npos)
				continue;
			std::string key = line.substr(0, separator);
			std::string value = line.substr(separator + 1);
			if (key == "clipboard")
				clipboard = value != "off";
			else if (key == "drag_and_drop")
				dragAndDrop = value != "off";
			else if (key == "deskbar_icon")
				deskbarIcon = value != "off";
			else if (key == "shared_folders")
				sharedFolders = value != "off";
			else if (key == "drop_folder")
				dropFolder = value;
		}
	}

	bool Save(const std::string& path) const
	{
		std::ofstream file(path.c_str(), std::ios::trunc);
		file << "clipboard=" << (clipboard ? "on" : "off") << '\n'
			<< "drag_and_drop=" << (dragAndDrop ? "on" : "off") << '\n'
			<< "deskbar_icon=" << (deskbarIcon ? "on" : "off") << '\n'
			<< "shared_folders=" << (sharedFolders ? "on" : "off") << '\n'
			<< "drop_folder=" << dropFolder << '\n';
		file.close();
		return !file.fail();
	}
};


}	// namespace VMware


#endif	// VMWARE_GUEST_SETTINGS_H
