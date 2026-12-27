/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */

#include <Application.h>

#include <string.h>

#include "SystemUpdaterWindow.h"
#include "SystemUpdates.h"


class SystemUpdaterApp : public BApplication {
public:
								SystemUpdaterApp();

	virtual	void				ArgvReceived(int32 argc, char** argv);
	virtual	void				ReadyToRun();

private:
			bool				fCheckOnly;
};


SystemUpdaterApp::SystemUpdaterApp()
	:
	BApplication(kSystemUpdaterSignature),
	fCheckOnly(false)
{
}


void
SystemUpdaterApp::ArgvReceived(int32 argc, char** argv)
{
	for (int32 i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--check") == 0)
			fCheckOnly = true;
	}
}


void
SystemUpdaterApp::ReadyToRun()
{
	SystemUpdaterWindow* window
		= new SystemUpdaterWindow(BRect(100, 100, 520, 460), fCheckOnly);
	if (!fCheckOnly)
		window->Show();
	else
		window->Run();
}


int
main()
{
	SystemUpdaterApp app;
	app.Run();
	return 0;
}
