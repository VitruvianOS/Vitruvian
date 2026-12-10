/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the LGPL License.
 */
#ifndef _WEB_SITE_DATA_H
#define _WEB_SITE_DATA_H


class BWebView;


namespace BPrivate {

// Drops the stored site data (cookies, storage, caches) of one
// origin; an empty origin clears every site. No-op on an ephemeral
// session. Runs on the engine's thread.
void	ClearWebViewWebsiteData(BWebView* view, const char* origin);

}	// namespace BPrivate


#endif	// _WEB_SITE_DATA_H
