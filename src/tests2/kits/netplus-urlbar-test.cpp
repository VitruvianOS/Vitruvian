/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the LGPL License.
 */

// Unit tests for the URL bar's plain C++ helpers: input
// classification, display splitting and the suggestion model.

#include "HistoryStore.h"
#include "SuggestModel.h"
#include "UrlInput.h"

#include <catch2/catch_test_macros.hpp>

#include <stdio.h>
#include <string>
#include <utility>
#include <vector>


TEST_CASE("ClassifyUrlInput: URLs, search words and host shapes",
	"[netplus-urlbar]")
{
	std::string url;

	CHECK(ClassifyUrlInput("", &url) == kUrlInputNone);
	CHECK(ClassifyUrlInput("   ", &url) == kUrlInputNone);

	CHECK(ClassifyUrlInput("https://example.com/x", &url) == kUrlInputUrl);
	CHECK(url == "https://example.com/x");

	CHECK(ClassifyUrlInput("example.com", &url) == kUrlInputUrl);
	CHECK(url == "https://example.com");

	CHECK(ClassifyUrlInput("localhost:8080", &url) == kUrlInputUrl);
	CHECK(url == "https://localhost:8080");

	CHECK(ClassifyUrlInput("weather tomorrow", &url) == kUrlInputSearch);
	CHECK(ClassifyUrlInput("hello", &url) == kUrlInputSearch);
}


TEST_CASE("BuildSearchURL: percent-encodes the query", "[netplus-urlbar]")
{
	std::string url = BuildSearchURL("a b&c", 0);
	CHECK(url.find("%s") == std::string::npos);
	CHECK(url.find("a%20b%26c") != std::string::npos);
}


TEST_CASE("WrapWwwURL: inserts the www. label", "[netplus-urlbar]")
{
	CHECK(WrapWwwURL("https://example.com")
		== "https://www.example.com");
	CHECK(WrapWwwURL("https://www.example.com/x")
		== "https://www.example.com/x");
	CHECK(WrapWwwURL("https://deep.sub.example.com")
		== "https://deep.sub.example.com");
	CHECK(WrapWwwURL("https://localhost:8080")
		== "https://localhost:8080");
	CHECK(WrapWwwURL("https://example.com/a?b")
		== "https://www.example.com/a?b");
}


TEST_CASE("SplitURLForDisplay: credentials, eTLD+1 and IPv4",
	"[netplus-urlbar]")
{
	std::string scheme;
	std::string domain;
	std::string rest;

	SplitURLForDisplay("https://user:pass@example.com/path",
		&scheme, &domain, &rest);
	CHECK(scheme == "https://");
	CHECK(domain == "example.com");
	CHECK(rest == "/path");

	SplitURLForDisplay("https://deep.sub.example.com/p",
		&scheme, &domain, &rest);
	CHECK(scheme == "https://");
	CHECK(domain == "example.com");
	// The labels in front of the domain keep their trailing dot.
	CHECK(rest == "deep.sub./p");

	SplitURLForDisplay("http://192.168.0.1:8080/x",
		&scheme, &domain, &rest);
	CHECK(scheme == "http://");
	CHECK(domain == "192.168.0.1");
	CHECK(rest == ":8080/x");
}


