/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */
#ifndef _RASTER_ICON_H
#define _RASTER_ICON_H


#include <SupportDefs.h>


class BBitmap;
class BNode;


namespace BPrivate {

// An icon kept as a square PNG file (128x128 in practice), named by the
// string attribute "<vector icon attribute>:FILE". Drawn at the bitmap's
// size, filtered.
status_t GetRasterIcon(BNode* node, const char* vectorIconAttrName,
	BBitmap* icon);

}	// namespace BPrivate


#endif	// _RASTER_ICON_H
