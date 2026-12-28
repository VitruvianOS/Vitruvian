/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */
#ifndef _PRINT_PREVIEW_WINDOW_H
#define _PRINT_PREVIEW_WINDOW_H


#include <String.h>
#include <Window.h>

#include "SpoolFile.h"


class BButton;
class BScrollView;
class BStringView;
class PageView;


class PrintPreviewWindow : public BWindow {
public:
						PrintPreviewWindow(BRect frame, const char* spoolPath,
							int32 index);
	virtual				~PrintPreviewWindow();

			status_t	InitCheck() const { return fStatus; }

	virtual	void		MessageReceived(BMessage* message);
	virtual	bool		QuitRequested();
	virtual	void		FrameResized(float width, float height);

private:
			void		_ShowPage(int32 page);
			void		_SetZoom(float zoom);
			void		_Fit();
			void		_UpdateScrollBars();
			void		_Print();

			status_t	fStatus;
			BString		fPath;
			SpoolFile	fSpool;
			int32		fPage;
			bool		fFit;
			PageView*	fPageView;
			BScrollView*	fScroll;
			BStringView*	fPageLabel;
			BButton*	fPrevious;
			BButton*	fNext;
};


#endif	// _PRINT_PREVIEW_WINDOW_H
