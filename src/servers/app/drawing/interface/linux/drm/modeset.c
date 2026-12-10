/*
 * modeset - DRM Modesetting Example
 *
 * Copyright (?), David Rheinsberg <david.rheinsberg@gmail.com>
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the GPL License.
 */

/*
 * DRM Modesetting Howto
 * This document describes the DRM modesetting API. Before we can use the DRM
 * API, we have to include xf86drm.h and xf86drmMode.h. Both are provided by
 * libdrm which every major distribution ships by default. It has no other
 * dependencies and is pretty small.
 *
 * Please ignore all forward-declarations of functions which are used later. I
 * reordered the functions so you can read this document from top to bottom. If
 * you reimplement it, you would probably reorder the functions to avoid all the
 * nasty forward declarations.
 *
 * For easier reading, we ignore all memory-allocation errors of malloc() and
 * friends here. However, we try to correctly handle all other kinds of errors
 * that may occur.
 *
 * All functions and global variables are prefixed with "modeset_*" in this
 * file. So it should be clear whether a function is a local helper or if it is
 * provided by some external library.
 */

#include "modeset.h"
#include "DrmCompat.h"

#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <xf86drm.h>
#include <xf86drmMode.h>
#include <drm/drm_fourcc.h>

#ifdef HAVE_GBM
#include <gbm.h>
#endif

/* Matches virtio_gpu's own no-EDID default (XRES_DEF/YRES_DEF). */
#define MODESET_FALLBACK_MIN_W	1024
#define MODESET_FALLBACK_MIN_H	768

/*struct modeset_dev;
static int modeset_find_crtc(int fd, drmModeRes *res, drmModeConnector *conn,
			     struct modeset_dev *dev);
static int modeset_create_fb(int fd, struct modeset_dev *dev);
static int modeset_setup_dev(int fd, drmModeRes *res, drmModeConnector *conn,
			     struct modeset_dev *dev);
static int modeset_open(int *out, const char *node);
static int modeset_prepare(int fd);
static void modeset_draw(void);
static void modeset_cleanup(int fd);
*/

struct modeset_dev *modeset_list = NULL;

/* The first fd given owns modeset_list; the cards beside it keep a list
 * each, as connector and CRTC ids repeat from card to card. */
static int sPrimaryFd = -1;
static struct { int used; int fd; struct modeset_dev* head; } sCards[4];

static struct modeset_dev**
list_for(int fd)
{
	int i;
	if (sPrimaryFd < 0 || fd == sPrimaryFd) {
		sPrimaryFd = fd;
		return &modeset_list;
	}
	for (i = 0; i < 4; i++) {
		if (sCards[i].used && sCards[i].fd == fd)
			return &sCards[i].head;
	}
	for (i = 0; i < 4; i++) {
		if (!sCards[i].used) {
			sCards[i].used = 1;
			sCards[i].fd = fd;
			sCards[i].head = NULL;
			return &sCards[i].head;
		}
	}
	return &modeset_list;
}

struct modeset_dev* get_dev_for(int fd)
{
	int i;
	if (fd == sPrimaryFd)
		return modeset_list;
	for (i = 0; i < 4; i++) {
		if (sCards[i].used && sCards[i].fd == fd)
			return sCards[i].head;
	}
	return NULL;
}

struct modeset_dev* get_dev() {
	return modeset_list;
}

/*
 * When the linux kernel detects a graphics-card on your machine, it loads the
 * correct device driver (located in kernel-tree at ./drivers/gpu/drm/<xy>) and
 * provides two character-devices to control it. Udev (or whatever hotplugging
 * application you use) will create them as:
 *     /dev/dri/card0
 *     /dev/dri/controlID64
 * We only need the first one. You can hard-code this path into your application
 * like we do here, but it is recommended to use libudev with real hotplugging
 * and multi-seat support. However, this is beyond the scope of this document.
 * Also note that if you have multiple graphics-cards, there may also be
 * /dev/dri/card1, /dev/dri/card2, ...
 *
 * We simply use /dev/dri/card0 here but the user can specify another path on
 * the command line.
 *
 * modeset_open(out, node): This small helper function opens the DRM device
 * which is given as @node. The new fd is stored in @out on success. On failure,
 * a negative error code is returned.
 * After opening the file, we also check for the DRM_CAP_DUMB_BUFFER capability.
 * If the driver supports this capability, we can create simple memory-mapped
 * buffers without any driver-dependent code. As we want to avoid any radeon,
 * nvidia, intel, etc. specific code, we depend on DUMB_BUFFERs here.
 */


int modeset_open(int *out, const char *node)
{
	int fd, ret;
	uint64_t has_dumb;

	fd = open(node, O_RDWR | O_CLOEXEC);
	if (fd < 0) {
		ret = -errno;
		fprintf(stderr, "cannot open '%s': %m\n", node);
		return ret;
	}

	if (drmGetCap(fd, DRM_CAP_DUMB_BUFFER, &has_dumb) < 0 ||
	    !has_dumb) {
		fprintf(stderr, "drm device '%s' does not support dumb buffers\n",
			node);
		close(fd);
		return -EOPNOTSUPP;
	}

	*out = fd;
	return 0;
}

/*
 * As a next step we need to find our available display devices. libdrm provides
 * a drmModeRes structure that contains all the needed information. We can
 * retrieve it via drmModeGetResources(fd) and free it via
 * drmModeFreeResources(res) again.
 *
 * A physical connector on your graphics card is called a "connector". You can
 * plug a monitor into it and control what is displayed. We are definitely
 * interested in what connectors are currently used, so we simply iterate
 * through the list of connectors and try to display a test-picture on each
 * available monitor.
 * However, this isn't as easy as it sounds. First, we need to check whether the
 * connector is actually used (a monitor is plugged in and turned on). Then we
 * need to find a CRTC that can control this connector. CRTCs are described
 * later on. After that we create a framebuffer object. If we have all this, we
 * can mmap() the framebuffer and draw a test-picture into it. Then we can tell
 * the DRM device to show the framebuffer on the given CRTC with the selected
 * connector.
 *
 * As we want to draw moving pictures on the framebuffer, we actually have to
 * remember all these settings. Therefore, we create one "struct modeset_dev"
 * object for each connector+crtc+framebuffer pair that we successfully
 * initialized and push it into the global device-list.
 *
 * Each field of this structure is described when it is first used. But as a
 * summary:
 * "struct modeset_dev" contains: {
 *  - @next: points to the next device in the single-linked list
 *
 *  - @width: width of our buffer object
 *  - @height: height of our buffer object
 *  - @stride: stride value of our buffer object
 *  - @size: size of the memory mapped buffer
 *  - @handle: a DRM handle to the buffer object that we can draw into
 *  - @map: pointer to the memory mapped buffer
 *
 *  - @mode: the display mode that we want to use
 *  - @fb: a framebuffer handle with our buffer object as scanout buffer
 *  - @conn: the connector ID that we want to use with this buffer
 *  - @crtc: the crtc ID that we want to use with this connector
 *  - @saved_crtc: the configuration of the crtc before we changed it. We use it
 *                 so we can restore the same mode when we exit.
 * }
 */

/*
 * So as next step we need to actually prepare all connectors that we find. We
 * do this in this little helper function:
 *
 * modeset_prepare(fd): This helper function takes the DRM fd as argument and
 * then simply retrieves the resource-info from the device. It then iterates
 * through all connectors and calls other helper functions to initialize this
 * connector (described later on).
 * If the initialization was successful, we simply add this object as new device
 * into the global modeset device list.
 *
 * The resource-structure contains a list of all connector-IDs. We use the
 * helper function drmModeGetConnector() to retrieve more information on each
 * connector. After we are done with it, we free it again with
 * drmModeFreeConnector().
 * Our helper modeset_setup_dev() returns -ENOENT if the connector is currently
 * unused and no monitor is plugged in. So we can ignore this connector.
 */


