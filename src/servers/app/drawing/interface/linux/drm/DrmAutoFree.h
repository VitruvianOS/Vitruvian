/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */
#ifndef DRM_AUTO_FREE_H
#define DRM_AUTO_FREE_H


#include <AutoDeleter.h>

#include <xf86drm.h>
#include <xf86drmMode.h>


typedef CObjectDeleter<drmModeRes, void, drmModeFreeResources>
	DrmResourcesDeleter;
typedef CObjectDeleter<drmModeConnector, void, drmModeFreeConnector>
	DrmConnectorDeleter;
typedef CObjectDeleter<drmModeEncoder, void, drmModeFreeEncoder>
	DrmEncoderDeleter;
typedef CObjectDeleter<drmModeCrtc, void, drmModeFreeCrtc> DrmCrtcDeleter;
typedef CObjectDeleter<drmModePlane, void, drmModeFreePlane> DrmPlaneDeleter;
typedef CObjectDeleter<drmModePlaneRes, void, drmModeFreePlaneResources>
	DrmPlaneResourcesDeleter;
typedef CObjectDeleter<drmModePropertyRes, void, drmModeFreeProperty>
	DrmPropertyDeleter;
typedef CObjectDeleter<drmModeObjectProperties, void,
	drmModeFreeObjectProperties> DrmObjectPropertiesDeleter;
typedef CObjectDeleter<drmModePropertyBlobRes, void, drmModeFreePropertyBlob>
	DrmPropertyBlobDeleter;


#endif	// DRM_AUTO_FREE_H
