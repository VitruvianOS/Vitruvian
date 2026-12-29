/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */


#include "IndexesView.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <Alert.h>
#include <Button.h>
#include <Catalog.h>
#include <CheckBox.h>
#include <ColumnListView.h>
#include <ColumnTypes.h>
#include <Directory.h>
#include <Entry.h>
#include <Font.h>
#include <LayoutBuilder.h>
#include <Invoker.h>
#include <Menu.h>
#include <MenuField.h>
#include <MenuItem.h>
#include <Message.h>
#include <MessageRunner.h>
#include <Messenger.h>
#include <OS.h>
#include <Path.h>
#include <PopUpMenu.h>
#include <PrivilegedProcess.h>
#include <StringView.h>
#include <TextControl.h>
#include <TypeConstants.h>
#include <Volume.h>
#include <Window.h>

#include <fs_index.h>
#include <VolumeIndexing.h>

#undef B_TRANSLATION_CONTEXT
#define B_TRANSLATION_CONTEXT "FilesystemIndexes"


using namespace BPrivate;


static const uint32 kMsgPolicy = 'ixPo';
static const uint32 kMsgSelected = 'ixSl';
static const uint32 kMsgAdd = 'ixAd';
static const uint32 kMsgAddConfirmed = 'ixAc';
static const uint32 kMsgRemove = 'ixRm';
static const uint32 kMsgRemoveConfirmed = 'ixRc';
static const uint32 kMsgRebuild = 'ixRb';
static const uint32 kMsgPoll = 'ixPl';
static const uint32 kMsgHelperDone = 'ixHd';

static const char* kHelper = "/usr/libexec/vos-index-helper";
static const int kHelperDismissed = 126;


struct HelperJob {
	BMessenger	target;
	BString		command;
	BString		mountPoint;
	BString		arg1;
	BString		arg2;
	bool		hasArg1;
	bool		hasArg2;
};

enum {
	kNameColumn,
	kTypeColumn,
	kEntriesColumn,
	kSizeColumn
};

static const struct {
	uint32		type;
	const char*	label;
} kTypes[] = {
	{ B_STRING_TYPE, B_TRANSLATE_MARK("string") },
	{ B_INT32_TYPE, B_TRANSLATE_MARK("int32") },
	{ B_UINT32_TYPE, B_TRANSLATE_MARK("uint32") },
	{ B_INT64_TYPE, B_TRANSLATE_MARK("int64") },
	{ B_UINT64_TYPE, B_TRANSLATE_MARK("uint64") },
	{ B_FLOAT_TYPE, B_TRANSLATE_MARK("float") },
	{ B_DOUBLE_TYPE, B_TRANSLATE_MARK("double") },
	{ B_BOOL_TYPE, B_TRANSLATE_MARK("bool") }
};
static const int32 kTypeCount = sizeof(kTypes) / sizeof(kTypes[0]);


static BString
type_label(uint32 type)
{
	for (int32 i = 0; i < kTypeCount; i++) {
		if (kTypes[i].type == type)
			return BString(B_TRANSLATE_NOCOLLECT(kTypes[i].label));
	}
	char buffer[8];
	snprintf(buffer, sizeof(buffer), "%c%c%c%c", (char)(type >> 24),
		(char)(type >> 16), (char)(type >> 8), (char)type);
	return BString(buffer);
}


static BString
size_label(uint64 bytes)
{
	static const char* kUnits[] = { "B", "KiB", "MiB", "GiB", "TiB" };
	double value = (double)bytes;
	int unit = 0;
	while (value >= 1024.0 && unit < 4) {
		value /= 1024.0;
		unit++;
	}
	char buffer[32];
	if (unit == 0)
		snprintf(buffer, sizeof(buffer), "%u %s", (unsigned)bytes, kUnits[0]);
	else
		snprintf(buffer, sizeof(buffer), "%.1f %s", value, kUnits[unit]);
	return BString(buffer);
}


static BString
count_label(uint64 count)
{
	char buffer[32];
	snprintf(buffer, sizeof(buffer), "%llu", (unsigned long long)count);
	BString text(buffer);
	for (int32 i = text.Length() - 3; i > 0; i -= 3)
		text.Insert("\xE2\x80\xAF", i);
	return text;
}


//	#pragma mark - NewIndexWindow


