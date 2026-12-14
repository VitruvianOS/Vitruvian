/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the LGPL License.
 */


#include "HistoryStore.h"
#include "NetPlusApp.h"
#include "NetPlusMessages.h"
#include "SuggestPopup.h"
#include "ToolbarIcons.h"
#include "UrlBarView.h"
#include "UrlInput.h"

#include <Catalog.h>
#include <Bitmap.h>
#include <Clipboard.h>
#include <ControlLook.h>
#include <IconUtils.h>
#include <InterfaceDefs.h>
#include <LayoutBuilder.h>
#include <MenuItem.h>
#include <Message.h>
#include <Messenger.h>
#include <PopUpMenu.h>
#include <Size.h>
#include <String.h>
#include <TextView.h>
#include <WebBookmarks.h>
#include <Window.h>

#include <algorithm>
#include <ctype.h>
#include <math.h>
#include <vector>


#undef B_TRANSLATION_CONTEXT
#define B_TRANSLATION_CONTEXT "UrlBarView"


static const float kIconInset = 20.0f;
static const float kPi = 3.14159265f;


static BBitmap*
_LoadIcon(const uint8* hvif, size_t size)
{
	BSize iconSize = be_control_look->ComposeIconSize(16);
	BBitmap* bitmap = new BBitmap(BRect(BPoint(0, 0), iconSize),
		B_BITMAP_NO_SERVER_LINK, B_RGBA32);
	if (bitmap == NULL)
		return NULL;
	if (bitmap->InitCheck() != B_OK
		|| BIconUtils::GetVectorIcon(hvif, size, bitmap) != B_OK) {
		delete bitmap;
		return NULL;
	}
	return bitmap;
}


// Per-channel linear mix between two colours.
static rgb_color
_Blend(rgb_color from, rgb_color to, float amount)
{
	rgb_color color;
	color.red = (uint8)(from.red + (to.red - from.red) * amount);
	color.green = (uint8)(from.green + (to.green - from.green) * amount);
	color.blue = (uint8)(from.blue + (to.blue - from.blue) * amount);
	color.alpha = 255;
	return color;
}


static std::string
_Lower(const char* text)
{
	std::string lowered;
	if (text == NULL)
		return lowered;
	for (const char* c = text; *c != '\0'; c++)
		lowered += (char)tolower((unsigned char)*c);
	return lowered;
}


/*!	Single-line field: swallow Enter and the arrows the popup
	consumes, report every text mutation to the owner so the
	suggestion list tracks the typing.
*/
class UrlTextView : public BTextView {
public:
								UrlTextView(BRect frame, UrlBarView* owner);

	virtual	void				KeyDown(const char* bytes, int32 numBytes);
	virtual	void				MouseDown(BPoint where);
	virtual	void				MakeFocus(bool focused = true);
	virtual	void				FrameResized(float width, float height);

protected:
	virtual	void				InsertText(const char* text, int32 length,
									int32 offset, const text_run_array* runs);
	virtual	void				DeleteText(int32 fromOffset, int32 toOffset);

private:
			UrlBarView*			fOwner;
};


UrlTextView::UrlTextView(BRect frame, UrlBarView* owner)
	:
	BTextView(frame, "url text", B_FOLLOW_ALL, B_WILL_DRAW | B_NAVIGABLE),
	fOwner(owner)
{
	SetWordWrap(false);
	SetViewColor(ui_color(B_DOCUMENT_BACKGROUND_COLOR));
	SetLowColor(ViewColor());
}


void
UrlTextView::FrameResized(float width, float height)
{
	BTextView::FrameResized(width, height);

	// Center the line vertically, in line with the toolbar icons.
	const float pad = std::max(0.0f, floorf((height + 1 - LineHeight(0)) / 2));
	SetInsets(0, pad, 0, pad);
}


void
UrlTextView::MouseDown(BPoint where)
{
	// Right click: the paste-and-go menu, no BTextView menu on top.
	int32 buttons = 0;
	if (Window()->CurrentMessage() != NULL)
		Window()->CurrentMessage()->FindInt32("buttons", &buttons);
	if (buttons == B_SECONDARY_MOUSE_BUTTON) {
		fOwner->_ShowEditContextMenu(where);
		return;
	}

	// The click that focuses the field selects the whole URL.
	if (!IsFocus()) {
		MakeFocus(true);
		SelectAll();
		return;
	}
	BTextView::MouseDown(where);
}


