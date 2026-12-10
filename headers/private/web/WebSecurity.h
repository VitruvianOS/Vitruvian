/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the LGPL License.
 */
#ifndef _WEB_SECURITY_H
#define _WEB_SECURITY_H


#include <stdint.h>
#include <string>


class BWebView;


namespace BPrivate {

// TLS state of the current document, filled once its load commits.
struct WebTLSInfo {
	bool		hasCertificate;
	bool		tlsError;
	uint32_t	tlsFlags;
	std::string	issuerName;
	std::string	subjectName;
	std::string	validFrom;
	std::string	validUntil;
};

// Safe to call from any thread; false/empty fields when the view has
// no bridge or the document is not on TLS.
void	GetWebViewTLSInfo(BWebView* view, WebTLSInfo* info);

}	// namespace BPrivate


#endif	// _WEB_SECURITY_H
