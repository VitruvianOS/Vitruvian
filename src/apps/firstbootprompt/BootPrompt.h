/*
 * Copyright 2010, Stephan Aßmus <superstippi@gmx.de>.
 * Copyright 2020, Panagiotis "Ivory" Vasilopoulos <git@n0toose.net>
 * All rights reserved. Distributed under the terms of the MIT License.
 */
#ifndef BOOT_PROMPT_APP_H
#define BOOT_PROMPT_APP_H

#include <Application.h>

#include "BootPromptWindow.h"

enum {
	MSG_BOOT_DESKTOP	= 'dktp',
	MSG_RUN_INSTALLER	= 'inst',
	MSG_SETUP_INSTALL	= 'sset',
	MSG_REBOOT_REQUESTED	= 'rebt'
};

extern const char* kAppSignature;
extern const char* kDeskbarSignature;


class BootPromptApp : public BApplication {
public:
								BootPromptApp();

	virtual	void				MessageReceived(BMessage* message);
			bool				QuitRequested();
	virtual	void				ReadyToRun();

private:
			bool				_LaunchInstaller(int32 argc, char** args);
};


#endif // BOOT_PROMPT_APP_H
