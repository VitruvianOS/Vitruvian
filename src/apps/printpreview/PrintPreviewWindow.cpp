/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */


#include "PrintPreviewWindow.h"

#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <Alert.h>
#include <Button.h>
#include <Catalog.h>
#include <LayoutBuilder.h>
#include <Picture.h>
#include <ScrollBar.h>
#include <ScrollView.h>
#include <StringView.h>
#include <View.h>

#include "pr_server.h"
#include "printcups.h"

#undef B_TRANSLATION_CONTEXT
#define B_TRANSLATION_CONTEXT "PrintPreview"


static const uint32 kMsgPrevious = 'prev';
static const uint32 kMsgNext = 'next';
static const uint32 kMsgZoomIn = 'zmin';
static const uint32 kMsgZoomOut = 'zmou';
static const uint32 kMsgFit = 'zfit';
static const uint32 kMsgPrint = 'prnt';

static const float kMinZoom = 0.25f;
static const float kMaxZoom = 4.0f;
static const float kBorder = 12;


// The sheet of paper with the page's pictures drawn on it.
class PageView : public BView {
public:
	PageView(const SpoolFile* spool)
		:
		BView("page", B_WILL_DRAW | B_FRAME_EVENTS),
		fSpool(spool),
		fPage(0),
		fZoom(1.0f)
	{
		SetViewColor(B_TRANSPARENT_COLOR);
		SetLowColor(128, 128, 128);
		_Resize();
	}

	void SetPage(int32 page)
	{
		fPage = page;
		Invalidate();
	}

	void SetZoom(float zoom)
	{
		fZoom = zoom;
		_Resize();
		Invalidate();
	}

	float Zoom() const
	{
		return fZoom;
	}

	virtual void Draw(BRect updateRect)
	{
		FillRect(updateRect, B_SOLID_LOW);

		BRect paper = _Sheet();
		SetHighColor(0, 0, 0, 80);
		SetDrawingMode(B_OP_ALPHA);
		FillRect(paper.OffsetByCopy(3, 3));
		SetDrawingMode(B_OP_COPY);
		SetHighColor(255, 255, 255);
		FillRect(paper);
		SetHighColor(0, 0, 0);
		StrokeRect(paper);

		const SpoolPage* page = fSpool->PageAt(fPage);
		if (page == NULL)
			return;

		BRect printable = fSpool->PrintableRect();
		BPoint origin = paper.LeftTop()
			+ BPoint(printable.left * fZoom, printable.top * fZoom);

		ConstrainClippingRegion(NULL);
		for (int32 i = 0; i < page->pictures.CountItems(); i++) {
			const SpoolPicture* item
				= static_cast<const SpoolPicture*>(page->pictures.ItemAt(i));
			PushState();
			SetOrigin(origin);
			SetScale(fZoom);
			DrawPicture(item->picture, item->where);
			PopState();
		}
	}

private:
	BRect _Sheet() const
	{
		BRect paper = fSpool->PaperRect();
		return BRect(kBorder, kBorder,
			kBorder + (paper.Width() + 1) * fZoom - 1,
			kBorder + (paper.Height() + 1) * fZoom - 1);
	}

	void _Resize()
	{
		BRect sheet = _Sheet();
		ResizeTo(sheet.right + kBorder + 3, sheet.bottom + kBorder + 3);
	}

	const SpoolFile*	fSpool;
	int32				fPage;
	float				fZoom;
};


PrintPreviewWindow::PrintPreviewWindow(BRect frame, const char* spoolPath,
	int32 index)
	:
	BWindow(frame, B_TRANSLATE("PrintPreview"), B_TITLED_WINDOW,
		B_AUTO_UPDATE_SIZE_LIMITS),
	fPath(spoolPath),
	fPage(0),
	fFit(true),
	fPageView(NULL),
	fScroll(NULL)
{
	if (index > 0)
		MoveBy(index * 24, index * 24);

	fStatus = fSpool.Load(spoolPath);
	if (fStatus != B_OK)
		return;

	fPageView = new PageView(&fSpool);
	fScroll = new BScrollView("scroll", fPageView, 0, true, true);

	fPrevious = new BButton("previous", B_TRANSLATE("Previous"),
		new BMessage(kMsgPrevious));
	fNext = new BButton("next", B_TRANSLATE("Next"), new BMessage(kMsgNext));
	fPageLabel = new BStringView("label", "");

	BLayoutBuilder::Group<>(this, B_VERTICAL, B_USE_SMALL_SPACING)
		.SetInsets(B_USE_WINDOW_SPACING)
		.AddGroup(B_HORIZONTAL, B_USE_SMALL_SPACING)
			.Add(fPrevious)
			.Add(fPageLabel)
			.Add(fNext)
			.AddGlue()
			.Add(new BButton("zoomout", B_TRANSLATE("Zoom out"),
				new BMessage(kMsgZoomOut)))
			.Add(new BButton("fit", B_TRANSLATE("Fit"),
				new BMessage(kMsgFit)))
			.Add(new BButton("zoomin", B_TRANSLATE("Zoom in"),
				new BMessage(kMsgZoomIn)))
			.AddGlue()
			.Add(new BButton("print", B_TRANSLATE("Print" B_UTF8_ELLIPSIS),
				new BMessage(kMsgPrint)))
		.End()
		.Add(fScroll);

	fScroll->SetExplicitMinSize(BSize(240, 240));
	_ShowPage(0);
	_Fit();
}


