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
#include <Bitmap.h>
#include <Entry.h>
#include <NodeInfo.h>
#include <Control.h>
#include <Font.h>
#include <LayoutBuilder.h>
#include <ListView.h>
#include <OutlineListView.h>
#include <SpaceLayoutItem.h>
#include <TabView.h>
#include <TextView.h>
#include <MenuField.h>
#include <MenuItem.h>
#include <Message.h>
#include <Path.h>
#include <PrivilegedProcess.h>
#include <PopUpMenu.h>
#include <ScrollView.h>
#include <StringItem.h>
#include <StringView.h>
#include <TextControl.h>
#include <Volume.h>
#include <VolumeRoster.h>

#include "IndexesView.h"

#include <fs_info.h>
#include <MountInfo.h>

#undef B_TRANSLATION_CONTEXT
#define B_TRANSLATION_CONTEXT "Filesystem"


static const uint32 kMsgVolumeSelected = 'fsVs';
static const uint32 kMsgApply = 'fsAp';
static const uint32 kMsgHelperDone = 'fsHd';
static const uint32 kMsgOptionChanged = 'fsOc';
static const uint32 kMsgDefaults = 'fsDf';
static const uint32 kMsgRevert = 'fsRv';

static const char* kHelper = "/usr/libexec/vos-set-fs-options";



// One entry of the volume list: the volume icon and its name. Subvolume
// mounts of the same device sit one level below their top-level volume.
class VolumeItem : public BStringItem {
public:
							VolumeItem(const char* name, const char* mountPoint,
								dev_t deviceID, uint32 level)
		:
		BStringItem(name, level),
		fMountPoint(mountPoint),
		fDevice(deviceID),
		fIcon(NULL),
		fFlush(false)
	{
		fIcon = new BBitmap(BRect(0, 0, 15, 15), B_RGBA32);
		if (BVolume(deviceID).GetIcon(fIcon, B_MINI_ICON) != B_OK) {
			entry_ref ref;
			if (mountPoint[0] == '\0'
				|| get_ref_for_path(mountPoint, &ref) != B_OK
				|| BNodeInfo::GetTrackerIcon(&ref, fIcon, B_MINI_ICON)
					!= B_OK) {
				delete fIcon;
				fIcon = NULL;
			}
		}
	}

	virtual					~VolumeItem() { delete fIcon; }

			dev_t			DeviceID() const { return fDevice; }
			const BString&	MountPoint() const { return fMountPoint; }

	// Draws over the unused latch space when no volume has subvolumes.
			void			SetFlush(bool flush) { fFlush = flush; }

	virtual	void			Update(BView* owner, const BFont* font)
	{
		BStringItem::Update(owner, font);
		if (Height() < 20)
			SetHeight(20);
		SetWidth(Width() + 22);
	}

