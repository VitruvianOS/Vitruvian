/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */

#include "FilesystemView.h"

#include <errno.h>
#include <ctype.h>
#include <spawn.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include <Button.h>
#include <Catalog.h>
#include <CheckBox.h>
#include <ColumnListView.h>
#include <ColumnTypes.h>
#include <Control.h>
#include <Font.h>
#include <LayoutBuilder.h>
#include <ListView.h>
#include <MenuField.h>
#include <MenuItem.h>
#include <Message.h>
#include <Path.h>
#include <PopUpMenu.h>
#include <ScrollView.h>
#include <StringItem.h>
#include <StringView.h>
#include <TextControl.h>
#include <Volume.h>
#include <VolumeRoster.h>

#include <fs_info.h>
#include <MountInfo.h>

#include "../../system/kernel/nexus/nexus/fs_caps.h"


#undef B_TRANSLATION_CONTEXT
#define B_TRANSLATION_CONTEXT "Filesystem"


static const uint32 kMsgVolumeSelected = 'fsVs';
static const uint32 kMsgApply = 'fsAp';
static const uint32 kMsgHelperDone = 'fsHd';
static const uint32 kMsgOptionChanged = 'fsOc';

static const char* kHelper = "/usr/libexec/vos-set-fs-options";

extern char** environ;


enum {
	kVolumeColumn = 0,
	kFsColumn,
	kDeviceColumn,
	kMountColumn
};


class VolumeRow : public BRow {
public:
							VolumeRow(const char* name, const char* fsType,
								const char* device, const char* mountPoint,
								dev_t deviceID)
			:
			BRow(),
			fMountPoint(mountPoint),
			fDevice(deviceID)
	{
		SetField(new BStringField(name), kVolumeColumn);
		SetField(new BStringField(fsType), kFsColumn);
		SetField(new BStringField(device), kDeviceColumn);
		SetField(new BStringField(mountPoint), kMountColumn);
	}

			dev_t			DeviceID() const { return fDevice; }
			const BString&	MountPoint() const { return fMountPoint; }

private:
			BString			fMountPoint;
			dev_t			fDevice;
};


struct HelperJob {
	BMessenger		target;
	BString			mountPoint;
	BString			options;
};


//	#pragma mark - mount option helpers


static bool
find_option(const BString& options, const char* key, BString* value)
{
	const char* haystack = options.String();
	size_t keyLength = strlen(key);
	const char* start = haystack;

	while (start != NULL && *start != '\0') {
		const char* comma = strchr(start, ',');
		size_t length = comma != NULL
			? (size_t)(comma - start) : strlen(start);
		if (length == keyLength && strncmp(start, key, keyLength) == 0) {
			if (value != NULL)
				value->SetTo("");
			return true;
		}
		if (length > keyLength && strncmp(start, key, keyLength) == 0
			&& start[keyLength] == '=') {
			if (value != NULL)
				value->SetTo(start + keyLength + 1,
					(int32)(length - keyLength - 1));
			return true;
		}
		start = comma != NULL ? comma + 1 : NULL;
	}
	return false;
}


static void
append_option(BString& target, const char* token)
{
	if (target.Length() > 0)
		target << ",";
	target << token;
}


static void
append_unique(BString& target, const char* token)
{
	if (token == NULL || token[0] == '\0')
		return;

	BString needle;
	needle << "," << token << ",";
	BString haystack;
	haystack << "," << target << ",";
	if (haystack.FindFirst(needle) >= 0)
		return;

	append_option(target, token);
}


static void
append_list(BString& target, const BString& list)
{
	int32 start = 0;
	while (start <= list.Length()) {
		int32 end = list.FindFirst(",", start);
		if (end < 0)
			end = list.Length();
		BString token(list.String() + start, end - start);
		append_unique(target, token.String());
		start = end + 1;
	}
}


