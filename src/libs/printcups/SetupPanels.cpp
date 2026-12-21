/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 *
 * SetupPanels: page-setup and print-setup windows shown in the calling
 * application's own process (no print_server).
 */

#include "SetupPanels.h"

#include <Bitmap.h>
#include <Box.h>
#include <Alert.h>
#include <Application.h>
#include <Button.h>
#include <Entry.h>
#include <FilePanel.h>
#include <FindDirectory.h>
#include <Catalog.h>
#include <LayoutBuilder.h>
#include <MenuField.h>
#include <MenuItem.h>
#include <Message.h>
#include <Path.h>
#include <PopUpMenu.h>
#include <Roster.h>
#include <Rect.h>
#include <String.h>
#include <StringView.h>
#include <TextControl.h>
#include <View.h>
#include <Window.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "CupsBridge.h"
#include "printcups.h"
#include "pr_server.h"


#undef B_TRANSLATION_CONTEXT
#define B_TRANSLATION_CONTEXT "PrintSetupPanels"


class PaperItem : public BMenuItem {
public:
	PaperItem(const char* label, const char* media, BRect paper, BRect printable)
		:
		BMenuItem(label, new BMessage(kMsgPaperSelected)),
		fMedia(media),
		fPaper(paper),
		fPrintable(printable)
	{
	}

	const char*		Media() const { return fMedia.String(); }
	BRect			Paper() const { return fPaper; }
	BRect			_Printable() const { return fPrintable; }

private:
	BString		fMedia;
	BRect		fPaper;
	BRect		fPrintable;
};


// The queue the panels describe: the one chosen in the settings, else the
// default.
static const char*
CurrentQueue(const BMessage* settings)
{
	const char* printer = NULL;
	if (settings != NULL
		&& settings->FindString(PSRV_FIELD_CURRENT_PRINTER, &printer) == B_OK
		&& printer != NULL) {
		return printer;
	}
	return "";
}


static status_t
LoadQueueInfo(const char* queue, printcups_queue_info* info)
{
	CupsBridge bridge;
	if (queue != NULL && queue[0] != '\0')
		return bridge.QueueInfo(queue, info);

	char name[256];
	if (bridge.DefaultQueue(name, sizeof(name)) != B_OK)
		return B_ERROR;
	return bridge.QueueInfo(name, info);
}


static BRect
PaperRectForMedia(const char* queue, const char* media, bool* ok)
{
	printcups_queue_info info;
	if (LoadQueueInfo(queue, &info) != B_OK) {
		*ok = false;
		return BRect(0, 0, 595, 841);
	}

	*ok = true;
	if (media == NULL)
		media = info.media;

	// Prefer the queue's geometry when media matches.
	if (strcmp(media, info.media) == 0) {
		return BRect(0, 0, info.paper_width - 1, info.paper_height - 1);
	}

	// Fallback table for common media.
	if (strcasecmp(media, "A4") == 0 || strncasecmp(media, "iso_a4", 6) == 0)
		return BRect(0, 0, 595, 841);
	if (strcasecmp(media, "Letter") == 0
		|| strncasecmp(media, "us_letter", 9) == 0)
		return BRect(0, 0, 612, 791);
	if (strcasecmp(media, "Legal") == 0
		|| strncasecmp(media, "us_legal", 8) == 0)
		return BRect(0, 0, 612, 1007);
	if (strcasecmp(media, "A3") == 0 || strncasecmp(media, "iso_a3", 6) == 0)
		return BRect(0, 0, 842, 1190);
	if (strcasecmp(media, "A5") == 0 || strncasecmp(media, "iso_a5", 6) == 0)
		return BRect(0, 0, 420, 595);

	return BRect(0, 0, info.paper_width - 1, info.paper_height - 1);
}


static BRect
PrintableRectFor(const char* queue, const BRect& paper, const char* media)
{
	printcups_queue_info info;
	if (LoadQueueInfo(queue, &info) != B_OK)
		return BRect(18, 18, paper.right - 18, paper.bottom - 18);

	return BRect(info.margin_left, info.margin_top,
		paper.right - info.margin_right, paper.bottom - info.margin_bottom);
}


// #pragma mark - PreviewView


// The application may put its current page in the settings, as an archived
// bitmap, to see where it lands on the paper: "preview_page" upright and
// "preview_page_rotated" turned a quarter, for a sheet of the other
// orientation.
static const char* kPreviewPage = "preview_page";
static const char* kPreviewPageRotated = "preview_page_rotated";


