// Copyright 2026, Angelo Scarnà. All rights reserved.
// Distributed under the terms of the MIT License.

// Preferences of the VMware guest features. Changes apply at once: the agents
// are started and stopped by the same script that runs at login.

#include <Alert.h>
#include <Application.h>
#include <Box.h>
#include <Button.h>
#include <Catalog.h>
#include <CheckBox.h>
#include <Entry.h>
#include <FilePanel.h>
#include <LayoutBuilder.h>
#include <MessageRunner.h>
#include <Messenger.h>
#include <Path.h>
#include <String.h>
#include <StringView.h>
#include <Window.h>

#include <stdio.h>
#include <string.h>

#include <string>

#include "GuestSettings.h"
#include "VMwareCommon.h"
#include "VMwareDetect.h"
#include "VMwareTray.h"


#undef B_TRANSLATION_CONTEXT
#define B_TRANSLATION_CONTEXT "VMware"


static const uint32 kMsgClipboard = 'clip';
static const uint32 kMsgDragAndDrop = 'dndr';
static const uint32 kMsgChooseFolder = 'fold';
static const uint32 kMsgDesktop = 'desk';
static const uint32 kMsgTimeSync = 'time';
static const uint32 kMsgRefresh = 'rfsh';
static const uint32 kMsgDeskbarIcon = 'dskb';
static const uint32 kMsgSharedFolders = 'shrd';
static const uint32 kMsgOpenShared = 'opsh';


static BString
output_of(const char* command)
{
	BString output;
	FILE* pipe = popen(command, "r");
	if (pipe == NULL)
		return output;

	char buffer[128];
	if (fgets(buffer, sizeof(buffer), pipe) != NULL)
		output = buffer;
	pclose(pipe);
	output.Trim();
	return output;
}


class VMwareWindow : public BWindow {
public:
								VMwareWindow();
	virtual						~VMwareWindow();

	virtual	void				MessageReceived(BMessage* message);
	virtual	bool				QuitRequested();

private:
			void				_Apply();
			void				_ShowFolder();
			void				_UpdateStatus();

			VMware::GuestSettings fSettings;
			std::string			fPath;
			BCheckBox*			fClipboard;
			BCheckBox*			fDragAndDrop;
			BCheckBox*			fTimeSync;
			BCheckBox*			fDeskbarIcon;
			BCheckBox*			fSharedFolders;
			BStringView*		fFolder;
			BStringView*		fStatus;
			BFilePanel*			fPanel;
			BMessageRunner*		fRunner;
};