int modeset_prepare(int fd)
{
	drmModeRes *res;
	drmModeConnector *conn;
	int i;
	struct modeset_dev *dev;
	int ret;

	/* a card without a monitor still gets its list */
	list_for(fd);

	/* retrieve resources */
	res = drmModeGetResources(fd);
	if (!res) {
		fprintf(stderr, "cannot retrieve DRM resources (%d): %m\n",
			errno);
		return -errno;
	}

	/* iterate all connectors */
	for (i = 0; i < res->count_connectors; ++i) {
		/* get information for each connector */
		conn = drmModeGetConnector(fd, res->connectors[i]);
		if (!conn) {
			fprintf(stderr, "cannot retrieve DRM connector %u:%u (%d): %m\n",
				i, res->connectors[i], errno);
			continue;
		}

		/* create a device structure */
		dev = malloc(sizeof(*dev));
		memset(dev, 0, sizeof(*dev));
		dev->conn = conn->connector_id;

		/* call helper function to prepare this connector */
		ret = modeset_setup_dev(fd, res, conn, dev);
		if (ret) {
			if (ret != -ENOENT) {
				errno = -ret;
				fprintf(stderr, "cannot setup device for connector %u:%u (%d): %m\n",
					i, res->connectors[i], errno);
			}
			free(dev->scanout_mods);
			free(dev);
			drmModeFreeConnector(conn);
			continue;
		}

		/* free connector data and link device into global list */
		drmModeFreeConnector(conn);
		dev->next = *list_for(fd);
		*list_for(fd) = dev;
	}

	/* free resources again */
	drmModeFreeResources(res);
	return 0;
}


/* True if the connector's "EDID" property blob is non-empty; some
 * drivers set PREFERRED on a synthetic mode even without one. */
static bool
modeset_conn_has_edid(int fd, drmModeConnector *conn)
{
	drmModeObjectProperties *props = drmModeObjectGetProperties(fd,
		conn->connector_id, DRM_MODE_OBJECT_CONNECTOR);
	if (props == NULL)
		return false;

	bool has_edid = false;
	for (uint32_t i = 0; i < props->count_props; i++) {
		drmModePropertyRes *prop = drmModeGetProperty(fd, props->props[i]);
		if (prop == NULL)
			continue;

		if (strcmp(prop->name, "EDID") == 0
				&& (prop->flags & DRM_MODE_PROP_BLOB)) {
			drmModePropertyBlobRes *blob =
				drmModeGetPropertyBlob(fd, props->prop_values[i]);
			has_edid = (blob != NULL && blob->length > 0);
			if (blob != NULL)
				drmModeFreePropertyBlob(blob);
			drmModeFreeProperty(prop);
			break;
		}
		drmModeFreeProperty(prop);
	}

	drmModeFreeObjectProperties(props);
	return has_edid;
}


/*
 * Now we dig deeper into setting up a single connector. As described earlier,
 * we need to check several things first:
 *   * If the connector is currently unused, that is, no monitor is plugged in,
 *     then we can ignore it.
 *   * We have to find a suitable resolution and refresh-rate. All this is
 *     available in drmModeModeInfo structures saved for each crtc. We simply
 *     use the first mode that is available. This is always the mode with the
 *     highest resolution.
 *     A more sophisticated mode-selection should be done in real applications,
 *     though.
 *   * Then we need to find an CRTC that can drive this connector. A CRTC is an
 *     internal resource of each graphics-card. The number of CRTCs controls how
 *     many connectors can be controlled indepedently. That is, a graphics-cards
 *     may have more connectors than CRTCs, which means, not all monitors can be
 *     controlled independently.
 *     There is actually the possibility to control multiple connectors via a
 *     single CRTC if the monitors should display the same content. However, we
 *     do not make use of this here.
 *     So think of connectors as pipelines to the connected monitors and the
 *     CRTCs are the controllers that manage which data goes to which pipeline.
 *     If there are more pipelines than CRTCs, then we cannot control all of
 *     them at the same time.
 *   * We need to create a framebuffer for this connector. A framebuffer is a
 *     memory buffer that we can write XRGB32 data into. So we use this to
 *     render our graphics and then the CRTC can scan-out this data from the
 *     framebuffer onto the monitor.
 */

/* CVT 1.2 timing, normal blanking, 60 Hz, no margins or interlace. */
static void
modeset_cvt_mode(drmModeModeInfo *m, int hdisplay, int vdisplay)
{
	const double kRate = 60.0;
	const int kMinVPorch = 3;
	const double kMinVsyncBp = 550.0;
	const double kC = 30.0, kM = 300.0;
	int vsync;
	const int width = hdisplay;

	/* Timings use the 8-aligned width; the visible width stays exact. */
	hdisplay -= hdisplay % 8;
	if (vdisplay * 4 / 3 == hdisplay)
		vsync = 4;
	else if (vdisplay * 16 / 9 == hdisplay)
		vsync = 5;
	else if (vdisplay * 16 / 10 == hdisplay)
		vsync = 6;
	else if (vdisplay * 5 / 4 == hdisplay || vdisplay * 15 / 9 == hdisplay)
		vsync = 7;
	else
		vsync = 10;

	double hperiod = (1000000.0 / kRate - kMinVsyncBp)
		/ (vdisplay + kMinVPorch);
	int vsyncBp = (int)(kMinVsyncBp / hperiod) + 1;
	if (vsyncBp < vsync + kMinVPorch)
		vsyncBp = vsync + kMinVPorch;
	int vtotal = vdisplay + vsyncBp + kMinVPorch;

	double duty = kC - kM * hperiod / 1000.0;
	if (duty < 20.0)
		duty = 20.0;
	int hblank = (int)(hdisplay * duty / (100.0 - duty) / 16.0) * 16;
	int htotal = hdisplay + hblank;
	int hsync = (int)(htotal * 8 / 100 / 8) * 8;
	int hfront = hblank / 2 - hsync;

	memset(m, 0, sizeof(*m));
	m->clock = (uint32_t)(htotal / hperiod * 1000.0) / 250 * 250;
	m->hdisplay = width;
	m->hsync_start = hdisplay + hfront;
	m->hsync_end = m->hsync_start + hsync;
	m->htotal = htotal;
	m->vdisplay = vdisplay;
	m->vsync_start = vdisplay + kMinVPorch;
	m->vsync_end = m->vsync_start + vsync;
	m->vtotal = vtotal;
	m->vrefresh = (uint32_t)(m->clock * 1000.0 / ((double)htotal * vtotal)
		+ 0.5);
	m->flags = DRM_MODE_FLAG_NHSYNC | DRM_MODE_FLAG_PVSYNC;
	m->type = MODESET_TYPE_SYNTH;
	snprintf(m->name, sizeof(m->name), "%dx%d", width, vdisplay);
}


int
modeset_synth_modes(int fd, drmModeConnector *conn, drmModeModeInfo *out,
	int max)
{
	static const struct { int w, h; } kSizes[] = {
		{ 1280, 1024 }, { 1280, 800 }, { 1366, 768 }, { 1440, 900 },
		{ 1600, 900 }, { 1680, 1050 }, { 1920, 1080 }
	};

	if (conn->connection != DRM_MODE_CONNECTED || conn->count_modes == 0
			|| modeset_conn_has_edid(fd, conn))
		return 0;

	int count = 0;
	for (size_t i = 0; i < sizeof(kSizes) / sizeof(kSizes[0]) && count < max;
			i++) {
		bool present = false;
		for (int j = 0; j < conn->count_modes; j++) {
			if (conn->modes[j].hdisplay == kSizes[i].w
					&& conn->modes[j].vdisplay == kSizes[i].h)
				present = true;
		}
		if (!present)
			modeset_cvt_mode(&out[count++], kSizes[i].w, kSizes[i].h);
	}
	return count;
}


