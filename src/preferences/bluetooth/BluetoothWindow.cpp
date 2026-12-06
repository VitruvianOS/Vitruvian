/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */

#include "BluetoothWindow.h"

#include <bluetooth/LocalDevice.h>
#include <bluetooth/RemoteDevice.h>

#include <ObexClient.h>
#include <ObexTransferWindow.h>

#include <cstring>

#include <Alert.h>
#include <Application.h>
#include <Button.h>
#include <CardLayout.h>
#include <Catalog.h>
#include <GroupView.h>
#include <CheckBox.h>
#include <ControlLook.h>
#include <Deskbar.h>
#include <Entry.h>
#include <FilePanel.h>
#include <LayoutBuilder.h>
#include <ListItem.h>
#include <Messenger.h>
#include <OutlineListView.h>
#include <Path.h>
#include <PopUpMenu.h>
#include <MenuItem.h>
#include <Roster.h>
#include <ScrollView.h>
#include <String.h>
#include <StringView.h>
#include <TextView.h>
#include <TabView.h>
#include <ToolTip.h>

#include "BluetoothSettingsView.h"
#include "DeviceListItem.h"
#include "InquiryPanel.h"


#undef B_TRANSLATION_CONTEXT
#define B_TRANSLATION_CONTEXT "Bluetooth"


static const uint32 kMsgToggleReplicant = 'trep';
static const uint32 kMsgReplicantToggled = 'trpd';
static const uint32 kMsgInitialScan = 'inis';
static const bigtime_t kOpenInquiryTimeout = 10000000;
static const uint32 kMsgStatusReady = 'btst';
static const uint32 kMsgAdapterOpDone = 'btao';
static const uint32 kMsgOperationDone = 'btod';
static const uint32 kMsgPairDone = 'btpd';
static const uint32 kMsgSelectionChanged = 'btsl';

static const uint32 kMsgTogglePowered = 'btpw';
static const uint32 kMsgToggleDiscoverable = 'btdv';
static const uint32 kMsgAdd = 'btAd';
static const uint32 kMsgRemove = 'btRm';
static const uint32 kMsgPair = 'btPr';
static const uint32 kMsgConnect = 'btCn';
static const uint32 kMsgDisconnect = 'btDc';
static const uint32 kMsgTrust = 'btTr';
static const uint32 kMsgBlock = 'btBl';
static const uint32 kMsgRefresh = 'btRf';
static const uint32 kMsgSendFiles = 'btSf';
static const uint32 kMsgAlwaysAccept = 'btAa';
static const uint32 kMsgFilesChosen = 'btFc';
static const uint32 kMsgShowContextMenu = 'btCm';

// Must match BluetoothStatus.rdef's app_signature exactly (also mirrored as
// kSignature in BluetoothStatus.cpp, which lives in a different binary and
// isn't link-visible from here).
static const char* kBluetoothStatusSignature
	= "application/x-vnd.vos-BluetoothStatus";

// The BView name BluetoothStatusView archives itself under (see its
// constructor) -- BDeskbar's item-lookup API works by that name.
static const char* kBluetoothStatusDeskbarItemName = "BluetoothStatus";


using namespace Bluetooth;


namespace {

// Dimmed, unselectable row shown under an empty section header.
class HintItem : public BStringItem {
public:
	HintItem(const char* text)
		:
		BStringItem(text, 1, true)
	{
		SetEnabled(false);
	}

	virtual void DrawItem(BView* owner, BRect frame, bool complete)
	{
		rgb_color back = owner->ViewColor();
		owner->SetLowColor(back);
		owner->FillRect(frame, B_SOLID_LOW);

		font_height height;
		owner->GetFontHeight(&height);
		owner->SetHighColor(mix_color(ui_color(B_LIST_ITEM_TEXT_COLOR), back,
			100));
		owner->DrawString(Text(), BPoint(frame.left
			+ be_control_look->DefaultItemSpacing() + 2 * OutlineLevel()
				* be_control_look->DefaultItemSpacing(),
			frame.top + ceilf(height.ascent)
				+ be_control_look->DefaultItemSpacing() / 2));
	}
};


// Forwards a secondary click to the window, which owns the menu.
class DeviceOutlineView : public BOutlineListView {
public:
	DeviceOutlineView(const char* name)
		:
		BOutlineListView(name, B_SINGLE_SELECTION_LIST)
	{
	}