static BBitmap*
LoadPreviewBitmap(const BMessage* settings, const char* name)
{
	BMessage archive;
	if (settings == NULL || settings->FindMessage(name, &archive) != B_OK)
		return NULL;

	BBitmap* bitmap = new BBitmap(&archive);
	if (bitmap->InitCheck() != B_OK) {
		delete bitmap;
		return NULL;
	}
	return bitmap;
}


class PreviewView : public BView {
public:
	PreviewView()
		:
		BView("preview", B_WILL_DRAW | B_FRAME_EVENTS),
		fPaper(0, 0, 595, 841),
		fPrintable(18, 18, 577, 823),
		fPage(NULL),
		fPageRotated(NULL)
	{
		SetViewUIColor(B_PANEL_BACKGROUND_COLOR);
		SetExplicitMinSize(BSize(160, 160));
	}

	virtual ~PreviewView()
	{
		delete fPage;
		delete fPageRotated;
	}

	// Takes both bitmaps.
	void SetPage(BBitmap* page, BBitmap* rotated)
	{
		delete fPage;
		delete fPageRotated;
		fPage = page;
		fPageRotated = rotated;
		Invalidate();
	}

	void SetPaper(BRect paper, BRect printable)
	{
		fPaper = paper;
		fPrintable = printable;
		Invalidate();
	}

	virtual void FrameResized(float width, float height)
	{
		Invalidate();
	}

	virtual void Draw(BRect updateRect)
	{
		BRect bounds = Bounds().InsetByCopy(8, 8);
		if (fPaper.Width() <= 0 || fPaper.Height() <= 0)
			return;

		float scale = bounds.Width() / fPaper.Width();
		if (bounds.Height() / fPaper.Height() < scale)
			scale = bounds.Height() / fPaper.Height();

		BRect page(0, 0, fPaper.Width() * scale, fPaper.Height() * scale);
		page.OffsetTo(bounds.left + (bounds.Width() - page.Width()) / 2,
			bounds.top + (bounds.Height() - page.Height()) / 2);

		SetHighColor(255, 255, 255);
		FillRect(page);
		SetHighColor(0, 0, 0);
		StrokeRect(page);

		BRect printable(page.left + fPrintable.left * scale,
			page.top + fPrintable.top * scale,
			page.left + fPrintable.right * scale,
			page.top + fPrintable.bottom * scale);

		// The page as it will be printed: as large as it fits the printable
		// area, turned if it is wider than tall on a sheet that is not.
		if (fPage != NULL) {
			BBitmap* bitmap = fPage;
			bool areaLandscape = printable.Width() > printable.Height();
			BRect size = fPage->Bounds();
			if ((size.Width() > size.Height()) != areaLandscape
				&& fPageRotated != NULL) {
				bitmap = fPageRotated;
			}

			BRect source = bitmap->Bounds();
			float width = source.Width() + 1;
			float height = source.Height() + 1;
			float areaWidth = printable.Width() + 1;
			float areaHeight = printable.Height() + 1;
			float fit = areaWidth / width;
			if (areaHeight / height < fit)
				fit = areaHeight / height;

			BRect target(0, 0, width * fit - 1, height * fit - 1);
			target.OffsetTo(
				printable.left + floorf((areaWidth - width * fit) / 2),
				printable.top + floorf((areaHeight - height * fit) / 2));
			DrawBitmap(bitmap, source, target, B_FILTER_BITMAP_BILINEAR);
		}

		SetHighColor(128, 128, 255);
		StrokeRect(printable);
	}

private:
	BRect		fPaper;
	BRect		fPrintable;
	BBitmap*	fPage;
	BBitmap*	fPageRotated;
};


// #pragma mark - PageSetupWindow


