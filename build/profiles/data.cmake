list (APPEND SERVICES_LIST "${_SYSTEMD_SERVICES}")

set(SYSTEMD_SERVICES
  data/systemd/janus.service
  data/systemd/registrar.service
  data/systemd/janus_mount.service
  data/systemd/app_server.service
  data/systemd/input_server.service
  data/systemd/notification_server.service
  data/systemd/deskbar.service
  data/systemd/tracker.service
  data/systemd/vos-login.target
  data/systemd/vos-pdf-printer.service
  data/systemd/vos-fsck-failed.service
  data/systemd/vos-overclock.service
  data/systemd/vos-overclock-ok.service
  data/systemd/vos-attrs-sync.service
  data/systemd/vos-desktop-sync.service
  data/systemd/vos-desktop-refresh.service
  data/systemd/vos-desktop-watch.path
)

install(FILES data/tmpfiles.d/vos.conf
  DESTINATION /usr/lib/tmpfiles.d/ COMPONENT data)

# Game input: uinput for Steam Input's virtual devices, hidraw ACLs
# for controllers. uaccess, never a shared group.
install(FILES data/udev/60-vos-gameinput.rules
  DESTINATION /usr/lib/udev/rules.d/ COMPONENT data)
install(FILES data/etc/modules-load.d/vos-gameinput.conf
  DESTINATION /usr/lib/modules-load.d/ COMPONENT data)

install(PROGRAMS data/libexec/vos-firstboot-commit
  DESTINATION /usr/libexec/)

install(PROGRAMS data/libexec/vos-pdf-printer
  DESTINATION /usr/libexec/)

install(PROGRAMS data/libexec/vos-attrs-sync
  DESTINATION /usr/libexec/)
install(DIRECTORY DESTINATION /usr/share/vos/attrs)
install(FILES data/glib-2.0/schemas/90_vos.gschema.override
  DESTINATION /usr/share/glib-2.0/schemas/ COMPONENT data)
install(FILES data/etc/firefox-esr/vos.js
  DESTINATION /etc/firefox-esr/ COMPONENT data)
install(PROGRAMS data/libexec/vos-desktop-sync
  DESTINATION /usr/libexec/)

install(PROGRAMS data/libexec/vos-install-helper
  DESTINATION /usr/libexec/)
install(PROGRAMS data/libexec/vos-partition-lib.sh
  DESTINATION /usr/libexec/)

# Boot-time fsck: initramfs root checker + failure console notice.
install(PROGRAMS data/libexec/vos-fsck-failed
  DESTINATION /usr/libexec/)
install(PROGRAMS data/initramfs-tools/hooks/vos-fsck
  DESTINATION /usr/share/initramfs-tools/hooks/)
install(DIRECTORY data/systemd/systemd-fsck-root.service.d
  DESTINATION /etc/systemd/system/ COMPONENT data)
install(DIRECTORY data/systemd/systemd-fsck@.service.d
  DESTINATION /etc/systemd/system/ COMPONENT data)

install(FILES data/etc/installer/excludes.list
  DESTINATION /usr/share/vos/installer/ COMPONENT data)

# update-grub must yield rw root and keep the Safe Mode/Debug entries.
# 15_vos sorts before 30_uefi-firmware so the order matches the other menus;
# it goes to /etc/grub.d, and /etc/default/grub is left to the image and installer writers.
install(PROGRAMS data/etc/grub.d/15_vos
  DESTINATION /etc/grub.d/)
install(FILES data/etc/default/grub
  DESTINATION /usr/share/vos/grub/ COMPONENT data)

# Other operating systems: one probe shared by the Installer and
# update-grub, recorded per target under /etc/vos/other-os/.
# 35_vos-otheros sorts after 30_uefi-firmware, so their entries come last.
install(PROGRAMS data/libexec/vos-otheros-menu
  DESTINATION /usr/libexec/)
install(PROGRAMS data/etc/grub.d/35_vos-otheros
  DESTINATION /etc/grub.d/)

# NVIDIA opt-in: the decide tool, the enable helper and the kernel-postinst
# hook ship (the hook only acts after vos-nvidia-enable installs it into
# /etc/kernel/postinst.d); the modeset drop and /etc/vos/nvidia.conf never do.
install(PROGRAMS build/scripts/lib/nvidia-decide.sh
  DESTINATION /usr/libexec/)
install(PROGRAMS data/libexec/vos-nvidia-enable
  DESTINATION /usr/libexec/)
