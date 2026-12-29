/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Copyright 2008-2013 Haiku, Inc. All rights reserved.
 * Distributed under the terms of the MIT license.
 *
 * Authors:
 *		Stephan Aßmus <superstippi@gmx.de>
 *		Axel Dörfler, axeld@pinc-software.de.
 *		Karsten Heimrich. <host.haiku@gmx.de>
 */


#include "InitParametersPanel.h"

#include <driver_settings.h>
#include <stdio.h>
#include <string.h>

#include <Alert.h>
#include <Box.h>
#include <Button.h>
#include <CheckBox.h>
#include <Catalog.h>
#include <DiskDevice.h>
#include <DiskDeviceRoster.h>
#include <DiskDeviceVisitor.h>
#include <GroupView.h>
#include <MenuField.h>
#include <MenuItem.h>
#include <Partition.h>
#include <Path.h>
#include <PopUpMenu.h>
#include <StringView.h>
#include <TextControl.h>

#include "StringForSize.h"


#undef B_TRANSLATION_CONTEXT
#define B_TRANSLATION_CONTEXT "InitializeParametersPanel"


enum {
	MSG_PROFILE_CHANGED		= 'brpf',
	MSG_MULTI_TOGGLED		= 'bmlt',
	MSG_DEVICE_TOGGLED		= 'bdvt'
};


// Canonical disk system name, not the pretty one ("Btrfs File System").
static const char* const kBtrfsDiskSystem = "btrfs";

static const char* const kDataProfiles[]
	= { "single", "raid0", "raid1", "raid10" };
static const char* const kMetadataProfiles[]
	= { "dup", "raid1", "raid1c3" };


// A candidate member: a partition that could join the target as an extra
// btrfs device.
struct Candidate {
	BString		path;
	off_t		size;
	bool		hasContent;
	BString		description;
	BCheckBox*	checkBox;
};


// Collects the devices holding the root file system, so their partitions
// are never offered.
class SystemDeviceVisitor : public BDiskDeviceVisitor {
public:
	SystemDeviceVisitor()
		:
		fDevices(10)
	{
	}

	virtual bool Visit(BDiskDevice* device)
	{
		return false;
	}

	virtual bool Visit(BPartition* partition, int32 level)
	{
		BPath mountPoint;
		if (partition->IsMounted()
			&& partition->GetMountPoint(&mountPoint) == B_OK
			&& (strcmp(mountPoint.Path(), "/") == 0
				|| strcmp(mountPoint.Path(), "/boot") == 0)
			&& partition->Device() != NULL) {
			fDevices.AddItem((void*)(addr_t)partition->Device()->ID());
		}
		return false;
	}

	bool Contains(partition_id id) const
	{
		return fDevices.HasItem((void*)(addr_t)id);
	}

private:
	BList	fDevices;
};


class CandidateVisitor : public BDiskDeviceVisitor {
public:
	CandidateVisitor(const SystemDeviceVisitor& system, partition_id target,
			BList& list)
		:
		fSystem(system),
		fTarget(target),
		fList(list)
	{
	}

	virtual bool Visit(BDiskDevice* device)
	{
		return Visit((BPartition*)device, 0);
	}

	virtual bool Visit(BPartition* partition, int32 level)
	{
		if (partition->ID() == fTarget || partition->IsMounted()
			|| partition->ContainsPartitioningSystem()
			|| partition->Size() <= 0 || partition->Device() == NULL
			|| fSystem.Contains(partition->Device()->ID())) {
			return false;
		}

		BPath path;
		if (partition->GetPath(&path) != B_OK
			|| strncmp(path.Path(), "/dev/", 5) != 0
			|| strchr(path.Path(), ' ') != NULL) {
			return false;
		}

		Candidate* candidate = new Candidate;
		candidate->path = path.Path();
		candidate->size = partition->Size();
		candidate->hasContent = partition->ContainsFileSystem();
		candidate->checkBox = NULL;
		if (candidate->hasContent) {
			const char* type = partition->ContentType();
			const char* name = partition->RawContentName();
			candidate->description = type != NULL ? type : "";
			if (name != NULL && name[0] != '\0')
				candidate->description << " \"" << name << "\"";
		}
		fList.AddItem(candidate);
		return false;
	}

private:
	const SystemDeviceVisitor&	fSystem;
	partition_id				fTarget;
	BList&						fList;
};


