/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */


#include "PrintPreviewApp.h"

#include <Alert.h>
#include <Catalog.h>
#include <Entry.h>
#include <Path.h>

#include "PrintPreviewWindow.h"

#undef B_TRANSLATION_CONTEXT
#define B_TRANSLATION_CONTEXT "PrintPreview"


int
main()
{
	PrintPreviewApp app;
	app.Run();
	return 0;
}


PrintPreviewApp::PrintPreviewApp()
	:
	BApplication("application/x-vnd.vos-PrintPreview"),
	fWindows(0)
{
}


void
PrintPreviewApp::ReadyToRun()
{
	if (CountWindows() == 0)
		PostMessage(B_QUIT_REQUESTED);
}


void
PrintPreviewApp::ArgvReceived(int32 argc, char** argv)
{
	for (int32 i = 1; i < argc; i++) {
		entry_ref ref;
		if (get_ref_for_path(argv[i], &ref) == B_OK)
			_Open(ref);
	}
}


void
PrintPreviewApp::RefsReceived(BMessage* message)
{
	entry_ref ref;
	for (int32 i = 0; message->FindRef("refs", i, &ref) == B_OK; i++)
		_Open(ref);
}


void
PrintPreviewApp::_Open(const entry_ref& ref)
{
	BPath path(&ref);
	PrintPreviewWindow* window
		= new PrintPreviewWindow(BRect(100, 80, 760, 700), path.Path(),
			fWindows++);
	if (window->InitCheck() != B_OK) {
		BAlert* alert = new BAlert(B_TRANSLATE("PrintPreview"),
			B_TRANSLATE("The print job could not be read."),
			B_TRANSLATE("OK"));
		alert->Go();
		window->Lock();
		window->Quit();
		return;
	}
	window->Show();
}