	virtual void MouseDown(BPoint where)
	{
		BMessage* current = Window() != NULL
			? Window()->CurrentMessage() : NULL;
		int32 buttons = 0;
		if (current != NULL)
			current->FindInt32("buttons", &buttons);

		if ((buttons & B_SECONDARY_MOUSE_BUTTON) != 0) {
			int32 index = IndexOf(where);
			if (index >= 0) {
				Select(index);
				BMessage message(kMsgShowContextMenu);
				message.AddPoint("where", ConvertToScreen(where));
				Window()->PostMessage(&message);
			}
			return;
		}
		BOutlineListView::MouseDown(where);
	}
};

} // namespace


BluetoothWindow::BluetoothWindow()
	:
	BWindow(BRect(0, 0, 0, 0), B_TRANSLATE("Bluetooth"),
		B_TITLED_WINDOW, B_ASYNCHRONOUS_CONTROLS | B_NOT_ZOOMABLE
			| B_AUTO_UPDATE_SIZE_LIMITS),
	fReplicantOpPending(false),
	fHasAdapter(false),
	fAdapterPowered(false),
	fOpenInquiryDeadline(0)
{
	fPoweredCheckBox = new BCheckBox("powered", B_TRANSLATE("Powered"),
		new BMessage(kMsgTogglePowered));
	fDiscoverableCheckBox = new BCheckBox("discoverable",
		B_TRANSLATE("Discoverable"), new BMessage(kMsgToggleDiscoverable));

	fAdapterNameView = new BStringView("adapter_name", "");
	fAdapterNameView->SetFont(be_bold_font);
	fAdapterAddressView = new BStringView("adapter_address", "");
	fAdapterAddressView->SetFont(be_fixed_font);

	fDeviceList = new DeviceOutlineView("device_list");
	fDeviceList->SetSelectionMessage(new BMessage(kMsgSelectionChanged));

	fPairedHeader = new BStringItem(B_TRANSLATE("Paired devices"));
	fAvailableHeader = new BStringItem(B_TRANSLATE("Available devices"));
	fDeviceList->AddItem(fPairedHeader);
	fDeviceList->AddItem(fAvailableHeader);

	fScrollView = new BScrollView("device_scroll", fDeviceList, 0, false,
		true);

	// A few rows, so the minimum does not follow the device count.
	font_height listFontHeight;
	be_plain_font->GetHeight(&listFontHeight);
	const float row = ceilf(listFontHeight.ascent + listFontHeight.descent
		+ listFontHeight.leading) + 2 * be_control_look->DefaultItemSpacing();
	fScrollView->SetExplicitMinSize(BSize(B_SIZE_UNSET, 5 * row));
	fScrollView->SetExplicitAlignment(BAlignment(B_ALIGN_USE_FULL_WIDTH,
		B_ALIGN_USE_FULL_HEIGHT));

	fNoAdapterTitleView = new BStringView("no_adapter_title", "");
	fNoAdapterTitleView->SetFont(be_bold_font);
	fNoAdapterTitleView->SetAlignment(B_ALIGN_CENTER);

	fEmptyStateView = new BTextView("empty_state");
	fEmptyStateView->MakeEditable(false);
	fEmptyStateView->MakeSelectable(false);
	fEmptyStateView->SetWordWrap(true);
	fEmptyStateView->SetAlignment(B_ALIGN_CENTER);
	fEmptyStateView->SetViewUIColor(B_PANEL_BACKGROUND_COLOR);
	rgb_color textColor = ui_color(B_PANEL_TEXT_COLOR);
	fEmptyStateView->SetFontAndColor(be_plain_font, B_FONT_ALL, &textColor);

	fCheckAgainButton = new BButton("check_again",
		B_TRANSLATE("Check again"), new BMessage(kMsgRefresh));

	fAddButton = new BButton("add", B_TRANSLATE("Add device" B_UTF8_ELLIPSIS),
		new BMessage(kMsgAdd));
	fPairButton = new BButton("pair", B_TRANSLATE("Pair" B_UTF8_ELLIPSIS),
		new BMessage(kMsgPair));
	fConnectDisconnectButton = new BButton("connectdisconnect",
		B_TRANSLATE("Connect"), new BMessage(kMsgConnect));
	fRefreshButton = new BButton("refresh", B_TRANSLATE("Refresh"),
		new BMessage(kMsgRefresh));
	fSendFilesButton = new BButton("sendfiles",
		B_TRANSLATE("Send files" B_UTF8_ELLIPSIS),
		new BMessage(kMsgSendFiles));

	// Stable width for the toggling button: both labels fit.
	{
		const char* shorter = B_TRANSLATE("Connect");
		const char* longer = B_TRANSLATE("Disconnect");
		float width = fConnectDisconnectButton->PreferredSize().width
			- be_plain_font->StringWidth(shorter)
			+ be_plain_font->StringWidth(longer);
		fConnectDisconnectButton->SetExplicitMinSize(
			BSize(width, B_SIZE_UNSET));
	}

	fShowReplicantCheckBox = new BCheckBox("showReplicantCheckBox",
		B_TRANSLATE("Show Bluetooth status in Deskbar"),
		new BMessage(kMsgToggleReplicant));
	fShowReplicantCheckBox->SetValue(_IsReplicantInstalled());

	BView* contentView = BLayoutBuilder::Group<>(B_VERTICAL,
			B_USE_DEFAULT_SPACING)
		.Add(fScrollView)
		.AddGroup(B_HORIZONTAL, B_USE_DEFAULT_SPACING)
			.Add(fConnectDisconnectButton)
			.Add(fPairButton)
			.Add(fSendFilesButton)
			.AddGlue()
		.End()
		.AddGroup(B_HORIZONTAL, B_USE_DEFAULT_SPACING)
			.Add(fAddButton)
			.Add(fRefreshButton)
			.AddGlue()
		.End()
		.View();

	BView* emptyView = BLayoutBuilder::Group<>(B_VERTICAL,
			B_USE_DEFAULT_SPACING)
		.AddGlue()
		.Add(fNoAdapterTitleView)
		.Add(fEmptyStateView)
		.AddGroup(B_HORIZONTAL, 0)
			.AddGlue()
			.Add(fCheckAgainButton)
			.AddGlue()
		.End()
		.AddGlue()
		.View();

	fHeaderView = new BGroupView(B_HORIZONTAL, B_USE_DEFAULT_SPACING);
	BLayoutBuilder::Group<>(fHeaderView)
		.AddGroup(B_VERTICAL, B_USE_SMALL_SPACING)
			.Add(fAdapterNameView)
			.Add(fAdapterAddressView)
		.End()
		.AddGlue()
		.Add(fPoweredCheckBox)
		.Add(fDiscoverableCheckBox);

	BView* devicesPage = BLayoutBuilder::Group<>(B_VERTICAL,
			B_USE_DEFAULT_SPACING)
		.SetInsets(B_USE_DEFAULT_SPACING)
		.Add(fHeaderView)
		.AddCards()
			.Add(contentView)
			.Add(emptyView)
			.GetLayout(&fContentCards)
		.End()
		.Add(fShowReplicantCheckBox)
	.View();
	devicesPage->SetName(B_TRANSLATE("Devices"));

	fSettings.LoadSettings();
	fSettingsView = new BluetoothSettingsView("settingsPage", fSettings);
	fSettingsView->SetName(B_TRANSLATE("Settings"));

	fTabView = new BTabView("tabs", B_WIDTH_FROM_LABEL);
	fTabView->AddTab(devicesPage);
	fTabView->AddTab(fSettingsView);

	fTabView->SetBorder(B_NO_BORDER);
	fTabView->SetExplicitMaxSize(BSize(B_SIZE_UNLIMITED, B_SIZE_UNLIMITED));

	BLayoutBuilder::Group<>(this, B_VERTICAL)
		.SetInsets(B_USE_WINDOW_INSETS)
		.Add(fTabView)
	.End();

	_ShowLoadingState();
	_UpdateButtons();

	// Watch adapter/device changes for as long as this window lives -- the
	// preflet reacts to notifications instead of polling. BlueZBackend's
	// multi-watcher support means this coexists fine with an InquiryPanel's
	// own DiscoveryAgent scan.
	LocalDevice::StartWatching(BMessenger(this),
		LocalDevice::NOTIFICATION_ADAPTER_ADDED
		| LocalDevice::NOTIFICATION_ADAPTER_REMOVED
		| LocalDevice::NOTIFICATION_ADAPTER_PROPERTY_CHANGED
		| LocalDevice::NOTIFICATION_DEVICE_CONNECTED
		| LocalDevice::NOTIFICATION_DEVICE_DISCONNECTED
		| LocalDevice::NOTIFICATION_DEVICE_PROPERTY_CHANGED);

	CenterOnScreen();

	// Deferred, not called here: FetchStatusAsync does a blocking-shaped
	// round trip through the dispatch thread; queuing it before Show() would
	// still be fine since it's async, but keep the same "nothing before
	// Show()" discipline as the rest of this project so a slow/absent
	// bluetoothd can never delay the window appearing.
	PostMessage(kMsgInitialScan);
}