install(PROGRAMS data/libexec/vos-nvidia-dkms-hook
  DESTINATION /usr/libexec/)
install(FILES data/polkit-1/actions/org.vitruvian.nvidia.policy
  DESTINATION /usr/share/polkit-1/actions/ COMPONENT data)

install(PROGRAMS data/libexec/vos-set-autologin
  DESTINATION /usr/libexec/)
install(PROGRAMS data/libexec/vos-admin-helper
  DESTINATION /usr/libexec/)
install(PROGRAMS data/libexec/vos-user-helper
  DESTINATION /usr/libexec/)
install(FILES data/share/vos/user-default-groups
  DESTINATION /usr/share/vos/ COMPONENT data)
install(FILES data/share/xdg-desktop-portal/portals.conf
  DESTINATION /usr/share/xdg-desktop-portal/ COMPONENT data)
install(FILES data/polkit-1/actions/org.vitruvian.user.policy
  DESTINATION /usr/share/polkit-1/actions/ COMPONENT data)
install(PROGRAMS data/libexec/vos-set-power-actions
  DESTINATION /usr/libexec/)
install(FILES data/polkit-1/actions/org.vitruvian.power.policy
  DESTINATION /usr/share/polkit-1/actions/ COMPONENT data)
install(FILES data/polkit-1/actions/org.vitruvian.mount.policy
  DESTINATION /usr/share/polkit-1/actions/ COMPONENT data)
install(PROGRAMS data/libexec/vos-set-fs-options
  DESTINATION /usr/libexec/)
install(FILES data/polkit-1/actions/org.vitruvian.filesystem.policy
  DESTINATION /usr/share/polkit-1/actions/ COMPONENT data)
install(TARGETS vos-index-helper
  DESTINATION /usr/libexec/)
install(FILES data/polkit-1/actions/org.vitruvian.admin.policy
  DESTINATION /usr/share/polkit-1/actions/ COMPONENT data)
install(PROGRAMS data/libexec/vos-firewall-helper
  DESTINATION /usr/libexec/)
install(PROGRAMS data/libexec/vos-firewall-status-helper
  DESTINATION /usr/libexec/)
install(FILES data/polkit-1/actions/org.vitruvian.firewall.policy
  DESTINATION /usr/share/polkit-1/actions/ COMPONENT data)
install(FILES data/polkit-1/actions/org.vitruvian.firewall-status.policy
  DESTINATION /usr/share/polkit-1/actions/ COMPONENT data)
install(FILES data/polkit-1/actions/org.vitruvian.installer.policy
  DESTINATION /usr/share/polkit-1/actions/ COMPONENT data)
# Live session only: vos-live-session, purged by the installer.
install(FILES data/polkit-1/rules.d/49-vitruvian-installer.rules
  DESTINATION /etc/polkit-1/rules.d/ RENAME 49-vos-live.rules COMPONENT live)

install(PROGRAMS data/libexec/vos-drivesetup-helper
  DESTINATION /usr/libexec/)
install(FILES data/polkit-1/actions/org.vitruvian.drivesetup.policy
  DESTINATION /usr/share/polkit-1/actions/ COMPONENT data)

install(PROGRAMS data/libexec/vos-drivesetup-query
  DESTINATION /usr/libexec/)
install(FILES data/polkit-1/actions/org.vitruvian.drivesetup-query.policy
  DESTINATION /usr/share/polkit-1/actions/ COMPONENT data)

install(PROGRAMS data/libexec/privilegedguy-helper
  DESTINATION /usr/libexec/)
install(FILES data/polkit-1/actions/org.vitruvian.privilegedguy.policy
  DESTINATION /usr/share/polkit-1/actions/ COMPONENT data)

install(PROGRAMS data/libexec/vos-hardware-helper
  DESTINATION /usr/libexec/)
install(FILES data/polkit-1/actions/org.vitruvian.hardware.policy
  DESTINATION /usr/share/polkit-1/actions/ COMPONENT data)

# Overclock helpers: pkexec target for the Hardware preflet plus the
# boot-time applier with its shared functions.
install(PROGRAMS data/libexec/vos-set-overclock
  DESTINATION /usr/libexec/)
install(PROGRAMS data/libexec/vos-overclock-apply
  DESTINATION /usr/libexec/)
install(PROGRAMS data/libexec/vos-overclock-common.sh
  DESTINATION /usr/libexec/)
