/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the LGPL License.
 */
#ifndef _URL_INPUT_H
#define _URL_INPUT_H


#include <stdint.h>
#include <string>


enum UrlInputKind {
	kUrlInputNone,
		// empty input
	kUrlInputUrl,
		// navigable as typed or after adding https://
	kUrlInputSearch,
		// hand to the search engine
};


struct SearchEngine {
	const char*	name;
	const char*	urlTemplate;
		// %s stands for the percent-encoded query
};


int32_t				CountSearchEngines();
const SearchEngine&	SearchEngineAt(int32_t index);


// Classifies bar input the way browsers do: a scheme (known or with
// //) or a recognizable host.tld shape is a URL, anything else is a
// search query. Canonical URLs come back with the scheme added.
UrlInputKind		ClassifyUrlInput(const char* text,
						std::string* canonicalUrl);


// Builds the engine's search URL for query, percent-encoded.
std::string			BuildSearchURL(const char* query, int32_t engine);
std::string			BuildSearchURL(const char* query,
						const std::string& urlTemplate);


// Drops "user:pass@" between scheme:// and the first '/'; anything
// else comes back unchanged. Display and edit states never show the
// credentials part of a URL.
std::string			StripURLCredentials(const char* url);


// Splits url for the bar's display state: scheme is "scheme://" or
// "", domain is the registrable host (whole host for IPv4, [IPv6],
// localhost and hosts with at most two labels, else the last two
// labels), rest holds the labels in front of the domain plus the
// port, path, query and fragment. The host stays ASCII; punycode is
// never decoded.
void				SplitURLForDisplay(const char* url,
						std::string* scheme, std::string* domain,
						std::string* rest);


// Ctrl+Enter rule: a two-label host that does not start with "www."
// gets it inserted after the scheme.
std::string			WrapWwwURL(const char* canonicalUrl);


#endif // _URL_INPUT_H