	virtual	void			DrawItem(BView* owner, BRect frame,
								bool complete)
	{
		if (fFlush)
			frame.left -= be_plain_font->Size();
		rgb_color background = IsSelected()
			? ui_color(B_LIST_SELECTED_BACKGROUND_COLOR)
			: ui_color(B_LIST_BACKGROUND_COLOR);
		owner->SetHighColor(background);
		owner->FillRect(frame);

		if (fIcon != NULL) {
			owner->SetDrawingMode(B_OP_ALPHA);
			owner->SetBlendingMode(B_PIXEL_ALPHA, B_ALPHA_OVERLAY);
			owner->DrawBitmap(fIcon, BPoint(frame.left + 2,
				frame.top + floorf((frame.Height() - 15) / 2)));
			owner->SetDrawingMode(B_OP_COPY);
		}

		owner->SetHighColor(IsSelected()
			? ui_color(B_LIST_SELECTED_ITEM_TEXT_COLOR)
			: ui_color(B_LIST_ITEM_TEXT_COLOR));
		owner->SetLowColor(background);
		font_height fontHeight;
		owner->GetFontHeight(&fontHeight);
		owner->DrawString(Text(), BPoint(frame.left + 22, frame.top
			+ floorf((frame.Height() - (fontHeight.ascent + fontHeight.descent))
				/ 2) + fontHeight.ascent));
	}

private:
			BString			fMountPoint;
			dev_t			fDevice;
			BBitmap*		fIcon;
			bool			fFlush;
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


//	#pragma mark - view helpers


// Words for the raw tokens of the enum options; the token stays what goes
// on the mount line.
static const char*
value_label(const char* option, const char* value)
{
	if (strcmp(option, "errors") == 0) {
		if (strcmp(value, "remount-ro") == 0)
			return B_TRANSLATE("Remount read-only");
		if (strcmp(value, "continue") == 0)
			return B_TRANSLATE("Continue");
		if (strcmp(value, "panic") == 0)
			return B_TRANSLATE("Stop the system (panic)");
	} else if (strcmp(option, "data") == 0) {
		if (strcmp(value, "ordered") == 0)
			return B_TRANSLATE("Ordered (default)");
		if (strcmp(value, "journal") == 0)
			return B_TRANSLATE("Journal (safest, slowest)");
		if (strcmp(value, "writeback") == 0)
			return B_TRANSLATE("Writeback (fastest)");
	} else if (strcmp(option, "compress") == 0) {
		if (strcmp(value, "no") == 0)
			return B_TRANSLATE("Off");
	}
	return value;
}


// A wrapping, read-only text block. Unlike a string view it never cuts
// the text off: it grows in height as the width shrinks.
static BTextView*
make_text(const char* name, float sizeFactor, bool bold, bool tinted,
	float leftInset = 0)
{
	BFont font(be_plain_font);
	font.SetSize(font.Size() * sizeFactor);
	if (bold)
		font.SetFace(B_BOLD_FACE);

	rgb_color color = ui_color(B_PANEL_TEXT_COLOR);
	if (tinted)
		color = tint_color(color, B_DISABLED_LABEL_TINT);

	BTextView* view = new BTextView(name, &font, &color, B_WILL_DRAW);
	view->MakeEditable(false);
	view->MakeSelectable(false);
	view->SetWordWrap(true);
	view->SetInsets(leftInset, 0, 0, 0);
	view->SetViewUIColor(B_PANEL_BACKGROUND_COLOR);
	view->SetExplicitMinSize(BSize(be_plain_font->StringWidth("M") * 12,
		B_SIZE_UNSET));
	return view;
}


static void
set_text(BTextView* view, const char* text)
{
	view->SetText(text);
	view->InvalidateLayout();
}


static BString
format_size(uint64 bytes)
{
	static const char* kUnits[] = { "B", "KB", "MB", "GB", "TB" };
	double value = (double)bytes;
	int unit = 0;
	while (value >= 1000.0 && unit < 4) {
		value /= 1000.0;
		unit++;
	}
	char buffer[32];
	if (unit == 0)
		snprintf(buffer, sizeof(buffer), "%u %s", (unsigned)bytes, kUnits[0]);
	else
		snprintf(buffer, sizeof(buffer), "%.1f %s", value, kUnits[unit]);
	return BString(buffer);
}


static void
lower_case(BString& string)
{
	string.ToLower();
}


//	#pragma mark - FilesystemView


FilesystemView::FilesystemView()
	:
	BView("filesystem", B_WILL_DRAW),
	fVolumeList(NULL),
	fOptionView(NULL),
	fIndexes(NULL),
	fName(NULL),
	fDetails(NULL),
	fStatus(NULL),
	fDefaultsButton(NULL),
	fRevertButton(NULL),
	fApplyButton(NULL),
	fControlCount(0),
	fDeviceID(B_INVALID_DEV),
	fEditable(false),
	fBusy(false)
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

	const float em = be_plain_font->StringWidth("M");

	view->fVolumeList = new BOutlineListView("volumes",
		B_SINGLE_SELECTION_LIST);
	view->fVolumeList->SetSelectionMessage(new BMessage(kMsgVolumeSelected));
	BScrollView* listScroll = new BScrollView("volumescroll",
		view->fVolumeList, 0, false, true, B_FANCY_BORDER);
	const float listWidth = em * 8 + 40;
	listScroll->SetExplicitMinSize(BSize(listWidth, B_SIZE_UNSET));
	listScroll->SetExplicitPreferredSize(BSize(listWidth, B_SIZE_UNSET));
	listScroll->SetExplicitMaxSize(BSize(listWidth, B_SIZE_UNLIMITED));

	view->fName = make_text("name", 1.2f, true, false);
	view->fDetails = make_text("details", 1.0f, false, false);
	view->fName->SetExplicitMaxSize(BSize(B_SIZE_UNLIMITED, em * 2));
	view->fDetails->SetExplicitMaxSize(BSize(B_SIZE_UNLIMITED, em * 3));

