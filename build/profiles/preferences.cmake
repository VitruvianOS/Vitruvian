# Target names (cmake-unique): used for ImageInclude and DEPENDS
set(SYSTEM_PREFERENCES_TARGETS
	Accessibility
	Accounts
	Appearance
	Backgrounds
	Bluetooth
	DataTranslations
	Deskbar_prefs
	FileTypes
	Filesystem
	Hardware
	Input
	Joysticks
	Keymap
	Locale
	Location
	Media
	Network
	NetworkShares
	Power
	Printers
	Screen
	ScreenSaver
	Security
	Services
	Shortcuts
	Time
	Tracker_prefs
	Users
)

# Installed binary names (OUTPUT_NAME where it differs): used for symlinks and staging
set(SYSTEM_PREFERENCES
	Accessibility
	Accounts
	Appearance
	Backgrounds
	Bluetooth
	DataTranslations
	Deskbar
	FileTypes
	Filesystem
	Hardware
	Input
	Joysticks
	Keymap
	Locale
	Location
	Media
	Network
	NetworkShares
	Power
	Printers
	Screen
	ScreenSaver
	Security
	Services
	Shortcuts
	Time
	Tracker
	Users
)

ImageInclude("/system/preferences" ${SYSTEM_PREFERENCES_TARGETS})

install(CODE "
	file(MAKE_DIRECTORY \"\$ENV{DESTDIR}/system/data/deskbar/menu/Preferences\")
")
foreach(pref ${SYSTEM_PREFERENCES})
	install(CODE "
		file(CREATE_LINK \"/system/preferences/${pref}\"
			\"\$ENV{DESTDIR}/system/data/deskbar/menu/Preferences/${pref}\"
			SYMBOLIC)
	")
endforeach()

# Kept apart: vos-vmware-menu links them among the preferences, the Desktop
# applets and in the Deskbar menu, in a VMware guest only.
ImageInclude("/system/add-ons/VMware" VMware VMwareStatus)
