/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */

// Extension-side pure parsers: match patterns, userscript headers,
// name and key safety, state escaping. Standard library only, so the
// fuzz harnesses can link them without the web kit.

#include "ExtensionParse.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <sstream>

namespace BPrivate {


//	#pragma mark - Match patterns


bool
_HostMatches(const std::string& patternHost, const std::string& host)
{
	if (patternHost == "*")
		return !host.empty();
	if (patternHost.rfind("*.", 0) == 0) {
		std::string suffix = patternHost.substr(2);
		if (host == suffix)
			return true;
		if (host.size() > suffix.size() + 1) {
			size_t pos = host.size() - suffix.size() - 1;
			if (host[pos] == '.'
				&& host.compare(pos + 1, suffix.size(), suffix) == 0)
				return true;
		}
		return false;
	}
	return host == patternHost;
}


bool
_PathMatches(const std::string& pattern, const std::string& path)
{
	// Glob with '*'; anchored at both ends.
	size_t pi = 0;
	size_t si = 0;
	size_t star = std::string::npos;
	size_t starSi = 0;
	while (si < path.size()) {
		if (pi < pattern.size() && pattern[pi] == path[si]) {
			pi++;
			si++;
			continue;
		}
		if (pi < pattern.size() && pattern[pi] == '*') {
			star = pi++;
			starSi = si;
			continue;
		}
		if (star != std::string::npos) {
			pi = star + 1;
			si = ++starSi;
			continue;
		}
		return false;
	}
	while (pi < pattern.size() && pattern[pi] == '*')
		pi++;
	return pi == pattern.size();
}


std::string
_StripPort(const std::string& authority)
{
	size_t colon = authority.rfind(':');
	if (colon == std::string::npos)
		return authority;
	size_t bracket = authority.find(']');
	if (bracket != std::string::npos && bracket < colon)
		return authority.substr(0, colon);
	if (bracket == std::string::npos)
		return authority.substr(0, colon);
	return authority;
}


bool
WebExtensionMatchPattern(const char* pattern, const char* url)
{
	if (pattern == NULL || url == NULL)
		return false;
	std::string p(pattern);
	std::string u(url);
	if (p == "<all_urls>")
		return u.rfind("http://", 0) == 0 || u.rfind("https://", 0) == 0
			|| u.rfind("file://", 0) == 0;

	// scheme://host[:port]/path[*query][#frag]
	size_t schemeEnd = u.find("://");
	if (schemeEnd == std::string::npos)
		return false;
	std::string scheme = u.substr(0, schemeEnd);
	size_t authStart = schemeEnd + 3;
	size_t pathStart = u.find('/', authStart);
	std::string authority = pathStart == std::string::npos
		? u.substr(authStart) : u.substr(authStart, pathStart - authStart);
	std::string path = pathStart == std::string::npos
		? "/" : u.substr(pathStart);
	size_t cut = path.find_first_of("?#");
	if (cut != std::string::npos)
		path = path.substr(0, cut);

	size_t at = authority.rfind('@');
	if (at != std::string::npos)
		authority = authority.substr(at + 1);
	std::string host = _StripPort(authority);

	size_t pSchemeEnd = p.find("://");
	if (pSchemeEnd == std::string::npos)
		return false;
	std::string pScheme = p.substr(0, pSchemeEnd);
	if (pScheme != "*" && pScheme != scheme)
		return false;
	size_t pAuthStart = pSchemeEnd + 3;
	size_t pPathStart = p.find('/', pAuthStart);
	std::string pAuthority = pPathStart == std::string::npos
		? p.substr(pAuthStart) : p.substr(pAuthStart, pPathStart - pAuthStart);
	std::string pPath = pPathStart == std::string::npos
		? "/" : p.substr(pPathStart);
	return _HostMatches(pAuthority, host)
		&& _PathMatches(pPath, path);
}


//	#pragma mark - Names and keys


/*!	An extension id is used as a directory name under the user root: only
	letters, digits, '.', '_' and '-', and no leading dot, so that no id
	reaches outside it or hides as a dot directory.
*/
bool
_IsSafeExtensionID(const char* id)
{
	if (id == NULL || id[0] == '\0' || id[0] == '.')
		return false;
	for (const char* c = id; *c != '\0'; c++) {
		if (!isalnum((unsigned char)*c) && *c != '.' && *c != '_'
			&& *c != '-')
			return false;
	}
	return true;
}


// A manifest-supplied file name stays inside its extension folder: no
// absolute path, no ".." component and no control character (a NUL
// would truncate the open path away from the checked one).
bool
_IsSafeRelativeName(const std::string& name)
{
	if (name.empty() || name[0] == '/' || name[0] == '\\'
		|| name.find('\\') != std::string::npos
		|| _HasControlChar(name))
		return false;
	size_t start = 0;
	while (true) {
		size_t slash = name.find('/', start);
		size_t end = slash == std::string::npos ? name.size() : slash;
		if (name.substr(start, end - start) == "..")
			return false;
		if (slash == std::string::npos)
			return true;
		start = slash + 1;
	}
}


// Ids and keys are written to files line by line and embedded in the
// script wrapper; control characters would corrupt both.
bool
_HasControlChar(const std::string& value)
{
	for (char c : value) {
		if ((unsigned char)c < 0x20 || c == 0x7f)
			return true;
	}
	return false;
}


// A directory name under the user root: no separators and no leading
// dot, so no name reaches outside it or hides as a dot directory.
// Spaces are allowed (GM access needs the stricter id above).
bool
_IsSafeEntryName(const char* name)
{
	if (name == NULL || name[0] == '\0' || name[0] == '.')
		return false;
	return !_HasControlChar(name) && strchr(name, '/') == NULL
		&& strchr(name, '\\') == NULL;
}


// GM storage is for preferences: keys name a line each (so no control
// characters and no " = " inside), values stay well under the rewrite.
static const size_t kGMKeyLimit = 256;

bool
_IsSafeGMKey(const char* key)
{
	return key != NULL && key[0] != '\0' && strlen(key) <= kGMKeyLimit
		&& !_HasControlChar(key) && strstr(key, " = ") == NULL;
}


//	#pragma mark - Userscript header


// // ==UserScript== ... // ==/UserScript== (// ==End== also closes it).
void
_ParseUserScriptHeader(const std::string& source, UserScriptHeader* into)
{
	std::istringstream lines(source);
	std::string line;
	bool inHeader = false;
	while (std::getline(lines, line)) {
		// CRLF scripts keep carriage returns on the line; the
		// header is line-oriented text, drop them wherever they sit.
		if (line.find('\r') != std::string::npos)
			line.erase(std::remove(line.begin(), line.end(), '\r'),
				line.end());
		if (!inHeader) {
			if (line.find("// ==UserScript==") == 0)
				inHeader = true;
			continue;
		}
		if (line.find("// ==/UserScript==") == 0
			|| line.find("// ==End==") == 0)
			break;
		if (line.find("// @") != 0)
			continue;
		std::string rest = line.substr(4);
		size_t space = rest.find_first_of(" \t");
		if (space == std::string::npos)
			continue;
		std::string key = rest.substr(0, space);
		std::string value = rest.substr(space + 1);
		while (!value.empty() && (value[0] == ' ' || value[0] == '\t'))
			value.erase(0, 1);
		if (key == "match")
			into->match.push_back(value);
		else if (key == "run-at")
			into->atDocumentStart
				= value != "document-end" && value != "document-idle";
		else if (key == "name" && into->name.empty())
			into->name = value;
		else if (key == "version" && into->version.empty())
			into->version = value;
		else if (key == "licence" || key == "license") {
			if (into->licence.empty())
				into->licence = value;
		} else if (key == "description"
			&& into->description.empty())
			into->description = value;
		else if (key == "grant") {
			if (value != "none")
				into->usesGM = true;
		}
	}
}


//	#pragma mark - State escaping


std::string
_EscapeStateValue(const std::string& in)
{
	std::string out;
	for (char c : in) {
		if (c == '\n')
			out += "\\n";
		else if (c == '\\')
			out += "\\\\";
		else
			out += c;
	}
	return out;
}


std::string
_UnescapeStateValue(const std::string& in)
{
	std::string out;
	for (size_t i = 0; i < in.size(); i++) {
		if (in[i] == '\\' && i + 1 < in.size()) {
			i++;
			out += in[i] == 'n' ? '\n' : in[i];
			continue;
		}
		out += in[i];
	}
	return out;
}


//	#pragma mark - URL host


std::string
_HostOf(const std::string& url)
{
	size_t schemeEnd = url.find("://");
	if (schemeEnd == std::string::npos)
		return std::string();
	size_t authStart = schemeEnd + 3;
	size_t pathStart = url.find('/', authStart);
	std::string authority = pathStart == std::string::npos
		? url.substr(authStart) : url.substr(authStart, pathStart - authStart);
	size_t at = authority.rfind('@');
	if (at != std::string::npos)
		authority = authority.substr(at + 1);
	return _StripPort(authority);
}


}	// namespace BPrivate