install(FILES data/polkit-1/actions/org.vitruvian.overclock.policy
  DESTINATION /usr/share/polkit-1/actions/ COMPONENT data)

install(PROGRAMS data/libexec/vos-apt-helper
  DESTINATION /usr/libexec/)
install(FILES data/polkit-1/actions/org.vitruvian.packagemanager.policy
  DESTINATION /usr/share/polkit-1/actions/ COMPONENT data)

# Apt proxy drop-in helper; session vars come from config/settings.
install(PROGRAMS data/libexec/vos-set-proxy
  DESTINATION /usr/libexec/)
install(FILES data/polkit-1/actions/org.vitruvian.network.proxy.policy
  DESTINATION /usr/share/polkit-1/actions/ COMPONENT data)

# Network shares preflet helper; writes systemd units and credential files.
install(TARGETS vos-network-shares-helper
  DESTINATION /usr/libexec/)
install(FILES data/polkit-1/actions/org.vitruvian.networkshares.policy
  DESTINATION /usr/share/polkit-1/actions/)

# Live session only: vos-live-session, purged by the installer.
install(FILES data/sudoers.d/vos-live
  DESTINATION /etc/sudoers.d/
  PERMISSIONS OWNER_READ GROUP_READ COMPONENT live)

install(FILES data/systemd/sleep.conf.d/50-vos.conf
  DESTINATION /etc/systemd/sleep.conf.d/ COMPONENT data)

install(FILES data/systemd/logind.conf.d/50-vos.conf
  DESTINATION /etc/systemd/logind.conf.d/ COMPONENT data)

install(FILES data/etc/security/pwquality.conf.d/50-vos.conf
  DESTINATION /etc/security/pwquality.conf.d/ COMPONENT data)
install(FILES data/etc/security/limits.d/90-vos.conf
  DESTINATION /etc/security/limits.d/ COMPONENT data)

ImageIncludeFile("data/pam.d/vitruvian-session" "/etc/pam.d")
ImageIncludeFile("data/pam.d/vitruvian-greeter" "/etc/pam.d")
install(FILES data/pam.d/vitruvian-auth DESTINATION /usr/share/vos/pam.d/ COMPONENT data)

install(FILES ${SYSTEMD_SERVICES} DESTINATION /etc/systemd/system/ COMPONENT data)

# Inert unless vitruvian.safemode is on the kernel cmdline.
install(FILES data/systemd/vos-safemode-logging.service DESTINATION /etc/systemd/system/ COMPONENT data)

# TTY-intermediate scaffolding — dormant unless enabled at runtime.
install(FILES data/systemd/vos-session.service       DESTINATION /usr/share/vos/systemd/ COMPONENT data)
install(FILES data/systemd/vos-policy_server.service DESTINATION /usr/share/vos/systemd/ COMPONENT data)
install(FILES data/profile.d/vos-session.sh          DESTINATION /usr/share/vos/profile.d/ COMPONENT data)
install(PROGRAMS data/system/boot/vos-session-boot DESTINATION /system/servers/)

install(FILES data/etc/systemd/journald.conf.d/vitruvian.conf DESTINATION /etc/systemd/journald.conf.d/ COMPONENT data)

install(FILES data/etc/ssh/sshd_config.d/10-vitruvian-paths.conf DESTINATION /etc/ssh/sshd_config.d/ COMPONENT data)

if(CMAKE_BUILD_TYPE STREQUAL "Debug")
  install(FILES data/systemd/vos-sshdebug.service DESTINATION /etc/systemd/system/ COMPONENT data)
endif()

# Read-only Linux befs driver; harmless if the kernel lacks the module.
install(FILES data/etc/modules-load.d/befs.conf DESTINATION /etc/modules-load.d/ COMPONENT data)

# DDC/CI monitor brightness needs /dev/i2c-* for the video group.
install(FILES data/etc/modules-load.d/i2c-dev.conf DESTINATION /etc/modules-load.d/ COMPONENT data)
install(FILES data/etc/udev/rules.d/60-vitruvian-i2c.rules DESTINATION /etc/udev/rules.d/ COMPONENT data)


# Boot scripts
ImageIncludeFile("data/system/boot/SetupEnvironment" "/system/boot")
ImageIncludeFile("data/system/boot/PostInstallScript" "/system/boot")
ImageIncludeFile("data/system/boot/RegisterAppTypes" "/system/boot")
ImageIncludeDir("data/system/boot/first_login" "/system/boot/")

