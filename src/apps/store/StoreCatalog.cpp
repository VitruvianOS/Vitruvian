/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */

#include "StoreCatalog.h"

#include <File.h>
#include <Message.h>

#include <Json.h>

#include <Directory.h>
#include <Entry.h>
#include <Path.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>


//	#pragma mark - StoreEntry


StoreEntry::StoreEntry()
	:
	fRequires(2),
	fPackages(4),
	fSuites(2)
{
}


StoreEntry::~StoreEntry()
{
}


bool
StoreEntry::AvailableOnSystem() const
{
	const BString& suite = StoreCatalog::SystemSuite();
	if (fSuites.CountItems() == 0 || suite.IsEmpty())
		return true;
	for (int32 i = 0; i < fSuites.CountItems(); i++) {
		if (*fSuites.ItemAt(i) == suite)
			return true;
	}
	return false;
}


bool
StoreEntry::IsValid() const
{
	if (fId.IsEmpty() || fName.IsEmpty())
		return false;

	// Only the three catalog kinds exist; anything else is rejected so
	// the page can never render a library or dev package.
	return fKind == "app" || fKind == "component" || fKind == "data";
}


static int32
_kindRank(const BString& kind)
{
	// Components first (installing an app may pull one), then apps,
	// then data.
	if (kind == "component")
		return 0;
	if (kind == "app")
		return 1;
	return 2;
}


int32
StoreEntry::Compare(const StoreEntry* a, const StoreEntry* b)
{
	int32 rankA = _kindRank(a->fKind);
	int32 rankB = _kindRank(b->fKind);
	if (rankA != rankB)
		return rankA < rankB ? -1 : 1;

	int32 result = strcasecmp(a->fName.String(), b->fName.String());
	if (result != 0)
		return result;
	return strcmp(a->fId.String(), b->fId.String());
}


//	#pragma mark - StoreCatalog


StoreCatalog::StoreCatalog()
	:
	fEntries(32)
{
}


StoreCatalog::~StoreCatalog()
{
	// fEntries owns the items.
}


static void
_readStrings(const BMessage& array, BObjectList<BString, true>& target)
{
	BString name;
	BString value;
	for (int32 i = 0; ; i++) {
		name.SetToFormat("%" B_PRId32, i);
		if (array.FindString(name.String(), &value) != B_OK)
			break;
		if (!value.IsEmpty())
			target.AddItem(new BString(value));
	}
}


status_t
StoreCatalog::LoadFrom(const char* path)
{
	BFile file(path, B_READ_ONLY);
	status_t status = file.InitCheck();
	if (status != B_OK)
		return status;

	off_t size = 0;
	if (file.GetSize(&size) != B_OK || size <= 0 || size > 4 * 1024 * 1024)
		return B_BAD_DATA;

	BString data;
	char* buffer = data.LockBuffer(size + 1);
	if (buffer == NULL)
		return B_NO_MEMORY;
	ssize_t read = file.Read(buffer, size);
	buffer[read > 0 ? read : 0] = '\0';
	data.UnlockBuffer(read > 0 ? read : 0);
	if (read <= 0)
		return B_IO_ERROR;

	return LoadFromData(data.String());
}


status_t
StoreCatalog::LoadFromData(const char* json)
{
	BMessage root;
	status_t status = BJson::Parse(json, root);
	if (status != B_OK)
		return status;

	BMessage entries;
	if (root.FindMessage("entries", &entries) != B_OK)
		return B_BAD_DATA;

	fEntries.MakeEmpty();

	BString name;
	BMessage object;
	for (int32 i = 0; ; i++) {
		name.SetToFormat("%" B_PRId32, i);
		if (entries.FindMessage(name.String(), &object) != B_OK)
			break;

		StoreEntry* item = new StoreEntry();
		object.FindString("id", &item->fId);
		object.FindString("kind", &item->fKind);
		object.FindString("name", &item->fName);
		object.FindString("summary", &item->fSummary);
		object.FindString("category", &item->fCategory);
		object.FindString("icon", &item->fIcon);

		BMessage list;
		if (object.FindMessage("packages", &list) == B_OK)
			_readStrings(list, item->fPackages);
		if (object.FindMessage("requires", &list) == B_OK)
			_readStrings(list, item->fRequires);

		if (object.FindMessage("suites", &list) == B_OK)
			_readStrings(list, item->fSuites);

		if (item->IsValid())
			fEntries.AddItem(item);
		else
			delete item;
	}

	fEntries.SortItems((int32 (*)(const StoreEntry*, const StoreEntry*))
		&StoreEntry::Compare);
	return B_OK;
}