void
UrlTextView::MakeFocus(bool focused)
{
	BTextView::MakeFocus(focused);

	// Every focus change lands here: the bar's text presentation and
	// its focus ring follow the caret.
	if (focused)
		fOwner->_ApplyEditFormat();
	else {
		fOwner->_HideSuggestions();
		fOwner->_ApplyDisplayFormat();
	}
	fOwner->Invalidate();
}


void
UrlTextView::KeyDown(const char* bytes, int32 numBytes)
{
	if (numBytes == 1) {
		switch (bytes[0]) {
			case B_UP_ARROW:
				fOwner->_MoveSelection(-1);
				return;

			case B_DOWN_ARROW:
				fOwner->_MoveSelection(1);
				return;

			case B_TAB:
				// Cycle the rows while the popup is open.
				if (fOwner->fPopup == NULL || fOwner->fPopup->IsHidden())
					break;
				fOwner->_MoveSelection(
					(modifiers() & B_SHIFT_KEY) != 0 ? -1 : 1);
				return;

			case B_ENTER:
				if (fOwner->fSelection >= 0)
					fOwner->_AcceptSuggestion(fOwner->fSelection);
				else
					fOwner->_Submit();
				return;

			case B_DELETE:
			{
				// Shift+Delete drops the highlighted history row.
				if ((modifiers() & B_SHIFT_KEY) == 0
					|| fOwner->fSelection < 0) {
					break;
				}
				const SuggestMatch& match
					= fOwner->fModel.MatchAt(fOwner->fSelection);
				if (match.kind != kSuggestHistory)
					break;
				BMessage message(MSG_HISTORY_REMOVE);
				message.AddString("url", match.text.c_str());
				Window()->PostMessage(&message);
				fOwner->_TextChanged();
				return;
			}

			case B_ESCAPE:
				fOwner->_EscapePressed();
				return;
		}
	}
	BTextView::KeyDown(bytes, numBytes);
}


void
UrlTextView::InsertText(const char* text, int32 length, int32 offset,
	const text_run_array* runs)
{
	BTextView::InsertText(text, length, offset, runs);
	fOwner->_TextChanged();
}


void
UrlTextView::DeleteText(int32 fromOffset, int32 toOffset)
{
	BTextView::DeleteText(fromOffset, toOffset);

	// Backspace over the inline completion: the completion stays
	// dead for the remaining input.
	if (fOwner->fInlineActive) {
		fOwner->fInlineLatched = Text();
		fOwner->fInlineActive = false;
	}
	fOwner->_TextChanged();
}


//#pragma mark -


UrlBarView::UrlBarView(BRect frame)
	:
	BView(frame, "url bar", B_FOLLOW_LEFT_RIGHT | B_FOLLOW_TOP,
		B_WILL_DRAW),
	fTextView(NULL),
	fPopup(NULL),
	fHistory(NULL),
	fBookmarks(NULL),
	fPageIcon(NULL),
	fSelection(-1),
	fSecurity(0),
	fBlockNotify(false),
	fBookmarked(false),
	fSearchMode(false),
	fInlineActive(false),
	fProgress(-1)
{
	SetViewColor(ui_color(B_PANEL_BACKGROUND_COLOR));


	fTextView = new UrlTextView(BRect(0, 0, 0, 0), this);

	// The left inset reserves the strip the security icon draws in,
	// the right one the star and permission slots.
	BLayoutBuilder::Group<>(this, B_HORIZONTAL, 0)
		.SetInsets(kIconInset, 3, kIconInset, 3)
		.Add(fTextView, 1.0f);
}


UrlBarView::~UrlBarView()
{
	if (fPopup != NULL) {
		fPopup->Quit();
		fPopup = NULL;
	}

	delete fPageIcon;
}


void
UrlBarView::DetachedFromWindow()
{
	if (fPopup != NULL) {
		fPopup->Quit();
		fPopup = NULL;
	}
	BView::DetachedFromWindow();
}


