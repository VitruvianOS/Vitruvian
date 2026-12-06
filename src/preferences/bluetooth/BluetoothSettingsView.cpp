/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 *
 * Four controls, matched against what BlueZ can honestly back:
 *
 *  - Local devices found on system: straightforward, same as upstream.
 *  - Default inquiry time: BlueZ's StartDiscovery is open-ended (no
 *    discovery-timeout property on org.bluez.Adapter1), so this is purely
 *    a client-side value we hold in BluetoothSettings and hand to
 *    DiscoveryAgent::StartInquiry()'s `secs` parameter when a scan starts
 *    (see InquiryPanel, which now takes it as a constructor argument).
 *  - Incoming connections policy: BlueZ has no policy tiers. The only real
 *    knob is org.bluez.Adapter1.Pairable (accept/reject incoming pairing
 *    requests outright), so that -- not upstream's three-way menu -- is
 *    what this control is, labeled accordingly. It is live-written the
 *    moment it's toggled, same as Powered/Discoverable in BluetoothWindow,
 *    not something staged behind Apply/Revert.
 *  - Identify host as: org.bluez.Adapter1.Class is read-only over D-Bus
 *    (set via Class= in /etc/bluetooth/main.conf, applied by bluetoothd on
 *    reload) -- there is no live setter to wire up. Shown as read-only text
 *    instead of a control that would silently do nothing.
 */

#include "BluetoothSettingsView.h"

#include <bluetooth/DeviceClass.h>
#include <bluetooth/LocalDevice.h>

#include <Catalog.h>
#include <CheckBox.h>
#include <LayoutBuilder.h>
#include <MenuField.h>
#include <MenuItem.h>
#include <Messenger.h>
#include <PopUpMenu.h>
#include <Slider.h>
#include <String.h>
#include <StringView.h>


#undef B_TRANSLATION_CONTEXT
#define B_TRANSLATION_CONTEXT "Settings view"


static const uint32 kMsgLocalSwitched = 'bslc';
static const uint32 kMsgSetInquiryTime = 'bsit';
static const uint32 kMsgSetPairable = 'bspr';
static const uint32 kMsgStatusReady = 'bsst';
static const uint32 kMsgAdapterOpDone = 'bsad';
static const uint32 kMsgSetReceiveFiles = 'bsrf';

static const int32 kInquiryTimeMin = 15;
static const int32 kInquiryTimeMax = 60;
static const int32 kInquiryTimeStep = 3;


using namespace Bluetooth;


BluetoothSettingsView::BluetoothSettingsView(const char* name,
	BluetoothSettings& settings)
	:
	BView(name, 0),
	fSettings(settings),
	fLocalDevicesMenu(NULL),
	fAdapters(NULL)
{
	fLocalDevicesMenu = new BPopUpMenu(B_TRANSLATE("Searching" B_UTF8_ELLIPSIS));
	fLocalDevicesMenuField = new BMenuField("devices",
		B_TRANSLATE("Adapter:"), fLocalDevicesMenu);

	fInquiryTimeControl = new BSlider("time", NULL,
		new BMessage(kMsgSetInquiryTime), kInquiryTimeMin, kInquiryTimeMax,
		B_HORIZONTAL);
	BString minLabel;
	BString maxLabel;
	minLabel.SetToFormat(B_TRANSLATE("%d s"), (int)kInquiryTimeMin);
	maxLabel.SetToFormat(B_TRANSLATE("%d s"), (int)kInquiryTimeMax);
	fInquiryTimeControl->SetLimitLabels(minLabel.String(), maxLabel.String());
	fInquiryTimeControl->SetHashMarks(B_HASH_MARKS_BOTTOM);
	fInquiryTimeControl->SetHashMarkCount(
		(kInquiryTimeMax - kInquiryTimeMin) / kInquiryTimeStep + 1);
	fInquiryTimeControl->SetKeyIncrementValue(kInquiryTimeStep);
	fInquiryTimeControl->SetValue(fSettings.InquiryTime());
	_UpdateInquiryLabel();

	fPairableCheckBox = new BCheckBox("pairable",
		B_TRANSLATE("Accept incoming pairing requests"),
		new BMessage(kMsgSetPairable));
	fPairableCheckBox->SetEnabled(false);
	fPairableCheckBox->SetToolTip(B_TRANSLATE("Needs a Bluetooth adapter."));

	fReceiveCheckBox = new BCheckBox("receive",
		B_TRANSLATE("Receive files"),
		new BMessage(kMsgSetReceiveFiles));
	fReceiveCheckBox->SetValue(fSettings.ReceiveFiles()
		? B_CONTROL_ON : B_CONTROL_OFF);

	fDeviceClassView = new BStringView("deviceClass", "-");
	fDeviceClassView->SetExplicitMaxSize(BSize(B_SIZE_UNLIMITED, B_SIZE_UNSET));
	fPairableCheckBox->SetExplicitMaxSize(BSize(B_SIZE_UNLIMITED, B_SIZE_UNSET));
	fReceiveCheckBox->SetExplicitMaxSize(BSize(B_SIZE_UNLIMITED, B_SIZE_UNSET));

	BLayoutItem* menuBarItem = fLocalDevicesMenuField->CreateMenuBarLayoutItem();
	menuBarItem->SetExplicitMaxSize(BSize(B_SIZE_UNLIMITED, B_SIZE_UNSET));

	BLayoutBuilder::Grid<>(this, B_USE_DEFAULT_SPACING)
		.SetInsets(B_USE_WINDOW_SPACING)
		.SetColumnWeight(1, 1.0f)
		.Add(fLocalDevicesMenuField->CreateLabelLayoutItem(), 0, 0)
		.Add(menuBarItem, 1, 0)

		.Add(new BStringView("timeLabel", B_TRANSLATE("Scan duration:")), 0, 1)
		.Add(fInquiryTimeControl, 1, 1)

		.Add(new BStringView("classLabel", B_TRANSLATE("Device type:")), 0, 2)
		.Add(fDeviceClassView, 1, 2)

		.Add(fPairableCheckBox, 0, 3, 2)

		.Add(fReceiveCheckBox, 0, 4, 2)
		.AddGlue(0, 5, 2)
	.End();
}