// /proc escapes in a mountinfo field: \040 \011 \012 \134.
static void
unescape_mountinfo(BString& string)
{
	BString out;
	const char* in = string.String();
	while (*in != '\0') {
		if (in[0] == '\\' && isdigit((unsigned char)in[1])
				&& isdigit((unsigned char)in[2])
				&& isdigit((unsigned char)in[3])) {
			int c = (in[1] - '0') * 64 + (in[2] - '0') * 8 + (in[3] - '0');
			out << (char)c;
			in += 4;
		} else {
			out << *in;
			in++;
		}
	}
	string = out;
}


// What the kernel reports for a mount: the VFS flags (mountinfo field 6)
// and the file system's own options (the field after "-", where subvol=,
// compress=, ssd= and umask= live). MountEntry carries only the first, and
// this panel needs both - it shows them, and it must not drop the ones it
// does not manage when it rewrites an fstab line.
BString
FilesystemView::CurrentOptions(const char* mountPoint)
{
	BString options;
	if (mountPoint == NULL || mountPoint[0] == '\0')
		return options;

	FILE* file = fopen("/proc/self/mountinfo", "r");
	if (file == NULL)
		return options;

	char line[8192];
	while (fgets(line, sizeof(line), file) != NULL) {
		BString entry(line);
		entry.Trim();

		int32 cut = entry.FindFirst(" - ");
		if (cut < 0)
			continue;

		BString head(entry.String(), cut);
		BString tail(entry.String() + cut + 3);

		// id parent major:minor root mount point options
		BString fields[6];
		int32 index = 0;
		int32 start = 0;
		while (index < 6 && start <= head.Length()) {
			int32 end = head.FindFirst(" ", start);
			if (end < 0)
				end = head.Length();
			fields[index].SetTo(head.String() + start, end - start);
			index++;
			start = end + 1;
		}
		if (index < 6)
			continue;

		unescape_mountinfo(fields[4]);
		if (fields[4] != mountPoint)
			continue;

		// fstype source super options
		BString superOptions;
		int32 field = 0;
		start = 0;
		while (start <= tail.Length()) {
			int32 end = tail.FindFirst(" ", start);
			if (end < 0)
				end = tail.Length();
			if (field == 2)
				superOptions.SetTo(tail.String() + start, end - start);
			field++;
			start = end + 1;
		}

		append_list(options, fields[5]);
		append_list(options, superOptions);
		break;
	}

	fclose(file);
	return options;
}


// Whether a checkbox starts ticked: what is mounted now, else the table's
// default. The negative form (noacl) counts as "off" when it is present.
static bool
is_checked(const BString& current, const FsOption* option)
{
	if (find_option(current, option->name, NULL))
		return true;
	if (option->offName != NULL && find_option(current, option->offName,
			NULL))
		return false;
	return option->defaultValue != NULL
		&& strcmp(option->defaultValue, "1") == 0;
}


// The value a control starts with.
static BString
initial_value(const BString& current, const FsOption* option)
{
	if (option->type == kFsOptionCheck)
		return is_checked(current, option) ? BString("1") : BString("0");

	BString value;
	if (find_option(current, option->name, &value))
		return value;
	if (option->defaultValue != NULL)
		return BString(option->defaultValue);
	return BString("");
}


// BMenuField is a plain view: it takes SetEnabled but not SetTarget, and it
// is not a BControl either.
static void
set_enabled(BView* view, bool enabled)
{
	BControl* control = dynamic_cast<BControl*>(view);
	if (control != NULL) {
		control->SetEnabled(enabled);
		return;
	}
	BMenuField* field = dynamic_cast<BMenuField*>(view);
	if (field != NULL)
		field->SetEnabled(enabled);
}


static void
set_target(BView* view, BHandler* target)
{
	BControl* control = dynamic_cast<BControl*>(view);
	if (control != NULL)
		control->SetTarget(target);
}