# System settings
ImageIncludeFile("data/system/settings/fresh_install" "/system/settings")

# Data files
ImageIncludeDir("data/system/data/fortunes" "/system/data/")
ImageIncludeDir("data/system/data/opengl" "/system/data/")
install(DIRECTORY "data/system/data/terminal_themes/" DESTINATION "/system/data/Terminal/Themes" COMPONENT data)
ImageIncludeDir("data/system/data/network" "/system/data/")
ImageIncludeDir("data/system/data/licenses" "/system/data/")
ImageIncludeDir("data/system/data/fonts" "/system/data/")
# Small synthetic media files for testing MediaPlayer and MediaConverter.
ImageIncludeDir("data/system/data/samples" "/system/data/")
ImageIncludeDir("data/system/data/KeyboardLayouts" "/system/data/")
ImageIncludeDir("data/system/data/sounds" "/system/data/")
ImageIncludeDir("data/system/data/welcome" "/system/data/")

# NetPlus starter extensions ship as their own apt package, so the
# store can update them without an OS upgrade.
install(DIRECTORY "data/system/data/netplus/extensions"
	DESTINATION "/system/data/netplus"
	COMPONENT netplus-extensions)

install(FILES "data/artwork/V_OS logo.png" DESTINATION "/system/data/artwork" COMPONENT data)

# Profile, inputrc, and profile.d scripts for Terminal
ImageIncludeFile("data/etc/profile" "/system/settings/etc")
ImageIncludeFile("data/etc/inputrc" "/system/settings/etc")
ImageIncludeDir("data/etc/profile.d" "/system/data/")

# Skel: copied into each user's ~/config by useradd -m.
ImageIncludeFile("data/config/boot/UserBootscript" "/etc/skel/config/settings/boot")
ImageIncludeFile("data/config/boot/UserSetupEnvironment.sample" "/etc/skel/config/settings/boot")

install(DIRECTORY DESTINATION /etc/skel/config/settings/ssh
	DIRECTORY_PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE COMPONENT data)

# The first_login marker is written by /system/boot/first_login/* on first
# successful run. Do NOT ship it — that would signal "already provisioned".

# Deskbar menu entries descriptor file
ImageIncludeFile("src/data/deskbar/menu_entries" "/system/data/deskbar")

# Icons of the folders in the Deskbar menu, postinst stamps them.
install(DIRECTORY src/data/deskbar/icons DESTINATION /system/data/deskbar
	COMPONENT data)

# Tracker New Templates: shipped as templates_attrs.tar (see base.cmake)
# and extracted with xattrs in postinst. Plain install(DIRECTORY) loses
# the BEOS:TYPE attrs that Tracker's New submenu needs.

# User guide and welcome launcher scripts
ImageIncludeFile("data/bin/userguide" "/bin")
ImageIncludeFile("data/bin/welcome" "/bin")

# Build files
install(FILES data/develop/makefile-engine DESTINATION /system/develop/etc COMPONENT dev)
install(FILES data/develop/makefile-engine DESTINATION /etc COMPONENT dev)
install(FILES data/develop/vos.specs DESTINATION /etc COMPONENT dev)

# vos.pc is generated from vos.specs so both carry the same include list.
file(STRINGS ${CMAKE_CURRENT_SOURCE_DIR}/data/develop/vos.specs _VOS_SPECS)
list(JOIN _VOS_SPECS " " VOS_PC_CFLAGS)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/data/develop/vos.specs)
configure_file(${CMAKE_CURRENT_SOURCE_DIR}/data/develop/vos.pc.in ${CMAKE_BINARY_DIR}/vos.pc @ONLY)
install(FILES ${CMAKE_BINARY_DIR}/vos.pc
	DESTINATION /usr/share/pkgconfig COMPONENT dev)
install(FILES
	data/develop/linkcompat/libbnetapi.so
	data/develop/linkcompat/libcolumnlistview.so
	data/develop/linkcompat/libdebug.so
	data/develop/linkcompat/libmedia.so
	data/develop/linkcompat/libnetservices.so
	data/develop/linkcompat/libnetwork.so
	DESTINATION /usr/lib COMPONENT dev)

# Example restricted-session profile for junovm (juno argument file).
install(FILES data/juno/profiles/restricted.args
  DESTINATION /system/data/juno/profiles/ COMPONENT data)