BluetoothWindow::~BluetoothWindow()
{
	LocalDevice::StopWatching(BMessenger(this));

	// fSettingsView mutates fSettings live but never persists it itself
	// (see BluetoothSettingsView.h) -- this is the one save point.
	fSettings.SaveSettings();
}


void
BluetoothWindow::MessageReceived(BMessage* message)
{
	switch (message->what) {
		case kMsgInitialScan:
		case kMsgRefresh:
			_RequestStatusUpdate();
			break;

		case kMsgSendFiles:
			_DoSendFiles();
			break;

		case kMsgAlwaysAccept:
			_DoToggleAlwaysAccept();
			break;

		case kMsgShowContextMenu:
			_ShowContextMenu(message);
			break;

		case kMsgFilesChosen:
			_ApplyFilesChosen(message);
			break;

		case kMsgStatusReady:
			_ApplyStatusUpdate(message);
			break;

		case LocalDevice::NOTIFICATION_ADAPTER_ADDED:
		case LocalDevice::NOTIFICATION_ADAPTER_REMOVED:
		case LocalDevice::NOTIFICATION_DEVICE_CONNECTED:
		case LocalDevice::NOTIFICATION_DEVICE_DISCONNECTED:
			// Coarse but correct: re-fetch the whole snapshot rather than
			// hand-patch state from a partial notification.
			_RequestStatusUpdate();
			break;

		case LocalDevice::NOTIFICATION_ADAPTER_PROPERTY_CHANGED:
		case LocalDevice::NOTIFICATION_DEVICE_PROPERTY_CHANGED:
			_ApplyPropertyChanged(message);
			break;

		case kMsgAdapterOpDone:
		case kMsgOperationDone:
			_RequestStatusUpdate();
			break;

		case kMsgPairDone:
		{
			int32 status = B_ERROR;
			message->FindInt32("status", &status);
			if (status != B_OK) {
				// See InquiryPanel's identical handling: the pairing agent
				// lives in the BluetoothStatus replicant , not here.
				BString text = B_TRANSLATE(
					"Pairing failed. Make sure the Bluetooth status item is "
					"running (it registers the pairing agent), or the "
					"remote device may have declined.");
				BAlert* alert = new BAlert(B_TRANSLATE("Pairing failed"),
					text, B_TRANSLATE("OK"));
				alert->Go(NULL);
			} else if (!fPendingConnectPath.IsEmpty()) {
				// A freshly paired headset must also have its profiles
				// (A2DP/HSP) activated or it never becomes an audio
				// device; pairing alone does not do that.
				BMessage info;
				info.AddString("path", fPendingConnectPath);
				RemoteDevice(info).Connect(BMessenger(this),
					kMsgOperationDone);
			}
			fPendingConnectPath = "";
			_RequestStatusUpdate();
			break;
		}

		case kMsgToggleReplicant:
			_ToggleReplicant();
			break;

		case kMsgReplicantToggled:
			_ApplyReplicantToggled(message);
			break;

		case kMsgTogglePowered:
			_SetPowered(fPoweredCheckBox->Value() == B_CONTROL_ON);
			break;

		case kMsgToggleDiscoverable:
			_SetDiscoverable(fDiscoverableCheckBox->Value() == B_CONTROL_ON);
			break;

		case kMsgSelectionChanged:
			_UpdateButtons();
			break;

		case kMsgAdd:
			_DoAdd();
			break;

		case kMsgOpenInquiry:
			fOpenInquiryDeadline = system_time() + kOpenInquiryTimeout;
			_OpenInquiryIfPending();
			break;

		case kMsgRemove:
			_DoRemove();
			break;

		case kMsgPair:
			_DoPair();
			break;

		case kMsgConnect:
			_DoToggleConnect();
			break;

		case kMsgDisconnect:
			_DoDisconnect();
			break;

		case kMsgTrust:
			_DoToggleTrust();
			break;

		case kMsgBlock:
			_DoToggleBlock();
			break;

		default:
			BWindow::MessageReceived(message);
			break;
	}
}


