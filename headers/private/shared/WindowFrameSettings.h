/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */
#ifndef _WINDOW_FRAME_SETTINGS_H
#define _WINDOW_FRAME_SETTINGS_H


#include <Directory.h>
#include <Layout.h>
#include <File.h>
#include <FindDirectory.h>
#include <Message.h>
#include <Path.h>
#include <Screen.h>
#include <String.h>
#include <Window.h>


namespace BPrivate {


// Window frames live in one small file per window under the user
// settings directory.
static inline bool
_WindowFramePath(const char* name, BPath& path)
{
	if (find_directory(B_USER_SETTINGS_DIRECTORY, &path) != B_OK)
		return false;
	BString file(name);
	file << "_window_frame";
	return path.Append(file.String()) == B_OK;
}


// Places the window at its saved frame, clamped to the screen and the
// window's size limits; centers it when nothing was saved, at the larger
// of 'defaultSize' and the layout's preferred size. Without 'resizable'
// only the position is restored.
static inline void
RestoreWindowFrame(BWindow* window, const char* name, BSize defaultSize
	= BSize(0, 0), bool resizable = true)
{
	BPath path;
	BRect saved;
	bool found = false;
	if (_WindowFramePath(name, path)) {
		BFile file(path.Path(), B_READ_ONLY);
		BMessage message;
		if (file.InitCheck() == B_OK && message.Unflatten(&file) == B_OK
			&& message.FindRect("frame", &saved) == B_OK) {
			found = saved.IsValid();
		}
	}
	if (!found) {
		BSize size = window->Bounds().Size();
		if (window->GetLayout() != NULL) {
			BSize preferred = window->GetLayout()->PreferredSize();
			size.width = max_c(size.width, preferred.width);
			size.height = max_c(size.height, preferred.height);
		}
		size.width = max_c(size.width, defaultSize.width);
		size.height = max_c(size.height, defaultSize.height);
		BRect screen = BScreen(B_MAIN_SCREEN_ID).Frame();
		size.width = min_c(size.width, screen.Width() - 20);
		size.height = min_c(size.height, screen.Height() - 40);
		window->ResizeTo(size.width, size.height);
		window->MoveTo(screen.left + (screen.Width() - size.width) / 2,
			screen.top + (screen.Height() - size.height) / 2);
		return;
	}

	BRect screen = BScreen(B_MAIN_SCREEN_ID).Frame();
	float minW, maxW, minH, maxH;
	window->GetSizeLimits(&minW, &maxW, &minH, &maxH);
	float width = saved.Width();
	float height = saved.Height();
	if (!resizable) {
		width = window->Bounds().Width();
		height = window->Bounds().Height();
	}
	width = max_c(minW, min_c(maxW, min_c(width, screen.Width() - 20)));
	height = max_c(minH, min_c(maxH, min_c(height, screen.Height() - 40)));
	float left = max_c(screen.left, min_c(saved.left,
		screen.right - width));
	float top = max_c(screen.top, min_c(saved.top, screen.bottom - height));
	window->ResizeTo(width, height);
	window->MoveTo(left, top);
}


// Call with the window locked (QuitRequested, destructor).
static inline void
SaveWindowFrame(BWindow* window, const char* name)
{
	BPath path;
	if (!_WindowFramePath(name, path))
		return;
	BFile file(path.Path(), B_READ_WRITE | B_CREATE_FILE | B_ERASE_FILE);
	if (file.InitCheck() != B_OK)
		return;
	BMessage message;
	message.AddRect("frame", window->Frame());
	message.Flatten(&file);
}


}	// namespace BPrivate

using namespace BPrivate;


#endif	// _WINDOW_FRAME_SETTINGS_H
