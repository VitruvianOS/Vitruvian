/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */

#ifndef GM_PARSE_H
#define GM_PARSE_H

#include <string>

struct sockaddr;

namespace BPrivate {

std::string	_GMEscapeJSON(const std::string& in);
bool		_GMReadString(const std::string& body, size_t* pos,
				std::string* into);
bool		_GMSkipValue(const std::string& body, size_t* pos);
std::string	_GMJsonString(const std::string& body, const char* key,
				size_t from = 0);
bool		_GMIsLocalAddress(const struct sockaddr* address);

// True when the host string itself names a local machine or private
// net: localhost (any case, with or without the trailing dot),
// numeric/hex/octal IPv4 in a private or reserved range, IPv6 in one,
// and IPv4-mapped or -compatible IPv6.
bool		GMHostIsBlocked(const std::string& host);

}	// namespace BPrivate

#endif	// GM_PARSE_H
