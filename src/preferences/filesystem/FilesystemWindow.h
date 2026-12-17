/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */
#ifndef _FILESYSTEM_WINDOW_H
#define _FILESYSTEM_WINDOW_H


#include <Window.h>


class FilesystemView;


class FilesystemWindow : public BWindow {
public:
								FilesystemWindow(
									const char* selectMountPoint = NULL);
	virtual						~FilesystemWindow();

	virtual	bool				QuitRequested();

private:
			FilesystemView*	fView;
};


#endif	// _FILESYSTEM_WINDOW_H