static uint32_t
modeset_find_prop(int fd, uint32_t object, uint32_t type, const char *name)
{
	uint32_t id = 0;
	drmModeObjectProperties *props = drmModeObjectGetProperties(fd, object,
		type);
	if (props == NULL)
		return 0;
	for (uint32_t i = 0; i < props->count_props && id == 0; i++) {
		drmModePropertyRes *prop = drmModeGetProperty(fd, props->props[i]);
		if (prop == NULL)
			continue;
		if (strcmp(prop->name, name) == 0)
			id = prop->prop_id;
		drmModeFreeProperty(prop);
	}
	drmModeFreeObjectProperties(props);
	return id;
}


static void
modeset_test_detach_planes(int fd, drmModeAtomicReq *req, uint32_t crtc)
{
	drmModePlaneRes *res = drmModeGetPlaneResources(fd);
	if (res == NULL)
		return;
	for (uint32_t i = 0; i < res->count_planes; i++) {
		uint32_t id = res->planes[i];
		drmModePlane *plane = drmModeGetPlane(fd, id);
		if (plane == NULL)
			continue;
		if (plane->crtc_id == crtc) {
			uint32_t fb = modeset_find_prop(fd, id, DRM_MODE_OBJECT_PLANE,
				"FB_ID");
			uint32_t pc = modeset_find_prop(fd, id, DRM_MODE_OBJECT_PLANE,
				"CRTC_ID");
			if (fb && pc) {
				drmModeAtomicAddProperty(req, id, fb, 0);
				drmModeAtomicAddProperty(req, id, pc, 0);
			}
		}
		drmModeFreePlane(plane);
	}
	drmModeFreePlaneResources(res);
}


int
modeset_test_mode(int fd, uint32_t connector, uint32_t crtc,
	const drmModeModeInfo *mode)
{
	if (drmSetClientCap(fd, DRM_CLIENT_CAP_ATOMIC, 1) != 0)
		return 0;

	uint32_t connCrtc = modeset_find_prop(fd, connector,
		DRM_MODE_OBJECT_CONNECTOR, "CRTC_ID");
	uint32_t active = modeset_find_prop(fd, crtc, DRM_MODE_OBJECT_CRTC,
		"ACTIVE");
	uint32_t modeId = modeset_find_prop(fd, crtc, DRM_MODE_OBJECT_CRTC,
		"MODE_ID");
	if (!connCrtc || !active || !modeId)
		return 0;

	uint32_t blob = 0;
	if (drmModeCreatePropertyBlob(fd, mode, sizeof(*mode), &blob) != 0)
		return 0;

	int ret = -ENOMEM;
	drmModeAtomicReq *req = drmModeAtomicAlloc();
	if (req != NULL) {
		drmModeAtomicAddProperty(req, connector, connCrtc, crtc);
		drmModeAtomicAddProperty(req, crtc, active, 1);
		drmModeAtomicAddProperty(req, crtc, modeId, blob);
		/* Older Intel needs the primary to cover the CRTC: test planeless. */
		modeset_test_detach_planes(fd, req, crtc);
		ret = drmModeAtomicCommit(fd, req, DRM_MODE_ATOMIC_TEST_ONLY
			| DRM_MODE_ATOMIC_ALLOW_MODESET, NULL);
		drmModeAtomicFree(req);
	}
	drmModeDestroyPropertyBlob(fd, blob);
	return ret;
}



/* True when the pick for this connector differs from the one last logged. */
static bool
modeset_pick_changed(uint32_t connector, int w, int h, int count)
{
	static struct { uint32_t conn; int w, h, count; } sSeen[8];
	static int sUsed;

	for (int i = 0; i < sUsed; i++) {
		if (sSeen[i].conn != connector)
			continue;
		if (sSeen[i].w == w && sSeen[i].h == h && sSeen[i].count == count)
			return false;
		sSeen[i].w = w;
		sSeen[i].h = h;
		sSeen[i].count = count;
		return true;
	}
	if (sUsed < 8) {
		sSeen[sUsed].conn = connector;
		sSeen[sUsed].w = w;
		sSeen[sUsed].h = h;
		sSeen[sUsed].count = count;
		sUsed++;
	}
	return true;
}


/* Mode policy shared by modeset_setup_dev() and GetPreferredMode(). The
 * floor/ladder below only applies without EDID, since an EDID-less output
 * leads with a bogus small mode. Returns NULL if conn->count_modes is 0. */
const drmModeModeInfo*
modeset_pick_mode(int fd, drmModeConnector *conn)
{
	if (conn->count_modes == 0)
		return NULL;

	/* A video= mode from the kernel command line is the user's choice; without
	 * an EDID the probe helper marks 1024x768 PREFERRED next to it. */
	for (int i = 0; i < conn->count_modes; i++) {
		if (conn->modes[i].type & DRM_MODE_TYPE_USERDEF)
			return &conn->modes[i];
	}

	drmModeModeInfo* preferred = NULL;
	for (int i = 0; i < conn->count_modes; i++) {
		if (conn->modes[i].type & DRM_MODE_TYPE_PREFERRED) {
			preferred = &conn->modes[i];
			break;
		}
	}

	/* Without an EDID, a driver's no-info minimum (e.g. virtio-gpu's
	 * 640x480) can masquerade as PREFERRED; require it clear the floor. */
	drmModeModeInfo* picked = NULL;
	if (preferred != NULL
			&& (modeset_conn_has_edid(fd, conn)
				|| (preferred->hdisplay >= MODESET_FALLBACK_MIN_W
					&& preferred->vdisplay >= MODESET_FALLBACK_MIN_H)))
		picked = preferred;

	/* Skip the current CRTC mode too; take the smallest above the floor,
	 * not the largest, which may be a synthetic ceiling. */
	if (picked == NULL) {
		for (int i = 0; i < conn->count_modes; i++) {
			uint32_t w = conn->modes[i].hdisplay;
			uint32_t h = conn->modes[i].vdisplay;
			if (w < MODESET_FALLBACK_MIN_W || h < MODESET_FALLBACK_MIN_H)
				continue;
			if (picked == NULL
					|| w * h < (uint32_t)picked->hdisplay * picked->vdisplay)
				picked = &conn->modes[i];
		}
		/* Nothing clears the floor. Rather than accept whatever the
		 * driver leads with, which is 640x480 on a mode list with no
		 * display behind it, step down the standard sizes and take the
		 * largest one actually offered. Anything at or above the floor
		 * was already handled by the loop above. */
		if (picked == NULL) {
			static const struct { uint32_t w, h; } kLadder[] = {
				{ 800, 600 }, { 640, 480 }
			};

			for (size_t l = 0;
					l < sizeof(kLadder) / sizeof(kLadder[0]) && picked == NULL;
					l++) {
				for (int i = 0; i < conn->count_modes; i++) {
					if (conn->modes[i].hdisplay == kLadder[l].w
							&& conn->modes[i].vdisplay == kLadder[l].h) {
						picked = &conn->modes[i];
						break;
					}
				}
			}

			if (picked != NULL) {
				fprintf(stderr, "no mode clears %dx%d; stepped down to "
					"%ux%u of %d modes\n", MODESET_FALLBACK_MIN_W,
					MODESET_FALLBACK_MIN_H, picked->hdisplay,
					picked->vdisplay, conn->count_modes);
			}
		}

		if (picked == NULL) {
			/* Not even the ladder matched, so a small panel is simply
			 * small and its own preference is the best guess. */
			picked = preferred != NULL ? preferred : &conn->modes[0];
			fprintf(stderr, "no mode clears %dx%d; kept the %s of %d\n",
				MODESET_FALLBACK_MIN_W, MODESET_FALLBACK_MIN_H,
				preferred != NULL ? "preferred" : "first",
				conn->count_modes);
		} else if (picked->hdisplay >= MODESET_FALLBACK_MIN_W
				&& picked->vdisplay >= MODESET_FALLBACK_MIN_H) {
			if (modeset_pick_changed(conn->connector_id, picked->hdisplay,
					picked->vdisplay, conn->count_modes)) {
				fprintf(stderr, "untrusted mode list; picked smallest "
					"above %dx%d of %d modes\n", MODESET_FALLBACK_MIN_W,
					MODESET_FALLBACK_MIN_H, conn->count_modes);
			}
		}
	}

	return picked;
}