// Marks the item carrying this value. A value the table does not offer
// (set outside V\OS) shows as a disabled item of its own.
static void
mark_value(BMenuField* field, const char* value)
{
	BMenu* menu = field->Menu();
	for (int32 i = menu->CountItems() - 1; i >= 0; i--) {
		BMenuItem* item = menu->ItemAt(i);
		if (item->Message() == NULL
			|| strcmp(item->Message()->GetString("value", ""), value) != 0)
			delete menu->RemoveItem(i);
		else
			item->SetMarked(true);
	}
	if (menu->FindMarked() != NULL)
		return;

	BMenuItem* other = new BMenuItem(value, NULL);
	other->SetEnabled(false);
	menu->AddItem(other);
	other->SetMarked(true);
}


// What FsCaps knows about the filesystem, as words the user can read.
static BString
capability_words(const char* fsType)
{
	static const struct {
		uint32		flag;
		const char*	name;
	} kFlags[] = {
		{ BPrivate::FsCaps::PSEUDO,		"pseudo" },
		{ BPrivate::FsCaps::PERSISTENT,		"persistent" },
		{ BPrivate::FsCaps::READONLY,		"read-only" },
		{ BPrivate::FsCaps::ATTR,		"attributes" },
		{ BPrivate::FsCaps::QUERY,		"queries" },
		{ BPrivate::FsCaps::NODEMON,		"node monitoring" },
		{ BPrivate::FsCaps::IDMAP,		"id-mapped mounts" }
	};

	BString words;
	const BPrivate::FsCaps::Entry* entry = BPrivate::FsCaps::by_name(fsType);
	if (entry == NULL) {
		words = "unknown to FsCaps";
		return words;
	}
	for (unsigned int i = 0; i < sizeof(kFlags) / sizeof(kFlags[0]); i++) {
		if ((entry->flags & kFlags[i].flag) == 0)
			continue;
		if (words.Length() > 0)
			words << ", ";
		words << kFlags[i].name;
	}
	return words;
}


//	#pragma mark - FilesystemView


FilesystemView::FilesystemView()
	:
	BView("filesystem", B_WILL_DRAW),
	fVolumeList(NULL),
	fOptionView(NULL),
	fSideLayout(NULL),
	fSummary(NULL),
	fHint(NULL),
	fStatus(NULL),
	fApplyButton(NULL),
	fControlCount(0),
	fDeviceID(B_INVALID_DEV),
	fEditable(false)
{
}


FilesystemView::~FilesystemView()
{
}


