/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the LGPL License.
 */


#include "DeskbarEntry.h"

#include <Bitmap.h>
#include <Directory.h>
#include <Entry.h>
#include <File.h>
#include <FindDirectory.h>
#include <InterfaceDefs.h>
#include <Node.h>
#include <NodeInfo.h>
#include <String.h>
#include <TranslationUtils.h>

#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>


namespace {


// Nearest-neighbour resize into an RGBA32 bitmap: the manifest icon
// arrives at web sizes; the node attrs want exactly 32 and 16.
BBitmap*
ResizeIcon(const BBitmap* source, int size)
{
	if (source == NULL || source->InitCheck() != B_OK)
		return NULL;

	color_space space = source->ColorSpace();
	if (space != B_RGBA32 && space != B_RGB32 && space != B_RGB24
		&& space != B_CMAP8)
		return NULL;

	BBitmap* target = new BBitmap(BRect(0, 0, size - 1, size - 1),
		B_RGBA32);
	if (target == NULL || target->InitCheck() != B_OK) {
		delete target;
		return NULL;
	}

	int srcWidth = (int)source->Bounds().Width() + 1;
	int srcHeight = (int)source->Bounds().Height() + 1;
	const uint8* srcBits = (const uint8*)source->Bits();
	int32 srcRow = source->BytesPerRow();
	uint8* dstBits = (uint8*)target->Bits();
	int32 dstRow = target->BytesPerRow();

	const color_map* palette = NULL;
	if (space == B_CMAP8)
		palette = system_colors();

	for (int y = 0; y < size; y++) {
		int sy = y * srcHeight / size;
		if (sy >= srcHeight)
			sy = srcHeight - 1;
		const uint8* srcRowBits = srcBits + sy * srcRow;
		uint8* dstRowBits = dstBits + y * dstRow;
		for (int x = 0; x < size; x++) {
			int sx = x * srcWidth / size;
			if (sx >= srcWidth)
				sx = srcWidth - 1;
			rgb_color color;
			if (space == B_CMAP8)
				color = palette->color_list[srcRowBits[sx]];
			else if (space == B_RGB24) {
				const uint8* p = srcRowBits + sx * 3;
				color.red = p[0];
				color.green = p[1];
				color.blue = p[2];
				color.alpha = 255;
			} else {
				const uint8* p = srcRowBits + sx * 4;
				if (space == B_RGBA32) {
					color.red = p[0];
					color.green = p[1];
					color.blue = p[2];
					color.alpha = p[3];
				} else {
					color.red = p[1];
					color.green = p[2];
					color.blue = p[3];
					color.alpha = 255;
				}
			}
			uint8* pixel = dstRowBits + x * 4;
			pixel[0] = color.red;
			pixel[1] = color.green;
			pixel[2] = color.blue;
			pixel[3] = color.alpha;
		}
	}
	return target;
}


void
StampIcon(BNode* node, const char* iconPath)
{
	if (iconPath == NULL || iconPath[0] == '\0')
		return;

	BFile file(iconPath, B_READ_ONLY);
	if (file.InitCheck() != B_OK)
		return;

	BBitmap* decoded = BTranslationUtils::GetBitmap(&file);
	if (decoded == NULL)
		return;

	BBitmap* large = ResizeIcon(decoded, B_LARGE_ICON);
	BBitmap* mini = ResizeIcon(decoded, B_MINI_ICON);
	delete decoded;

	if (large != NULL) {
		BNodeInfo info(node);
		info.SetIcon(large, B_LARGE_ICON);
	}
	if (mini != NULL) {
		BNodeInfo info(node);
		info.SetIcon(mini, B_MINI_ICON);
	}
	delete large;
	delete mini;
}


// The entry name is a file name inside the deskbar menu directory: a
// name with a separator or a dot component would place (or remove) the
// link elsewhere. It comes from a web app manifest.
static bool
IsSafeEntryName(const char* name)
{
	if (name == NULL || name[0] == '\0' || strlen(name) > 200)
		return false;
	if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0)
		return false;
	for (const char* c = name; *c != '\0'; c++) {
		if (*c == '/' || *c == '\\' || (unsigned char)*c < 0x20
			|| (unsigned char)*c == 0x7f)
			return false;
	}
	return true;
}


// Single-quoted shell word, so a path or an id stays one argument.
void
AppendShellWord(BString* into, const char* value)
{
	*into << "'";
	for (const char* c = value; *c != '\0'; c++) {
		if (*c == '\'')
			*into << "'\\''";
		else
			*into << *c;
	}
	*into << "'";
}


// A link of the old menu_entries directory that resolves at this
// binary: a moved or reinstalled NetPlus keeps its name.
bool
PointsAtNetPlus(BEntry* link)
{
	char self[PATH_MAX];
	ssize_t length = readlink("/proc/self/exe", self, sizeof(self) - 1);
	if (length <= 0)
		return false;
	self[length] = '\0';

	BPath path;
	if (link->GetPath(&path) != B_OK)
		return false;

	char target[PATH_MAX];
	length = readlink(path.Path(), target, sizeof(target) - 1);
	if (length <= 0)
		return false;
	target[length] = '\0';

	if (strcmp(target, self) == 0)
		return true;

	const char* targetName = strrchr(target, '/');
	const char* selfName = strrchr(self, '/');
	targetName = targetName != NULL ? targetName + 1 : target;
	selfName = selfName != NULL ? selfName + 1 : self;
	return strcmp(targetName, selfName) == 0;
}


} // namespace