PageSetupWindow::PageSetupWindow(BMessage* settings, bool* canceled,
	sem_id done)
	:
	BWindow(BRect(0, 0, 100, 100), B_TRANSLATE("Page setup"),
		B_TITLED_WINDOW_LOOK, B_MODAL_APP_WINDOW_FEEL,
		B_NOT_RESIZABLE | B_NOT_ZOOMABLE | B_NOT_MINIMIZABLE
			| B_AUTO_UPDATE_SIZE_LIMITS | B_CLOSE_ON_ESCAPE),
	fSettings(settings),
	fCanceled(canceled),
	fDone(done),
	fFinished(false),
	fOrientation(0),
	fPaperMenu(NULL),
	fOrientationMenu(NULL),
	fPreview(NULL)
{
	*fCanceled = true;

	const char* media = NULL;
	if (settings != NULL) {
		settings->FindString("media", &media);
		settings->FindInt32(PSRV_FIELD_ORIENTATION, &fOrientation);
	}

	fPaperMenu = new BPopUpMenu("paper");
	static const char* kMediaNames[] = {
		"A4", "Letter", "Legal", "A3", "A5", NULL
	};
	for (int32 i = 0; kMediaNames[i] != NULL; i++) {
		bool ok = false;
		BRect paper = PaperRectForMedia(CurrentQueue(settings),
			kMediaNames[i], &ok);
		PaperItem* item = new PaperItem(kMediaNames[i], kMediaNames[i], paper,
			PrintableRectFor(CurrentQueue(settings), paper, kMediaNames[i]));
		fPaperMenu->AddItem(item);
		if (media != NULL && strcasecmp(media, kMediaNames[i]) == 0)
			item->SetMarked(true);
	}
	if (fPaperMenu->FindMarked() == NULL)
		fPaperMenu->ItemAt(0)->SetMarked(true);

	fOrientationMenu = new BPopUpMenu("orientation");
	fOrientationMenu->AddItem(new BMenuItem(B_TRANSLATE("Portrait"),
		new BMessage(kMsgOrientationChanged)));
	fOrientationMenu->AddItem(new BMenuItem(B_TRANSLATE("Landscape"),
		new BMessage(kMsgOrientationChanged)));
	fOrientationMenu->ItemAt(fOrientation == 1 ? 1 : 0)->SetMarked(true);

	BMenuField* paperField = new BMenuField("paperField",
		B_TRANSLATE("Paper size:"), fPaperMenu);
	BMenuField* orientField = new BMenuField("orientField",
		B_TRANSLATE("Orientation:"), fOrientationMenu);

	fPreview = new PreviewView();
	fPreview->SetPage(LoadPreviewBitmap(settings, kPreviewPage),
		LoadPreviewBitmap(settings, kPreviewPageRotated));
	BBox* box = new BBox("previewBox");
	box->SetLabel(B_TRANSLATE("Preview"));
	BLayoutBuilder::Group<>(box, B_VERTICAL)
		.SetInsets(B_USE_SMALL_SPACING, B_USE_BIG_SPACING,
			B_USE_SMALL_SPACING, B_USE_SMALL_SPACING)
		.Add(fPreview);

	BButton* okButton = new BButton("ok", B_TRANSLATE("OK"),
		new BMessage(kMsgPageSetupOk));
	BButton* cancelButton = new BButton("cancel", B_TRANSLATE("Cancel"),
		new BMessage(kMsgPageSetupCancel));

	BLayoutBuilder::Group<>(this, B_VERTICAL)
		.SetInsets(B_USE_WINDOW_SPACING)
		.AddGroup(B_HORIZONTAL)
			.AddGrid()
				.AddMenuField(paperField, 0, 0)
				.AddMenuField(orientField, 0, 1)
				.AddGlue(0, 2)
			.End()
			.Add(box)
		.End()
		.AddGroup(B_HORIZONTAL)
			.AddGlue()
			.Add(cancelButton)
			.Add(okButton)
		.End();

	okButton->MakeDefault(true);
	fPaperMenu->SetTargetForItems(this);
	fOrientationMenu->SetTargetForItems(this);

	_UpdateSettings();
	_UpdatePreview();
	CenterOnScreen();
}


void
PageSetupWindow::MessageReceived(BMessage* message)
{
	switch (message->what) {
		case kMsgOrientationChanged:
			fOrientation = fOrientationMenu->IndexOf(
				fOrientationMenu->FindMarked()) == 1 ? 1 : 0;
			// fall through
		case kMsgPaperSelected:
			_UpdateSettings();
			_UpdatePreview();
			break;

		case kMsgPageSetupOk:
			_UpdateSettings();
			_Finish(false);
			break;

		case kMsgPageSetupCancel:
			_Finish(true);
			break;

		default:
			BWindow::MessageReceived(message);
			break;
	}
}