void
UrlBarView::Draw(BRect updateRect)
{
	BRect field = Bounds().InsetByCopy(1, 1);

	SetHighColor(ui_color(B_DOCUMENT_BACKGROUND_COLOR));
	FillRoundRect(field, 4, 4);
	SetHighColor(ui_color(B_CONTROL_BORDER_COLOR));
	StrokeRoundRect(field, 4, 4);

	if (fTextView->IsFocus()) {
		SetHighColor(ui_color(B_NAVIGATION_BASE_COLOR));
		StrokeRoundRect(field.InsetByCopy(1, 1), 3, 3);
	}

	// Identity icon.
	BRect iconRect = _IconRect();
	bool pageIcon = fPageIcon != NULL
		&& (fPageURL.compare(0, 7, "file://") == 0
			|| fPageURL.compare(0, 10, "vos-about:") == 0);
	if (fSecurity == kUrlSecurityLocal) {
		if (pageIcon) {
			SetDrawingMode(B_OP_ALPHA);
			DrawBitmap(fPageIcon, fPageIcon->Bounds(), iconRect,
				B_FILTER_BITMAP_BILINEAR);
			SetDrawingMode(B_OP_COPY);
		} else {
			// "info" glyph: ring, stem and dot.
			SetHighColor(ui_color(B_DOCUMENT_TEXT_COLOR));
			StrokeEllipse(iconRect.InsetByCopy(3, 3));
			float middle = (iconRect.left + iconRect.right) / 2;
			StrokeLine(BPoint(middle, iconRect.top + 5),
				BPoint(middle, iconRect.top + 8));
			FillEllipse(BRect(middle - 1, iconRect.top + 9,
				middle + 1, iconRect.top + 11));
		}
	} else if (fSecurity == kUrlSecurityHttps
		|| fSecurity == kUrlSecurityMixed) {
		_DrawLock(iconRect, true);

		if (fSecurity == kUrlSecurityMixed) {
			// amber dot on the secure lock
			rgb_color amber = { 230, 180, 0, 255 };
			SetHighColor(amber);
			FillEllipse(BRect(iconRect.right - 3, iconRect.bottom - 3,
				iconRect.right, iconRect.bottom));
		}
	} else {
		_DrawLock(iconRect, false);

		if (fSecurity == kUrlSecurityCertError) {
			// crossed lock
			rgb_color red = { 200, 0, 0, 255 };
			SetHighColor(red);
			SetPenSize(2);
			StrokeLine(iconRect.LeftTop(), iconRect.RightBottom());
			StrokeLine(iconRect.RightTop(), iconRect.LeftBottom());
			SetPenSize(1);
		}
	}

	// Bookmark star.
	BRect star = _StarRect();
	BPoint center((star.left + star.right) / 2,
		(star.top + star.bottom) / 2);
	BPoint points[10];
	for (int32 i = 0; i < 10; i++) {
		float angle = -kPi / 2 + i * kPi / 5;
		float radius = (i % 2) == 0 ? 7.5f : 3.5f;
		points[i].x = center.x + radius * cosf(angle);
		points[i].y = center.y + radius * sinf(angle);
	}
	SetHighColor(ui_color(B_DOCUMENT_TEXT_COLOR));
	if (fBookmarked)
		FillPolygon(points, 10);
	else
		StrokePolygon(points, 10);

	// Permission dots, left of the star.
	SetHighColor(_Blend(ui_color(B_DOCUMENT_BACKGROUND_COLOR),
		ui_color(B_DOCUMENT_TEXT_COLOR), 0.5f));
	int32_t permissions = (int32_t)fPermissions.size();
	if (permissions > 3)
		permissions = 3;
	for (int32_t i = 0; i < permissions; i++)
		FillEllipse(_PermRect(i));

	// Loading progress: a thin line along the field's bottom edge.
	if (fProgress >= 0 && fProgress < 1) {
		BRect bounds = Bounds();
		SetHighColor(ui_color(B_NAVIGATION_BASE_COLOR));
		FillRect(BRect(bounds.left + 3, bounds.bottom - 2,
			bounds.left + 3 + (bounds.Width() - 6) * fProgress,
			bounds.bottom - 1));
	}
}