TEST_CASE("SuggestModel: order and caps", "[netplus-urlbar]")
{
	std::vector<std::string> history;
	std::vector<std::string> titles;
	history.push_back("https://example.com/a");
	titles.push_back("A");
	history.push_back("https://example.com/b");
	titles.push_back("B");

	std::vector<std::pair<std::string, std::string> > bookmarks;
	std::vector<std::pair<std::string, std::string> > windows;
	for (int32_t i = 0; i < 5; i++) {
		char url[64];
		snprintf(url, sizeof(url), "https://example.com/b%ld",
			(long)i);
		bookmarks.push_back(std::make_pair(std::string(url), "B"));
		snprintf(url, sizeof(url), "https://example.com/w%ld",
			(long)i);
		windows.push_back(std::make_pair(std::string(url), "W"));
	}

	SuggestSources sources;
	sources.historyUrls = &history;
	sources.historyTitles = &titles;
	sources.bookmarks = &bookmarks;
	sources.windows = &windows;

	// Prefix rows keep source order and each source is capped at
	// two rows beyond the history ones.
	SuggestModel model;
	model.Update("https://example", sources);
	REQUIRE(model.Count() > 0);
	CHECK(model.MatchAt(0).text == "https://example.com/a");
	CHECK(model.MatchAt(0).kind == kSuggestHistory);
	CHECK(model.MatchAt(0).matchStart == 0);
	CHECK(model.MatchAt(1).text == "https://example.com/b");

	int32_t bookmarkRows = 0;
	int32_t windowRows = 0;
	for (int32_t i = 0; i < model.Count(); i++) {
		if (model.MatchAt(i).kind == kSuggestBookmark)
			bookmarkRows++;
		if (model.MatchAt(i).kind == kSuggestWindow)
			windowRows++;
	}
	CHECK(bookmarkRows == 2);
	CHECK(windowRows == 2);

	// A plain word gets the search row first; substring matches
	// come after the prefix ones and carry the matched run.
	history.clear();
	titles.clear();
	history.push_back("https://alpha.example/a");
	titles.push_back("Alpha");
	bookmarks.clear();
	windows.clear();
	model.Update("alpha", sources);
	REQUIRE(model.Count() >= 2);
	CHECK(model.MatchAt(0).kind == kSuggestSearch);
	CHECK(model.MatchAt(0).text == "alpha");
	CHECK(model.MatchAt(1).kind == kSuggestHistory);
	CHECK(model.MatchAt(1).matchStart == 8);
	CHECK(model.MatchAt(1).matchLength == 5);

	// The typed URL itself is never a suggestion, and the total
	// never exceeds kMaxMatches.
	history.clear();
	titles.clear();
	history.push_back("https://example.com/a");
	titles.push_back("A");
	for (int32_t i = 0; i < 12; i++) {
		char url[64];
		snprintf(url, sizeof(url), "https://example.com/%ld",
			(long)i);
		history.push_back(url);
		titles.push_back("");
	}
	model.Update("https://example.com/a", sources);
	for (int32_t i = 0; i < model.Count(); i++)
		CHECK(model.MatchAt(i).text != "https://example.com/a");
	model.Update("example", sources);
	CHECK(model.Count() <= SuggestModel::kMaxMatches);
}


TEST_CASE("HistoryStore: Add, SetTitle and Remove", "[netplus-urlbar]")
{
	HistoryStore store;
	store.Add("https://one.example", "One");
	store.Add("https://two.example");
	REQUIRE((int32_t)store.Entries().size() == 2);
	CHECK(store.Entries()[0] == "https://two.example");
	CHECK(std::string(store.TitleAt(0)).empty());
	CHECK(std::string(store.TitleAt(1)) == "One");

	store.SetTitle("https://two.example", "Two");
	CHECK(std::string(store.TitleAt(0)) == "Two");

	// A repeat of the top entry only moves the title.
	store.Add("https://two.example", "Two again");
	REQUIRE((int32_t)store.Entries().size() == 2);
	CHECK(std::string(store.TitleAt(0)) == "Two again");

	store.Remove("https://two.example");
	REQUIRE((int32_t)store.Entries().size() == 1);
	CHECK(store.Entries()[0] == "https://one.example");

	// The cap keeps the newest entries only.
	for (int32_t i = 0; i < 30; i++) {
		char url[64];
		snprintf(url, sizeof(url), "https://n%ld.example", (long)i);
		store.Add(url);
	}
	CHECK((int32_t)store.Entries().size() == HistoryStore::kMaxEntries);
}