int modeset_setup_dev(int fd, drmModeRes *res, drmModeConnector *conn,
			     struct modeset_dev *dev)
{
	int ret;

	if (conn->connection != DRM_MODE_CONNECTED) {
		fprintf(stderr, "ignoring unused connector %u\n",
			conn->connector_id);
		return -ENOENT;
	}

	if (conn->count_modes == 0) {
		fprintf(stderr, "no valid mode for connector %u\n",
			conn->connector_id);
		return -EFAULT;
	}

	for (int i = 0; i < conn->count_modes; i++) {
		fprintf(stderr, "mode %ux%u%s%s\n",
			conn->modes[i].hdisplay, conn->modes[i].vdisplay,
			(conn->modes[i].type & DRM_MODE_TYPE_PREFERRED)
				? " [preferred]" : "",
			(conn->modes[i].type & DRM_MODE_TYPE_USERDEF)
				? " [cmdline]" : "");
	}

	const drmModeModeInfo* picked = modeset_pick_mode(fd, conn);
	if (picked == NULL) {
		fprintf(stderr, "no usable mode for connector %u\n",
			conn->connector_id);
		return -EFAULT;
	}

	memcpy(&dev->mode, picked, sizeof(dev->mode));
	dev->width  = picked->hdisplay;
	dev->height = picked->vdisplay;
	fprintf(stderr, "mode for connector %u is %ux%u\n",
		conn->connector_id, dev->width, dev->height);

	/* find a crtc for this connector */
	ret = modeset_find_crtc(fd, res, conn, dev);
	if (ret) {
		fprintf(stderr, "no valid crtc for connector %u\n",
			conn->connector_id);
		return ret;
	}

	/* create a framebuffer for this CRTC */
	ret = modeset_create_fb(fd, dev);
	if (ret) {
		fprintf(stderr, "cannot create framebuffer for connector %u\n",
			conn->connector_id);
		return ret;
	}

	return 0;
}

/*
 * modeset_find_crtc(fd, res, conn, dev): This small helper tries to find a
 * suitable CRTC for the given connector. We have actually have to introduce one
 * more DRM object to make this more clear: Encoders.
 * Encoders help the CRTC to convert data from a framebuffer into the right
 * format that can be used for the chosen connector. We do not have to
 * understand any more of these conversions to make use of it. However, you must
 * know that each connector has a limited list of encoders that it can use. And
 * each encoder can only work with a limited list of CRTCs. So what we do is
 * trying each encoder that is available and looking for a CRTC that this
 * encoder can work with. If we find the first working combination, we are happy
 * and write it into the @dev structure.
 * But before iterating all available encoders, we first try the currently
 * active encoder+crtc on a connector to avoid a full modeset.
 *
 * However, before we can use a CRTC we must make sure that no other device,
 * that we setup previously, is already using this CRTC. Remember, we can only
 * drive one connector per CRTC! So we simply iterate through the "modeset_list"
 * of previously setup devices and check that this CRTC wasn't used before.
 * Otherwise, we continue with the next CRTC/Encoder combination.
 */

int modeset_find_crtc(int fd, drmModeRes *res, drmModeConnector *conn,
			     struct modeset_dev *dev)
{
	drmModeEncoder *enc;
	int i, j;
	uint32_t crtc;
	struct modeset_dev *iter;

	/* first try the currently conected encoder+crtc */
	if (conn->encoder_id)
		enc = drmModeGetEncoder(fd, conn->encoder_id);
	else
		enc = NULL;

	if (enc) {
		if (enc->crtc_id) {
			crtc = enc->crtc_id;
			for (iter = *list_for(fd); iter; iter = iter->next) {
				if (iter->crtc == crtc) {
					crtc = 0;
					break;
				}
			}

			if (crtc != 0) {
				drmModeFreeEncoder(enc);
				dev->crtc = crtc;
				return 0;
			}
		}

		drmModeFreeEncoder(enc);
	}

	/* If the connector is not currently bound to an encoder or if the
	 * encoder+crtc is already used by another connector (actually unlikely
	 * but lets be safe), iterate all other available encoders to find a
	 * matching CRTC. */
	for (i = 0; i < conn->count_encoders; ++i) {
		enc = drmModeGetEncoder(fd, conn->encoders[i]);
		if (!enc) {
			fprintf(stderr, "cannot retrieve encoder %u:%u (%d): %m\n",
				i, conn->encoders[i], errno);
			continue;
		}

		/* iterate all global CRTCs */
		for (j = 0; j < res->count_crtcs; ++j) {
			/* check whether this CRTC works with the encoder */
			if (!(enc->possible_crtcs & (1 << j)))
				continue;

			/* check that no other device already uses this CRTC */
			crtc = res->crtcs[j];
			for (iter = *list_for(fd); iter; iter = iter->next) {
				if (iter->crtc == crtc) {
					crtc = 0;
					break;
				}
			}

			/* we have found a CRTC, so save it and return */
			if (crtc != 0) {
				drmModeFreeEncoder(enc);
				dev->crtc = crtc;
				return 0;
			}
		}

		drmModeFreeEncoder(enc);
	}

	fprintf(stderr, "cannot find suitable CRTC for connector %u\n",
		conn->connector_id);
	return -ENOENT;
}

/*
 * modeset_create_fb(fd, dev): After we have found a crtc+connector+mode
 * combination, we need to actually create a suitable framebuffer that we can
 * use with it. There are actually two ways to do that:
 *   * We can create a so called "dumb buffer". This is a buffer that we can
 *     memory-map via mmap() and every driver supports this. We can use it for
 *     unaccelerated software rendering on the CPU.
 *   * We can use libgbm to create buffers available for hardware-acceleration.
 *     libgbm is an abstraction layer that creates these buffers for each
 *     available DRM driver. As there is no generic API for this, each driver
 *     provides its own way to create these buffers.
 *     We can then use such buffers to create OpenGL contexts with the mesa3D
 *     library.
 * We use the first solution here as it is much simpler and doesn't require any
 * external libraries. However, if you want to use hardware-acceleration via
 * OpenGL, it is actually pretty easy to create such buffers with libgbm and
 * libEGL. But this is beyond the scope of this document.
 *
 * So what we do is requesting a new dumb-buffer from the driver. We specify the
 * same size as the current mode that we selected for the connector.
 * Then we request the driver to prepare this buffer for memory mapping. After
 * that we perform the actual mmap() call. So we can now access the framebuffer
 * memory directly via the dev->map memory map.
 */