// Padlock glyph: shackle over a filled body; open when not secure.
void
UrlBarView::_DrawLock(BRect rect, bool closed)
{
	float middle = floorf((rect.left + rect.right) / 2);
	BRect body(middle - 5, rect.top + 7, middle + 5, rect.top + 14);
	SetHighColor(ui_color(B_DOCUMENT_TEXT_COLOR));
	SetPenSize(1.5f);
	BRect shackle(middle - 3, rect.top + 2, middle + 3, rect.top + 10);
	if (closed)
		StrokeArc(shackle, 0, 180);
	else {
		shackle.OffsetBy(4, -1);
		StrokeArc(shackle, 0, 180);
	}
	SetPenSize(1);
	FillRoundRect(body, 1.5f, 1.5f);
}


void
UrlBarView::MouseDown(BPoint where)
{
	if (_IconRect().Contains(where)) {
		// Drag the icon to drop a link; a click inside shows the
		// site info.
		BRect holdRect = _IconRect().InsetByCopy(-4, -4);
		bool dragged = false;
		while (true) {
			BPoint point;
			uint32 buttons = 0;
			GetMouse(&point, &buttons, true);
			if (buttons == 0)
				break;
			if (!holdRect.Contains(point)) {
				BMessage message(B_SIMPLE_DATA);
				message.AddString("be:url", fPageURL.c_str());
				message.AddString("text/x-url", fPageURL.c_str());
				message.AddString("text/uri-list", fPageURL.c_str());
				DragMessage(&message, _IconRect());
				dragged = true;
				break;
			}
		}
		if (!dragged) {
			BMessage message(MSG_SHOW_SITE_INFO);
			BPoint anchor = _IconRect().LeftBottom() + BPoint(0, 2);
			ConvertToScreen(&anchor);
			message.AddPoint("anchor", anchor);
			Window()->PostMessage(&message);
		}
		return;
	}

	if (_StarRect().Contains(where)) {
		BMessage message(fBookmarked ? MSG_BOOKMARK_REMOVE
			: MSG_BOOKMARK_ADD);
		message.AddString("url", fPageURL.c_str());
		Window()->PostMessage(&message);
		return;
	}

	BView::MouseDown(where);
}


void
UrlBarView::MakeFocus(bool focused)
{
	// The caret lives in the inner text view; the format switch
	// happens in its MakeFocus.
	fTextView->MakeFocus(focused);
}


void
UrlBarView::MessageReceived(BMessage* message)
{
	switch (message->what) {
		case MSG_SUGGEST_ACCEPTED:
		{
			const char* url = NULL;
			if (message->FindString("url", &url) != B_OK || url == NULL)
				break;

			// The popup sends the row text only: find the row
			// again, preferring the kind its flag names.
			bool isWindow = false;
			message->FindBool("switch", &isWindow);
			int32_t index = -1;
			for (int32 i = 0; i < fModel.Count(); i++) {
				const SuggestMatch& match = fModel.MatchAt(i);
				if (match.text == url
					&& (match.kind == kSuggestWindow) == isWindow) {
					index = i;
					break;
				}
			}

			if (index >= 0)
				_AcceptSuggestion(index);
			else {
				SetText(url);
				BMessage open(MSG_OPEN_URL);
				open.AddString("url", url);
				Window()->PostMessage(&open);
			}
			break;
		}

		case MSG_SUGGEST_SEARCH_WITH:
		{
			int32 engine = -1;
			message->FindInt32("engine", &engine);
			if (engine < 0 || engine >= CountSearchEngines())
				break;

			const char* text = fTextView->Text();
			if (text == NULL || text[0] == '\0')
				break;

			// One search with the picked engine; the setting is
			// left alone.
			std::string url = BuildSearchURL(text,
				SearchEngineAt(engine).urlTemplate);
			SetText(url.c_str());
			BMessage open(MSG_OPEN_URL);
			open.AddString("url", url.c_str());
			Window()->PostMessage(&open);
			_HideSuggestions();
			break;
		}

		case MSG_PASTE_AND_GO:
		{
			std::string text;
			if (be_clipboard->Lock()) {
				BMessage* data = be_clipboard->Data();
				const void* bytes = NULL;
				ssize_t size = 0;
				if (data != NULL && data->FindData("text/plain", B_MIME_TYPE,
					&bytes, &size) == B_OK && bytes != NULL) {
					text.assign((const char*)bytes, size);
				}
				be_clipboard->Unlock();
			}
			if (!text.empty()) {
				SetText(text.c_str());
				_Submit();
			}
			break;
		}

		default:
			BView::MessageReceived(message);
			break;
	}
}