class NewIndexWindow : public BWindow {
public:
	NewIndexWindow(const BMessenger& target, BWindow* parent)
		:
		BWindow(BRect(0, 0, 10, 10), B_TRANSLATE("Add index"),
			B_MODAL_WINDOW_LOOK, B_MODAL_SUBSET_WINDOW_FEEL,
			B_NOT_ZOOMABLE | B_NOT_RESIZABLE | B_AUTO_UPDATE_SIZE_LIMITS
				| B_CLOSE_ON_ESCAPE),
		fTarget(target)
	{
		fName = new BTextControl("name", B_TRANSLATE("Name:"), "", NULL);
		fType = new BPopUpMenu("type");
		for (int32 i = 0; i < kTypeCount; i++) {
			BMessage* item = new BMessage('ixTy');
			item->AddInt32("type", kTypes[i].type);
			BMenuItem* menuItem = new BMenuItem(
				B_TRANSLATE_NOCOLLECT(kTypes[i].label), item);
			fType->AddItem(menuItem);
			if (i == 0)
				menuItem->SetMarked(true);
		}
		BMenuField* type = new BMenuField("typefield", B_TRANSLATE("Type:"),
			fType);

		BButton* ok = new BButton("ok", B_TRANSLATE("Add"),
			new BMessage(kMsgOk));
		BButton* cancel = new BButton("cancel", B_TRANSLATE("Cancel"),
			new BMessage(B_QUIT_REQUESTED));
		ok->MakeDefault(true);

		BLayoutBuilder::Group<>(this, B_VERTICAL, B_USE_DEFAULT_SPACING)
			.SetInsets(B_USE_WINDOW_SPACING)
			.AddGrid(B_USE_DEFAULT_SPACING, B_USE_DEFAULT_SPACING)
				.Add(fName->CreateLabelLayoutItem(), 0, 0)
				.Add(fName->CreateTextViewLayoutItem(), 1, 0)
				.Add(type->CreateLabelLayoutItem(), 0, 1)
				.Add(type->CreateMenuBarLayoutItem(), 1, 1)
			.End()
			.AddGroup(B_HORIZONTAL, B_USE_DEFAULT_SPACING)
				.AddGlue()
				.Add(cancel)
				.Add(ok)
			.End();

		if (parent != NULL) {
			AddToSubset(parent);
			CenterIn(parent->Frame());
		}
		fName->MakeFocus(true);
	}

	virtual void MessageReceived(BMessage* message)
	{
		if (message->what != kMsgOk) {
			BWindow::MessageReceived(message);
			return;
		}

		BMenuItem* marked = fType->FindMarked();
		BMessage reply(kMsgAddConfirmed);
		reply.AddString("name", fName->Text());
		reply.AddUInt32("type", marked != NULL
			? (uint32)marked->Message()->GetInt32("type", B_STRING_TYPE)
			: (uint32)B_STRING_TYPE);
		fTarget.SendMessage(&reply);
		PostMessage(B_QUIT_REQUESTED);
	}

private:
	static const uint32	kMsgOk = 'ixOk';

	BMessenger		fTarget;
	BTextControl*	fName;
	BPopUpMenu*		fType;
};


