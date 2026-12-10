/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */

// GM bridge parsers and the local-host check. Standard library and
// libc/POSIX socket headers only, so the fuzz harnesses link them
// without the web kit.

#include "GMParse.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>

#include <cctype>
#include <cstdio>
#include <cstring>

#include <string>

namespace BPrivate {


//	#pragma mark - JSON


std::string
_GMEscapeJSON(const std::string& in)
{
	std::string out;
	for (char c : in) {
		switch (c) {
			case '"': out += "\\\""; break;
			case '\\': out += "\\\\"; break;
			case '\n': out += "\\n"; break;
			case '\r': out += "\\r"; break;
			case '\t': out += "\\t"; break;
			default:
				if ((unsigned char)c < 0x20) {
					char buffer[8];
					snprintf(buffer, sizeof(buffer), "\\u%04x", c);
					out += buffer;
				} else
					out += c;
				break;
		}
	}
	return out;
}


// Minimal reader for the flat {key: "string-or-number"} GM payloads.
// Only top-level keys count: a "url" or "key" inside a string value or
// a nested object must not shadow the real one.
bool
_GMReadString(const std::string& body, size_t* pos, std::string* into)
{
	if (*pos >= body.size() || body[*pos] != '"')
		return false;
	(*pos)++;
	into->clear();
	while (*pos < body.size() && body[*pos] != '"') {
		char c = body[(*pos)++];
		if (c != '\\') {
			*into += c;
			continue;
		}
		if (*pos >= body.size())
			return false;
		char esc = body[(*pos)++];
		switch (esc) {
			case 'n': *into += '\n'; break;
			case 'r': *into += '\r'; break;
			case 't': *into += '\t'; break;
			case 'b': *into += '\b'; break;
			case 'f': *into += '\f'; break;
			case 'u': {
				if (body.size() - *pos < 4)
					return false;
				unsigned code = 0;
				for (int i = 0; i < 4; i++) {
					char hex = body[(*pos)++];
					code <<= 4;
					if (hex >= '0' && hex <= '9')
						code |= (unsigned)(hex - '0');
					else if (hex >= 'a' && hex <= 'f')
						code |= (unsigned)(hex - 'a' + 10);
					else if (hex >= 'A' && hex <= 'F')
						code |= (unsigned)(hex - 'A' + 10);
					else
						return false;
				}
				// UTF-8; code points past the BMP stay out
				// of GM payloads and come back as '?'.
				if (code < 0x80)
					*into += (char)code;
				else if (code < 0x800) {
					*into += (char)(0xC0 | (code >> 6));
					*into += (char)(0x80 | (code & 0x3F));
				} else if (code < 0x10000) {
					*into += (char)(0xE0 | (code >> 12));
					*into += (char)(0x80 | ((code >> 6) & 0x3F));
					*into += (char)(0x80 | (code & 0x3F));
				} else
					*into += '?';
				break;
			}
			default: *into += esc; break;
		}
	}
	if (*pos >= body.size())
		return false;
	(*pos)++;
	return true;
}


// Skips one JSON value at *pos; false on malformed input.
bool
_GMSkipValue(const std::string& body, size_t* pos)
{
	while (*pos < body.size() && isspace((unsigned char)body[*pos]))
		(*pos)++;
	if (*pos >= body.size())
		return false;
	char c = body[*pos];
	if (c == '"') {
		std::string scratch;
		return _GMReadString(body, pos, &scratch);
	}
	if (c == '{' || c == '[') {
		char close = c == '{' ? '}' : ']';
		int depth = 0;
		while (*pos < body.size()) {
			char d = body[*pos];
			if (d == '"') {
				std::string scratch;
				if (!_GMReadString(body, pos, &scratch))
					return false;
				continue;
			}
			if (d == c)
				depth++;
			else if (d == close) {
				depth--;
				if (depth == 0) {
					(*pos)++;
					return true;
				}
			}
			(*pos)++;
		}
		return false;
	}
	while (*pos < body.size() && body[*pos] != ',' && body[*pos] != '}'
		&& body[*pos] != ']' && !isspace((unsigned char)body[*pos]))
		(*pos)++;
	return true;
}


std::string
_GMJsonString(const std::string& body, const char* key, size_t from)
{
	size_t pos = from;
	while (pos < body.size() && body[pos] != '{')
		pos++;
	if (pos >= body.size())
		return std::string();
	pos++;
	while (true) {
		while (pos < body.size() && (isspace((unsigned char)body[pos])
			|| body[pos] == ','))
			pos++;
		if (pos >= body.size() || body[pos] == '}')
			return std::string();
		std::string name;
		if (!_GMReadString(body, &pos, &name))
			return std::string();
		while (pos < body.size() && isspace((unsigned char)body[pos]))
			pos++;
		if (pos >= body.size() || body[pos] != ':')
			return std::string();
		pos++;
		while (pos < body.size() && isspace((unsigned char)body[pos]))
			pos++;
		if (name == key) {
			if (pos < body.size() && body[pos] == '"') {
				std::string value;
				if (_GMReadString(body, &pos, &value))
					return value;
				return std::string();
			}
			size_t end = pos;
			while (end < body.size() && body[end] != ','
				&& body[end] != '}' && body[end] != ']'
				&& !isspace((unsigned char)body[end]))
				end++;
			return body.substr(pos, end - pos);
		}
		if (!_GMSkipValue(body, &pos))
			return std::string();
	}
}


//	#pragma mark - Local addresses


// Same ranges as _GMIsLocalAddress, for literal parsing.
static bool
_GMIPv4IsLocal(uint32_t a)
{
	return (a >> 24) == 0 || (a >> 24) == 10 || (a >> 24) == 127
		|| (a >> 20) == (172 << 4 | 1) /* 172.16.0.0/12 */
		|| (a >> 16) == (192 << 8 | 168)
		|| (a >> 16) == (169 << 8 | 254)
		|| (a >> 22) == (100 << 2 | 1) /* 100.64.0.0/10 */
		|| (a >> 28) >= 0xe; /* multicast, reserved */
}


static bool
_GMIPv6IsLocal(const struct in6_addr& a)
{
	if (IN6_IS_ADDR_V4MAPPED(&a)) {
		uint32_t v4 = (a.s6_addr[12] << 24) | (a.s6_addr[13] << 16)
			| (a.s6_addr[14] << 8) | a.s6_addr[15];
		return _GMIPv4IsLocal(v4);
	}
	// IPv4-compatible (::a.b.c.d) hides a v4 address just as well.
	if (memcmp(&a, &in6addr_any, 12) == 0) {
		uint32_t v4 = (a.s6_addr[12] << 24) | (a.s6_addr[13] << 16)
			| (a.s6_addr[14] << 8) | a.s6_addr[15];
		return _GMIPv4IsLocal(v4);
	}
	return IN6_IS_ADDR_LOOPBACK(&a) || IN6_IS_ADDR_UNSPECIFIED(&a)
		|| IN6_IS_ADDR_LINKLOCAL(&a) || IN6_IS_ADDR_SITELOCAL(&a)
		|| IN6_IS_ADDR_MULTICAST(&a)
		|| (a.s6_addr[0] & 0xfe) == 0xfc; /* fc00::/7 */
}


/*!	Whether an address is one a page must not reach through the GM bridge:
	loopback, unspecified, private, carrier-grade NAT, link-local, unique
	local or multicast. These are the user's own machine and network.
*/
bool
_GMIsLocalAddress(const struct sockaddr* address)
{
	if (address->sa_family == AF_INET) {
		return _GMIPv4IsLocal(ntohl(((const struct sockaddr_in*)address)
			->sin_addr.s_addr));
	}
	if (address->sa_family == AF_INET6) {
		const struct in6_addr& a
			= ((const struct sockaddr_in6*)address)->sin6_addr;
		return _GMIPv6IsLocal(a);
	}
	return true;
}


// One numeric part, inet_aton style: 0x hex, leading 0 octal, decimal.
// Returns false when the part is empty, malformed for its base or
// wider than 32 bits.
static bool
_GMIPv4Part(const char*& at, uint32_t* part)
{
	if (*at < '0' || *at > '9')
		return false;
	uint32_t base = 10;
	if (at[0] == '0' && (at[1] == 'x' || at[1] == 'X')) {
		base = 16;
		at += 2;
	} else if (at[0] == '0')
		base = 8;
	uint32_t value = 0;
	bool digit = false;
	while (*at != '\0') {
		char c = *at;
		uint32_t d;
		if (c >= '0' && c <= '9')
			d = (uint32_t)(c - '0');
		else if (base == 16 && c >= 'a' && c <= 'f')
			d = (uint32_t)(c - 'a' + 10);
		else if (base == 16 && c >= 'A' && c <= 'F')
			d = (uint32_t)(c - 'A' + 10);
		else
			break;
		if (d >= base)
			return false;
		uint32_t next;
		if (__builtin_mul_overflow(value, base, &next)
			|| __builtin_add_overflow(next, d, &next))
			return false;	/* wider than 32 bits */
		value = next;
		digit = true;
		at++;
	}
	if (!digit)
		return false;
	*part = value;
	return true;
}


// inet_aton shapes: a.b.c.d, a.b.c (16 bits), a.b (24 bits), a (32
// bits). Only the last part may be wider than its byte.
static bool
_GMIPv4Literal(const char* host, uint32_t* into)
{
	uint32_t parts[4] = {0, 0, 0, 0};
	const char* at = host;
	int count = 0;
	while (true) {
		if (count == 4 || !_GMIPv4Part(at, &parts[count]))
			return false;
		count++;
		if (*at == '.') {
			at++;
			continue;
		}
		break;
	}
	if (*at != '\0')
		return false;
	// Each part but the last keeps only the bits its shape allows.
	for (int i = 0; i < count - 1; i++) {
		if (parts[i] > 0xff)
			return false;
	}
	// The last part may fill the rest of the address.
	uint32_t maxLast = count == 1
		? 0xffffffffu : 0xffffffffu >> (8 * (count - 1));
	if (parts[count - 1] > maxLast)
		return false;
	uint32_t value = parts[0];
	for (int i = 1; i < count - 1; i++)
		value = (value << 8) | parts[i];
	if (count > 1) {
		// The last part fills the bytes its shape leaves open:
		// a.b.c is a.b.0.c and a.b is a.0.0.b.
		value = (value << (8 * (5 - count))) | parts[count - 1];
	}
	*into = value;
	return true;
}


bool
GMHostIsBlocked(const std::string& hostIn)
{
	if (hostIn.empty())
		return false;
	// Trailing dot: "localhost." is the same machine as "localhost".
	std::string host = hostIn;
	if (host[host.size() - 1] == '.')
		host.erase(host.size() - 1);
	for (char& c : host)
		c = (char)tolower((unsigned char)c);

	// IPv6 hosts reach us bracketed (BUrl keeps the brackets); drop
	// them, no real name contains '[' or ']'.
	if (host[0] == '[' && host[host.size() - 1] == ']')
		host = host.substr(1, host.size() - 2);

	if (host == "localhost")
		return true;

	// IPv4, in every numeric spelling.
	uint32_t address;
	if (_GMIPv4Literal(host.c_str(), &address))
		return _GMIPv4IsLocal(address);

	// IPv6, including ::1, ::ffff:a.b.c.d and the "::a.b.c.d" shape.
	struct in6_addr six;
	if (inet_pton(AF_INET6, host.c_str(), &six) == 1)
		return _GMIPv6IsLocal(six);

	return false;
}


}	// namespace BPrivate
