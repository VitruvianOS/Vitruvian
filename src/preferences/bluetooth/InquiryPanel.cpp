/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */

#include "InquiryPanel.h"

#include <math.h>

#include <Alert.h>
#include <Button.h>
#include <Catalog.h>
#include <ControlLook.h>
#include <LayoutBuilder.h>
#include <ListView.h>
#include <Messenger.h>
#include <ScrollView.h>
#include <StringView.h>
#include <TextView.h>

#include <bluetooth/DiscoveryAgent.h>
#include <bluetooth/DiscoveryListener.h>
#include <bluetooth/LocalDevice.h>
#include <bluetooth/RemoteDevice.h>

#include "DeviceListItem.h"


#undef B_TRANSLATION_CONTEXT
#define B_TRANSLATION_CONTEXT "Inquiry panel"


using namespace Bluetooth;


static const uint32 kMsgRescan = 'resc';
static const uint32 kMsgPair = 'pair';
static const uint32 kMsgPairDone = 'pdon';
static const uint32 kMsgOperationDone = 'opdn';
static const uint32 kMsgDeviceFound = 'dvfn';
static const uint32 kMsgInquiryStarted = 'inst';
static const uint32 kMsgInquiryFinished = 'infn';
static const uint32 kMsgSelected = 'seld';


namespace {

// Bridges DiscoveryListener's callbacks (which run on the listener's own
// BLooper thread, see DiscoveryListener.cpp) back to InquiryPanel's window
// thread via BMessenger -- never touches fPanel's views directly.
class PanelDiscoveryListener : public DiscoveryListener {
public:
	explicit PanelDiscoveryListener(InquiryPanel* panel)
		:
		fPanel(panel)
	{
	}

	virtual void DeviceDiscovered(RemoteDevice* device, DeviceClass cod)
	{
		BMessage message(kMsgDeviceFound);
		message.AddString("path", device->Path());
		message.AddString("address", device->GetBluetoothAddress());
		message.AddString("name", device->GetFriendlyName());
		message.AddUInt32("class", device->GetDeviceClass().Record());
		message.AddBool("paired", device->IsPaired());
		message.AddBool("connected", device->IsConnected());
		message.AddBool("trusted", device->IsTrustedDevice());
		BMessenger(fPanel).SendMessage(&message);
	}

	virtual void InquiryStarted(status_t status)
	{
		BMessage message(kMsgInquiryStarted);
		message.AddInt32("status", (int32)status);
		BMessenger(fPanel).SendMessage(&message);
	}

	virtual void InquiryCompleted(int discType)
	{
		BMessenger(fPanel).SendMessage(kMsgInquiryFinished);
	}

private:
	InquiryPanel* fPanel;
};

} // namespace


