/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the LGPL License.
 */
#ifndef _DESKBAR_ENTRY_H
#define _DESKBAR_ENTRY_H


#include <Path.h>
#include <SupportDefs.h>


/*!	The Deskbar Applications menu is a directory of entries, one per
	app, each run as its own file. An installed PWA is a small launcher
	named after the app that re-runs NetPlus with --pwa=<id>: the roster
	resolves a link to its target before launch, so the entry cannot
	pass its identity any other way. The entry node carries the
	manifest icon.
*/
class DeskbarEntry {
public:
	static	status_t	EntryDirectory(BPath* into, bool create);

			// <user settings>/NetPlus/webapps: where the store keeps
			// its records and cached icons.
	static	status_t	WebAppStorePath(BPath* into);

			// Moves the links the old install left in
			// settings/deskbar/menu_entries into the Applications
			// folder and drops that directory; a no-op otherwise.
	static	void		MigrateLegacyEntries();

			// Writes the launcher for id (from the store) running
			// targetPath, and, when iconPath is given (a PNG),
			// stamps it onto the entry node.
	static	status_t	Create(const char* name, const char* id,
							const char* targetPath, const char* iconPath);
	static	status_t	Remove(const char* name);
};


#endif // _DESKBAR_ENTRY_H