int modeset_create_fb(int fd, struct modeset_dev *dev)
{
	struct drm_mode_create_dumb creq;
	struct drm_mode_map_dumb mreq;
	int ret;

	// A rebuild replaces the buffer; release the previous mapping and
	// handle or every SetMode leaks them and the virtual mapping grows
	// until the OOM killer takes the server.
	if (dev->map != NULL && dev->map != MAP_FAILED) {
		munmap(dev->map, dev->size);
		dev->map = NULL;
	}
	if (dev->handle != 0) {
		struct drm_mode_destroy_dumb dreq;
		memset(&dreq, 0, sizeof(dreq));
		dreq.handle = dev->handle;
		drmIoctl(fd, DRM_IOCTL_MODE_DESTROY_DUMB, &dreq);
		dev->handle = 0;
	}

	memset(&creq, 0, sizeof(creq));
	creq.width = dev->width;
	creq.height = dev->height;
	creq.bpp = 32;
	ret = drmIoctl(fd, DRM_IOCTL_MODE_CREATE_DUMB, &creq);
	if (ret < 0) {
		fprintf(stderr, "cannot create dumb buffer (%d): %m\n",
			errno);
		return -errno;
	}
	dev->stride = creq.pitch;
	dev->size = creq.size;
	dev->handle = creq.handle;

	{
		uint32_t handles[4] = { dev->handle, 0, 0, 0 };
		uint32_t pitches[4] = { dev->stride, 0, 0, 0 };
		uint32_t offsets[4] = { 0, 0, 0, 0 };
		ret = drmModeAddFB2(fd, dev->width, dev->height, DRM_FORMAT_XRGB8888,
				    handles, pitches, offsets, &dev->fb, 0);
		if (ret) {
			fprintf(stderr, "cannot create framebuffer (drmModeAddFB2 failed, %d): %m\n",
				errno);
			ret = drmModeAddFB(fd, dev->width, dev->height, 24, 32, dev->stride,
					   dev->handle, &dev->fb);
			if (ret) {
				fprintf(stderr, "cannot create framebuffer (legacy fallback failed, %d): %m\n",
					errno);
				ret = -errno;
				struct drm_mode_destroy_dumb dreq = {};
				dreq.handle = dev->handle;
				drmIoctl(fd, DRM_IOCTL_MODE_DESTROY_DUMB, &dreq);
				dev->handle = 0;
				return ret;
			}
		}
	}

	memset(&mreq, 0, sizeof(mreq));
	mreq.handle = dev->handle;
	ret = drmIoctl(fd, DRM_IOCTL_MODE_MAP_DUMB, &mreq);
	if (ret) {
		fprintf(stderr, "cannot map dumb buffer (%d): %m\n",
			errno);
		drmModeRmFB(fd, dev->fb);
		dev->fb = 0;
		struct drm_mode_destroy_dumb dreq = {};
		dreq.handle = dev->handle;
		drmIoctl(fd, DRM_IOCTL_MODE_DESTROY_DUMB, &dreq);
		dev->handle = 0;
		return -errno;
	}

	printf("offset %llu\n", (unsigned long long)mreq.offset);
	dev->map = mmap(0, dev->size, PROT_READ | PROT_WRITE, MAP_SHARED,
		        fd, mreq.offset);
	if (dev->map == MAP_FAILED) {
		fprintf(stderr, "cannot mmap dumb buffer (%d): %m\n",
			errno);
		drmModeRmFB(fd, dev->fb);
		dev->fb = 0;
		struct drm_mode_destroy_dumb dreq = {};
		dreq.handle = dev->handle;
		drmIoctl(fd, DRM_IOCTL_MODE_DESTROY_DUMB, &dreq);
		dev->handle = 0;
		return -errno;
	}

	memset(dev->map, 0, dev->size);
	return 0;
}

int modeset_create_back_fb(int fd, struct modeset_dev *dev)
{
	struct drm_mode_create_dumb creq;
	struct drm_mode_map_dumb mreq;
	int ret;

	// Same rebuild leak as the front buffer; see modeset_create_fb().
	if (dev->back_map != NULL && dev->back_map != MAP_FAILED) {
		munmap(dev->back_map, dev->back_size);
		dev->back_map = NULL;
	}
	if (dev->back_handle != 0) {
		struct drm_mode_destroy_dumb dreq;
		memset(&dreq, 0, sizeof(dreq));
		dreq.handle = dev->back_handle;
		drmIoctl(fd, DRM_IOCTL_MODE_DESTROY_DUMB, &dreq);
		dev->back_handle = 0;
	}

	memset(&creq, 0, sizeof(creq));
	creq.width = dev->width;
	creq.height = dev->height;
	creq.bpp = 32;
	ret = drmIoctl(fd, DRM_IOCTL_MODE_CREATE_DUMB, &creq);
	if (ret < 0) {
		fprintf(stderr, "back fb: cannot create dumb buffer (%d): %m\n", errno);
		return -errno;
	}
	dev->back_stride = creq.pitch;
	dev->back_size   = creq.size;
	dev->back_handle = creq.handle;

	{
		uint32_t handles[4] = { dev->back_handle, 0, 0, 0 };
		uint32_t pitches[4] = { dev->back_stride, 0, 0, 0 };
		uint32_t offsets[4] = { 0, 0, 0, 0 };
		ret = drmModeAddFB2(fd, dev->width, dev->height, DRM_FORMAT_XRGB8888,
				    handles, pitches, offsets, &dev->back_fb, 0);
		if (ret) {
			ret = drmModeAddFB(fd, dev->width, dev->height, 24, 32,
				dev->back_stride, dev->back_handle, &dev->back_fb);
			if (ret) {
				fprintf(stderr, "back fb: cannot create framebuffer (failed, %d): %m\n", errno);
				struct drm_mode_destroy_dumb dreq = {};
				dreq.handle = dev->back_handle;
				drmIoctl(fd, DRM_IOCTL_MODE_DESTROY_DUMB, &dreq);
				dev->back_handle = 0;
				return -errno;
			}
		}
	}

	memset(&mreq, 0, sizeof(mreq));
	mreq.handle = dev->back_handle;
	ret = drmIoctl(fd, DRM_IOCTL_MODE_MAP_DUMB, &mreq);
	if (ret) {
		fprintf(stderr, "back fb: cannot map dumb buffer (%d): %m\n", errno);
		drmModeRmFB(fd, dev->back_fb);
		dev->back_fb = 0;
		struct drm_mode_destroy_dumb dreq = {};
		dreq.handle = dev->back_handle;
		drmIoctl(fd, DRM_IOCTL_MODE_DESTROY_DUMB, &dreq);
		dev->back_handle = 0;
		return -errno;
	}

	dev->back_map = mmap(0, dev->back_size, PROT_READ | PROT_WRITE,
		MAP_SHARED, fd, mreq.offset);
	if (dev->back_map == MAP_FAILED) {
		fprintf(stderr, "back fb: cannot mmap dumb buffer (%d): %m\n", errno);
		dev->back_map = NULL;
		drmModeRmFB(fd, dev->back_fb);
		dev->back_fb = 0;
		struct drm_mode_destroy_dumb dreq = {};
		dreq.handle = dev->back_handle;
		drmIoctl(fd, DRM_IOCTL_MODE_DESTROY_DUMB, &dreq);
		dev->back_handle = 0;
		return -errno;
	}

	memset(dev->back_map, 0, dev->back_size);
	return 0;
}