InitParametersPanel::InitParametersPanel(BWindow* window,
	const BString& diskSystem, BPartition* partition)
	:
	AbstractParametersPanel(window),
	fNameTextControl(NULL),
	fCompressMenuField(NULL),
	fMultiCheckBox(NULL),
	fAdvancedView(NULL),
	fDeviceBox(NULL),
	fDataMenuField(NULL),
	fMetadataMenuField(NULL),
	fSpaceView(NULL),
	fExplainView(NULL),
	fTargetSize(partition != NULL ? partition->Size() : 0),
	fProfilesTouched(false),
	fLogDeviceTextControl(NULL),
	fLogSizeTextControl(NULL),
	fExternalLog(false)
{
	// The raw name: ContentName() invents one for unnamed volumes.
	const char* contentName = partition != NULL ? partition->RawContentName()
		: NULL;
	fNameTextControl = new BTextControl("Name Control", B_TRANSLATE("Name:"),
		contentName != NULL ? contentName : "", NULL);

	_CreateBtrfsControls(diskSystem, partition);

	// Only XFS can put the journal on another device; both fields empty
	// keeps the internal log, which is the mkfs.xfs default.
	fExternalLog = diskSystem.ICompare("xfs") == 0
		|| diskSystem.ICompare("XFS File System") == 0;
	if (fExternalLog) {
		fLogDeviceTextControl = new BTextControl("Log Device Control",
			B_TRANSLATE("External log device:"), "", NULL);
		fLogSizeTextControl = new BTextControl("Log Size Control",
			B_TRANSLATE("Log size:"), "", NULL);
	}

	Init(B_INITIALIZE_PARAMETER_EDITOR, diskSystem, partition);

	fOkButton->SetLabel(B_TRANSLATE("Format"));
}


InitParametersPanel::~InitParametersPanel()
{
	for (int32 i = 0; i < fCandidates.CountItems(); i++)
		delete (Candidate*)fCandidates.ItemAt(i);
}


status_t
InitParametersPanel::Go(BString& name, BString& parameters)
{
	status_t status = AbstractParametersPanel::Go(parameters);
	if (status == B_OK) {
		void* handle = parse_driver_settings_string(parameters.String());
		if (handle != NULL) {
			const char* string = get_driver_parameter(handle, "name",
				NULL, NULL);
			name.SetTo(string);
			unload_driver_settings(handle);
		}
	}

	return status;
}


bool
InitParametersPanel::NeedsEditor() const
{
	return false;
}