status_t
DeskbarEntry::EntryDirectory(BPath* into, bool create)
{
	if (into == NULL)
		return B_BAD_VALUE;

	// The user Applications folder is one of the directories the system
	// menu descriptor aggregates, so the entry turns up under
	// Applications and the system menu stays in place. The old
	// settings/deskbar/menu_entries directory must never be created:
	// while it exists it takes the place of that descriptor.
	status_t error = find_directory(B_USER_DESKBAR_DIRECTORY, into, create);
	if (error != B_OK)
		return error;
	error = into->Append("Applications");
	if (error != B_OK)
		return error;
	if (create)
		create_directory(into->Path(), 0755);
	return B_OK;
}


void
DeskbarEntry::MigrateLegacyEntries()
{
	// One-time repair: the old install wrote its links into
	// <settings>/deskbar/menu_entries, a directory that stands in for
	// the system menu descriptor while it exists. Move our links into
	// the Applications folder and drop the directory when it holds
	// nothing else. One entry that is not ours leaves it all alone.
	BPath legacy;
	if (find_directory(B_USER_SETTINGS_DIRECTORY, &legacy, false) != B_OK)
		return;
	if (legacy.Append("deskbar") != B_OK
		|| legacy.Append("menu_entries") != B_OK)
		return;

	BEntry legacyEntry(legacy.Path());
	if (!legacyEntry.Exists() || !legacyEntry.IsDirectory())
		return;

	BDirectory directory(legacy.Path());
	if (directory.InitCheck() != B_OK)
		return;

	BEntry entry;
	while (directory.GetNextEntry(&entry) == B_OK) {
		if (!entry.IsSymLink() || !PointsAtNetPlus(&entry))
			return;
	}
	directory.Rewind();

	BPath destination;
	if (EntryDirectory(&destination, true) != B_OK)
		return;

	while (directory.GetNextEntry(&entry) == B_OK) {
		BPath linkPath;
		BPath newPath(destination);
		char name[B_FILE_NAME_LENGTH];
		if (entry.GetPath(&linkPath) != B_OK
			|| entry.GetName(name) != B_OK
			|| newPath.Append(name) != B_OK)
			continue;
		rename(linkPath.Path(), newPath.Path());
	}

	// Fails and so stops short when anything is left in the directory.
	rmdir(legacy.Path());
}


status_t
DeskbarEntry::WebAppStorePath(BPath* into)
{
	if (into == NULL)
		return B_BAD_VALUE;

	status_t error = find_directory(B_USER_SETTINGS_DIRECTORY, into,
		true);
	if (error != B_OK)
		return error;
	error = into->Append("NetPlus");
	if (error != B_OK)
		return error;
	create_directory(into->Path(), 0755);
	error = into->Append("webapps");
	if (error != B_OK)
		return error;
	create_directory(into->Path(), 0755);
	return B_OK;
}


status_t
DeskbarEntry::Create(const char* name, const char* id, const char* targetPath,
	const char* iconPath)
{
	if (!IsSafeEntryName(name) || id == NULL || id[0] == '\0'
		|| targetPath == NULL || targetPath[0] == '\0')
		return B_BAD_VALUE;

	BPath dir;
	status_t error = EntryDirectory(&dir, true);
	if (error != B_OK)
		return error;

	MigrateLegacyEntries();

	// Relinking an existing entry: drop the old one first, so a leftover
	// link is never written through onto its target.
	Remove(name);

	BDirectory directory(dir.Path());
	error = directory.InitCheck();
	if (error != B_OK)
		return error;

	// The Deskbar runs the entry's own file, and the roster hands a
	// resolved link over without its name, so the app id travels as an
	// argument the entry makes itself.
	BString script("#!/bin/sh\nexec ");
	AppendShellWord(&script, targetPath);
	script << " --pwa=";
	AppendShellWord(&script, id);
	script << '\n';

	BFile file;
	error = directory.CreateFile(name, &file, false);
	if (error != B_OK)
		return error;
	if (file.Write(script.String(), script.Length()) != script.Length()) {
		BEntry leftover(&directory, name, false);
		leftover.Remove();
		return B_ERROR;
	}
	error = file.SetPermissions(0755);
	if (error != B_OK)
		return error;

	if (iconPath != NULL && iconPath[0] != '\0') {
		// Stamped on the entry node, so the menu shows the app's
		// icon rather than the binary's.
		BEntry entry(&directory, name, false);
		if (entry.InitCheck() == B_OK) {
			entry_ref ref;
			if (entry.GetRef(&ref) == B_OK) {
				BNode node(&ref);
				if (node.InitCheck() == B_OK)
					StampIcon(&node, iconPath);
			}
		}
	}

	return B_OK;
}


status_t
DeskbarEntry::Remove(const char* name)
{
	if (!IsSafeEntryName(name))
		return B_BAD_VALUE;

	BPath dir;
	status_t error = EntryDirectory(&dir, false);
	if (error != B_OK)
		return error;

	BDirectory directory(dir.Path());
	error = directory.InitCheck();
	if (error != B_OK)
		return error;

	BEntry entry(&directory, name, false);
	if (entry.InitCheck() != B_OK || !entry.Exists())
		return B_ENTRY_NOT_FOUND;
	return entry.Remove();
}