/*
 * Finally! We have a connector with a suitable CRTC. We know which mode we want
 * to use and we have a framebuffer of the correct size that we can write to.
 * There is nothing special left to do. We only have to program the CRTC to
 * connect each new framebuffer to each selected connector for each combination
 * that we saved in the global modeset_list.
 * This is done with a call to drmModeSetCrtc().
 *
 * So we are ready for our main() function. First we check whether the user
 * specified a DRM device on the command line, otherwise we use the default
 * /dev/dri/card0. Then we open the device via modeset_open(). modeset_prepare()
 * prepares all connectors and we can loop over "modeset_list" and call
 * drmModeSetCrtc() on every CRTC/connector combination.
 *
 * But printing empty black pages is boring so we have another helper function
 * modeset_draw() that draws some colors into the framebuffer for 5 seconds and
 * then returns. And then we have all the cleanup functions which correctly free
 * all devices again after we used them. All these functions are described below
 * the main() function.
 *
 * As a side note: drmModeSetCrtc() actually takes a list of connectors that we
 * want to control with this CRTC. We pass only one connector, though. As
 * explained earlier, if we used multiple connectors, then all connectors would
 * have the same controlling framebuffer so the output would be cloned. This is
 * most often not what you want so we avoid explaining this feature here.
 * Furthermore, all connectors will have to run with the same mode, which is
 * also often not guaranteed. So instead, we only use one connector per CRTC.
 *
 * Before calling drmModeSetCrtc() we also save the current CRTC configuration.
 * This is used in modeset_cleanup() to restore the CRTC to the same mode as was
 * before we changed it.
 * If we don't do this, the screen will stay blank after we exit until another
 * application performs modesetting itself.
 */

#if 0
int main(int argc, char **argv)
{
	int ret, fd;
	const char *card;
	struct modeset_dev *iter;

	/* check which DRM device to open */
	if (argc > 1)
		card = argv[1];
	else
		card = "/dev/dri/card0";

	fprintf(stderr, "using card '%s'\n", card);

	/* open the DRM device */
	ret = modeset_open(&fd, card);
	if (ret)
		goto out_return;

	/* prepare all connectors and CRTCs */
	ret = modeset_prepare(fd);
	if (ret)
		goto out_close;

	/* perform actual modesetting on each found connector+CRTC */
	for (iter = modeset_list; iter; iter = iter->next) {
		iter->saved_crtc = drmModeGetCrtc(fd, iter->crtc);
		ret = drmModeSetCrtc(fd, iter->crtc, iter->fb, 0, 0,
				     &iter->conn, 1, &iter->mode);
		if (ret)
			fprintf(stderr, "cannot set CRTC for connector %u (%d): %m\n",
				iter->conn, errno);
	}

	/* draw some colors for 5seconds */
	modeset_draw();

	/* cleanup everything */
	modeset_cleanup(fd);

	ret = 0;

out_close:
	close(fd);
out_return:
	if (ret) {
		errno = -ret;
		fprintf(stderr, "modeset failed with error %d: %m\n", errno);
	} else {
		fprintf(stderr, "exiting\n");
	}
	return ret;
}
#endif
/*
 * A short helper function to compute a changing color value. No need to
 * understand it.
 */

uint8_t next_color(bool *up, uint8_t cur, unsigned int mod)
{
	uint8_t next;

	next = cur + (*up ? 1 : -1) * (rand() % mod);
	if ((*up && next < cur) || (!*up && next > cur)) {
		*up = !*up;
		next = cur;
	}

	return next;
}

/*
 * modeset_draw(): This draws a solid color into all configured framebuffers.
 * Every 100ms the color changes to a slightly different color so we get some
 * kind of smoothly changing color-gradient.
 *
 * The color calculation can be ignored as it is pretty boring. So the
 * interesting stuff is iterating over "modeset_list" and then through all lines
 * and width. We then set each pixel individually to the current color.
 *
 * We do this 50 times as we sleep 100ms after each redraw round. This makes
 * 50*100ms = 5000ms = 5s so it takes about 5seconds to finish this loop.
 *
 * Please note that we draw directly into the framebuffer. This means that you
 * will see flickering as the monitor might refresh while we redraw the screen.
 * To avoid this you would need to use two framebuffers and a call to
 * drmModeSetCrtc() to switch between both buffers.
 * You can also use drmModePageFlip() to do a vsync'ed pageflip. But this is
 * beyond the scope of this document.
 */

void modeset_draw(void)
{
	uint8_t r, g, b;
	bool r_up, g_up, b_up;
	unsigned int i, j, k, off;
	struct modeset_dev *iter;

	srand(time(NULL));
	r = rand() % 0xff;
	g = rand() % 0xff;
	b = rand() % 0xff;
	r_up = g_up = b_up = true;

	for (i = 0; i < 50; ++i) {
		r = next_color(&r_up, r, 20);
		g = next_color(&g_up, g, 10);
		b = next_color(&b_up, b, 5);

		for (iter = modeset_list; iter; iter = iter->next) {
			for (j = 0; j < iter->height; ++j) {
				for (k = 0; k < iter->width; ++k) {
					off = iter->stride * j + k * 4;
					*(uint32_t*)&iter->map[off] =
						     (r << 16) | (g << 8) | b;
				}
			}
		}
	}
}

/*
 * modeset_cleanup(fd): This cleans up all the devices we created during
 * modeset_prepare(). It resets the CRTCs to their saved states and deallocates
 * all memory.
 * It should be pretty obvious how all of this works.
 */

struct modeset_dev*
modeset_dev_create(int fd, uint32_t connector_id)
{
	drmModeRes* res = drmModeGetResources(fd);
	if (!res)
		return NULL;

	drmModeConnector* conn = drmModeGetConnector(fd, connector_id);
	if (!conn) {
		drmModeFreeResources(res);
		return NULL;
	}

	struct modeset_dev* dev = malloc(sizeof(*dev));
	if (!dev) {
		drmModeFreeConnector(conn);
		drmModeFreeResources(res);
		return NULL;
	}
	memset(dev, 0, sizeof(*dev));
	dev->conn = connector_id;

	int ret = modeset_setup_dev(fd, res, conn, dev);
	drmModeFreeConnector(conn);
	drmModeFreeResources(res);

	if (ret != 0) {
		free(dev->scanout_mods);
		free(dev);
		return NULL;
	}
	return dev;
}


void
modeset_dev_destroy(int fd, struct modeset_dev* dev)
{
	if (!dev)
		return;

	if (dev->saved_crtc) {
		drmModeSetCrtc(fd, dev->saved_crtc->crtc_id,
			dev->saved_crtc->buffer_id,
			dev->saved_crtc->x, dev->saved_crtc->y,
			&dev->conn, 1, &dev->saved_crtc->mode);
		drmModeFreeCrtc(dev->saved_crtc);
	}

	if (dev->map)
		munmap(dev->map, dev->size);

	if (dev->fb)
		drmModeRmFB(fd, dev->fb);

	if (dev->handle) {
		struct drm_mode_destroy_dumb dreq;
		memset(&dreq, 0, sizeof(dreq));
		dreq.handle = dev->handle;
		drmIoctl(fd, DRM_IOCTL_MODE_DESTROY_DUMB, &dreq);
	}

	if (dev->back_map)
		munmap(dev->back_map, dev->back_size);

	if (dev->back_fb)
		drmModeRmFB(fd, dev->back_fb);

	if (dev->back_handle) {
		struct drm_mode_destroy_dumb dreq;
		memset(&dreq, 0, sizeof(dreq));
		dreq.handle = dev->back_handle;
		drmIoctl(fd, DRM_IOCTL_MODE_DESTROY_DUMB, &dreq);
	}

	if (dev->cursor_fb) {
		drmModeRmFB(fd, dev->cursor_fb);
		dev->cursor_fb = 0;
	}
	if (dev->cursor_map) {
		munmap(dev->cursor_map, dev->cursor_size);
		dev->cursor_map = NULL;
	}
	if (dev->cursor_handle) {
		struct drm_mode_destroy_dumb dreq;
		memset(&dreq, 0, sizeof(dreq));
		dreq.handle = dev->cursor_handle;
		drmIoctl(fd, DRM_IOCTL_MODE_DESTROY_DUMB, &dreq);
		dev->cursor_handle = 0;
	}

	free(dev->scanout_mods);
	free(dev);
}