FilesystemView*
FilesystemView::Create()
{
	FilesystemView* view = new FilesystemView();
	view->SetViewUIColor(B_PANEL_BACKGROUND_COLOR);

	const float scale = be_plain_font->Size() / 12.0f;

	view->fVolumeList = new BColumnListView("volumes",
		B_WILL_DRAW | B_FRAME_EVENTS, B_FANCY_BORDER, true);
	view->fVolumeList->SetSelectionMessage(
		new BMessage(kMsgVolumeSelected));
	view->fVolumeList->SetSortingEnabled(false);
	view->fVolumeList->AddColumn(new BStringColumn(B_TRANSLATE("Volume"),
		150 * scale, 100 * scale, 300 * scale, B_TRUNCATE_END),
		kVolumeColumn);
	view->fVolumeList->AddColumn(new BStringColumn(B_TRANSLATE("File system"),
		90 * scale, 70 * scale, 160 * scale, B_TRUNCATE_END), kFsColumn);
	view->fVolumeList->AddColumn(new BStringColumn(B_TRANSLATE("Device"),
		130 * scale, 90 * scale, 260 * scale, B_TRUNCATE_END),
		kDeviceColumn);
	view->fVolumeList->AddColumn(new BStringColumn(B_TRANSLATE("Mount point"),
		150 * scale, 100 * scale, 320 * scale, B_TRUNCATE_END),
		kMountColumn);

	BView* side = new BView("side", B_WILL_DRAW);
	view->fSideLayout = new BGroupLayout(B_VERTICAL, B_USE_DEFAULT_SPACING);
	side->SetLayout(view->fSideLayout);
	// Fixed, not content-driven: the panel is rebuilt per volume and the
	// window must not resize with it.
	side->SetExplicitMinSize(BSize(be_plain_font->StringWidth("M") * 26,
		B_SIZE_UNSET));

	view->fSummary = new BStringView("summary", "");
	view->fSummary->SetExplicitMaxSize(BSize(B_SIZE_UNLIMITED, B_SIZE_UNSET));
	view->fSummary->SetExplicitMinSize(BSize(0, B_SIZE_UNSET));
	view->fOptionView = new BView("options", B_WILL_DRAW);
	view->fOptionView->SetViewUIColor(B_PANEL_BACKGROUND_COLOR);
	BGroupLayout* optionLayout = new BGroupLayout(B_VERTICAL,
		B_USE_SMALL_SPACING);
	optionLayout->SetInsets(B_USE_SMALL_SPACING);
	view->fOptionView->SetLayout(optionLayout);
	BScrollView* optionScroll = new BScrollView("optionscroll",
		view->fOptionView, 0, false, true, B_NO_BORDER);
	optionScroll->SetExplicitMinSize(BSize(B_SIZE_UNSET, 160 * scale));
	view->fHint = new BStringView("hint", "");
	view->fHint->SetExplicitMaxSize(BSize(B_SIZE_UNLIMITED, B_SIZE_UNSET));
	view->fHint->SetExplicitMinSize(BSize(0, B_SIZE_UNSET));
	view->fStatus = new BStringView("status", "");
	view->fStatus->SetExplicitMaxSize(BSize(B_SIZE_UNLIMITED, B_SIZE_UNSET));
	view->fStatus->SetExplicitMinSize(BSize(0, B_SIZE_UNSET));
	view->fApplyButton = new BButton("apply", B_TRANSLATE("Apply"),
		new BMessage(kMsgApply));
	view->fApplyButton->SetEnabled(false);

	BLayoutBuilder::Group<>(view->fSideLayout)
		.Add(view->fSummary)
		.Add(optionScroll, 1.0f)
		.Add(view->fHint)
		.Add(view->fStatus)
		.AddGroup(B_HORIZONTAL, B_USE_DEFAULT_SPACING)
			.Add(view->fApplyButton)
		.End();

	BLayoutBuilder::Group<>(view, B_HORIZONTAL, B_USE_DEFAULT_SPACING)
		.Add(view->fVolumeList, 1.2f)
		.Add(side, 1.0f);

	view->_FillVolumeList();

	return view;
}


// Opens on one volume: the row the window selects first, for a run that
// wants to see a particular file system's panel.
void
FilesystemView::SelectMountPoint(const char* mountPoint)
{
	if (mountPoint == NULL || mountPoint[0] == '\0')
		return;

	for (int32 i = 0; i < fVolumeList->CountRows(); i++) {
		VolumeRow* row = dynamic_cast<VolumeRow*>(fVolumeList->RowAt(i));
		if (row == NULL || row->MountPoint() != mountPoint)
			continue;

		fVolumeList->AddToSelection(row);
		_ShowVolume(row);
		return;
	}
}


void
FilesystemView::AttachedToWindow()
{
	BView::AttachedToWindow();

	fVolumeList->SetTarget(this);
	fApplyButton->SetTarget(this);
	for (int32 i = 0; i < fControlCount; i++) {
		set_target(fControls[i].view, this);
		BMenuField* field = dynamic_cast<BMenuField*>(fControls[i].view);
		if (field != NULL)
			field->Menu()->SetTargetForItems(this);
	}
}


