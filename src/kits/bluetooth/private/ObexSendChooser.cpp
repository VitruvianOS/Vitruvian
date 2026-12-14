/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */

#include <ObexSendChooser.h>
#include <ObexTransferWindow.h>

#include <bluetooth/LocalDevice.h>
#include <bluetooth/RemoteDevice.h>

#include <Alert.h>
#include <Catalog.h>
#include <Menu.h>
#include <MenuItem.h>
#include <Looper.h>
#include <Message.h>
#include <Messenger.h>
#include <Point.h>
#include <PopUpMenu.h>
#include <OS.h>
#include <String.h>


#undef B_TRANSLATION_CONTEXT
#define B_TRANSLATION_CONTEXT "Bluetooth send"


static const uint32 kMsgAdaptersReady = 'osar';
static const uint32 kMsgDevicesReady = 'osdr';
static const uint32 kMsgStart = 'osgo';
static const uint32 kMsgPickDevice = 'ospd';


void
ObexSendChooser::Send(const BMessage& files)
{
	// Runs on its own looper and returns only when the flow is over: the
	// caller may be a Tracker add-on whose image is unloaded afterwards.
	if (!files.HasRef("refs")) {
		BAlert* alert = new BAlert(B_TRANSLATE("Bluetooth"),
			B_TRANSLATE("No files selected.\n\nSelect the files to send and "
				"try again."),
			B_TRANSLATE("OK"), NULL, NULL, B_WIDTH_AS_USUAL, B_INFO_ALERT);
		alert->Go();
		return;
	}

	BLooper* looper = new BLooper("obex_send_chooser");
	ObexSendChooser* chooser = new ObexSendChooser(files);
	looper->AddHandler(chooser);
	thread_id thread = looper->Run();
	BMessenger(chooser, looper).SendMessage(kMsgStart);
	status_t result;
	wait_for_thread(thread, &result);
}


ObexSendChooser::ObexSendChooser(const BMessage& files)
	:
	BHandler("obex_send_chooser"),
	fFiles(files)
{
}


ObexSendChooser::~ObexSendChooser()
{
}


void
ObexSendChooser::MessageReceived(BMessage* message)
{
	switch (message->what) {
		case kMsgStart:
		{
			status_t status = Bluetooth::LocalDevice::FetchAllAsync(
				BMessenger(this), kMsgAdaptersReady);
			if (status != B_OK) {
				_Unavailable();
				_Finish();
			}
			break;
		}

		case kMsgAdaptersReady:
		{
			int32 count = 0;
			if (message->FindInt32("adapter_count", &count) != B_OK
				|| count <= 0) {
				_Unavailable();
				_Finish();
				break;
			}
			status_t status = Bluetooth::RemoteDevice::FetchAllAsync(
				BMessenger(this), kMsgDevicesReady);
			if (status != B_OK) {
				BAlert* alert = new BAlert(B_TRANSLATE("Bluetooth"),
					B_TRANSLATE("Couldn't query Bluetooth devices."),
					B_TRANSLATE("OK"), NULL, NULL, B_WIDTH_AS_USUAL,
					B_WARNING_ALERT);
				alert->Go();
				_Finish();
			}
			break;
		}

		case kMsgDevicesReady:
			_ShowPicker(message);
			break;

		default:
			BHandler::MessageReceived(message);
			break;
	}
}


void
ObexSendChooser::_ShowPicker(BMessage* devicesReply)
{
	Bluetooth::RemoteDevicesList devices(8);
	Bluetooth::RemoteDevice::DevicesFromMessage(*devicesReply, devices);

	BPopUpMenu* menu = new BPopUpMenu("bt_devices");
	BString address;
	BString name;
	bool havePaired = false;

	for (int32 i = 0; i < devices.CountItems(); i++) {
		Bluetooth::RemoteDevice* device = devices.ItemAt(i);
		if (device == NULL || !device->IsPaired())
			continue;

		havePaired = true;
		BString label(device->GetFriendlyName());
		if (label.IsEmpty())
			label = device->GetBluetoothAddress();
		BMessage* pick = new BMessage(kMsgPickDevice);
		pick->AddString("address", device->GetBluetoothAddress());
		pick->AddString("name", device->GetFriendlyName());
		menu->AddItem(new BMenuItem(label.String(), pick));
	}

	if (!havePaired) {
		BAlert* alert = new BAlert(B_TRANSLATE("Bluetooth"),
			B_TRANSLATE("No paired Bluetooth devices. Pair a device in "
				"the Bluetooth preflet first."),
			B_TRANSLATE("OK"), NULL, NULL, B_WIDTH_AS_USUAL,
			B_WARNING_ALERT);
		alert->Go();
		delete menu;
		_Finish();
		return;
	}

	// No item target: Go() returns the chosen item; invoking would post
	// to a freed handler.
	BMenuItem* chosen = menu->Go(BPoint(120, 120), true);
	if (chosen != NULL && chosen->Message() != NULL) {
		chosen->Message()->FindString("address", &address);
		chosen->Message()->FindString("name", &name);
		if (name.IsEmpty())
			name = address;
	}

	delete menu;

	if (!address.IsEmpty()) {
		ObexTransferWindow* window = new ObexTransferWindow(
			name.String(), address.String(), fFiles);
		window->Show();
		// The window runs add-on code: wait until it is closed.
		status_t result;
		wait_for_thread(window->Thread(), &result);
	}

	_Finish();
}


void
ObexSendChooser::_Unavailable()
{
	BAlert* alert = new BAlert(B_TRANSLATE("Bluetooth"),
		B_TRANSLATE("Bluetooth is not available.\n\nTurn on Bluetooth or "
			"connect an adapter and try again."),
		B_TRANSLATE("OK"), NULL, NULL, B_WIDTH_AS_USUAL, B_WARNING_ALERT);
	alert->Go();
}


void
ObexSendChooser::_Finish()
{
	BLooper* looper = Looper();
	looper->RemoveHandler(this);
	delete this;
	looper->Quit();
}