InquiryPanel::InquiryPanel(const BString& adapterPath,
	const BString& adapterName, bigtime_t inquirySeconds)
	:
	BWindow(BRect(0, 0, 0, 0), B_TRANSLATE("Add Bluetooth device"),
		B_FLOATING_WINDOW,
		B_NOT_ZOOMABLE | B_AUTO_UPDATE_SIZE_LIMITS | B_ASYNCHRONOUS_CONTROLS),
	fAdapterPath(adapterPath),
	fAdapterName(adapterName),
	fDiscoveryAgent(NULL),
	fDiscoveryListener(NULL),
	fInquirySeconds(inquirySeconds),
	fScanning(false),
	fStartFailed(false)
{
	fAdapterView = new BStringView("adapter", "");
	if (!adapterName.IsEmpty()) {
		BString text(B_TRANSLATE("Adapter: %name%"));
		text.ReplaceFirst("%name%", adapterName);
		fAdapterView->SetText(text.String());
	}

	fMessageView = new BTextView("message");
	fMessageView->MakeEditable(false);
	fMessageView->MakeSelectable(false);
	fMessageView->SetWordWrap(true);
	fMessageView->SetViewUIColor(B_PANEL_BACKGROUND_COLOR);
	rgb_color textColor = ui_color(B_PANEL_TEXT_COLOR);
	fMessageView->SetFontAndColor(be_plain_font, B_FONT_ALL, &textColor);
	fMessageView->SetExplicitMinSize(BSize(be_plain_font->Size() * 28,
		B_SIZE_UNSET));
	_SetMessage(B_TRANSLATE("Scanning for nearby devices" B_UTF8_ELLIPSIS));

	fDeviceList = new BListView("found_devices", B_SINGLE_SELECTION_LIST);
	fDeviceList->SetSelectionMessage(new BMessage(kMsgSelected));
	fScrollView = new BScrollView("scroll", fDeviceList, 0, false, true);

	// About five rows regardless of how many devices are found.
	font_height fontHeight;
	be_plain_font->GetHeight(&fontHeight);
	const float spacing = be_control_look->DefaultItemSpacing();
	const float row = 2 * ceilf(fontHeight.ascent + fontHeight.descent
		+ fontHeight.leading) + 3 * spacing;
	fScrollView->SetExplicitMinSize(BSize(B_SIZE_UNSET, 5 * row));

	fPairButton = new BButton("pair", B_TRANSLATE("Pair" B_UTF8_ELLIPSIS),
		new BMessage(kMsgPair));
	fPairButton->SetEnabled(false);
	SetDefaultButton(fPairButton);

	fRescanButton = new BButton("rescan",
		B_TRANSLATE("Scan again"), new BMessage(kMsgRescan));

	fCloseButton = new BButton("close", B_TRANSLATE("Close"),
		new BMessage(B_QUIT_REQUESTED));

	BLayoutBuilder::Group<>(this, B_VERTICAL, B_USE_DEFAULT_SPACING)
		.SetInsets(B_USE_WINDOW_INSETS)
		.Add(fAdapterView)
		.Add(fMessageView)
		.Add(fScrollView)
		.AddGroup(B_HORIZONTAL, B_USE_DEFAULT_SPACING)
			.Add(fRescanButton)
			.AddGlue()
			.Add(fCloseButton)
			.Add(fPairButton)
		.End()
	.End();

	fDiscoveryAgent = new DiscoveryAgent(fAdapterPath);
	fDiscoveryListener = new PanelDiscoveryListener(this);

	CenterOnScreen();

	_StartInquiry();
}


InquiryPanel::~InquiryPanel()
{
	_StopInquiry();
	delete fDiscoveryAgent;
	// fDiscoveryListener is a BLooper; it quits itself via CancelInquiry's
	// StopWatching, but we still own the initial allocation until Run().
}


void
InquiryPanel::_StartInquiry()
{
	fScanning = true;
	fStartFailed = false;
	_SetMessage(B_TRANSLATE("Scanning for nearby devices" B_UTF8_ELLIPSIS));
	fDeviceList->MakeEmpty();
	fPairButton->SetEnabled(false);
	fRescanButton->SetEnabled(false);

	if (fInquirySeconds > 0)
		fDiscoveryAgent->StartInquiry(fDiscoveryListener, fInquirySeconds);
	else
		fDiscoveryAgent->StartInquiry(fDiscoveryListener);
}


void
InquiryPanel::_StopInquiry()
{
	if (fDiscoveryAgent != NULL && fDiscoveryListener != NULL)
		fDiscoveryAgent->CancelInquiry(fDiscoveryListener);
	fScanning = false;
}