IndexesView::IndexesView()
	:
	BView("indexes", B_WILL_DRAW),
	fPollRunner(NULL),
	fDevice(B_INVALID_DEV),
	fSupported(false),
	fBusy(false)
{
	SetViewUIColor(B_PANEL_BACKGROUND_COLOR);

	const float em = be_plain_font->StringWidth("M");

	fQueries = new BCheckBox("queries",
		B_TRANSLATE("Disable queries"),
		new BMessage(kMsgPolicy));
	fIndexing = new BCheckBox("indexing",
		B_TRANSLATE("Disable index (slow)"), new BMessage(kMsgPolicy));

	fList = new BColumnListView("indexlist", B_WILL_DRAW | B_FRAME_EVENTS,
		B_FANCY_BORDER, true);
	fList->SetSelectionMessage(new BMessage(kMsgSelected));
	fList->AddColumn(new BStringColumn(B_TRANSLATE("Index"), em * 14,
		em * 6, em * 40, B_TRUNCATE_END), kNameColumn);
	fList->AddColumn(new BStringColumn(B_TRANSLATE("Type"), em * 7,
		em * 4, em * 12, B_TRUNCATE_END), kTypeColumn);
	fList->AddColumn(new BStringColumn(B_TRANSLATE("Entries"), em * 8,
		em * 5, em * 16, B_TRUNCATE_END, B_ALIGN_RIGHT), kEntriesColumn);
	fList->AddColumn(new BStringColumn(B_TRANSLATE("Size"), em * 8,
		em * 5, em * 16, B_TRUNCATE_END, B_ALIGN_RIGHT), kSizeColumn);
	fList->SetExplicitMinSize(BSize(em * 20, em * 8));
	fList->SetExplicitPreferredSize(BSize(em * 38, B_SIZE_UNSET));

	fStatus = new BStringView("status", "");
	fStatus->SetTruncation(B_TRUNCATE_END);
	fStatus->SetExplicitMinSize(BSize(0, B_SIZE_UNSET));
	fAdd = new BButton("add", B_TRANSLATE("Add" B_UTF8_ELLIPSIS),
		new BMessage(kMsgAdd));
	fRemove = new BButton("remove", B_TRANSLATE("Remove"),
		new BMessage(kMsgRemove));
	fRebuild = new BButton("rebuild", B_TRANSLATE("Rebuild"),
		new BMessage(kMsgRebuild));

	BLayoutBuilder::Group<>(this, B_VERTICAL, B_USE_DEFAULT_SPACING)
		.SetInsets(B_USE_DEFAULT_SPACING)
		.Add(fQueries)
		.Add(fIndexing)
		.Add(fList, 1.0f)
		.Add(fStatus)
		.AddGroup(B_HORIZONTAL, B_USE_DEFAULT_SPACING)
			.AddGlue()
			.Add(fAdd)
			.Add(fRemove)
			.Add(fRebuild)
		.End();

	_UpdateControls();
}


IndexesView::~IndexesView()
{
	delete fPollRunner;
}


void
IndexesView::AttachedToWindow()
{
	BView::AttachedToWindow();

	fQueries->SetTarget(this);
	fIndexing->SetTarget(this);
	fList->SetTarget(this);
	fAdd->SetTarget(this);
	fRemove->SetTarget(this);
	fRebuild->SetTarget(this);
}


void
IndexesView::DetachedFromWindow()
{
	_SetPolling(false);
	BView::DetachedFromWindow();
}


void
IndexesView::_SetPolling(bool poll)
{
	if (!poll) {
		delete fPollRunner;
		fPollRunner = NULL;
	} else if (fPollRunner == NULL) {
		BMessage poke(kMsgPoll);
		fPollRunner = new BMessageRunner(BMessenger(this), &poke, 2000000);
	}
}


void
IndexesView::MessageReceived(BMessage* message)
{
	switch (message->what) {
		case kMsgPoll:
			if (fSupported)
				_FillIndexes();
			else
				_SetPolling(false);
			break;

		case kMsgPolicy:
			_ApplyPolicy();
			break;

		case kMsgSelected:
			_UpdateControls();
			break;

		case kMsgAdd:
			_AskNewIndex();
			break;

		case kMsgAddConfirmed:
			_Add(message);
			break;

		case kMsgRemove:
		{
			const char* name = _SelectedName();
			if (name == NULL)
				break;
			BString text(B_TRANSLATE("Remove the index \"%name%\"? Queries "
				"on it will be slower until it is created again."));
			text.ReplaceFirst("%name%", name);
			BAlert* alert = new BAlert(B_TRANSLATE("Remove index"),
				text.String(), B_TRANSLATE("Cancel"), B_TRANSLATE("Remove"),
				NULL, B_WIDTH_AS_USUAL, B_WARNING_ALERT);
			alert->SetShortcut(0, B_ESCAPE);
			alert->Go(new BInvoker(new BMessage(kMsgRemoveConfirmed), this));
			break;
		}

		case kMsgRemoveConfirmed:
			if (message->GetInt32("which", 0) == 1)
				_Remove();
			break;

		case kMsgRebuild:
			_Rebuild();
			break;

		case kMsgHelperDone:
			_HelperDone(message);
			break;

		default:
			BView::MessageReceived(message);
			break;
	}
}


void
IndexesView::SetVolume(dev_t device)
{
	fDevice = device;
	_Refresh();
}