VMwareWindow::VMwareWindow()
	:
	BWindow(BRect(100, 100, 500, 300), B_TRANSLATE_SYSTEM_NAME("VMware"),
		B_TITLED_WINDOW, B_ASYNCHRONOUS_CONTROLS | B_NOT_ZOOMABLE
			| B_NOT_RESIZABLE | B_AUTO_UPDATE_SIZE_LIMITS
			| B_QUIT_ON_WINDOW_CLOSE),
	fPath(VMware::GuestSettings::Path(home_directory())),
	fPanel(NULL),
	fRunner(NULL)
{
	fSettings.Load(fPath);

	fClipboard = new BCheckBox("clipboard",
		B_TRANSLATE("Share the text clipboard with the host"),
		new BMessage(kMsgClipboard));
	fClipboard->SetValue(fSettings.clipboard);

	fDragAndDrop = new BCheckBox("drag and drop",
		B_TRANSLATE("Receive files dragged from the host"),
		new BMessage(kMsgDragAndDrop));
	fDragAndDrop->SetValue(fSettings.dragAndDrop);

	fTimeSync = new BCheckBox("time sync",
		B_TRANSLATE("Synchronize the time with the host"),
		new BMessage(kMsgTimeSync));
	BString timeSync = output_of("vmware-toolbox-cmd timesync status 2>/dev/null");
	fTimeSync->SetValue(timeSync == "Enabled");
	fTimeSync->SetEnabled(!timeSync.IsEmpty());

	fSharedFolders = new BCheckBox("shared folders",
		B_TRANSLATE("Mount the host's shared folders"),
		new BMessage(kMsgSharedFolders));
	fSharedFolders->SetValue(fSettings.sharedFolders);

	fDeskbarIcon = new BCheckBox("deskbar icon",
		B_TRANSLATE("Show an icon in the Deskbar"),
		new BMessage(kMsgDeskbarIcon));
	fDeskbarIcon->SetValue(fSettings.deskbarIcon);

	fFolder = new BStringView("folder", "");
	fFolder->SetTruncation(B_TRUNCATE_MIDDLE);
	fFolder->SetExplicitMaxSize(BSize(B_SIZE_UNLIMITED, B_SIZE_UNSET));
	fStatus = new BStringView("status", "");

	BButton* chooseFolder = new BButton(
		B_TRANSLATE("Choose folder" B_UTF8_ELLIPSIS),
		new BMessage(kMsgChooseFolder));
	BButton* useDesktop = new BButton(B_TRANSLATE("Use the Desktop"),
		new BMessage(kMsgDesktop));

	BLayoutBuilder::Group<>(this, B_VERTICAL)
		.SetInsets(B_USE_WINDOW_SPACING)
		.Add(fClipboard)
		.Add(fDragAndDrop)
		.Add(fFolder)
		.AddGroup(B_HORIZONTAL)
			.Add(chooseFolder)
			.Add(useDesktop)
			.AddGlue()
		.End()
		.Add(fSharedFolders)
		.AddGroup(B_HORIZONTAL)
			.Add(new BButton(B_TRANSLATE("Open shared folders"),
				new BMessage(kMsgOpenShared)))
			.AddGlue()
		.End()
		.Add(fTimeSync)
		.Add(fDeskbarIcon)
		.Add(fStatus)
		.AddGroup(B_HORIZONTAL)
			.AddGlue()
			.Add(new BButton(B_TRANSLATE("About" B_UTF8_ELLIPSIS),
				new BMessage(B_ABOUT_REQUESTED)))
		.End();

	if (!has_clipboard())
		fClipboard->Hide();
	if (!has_drag_and_drop()) {
		fDragAndDrop->Hide();
		fFolder->Hide();
		chooseFolder->Hide();
		useDesktop->Hide();
	}

	_ShowFolder();
	_UpdateStatus();
	fRunner = new BMessageRunner(BMessenger(this), BMessage(kMsgRefresh),
		2000000);
	CenterOnScreen();
}


VMwareWindow::~VMwareWindow()
{
	delete fRunner;
	delete fPanel;
}


void
VMwareWindow::MessageReceived(BMessage* message)
{
	switch (message->what) {
		case kMsgClipboard:
		case kMsgDragAndDrop:
			fSettings.Load(fPath);
			fSettings.clipboard = fClipboard->Value() == B_CONTROL_ON;
			fSettings.dragAndDrop = fDragAndDrop->Value() == B_CONTROL_ON;
			_Apply();
			break;

		case kMsgChooseFolder:
			if (fPanel == NULL) {
				BMessenger target(this);
				fPanel = new BFilePanel(B_OPEN_PANEL, &target, NULL,
					B_DIRECTORY_NODE, false);
			}
			fPanel->Show();
			break;

		case B_REFS_RECEIVED:
		{
			entry_ref ref;
			BPath path;
			if (message->FindRef("refs", &ref) == B_OK
				&& BEntry(&ref, true).GetPath(&path) == B_OK) {
				fSettings.Load(fPath);
				fSettings.dropFolder = path.Path();
				_Apply();
				_ShowFolder();
			}
			break;
		}

		case kMsgDesktop:
			fSettings.Load(fPath);
			fSettings.dropFolder.clear();
			_Apply();
			_ShowFolder();
			break;

		case kMsgTimeSync:
			if (!succeeds(fTimeSync->Value() == B_CONTROL_ON
					? "vmware-toolbox-cmd timesync enable >/dev/null 2>&1"
					: "vmware-toolbox-cmd timesync disable >/dev/null 2>&1")) {
				fTimeSync->SetValue(!fTimeSync->Value());
			}
			break;

		case kMsgDeskbarIcon:
			fSettings.deskbarIcon = fDeskbarIcon->Value() == B_CONTROL_ON;
			_Apply();
			VMwareTray::Show(fSettings.deskbarIcon);
			break;

		case kMsgSharedFolders:
			fSettings.Load(fPath);
			fSettings.sharedFolders = fSharedFolders->Value() == B_CONTROL_ON;
			_Apply();
			break;

		case kMsgOpenShared:
			if (!open_shared_folders()) {
				BAlert* alert = new BAlert("shared", B_TRANSLATE(
					"The shared folders are not mounted. Turn them on here, "
					"and enable them in the virtual machine settings."),
					B_TRANSLATE("OK"));
				alert->Go(NULL);
			}
			break;

		case B_ABOUT_REQUESTED:
			show_about();
			break;

		case kMsgRefresh:
			_UpdateStatus();
			fSettings.Load(fPath);
			fClipboard->SetValue(fSettings.clipboard);
			fDragAndDrop->SetValue(fSettings.dragAndDrop);
			fDeskbarIcon->SetValue(fSettings.deskbarIcon);
			fSharedFolders->SetValue(fSettings.sharedFolders);
			break;

		default:
			BWindow::MessageReceived(message);
			break;
	}
}


