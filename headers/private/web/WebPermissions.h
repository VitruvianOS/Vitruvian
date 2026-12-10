/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the LGPL License.
 */
#ifndef _WEB_PERMISSIONS_H
#define _WEB_PERMISSIONS_H


#include <functional>


class BWebView;


namespace BPrivate {

// Decides a permission request for a site ("notifications", ...);
// called on the view's window thread with the requesting document's
// URL as origin. The app is expected to ask its host and record the
// answer. Set before the view is attached.
typedef std::function<bool(const char* origin, const char* type)>
	web_permission_handler;

void	SetWebViewPermissionHandler(BWebView* view,
			web_permission_handler handler);

}	// namespace BPrivate


#endif	// _WEB_PERMISSIONS_H