StoreEntry*
StoreCatalog::FindById(const char* id) const
{
	if (id == NULL)
		return NULL;

	for (int32 i = 0; i < fEntries.CountItems(); i++) {
		StoreEntry* entry = fEntries.ItemAt(i);
		if (entry->fId == id)
			return entry;
	}
	return NULL;
}


//	#pragma mark - System suite


static const char* const kRepoHost = "repo.v-os.dev";


static BString
_firstWord(const char* text)
{
	while (*text == ' ' || *text == '\t')
		text++;
	const char* end = text;
	while (*end != '\0' && *end != ' ' && *end != '\t' && *end != '\n')
		end++;
	return BString(text, end - text);
}


// deb822: a stanza with a repo URI gives its first Suites: value.
static BString
_suiteFromSources(const char* path)
{
	FILE* file = fopen(path, "r");
	if (file == NULL)
		return BString();

	BString suite;
	bool match = false;
	char line[1024];
	for (;;) {
		bool more = fgets(line, sizeof(line), file) != NULL;
		if (!more || line[0] == '\n' || line[0] == '\r') {
			if (match && !suite.IsEmpty())
				break;
			match = false;
			suite = "";
			if (!more)
				break;
			continue;
		}
		if (strncasecmp(line, "URIs:", 5) == 0) {
			if (strstr(line, kRepoHost) != NULL)
				match = true;
		} else if (strncasecmp(line, "Suites:", 7) == 0)
			suite = _firstWord(line + 7);
	}
	fclose(file);
	return match ? suite : BString();
}


// One-line format: deb [opts] <uri> <suite> ...
static BString
_suiteFromList(const char* path)
{
	FILE* file = fopen(path, "r");
	if (file == NULL)
		return BString();

	BString suite;
	char line[1024];
	while (suite.IsEmpty() && fgets(line, sizeof(line), file) != NULL) {
		const char* p = line;
		while (*p == ' ' || *p == '\t')
			p++;
		if (strncmp(p, "deb", 3) != 0 || (p[3] != ' ' && p[3] != '\t'))
			continue;
		p += 3;
		while (*p == ' ' || *p == '\t')
			p++;
		if (*p == '[') {
			const char* close = strchr(p, ']');
			if (close == NULL)
				continue;
			p = close + 1;
		}
		BString uri = _firstWord(p);
		if (uri.FindFirst(kRepoHost) < 0)
			continue;
		p += uri.Length();
		while (*p == ' ' || *p == '\t')
			p++;
		suite = _firstWord(p);
	}
	fclose(file);
	return suite;
}


/*static*/ const BString&
StoreCatalog::SystemSuite()
{
	static bool detected = false;
	static BString suite;
	if (detected)
		return suite;
	detected = true;

	BDirectory directory("/etc/apt/sources.list.d");
	BEntry entry;
	while (suite.IsEmpty() && directory.GetNextEntry(&entry) == B_OK) {
		BPath path;
		if (entry.GetPath(&path) != B_OK)
			continue;
		BString name(path.Leaf());
		if (name.IEndsWith(".sources"))
			suite = _suiteFromSources(path.Path());
		else if (name.IEndsWith(".list"))
			suite = _suiteFromList(path.Path());
	}
	if (suite.IsEmpty())
		suite = _suiteFromList("/etc/apt/sources.list");
	return suite;
}