void
FilesystemView::MessageReceived(BMessage* message)
{
	switch (message->what) {
		case kMsgVolumeSelected:
			_ShowVolume(fVolumeList->CurrentSelection());
			break;

		case kMsgApply:
			_Apply();
			break;

		case kMsgHelperDone:
		{
			bool success = message->GetBool("success", false);
			_SetControlsEnabled(fEditable && fControlCount > 0);
			if (success)
				_SetStatus(B_TRANSLATE("Written to /etc/fstab; the new "
					"options apply at the next mount."));
			else
				_SetStatus(B_TRANSLATE("The helper refused the change. "
					"Nothing was written."));
			break;
		}

		case kMsgOptionChanged:
			fHint->SetText(message->GetString("hint", ""));
			break;

		default:
			BView::MessageReceived(message);
			break;
	}
}


//	#pragma mark - volume list


void
FilesystemView::_FillVolumeList()
{
	fVolumeList->Clear();

	BVolumeRoster roster;
	roster.Rewind();

	BVolume volume;
	while (roster.GetNextVolume(&volume) == B_OK) {
		char name[B_FILE_NAME_LENGTH];
		name[0] = '\0';
		volume.GetName(name);

		fs_info info;
		memset(&info, 0, sizeof(info));
		BString fsType;
		if (fs_stat_dev(volume.Device(), &info) == 0)
			fsType = info.fsh_name;

		BString device;
		if (volume.DeviceNode(&device) != B_OK)
			device = info.device_name;

		BPath mountPoint;
		if (volume.MountPoint(&mountPoint) != B_OK)
			mountPoint.SetTo("");

		BPrivate::MountEntry entry;
		if (BPrivate::MountInfo::FindByDev(volume.Device(), &entry)) {
			if (fsType.Length() == 0)
				fsType = entry.fs_type;
			if (device.Length() == 0)
				device = entry.device_path;
			if (mountPoint.Path() == NULL || mountPoint.Path()[0] == '\0')
				mountPoint.SetTo(entry.mount_point.String());
		}

		if (fsType.Length() == 0)
			fsType = "?";
		if (device.Length() == 0)
			device = "?";

		fVolumeList->AddRow(new VolumeRow(name[0] != '\0' ? name : "?",
			fsType.String(), device.String(),
			mountPoint.Path() != NULL ? mountPoint.Path() : "?",
			volume.Device()));
	}

	BRow* first = fVolumeList->RowAt(0);
	if (first != NULL) {
		fVolumeList->AddToSelection(first);
		_ShowVolume(first);
	} else
		_SetStatus(B_TRANSLATE("No mounted volumes."));
}


