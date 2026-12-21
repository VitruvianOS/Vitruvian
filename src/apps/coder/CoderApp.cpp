/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 */

#include <Application.h>
#include <Messenger.h>
#include <Window.h>

#include "CoderWindow.h"
#include "JunoClient.h"


class CoderApp : public BApplication {
public:
				CoderApp();
	virtual	void		ReadyToRun();
	virtual	void		Quit();

private:
	CoderWindow*		fWindow;
	JunoClient*		fClient;
};


CoderApp::CoderApp()
	:
	BApplication("application/x-vnd.vos-Coder"),
	fWindow(NULL),
	fClient(NULL)
{
}


void
CoderApp::ReadyToRun()
{
	fWindow = new CoderWindow(BRect(80, 60, 980, 700));
	fClient = new JunoClient(BMessenger(fWindow));
	fWindow->SetJunoClient(BMessenger(fClient));
	fClient->Run();
	fWindow->Show();
}


void
CoderApp::Quit()
{
	// the client closes its sockets and stops its reader threads, then
	// deletes itself on its own thread
	if (fClient != NULL) {
		fClient->Quit();
		fClient = NULL;
	}
	BApplication::Quit();
}


int
main()
{
	CoderApp app;
	app.Run();
	return 0;
}