	view->fOptionView = new BView("options", B_WILL_DRAW);
	view->fOptionView->SetViewUIColor(B_PANEL_BACKGROUND_COLOR);
	BGroupLayout* optionLayout = new BGroupLayout(B_VERTICAL,
		B_USE_DEFAULT_SPACING);
	optionLayout->SetInsets(B_USE_DEFAULT_SPACING);
	view->fOptionView->SetLayout(optionLayout);

	BTabView* tabs = new BTabView("tabs", B_WIDTH_FROM_LABEL);
	BTab* general = new BTab();
	BScrollView* optionScroll = new BScrollView("optionscroll",
		view->fOptionView, 0, false, true, B_NO_BORDER);
	optionScroll->SetExplicitMinSize(BSize(B_SIZE_UNSET, em * 10));
	optionScroll->SetExplicitMaxSize(BSize(B_SIZE_UNLIMITED,
		B_SIZE_UNLIMITED));
	BView* generalView = new BView("general", 0);
	generalView->SetViewUIColor(B_PANEL_BACKGROUND_COLOR);
	tabs->AddTab(generalView, general);
	general->SetLabel(B_TRANSLATE("General"));

	view->fIndexes = new IndexesView();
	BTab* indexes = new BTab();
	tabs->AddTab(view->fIndexes, indexes);
	indexes->SetLabel(B_TRANSLATE("Queries & indexes"));

	view->fStatus = make_text("status", 1.0f, false, false);
	view->fStatus->SetExplicitMaxSize(BSize(B_SIZE_UNLIMITED, em * 3));
	view->fStatus->Hide();

	view->fDefaultsButton = new BButton("defaults", B_TRANSLATE("Defaults"),
		new BMessage(kMsgDefaults));
	view->fRevertButton = new BButton("revert", B_TRANSLATE("Revert"),
		new BMessage(kMsgRevert));
	view->fApplyButton = new BButton("apply", B_TRANSLATE("Apply"),
		new BMessage(kMsgApply));
	view->fDefaultsButton->SetEnabled(false);
	view->fRevertButton->SetEnabled(false);
	view->fApplyButton->SetEnabled(false);

	BLayoutBuilder::Group<>(view, B_HORIZONTAL, B_USE_DEFAULT_SPACING)
		.Add(listScroll)
		.AddGroup(B_VERTICAL, B_USE_DEFAULT_SPACING, 1.0f)
			.Add(view->fName)
			.Add(view->fDetails)
			.Add(tabs, 1.0f)
			.Add(view->fStatus)
		.End();

	BLayoutBuilder::Group<>(generalView, B_VERTICAL, B_USE_DEFAULT_SPACING)
		.SetInsets(0, 0, 0, B_USE_DEFAULT_SPACING)
		.Add(optionScroll, 1.0f)
		.AddGroup(B_HORIZONTAL, B_USE_DEFAULT_SPACING)
			.SetInsets(B_USE_DEFAULT_SPACING, 0)
			.AddGlue()
			.Add(view->fDefaultsButton)
			.Add(view->fRevertButton)
			.Add(view->fApplyButton)
		.End();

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

	for (int32 i = 0; i < fVolumeList->FullListCountItems(); i++) {
		VolumeItem* item = dynamic_cast<VolumeItem*>(
			fVolumeList->FullListItemAt(i));
		if (item == NULL || item->MountPoint() != mountPoint)
			continue;

		fVolumeList->Select(fVolumeList->FullListIndexOf(item));
		_ShowVolume(item);
		return;
	}
}