void
FilesystemView::_ShowVolume(BRow* row)
{
	VolumeRow* volumeRow = dynamic_cast<VolumeRow*>(row);
	if (volumeRow == NULL) {
		_ClearOptions();
		fEditable = false;
		fSummary->SetText("");
		fHint->SetText("");
		fApplyButton->SetEnabled(false);
		return;
	}

	fDeviceID = volumeRow->DeviceID();

	fs_info info;
	memset(&info, 0, sizeof(info));
	BString fsType;
	if (fs_stat_dev(fDeviceID, &info) == 0)
		fsType = info.fsh_name;

	BString devicePath;
	BString mountPoint;
	BPrivate::MountEntry entry;
	if (BPrivate::MountInfo::FindByDev(fDeviceID, &entry)) {
		if (fsType.Length() == 0)
			fsType = entry.fs_type;
		devicePath = entry.device_path;
		mountPoint = entry.mount_point;
	}

	if (fsType.Length() == 0)
		fsType = "?";
	if (devicePath.Length() == 0)
		devicePath = info.device_name;
	if (mountPoint.Length() == 0) {
		BPath path;
		BVolume volume(fDeviceID);
		if (volume.MountPoint(&path) == B_OK)
			mountPoint = path.Path();
	}

	// Only once the mount point is known: the options come from mountinfo,
	// keyed on it, not from MountEntry (which has the VFS flags alone).
	fCurrentOptions = CurrentOptions(mountPoint.String());

	fFsType = fsType;
	fDevice = devicePath;
	fMountPoint = mountPoint;
	fEditable = FsCapabilityTable::IsEditable(fFsType.String());

	const FsCapability* capability = FsCapabilityTable::Find(fFsType.String());

	BString summary;
	summary << fFsType << " on " << fDevice << " mounted at " << fMountPoint;
	if (capability != NULL)
		summary << "\n" << capability->summary;
	else if (fEditable)
		summary << "\n" << B_TRANSLATE("No options are known for this "
			"file system type.");
	summary << "\n" << B_TRANSLATE("FsCaps: ")
		<< capability_words(fFsType.String());
	summary << "\n" << B_TRANSLATE("Mounted with: ")
		<< (fCurrentOptions.Length() > 0 ? fCurrentOptions.String()
			: "(none)");
	fSummary->SetText(summary.String());

	_ClearOptions();
	fHint->SetText("");
	_SetStatus("");

	if (!fEditable)
		_BuildReadOnlyPanel();
	else if (capability == NULL || capability->optionCount == 0) {
		_BuildNoOptionsPanel(B_TRANSLATE("Nothing to apply: this file "
			"system type takes no options from this panel."));
	} else {
		_BuildOptionControls(capability);
		if (strcmp(fFsType.String(), "btrfs") == 0)
			_BuildSubvolumeList();
	}

	fApplyButton->SetEnabled(fEditable && fControlCount > 0);
	if (fControlCount > 0)
		_SetControlsEnabled(true);
}


void
FilesystemView::_ClearOptions()
{
	BLayout* layout = fOptionView->GetLayout();
	while (layout->CountItems() > 0) {
		BLayoutItem* item = layout->RemoveItem(0);
		delete item->View();
		delete item;
	}
	fControlCount = 0;
}


void
FilesystemView::_BuildReadOnlyPanel()
{
	BString text;
	text << B_TRANSLATE("Read-only: nothing can be written, so there are "
		"no options to apply.");
	if (fCurrentOptions.Length() > 0)
		text << "\n" << B_TRANSLATE("Mounted with: ") << fCurrentOptions;

	BStringView* view = new BStringView("readonly", text.String());
	view->SetExplicitMaxSize(BSize(B_SIZE_UNLIMITED, B_SIZE_UNSET));
	fOptionView->GetLayout()->AddView(view);
}


void
FilesystemView::_BuildNoOptionsPanel(const char* reason)
{
	BStringView* view = new BStringView("nooptions", reason);
	view->SetExplicitMaxSize(BSize(B_SIZE_UNLIMITED, B_SIZE_UNSET));
	fOptionView->GetLayout()->AddView(view);
}