bool
BluetoothWindow::QuitRequested()
{
	be_app->PostMessage(B_QUIT_REQUESTED);
	return true;
}


void
BluetoothWindow::_ShowLoadingState()
{
	fHeaderView->Hide();
	fNoAdapterTitleView->SetText(B_TRANSLATE("Loading" B_UTF8_ELLIPSIS));
	fEmptyStateView->SetText("");
	fCheckAgainButton->Hide();
	fPoweredCheckBox->SetEnabled(false);
	fDiscoverableCheckBox->SetEnabled(false);
	if (fContentCards != NULL)
		fContentCards->SetVisibleItem((int32)1);
}


void
BluetoothWindow::_ShowNoAdapterState()
{
	fHasAdapter = false;
	fAdapterPath = "";

	fAdapterNameView->SetText("");
	fAdapterAddressView->SetText("");
	fPoweredCheckBox->SetEnabled(false);
	fPoweredCheckBox->SetValue(B_CONTROL_OFF);
	fDiscoverableCheckBox->SetEnabled(false);
	fDiscoverableCheckBox->SetValue(B_CONTROL_OFF);
	fHeaderView->Hide();

	fNoAdapterTitleView->SetText(B_TRANSLATE("No Bluetooth adapter found"));
	fEmptyStateView->SetText(B_TRANSLATE(
		"Plug in a Bluetooth adapter. If one is already connected, make "
		"sure the Bluetooth service is running."));
	if (fCheckAgainButton->IsHidden())
		fCheckAgainButton->Show();

	if (fContentCards != NULL)
		fContentCards->SetVisibleItem((int32)1);

	_UpdateButtons();
}