bool
PageSetupWindow::QuitRequested()
{
	// Closing the window or Escape is a cancel.
	_Release(true);
	return true;
}


void
PageSetupWindow::_Finish(bool canceled)
{
	_Release(canceled);
	Quit();
}


void
PageSetupWindow::_Release(bool canceled)
{
	if (fFinished)
		return;

	fFinished = true;
	*fCanceled = canceled;
	if (fDone >= 0) {
		sem_id id = fDone;
		fDone = -1;
		release_sem(id);
	}
}


void
PageSetupWindow::_UpdateSettings()
{
	if (fSettings == NULL)
		return;

	PaperItem* item = dynamic_cast<PaperItem*>(fPaperMenu->FindMarked());
	if (item != NULL) {
		BRect paper = item->Paper();
		if (fOrientation == 1)
			paper = BRect(0, 0, paper.Height(), paper.Width());

		fSettings->RemoveName(PSRV_FIELD_PAPER_RECT);
		fSettings->AddRect(PSRV_FIELD_PAPER_RECT, paper);
		fSettings->RemoveName(PSRV_FIELD_PRINTABLE_RECT);
		fSettings->AddRect(PSRV_FIELD_PRINTABLE_RECT,
			PrintableRectFor(CurrentQueue(fSettings), paper, item->Media()));
		fSettings->RemoveName("media");
		fSettings->AddString("media", item->Media());
	}

	fSettings->RemoveName(PSRV_FIELD_ORIENTATION);
	fSettings->AddInt32(PSRV_FIELD_ORIENTATION, fOrientation);
}


void
PageSetupWindow::_UpdatePreview()
{
	BRect paper(0, 0, 595, 841);
	BRect printable(18, 18, 577, 823);
	if (fSettings != NULL) {
		fSettings->FindRect(PSRV_FIELD_PAPER_RECT, &paper);
		fSettings->FindRect(PSRV_FIELD_PRINTABLE_RECT, &printable);
	}
	fPreview->SetPaper(paper, printable);
}


// #pragma mark - JobSetupWindow