void
InquiryPanel::MessageReceived(BMessage* message)
{
	switch (message->what) {
		case kMsgInquiryStarted:
		{
			int32 status = B_ERROR;
			message->FindInt32("status", &status);
			InquiryStarted((status_t)status);
			break;
		}

		case kMsgDeviceFound:
			DeviceFound(message);
			break;

		case kMsgInquiryFinished:
			InquiryFinished();
			break;

		case kMsgRescan:
			_StartInquiry();
			break;

		case kMsgSelected:
			_UpdateButtons();
			break;

		case kMsgPair:
		{
			int32 selection = fDeviceList->CurrentSelection();
			DeviceListItem* item = selection >= 0
				? (DeviceListItem*)fDeviceList->ItemAt(selection) : NULL;
			if (item != NULL) {
				BMessage info;
				info.AddString("path", item->Path());
				RemoteDevice device(info);
				// On success we connect it so its audio profiles come up
				// without a second click.
				fPendingConnectPath = item->Path();
				device.Pair(BMessenger(this), kMsgPairDone);
				_SetMessage(B_TRANSLATE("Pairing" B_UTF8_ELLIPSIS));
			}
			break;
		}

		case kMsgPairDone:
		{
			int32 status = B_ERROR;
			message->FindInt32("status", &status);
			if (status == B_OK) {
				_SetMessage(B_TRANSLATE("Paired."));
				// A freshly paired headset must also have its profiles
				// (A2DP/HSP) activated or it never becomes an audio
				// device; pairing alone does not do that.
				if (!fPendingConnectPath.IsEmpty()) {
					BMessage info;
					info.AddString("path", fPendingConnectPath);
					RemoteDevice(info).Connect(BMessenger(this),
						kMsgOperationDone);
				}
			} else {
				// The BluetoothStatus replicant, not this preflet, owns the
				// org.bluez.Agent1 pairing agent; if it isn't running there
				// is no one to answer the passkey exchange and BlueZ
				// rejects the request. Also covers a real user-declined
				// pairing.
				BString text = B_TRANSLATE(
					"Pairing failed. Make sure the Bluetooth status item is "
					"running (it registers the pairing agent), or the "
					"remote device may have declined.");
				BAlert* alert = new BAlert(B_TRANSLATE("Pairing failed"),
					text, B_TRANSLATE("OK"));
				alert->Go(NULL);
				_SetMessage(B_TRANSLATE("Pairing failed."));
			}
			fPendingConnectPath = "";
			break;
		}

		case kMsgOperationDone:
			// Connect completed; nothing to redraw here, the panel's list
			// shows discovery state, not connection state.
			break;

		default:
			BWindow::MessageReceived(message);
			break;
	}
}


void
InquiryPanel::DeviceFound(BMessage* deviceInfo)
{
	BString path;
	deviceInfo->FindString("path", &path);

	// A rescan may re-report an address already in the list; replace rather
	// than duplicate.
	for (int32 i = 0; i < fDeviceList->CountItems(); i++) {
		DeviceListItem* existing = (DeviceListItem*)fDeviceList->ItemAt(i);
		if (existing->Path() == path) {
			RemoteDevice device(*deviceInfo);
			existing->UpdateFrom(device);
			fDeviceList->InvalidateItem(i);
			return;
		}
	}

	RemoteDevice device(*deviceInfo);
	fDeviceList->AddItem(new DeviceListItem(device));
	_UpdateButtons();
}


void
InquiryPanel::InquiryStarted(status_t status)
{
	if (status != B_OK) {
		// InquiryFinished() still fires when the timer expires and must not
		// turn a refused StartDiscovery into a misleading "no devices found".
		fStartFailed = true;
		_SetMessage(B_TRANSLATE("Could not start scanning. Check "
			"that Bluetooth is powered on and not blocked."));
		return;
	}

	_SetMessage(B_TRANSLATE("Scanning for nearby devices" B_UTF8_ELLIPSIS));
}


void
InquiryPanel::InquiryFinished()
{
	fScanning = false;
	if (!fStartFailed) {
		if (fDeviceList->CountItems() == 0) {
			_SetMessage(B_TRANSLATE("Scan complete. No devices found. Make "
				"sure the device is on and discoverable, then choose Scan "
				"again."));
		}
	}
	fRescanButton->SetEnabled(true);
	_UpdateButtons();
}


void
InquiryPanel::_SetMessage(const char* text)
{
	fMessageView->SetText(text);
}


void
InquiryPanel::_UpdateButtons()
{
	bool selected = fDeviceList->CurrentSelection() >= 0;
	fPairButton->SetEnabled(selected);

	if (!fScanning && !fStartFailed && fDeviceList->CountItems() > 0) {
		_SetMessage(selected
			? B_TRANSLATE("Choose Pair to pair with the selected device.")
			: B_TRANSLATE("Select a device, then choose Pair."));
	}
}


bool
InquiryPanel::QuitRequested()
{
	_StopInquiry();
	return true;
}
