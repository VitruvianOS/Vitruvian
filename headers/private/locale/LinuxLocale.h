/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */
#ifndef _LINUX_LOCALE_H
#define _LINUX_LOCALE_H


#include <ctype.h>
#include <string.h>

#include <string>


namespace BPrivate {


// Maps an ICU language ID (zh_Hant_HK, pt_BR, de) to a glibc locale name.
static inline std::string
linux_locale_for_language(const char* id)
{
	std::string language;
	std::string script;
	std::string country;
	int part = 0;
	for (const char* p = id; ; p++) {
		const char* end = strchr(p, '_');
		std::string token(p, end != NULL ? (size_t)(end - p) : strlen(p));
		if (part == 0)
			language = token;
		else if (token.length() == 4)
			script = token;
		else if (token.length() == 2 && country.empty())
			country = token;
		part++;
		if (end == NULL)
			break;
		p = end;
	}

	if (country.empty()) {
		if (language == "zh")
			country = script == "Hant" ? "TW" : "CN";
		else if (language.length() >= 2) {
			const char* c = NULL;
			int key = (tolower(language[0]) << 8) | tolower(language[1]);
			switch (key) {
				case 'be': c = "BY"; break;
				case 'cs': c = "CZ"; break;
				case 'da': c = "DK"; break;
				case 'el': c = "GR"; break;
				case 'en': c = "GB"; break;
				case 'hi': c = "IN"; break;
				case 'ja': c = "JP"; break;
				case 'ko': c = "KR"; break;
				case 'nb': c = "NO"; break;
				case 'pa': c = "PK"; break;
				case 'sv': c = "SE"; break;
				case 'uk': c = "UA"; break;
				case 'de': case 'es': case 'fi': case 'fr': case 'hr':
				case 'hu': case 'it': case 'lt': case 'nl': case 'pl':
				case 'pt': case 'ro': case 'ru': case 'sk':
					for (size_t i = 0; i < language.length(); i++)
						country += (char)toupper(language[i]);
					break;
			}
			if (c != NULL)
				country = c;
		}
	} else if (language == "zh" && country == "MO") {
		country = "HK";	// glibc has no zh_MO
	}

	std::string result(language);
	if (!country.empty())
		result += "_" + country;
	result += ".UTF-8";
	return result;
}


}	// namespace BPrivate


#endif	// _LINUX_LOCALE_H