void
FilesystemView::AttachedToWindow()
{
	BView::AttachedToWindow();

	fVolumeList->SetTarget(this);
	fDefaultsButton->SetTarget(this);
	fRevertButton->SetTarget(this);
	fApplyButton->SetTarget(this);
	fApplyButton->MakeDefault(true);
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
			_ShowVolume(fVolumeList->FullListItemAt(
				fVolumeList->FullListCurrentSelection()));
			break;

		case kMsgApply:
			_Apply();
			break;

		case kMsgDefaults:
			_Defaults();
			break;

		case kMsgRevert:
			_Revert();
			break;

		case kMsgHelperDone:
		{
			bool success = message->GetBool("success", false);
			_SetBusy(false);
			if (success) {
				for (int32 i = 0; i < fControlCount; i++)
					fControls[i].initial = _ControlValue(i);
				_SetStatus(B_TRANSLATE("Written to /etc/fstab; the new "
					"options apply at the next mount."));
			} else {
				_SetStatus(B_TRANSLATE("The helper refused the change. "
					"Nothing was written."));
			}
			_UpdateButtons();
			break;
		}

		case kMsgOptionChanged:
			_UpdateButtons();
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
	fVolumeList->MakeEmpty();

	// The subvolume mounts of a btrfs device nest under the mount of its
	// top-level subvolume; with none mounted they stay flat.
	struct Entry {
		BString		label;
		BString		mountPoint;
		BString		device;
		dev_t		id;
		bool		btrfs;
		bool		top;
		VolumeItem*	item;
	};
	const int32 kMax = 64;
	Entry* entries = new Entry[kMax];
	int32 count = 0;

	BVolumeRoster roster;
	roster.Rewind();

	BVolume volume;
	while (count < kMax && roster.GetNextVolume(&volume) == B_OK) {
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

		lower_case(fsType);

		Entry& e = entries[count++];
		e.mountPoint = mountPoint.Path() != NULL ? mountPoint.Path() : "";
		e.label = name[0] != '\0' ? name
			: (e.mountPoint.Length() > 0 ? e.mountPoint.String()
				: B_TRANSLATE("(unnamed)"));
		e.device = device;
		e.id = volume.Device();
		e.btrfs = fsType == "btrfs" && device.Length() > 0;
		e.top = false;
		e.item = NULL;
		if (e.btrfs) {
			BString options = CurrentOptions(e.mountPoint.String());
			BString value;
			e.top = (find_option(options, "subvolid", &value) && value == "5")
				|| (find_option(options, "subvol", &value) && value == "/");
		}
	}

	// Roots first, then the subvolume mounts under their top level.
	for (int32 i = 0; i < count; i++) {
		bool child = false;
		if (entries[i].btrfs && !entries[i].top) {
			for (int32 j = 0; j < count && !child; j++)
				child = entries[j].btrfs && entries[j].top
					&& entries[j].device == entries[i].device;
		}
		if (child)
			continue;
		entries[i].item = new VolumeItem(entries[i].label.String(),
			entries[i].mountPoint.String(), entries[i].id, 0);
		fVolumeList->AddItem(entries[i].item);
	}
	for (int32 i = 0; i < count; i++) {
		if (entries[i].item != NULL)
			continue;
		for (int32 j = 0; j < count; j++) {
			if (entries[j].item != NULL && entries[j].btrfs
				&& entries[j].top && entries[j].device == entries[i].device) {
				entries[i].item = new VolumeItem(entries[i].label.String(),
					entries[i].mountPoint.String(), entries[i].id, 1);
				fVolumeList->AddUnder(entries[i].item, entries[j].item);
				break;
			}
		}
	}
	delete[] entries;

	bool nested = false;
	for (int32 i = 0; i < fVolumeList->FullListCountItems(); i++) {
		BListItem* item = fVolumeList->FullListItemAt(i);
		nested |= item->OutlineLevel() > 0;
		fVolumeList->Expand(item);
	}
	for (int32 i = 0; i < fVolumeList->FullListCountItems(); i++) {
		VolumeItem* item = dynamic_cast<VolumeItem*>(
			fVolumeList->FullListItemAt(i));
		if (item != NULL)
			item->SetFlush(!nested);
	}

	BListItem* first = fVolumeList->FullListItemAt(0);
	if (first != NULL) {
		fVolumeList->Select(fVolumeList->FullListIndexOf(first));
		_ShowVolume(first);
	} else
		_SetStatus(B_TRANSLATE("No mounted volumes."));
}


void
FilesystemView::_ShowVolume(BListItem* item)
{
	VolumeItem* volumeItem = dynamic_cast<VolumeItem*>(item);
	_ClearOptions();
	_SetStatus("");
	if (volumeItem == NULL) {
		fIndexes->SetVolume(B_INVALID_DEV);
		fEditable = false;
		set_text(fName, "");
		set_text(fDetails, "");
		_UpdateButtons();
		return;
	}

	fDeviceID = volumeItem->DeviceID();
	fIndexes->SetVolume(fDeviceID);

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
	lower_case(fsType);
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

	BString details(fFsType);
	if (fDevice.Length() > 0)
		details << " \xC2\xB7 " << fDevice;
	if (fMountPoint.Length() > 0)
		details << " \xC2\xB7 " << B_TRANSLATE("mounted at ") << fMountPoint;
	if (info.total_blocks > 0)
		details << " \xC2\xB7 "
			<< format_size((uint64)info.total_blocks * info.block_size);
	set_text(fName, volumeItem->Text());
	set_text(fDetails, details.String());

	if (!fEditable) {
		_BuildReason(B_TRANSLATE("Read-only file system: nothing can be "
			"written, so there are no options to change."));
	} else if (capability == NULL) {
		_BuildReason(B_TRANSLATE("No options are known for this file "
			"system type."));
	} else if (capability->optionCount == 0) {
		_BuildReason(B_TRANSLATE("This file system type takes no options "
			"from this panel."));
	} else {
		_BuildOptionControls(capability);
		if (fFsType == "btrfs")
			_BuildSubvolumeList();
	}

	fOptionView->GetLayout()->AddItem(BSpaceLayoutItem::CreateGlue());
	_UpdateButtons();
}


