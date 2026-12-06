/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */

#include "ServicesApp.h"

#include <File.h>
#include <FindDirectory.h>
#include <Message.h>
#include <Path.h>
#include <Screen.h>
#include <SupportDefs.h>

#include "ServicesWindow.h"


static const char* const kSettingsFile = "Services_settings";


static bool
settings_path(BPath* path)
{
	if (find_directory(B_USER_SETTINGS_DIRECTORY, path) != B_OK)
		return false;

	return path->Append(kSettingsFile) == B_OK;
}


ServicesApp::ServicesApp()
	:
	Inherited(kServicesSignature),
	fWindow(NULL)
{
}


// Fits a stored frame onto the screen instead of rejecting it.
static BRect
clamp_to_screen(BRect frame)
{
	BRect screen = BScreen().Frame();
	BSize minimum = services_min_size();

	float width = max_c(minimum.width, min_c(frame.Width(),
		screen.Width()));
	float height = max_c(minimum.height, min_c(frame.Height(),
		screen.Height()));
	float left = max_c(screen.left, min_c(frame.left,
		screen.right - width));
	float top = max_c(screen.top, min_c(frame.top,
		screen.bottom - height));
	return BRect(left, top, left + width, top + height);
}


void
ServicesApp::ReadyToRun()
{
	BRect frame = services_default_frame();
	bool center = true;

	BPath path;
	if (settings_path(&path)) {
		BFile file(path.Path(), B_READ_ONLY);
		BMessage settings;
		BRect stored;
		if (file.InitCheck() == B_OK && settings.Unflatten(&file) == B_OK
				&& settings.FindRect("window frame", &stored) == B_OK
				&& stored.IsValid()) {
			frame = clamp_to_screen(stored);
			center = false;
		}
	}

	fWindow = new ServicesWindow(frame, center);
	fWindow->Show();
}


bool
ServicesApp::QuitRequested()
{
	if (fWindow != NULL) {
		BPath path;
		if (settings_path(&path)) {
			BMessage settings;
			settings.AddRect("window frame", fWindow->Frame());
			BFile file(path.Path(),
				B_CREATE_FILE | B_ERASE_FILE | B_WRITE_ONLY);
			if (file.InitCheck() == B_OK)
				settings.Flatten(&file);
		}
	}
	return Inherited::QuitRequested();
}
