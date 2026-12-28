/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */
#ifndef _PRINT_PREVIEW_APP_H
#define _PRINT_PREVIEW_APP_H


#include <Application.h>


class PrintPreviewApp : public BApplication {
public:
					PrintPreviewApp();

	virtual	void	ReadyToRun();
	virtual	void	ArgvReceived(int32 argc, char** argv);
	virtual	void	RefsReceived(BMessage* message);

private:
			void	_Open(const entry_ref& ref);

			int32	fWindows;
};


#endif	// _PRINT_PREVIEW_APP_H