void
BluetoothWindow::_RequestStatusUpdate()
{
	status_t status = LocalDevice::FetchStatusAsync(BMessenger(this),
		kMsgStatusReady);
	if (status != B_OK)
		_ShowNoAdapterState();
}


void
BluetoothWindow::_ApplyStatusUpdate(BMessage* message)
{
	BMessage adaptersReply;
	message->FindMessage("adapters", &adaptersReply);

	LocalDevicesList adapters(2);
	LocalDevice::DevicesFromMessage(adaptersReply, adapters);

	if (adapters.CountItems() == 0) {
		_ShowNoAdapterState();
		return;
	}

	// One adapter is the common case and the only one QEMU/most desktops
	// ever expose; picking the first keeps the UI from needing an adapter
	// picker nobody would use.
	LocalDevice* adapter = adapters.ItemAt(0);
	fHasAdapter = true;
	fAdapterPath = adapter->Path();
	fAdapterPowered = adapter->IsPowered();

	fAdapterNameView->SetText(adapter->GetFriendlyName().String());
	fAdapterAddressView->SetText(adapter->GetBluetoothAddress().String());

	if (fHeaderView->IsHidden())
		fHeaderView->Show();
	fPoweredCheckBox->SetEnabled(true);
	fPoweredCheckBox->SetValue(fAdapterPowered ? B_CONTROL_ON : B_CONTROL_OFF);
	fDiscoverableCheckBox->SetEnabled(fAdapterPowered);
	_UpdateDiscoverableTip();
	fDiscoverableCheckBox->SetValue(
		adapter->IsDiscoverable() ? B_CONTROL_ON : B_CONTROL_OFF);

	if (fContentCards != NULL)
		fContentCards->SetVisibleItem((int32)0);

	BMessage devicesReply;
	message->FindMessage("devices", &devicesReply);
	_RebuildDeviceList(&devicesReply);

	_UpdateButtons();
	_OpenInquiryIfPending();
}


void
BluetoothWindow::_OpenInquiryIfPending()
{
	// The first status can predate BlueZ enumeration: keep the request
	// until an adapter shows up or it expires.
	if (fOpenInquiryDeadline == 0)
		return;

	if (system_time() > fOpenInquiryDeadline) {
		fOpenInquiryDeadline = 0;
		return;
	}

	if (!fHasAdapter)
		return;

	fOpenInquiryDeadline = 0;
	_DoAdd();
}


void
BluetoothWindow::_ApplyPropertyChanged(BMessage* message)
{
	const char* path;
	if (message->FindString("path", &path) != B_OK)
		return;

	if (path == fAdapterPath) {
		bool value;
		if (message->FindBool("powered", &value) == B_OK) {
			fAdapterPowered = value;
			fPoweredCheckBox->SetValue(value ? B_CONTROL_ON : B_CONTROL_OFF);
			fDiscoverableCheckBox->SetEnabled(value);
			_UpdateDiscoverableTip();
		}
		if (message->FindBool("discoverable", &value) == B_OK)
			fDiscoverableCheckBox->SetValue(value ? B_CONTROL_ON
				: B_CONTROL_OFF);
		return;
	}

	// A device property changed (e.g. Connected toggled by an external
	// pairing tool) -- the connected/paired badge and section it belongs to
	// can both change, so re-fetch rather than patch a single row.
	_RequestStatusUpdate();
}