status_t
InitParametersPanel::ParametersReceived(BString& parameters, BMessage& storage)
{
	BString name(fNameTextControl->Text());
	name.ReplaceAll("\\", "\\\\");
	name.ReplaceAll("\"", "\\\"");
	parameters = "name \"";
	parameters << name << "\"";

	if (fCompressMenuField != NULL) {
		BString algorithm = _Profile(fCompressMenuField);
		if (!algorithm.IsEmpty())
			AppendOption(parameters, "compress", algorithm.String());
	}

	if (fMultiCheckBox != NULL && _DeviceCount() > 1) {
		BString devices;
		BString erased;
		for (int32 i = 0; i < fCandidates.CountItems(); i++) {
			Candidate* candidate = (Candidate*)fCandidates.ItemAt(i);
			if (candidate->checkBox->Value() != B_CONTROL_ON)
				continue;
			if (!devices.IsEmpty())
				devices << " ";
			devices << candidate->path;
			if (candidate->hasContent)
				erased << "\n" << candidate->path;
		}

		if (!erased.IsEmpty()) {
			BString text(B_TRANSLATE("These devices hold data that will be "
				"erased when the file system is created:\n%devices%\n\n"
				"Do you want to continue?"));
			text.ReplaceFirst("%devices%", erased.String());
			// The panel stays locked while it waits on this thread.
			Unlock();
			BAlert* alert = new BAlert("erase confirmation", text.String(),
				B_TRANSLATE("Cancel"), B_TRANSLATE("Erase and format"), NULL,
				B_WIDTH_AS_USUAL, B_WARNING_ALERT);
			alert->SetShortcut(0, B_ESCAPE);
			int32 choice = alert->Go();
			Lock();
			if (choice != 1)
				return B_CANCELED;
		}

		AppendOption(parameters, "btrfs_devices", devices.String());
		AppendOption(parameters, "btrfs_data",
			_Profile(fDataMenuField).String());
		AppendOption(parameters, "btrfs_metadata",
			_Profile(fMetadataMenuField).String());
	}

	if (fLogDeviceTextControl != NULL) {
		BString logDevice(fLogDeviceTextControl->Text());
		logDevice.Trim();
		// Without a log device the internal log stays; the size alone
		// would be a mkfs.xfs error, so it goes only with the device.
		if (!logDevice.IsEmpty()) {
			AppendOption(parameters, "xfs_logdev", logDevice.String());
			AppendOption(parameters, "xfs_logsize",
				fLogSizeTextControl->Text());
		}
	}

	return B_OK;
}


void
InitParametersPanel::AppendOption(BString& parameters, const char* key,
	const char* text)
{
	BString value(text);
	value.Trim();
	if (value.IsEmpty())
		return;

	value.ReplaceAll("\\", "\\\\");
	value.ReplaceAll("\"", "\\\"");
	parameters << " " << key << " \"" << value << "\"";
}


void
InitParametersPanel::AddControls(BLayoutBuilder::Group<>& builder,
	BView* editorView)
{
	builder.Add(fNameTextControl);

	if (fMultiCheckBox != NULL) {
		builder
			.Add(fMultiCheckBox)
			.AddGroup(B_VERTICAL, B_USE_SMALL_SPACING)
				.SetInsets(B_USE_BIG_SPACING, 0, 0, 0)
				.Add(fDeviceBox)
				.Add(fDataMenuField)
				.Add(fMetadataMenuField)
				.Add(fSpaceView)
				.Add(fExplainView)
			.End()
			.Add(fAdvancedView)
			.Add(fCompressMenuField);
	}
	if (fExternalLog) {
		builder
			.Add(fLogDeviceTextControl)
			.Add(fLogSizeTextControl);
	}

	AbstractParametersPanel::AddControls(builder, editorView);
}