JobSetupWindow::JobSetupWindow(BMessage* settings, bool* canceled,
	sem_id done)
	:
	BWindow(BRect(0, 0, 380, 100), B_TRANSLATE("Print"),
		B_TITLED_WINDOW_LOOK, B_MODAL_APP_WINDOW_FEEL,
		B_NOT_RESIZABLE | B_NOT_ZOOMABLE | B_NOT_MINIMIZABLE
			| B_AUTO_UPDATE_SIZE_LIMITS | B_CLOSE_ON_ESCAPE),
	fSettings(settings),
	fCanceled(canceled),
	fDone(done),
	fFinished(false),
	fPrinterMenu(NULL),
	fSaveField(NULL),
	fChooseButton(NULL),
	fSavePanel(NULL),
	fCopiesField(NULL),
	fFirstField(NULL),
	fLastField(NULL)
{
	*fCanceled = true;

	const char* printer = NULL;
	int32 copies = 1;
	int32 first = 1;
	int32 last = INT32_MAX;
	if (settings != NULL) {
		settings->FindString(PSRV_FIELD_CURRENT_PRINTER, &printer);
		settings->FindInt32(PSRV_FIELD_COPIES, &copies);
		settings->FindInt32(PSRV_FIELD_FIRST_PAGE, &first);
		settings->FindInt32(PSRV_FIELD_LAST_PAGE, &last);
	}

	// One entry per queue, the current one marked. Without any queue the
	// menu stays empty and the dialog falls back to the default.
	fPrinterMenu = new BPopUpMenu("printer");
	{
		CupsBridge bridge;
		const int32 kMaxQueues = 64;
		printcups_queue_info* queues = new printcups_queue_info[kMaxQueues];
		int count = (int)bridge.ListQueues(queues, kMaxQueues);

		char defaultName[256];
		defaultName[0] = '\0';
		if (printer == NULL || printer[0] == '\0')
			bridge.DefaultQueue(defaultName, sizeof(defaultName));
		const char* current = (printer != NULL && printer[0] != '\0')
			? printer : defaultName;

		for (int i = 0; i < count; i++) {
			BMessage* itemMessage = new BMessage(kMsgJobSetupPrinter);
			itemMessage->AddBool("pdf",
				strncasecmp(queues[i].uri, "cups-pdf:", 9) == 0);
			BMenuItem* item = new BMenuItem(queues[i].name, itemMessage);
			fPrinterMenu->AddItem(item);
			if (strcmp(queues[i].name, current) == 0)
				item->SetMarked(true);
		}
		delete[] queues;
		if (fPrinterMenu->CountItems() > 0 && fPrinterMenu->FindMarked() == NULL)
			fPrinterMenu->ItemAt(0)->SetMarked(true);
		fPrinterMenu->SetTargetForItems(this);
	}
	BMenuField* printerField = new BMenuField("printerField",
		B_TRANSLATE("Printer:"), fPrinterMenu);
	if (fPrinterMenu->CountItems() == 0)
		printerField->SetEnabled(false);

	BString text;
	text << (copies > 0 ? copies : 1);
	fCopiesField = new BTextControl("copies", B_TRANSLATE("Copies:"),
		text.String(), NULL);

	text = "";
	text << (first > 0 ? first : 1);
	fFirstField = new BTextControl("first", B_TRANSLATE("First page:"),
		text.String(), NULL);

	// Empty means through the last page.
	text = "";
	if (last > 0 && last < INT32_MAX)
		text << last;
	fLastField = new BTextControl("last", B_TRANSLATE("Last page:"),
		text.String(), NULL);
	fLastField->SetToolTip(B_TRANSLATE("Leave empty to print to the end."));

	// Where the PDF goes when the chosen printer is the virtual PDF one;
	// otherwise cups-pdf drops it in ~/PDF under a name the user never sees.
	fSaveField = new BTextControl("save", B_TRANSLATE("Save as:"),
		_DefaultSavePath().String(), NULL);
	// Without a minimum the box shrinks to a few characters and the path is
	// cut off, so the user cannot tell where the PDF will end up.
	fSaveField->SetExplicitMinSize(BSize(380, B_SIZE_UNSET));
	fSaveField->SetToolTip(fSaveField->Text());
	fChooseButton = new BButton("choose", B_TRANSLATE("Choose" B_UTF8_ELLIPSIS),
		new BMessage(kMsgJobSetupChoose));

	BButton* okButton = new BButton("ok", B_TRANSLATE("Print"),
		new BMessage(kMsgJobSetupOk));
	BButton* cancelButton = new BButton("cancel", B_TRANSLATE("Cancel"),
		new BMessage(kMsgJobSetupCancel));

	BLayoutBuilder::Group<>(this, B_VERTICAL)
		.SetInsets(B_USE_WINDOW_SPACING)
		.AddGrid()
			.AddMenuField(printerField, 0, 0)
			.AddTextControl(fCopiesField, 0, 1)
			.AddTextControl(fFirstField, 0, 2)
			.AddTextControl(fLastField, 0, 3)
			.AddTextControl(fSaveField, 0, 4)
			.Add(fChooseButton, 2, 4)
		.End()
		.AddGroup(B_HORIZONTAL)
			.AddGlue()
			.Add(cancelButton)
			.Add(okButton)
		.End();

	okButton->MakeDefault(true);
	_UpdateSaveControls();
	CenterOnScreen();
}


JobSetupWindow::~JobSetupWindow()
{
	delete fSavePanel;
}


bool
JobSetupWindow::_PdfPrinterSelected() const
{
	BMenuItem* item = fPrinterMenu->FindMarked();
	bool pdf = false;
	if (item != NULL && item->Message() != NULL)
		item->Message()->FindBool("pdf", &pdf);
	return pdf;
}


void
JobSetupWindow::_UpdateSaveControls()
{
	bool pdf = _PdfPrinterSelected();
	fSaveField->SetEnabled(pdf);
	fChooseButton->SetEnabled(pdf);
}


BString
JobSetupWindow::_DefaultSavePath() const
{
	BString name("Untitled");
	app_info info;
	if (be_app != NULL && be_app->GetAppInfo(&info) == B_OK
		&& info.ref.name != NULL) {
		name = info.ref.name;
	}

	BPath home;
	if (find_directory(B_USER_DIRECTORY, &home) != B_OK)
		return BString(name) << ".pdf";

	BString path(home.Path());
	path << "/" << name << ".pdf";
	return path;
}