void
FilesystemView::_BuildOptionControls(const FsCapability* capability)
{
	const int32 maxControls = (int32)(sizeof(fControls)
		/ sizeof(fControls[0]));

	for (int32 i = 0; i < capability->optionCount; i++) {
		if (fControlCount >= maxControls)
			break;

		const FsOption* option = &capability->options[i];
		BString initial = initial_value(fCurrentOptions, option);
		BMessage* hint = new BMessage(kMsgOptionChanged);
		hint->AddString("hint", option->hint != NULL ? option->hint : "");

		BView* control = NULL;
		if (option->type == kFsOptionCheck) {
			BCheckBox* checkBox = new BCheckBox(option->name,
				B_TRANSLATE_NOCOLLECT(option->label), hint);
			checkBox->SetValue(initial == BString("1")
				? B_CONTROL_ON : B_CONTROL_OFF);
			control = checkBox;
		} else if (option->type == kFsOptionEnum) {
			BPopUpMenu* menu = new BPopUpMenu(option->name);
			menu->SetLabelFromMarked(true);

			BString values(option->values != NULL ? option->values : "");
			int32 start = 0;
			while (start <= values.Length()) {
				int32 end = values.FindFirst("|", start);
				if (end < 0)
					end = values.Length();
				BString value(values.String() + start, end - start);
				if (value.Length() > 0) {
					BMessage* itemMessage = new BMessage(*hint);
					itemMessage->AddString("value", value.String());
					menu->AddItem(new BMenuItem(
						B_TRANSLATE_NOCOLLECT(value.String()),
						itemMessage));
				}
				start = end + 1;
			}

			BMenuField* field = new BMenuField(option->name,
				B_TRANSLATE_NOCOLLECT(option->label), menu);
			mark_value(field, initial.String());
			control = field;
		} else {
			BTextControl* text = new BTextControl(option->name,
				B_TRANSLATE_NOCOLLECT(option->label), initial.String(),
				NULL);
			text->SetModificationMessage(hint);
			control = text;
		}

		fControls[fControlCount].option = option;
		fControls[fControlCount].view = control;
		fControlCount++;

		fOptionView->GetLayout()->AddView(control);

		if (option->hint != NULL && fHint->Text()[0] == '\0')
			fHint->SetText(option->hint);
	}
}


void
FilesystemView::_BuildSubvolumeList()
{
	// Every subvolume of this file system that is mounted somewhere shows
	// up in mountinfo under the same device; that is the list this panel
	// can build without shelling out to btrfs-progs.
	BPrivate::MountSnapshot snapshot = BPrivate::MountInfo::Snapshot();
	if (!snapshot)
		return;

	BPrivate::MountEntry mine;
	bool haveMine = BPrivate::MountInfo::FindByDev(fDeviceID, &mine);
	if (!haveMine)
		haveMine = BPrivate::MountInfo::FindByMountPoint(
			fMountPoint.String(), &mine);

	BString current;
	find_option(fCurrentOptions, "subvol", &current);
	BString currentId;
	find_option(fCurrentOptions, "subvolid", &currentId);

	BString label(B_TRANSLATE("Mounted subvolumes:"));
	if (current.Length() > 0) {
		label << " " << B_TRANSLATE("current is ") << current;
		if (currentId.Length() > 0)
			label << " (" << B_TRANSLATE("id ") << currentId << ")";
	}
	BStringView* subLabel = new BStringView("subvollabel", label.String());
	subLabel->SetExplicitMaxSize(BSize(B_SIZE_UNLIMITED, B_SIZE_UNSET));
	fOptionView->GetLayout()->AddView(subLabel);

	// Read-only: the list reports what is mounted, it does not edit it.
	BListView* list = new BListView("subvolumes", B_SINGLE_SELECTION_LIST);
	int32 added = 0;
	for (int32 i = 0; i < (int32)snapshot->size(); i++) {
		const BPrivate::MountEntry& entry = (*snapshot)[i];
		if (haveMine && entry.dev != mine.dev)
			continue;

		BString entryOptions = CurrentOptions(entry.mount_point.String());
		BString subVolume;
		if (!find_option(entryOptions, "subvol", &subVolume)
			&& !find_option(entryOptions, "subvolid", &subVolume))
			continue;

		BString line(entry.mount_point);
		line << " -> " << subVolume;
		list->AddItem(new BStringItem(line.String()));
		added++;
	}
	if (added == 0)
		list->AddItem(new BStringItem(B_TRANSLATE("(none mounted)")));

	fOptionView->GetLayout()->AddView(new BScrollView("subvolscroll", list, 0, false,
		true));
}


//	#pragma mark - apply