void
InitParametersPanel::_CreateBtrfsControls(const BString& diskSystem,
	BPartition* partition)
{
	// Only mkfs.btrfs takes feature options; every other disk system keeps
	// the plain name-only dialog.
	if (diskSystem != kBtrfsDiskSystem)
		return;

	BPopUpMenu* compressMenu = new BPopUpMenu("Compression");
	static const char* const kCompression[] = { "", "zstd", "lzo" };
	const char* compressLabels[] = { B_TRANSLATE("Off"), "zstd", "lzo" };
	for (int i = 0; i < 3; i++) {
		BMessage* message = new BMessage(MSG_PROFILE_CHANGED);
		message->AddString("profile", kCompression[i]);
		compressMenu->AddItem(new BMenuItem(compressLabels[i], message));
	}
	compressMenu->ItemAt(0)->SetMarked(true);
	fCompressMenuField = new BMenuField(B_TRANSLATE("Compression:"),
		compressMenu);

	fAdvancedView = new BStringView("advanced", B_TRANSLATE("Advanced"));
	fAdvancedView->SetFont(be_bold_font);

	fMultiCheckBox = new BCheckBox("multi",
		B_TRANSLATE("Use more than one device"),
		new BMessage(MSG_MULTI_TOGGLED));

	_FindCandidates(partition);

	BGroupView* list = new BGroupView(B_VERTICAL, B_USE_SMALL_SPACING);
	list->GroupLayout()->SetInsets(B_USE_DEFAULT_SPACING);
	for (int32 i = 0; i < fCandidates.CountItems(); i++) {
		Candidate* candidate = (Candidate*)fCandidates.ItemAt(i);
		char size[32];
		BString text(candidate->path);
		text << "   " << string_for_size(candidate->size, size, sizeof(size))
			<< "   ";
		if (candidate->hasContent) {
			text << candidate->description << "  "
				<< B_TRANSLATE("(will be erased)");
		} else
			text << B_TRANSLATE("empty");
		candidate->checkBox = new BCheckBox("device", text.String(),
			new BMessage(MSG_DEVICE_TOGGLED));
		candidate->checkBox->SetEnabled(false);
		list->AddChild(candidate->checkBox);
	}
	if (fCandidates.IsEmpty()) {
		list->AddChild(new BStringView("none",
			B_TRANSLATE("No other devices available")));
	}
	fDeviceBox = new BBox("Also use");
	fDeviceBox->SetLabel(B_TRANSLATE("Also use"));
	fDeviceBox->AddChild(list);

	fDataMenuField = new BMenuField(B_TRANSLATE("Data:"),
		new BPopUpMenu("Data"));
	fMetadataMenuField = new BMenuField(B_TRANSLATE("Metadata:"),
		new BPopUpMenu("Metadata"));
	fSpaceView = new BStringView("space", "");
	fExplainView = new BStringView("explain", "");
	fExplainView->SetFont(be_plain_font);

	fMultiCheckBox->SetEnabled(!fCandidates.IsEmpty());
	_UpdateProfiles();
}


void
InitParametersPanel::_FindCandidates(BPartition* partition)
{
	SystemDeviceVisitor system;
	BDiskDeviceRoster roster;
	roster.VisitEachMountedPartition(&system);

	CandidateVisitor visitor(system,
		partition != NULL ? partition->ID() : -1, fCandidates);
	roster.VisitEachPartition(&visitor);
}


// Counts the target plus every ticked candidate; 1 when the option is off.
int32
InitParametersPanel::_DeviceCount() const
{
	int32 count = 1;
	if (fMultiCheckBox == NULL || fMultiCheckBox->Value() != B_CONTROL_ON)
		return count;

	for (int32 i = 0; i < fCandidates.CountItems(); i++) {
		Candidate* candidate = (Candidate*)fCandidates.ItemAt(i);
		if (candidate->checkBox->Value() == B_CONTROL_ON)
			count++;
	}
	return count;
}


BString
InitParametersPanel::_Profile(BMenuField* field) const
{
	BString profile;
	BMenuItem* item = field->Menu()->FindMarked();
	if (item != NULL && item->Message() != NULL)
		item->Message()->FindString("profile", &profile);
	return profile;
}


// Rebuilds a profile menu with the entries valid for the device count and
// keeps the user's choice when it is still offered.
void
InitParametersPanel::_FillProfileMenu(BMenu* menu, const char* const* profiles,
	int32 count, const char* defaultProfile, bool keepChoice)
{
	BString current;
	BMenuItem* marked = menu->FindMarked();
	if (keepChoice && marked != NULL && marked->Message() != NULL)
		marked->Message()->FindString("profile", &current);

	while (menu->CountItems() > 0)
		delete menu->RemoveItem((int32)0);

	bool found = false;
	for (int32 i = 0; i < count; i++)
		found |= current == profiles[i];
	if (!found)
		current = defaultProfile;

	for (int32 i = 0; i < count; i++) {
		BMessage* message = new BMessage(MSG_PROFILE_CHANGED);
		message->AddString("profile", profiles[i]);
		message->AddBool("profile menu", true);
		BMenuItem* item = new BMenuItem(profiles[i], message);
		menu->AddItem(item);
		if (current == profiles[i])
			item->SetMarked(true);
	}
}


