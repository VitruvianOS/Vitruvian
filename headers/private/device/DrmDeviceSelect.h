/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 *
 * Shared DRM card selection for janus_session and app_server.
 */
#ifndef _DRM_DEVICE_SELECT_H_
#define _DRM_DEVICE_SELECT_H_

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <libseat.h>
#include <xf86drm.h>
#include <xf86drmMode.h>


// True if this DRM fd has any connector, i.e. can drive a display at all;
// render-only GPUs (e.g. the Raspberry Pi's v3d next to vc4) have none.
static inline bool
drm_card_has_connectors(int fd)
{
	drmModeRes* res = drmModeGetResources(fd);
	if (res == NULL)
		return false;
	bool has = res->count_connectors > 0;
	drmModeFreeResources(res);
	return has;
}


static inline bool
drm_connector_is_internal(uint32_t type)
{
	return type == DRM_MODE_CONNECTOR_LVDS
		|| type == DRM_MODE_CONNECTOR_eDP
		|| type == DRM_MODE_CONNECTOR_DSI;
}


// True if any connector on this DRM fd is currently connected.
static inline bool
drm_card_has_connected_connector(int fd)
{
	drmModeRes* res = drmModeGetResources(fd);
	if (res == NULL)
		return false;

	bool connected = false;
	for (int i = 0; i < res->count_connectors; i++) {
		drmModeConnector* conn = drmModeGetConnector(fd,
			res->connectors[i]);
		if (conn == NULL)
			continue;
		if (conn->connection == DRM_MODE_CONNECTED) {
			connected = true;
			drmModeFreeConnector(conn);
			break;
		}
		drmModeFreeConnector(conn);
	}

	drmModeFreeResources(res);
	return connected;
}


// True if this card exposes an internal panel connector (eDP/LVDS/DSI).
static inline bool
drm_card_has_internal_connector(int fd)
{
	drmModeRes* res = drmModeGetResources(fd);
	if (res == NULL)
		return false;

	bool internal = false;
	for (int i = 0; i < res->count_connectors; i++) {
		drmModeConnector* conn = drmModeGetConnector(fd,
			res->connectors[i]);
		if (conn == NULL)
			continue;
		if (drm_connector_is_internal(conn->connector_type)) {
			internal = true;
			drmModeFreeConnector(conn);
			break;
		}
		drmModeFreeConnector(conn);
	}

	drmModeFreeResources(res);
	return internal;
}


// True for a DRM driver that only wraps the firmware framebuffer
// (simpledrm/efidrm); a real KMS driver may still be probing.
static inline bool
drm_driver_is_firmware(const char* name)
{
	if (name == NULL)
		return false;
	return strcmp(name, "simple-framebuffer") == 0
		|| strcmp(name, "simpledrm") == 0
		|| strcmp(name, "efi-framebuffer") == 0
		|| strcmp(name, "efidrm") == 0;
}


// True if cardN is only the firmware framebuffer, not a GPU driver.
static inline bool
drm_card_is_firmware(int index)
{
	char path[64];
	snprintf(path, sizeof(path),
		"/sys/class/drm/card%d/device/driver", index);

	char target[256];
	ssize_t n = readlink(path, target, sizeof(target) - 1);
	if (n <= 0)
		return false;
	target[n] = '\0';

	const char* name = strrchr(target, '/');
	return drm_driver_is_firmware(name != NULL ? name + 1 : target);
}


// True if the firmware marked this card as the boot display.
static inline bool
drm_card_is_boot_vga(int index)
{
	char path[64];
	snprintf(path, sizeof(path),
		"/sys/class/drm/card%d/device/boot_vga", index);

	int fd = open(path, O_RDONLY);
	if (fd < 0)
		return false;

	char buf[4];
	ssize_t n = read(fd, buf, sizeof(buf) - 1);
	close(fd);
	if (n <= 0)
		return false;
	buf[n] = '\0';

	return atoi(buf) == 1;
}


// Rank a card for driving the session. Chromebooks expose the firmware
// framebuffer (simpledrm) as connected next to the real GPU; binding the
// session to that card loses amdgpu_bl0 and leaves the panel dark.
static inline int
drm_card_display_rank(bool connected, bool hasConnectors, bool hasInternal,
	bool bootVga)
{
	if (bootVga && hasInternal)
		return 4;
	if (connected && hasInternal)
		return 3;
	if (connected && hasConnectors)
		return 2;
	if (bootVga && hasConnectors)
		return 1;
	if (hasConnectors)
		return 0;
	return -1;
}


// A card beside the chosen one with connectors, monitor or not; its outputs
// join the desktop, now or when one is plugged in.
struct drm_extra_card {
	int deviceId;
	int fd;
	int cardIndex;
};

