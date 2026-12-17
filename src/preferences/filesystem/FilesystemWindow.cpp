/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */


#include "FilesystemWindow.h"

#include <Application.h>
#include <Catalog.h>
#include <GroupLayout.h>
#include <LayoutBuilder.h>
#include <StringView.h>
#include <WindowFrameSettings.h>

#include "FilesystemView.h"


#undef B_TRANSLATION_CONTEXT
#define B_TRANSLATION_CONTEXT "FilesystemWindow"


FilesystemWindow::FilesystemWindow(const char* selectMountPoint)
	:
	BWindow(BRect(80, 80, 900, 520), B_TRANSLATE("Filesystem"),
		B_TITLED_WINDOW_LOOK, B_NORMAL_WINDOW_FEEL,
		B_ASYNCHRONOUS_CONTROLS | B_NOT_ZOOMABLE
		| B_AUTO_UPDATE_SIZE_LIMITS),
	fView(NULL)
{
	fView = FilesystemView::Create();

	BLayoutBuilder::Group<>(this, B_VERTICAL, 0)
		.Add(fView)
		.SetInsets(B_USE_WINDOW_SPACING);

	// Before Show(): the window has no looper thread yet, so the view can
	// be filled in from here without crossing threads.
	if (selectMountPoint != NULL && selectMountPoint[0] != '\0')
		fView->SelectMountPoint(selectMountPoint);

	RestoreWindowFrame(this, "Filesystem", BSize(860, 480), true);
}


FilesystemWindow::~FilesystemWindow()
{
}


bool
FilesystemWindow::QuitRequested()
{
	SaveWindowFrame(this, "Filesystem");
	be_app->PostMessage(B_QUIT_REQUESTED);
	return true;
}