void
InitParametersPanel::_UpdateProfiles()
{
	int32 devices = _DeviceCount();

	// raid0/raid1 need two devices, raid1c3 three, raid10 four; dup is a
	// single-device profile.
	int32 dataCount = devices >= 4 ? 4 : devices >= 2 ? 3 : 1;
	_FillProfileMenu(fDataMenuField->Menu(), kDataProfiles, dataCount,
		devices > 1 ? "raid1" : "single", fProfilesTouched);

	const char* metadata[3];
	int32 metadataCount = 0;
	if (devices == 1)
		metadata[metadataCount++] = "dup";
	else {
		metadata[metadataCount++] = "raid1";
		if (devices >= 3)
			metadata[metadataCount++] = "raid1c3";
	}
	_FillProfileMenu(fMetadataMenuField->Menu(), metadata, metadataCount,
		devices > 1 ? "raid1" : "dup", fProfilesTouched);

	bool multi = fMultiCheckBox->Value() == B_CONTROL_ON;
	for (int32 i = 0; i < fCandidates.CountItems(); i++) {
		((Candidate*)fCandidates.ItemAt(i))->checkBox->SetEnabled(multi);
	}
	fDataMenuField->SetEnabled(multi);
	fMetadataMenuField->SetEnabled(multi);

	_UpdateSummary();
}


void
InitParametersPanel::_UpdateSummary()
{
	off_t total = fTargetSize;
	off_t largest = fTargetSize;
	int32 devices = 1;
	if (fMultiCheckBox->Value() == B_CONTROL_ON) {
		for (int32 i = 0; i < fCandidates.CountItems(); i++) {
			Candidate* candidate = (Candidate*)fCandidates.ItemAt(i);
			if (candidate->checkBox->Value() != B_CONTROL_ON)
				continue;
			total += candidate->size;
			if (candidate->size > largest)
				largest = candidate->size;
			devices++;
		}
	}

	BString data = _Profile(fDataMenuField);
	off_t usable = total;
	const char* explain = "";
	if (data == "raid0") {
		explain = B_TRANSLATE("raid0 stripes data: faster, but losing any "
			"one device loses everything.");
	} else if (data == "raid1") {
		usable = total / 2;
		if (total - largest < usable)
			usable = total - largest;
		explain = B_TRANSLATE("raid1 keeps two copies: any one device can "
			"fail.");
	} else if (data == "raid10") {
		usable = total / 2;
		explain = B_TRANSLATE("raid10 mirrors and stripes: one device per "
			"mirror pair can fail.");
	} else if (devices > 1) {
		explain = B_TRANSLATE("single spreads data with no redundancy: "
			"losing any one device loses data.");
	}

	char size[32];
	BString text(B_TRANSLATE("Usable space: about %size%"));
	text.ReplaceFirst("%size%", string_for_size(usable, size, sizeof(size)));
	fSpaceView->SetText(text.String());
	fExplainView->SetText(explain);
}


void
InitParametersPanel::MessageReceived(BMessage* message)
{
	switch (message->what) {
		case MSG_PROFILE_CHANGED:
			if (message->HasBool("profile menu"))
				fProfilesTouched = true;
			if (fSpaceView != NULL)
				_UpdateSummary();
			break;

		case MSG_MULTI_TOGGLED:
		case MSG_DEVICE_TOGGLED:
			_UpdateProfiles();
			break;

		default:
			AbstractParametersPanel::MessageReceived(message);
	}
}