void
BluetoothWindow::_RebuildDeviceList(BMessage* devicesReply)
{
	RemoteDevicesList devices(10);
	RemoteDevice::DevicesFromMessage(*devicesReply, devices);

	// BOutlineListView has no bulk "remove children of this header" call --
	// walk it backwards, in a range bounded by the header positions.
	for (int32 i = fDeviceList->CountItems() - 1; i >= 0; i--) {
		BListItem* item = fDeviceList->ItemAt(i);
		if (item != fPairedHeader && item != fAvailableHeader)
			delete fDeviceList->RemoveItem(i);
	}

	int32 pairedInsertAt = fDeviceList->IndexOf(fAvailableHeader);
	int32 availableInsertAt = fDeviceList->CountItems();
	int32 pairedCount = 0;
	int32 availableCount = 0;

	for (int32 i = 0; i < devices.CountItems(); i++) {
		RemoteDevice* device = devices.ItemAt(i);
		DeviceListItem* item = new DeviceListItem(*device);
		item->SetOutlineLevel(1);

		if (device->IsPaired()) {
			fDeviceList->AddItem(item, pairedInsertAt);
			pairedInsertAt++;
			availableInsertAt++;
			pairedCount++;
		} else {
			fDeviceList->AddItem(item, availableInsertAt++);
			availableCount++;
		}
	}

	if (availableCount == 0) {
		fDeviceList->AddItem(new HintItem(B_TRANSLATE(
			"No devices found. Choose Add device" B_UTF8_ELLIPSIS
			" to search.")), availableInsertAt);
	}
	if (pairedCount == 0) {
		fDeviceList->AddItem(new HintItem(B_TRANSLATE("No paired devices")),
			pairedInsertAt);
	}

	fDeviceList->Collapse(fPairedHeader);
	fDeviceList->Collapse(fAvailableHeader);
	fDeviceList->Expand(fPairedHeader);
	fDeviceList->Expand(fAvailableHeader);
}


DeviceListItem*
BluetoothWindow::_SelectedDevice()
{
	int32 selection = fDeviceList->CurrentSelection();
	if (selection < 0)
		return NULL;

	return dynamic_cast<DeviceListItem*>(fDeviceList->ItemAt(selection));
}


void
BluetoothWindow::_UpdateDiscoverableTip()
{
	if (fAdapterPowered)
		fDiscoverableCheckBox->SetToolTip((const char*)NULL);
	else {
		fDiscoverableCheckBox->SetToolTip(
			B_TRANSLATE("Turn Bluetooth on first."));
	}
}


void
BluetoothWindow::_UpdateButtons()
{
	const char* selectFirst = B_TRANSLATE("Select a device first.");
	const char* powerFirst = B_TRANSLATE("Turn Bluetooth on first.");

	bool canAdd = fHasAdapter && fAdapterPowered;
	fAddButton->SetEnabled(canAdd);
	fAddButton->SetToolTip(canAdd ? (const char*)NULL : powerFirst);

	DeviceListItem* item = _SelectedDevice();
	bool paired = item != NULL && item->IsPaired();

	fPairButton->SetEnabled(item != NULL && !item->IsPaired());
	fPairButton->SetToolTip(item == NULL ? selectFirst : (const char*)NULL);

	fConnectDisconnectButton->SetEnabled(paired);
	fConnectDisconnectButton->SetLabel(item != NULL && item->IsConnected()
		? B_TRANSLATE("Disconnect") : B_TRANSLATE("Connect"));
	fConnectDisconnectButton->SetToolTip(
		item == NULL ? selectFirst : (const char*)NULL);

	fSendFilesButton->SetEnabled(paired);
	fSendFilesButton->SetToolTip(
		item == NULL ? selectFirst : (const char*)NULL);

	fRefreshButton->SetEnabled(fHasAdapter);
	fRefreshButton->SetToolTip(fHasAdapter ? (const char*)NULL
		: B_TRANSLATE("Needs a Bluetooth adapter."));
}


void
BluetoothWindow::_ShowContextMenu(BMessage* message)
{
	DeviceListItem* item = _SelectedDevice();
	BPoint where;
	if (item == NULL || message->FindPoint("where", &where) != B_OK)
		return;

	BPopUpMenu* menu = new BPopUpMenu("device_menu", false, false);
	BMenuItem* trust = new BMenuItem(item->IsTrusted()
		? B_TRANSLATE("Untrust") : B_TRANSLATE("Trust"),
		new BMessage(kMsgTrust));
	// Trust only affects reconnection of an already-bonded device.
	trust->SetEnabled(item->IsPaired());
	menu->AddItem(trust);

	BMenuItem* block = new BMenuItem(item->IsBlocked()
		? B_TRANSLATE("Unblock") : B_TRANSLATE("Block"),
		new BMessage(kMsgBlock));
	menu->AddItem(block);

	BMenuItem* accept = new BMenuItem(B_TRANSLATE("Always accept files"),
		new BMessage(kMsgAlwaysAccept));
	accept->SetEnabled(item->IsPaired() && item->IsTrusted());
	accept->SetMarked(item->IsPaired()
		&& fSettings.AlwaysAccept(item->Address()));
	menu->AddItem(accept);

	menu->AddSeparatorItem();
	BMenuItem* remove = new BMenuItem(B_TRANSLATE("Remove"),
		new BMessage(kMsgRemove));
	remove->SetEnabled(item->IsPaired());
	menu->AddItem(remove);

	menu->SetTargetForItems(this);
	menu->Go(where, true, true, true);
}


