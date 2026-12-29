// Copyright 2026, Angelo Scarnà. All rights reserved.
// Distributed under the terms of the MIT License.


#include "VMwareTray.h"

#include <Bitmap.h>
#include <Catalog.h>
#include <Deskbar.h>
#include <Entry.h>
#include <IconUtils.h>
#include <MenuItem.h>
#include <PopUpMenu.h>
#include <Resources.h>
#include <Roster.h>
#include <image.h>

#include <new>

#include "GuestSettings.h"
#include "VMwareCommon.h"
#include "VMwareDetect.h"


#undef B_TRANSLATION_CONTEXT
#define B_TRANSLATION_CONTEXT "VMwareTray"


static const uint32 kMsgClipboard = 'clip';
static const uint32 kMsgDragAndDrop = 'dndr';
static const uint32 kMsgOpen = 'open';
static const uint32 kMsgRemove = 'remv';
static const uint32 kMsgOpenShared = 'opsh';


extern "C" _EXPORT BView* instantiate_deskbar_item(float maxWidth,
	float maxHeight);


VMwareTray::VMwareTray(BRect frame)
	:
	BView(frame, kDeskbarItemName, B_FOLLOW_LEFT | B_FOLLOW_TOP,
		B_WILL_DRAW | B_TRANSPARENT_BACKGROUND),
	fIcon(NULL)
{
}


VMwareTray::VMwareTray(BMessage* archive)
	:
	BView(archive),
	fIcon(NULL)
{
}


VMwareTray::~VMwareTray()
{
	delete fIcon;
}


VMwareTray*
VMwareTray::Instantiate(BMessage* archive)
{
	// The disk may have moved to another machine.
	if (!validate_instantiation(archive, "VMwareTray") || !VMware::IsGuest())
		return NULL;

	return new VMwareTray(archive);
}


status_t
VMwareTray::Archive(BMessage* archive, bool deep) const
{
	status_t status = BView::Archive(archive, deep);
	if (status == B_OK)
		status = archive->AddString("add_on", kSignature);
	if (status == B_OK)
		status = archive->AddString("class", "VMwareTray");
	return status;
}


void
VMwareTray::AttachedToWindow()
{
	BView::AttachedToWindow();
	SetViewColor(B_TRANSPARENT_COLOR);
	_LoadIcon();
}


void
VMwareTray::Draw(BRect updateRect)
{
	if (fIcon == NULL)
		return;

	SetDrawingMode(B_OP_ALPHA);
	SetBlendingMode(B_PIXEL_ALPHA, B_ALPHA_OVERLAY);
	DrawBitmap(fIcon, Bounds());
}


void
VMwareTray::MouseDown(BPoint where)
{
	VMware::GuestSettings settings;
	settings.Load(VMware::GuestSettings::Path(home_directory()));

	BPopUpMenu* menu = new BPopUpMenu("vmware", false, false);
	BMenuItem* item;
	if (has_clipboard()) {
		item = new BMenuItem(B_TRANSLATE("Share the clipboard"),
			new BMessage(kMsgClipboard));
		item->SetMarked(settings.clipboard);
		menu->AddItem(item);
	}
	if (has_drag_and_drop()) {
		item = new BMenuItem(B_TRANSLATE("Receive dragged files"),
			new BMessage(kMsgDragAndDrop));
		item->SetMarked(settings.dragAndDrop);
		menu->AddItem(item);
	}
	if (menu->CountItems() > 0)
		menu->AddSeparatorItem();
	item = new BMenuItem(B_TRANSLATE("Open shared folders"),
		new BMessage(kMsgOpenShared));
	item->SetEnabled(settings.sharedFolders);
	menu->AddItem(item);
	menu->AddItem(new BMenuItem(B_TRANSLATE("VMware preferences" B_UTF8_ELLIPSIS),
		new BMessage(kMsgOpen)));
	menu->AddItem(new BMenuItem(B_TRANSLATE("About VMware" B_UTF8_ELLIPSIS),
		new BMessage(B_ABOUT_REQUESTED)));
	menu->AddItem(new BMenuItem(B_TRANSLATE("Remove from Deskbar"),
		new BMessage(kMsgRemove)));
	menu->SetTargetForItems(this);
	menu->SetAsyncAutoDestruct(true);

	ConvertToScreen(&where);
	menu->Go(where, true, true, true);
}


