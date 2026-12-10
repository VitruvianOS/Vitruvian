/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the LGPL License.
 */
#ifndef _SUGGEST_MODEL_H
#define _SUGGEST_MODEL_H


#include <stdint.h>
#include <string>
#include <utility>
#include <vector>


enum SuggestKind {
	kSuggestSearch,
	kSuggestHistory,
	kSuggestBookmark,
	kSuggestWindow
};


struct SuggestMatch {
	std::string	text;
		// KEPT: URL, or query for kSuggestSearch
	int32_t		historyIndex;
		// KEPT: -1 when not history
	SuggestKind	kind;
	std::string	title;
		// may be empty
	int32_t		matchStart;
		// matched run in text, -1 for search
	int32_t		matchLength;
};


struct SuggestSources {
	const std::vector<std::string>*	historyUrls;
		// may be NULL
	const std::vector<std::string>*	historyTitles;
		// parallel, may be NULL
	const std::vector<std::pair<std::string, std::string> >*	bookmarks;
		// url, title
	const std::vector<std::pair<std::string, std::string> >*	windows;
		// url, title
};


/*!	Autocomplete matches for the URL bar: entries that prefix-match
	the input first, substring matches after, most recent first
	inside each group; the search row leads for plain words. Plain
	C++ so a host test covers the ranking without BViews.
*/
class SuggestModel {
public:
	static const int32_t kMaxMatches = 8;

			int32_t			Update(const char* input,
								const SuggestSources& sources);

			int32_t			Count() const;
			const SuggestMatch&	MatchAt(int32_t index) const;

private:
			std::vector<SuggestMatch>	fMatches;
};


#endif // _SUGGEST_MODEL_H