void
BluetoothWindow::_SetPowered(bool powered)
{
	if (!fHasAdapter)
		return;

	BMessage info;
	info.AddString("path", fAdapterPath);
	LocalDevice adapter(info);
	adapter.SetPowered(powered, BMessenger(this), kMsgAdapterOpDone);
}


void
BluetoothWindow::_SetDiscoverable(bool discoverable)
{
	if (!fHasAdapter)
		return;

	BMessage info;
	info.AddString("path", fAdapterPath);
	LocalDevice adapter(info);
	adapter.SetDiscoverable(discoverable, BMessenger(this),
		kMsgAdapterOpDone);
}


void
BluetoothWindow::_DoAdd()
{
	if (!fHasAdapter)
		return;

	InquiryPanel* panel = new InquiryPanel(fAdapterPath,
		fAdapterNameView->Text(),
		fSettings.InquiryTime() * 1000000LL);
	panel->Show();
}


void
BluetoothWindow::_DoRemove()
{
	DeviceListItem* item = _SelectedDevice();
	if (item == NULL || !item->IsPaired())
		return;

	BMessage info;
	info.AddString("path", item->Path());
	RemoteDevice device(info);
	device.Unpair(BMessenger(this), kMsgOperationDone);
}


void
BluetoothWindow::_DoPair()
{
	DeviceListItem* item = _SelectedDevice();
	if (item == NULL || item->IsPaired())
		return;

	BMessage info;
	info.AddString("path", item->Path());
	RemoteDevice device(info);
	// Remember who is pairing: on success we connect it right away so its
	// audio profiles activate without a second trip through the list.
	fPendingConnectPath = item->Path();
	device.Pair(BMessenger(this), kMsgPairDone);
}


void
BluetoothWindow::_DoConnect()
{
	DeviceListItem* item = _SelectedDevice();
	if (item == NULL || !item->IsPaired() || item->IsConnected())
		return;

	BMessage info;
	info.AddString("path", item->Path());
	RemoteDevice device(info);
	device.Connect(BMessenger(this), kMsgOperationDone);
}


void
BluetoothWindow::_DoToggleConnect()
{
	DeviceListItem* item = _SelectedDevice();
	if (item == NULL || !item->IsPaired())
		return;

	if (item->IsConnected())
		_DoDisconnect();
	else
		_DoConnect();
}


void
BluetoothWindow::_DoDisconnect()
{
	DeviceListItem* item = _SelectedDevice();
	if (item == NULL || !item->IsConnected())
		return;

	BMessage info;
	info.AddString("path", item->Path());
	RemoteDevice device(info);
	device.Disconnect(BMessenger(this), kMsgOperationDone);
}


void
BluetoothWindow::_DoToggleTrust()
{
	DeviceListItem* item = _SelectedDevice();
	if (item == NULL || !item->IsPaired())
		return;

	BMessage info;
	info.AddString("path", item->Path());
	RemoteDevice device(info);
	device.SetTrusted(!item->IsTrusted(), BMessenger(this), kMsgOperationDone);
}


void
BluetoothWindow::_DoToggleBlock()
{
	DeviceListItem* item = _SelectedDevice();
	if (item == NULL)
		return;

	BMessage info;
	info.AddString("path", item->Path());
	RemoteDevice device(info);
	device.SetBlocked(!item->IsBlocked(), BMessenger(this), kMsgOperationDone);
}


void
BluetoothWindow::_DoSendFiles()
{
	DeviceListItem* item = _SelectedDevice();
	if (item == NULL || !item->IsPaired())
		return;

	// Remember which device the open panel is for; the refs come back in
	// kMsgFilesChosen.
	fPendingSendAddress = item->Address();
	fPendingSendName = item->Name();

	BMessage* message = new BMessage(kMsgFilesChosen);
	BFilePanel* panel = new BFilePanel(B_OPEN_PANEL,
		new BMessenger(this), NULL, B_FILE_NODE | B_DIRECTORY_NODE, true,
		message, NULL, true, true);
	panel->Show();
}