void
UrlBarView::SetHistorySource(HistoryStore* store)
{
	fHistory = store;
}


void
UrlBarView::SetBookmarkSource(BWebBookmarks* bookmarks)
{
	fBookmarks = bookmarks;
}


void
UrlBarView::SetSearchTemplate(const char* urlTemplate)
{
	fSearchTemplate = urlTemplate != NULL ? urlTemplate : "";
}


const char*
UrlBarView::Text() const
{
	return fTextView->Text();
}


void
UrlBarView::SetText(const char* text)
{
	fPageURL = text == NULL ? "" : text;
	fBlockNotify = true;
	fTextView->SetText(text == NULL ? "" : text);
	fTextView->Select(fTextView->TextLength(), fTextView->TextLength());
	fBlockNotify = false;
	fSelection = -1;
	fSearchMode = false;
	_HideSuggestions();
	if (!fTextView->IsFocus())
		_ApplyDisplayFormat();
}


void
UrlBarView::SelectAll()
{
	fTextView->Select(0, fTextView->TextLength());
}


void
UrlBarView::FocusSearch()
{
	MakeFocus(true);
	SelectAll();
	fSearchMode = true;
}


void
UrlBarView::HideSuggestions()
{
	_HideSuggestions();
}


void
UrlBarView::SetSecurityState(uint8 state)
{
	if (fSecurity == state)
		return;
	fSecurity = state;
	Invalidate(_IconRect());
}


void
UrlBarView::SetLoadProgress(double progress)
{
	if (fProgress == progress)
		return;
	fProgress = progress;
	Invalidate();
}


void
UrlBarView::SetPageIcon(BBitmap* icon)
{
	if (fPageIcon == icon)
		return;
	delete fPageIcon;
	fPageIcon = icon;
	Invalidate(_IconRect());
}


void
UrlBarView::SetBookmarked(bool bookmarked)
{
	if (fBookmarked == bookmarked)
		return;
	fBookmarked = bookmarked;
	Invalidate(_StarRect());
}


void
UrlBarView::SetPermissionLabels(const std::vector<std::string>& labels)
{
	fPermissions = labels;

	std::string tip;
	for (size_t i = 0; i < labels.size(); i++) {
		if (i > 0)
			tip += ", ";
		tip += labels[i];
	}
	SetToolTip(tip.c_str());
	Invalidate();
}


void
UrlBarView::_TextChanged()
{
	fSelection = -1;
	if (fBlockNotify)
		return;
	// Only typing opens suggestions; text set while loading does not.
	if (!fTextView->IsFocus() || Window() == NULL || !Window()->IsActive()) {
		_HideSuggestions();
		return;
	}

	std::vector<std::string> historyTitles;
	std::vector<std::pair<std::string, std::string> > bookmarks;
	std::vector<std::pair<std::string, std::string> > windows;

	SuggestSources sources;
	sources.historyUrls = fHistory != NULL ? &fHistory->Entries() : NULL;
	sources.historyTitles = NULL;
	if (fHistory != NULL) {
		for (size_t i = 0; i < fHistory->Entries().size(); i++)
			historyTitles.push_back(fHistory->TitleAt((int32_t)i));
		sources.historyTitles = &historyTitles;
	}

	sources.bookmarks = NULL;
	if (fBookmarks != NULL) {
		for (int32 i = 0; i < fBookmarks->Count(); i++) {
			const char* url = fBookmarks->URLAt(i);
			const char* title = fBookmarks->TitleAt(i);
			if (url == NULL)
				continue;
			bookmarks.push_back(std::make_pair(url,
				title != NULL ? title : ""));
		}
		sources.bookmarks = &bookmarks;
	}

	sources.windows = NULL;
	NetPlusApp* app = dynamic_cast<NetPlusApp*>(be_app);
	if (app != NULL) {
		for (int32_t i = 0; i < app->CountBrowserWindows(); i++) {
			const char* url = app->BrowserWindowURLAt(i);
			// This window's own page is no match.
			if (url == NULL || fPageURL == url)
				continue;
			windows.push_back(std::make_pair(url,
				app->BrowserWindowTitleAt(i)));
		}
		sources.windows = &windows;
	}

	if (fModel.Update(fTextView->Text(), sources) == 0) {
		_HideSuggestions();
		_UpdateInlineCompletion();
		return;
	}

	if (fPopup == NULL)
		fPopup = new SuggestPopup(BMessenger(this));

	fPopup->SetSearchEngine(_SearchEngineIndex());

	BRect fieldFrame = Bounds();
	ConvertToScreen(&fieldFrame);
	fPopup->Go(fieldFrame);

	std::vector<SuggestMatch> matches;
	for (int32 i = 0; i < fModel.Count(); i++)
		matches.push_back(fModel.MatchAt(i));
	fPopup->Update(matches, fSelection);

	_UpdateInlineCompletion();
}


