/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the LGPL License.
 */
#ifndef _WEB_NAVIGATION_H
#define _WEB_NAVIGATION_H


#include <functional>


class BWebView;


namespace BPrivate {

// Navigation veto for embedded app views that must stay on their own
// pages while a script message handler is live. Called on the engine's
// thread with the target URL before every document navigation the view
// may start (main frame and subframes alike); returning false drops it.
// A vetoed link click is then offered through the view's new-window
// message (B_WEB_PAGE_NEW_WINDOW) so the host can open it outside the
// view, the way target=_blank links already arrive. Set before the
// view is attached.
typedef std::function<bool(const char* url)> web_navigation_filter;

void	SetWebViewNavigationFilter(BWebView* view,
			web_navigation_filter filter);

}	// namespace BPrivate


#endif	// _WEB_NAVIGATION_H