void
BluetoothWindow::_ApplyFilesChosen(BMessage* message)
{
	BMessage refs;
	if (message->FindMessage("refs", &refs) != B_OK) {
		// BFilePanel posts the message with refs added directly.
		refs = *message;
	}

	int32 count = 0;
	uint32 type = 0;
	refs.GetInfo("refs", &type, &count);
	if (count <= 0 || fPendingSendAddress.IsEmpty())
		return;

	BMessage files;
	for (int32 i = 0; i < count; i++) {
		entry_ref ref;
		if (refs.FindRef("refs", i, &ref) == B_OK)
			files.AddRef("refs", &ref);
	}

	ObexTransferWindow* window = new ObexTransferWindow(
		fPendingSendName.String(), fPendingSendAddress.String(), files);
	window->Show();
}


void
BluetoothWindow::_DoToggleAlwaysAccept()
{
	DeviceListItem* item = _SelectedDevice();
	if (item == NULL || !item->IsPaired() || !item->IsTrusted())
		return;

	bool enable = !fSettings.AlwaysAccept(item->Address());
	fSettings.SetAlwaysAccept(item->Address(), enable);
	fSettings.SaveSettings();
}


struct _ReplicantToggleJob {
	BMessenger replyTo;
};


void
BluetoothWindow::_ToggleReplicant()
{
	// A mash of the checkbox must not stack up N concurrent Deskbar
	// round trips -- ignore further clicks until the one in flight replies.
	if (fReplicantOpPending)
		return;

	fReplicantOpPending = true;
	fShowReplicantCheckBox->SetEnabled(false);

	_ReplicantToggleJob* job = new _ReplicantToggleJob;
	job->replyTo = BMessenger(this);

	// BDeskbar's calls target Deskbar's own team; on add, Deskbar
	// instantiates the replicant (which registers the BlueZ agent) while
	// blocked -- doing any of this inline on the window thread froze the
	// preflet on rapid clicks. _ApplyReplicantToggled() resyncs the
	// checkbox from the reply.
	thread_id thread = spawn_thread(_ToggleReplicantThread,
		"toggle_bluetooth_replicant", B_NORMAL_PRIORITY, job);
	if (thread >= B_OK) {
		resume_thread(thread);
	} else {
		delete job;
		fReplicantOpPending = false;
		fShowReplicantCheckBox->SetEnabled(true);
	}
}


int32
BluetoothWindow::_ToggleReplicantThread(void* data)
{
	_ReplicantToggleJob* job = (_ReplicantToggleJob*)data;

	BDeskbar deskbar;
	bool wasInstalled = deskbar.HasItem(kBluetoothStatusDeskbarItemName);

	status_t status = B_OK;
	if (wasInstalled) {
		status = deskbar.RemoveItem(kBluetoothStatusDeskbarItemName);
	} else {
		entry_ref ref;
		status = be_roster->FindApp(kBluetoothStatusSignature, &ref);
		if (status == B_OK)
			status = deskbar.AddItem(&ref);
	}

	BMessage reply(kMsgReplicantToggled);
	reply.AddBool("was_installed", wasInstalled);
	reply.AddInt32("status", status);
	reply.AddBool("installed", deskbar.HasItem(kBluetoothStatusDeskbarItemName));
	job->replyTo.SendMessage(&reply);

	delete job;
	return 0;
}


void
BluetoothWindow::_ApplyReplicantToggled(BMessage* message)
{
	fReplicantOpPending = false;
	fShowReplicantCheckBox->SetEnabled(true);

	bool installed = false;
	message->FindBool("installed", &installed);
	fShowReplicantCheckBox->SetValue(installed ? B_CONTROL_ON : B_CONTROL_OFF);

	int32 status = B_OK;
	message->FindInt32("status", &status);
	if (status == B_OK)
		return;

	bool wasInstalled = false;
	message->FindBool("was_installed", &wasInstalled);

	BString text(wasInstalled
		? B_TRANSLATE("Couldn't remove the Bluetooth status item from the "
			"Deskbar: %error%")
		: B_TRANSLATE("Couldn't add the Bluetooth status item to the "
			"Deskbar: %error%"));
	text.ReplaceFirst("%error%", status == B_TIMED_OUT
		? B_TRANSLATE("Deskbar did not reply in time.") : strerror(status));
	BAlert* alert = new BAlert(B_TRANSLATE("Error"), text,
		B_TRANSLATE("OK"), NULL, NULL, B_WIDTH_AS_USUAL, B_WARNING_ALERT);
	alert->Go();
}


bool
BluetoothWindow::_IsReplicantInstalled()
{
	BDeskbar deskbar;
	return deskbar.HasItem(kBluetoothStatusDeskbarItemName);
}