bool
VMwareWindow::QuitRequested()
{
	return true;
}


void
VMwareWindow::_Apply()
{
	if (!fSettings.Save(fPath)) {
		BAlert* alert = new BAlert("error",
			B_TRANSLATE("The settings could not be saved."), B_TRANSLATE("OK"));
		alert->Go(NULL);
		return;
	}
	apply_settings();
	_UpdateStatus();
}


void
VMwareWindow::_ShowFolder()
{
	BString text(B_TRANSLATE("Dragged files go to: "));
	if (fSettings.dropFolder.empty())
		text << B_TRANSLATE("the Desktop");
	else
		text << fSettings.dropFolder.c_str();
	fFolder->SetText(text);
}


void
VMwareWindow::_UpdateStatus()
{
	BString text;
	if (has_clipboard()) {
		text << B_TRANSLATE("Clipboard: ")
			<< (succeeds("pgrep -f '^/system/servers/vmware_clipboard' "
					">/dev/null")
				? B_TRANSLATE("running") : B_TRANSLATE("stopped"))
			<< "   ";
	}
	if (has_drag_and_drop()) {
		text << B_TRANSLATE("Drag and drop: ")
			<< (succeeds("pgrep -f '^/usr/bin/vmtoolsd -n vmusr' >/dev/null")
				? B_TRANSLATE("running") : B_TRANSLATE("stopped"))
			<< "   ";
	}
	text << B_TRANSLATE("Shared folders: ")
		<< (succeeds("mountpoint -q \"$HOME/Shared Folders\"")
			? B_TRANSLATE("mounted") : B_TRANSLATE("not mounted"));
	if (text != fStatus->Text())
		fStatus->SetText(text);
}


class VMwareApplication : public BApplication {
public:
	VMwareApplication()
		:
		BApplication(kSignature)
	{
	}

	virtual void ReadyToRun()
	{
		if (!VMware::IsGuest()) {
			BAlert* alert = new BAlert("vmware", B_TRANSLATE(
				"These preferences work only in a VMware virtual machine."),
				B_TRANSLATE("OK"));
			alert->Go();
			PostMessage(B_QUIT_REQUESTED);
			return;
		}
		(new VMwareWindow())->Show();
	}
};


int
main(int argc, char** argv)
{
	// At login: put the Deskbar icon where the settings want it, no window.
	if (argc > 1 && strcmp(argv[1], "--deskbar") == 0) {
		if (!VMware::IsGuest())
			return 0;
		BApplication app("application/x-vnd.vos-VMware-deskbar");
		VMware::GuestSettings settings;
		settings.Load(VMware::GuestSettings::Path(home_directory()));
		return VMwareTray::Show(settings.deskbarIcon) == B_OK ? 0 : 1;
	}

	VMwareApplication app;
	app.Run();
	return 0;
}
