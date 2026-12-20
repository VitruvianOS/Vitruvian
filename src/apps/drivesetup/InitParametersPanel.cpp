/*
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

#include <Button.h>
#include <CheckBox.h>
#include <Catalog.h>
#include <MenuField.h>
#include <MenuItem.h>
#include <Partition.h>
#include <PopUpMenu.h>
#include <TextControl.h>


#undef B_TRANSLATION_CONTEXT
#define B_TRANSLATION_CONTEXT "InitializeParametersPanel"


enum {
	MSG_RAID_PROFILE		= 'brpf'
};


// Canonical disk system name, not the pretty one ("Btrfs File System").
static const char* const kBtrfsDiskSystem = "btrfs";


// A profile item with no message marks the mkfs.btrfs default.
static BMenuItem*
profile_item(const char* label, const char* profile)
{
	BMessage* message = NULL;
	if (profile[0] != '\0') {
		message = new BMessage(MSG_RAID_PROFILE);
		message->AddString("profile", profile);
	}
	return new BMenuItem(label, message);
}


InitParametersPanel::InitParametersPanel(BWindow* window,
	const BString& diskSystem, BPartition* partition)
	:
	AbstractParametersPanel(window),
	fNameTextControl(NULL),
	fCompressCheckBox(NULL),
	fRaidMenuField(NULL),
	fLogDeviceTextControl(NULL),
	fLogSizeTextControl(NULL),
	fExternalLog(false)
{
	// The raw name: ContentName() invents one for unnamed volumes.
	const char* contentName = partition != NULL ? partition->RawContentName()
		: NULL;
	fNameTextControl = new BTextControl("Name Control", B_TRANSLATE("Name:"),
		contentName != NULL ? contentName : "", NULL);

	_CreateBtrfsControls(diskSystem);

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

	if (fCompressCheckBox != NULL
		&& fCompressCheckBox->Value() == B_CONTROL_ON) {
		parameters << " compress \"zstd\"";
	}

	if (fRaidMenuField != NULL) {
		BMenuItem* item = fRaidMenuField->Menu()->FindMarked();
		BString profile;
		if (item != NULL && item->Message() != NULL)
			item->Message()->FindString("profile", &profile);
		// The default profile carries no key: mkfs.btrfs picks it.
		if (!profile.IsEmpty())
			parameters << " raid \"" << profile << "\"";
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

	if (fCompressCheckBox != NULL)
		builder.Add(fCompressCheckBox);
	if (fRaidMenuField != NULL)
		builder.Add(fRaidMenuField);
	if (fExternalLog) {
		builder
			.Add(fLogDeviceTextControl)
			.Add(fLogSizeTextControl);
	}

	AbstractParametersPanel::AddControls(builder, editorView);
}


void
InitParametersPanel::_CreateBtrfsControls(const BString& diskSystem)
{
	// Only mkfs.btrfs takes feature options; every other disk system keeps
	// the plain name-only dialog.
	if (diskSystem != kBtrfsDiskSystem)
		return;

	fCompressCheckBox = new BCheckBox("compress",
		B_TRANSLATE("Compress with zstd"), NULL);

	// This dialog formats a single partition, so the multi-device
	// profiles (RAID0/1/10) are not offered.
	BPopUpMenu* profileMenu = new BPopUpMenu("RAID profile");
	profileMenu->AddItem(profile_item(B_TRANSLATE("Default"), ""));
	profileMenu->AddItem(profile_item(B_TRANSLATE("Single"), "single"));
	profileMenu->AddItem(profile_item(B_TRANSLATE("DUP"), "dup"));
	profileMenu->ItemAt(0)->SetMarked(true);

	fRaidMenuField = new BMenuField(B_TRANSLATE("RAID profile:"),
		profileMenu);
}
