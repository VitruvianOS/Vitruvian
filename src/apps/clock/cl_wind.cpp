/*
 *	Copyright 1999, Be Incorporated. All Rights Reserved.
 *	This file may be used under the terms of the Be Sample Code License.
 */

#include "cl_wind.h"
#include "cl_view.h"

#include <Application.h>
#include <FindDirectory.h>
#include <Path.h>
#include <Screen.h>


#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>


TClockWindow::TClockWindow(BRect frame, const char* title)
	: BWindow(frame, title, B_TITLED_WINDOW,
		B_NOT_RESIZABLE | B_NOT_ZOOMABLE | B_AVOID_FRONT, B_ALL_WORKSPACES),
	  fOnScreenView(NULL)
{
	_InitWindow();
}


TClockWindow::~TClockWindow()
{
}


bool
TClockWindow::QuitRequested()
{
	BPath path;
	if (find_directory (B_USER_SETTINGS_DIRECTORY, &path, true) == B_OK) {
		path.Append("Clock_settings");
		int ref = creat(path.Path(), 0777);
		if (ref >= 0) {
			BPoint lefttop = Frame().LeftTop();
			short face = fOnScreenView->ReturnFace();
			bool seconds = fOnScreenView->ReturnSeconds();
			bool saved = write(ref, (char *)&lefttop, sizeof(BPoint))
					== (ssize_t)sizeof(BPoint)
				&& write(ref, (char *)&face, sizeof(short))
					== (ssize_t)sizeof(short)
				&& write(ref, (char *)&seconds, sizeof(bool))
					== (ssize_t)sizeof(bool);
			close(ref);
			if (!saved)
				unlink(path.Path());
		}
	}
	be_app->PostMessage(B_QUIT_REQUESTED);
	return true;
}


void
TClockWindow::_InitWindow()
{
	// half second pulse rate
	SetPulseRate(500000);
	
	fOnScreenView = new TOnscreenView(BRect(0, 0, 82, 82), "Clock", 22, 15, 41);
	AddChild(fOnScreenView);

	int ref;
	BPath path;
	if (find_directory (B_USER_SETTINGS_DIRECTORY, &path) == B_OK) {
		path.Append("Clock_settings");
		ref = open(path.Path(), O_RDONLY);
		if (ref >= 0) {
			BPoint leftTop;
			short face;
			bool secs;
			bool loaded = read(ref, (char*)&leftTop, sizeof(leftTop))
					== (ssize_t)sizeof(leftTop)
				&& read(ref, (char *)&face, sizeof(short))
					== (ssize_t)sizeof(short)
				&& read(ref, (char *)&secs, sizeof(bool))
					== (ssize_t)sizeof(bool);
			close(ref);
			if (!loaded)
				return;

			fOnScreenView->UseFace(face);
			fOnScreenView->ShowSecs(secs);
			
			MoveTo(leftTop);
 
			BRect frame = Frame();
			frame.InsetBy(-4, -4);
			// it's not visible so reposition. I'm not going to get
			// fancy here, just place in the default location
			if (!frame.Intersects(BScreen(this).Frame()))
				MoveTo(100, 100);
		}
	}
}

