/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the LGPL License.
 */


#include "HistoryStore.h"


void
HistoryStore::Add(const char* url, const char* title)
{
	if (url == NULL || url[0] == '\0')
		return;

	if (!fEntries.empty() && fEntries.front() == url) {
		// Same top entry: only the title moves.
		if (title != NULL)
			fTitles.front() = title;
		return;
	}

	fEntries.insert(fEntries.begin(), url);
	fTitles.insert(fTitles.begin(), title != NULL ? title : "");
	while ((int32_t)fEntries.size() > kMaxEntries) {
		fEntries.pop_back();
		fTitles.pop_back();
	}
}


void
HistoryStore::SetTitle(const char* url, const char* title)
{
	if (url == NULL)
		return;

	for (int32_t i = 0; i < (int32_t)fEntries.size(); i++) {
		if (fEntries[i] == url) {
			fTitles[i] = title != NULL ? title : "";
			return;
		}
	}
}


void
HistoryStore::Remove(const char* url)
{
	if (url == NULL)
		return;

	for (int32_t i = (int32_t)fEntries.size() - 1; i >= 0; i--) {
		if (fEntries[i] == url) {
			fEntries.erase(fEntries.begin() + i);
			fTitles.erase(fTitles.begin() + i);
		}
	}
}


int32_t
HistoryStore::Count() const
{
	return (int32_t)fEntries.size();
}


const char*
HistoryStore::At(int32_t index) const
{
	if (index < 0 || index >= (int32_t)fEntries.size())
		return NULL;
	return fEntries[index].c_str();
}


const char*
HistoryStore::TitleAt(int32_t index) const
{
	if (index < 0 || index >= (int32_t)fTitles.size())
		return "";
	return fTitles[index].c_str();
}


const std::vector<std::string>&
HistoryStore::Entries() const
{
	return fEntries;
}