#define DRM_MAX_EXTRA_CARDS 3


// Open every /dev/dri/cardN on seat, keep the one that drives a display and close the rest.
// With extras, the other cards that have connectors stay open too.
// Returns false if nothing opened, leaving the out-params as -1/NULL.
static inline bool
drm_select_seat_device(struct libseat* seat, int& deviceId, int& fd,
	int& cardIndex, const char*& why, struct drm_extra_card* extras = NULL,
	int* extraCount = NULL)
{
	if (extraCount != NULL)
		*extraCount = 0;
	// Optimus laptops expose the NVIDIA card first with no panel, and a Raspberry Pi exposes render-only v3d
	// next to vc4. Prefer a card that owns an internal panel, then one with a
	// connected display, then boot_vga, then the first.
	char path[64];
	int ids[10];
	int fds[10];
	int indexes[10];
	bool connected[10];
	bool hasConnectors[10];
	bool hasInternal[10];
	bool bootVga[10];
	int n = 0;

	for (int i = 0; i <= 9; i++) {
		// Firmware cards (simpledrm/efidrm) vanish when the real driver
		// takes over; opening one strands the session on fbdev.
		if (drm_card_is_firmware(i))
			continue;

		snprintf(path, sizeof(path), "/dev/dri/card%d", i);
		if (access(path, F_OK) != 0)
			continue;
		int cardFd = -1;
		int id = libseat_open_device(seat, path, &cardFd);
		if (id < 0 || cardFd < 0)
			continue;

		ids[n] = id;
		fds[n] = cardFd;
		indexes[n] = i;
		connected[n] = drm_card_has_connected_connector(cardFd);
		hasConnectors[n] = drm_card_has_connectors(cardFd);
		hasInternal[n] = drm_card_has_internal_connector(cardFd);
		bootVga[n] = drm_card_is_boot_vga(i);
		n++;
	}

	if (n == 0) {
		deviceId = -1;
		fd = -1;
		cardIndex = -1;
		why = NULL;
		return false;
	}

	int pick = 0;
	for (int j = 1; j < n; j++) {
		int rankJ = drm_card_display_rank(connected[j], hasConnectors[j],
			hasInternal[j], bootVga[j]);
		int rankPick = drm_card_display_rank(connected[pick],
			hasConnectors[pick], hasInternal[pick], bootVga[pick]);
		if (rankJ > rankPick
				|| (rankJ == rankPick && bootVga[j]
					&& !bootVga[pick]))
			pick = j;
	}

	for (int j = 0; j < n; j++) {
		fprintf(stderr, "drm: card%d: %s, %sconnector%s, boot_vga=%d%s\n",
			indexes[j], connected[j] ? "connected" : "nothing connected",
			hasInternal[j] ? "internal panel, " : "",
			hasConnectors[j] ? "s" : " none", bootVga[j] ? 1 : 0,
			j == pick ? " [chosen]" : (hasConnectors[j] ? " [skipped]"
				: " [skipped, no outputs]"));
	}

	for (int j = 0; j < n; j++) {
		if (j == pick)
			continue;

		if (extras != NULL && extraCount != NULL && hasConnectors[j]
				&& *extraCount < DRM_MAX_EXTRA_CARDS) {
			fprintf(stderr, "drm: outputs on card%d join those of card%d\n",
				indexes[j], indexes[pick]);
			extras[*extraCount].deviceId = ids[j];
			extras[*extraCount].fd = fds[j];
			extras[*extraCount].cardIndex = indexes[j];
			(*extraCount)++;
			continue;
		}

		if (connected[j]) {
			fprintf(stderr, "drm: outputs on card%d are not used, the "
				"session uses card%d\n", indexes[j], indexes[pick]);
		}
		libseat_close_device(seat, ids[j]);
	}

	deviceId = ids[pick];
	fd = fds[pick];
	cardIndex = indexes[pick];
	if (bootVga[pick] && hasInternal[pick]) {
		why = "boot_vga internal panel";
	} else if (connected[pick] && hasInternal[pick]) {
		why = bootVga[pick] ? "connected internal panel, boot_vga"
			: "connected internal panel";
	} else if (connected[pick]) {
		why = bootVga[pick] ? "connected connector, boot_vga"
			: "connected connector";
	} else if (hasInternal[pick])
		why = "internal panel connector, none connected";
	else if (bootVga[pick] && hasConnectors[pick])
		why = "boot_vga can drive a display";
	else if (hasConnectors[pick])
		why = "can drive a display, none connected";
	else
		why = "first device that opens";
	return true;
}


#endif // _DRM_DEVICE_SELECT_H_