PrintPreviewWindow::~PrintPreviewWindow()
{
	if (fPath.Length() > 0)
		unlink(fPath.String());
}


void
PrintPreviewWindow::_ShowPage(int32 page)
{
	int32 count = fSpool.CountPages();
	if (page < 0)
		page = 0;
	if (page >= count)
		page = count - 1;
	fPage = page;
	fPageView->SetPage(page);

	char label[64];
	snprintf(label, sizeof(label), B_TRANSLATE("Page %d of %d"), (int)page + 1,
		(int)count);
	fPageLabel->SetText(label);
	fPrevious->SetEnabled(page > 0);
	fNext->SetEnabled(page < count - 1);
}


void
PrintPreviewWindow::_SetZoom(float zoom)
{
	if (zoom < kMinZoom)
		zoom = kMinZoom;
	if (zoom > kMaxZoom)
		zoom = kMaxZoom;
	fPageView->SetZoom(zoom);
	_UpdateScrollBars();
}


void
PrintPreviewWindow::_UpdateScrollBars()
{
	BRect view = fScroll->Bounds();
	BRect page = fPageView->Bounds();
	float visibleWidth = view.Width() - B_V_SCROLL_BAR_WIDTH;
	float visibleHeight = view.Height() - B_H_SCROLL_BAR_HEIGHT;
	float maxX = max_c(0, page.Width() - visibleWidth);
	float maxY = max_c(0, page.Height() - visibleHeight);
	BScrollBar* horizontal = fScroll->ScrollBar(B_HORIZONTAL);
	BScrollBar* vertical = fScroll->ScrollBar(B_VERTICAL);
	horizontal->SetRange(0, maxX);
	horizontal->SetProportion(page.Width() > 0
		? min_c(1, visibleWidth / page.Width()) : 1);
	vertical->SetRange(0, maxY);
	vertical->SetProportion(page.Height() > 0
		? min_c(1, visibleHeight / page.Height()) : 1);
}


void
PrintPreviewWindow::_Fit()
{
	fFit = true;
	BRect view = fScroll->Bounds();
	BRect paper = fSpool.PaperRect();
	float width = view.Width() - B_V_SCROLL_BAR_WIDTH - 2 * kBorder - 6;
	float height = view.Height() - B_H_SCROLL_BAR_HEIGHT - 2 * kBorder - 6;
	if (width < 1 || height < 1)
		return;
	float zoom = width / (paper.Width() + 1);
	float zoomHeight = height / (paper.Height() + 1);
	if (zoomHeight < zoom)
		zoom = zoomHeight;
	_SetZoom(zoom);
}


void
PrintPreviewWindow::FrameResized(float width, float height)
{
	BWindow::FrameResized(width, height);
	if (fPageView == NULL)
		return;
	if (fFit)
		_Fit();
	else
		_UpdateScrollBars();
}


void
PrintPreviewWindow::_Print()
{
	BMessage settings(fSpool.Settings());
	settings.RemoveName(PRINTCUPS_FIELD_NO_PREVIEW);
	settings.AddBool(PRINTCUPS_FIELD_NO_PREVIEW, true);
	// The sheet came from the preview queue; the panel picks a real one.
	settings.RemoveName(PSRV_FIELD_CURRENT_PRINTER);
	settings.RemoveName("printer_name");
	settings.RemoveName(PSRV_FIELD_FIRST_PAGE);
	settings.RemoveName(PSRV_FIELD_LAST_PAGE);
	settings.AddInt32(PSRV_FIELD_FIRST_PAGE, 1);
	settings.AddInt32(PSRV_FIELD_LAST_PAGE, fSpool.CountPages());

	bool canceled = false;
	status_t status = printcups_job_setup(&settings, &canceled);
	if (status != B_OK || canceled)
		return;

	const char* printer = NULL;
	if (settings.FindString(PSRV_FIELD_CURRENT_PRINTER, &printer) != B_OK
		|| printer == NULL || printer[0] == '\0'
		|| strcmp(printer, PRINTCUPS_PREVIEW_QUEUE) == 0) {
		(new BAlert(B_TRANSLATE("PrintPreview"),
			B_TRANSLATE("No printer is configured."), B_TRANSLATE("OK")))
			->Go();
		return;
	}

	int32 jobId = -1;
	status = printcups_submit_spool(fPath.String(), &settings,
		B_TRANSLATE("Print preview"), &jobId);
	if (status != B_OK) {
		(new BAlert(B_TRANSLATE("PrintPreview"),
			B_TRANSLATE("Could not submit the print job."),
			B_TRANSLATE("OK")))->Go();
	}
}


void
PrintPreviewWindow::MessageReceived(BMessage* message)
{
	switch (message->what) {
		case kMsgPrevious:
			_ShowPage(fPage - 1);
			break;
		case kMsgNext:
			_ShowPage(fPage + 1);
			break;
		case kMsgZoomIn:
			fFit = false;
			_SetZoom(fPageView->Zoom() * 1.25f);
			break;
		case kMsgZoomOut:
			fFit = false;
			_SetZoom(fPageView->Zoom() / 1.25f);
			break;
		case kMsgFit:
			_Fit();
			break;
		case kMsgPrint:
			_Print();
			break;
		default:
			BWindow::MessageReceived(message);
			break;
	}
}


bool
PrintPreviewWindow::QuitRequested()
{
	return true;
}