BString
FilesystemView::_OptionString() const
{
	BString result;

	// Mounted options this panel does not manage stay as they are.
	BString rest = fCurrentOptions;
	int32 start = 0;
	while (start <= rest.Length()) {
		int32 end = rest.FindFirst(",", start);
		if (end < 0)
			end = rest.Length();
		BString token(rest.String() + start, end - start);
		start = end + 1;
		if (token.Length() == 0)
			continue;

		BString key(token);
		int32 equals = key.FindFirst("=");
		if (equals >= 0)
			key.Truncate(equals);

		bool managed = false;
		for (int32 i = 0; i < fControlCount; i++) {
			if (key == fControls[i].option->name) {
				managed = true;
				break;
			}
		}
		if (!managed)
			append_option(result, token.String());
	}

	// Then everything the controls say, including what they turned off.
	for (int32 i = 0; i < fControlCount; i++) {
		const FsOption* option = fControls[i].option;
		BView* control = fControls[i].view;

		if (option->type == kFsOptionCheck) {
			BCheckBox* checkBox = dynamic_cast<BCheckBox*>(control);
			bool on = checkBox != NULL
				&& checkBox->Value() == B_CONTROL_ON;
			if (on)
				append_option(result, option->name);
			else if (option->offName != NULL)
				append_option(result, option->offName);
			continue;
		}

		BString value;
		if (option->type == kFsOptionEnum) {
			BMenuField* field = dynamic_cast<BMenuField*>(control);
			BMenuItem* marked = field != NULL
				? field->Menu()->FindMarked() : NULL;
			if (marked != NULL && marked->Message() != NULL)
				value = marked->Message()->GetString("value", "");
		} else {
			BTextControl* text = dynamic_cast<BTextControl*>(control);
			if (text != NULL)
				value = text->Text();
		}

		// An empty value would put "key=" on the line: leave it out.
		if (value.Length() == 0)
			continue;

		BString token(option->name);
		token << "=" << value;
		append_option(result, token.String());
	}

	return result;
}


void
FilesystemView::_Apply()
{
	if (fMountPoint.Length() == 0)
		return;

	BString options = _OptionString();
	if (options.Length() == 0) {
		_SetStatus(B_TRANSLATE("There is nothing to apply."));
		return;
	}

	HelperJob* job = new HelperJob;
	job->target = BMessenger(this);
	job->mountPoint = fMountPoint;
	job->options = options;

	_SetControlsEnabled(false);
	_SetStatus(B_TRANSLATE("Asking for administrative rights"
		B_UTF8_ELLIPSIS));

	// pkexec may wait on an authentication dialog: never in the looper.
	thread_id thread = spawn_thread(_HelperThread, "filesystem helper",
		B_NORMAL_PRIORITY, job);
	if (thread < 0 || resume_thread(thread) != B_OK) {
		delete job;
		_SetControlsEnabled(true);
		_SetStatus(B_TRANSLATE("Could not start the helper."));
	}
}


status_t
FilesystemView::_HelperThread(void* data)
{
	HelperJob* job = (HelperJob*)data;

	// posix_spawn, not fork(): no fork handlers run in this multithreaded
	// process for a child that only execs.
	char* argv[] = { (char*)"pkexec", (char*)kHelper,
		(char*)"--mount-point", (char*)job->mountPoint.String(),
		(char*)"--options", (char*)job->options.String(), NULL };
	int status = -1;
	pid_t pid;
	if (posix_spawnp(&pid, "pkexec", NULL, NULL, argv, environ) == 0) {
		while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
			;
	}
	if (!WIFEXITED(status))
		fprintf(stderr, "Filesystem: %s did not run\n", kHelper);

	BMessage done(kMsgHelperDone);
	done.AddBool("success", WIFEXITED(status) && WEXITSTATUS(status) == 0);
	job->target.SendMessage(&done);
	delete job;
	return B_OK;
}


void
FilesystemView::_SetStatus(const char* text)
{
	fStatus->SetText(text);
}


void
FilesystemView::_SetControlsEnabled(bool enabled)
{
	for (int32 i = 0; i < fControlCount; i++)
		set_enabled(fControls[i].view, enabled);
	fApplyButton->SetEnabled(enabled);
}