void
UrlBarView::_MoveSelection(int32_t delta)
{
	int32 count = fModel.Count();
	if (count == 0 || fPopup == NULL || fPopup->IsHidden())
		return;

	int32 next = fSelection + delta;
	if (next < -1)
		next = count - 1;
	if (next >= count)
		next = -1;
	fSelection = next;

	std::vector<SuggestMatch> matches;
	for (int32 i = 0; i < count; i++)
		matches.push_back(fModel.MatchAt(i));
	fPopup->Update(matches, fSelection);

	_UpdateInlineCompletion();
}


void
UrlBarView::_UpdateInlineCompletion()
{
	if (fSelection >= 0)
		return;

	std::string input = fTextView->Text();
	fInlineActive = false;

	// The latch dies as soon as the text changes to something else.
	if (input != fInlineLatched)
		fInlineLatched.clear();
	else if (!fInlineLatched.empty())
		return;

	if (fModel.Count() == 0 || input.empty())
		return;

	// The top match completes the input; search rows never do.
	const SuggestMatch& match = fModel.MatchAt(0);
	if (match.kind == kSuggestSearch)
		return;

	std::string lowered = _Lower(match.text.c_str());
	std::string needle = _Lower(input.c_str());
	if (input.size() >= match.text.size()
		|| lowered.compare(0, needle.size(), needle) != 0) {
		return;
	}

	// The completion suffix is left selected: typing replaces it,
	// Backspace removes it.
	fBlockNotify = true;
	fTextView->SetText(match.text.c_str());
	fTextView->Select((int32)input.size(), (int32)match.text.size());
	fBlockNotify = false;
	fInlineActive = true;
}


void
UrlBarView::_AcceptSuggestion(int32_t index)
{
	const SuggestMatch& match = fModel.MatchAt(index);
	if (match.text.empty())
		return;

	if (match.kind == kSuggestWindow) {
		BMessage message(MSG_SWITCH_TO_WINDOW);
		message.AddString("url", match.text.c_str());
		Window()->PostMessage(&message);
		return;
	}

	std::string url = match.text;
	if (match.kind == kSuggestSearch)
		url = BuildSearchURL(match.text.c_str(), fSearchTemplate);

	SetText(url.c_str());
	BMessage open(MSG_OPEN_URL);
	open.AddString("url", url.c_str());
	Window()->PostMessage(&open);
}


int32_t
UrlBarView::_SearchEngineIndex() const
{
	for (int32_t i = 0; i < CountSearchEngines(); i++) {
		if (fSearchTemplate == SearchEngineAt(i).urlTemplate)
			return i;
	}
	return -1;
}


void
UrlBarView::_Submit()
{
	_HideSuggestions();

	if (fSelection >= 0) {
		_AcceptSuggestion(fSelection);
		return;
	}

	std::string url;
	UrlInputKind kind = ClassifyUrlInput(fTextView->Text(), &url);
	if (kind == kUrlInputNone)
		return;
	// Ctrl+K forces the query even for URL-shaped input.
	if (kind == kUrlInputSearch || fSearchMode)
		url = BuildSearchURL(fTextView->Text(), fSearchTemplate);
	fSearchMode = false;

	SetText(url.c_str());
	BMessage open(MSG_OPEN_URL);
	open.AddString("url", url.c_str());
	Window()->PostMessage(&open);
}


void
UrlBarView::_HideSuggestions()
{
	if (fPopup != NULL && fPopup->Lock()) {
		if (!fPopup->IsHidden())
			fPopup->Hide();
		fPopup->Unlock();
	}
}