void
IndexesView::_Refresh()
{
	_SetPolling(false);
	fList->Clear();
	fSupported = false;

	uint32 flags = 0;
	if (fDevice != B_INVALID_DEV
		&& get_volume_policy(fDevice, &flags) == B_OK) {
		fSupported = true;
	}

	fQueries->SetValue((flags & B_VOLUME_QUERIES_OFF) != 0
		? B_CONTROL_ON : B_CONTROL_OFF);
	fIndexing->SetValue((flags & B_VOLUME_INDEXING_OFF) != 0
		? B_CONTROL_ON : B_CONTROL_OFF);

	if (fSupported) {
		_FillIndexes();
	} else if (fDevice != B_INVALID_DEV) {
		_SetStatus(B_TRANSLATE("This volume does not support queries."));
	} else
		_SetStatus("");

	_UpdateControls();
}


void
IndexesView::_FillIndexes()
{
	fList->Clear();
	if (fDevice == B_INVALID_DEV) {
		_SetPolling(false);
		return;
	}

	DIR* dir = fs_open_index_dir(fDevice);
	if (dir == NULL) {
		_SetPolling(false);
		return;
	}

	bool pending = false;
	while (struct dirent* entry = fs_read_index_dir(dir)) {
		index_info info;
		if (fs_stat_index(fDevice, entry->d_name, &info) != 0)
			continue;

		uint64 entries = 0;
		uint64 storeBytes = (uint64)info.size;
		uint32 state = B_INDEX_UP_TO_DATE;
		get_index_details(fDevice, entry->d_name, &entries, &storeBytes,
			&state);
		if (state != B_INDEX_UP_TO_DATE)
			pending = true;

		BRow* row = new BRow();
		row->SetField(new BStringField(entry->d_name), kNameColumn);
		row->SetField(new BStringField(type_label(info.type).String()),
			kTypeColumn);
		row->SetField(new BStringField(count_label(entries).String()),
			kEntriesColumn);
		row->SetField(new BStringField(size_label(storeBytes).String()),
			kSizeColumn);
		fList->AddRow(row);
	}
	fs_close_index_dir(dir);
	_SetPolling(pending);

	if (fList->CountRows() == 0)
		_SetStatus(B_TRANSLATE("No indexes."));
	else if (pending)
		_SetStatus(B_TRANSLATE("Status: Out of date or rebuilding"));
	else
		_SetStatus(B_TRANSLATE("Status: Up to date"));
}


void
IndexesView::_UpdateControls()
{
	bool queriesOn = fSupported && fQueries->Value() == B_CONTROL_OFF;
	bool selected = _SelectedName() != NULL;

	fQueries->SetEnabled(fSupported && !fBusy);
	fIndexing->SetEnabled(queriesOn && !fBusy);
	fAdd->SetEnabled(queriesOn && !fBusy);
	fRemove->SetEnabled(queriesOn && selected && !fBusy);
	fRebuild->SetEnabled(queriesOn && !fBusy);
}


void
IndexesView::_SetStatus(const char* text)
{
	fStatus->SetText(text);
}


void
IndexesView::_ApplyPolicy()
{
	uint32 flags = 0;
	if (fQueries->Value() == B_CONTROL_ON)
		flags |= B_VOLUME_QUERIES_OFF;
	if (fIndexing->Value() == B_CONTROL_ON)
		flags |= B_VOLUME_INDEXING_OFF;

	status_t status = set_volume_policy(fDevice, flags);
	if (_NeedsHelper(status)) {
		BString text;
		text << flags;
		_RunHelper("policy", text.String());
		return;
	}
	if (status != B_OK) {
		BString text(B_TRANSLATE("Could not change the policy: "));
		text << strerror(-status);
		_Refresh();
		_SetStatus(text.String());
		return;
	}

	_UpdateControls();
}


void
IndexesView::_AskNewIndex()
{
	(new NewIndexWindow(BMessenger(this), Window()))->Show();
}


void
IndexesView::_Add(BMessage* message)
{
	const char* name = message->GetString("name", "");
	uint32 type = message->GetUInt32("type", B_STRING_TYPE);
	if (name[0] == '\0')
		return;

	if (fs_create_index(fDevice, name, type, 0) != 0) {
		if (_NeedsHelper(-errno)) {
			_RunHelper("add", name, type_label(type).String());
			return;
		}
		BString text(B_TRANSLATE("Could not add the index: "));
		text << strerror(errno);
		_SetStatus(text.String());
		return;
	}
	_FillIndexes();
	_UpdateControls();
}