void
JobSetupWindow::_ChooseFile()
{
	if (fSavePanel == NULL) {
		BMessenger target(this);
		fSavePanel = new BFilePanel(B_SAVE_PANEL, &target, NULL, B_FILE_NODE,
			false, NULL, NULL, true);
	}

	BPath current(fSaveField->Text());
	BPath parent;
	if (current.InitCheck() == B_OK && current.GetParent(&parent) == B_OK) {
		BEntry directory(parent.Path());
		entry_ref ref;
		if (directory.GetRef(&ref) == B_OK)
			fSavePanel->SetPanelDirectory(&ref);
	}
	fSavePanel->SetSaveText(current.Leaf() != NULL
		? current.Leaf() : "Untitled.pdf");
	fSavePanel->Show();
}


void
JobSetupWindow::MessageReceived(BMessage* message)
{
	switch (message->what) {
		case kMsgJobSetupPrinter:
			_UpdateSaveControls();
			break;

		case kMsgJobSetupChoose:
			_ChooseFile();
			break;

		case B_SAVE_REQUESTED:
		{
			entry_ref directory;
			const char* name = NULL;
			if (message->FindRef("directory", &directory) == B_OK
				&& message->FindString("name", &name) == B_OK
				&& name != NULL) {
				BPath path(&directory);
				if (path.Append(name) == B_OK) {
					fSaveField->SetText(path.Path());
					fSaveField->SetToolTip(path.Path());
				}
			}
			break;
		}

		case kMsgJobSetupOk:
			// Printing to PDF needs a destination; ask for one rather than
			// writing somewhere the user did not pick.
			if (_PdfPrinterSelected() && fSaveField->Text()[0] == '\0') {
				_ChooseFile();
				break;
			}
			_UpdateSettings();
			_Finish(false);
			break;

		case kMsgJobSetupCancel:
			_Finish(true);
			break;

		default:
			BWindow::MessageReceived(message);
			break;
	}
}


bool
JobSetupWindow::QuitRequested()
{
	// Closing the window or Escape is a cancel.
	_Release(true);
	return true;
}


void
JobSetupWindow::_Finish(bool canceled)
{
	_Release(canceled);
	Quit();
}


void
JobSetupWindow::_Release(bool canceled)
{
	if (fFinished)
		return;

	fFinished = true;
	*fCanceled = canceled;
	if (fDone >= 0) {
		sem_id id = fDone;
		fDone = -1;
		release_sem(id);
	}
}


void
JobSetupWindow::_UpdateSettings()
{
	if (fSettings == NULL)
		return;

	// A different printer brings its own paper, margins, resolution and
	// media, so refresh those from it. The page setup choice for the old
	// printer is replaced on purpose: its paper may not exist on the new one.
	BMenuItem* chosen = fPrinterMenu->FindMarked();
	if (chosen != NULL) {
		const char* previous = CurrentQueue(fSettings);
		if (strcmp(previous, chosen->Label()) != 0) {
			fSettings->RemoveName(PSRV_FIELD_CURRENT_PRINTER);
			fSettings->AddString(PSRV_FIELD_CURRENT_PRINTER, chosen->Label());
			printcups_default_settings(fSettings);
		}
	}

	fSettings->RemoveName(PRINTCUPS_FIELD_SAVE_PATH);
	if (_PdfPrinterSelected()) {
		BString path(fSaveField->Text());
		path.Trim();
		if (!path.IsEmpty()) {
			if (path.Length() < 4
				|| path.IFindLast(".pdf") != path.Length() - 4)
				path << ".pdf";
			fSettings->AddString(PRINTCUPS_FIELD_SAVE_PATH, path.String());
		}
	}

	int32 copies = atoi(fCopiesField->Text());
	int32 first = atoi(fFirstField->Text());
	int32 last = fLastField->Text()[0] != '\0'
		? atoi(fLastField->Text()) : INT32_MAX;
	if (copies < 1)
		copies = 1;
	if (first < 1)
		first = 1;
	if (last < first)
		last = first;

	fSettings->RemoveName(PSRV_FIELD_COPIES);
	fSettings->AddInt32(PSRV_FIELD_COPIES, copies);
	fSettings->RemoveName(PSRV_FIELD_FIRST_PAGE);
	fSettings->AddInt32(PSRV_FIELD_FIRST_PAGE, first);
	fSettings->RemoveName(PSRV_FIELD_LAST_PAGE);
	fSettings->AddInt32(PSRV_FIELD_LAST_PAGE, last);
}
