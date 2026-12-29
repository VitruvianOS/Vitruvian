/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */


#include "FilesystemWindow.h"

#include <Application.h>
#include <Catalog.h>
#include <GroupLayout.h>
#include <LayoutBuilder.h>
#include <Screen.h>
#include <StringView.h>
#include <WindowFrameSettings.h>

#include "FilesystemView.h"


#undef B_TRANSLATION_CONTEXT
#define B_TRANSLATION_CONTEXT "FilesystemWindow"


FilesystemWindow::FilesystemWindow(const char* selectMountPoint)
	:
	BWindow(BRect(80, 80, 800, 500), B_TRANSLATE("File systems"),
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

	RestoreWindowFrame(this, "Filesystem", BSize(760, 600), true);

	// Never taller than the screen, whatever frame was saved.
	BRect screen = BScreen(B_MAIN_SCREEN_ID).Frame();
	float maxHeight = screen.Height() - 80;
	if (Bounds().Height() > maxHeight)
		ResizeTo(Bounds().Width(), maxHeight);
	if (Frame().bottom > screen.bottom - 20)
		MoveBy(0, screen.bottom - 20 - Frame().bottom);
	if (Frame().top < screen.top + 20)
		MoveTo(Frame().left, screen.top + 20);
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
