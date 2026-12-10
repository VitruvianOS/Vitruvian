/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the LGPL License.
 */


#include "SuggestModel.h"
#include "UrlInput.h"

#include <ctype.h>


static std::string
_Lower(const std::string& text)
{
	std::string lowered;
	lowered.reserve(text.size());
	for (size_t i = 0; i < text.size(); i++)
		lowered += (char)tolower((unsigned char)text[i]);
	return lowered;
}


static std::string
_Trim(const char* text)
{
	if (text == NULL)
		return std::string();

	std::string value(text);
	size_t start = value.find_first_not_of(" \t\r\n");
	if (start == std::string::npos)
		return std::string();
	size_t end = value.find_last_not_of(" \t\r\n");
	return value.substr(start, end - start + 1);
}


int32_t
SuggestModel::Update(const char* input, const SuggestSources& sources)
{
	fMatches.clear();

	std::string trimmed = _Trim(input);
	std::string needle = _Lower(trimmed);
	if (needle.empty())
		return 0;

	// Candidates in source order: history (most recent first), then
	// bookmarks, then windows.
	std::vector<SuggestMatch> candidates;

	if (sources.historyUrls != NULL) {
		for (size_t i = 0; i < sources.historyUrls->size(); i++) {
			SuggestMatch match;
			match.text = (*sources.historyUrls)[i];
			match.historyIndex = (int32_t)i;
			match.kind = kSuggestHistory;
			match.matchStart = -1;
			match.matchLength = -1;
			if (sources.historyTitles != NULL
				&& i < sources.historyTitles->size()) {
				match.title = (*sources.historyTitles)[i];
			}
			candidates.push_back(match);
		}
	}

	const std::vector<std::pair<std::string, std::string> >* lists[2]
		= { sources.bookmarks, sources.windows };
	SuggestKind kinds[2] = { kSuggestBookmark, kSuggestWindow };
	for (int32_t list = 0; list < 2; list++) {
		if (lists[list] == NULL)
			continue;
		for (size_t i = 0; i < lists[list]->size(); i++) {
			SuggestMatch match;
			match.text = (*lists[list])[i].first;
			match.title = (*lists[list])[i].second;
			match.historyIndex = -1;
			match.kind = kinds[list];
			match.matchStart = -1;
			match.matchLength = -1;
			candidates.push_back(match);
		}
	}

	// Ranking: prefix matches first, substring after, source order
	// kept inside each group.
	std::vector<SuggestMatch> prefix;
	std::vector<SuggestMatch> substring;
	for (size_t i = 0; i < candidates.size(); i++) {
		SuggestMatch match = candidates[i];
		std::string lowered = _Lower(match.text);

		// The typed text itself is not a suggestion.
		if (lowered == needle)
			continue;

		int32_t start = (int32_t)lowered.find(needle);
		if (start < 0)
			continue;
		match.matchStart = start;
		match.matchLength = (int32_t)needle.size();

		if (start == 0)
			prefix.push_back(match);
		else
			substring.push_back(match);
	}

	// The search row leads for plain words.
	if (ClassifyUrlInput(trimmed.c_str(), NULL) == kUrlInputSearch) {
		SuggestMatch match;
		match.text = trimmed;
		match.historyIndex = -1;
		match.kind = kSuggestSearch;
		match.matchStart = -1;
		match.matchLength = -1;
		fMatches.push_back(match);
	}

	// Caps: few window and bookmark rows, kMaxMatches rows total.
	int32_t bookmarkRows = 0;
	int32_t windowRows = 0;
	const std::vector<SuggestMatch>* groups[2] = { &prefix, &substring };
	for (int32_t pass = 0; pass < 2; pass++) {
		const std::vector<SuggestMatch>& group = *groups[pass];
		for (size_t i = 0; i < group.size(); i++) {
			const SuggestMatch& match = group[i];
			if ((int32_t)fMatches.size() >= kMaxMatches)
				break;
			if (match.kind == kSuggestBookmark && bookmarkRows >= 2)
				continue;
			if (match.kind == kSuggestWindow && windowRows >= 2)
				continue;
			if (match.kind == kSuggestBookmark)
				bookmarkRows++;
			else if (match.kind == kSuggestWindow)
				windowRows++;
			fMatches.push_back(match);
		}
	}

	if ((int32_t)fMatches.size() > kMaxMatches)
		fMatches.resize(kMaxMatches);
	return (int32_t)fMatches.size();
}


int32_t
SuggestModel::Count() const
{
	return (int32_t)fMatches.size();
}


const SuggestMatch&
SuggestModel::MatchAt(int32_t index) const
{
	static const SuggestMatch kEmpty
		= { std::string(), -1, kSuggestHistory, std::string(), -1, -1 };
	if (index < 0 || index >= (int32_t)fMatches.size())
		return kEmpty;
	return fMatches[index];
}