BluetoothSettingsView::~BluetoothSettingsView()
{
	// fSettings is owned by BluetoothWindow, which saves it on its own
	// destruction -- this view only mutates the shared instance.
	LocalDevice::StopWatching(BMessenger(this));

	delete fAdapters;
}


void
BluetoothSettingsView::AttachedToWindow()
{
	if (Parent() != NULL)
		SetViewColor(Parent()->ViewColor());
	else
		SetViewUIColor(B_PANEL_BACKGROUND_COLOR);

	fLocalDevicesMenu->SetTargetForItems(this);
	fInquiryTimeControl->SetTarget(this);
	fPairableCheckBox->SetTarget(this);
	fReceiveCheckBox->SetTarget(this);

	LocalDevice::StartWatching(BMessenger(this),
		LocalDevice::NOTIFICATION_ADAPTER_ADDED
		| LocalDevice::NOTIFICATION_ADAPTER_REMOVED
		| LocalDevice::NOTIFICATION_ADAPTER_PROPERTY_CHANGED);

	_RequestStatus();
}


void
BluetoothSettingsView::MessageReceived(BMessage* message)
{
	switch (message->what) {
		case kMsgStatusReady:
			_ApplyStatus(message);
			break;

		case LocalDevice::NOTIFICATION_ADAPTER_ADDED:
		case LocalDevice::NOTIFICATION_ADAPTER_REMOVED:
			_RequestStatus();
			break;

		case LocalDevice::NOTIFICATION_ADAPTER_PROPERTY_CHANGED:
		{
			const char* path;
			if (message->FindString("path", &path) == B_OK
					&& fSelectedAdapterPath == path) {
				// A partial delta could be missing "pairable"/"class" if
				// something else changed -- re-fetch rather than risk
				// showing a stale value next to a fresh one.
				_RequestStatus();
			}
			break;
		}

		case kMsgLocalSwitched:
		{
			BString path;
			if (message->FindString("path", &path) == B_OK)
				_SelectAdapter(path);
			break;
		}

		case kMsgSetInquiryTime:
		{
			fSettings.SetInquiryTime(fInquiryTimeControl->Value());
			_UpdateInquiryLabel();
			break;
		}

		case kMsgSetPairable:
		{
			LocalDevice* adapter = _SelectedAdapter();
			if (adapter == NULL)
				break;
			bool pairable = fPairableCheckBox->Value() == B_CONTROL_ON;
			adapter->SetPairable(pairable, BMessenger(this),
				kMsgAdapterOpDone);
			break;
		}

		case kMsgSetReceiveFiles:
		{
			// The Deskbar BluetoothStatus replicant hosts the receive
			// agent and reloads these settings on every push.
			bool enable = fReceiveCheckBox->Value() == B_CONTROL_ON;
			fSettings.SetReceiveFiles(enable);
			fSettings.SaveSettings();
			break;
		}

		case kMsgAdapterOpDone:
			_RequestStatus();
			break;

		default:
			BView::MessageReceived(message);
			break;
	}
}