// Inline, RemoveItem() would wait on the thread it is called from.
static int32
remove_thread(void*)
{
	BDeskbar().RemoveItem(kDeskbarItemName);
	return 0;
}


static int32
open_shared_thread(void*)
{
	open_shared_folders();
	return 0;
}


void
VMwareTray::MessageReceived(BMessage* message)
{
	if (message->what == kMsgOpenShared) {
		// Mounting must not hold up Deskbar.
		thread_id thread = spawn_thread(open_shared_thread,
			"open shared folders", B_NORMAL_PRIORITY, NULL);
		if (thread >= B_OK)
			resume_thread(thread);
		return;
	}
	if (message->what == kMsgOpen) {
		// The link that exists in a VMware guest.
		entry_ref preferences;
		if (BEntry("/system/preferences/VMware", true).GetRef(&preferences)
				== B_OK) {
			be_roster->Launch(&preferences);
		}
		return;
	}
	if (message->what == B_ABOUT_REQUESTED) {
		show_about();
		return;
	}
	if (message->what != kMsgClipboard && message->what != kMsgDragAndDrop
		&& message->what != kMsgRemove) {
		BView::MessageReceived(message);
		return;
	}

	std::string path = VMware::GuestSettings::Path(home_directory());
	VMware::GuestSettings settings;
	settings.Load(path);

	if (message->what == kMsgClipboard)
		settings.clipboard = !settings.clipboard;
	else if (message->what == kMsgDragAndDrop)
		settings.dragAndDrop = !settings.dragAndDrop;
	else
		settings.deskbarIcon = false;

	if (!settings.Save(path))
		return;

	if (message->what == kMsgRemove) {
		thread_id thread = spawn_thread(remove_thread, "remove vmware icon",
			B_NORMAL_PRIORITY, NULL);
		if (thread >= B_OK)
			resume_thread(thread);
	} else
		apply_settings();
}


// The image this code runs from, in Deskbar as in the application.
static status_t
own_image(image_info& info)
{
	int32 cookie = 0;
	const char* address = (const char*)&own_image;
	while (get_next_image_info(B_CURRENT_TEAM, &cookie, &info) == B_OK) {
		if (address >= (const char*)info.text
			&& address < (const char*)info.text + info.text_size) {
			return B_OK;
		}
	}
	return B_ERROR;
}


void
VMwareTray::_LoadIcon()
{
	BResources resources;
	if (resources.SetToImage((void*)&instantiate_deskbar_item) != B_OK)
		return;

	size_t size = 0;
	const void* data = resources.LoadResource(B_VECTOR_ICON_TYPE, "tray",
		&size);
	if (data == NULL)
		return;

	BBitmap* icon = new(std::nothrow) BBitmap(Bounds(), B_RGBA32);
	if (icon != NULL && icon->InitCheck() == B_OK
		&& BIconUtils::GetVectorIcon((const uint8*)data, size, icon) == B_OK) {
		fIcon = icon;
	} else
		delete icon;
}


status_t
VMwareTray::Show(bool show)
{
	BDeskbar deskbar;
	if (!deskbar.IsRunning())
		return B_ERROR;

	bool shown = deskbar.HasItem(kDeskbarItemName);
	if (show == shown)
		return B_OK;
	if (!show)
		return deskbar.RemoveItem(kDeskbarItemName);

	image_info info;
	entry_ref ref;
	if (own_image(info) != B_OK
		|| BEntry(info.name, true).GetRef(&ref) != B_OK)
		return B_ERROR;
	return deskbar.AddItem(&ref);
}


extern "C" _EXPORT BView*
instantiate_deskbar_item(float maxWidth, float maxHeight)
{
	if (!VMware::IsGuest())
		return NULL;

	// Square: a wider replicant than a tray row hangs Deskbar.
	return new VMwareTray(BRect(0, 0, maxHeight - 1, maxHeight - 1));
}