void
FilesystemView::_ClearOptions()
{
	BLayout* layout = fOptionView->GetLayout();
	while (layout->CountItems() > 0) {
		BLayoutItem* item = layout->RemoveItem((int32)0);
		BView* view = item->View();
		delete item;
		delete view;
	}
	fControlCount = 0;
}


void
FilesystemView::_BuildReason(const char* reason)
{
	BTextView* view = make_text("reason", 1.0f, false, false);
	set_text(view, reason);
	fOptionView->GetLayout()->AddView(view);
}


void
FilesystemView::_BuildOptionControls(const FsCapability* capability)
{
	const int32 maxControls = (int32)(sizeof(fControls)
		/ sizeof(fControls[0]));
	const float indent = be_plain_font->StringWidth("M") * 2;

	for (int32 i = 0; i < capability->optionCount; i++) {
		if (fControlCount >= maxControls)
			break;

		const FsOption* option = &capability->options[i];
		BString initial = initial_value(fCurrentOptions, option);

		BView* control = NULL;
		if (option->type == kFsOptionCheck) {
			BCheckBox* checkBox = new BCheckBox(option->name,
				B_TRANSLATE_NOCOLLECT(option->label),
				new BMessage(kMsgOptionChanged));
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
					BMessage* itemMessage = new BMessage(kMsgOptionChanged);
					itemMessage->AddString("value", value.String());
					menu->AddItem(new BMenuItem(
						value_label(option->name, value.String()),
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
			text->SetModificationMessage(new BMessage(kMsgOptionChanged));
			control = text;
		}

		fControls[fControlCount].option = option;
		fControls[fControlCount].view = control;
		fControls[fControlCount].initial = initial;
		fControlCount++;

		// The control with its help text indented beneath it.
		BView* row = new BView(option->name, B_WILL_DRAW);
		row->SetViewUIColor(B_PANEL_BACKGROUND_COLOR);
		BGroupLayout* rowLayout = new BGroupLayout(B_VERTICAL, 0);
		row->SetLayout(rowLayout);
		rowLayout->AddView(control);
		if (option->hint != NULL && option->hint[0] != '\0') {
			BTextView* help = make_text("help", 0.9f, false, true, indent);
			set_text(help, B_TRANSLATE_NOCOLLECT(option->hint));
			rowLayout->AddView(help);
		}
		fOptionView->GetLayout()->AddView(row);

		if (Window() != NULL) {
			set_target(control, this);
			BMenuField* field = dynamic_cast<BMenuField*>(control);
			if (field != NULL)
				field->Menu()->SetTargetForItems(this);
		}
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
	BTextView* subLabel = make_text("subvollabel", 1.0f, false, false);
	set_text(subLabel, label.String());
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

	BScrollView* scroll = new BScrollView("subvolscroll", list, 0, false,
		true);
	scroll->SetExplicitMaxSize(BSize(B_SIZE_UNLIMITED,
		be_plain_font->Size() * 8));
	fOptionView->GetLayout()->AddView(scroll);
}


//	#pragma mark - controls


BString
FilesystemView::_ControlValue(int32 index) const
{
	const FsOption* option = fControls[index].option;
	BView* control = fControls[index].view;

	if (option->type == kFsOptionCheck) {
		BCheckBox* checkBox = dynamic_cast<BCheckBox*>(control);
		return checkBox != NULL && checkBox->Value() == B_CONTROL_ON
			? BString("1") : BString("0");
	}

	BString value;
	if (option->type == kFsOptionEnum) {
		BMenuField* field = dynamic_cast<BMenuField*>(control);
		BMenuItem* marked = field != NULL ? field->Menu()->FindMarked() : NULL;
		if (marked != NULL && marked->Message() != NULL)
			value = marked->Message()->GetString("value", "");
	} else {
		BTextControl* text = dynamic_cast<BTextControl*>(control);
		if (text != NULL)
			value = text->Text();
	}
	return value;
}


void
FilesystemView::_SetControlValue(int32 index, const BString& value)
{
	const FsOption* option = fControls[index].option;
	BView* control = fControls[index].view;

	if (option->type == kFsOptionCheck) {
		BCheckBox* checkBox = dynamic_cast<BCheckBox*>(control);
		if (checkBox != NULL)
			checkBox->SetValue(value == BString("1")
				? B_CONTROL_ON : B_CONTROL_OFF);
	} else if (option->type == kFsOptionEnum) {
		BMenuField* field = dynamic_cast<BMenuField*>(control);
		if (field == NULL)
			return;
		BMenu* menu = field->Menu();
		for (int32 i = 0; i < menu->CountItems(); i++) {
			BMenuItem* item = menu->ItemAt(i);
			if (item->Message() != NULL && value
					== item->Message()->GetString("value", "")) {
				item->SetMarked(true);
				break;
			}
		}
	} else {
		BTextControl* text = dynamic_cast<BTextControl*>(control);
		if (text != NULL)
			text->SetText(value.String());
	}
}


bool
FilesystemView::_IsDirty() const
{
	for (int32 i = 0; i < fControlCount; i++) {
		if (_ControlValue(i) != fControls[i].initial)
			return true;
	}
	return false;
}


void
FilesystemView::_UpdateButtons()
{
	bool usable = fEditable && fControlCount > 0 && !fBusy;
	bool dirty = usable && _IsDirty();
	fDefaultsButton->SetEnabled(usable);
	fRevertButton->SetEnabled(dirty);
	fApplyButton->SetEnabled(dirty);
	for (int32 i = 0; i < fControlCount; i++)
		set_enabled(fControls[i].view, !fBusy);
}


void
FilesystemView::_Defaults()
{
	for (int32 i = 0; i < fControlCount; i++) {
		const FsOption* option = fControls[i].option;
		BString value;
		if (option->type == kFsOptionCheck) {
			value = option->defaultValue != NULL
				&& strcmp(option->defaultValue, "1") == 0 ? "1" : "0";
		} else if (option->defaultValue != NULL)
			value = option->defaultValue;
		_SetControlValue(i, value);
	}
	_UpdateButtons();
}


void
FilesystemView::_Revert()
{
	for (int32 i = 0; i < fControlCount; i++)
		_SetControlValue(i, fControls[i].initial);
	_SetStatus("");
	_UpdateButtons();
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
			const FsOption* option = fControls[i].option;
			if (key == option->name
				|| (option->offName != NULL && key == option->offName)) {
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
		BString value = _ControlValue(i);

		if (option->type == kFsOptionCheck) {
			if (value == BString("1"))
				append_option(result, option->name);
			else if (option->offName != NULL)
				append_option(result, option->offName);
			continue;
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

	_SetBusy(true);
	_SetStatus(B_TRANSLATE("Asking for administrative rights"
		B_UTF8_ELLIPSIS));

	// pkexec may wait on an authentication dialog: never in the looper.
	thread_id thread = spawn_thread(_HelperThread, "filesystem helper",
		B_NORMAL_PRIORITY, job);
	if (thread < 0 || resume_thread(thread) != B_OK) {
		delete job;
		_SetBusy(false);
		_SetStatus(B_TRANSLATE("Could not start the helper."));
	}
}


status_t
FilesystemView::_HelperThread(void* data)
{
	HelperJob* job = (HelperJob*)data;

	BPrivilegedProcess helper(kHelper);
	helper.AddArg("--mount-point");
	helper.AddArg(job->mountPoint.String());
	helper.AddArg("--options");
	helper.AddArg(job->options.String());
	int exitCode = -1;
	helper.Run(NULL, 0, NULL, NULL, &exitCode);
	if (exitCode < 0)
		fprintf(stderr, "Filesystem: %s did not run\n", kHelper);

	BMessage done(kMsgHelperDone);
	done.AddBool("success", exitCode == 0);
	job->target.SendMessage(&done);
	delete job;
	return B_OK;
}


void
FilesystemView::_SetStatus(const char* text)
{
	set_text(fStatus, text);
	bool empty = text == NULL || text[0] == '\0';
	if (empty && !fStatus->IsHidden())
		fStatus->Hide();
	else if (!empty && fStatus->IsHidden())
		fStatus->Show();
}


void
FilesystemView::_SetBusy(bool busy)
{
	fBusy = busy;
	_UpdateButtons();
}