int
modeset_add_connector(int fd, uint32_t connector_id)
{
	/* Already tracked: diff the reprobed mode instead of assuming
	 * nothing changed. Does not mutate dev->* here, see header comment. */
	struct modeset_dev* iter;
	for (iter = *list_for(fd); iter; iter = iter->next) {
		if (iter->conn != connector_id)
			continue;

		drmModeConnector* conn = drmModeGetConnector(fd, connector_id);
		if (conn == NULL)
			return 0;
		if (conn->connection != DRM_MODE_CONNECTED) {
			drmModeFreeConnector(conn);
			return 0;
		}

		const drmModeModeInfo* picked = modeset_pick_mode(fd, conn);
		int changed = picked != NULL
			&& (picked->hdisplay != iter->width
				|| picked->vdisplay != iter->height);
		if (changed) {
			fprintf(stderr, "hotplug: connector %u geometry changed "
				"%ux%u -> %ux%u\n", connector_id, iter->width,
				iter->height, picked->hdisplay, picked->vdisplay);
		}
		drmModeFreeConnector(conn);
		return changed ? 1 : 0;
	}

	struct modeset_dev* dev = modeset_dev_create(fd, connector_id);
	if (!dev)
		return -ENOENT;

	dev->saved_crtc = drmModeGetCrtc(fd, dev->crtc);
	drmModeSetCrtc(fd, dev->crtc, dev->fb, 0, 0, &dev->conn, 1, &dev->mode);

	dev->next = *list_for(fd);
	*list_for(fd) = dev;

	fprintf(stderr, "hotplug: added connector %u (%ux%u)\n",
		connector_id, dev->width, dev->height);
	return 0;
}


void
modeset_remove_connector(int fd, uint32_t connector_id)
{
	struct modeset_dev** pp = list_for(fd);
	while (*pp) {
		if ((*pp)->conn == connector_id) {
			struct modeset_dev* dev = *pp;
			*pp = dev->next;
			fprintf(stderr, "hotplug: removed connector %u\n", connector_id);
			/* full teardown — unmaps buffers, drmModeRmFB, destroys
			 * dumb BOs, frees the struct.  Replaces the previous
			 * bare free(dev) which leaked the framebuffer + GEM
			 * handles on every hotplug-out. */
			modeset_dev_destroy(fd, dev);
			return;
		}
		pp = &(*pp)->next;
	}
}


void modeset_cleanup(int fd)
{
	struct modeset_dev *iter;
	struct drm_mode_destroy_dumb dreq;

	struct modeset_dev** head = list_for(fd);
	while (*head) {
		/* remove from global list */
		iter = *head;
		*head = iter->next;

		/* restore saved CRTC configuration (only if we ever saved it
		 * — early-init failures can leave saved_crtc NULL) */
		if (iter->saved_crtc) {
			drmModeSetCrtc(fd,
				       iter->saved_crtc->crtc_id,
				       iter->saved_crtc->buffer_id,
				       iter->saved_crtc->x,
				       iter->saved_crtc->y,
				       &iter->conn,
				       1,
				       &iter->saved_crtc->mode);
			drmModeFreeCrtc(iter->saved_crtc);
			iter->saved_crtc = NULL;
		}

		/* unmap buffer (guard NULL — same early-init concern) */
		if (iter->map)
			munmap(iter->map, iter->size);

		/* delete framebuffer */
		drmModeRmFB(fd, iter->fb);
		if (iter->back_fb) {
			drmModeRmFB(fd, iter->back_fb);
			iter->back_fb = 0;
		}
		/* delete dumb buffer */
		memset(&dreq, 0, sizeof(dreq));
		dreq.handle = iter->handle;
		drmIoctl(fd, DRM_IOCTL_MODE_DESTROY_DUMB, &dreq);

		if (iter->back_handle) {
			struct drm_mode_destroy_dumb bdreq = {};
			bdreq.handle = iter->back_handle;
			drmIoctl(fd, DRM_IOCTL_MODE_DESTROY_DUMB, &bdreq);
		}

		if (iter->cursor_fb) {
			drmModeRmFB(fd, iter->cursor_fb);
			iter->cursor_fb = 0;
		}
		if (iter->cursor_map)
			munmap(iter->cursor_map, iter->cursor_size);
		if (iter->cursor_handle) {
			memset(&dreq, 0, sizeof(dreq));
			dreq.handle = iter->cursor_handle;
			drmIoctl(fd, DRM_IOCTL_MODE_DESTROY_DUMB, &dreq);
		}

		/* free allocated memory */
		free(iter->scanout_mods);
		free(iter);
	}
}


#ifdef HAVE_GBM
/* Scanout buffer of the primary plane's own modifiers, else the plain one. */
static struct gbm_bo*
create_scanout_bo(struct gbm_device* gbm, struct modeset_dev* dev)
{
	struct gbm_bo* bo = NULL;

	if (dev->scanout_mods != NULL && dev->scanout_mod_count > 0) {
		bo = gbm_bo_create_with_modifiers2(gbm, dev->width, dev->height,
			GBM_FORMAT_XRGB8888, dev->scanout_mods, dev->scanout_mod_count,
			GBM_BO_USE_SCANOUT | GBM_BO_USE_RENDERING);
	}
	if (bo == NULL) {
		bo = gbm_bo_create(gbm, dev->width, dev->height, GBM_FORMAT_XRGB8888,
			GBM_BO_USE_SCANOUT | GBM_BO_USE_RENDERING);
	}
	return bo;
}


/* Same per-device lock BufferAllocator takes around its gbm calls. */
extern void buffer_allocator_lock(struct gbm_device* gbm);
extern void buffer_allocator_unlock(struct gbm_device* gbm);


static int
create_gbm_fb_locked(int fd, struct gbm_device* gbm,
                     struct modeset_dev* dev, bool isBack)
{
	struct gbm_bo* bo = create_scanout_bo(gbm, dev);

	if (!bo) {
		fprintf(stderr, "gbm_bo_create failed\n");
		return -ENOMEM;
	}

	uint32_t handle = gbm_bo_get_handle(bo).u32;
	uint32_t stride = gbm_bo_get_stride(bo);
	uint64_t modifier = gbm_bo_get_modifier(bo);
	uint32_t fb_id = 0;

	int ret;
#ifdef HAVE_DRM_ADDFB2_MODS
	if (modifier != DRM_FORMAT_MOD_LINEAR && modifier != DRM_FORMAT_MOD_INVALID) {
		uint32_t handles[4] = { handle };
		uint32_t pitches[4] = { stride };
		uint32_t offsets[4] = { 0 };
		uint64_t modifiers[4] = { modifier };
		ret = drmModeAddFB2WithModifiers(fd, dev->width, dev->height,
			DRM_FORMAT_XRGB8888, handles, pitches, offsets, modifiers,
			&fb_id, DRM_MODE_FB_MODIFIERS);
	} else
#endif
	{
		uint32_t handles[4] = { handle };
		uint32_t pitches[4] = { stride };
		uint32_t offsets[4] = { 0 };
		ret = drmModeAddFB2(fd, dev->width, dev->height,
			DRM_FORMAT_XRGB8888, handles, pitches, offsets, &fb_id, 0);
	}

	if (ret) {
		fprintf(stderr, "drmModeAddFB2 for GBM bo failed: %m\n");
		gbm_bo_destroy(bo);
		return -errno;
	}

	uint32_t map_stride = 0;
	void* map_data = NULL;
	void* map = gbm_bo_map(bo, 0, 0, dev->width, dev->height,
		GBM_BO_TRANSFER_WRITE, &map_stride, &map_data);

	if (map == MAP_FAILED || map == NULL) {
		fprintf(stderr, "gbm_bo_map failed -- falling back to dumb buffer\n");
		drmModeRmFB(fd, fb_id);
		gbm_bo_destroy(bo);
		return -ENOTSUP;
	}