void
BluetoothSettingsView::_UpdateInquiryLabel()
{
	BString text;
	text.SetToFormat(B_TRANSLATE("%d seconds"),
		(int)fInquiryTimeControl->Value());
	fInquiryTimeControl->SetLabel(text.String());
}


void
BluetoothSettingsView::_RequestStatus()
{
	LocalDevice::FetchAllAsync(BMessenger(this), kMsgStatusReady);
}


void
BluetoothSettingsView::_ApplyStatus(BMessage* message)
{
	delete fAdapters;
	fAdapters = new LocalDevicesList(2);
	LocalDevice::DevicesFromMessage(*message, *fAdapters);

	while (fLocalDevicesMenu->CountItems() > 0) {
		BMenuItem* item = fLocalDevicesMenu->RemoveItem((int32)0);
		delete item;
	}

	if (fAdapters->CountItems() == 0) {
		BMenuItem* none = new BMenuItem(B_TRANSLATE("No adapter found"),
			NULL);
		none->SetEnabled(false);
		fLocalDevicesMenu->AddItem(none);
		none->SetMarked(true);
		fLocalDevicesMenuField->SetEnabled(false);
		fSelectedAdapterPath = "";
		_UpdateAdapterDependentControls();
		return;
	}

	fLocalDevicesMenuField->SetEnabled(true);

	// Prefer the remembered adapter if it's still present; otherwise fall
	// back to the first one, same rule BluetoothWindow uses.
	bool foundRemembered = false;
	for (int32 i = 0; i < fAdapters->CountItems(); i++) {
		LocalDevice* adapter = fAdapters->ItemAt(i);

		BMessage* itemMessage = new BMessage(kMsgLocalSwitched);
		itemMessage->AddString("path", adapter->Path());
		BMenuItem* item = new BMenuItem(adapter->GetFriendlyName().String(),
			itemMessage);
		fLocalDevicesMenu->AddItem(item);

		if (adapter->Path() == fSettings.PickedAdapterPath()) {
			item->SetMarked(true);
			fSelectedAdapterPath = adapter->Path();
			foundRemembered = true;
		}
	}

	if (!foundRemembered) {
		LocalDevice* first = fAdapters->ItemAt(0);
		fSelectedAdapterPath = first->Path();
		fLocalDevicesMenu->ItemAt(0)->SetMarked(true);
	}

	fLocalDevicesMenu->SetTargetForItems(this);
	_UpdateAdapterDependentControls();
}


void
BluetoothSettingsView::_SelectAdapter(const BString& path)
{
	fSelectedAdapterPath = path;
	fSettings.SetPickedAdapterPath(path);
	_UpdateAdapterDependentControls();
}


LocalDevice*
BluetoothSettingsView::_SelectedAdapter()
{
	if (fAdapters == NULL || fSelectedAdapterPath.IsEmpty())
		return NULL;

	for (int32 i = 0; i < fAdapters->CountItems(); i++) {
		LocalDevice* adapter = fAdapters->ItemAt(i);
		if (adapter->Path() == fSelectedAdapterPath)
			return adapter;
	}
	return NULL;
}


void
BluetoothSettingsView::_UpdateAdapterDependentControls()
{
	LocalDevice* adapter = _SelectedAdapter();
	if (adapter == NULL) {
		fPairableCheckBox->SetEnabled(false);
		fPairableCheckBox->SetValue(B_CONTROL_OFF);
		fPairableCheckBox->SetToolTip(
			B_TRANSLATE("Needs a Bluetooth adapter."));
		fDeviceClassView->SetText("-");
		return;
	}

	fPairableCheckBox->SetEnabled(true);
	fPairableCheckBox->SetToolTip((const char*)NULL);
	fPairableCheckBox->SetValue(
		adapter->IsPairable() ? B_CONTROL_ON : B_CONTROL_OFF);

	DeviceClass deviceClass = adapter->GetDeviceClass();
	if (deviceClass.IsUnknownDeviceClass()) {
		fDeviceClassView->SetText(B_TRANSLATE("Unknown"));
	} else {
		BString major;
		deviceClass.GetMajorDeviceClass(major);
		BString minor;
		deviceClass.GetMinorDeviceClass(minor);

		BString text(major);
		if (!minor.IsEmpty() && minor != " -")
			text << " (" << minor << ")";
		fDeviceClassView->SetText(text.String());
	}
}