void
IndexesView::_Remove()
{
	const char* name = _SelectedName();
	if (name == NULL)
		return;

	BString nameCopy(name);
	if (fs_remove_index(fDevice, nameCopy.String()) != 0) {
		if (_NeedsHelper(-errno)) {
			_RunHelper("remove", nameCopy.String());
			return;
		}
		BString text(B_TRANSLATE("Could not remove the index: "));
		text << strerror(errno);
		_SetStatus(text.String());
		return;
	}
	_FillIndexes();
	_UpdateControls();
}


void
IndexesView::_Rebuild()
{
	const char* name = _SelectedName();
	status_t status = rebuild_index(fDevice, name != NULL ? name : "");
	if (_NeedsHelper(status)) {
		_RunHelper("rebuild", name);
		return;
	}
	if (status != B_OK) {
		BString text(B_TRANSLATE("Could not rebuild: "));
		text << strerror(-status);
		_SetStatus(text.String());
		return;
	}
	_FillIndexes();
}


const char*
IndexesView::_SelectedName() const
{
	BRow* row = fList->CurrentSelection();
	if (row == NULL)
		return NULL;
	return ((BStringField*)row->GetField(kNameColumn))->String();
}


bool
IndexesView::_NeedsHelper(status_t status) const
{
	return status == -EPERM || status == -EACCES;
}


void
IndexesView::_RunHelper(const char* command, const char* arg1,
	const char* arg2)
{
	BPath mountPoint;
	BVolume volume(fDevice);
	BDirectory root;
	BEntry rootEntry;
	if (volume.GetRootDirectory(&root) != B_OK
		|| root.GetEntry(&rootEntry) != B_OK
		|| rootEntry.GetPath(&mountPoint) != B_OK) {
		_SetStatus(B_TRANSLATE("Could not find the volume's mount point."));
		return;
	}

	HelperJob* job = new HelperJob;
	job->target = BMessenger(this);
	job->command = command;
	job->mountPoint = mountPoint.Path();
	job->hasArg1 = arg1 != NULL;
	job->hasArg2 = arg2 != NULL;
	job->arg1 = arg1;
	job->arg2 = arg2;

	fBusy = true;
	_UpdateControls();
	_SetStatus(B_TRANSLATE("Asking for administrative rights"
		B_UTF8_ELLIPSIS));

	// pkexec may wait on an authentication dialog: never in the looper.
	thread_id thread = spawn_thread(_HelperThread, "index helper",
		B_NORMAL_PRIORITY, job);
	if (thread < 0 || resume_thread(thread) != B_OK) {
		delete job;
		fBusy = false;
		_UpdateControls();
		_SetStatus(B_TRANSLATE("Could not start the helper."));
	}
}


/*static*/ status_t
IndexesView::_HelperThread(void* data)
{
	HelperJob* job = (HelperJob*)data;

	BPrivilegedProcess helper(kHelper);
	helper.AddArg(job->command.String());
	helper.AddArg(job->mountPoint.String());
	if (job->hasArg1)
		helper.AddArg(job->arg1.String());
	if (job->hasArg2)
		helper.AddArg(job->arg2.String());

	BString errorText;
	int exitCode = -1;
	helper.Run(NULL, 0, NULL, &errorText, &exitCode);

	BMessage done(kMsgHelperDone);
	done.AddInt32("exit", exitCode);
	int32 tag = errorText.FindLast("vos-index-helper: ");
	if (tag >= 0) {
		BString reason;
		errorText.CopyInto(reason, tag + 18, errorText.Length());
		reason.Trim();
		done.AddString("error", reason);
	}
	job->target.SendMessage(&done);
	delete job;
	return B_OK;
}


void
IndexesView::_HelperDone(BMessage* message)
{
	int32 exitCode = message->GetInt32("exit", -1);
	fBusy = false;
	_Refresh();

	if (exitCode == 0)
		return;
	if (exitCode == kHelperDismissed) {
		_SetStatus(B_TRANSLATE("Not changed."));
		return;
	}
	BString text(B_TRANSLATE("Not changed: "));
	text << message->GetString("error",
		B_TRANSLATE("not authorized."));
	_SetStatus(text.String());
}