	if (isBack) {
		dev->back_bo       = bo;
		dev->back_fb       = fb_id;
		dev->back_stride   = map_stride;
		dev->back_map      = map;
		dev->back_size     = map_stride * dev->height;
		dev->back_map_data = map_data;
	} else {
		dev->front_bo       = bo;
		dev->fb             = fb_id;
		dev->stride         = map_stride;
		dev->map            = map;
		dev->size           = map_stride * dev->height;
		dev->front_map_data = map_data;
	}

	return 0;
}


static int
create_render_fb_locked(int fd, struct gbm_device* gbm,
                        struct modeset_dev* dev)
{
	struct gbm_bo* bo = create_scanout_bo(gbm, dev);

	if (!bo) {
		fprintf(stderr, "gbm_bo_create failed for render buffer\n");
		return -ENOMEM;
	}

	uint32_t handle = gbm_bo_get_handle(bo).u32;
	uint32_t stride = gbm_bo_get_stride(bo);
	uint64_t modifier = gbm_bo_get_modifier(bo);
	uint32_t fb_id = 0;

	int ret;
#ifdef HAVE_DRM_ADDFB2_MODS
	if (modifier != DRM_FORMAT_MOD_LINEAR && modifier != DRM_FORMAT_MOD_INVALID) {
		uint32_t handles[4] = { handle };
		uint32_t pitches[4] = { stride };
		uint32_t offsets[4] = { 0 };
		uint64_t modifiers[4] = { modifier };
		ret = drmModeAddFB2WithModifiers(fd, dev->width, dev->height,
			DRM_FORMAT_XRGB8888, handles, pitches, offsets, modifiers,
			&fb_id, DRM_MODE_FB_MODIFIERS);
	} else
#endif
	{
		uint32_t handles[4] = { handle };
		uint32_t pitches[4] = { stride };
		uint32_t offsets[4] = { 0 };
		ret = drmModeAddFB2(fd, dev->width, dev->height,
			DRM_FORMAT_XRGB8888, handles, pitches, offsets, &fb_id, 0);
	}

	if (ret) {
		fprintf(stderr, "drmModeAddFB2 for render bo failed: %m\n");
		gbm_bo_destroy(bo);
		return -errno;
	}

	uint32_t map_stride = 0;
	void* map_data = NULL;
	void* map = gbm_bo_map(bo, 0, 0, dev->width, dev->height,
		GBM_BO_TRANSFER_WRITE, &map_stride, &map_data);

	if (map == MAP_FAILED || map == NULL) {
		fprintf(stderr, "gbm_bo_map failed for render buffer\n");
		drmModeRmFB(fd, fb_id);
		gbm_bo_destroy(bo);
		return -ENOTSUP;
	}

	dev->render_bo       = bo;
	dev->render_fb       = fb_id;
	dev->render_stride   = map_stride;
	dev->render_map      = map;
	dev->render_map_data = map_data;

	return 0;
}


int
modeset_create_render_fb(int fd, struct gbm_device* gbm,
                       struct modeset_dev* dev)
{
	buffer_allocator_lock(gbm);
	int ret = create_render_fb_locked(fd, gbm, dev);
	buffer_allocator_unlock(gbm);
	return ret;
}


int
modeset_create_gbm_fb(int fd, struct gbm_device* gbm,
                      struct modeset_dev* dev, bool isBack)
{
	buffer_allocator_lock(gbm);
	int ret = create_gbm_fb_locked(fd, gbm, dev, isBack);
	buffer_allocator_unlock(gbm);
	return ret;
}
#endif


int
modeset_create_cursor_fb(int fd, struct modeset_dev *dev)
{
	uint64_t cursor_width = 64;
	uint64_t cursor_height = 64;
	if (drmGetCap(fd, DRM_CAP_CURSOR_WIDTH, &cursor_width) < 0
			|| cursor_width == 0)
		cursor_width = 64;
	if (drmGetCap(fd, DRM_CAP_CURSOR_HEIGHT, &cursor_height) < 0
			|| cursor_height == 0)
		cursor_height = 64;

	struct drm_mode_create_dumb creq = {};
	creq.width  = (uint32_t)cursor_width;
	creq.height = (uint32_t)cursor_height;
	creq.bpp    = 32;
	if (drmIoctl(fd, DRM_IOCTL_MODE_CREATE_DUMB, &creq) < 0) {
		fprintf(stderr, "cursor: cannot create dumb buffer: %m\n");
		return -errno;
	}

	struct drm_mode_map_dumb mreq = { .handle = creq.handle };
	if (drmIoctl(fd, DRM_IOCTL_MODE_MAP_DUMB, &mreq) < 0) {
		fprintf(stderr, "cursor: cannot map dumb buffer: %m\n");
		return -errno;
	}

	void* map = mmap(NULL, creq.size, PROT_READ | PROT_WRITE,
			 MAP_SHARED, fd, mreq.offset);
	if (map == MAP_FAILED) {
		fprintf(stderr, "cursor: mmap failed: %m\n");
		return -errno;
	}

	memset(map, 0, creq.size);
	dev->cursor_handle = creq.handle;
	dev->cursor_w      = (uint32_t)cursor_width;
	dev->cursor_h      = (uint32_t)cursor_height;
	dev->cursor_map    = (uint8_t*)map;
	dev->cursor_size   = creq.size;
	dev->cursor_pitch  = creq.pitch;
	dev->cursor_ok     = true;

	/*
	 * Register the cursor BO as a real DRM framebuffer.  Atomic cursor
	 * plane commits require an fb_id (drmModeAddFB-derived), not a GEM
	 * handle.  Legacy drmModeSetCursor/SetCursor2 keep taking the GEM
	 * handle (API contract).  See app-server-fixup.md §3a.
	 */
	uint32_t handles[4] = { creq.handle, 0, 0, 0 };
	uint32_t pitches[4] = { creq.pitch,  0, 0, 0 };
	uint32_t offsets[4] = { 0, 0, 0, 0 };
	dev->cursor_fb = 0;
	if (drmModeAddFB2(fd, dev->cursor_w, dev->cursor_h,
			DRM_FORMAT_ARGB8888,
			handles, pitches, offsets, &dev->cursor_fb, 0) != 0) {
		fprintf(stderr,
			"cursor: drmModeAddFB2 failed (%d): %m -- atomic cursor "
			"plane will be unavailable; legacy cursor still works\n",
			errno);
		dev->cursor_fb = 0;
	}
	return 0;
}

/*
 * I hope this was a short but easy overview of the DRM modesetting API. The DRM
 * API offers much more capabilities including:
 *  - double-buffering or tripple-buffering (or whatever you want)
 *  - vsync'ed page-flips
 *  - hardware-accelerated rendering (for example via OpenGL)
 *  - output cloning
 *  - graphics-clients plus authentication
 *  - DRM planes/overlays/sprites
 *  - ...
 * If you are interested in these topics, I can currently only redirect you to
 * existing implementations, including:
 *  - plymouth (which uses dumb-buffers like this example; very easy to understand)
 *  - kmscon (which uses libuterm to do this)
 *  - wayland (very sophisticated DRM renderer; hard to understand fully as it
 *             uses more complicated techniques like DRM planes)
 *  - xserver (very hard to understand as it is split across many files/projects)
 *
 * But understanding how modesetting (as described in this document) works, is
 * essential to understand all further DRM topics.
 *
 * Any feedback is welcome. Feel free to use this code freely for your own
 * documentation or projects.
 *
 *  - Hosted on http://github.com/dvdhrm/docs
 *  - Written by David Rheinsberg <david.rheinsberg@gmail.com>
 */