void
UrlBarView::_EscapePressed()
{
	if (fPopup != NULL && !fPopup->IsHidden()) {
		_HideSuggestions();
		return;
	}

	if (fPageURL != Text()) {
		SetText(fPageURL.c_str());
		SelectAll();
		return;
	}

	BMessage message(MSG_FOCUS_PAGE);
	Window()->PostMessage(&message);
}


void
UrlBarView::_ShowEditContextMenu(BPoint where)
{
	BPopUpMenu menu("edit");
	menu.AddItem(new BMenuItem(B_TRANSLATE("Paste and Go"),
		new BMessage(MSG_PASTE_AND_GO)));

	ConvertToScreen(&where);
	menu.Go(where);
}


BRect
UrlBarView::_IconRect() const
{
	BRect bounds = Bounds();
	float top = floorf((bounds.Height() - 15) / 2);
	if (top < 0)
		top = 0;
	return BRect(bounds.left + 3, bounds.top + top,
		bounds.left + 3 + 15, bounds.top + top + 15);
}


BRect
UrlBarView::_StarRect() const
{
	BRect bounds = Bounds();
	float top = floorf((bounds.Height() - 16) / 2);
	if (top < 0)
		top = 0;
	return BRect(bounds.right - 19, bounds.top + top,
		bounds.right - 19 + 15, bounds.top + top + 15);
}


BRect
UrlBarView::_PermRect(int32_t index) const
{
	BRect bounds = Bounds();
	float top = floorf((bounds.Height() - 5) / 2);
	if (top < 0)
		top = 0;
	float right = _StarRect().left - 2 - index * 6;
	return BRect(right - 4, bounds.top + top, right, bounds.top + top + 4);
}


// Appends a run, merging with the previous one at the same offset.
static void
_AddRun(text_run* runs, int32_t* count, size_t offset, rgb_color color)
{
	if (*count > 0 && (size_t)runs[*count - 1].offset == offset) {
		runs[*count - 1].color = color;
		return;
	}
	runs[*count].offset = (int32_t)offset;
	runs[*count].color = color;
	(*count)++;
}


void
UrlBarView::_ApplyDisplayFormat()
{
	std::string stripped = StripURLCredentials(Text());
	std::string scheme;
	std::string domain;
	std::string rest;
	SplitURLForDisplay(stripped.c_str(), &scheme, &domain, &rest);

	rgb_color background = ui_color(B_DOCUMENT_BACKGROUND_COLOR);
	rgb_color text = ui_color(B_DOCUMENT_TEXT_COLOR);

	// Scheme dimmed, the registrable domain in plain text colour,
	// the labels in front of it and the tail secondary. Never any
	// user:pass@ in the text.
	text_run entries[4];
	int32_t count = 0;
	_AddRun(entries, &count, 0, _Blend(background, text, 0.45f));
	_AddRun(entries, &count, scheme.size(),
		_Blend(background, text, 0.70f));
	if (!domain.empty()) {
		size_t start = stripped.find(domain, scheme.size());
		if (start != std::string::npos) {
			_AddRun(entries, &count, start, text);
			_AddRun(entries, &count, start + domain.size(),
				_Blend(background, text, 0.70f));
		}
	}

	text_run_array* runs = BTextView::AllocRunArray(count);
	if (runs == NULL)
		return;
	for (int32_t i = 0; i < count; i++)
		runs->runs[i] = entries[i];

	fBlockNotify = true;
	fTextView->SetText(stripped.c_str(), runs);
	fTextView->Select(fTextView->TextLength(), fTextView->TextLength());
	fBlockNotify = false;
	BTextView::FreeRunArray(runs);
}


void
UrlBarView::_ApplyEditFormat()
{
	std::string stripped = StripURLCredentials(Text());

	text_run_array* runs = BTextView::AllocRunArray(1);
	if (runs == NULL)
		return;
	runs->runs[0].offset = 0;
	runs->runs[0].color = ui_color(B_DOCUMENT_TEXT_COLOR);

	fBlockNotify = true;
	fTextView->SetText(stripped.c_str(), runs);
	fTextView->Select(fTextView->TextLength(), fTextView->TextLength());
	fBlockNotify = false;
	BTextView::FreeRunArray(runs);
}
