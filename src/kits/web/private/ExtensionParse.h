/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */

#ifndef EXTENSION_PARSE_H
#define EXTENSION_PARSE_H

#include <string>
#include <vector>

namespace BPrivate {

// Userscript header fields, plain so the parser stays library-free.
struct UserScriptHeader {
	std::vector<std::string>	match;
	std::string					name;
	std::string					version;
	std::string					licence;
	std::string					description;
	// true unless the header says document-end or document-idle.
	bool						atDocumentStart = true;
	bool						usesGM = false;
};

bool		_HostMatches(const std::string& patternHost,
				const std::string& host);
bool		_PathMatches(const std::string& pattern,
				const std::string& path);
std::string	_StripPort(const std::string& authority);
bool		WebExtensionMatchPattern(const char* pattern, const char* url);
bool		_IsSafeExtensionID(const char* id);
bool		_IsSafeRelativeName(const std::string& name);
bool		_HasControlChar(const std::string& value);
bool		_IsSafeEntryName(const char* name);
void		_ParseUserScriptHeader(const std::string& source,
				UserScriptHeader* into);
std::string	_EscapeStateValue(const std::string& in);
std::string	_UnescapeStateValue(const std::string& in);
std::string	_HostOf(const std::string& url);
bool		_IsSafeGMKey(const char* key);

}	// namespace BPrivate

#endif	// EXTENSION_PARSE_H
