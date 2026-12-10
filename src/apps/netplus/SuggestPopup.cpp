/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the LGPL License.
 */


#include "SuggestPopup.h"
#include "NetPlusMessages.h"

#include <Font.h>
#include <InterfaceDefs.h>
#include <LayoutBuilder.h>
#include <Message.h>
#include <Messenger.h>
#include <Rect.h>
#include <Screen.h>
#include <Size.h>
#include <View.h>
#include <Window.h>

#include <algorithm>
#include <math.h>


static const float kRowInset = 6.0f;
static const float kBorder = 1.0f;
static const float kMinWidth = 200.0f;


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


class SuggestPopupView : public BView {
public:
								SuggestPopupView(BRect frame,
									SuggestPopup* popup);

	virtual	void				Draw(BRect updateRect);
	virtual	void				MouseDown(BPoint where);
	virtual	void				MouseMoved(BPoint where, uint32 transit,
									const BMessage* message);
	virtual	BSize				PreferredSize();

			void				SetContent(
									const std::vector<SuggestMatch>& matches,
									int32_t selection);

private:
			float				_LineHeight() const;
			float				_RowHeight() const;
			int32				RowAt(BPoint where) const;
			void				_DrawLine(const char* text,
									int32_t matchStart, int32_t matchLength,
									BPoint where, rgb_color color,
									rgb_color matchColor);

			SuggestPopup*		fPopup;
			std::vector<SuggestMatch>	fMatches;
			int32				fSelection;
			int32				fHover;
};


SuggestPopupView::SuggestPopupView(BRect frame, SuggestPopup* popup)
	:
	BView(frame, "suggest popup view", B_FOLLOW_ALL, B_WILL_DRAW
		| B_FULL_UPDATE_ON_RESIZE),
	fPopup(popup),
	fSelection(-1),
	fHover(-1)
{
	SetViewUIColor(B_MENU_BACKGROUND_COLOR);
}


float
SuggestPopupView::_LineHeight() const
{
	BFont font;
	GetFont(&font);
	font_height metrics;
	font.GetHeight(&metrics);
	return ceilf(metrics.ascent + metrics.descent);
}


float
SuggestPopupView::_RowHeight() const
{
	BFont font;
	GetFont(&font);
	font_height metrics;
	font.GetHeight(&metrics);

	// Two font lines plus the row padding.
	return 2 * ceilf(metrics.ascent + metrics.descent) + kRowInset;
}


BSize
SuggestPopupView::PreferredSize()
{
	// The width is the field's; only the height comes from the rows.
	float height = kBorder * 2 + fMatches.size() * _RowHeight();
	return BSize(kMinWidth, ceilf(height));
}


int32
SuggestPopupView::RowAt(BPoint where) const
{
	float y = kBorder;
	for (size_t i = 0; i < fMatches.size(); i++) {
		if (where.y < y + _RowHeight())
			return (int32)i;
		y += _RowHeight();
	}
	return -1;
}


void
SuggestPopupView::SetContent(const std::vector<SuggestMatch>& matches,
	int32_t selection)
{
	fMatches = matches;
	fSelection = selection;
	fHover = -1;
	Invalidate();
}


void
SuggestPopupView::MouseDown(BPoint where)
{
	int32 row = RowAt(where);
	if (row < 0 || row >= (int32)fMatches.size())
		return;

	BMessage message(MSG_SUGGEST_ACCEPTED);
	message.AddString("url", fMatches[row].text.c_str());
	message.AddBool("switch", fMatches[row].kind == kSuggestWindow);
	if (fPopup->fOwner->IsValid())
		fPopup->fOwner->SendMessage(&message);
}


void
SuggestPopupView::MouseMoved(BPoint where, uint32 transit,
	const BMessage* message)
{
	if (transit == B_OUTSIDE_VIEW) {
		if (fHover != -1) {
			fHover = -1;
			Invalidate();
		}
		return;
	}

	int32 row = RowAt(where);
	if (row != fHover) {
		fHover = row;
		Invalidate();
	}
}


void
SuggestPopupView::_DrawLine(const char* text, int32_t matchStart,
	int32_t matchLength, BPoint where, rgb_color color, rgb_color matchColor)
{
	std::string value(text == NULL ? "" : text);
	if (matchStart < 0 || matchLength <= 0
		|| (size_t)(matchStart + matchLength) > value.size()) {
		SetHighColor(color);
		DrawString(value.c_str(), where);
		return;
	}

	// Plain text with the matched run in the link colour.
	std::string before = value.substr(0, matchStart);
	std::string hit = value.substr(matchStart, matchLength);
	std::string after = value.substr(matchStart + matchLength);

	SetHighColor(color);
	DrawString(before.c_str(), where);
	where.x += StringWidth(before.c_str());
	SetHighColor(matchColor);
	DrawString(hit.c_str(), where);
	where.x += StringWidth(hit.c_str());
	SetHighColor(color);
	DrawString(after.c_str(), where);
}


void
SuggestPopupView::Draw(BRect updateRect)
{
	BRect bounds = Bounds();

	BFont font;
	GetFont(&font);
	font_height metrics;
	font.GetHeight(&metrics);

	rgb_color border = ui_color(B_MENU_BACKGROUND_COLOR);
	border.red = (uint8)(border.red * 0.8f);
	border.green = (uint8)(border.green * 0.8f);
	border.blue = (uint8)(border.blue * 0.8f);
	SetHighColor(border);
	StrokeRect(bounds.InsetByCopy(0.5f, 0.5f));

	rgb_color background = ui_color(B_MENU_BACKGROUND_COLOR);
	rgb_color link = ui_color(B_LINK_TEXT_COLOR);

	float lineHeight = _LineHeight();
	float titleOffset = kRowInset / 2 + metrics.ascent;
	float urlOffset = kRowInset / 2 + lineHeight + metrics.ascent;

	float y = kBorder;
	for (size_t i = 0; i < fMatches.size(); i++) {
		const SuggestMatch& match = fMatches[i];
		BRect rowRect(kBorder, y, bounds.right - kBorder,
			y + _RowHeight());

		bool active = fHover == (int32)i || fSelection == (int32)i;
		rgb_color title;
		rgb_color url;
		if (active) {
			SetHighColor(ui_color(B_MENU_SELECTED_BACKGROUND_COLOR));
			FillRect(rowRect);
			title = ui_color(B_MENU_SELECTED_ITEM_TEXT_COLOR);
		} else
			title = ui_color(B_MENU_ITEM_TEXT_COLOR);
		url = _Blend(background, title, 0.65f);

		if (match.kind == kSuggestSearch) {
			std::string label = "Search for \"";
			label += match.text;
			label += "\"";
			// One line, centered in the row.
			BPoint where(rowRect.left + kRowInset,
				y + (lineHeight + kRowInset) / 2 + metrics.ascent);
			SetHighColor(title);
			DrawString(label.c_str(), where);
		} else {
			std::string titleText = match.title;
			if (match.kind == kSuggestWindow) {
				titleText = "Switch to window: ";
				titleText += match.title;
			}
			SetHighColor(title);
			DrawString(titleText.c_str(),
				BPoint(rowRect.left + kRowInset, y + titleOffset));

			_DrawLine(match.text.c_str(), match.matchStart,
				match.matchLength,
				BPoint(rowRect.left + kRowInset, y + urlOffset), url, link);
		}

		y += _RowHeight();
	}
}


//#pragma mark -


SuggestPopup::SuggestPopup(const BMessenger& owner)
	:
	BWindow(BRect(0, 0, 0, 0), "url suggestions", B_NO_BORDER_WINDOW_LOOK,
		B_FLOATING_APP_WINDOW_FEEL,
		B_NOT_MOVABLE | B_NOT_ZOOMABLE | B_NOT_RESIZABLE | B_AVOID_FOCUS),
	fView(NULL),
	fOwner(new BMessenger(owner))
{
	fView = new SuggestPopupView(BRect(0, 0, 0, 0), this);
	BLayoutBuilder::Group<>(this, B_VERTICAL, 0)
		.SetInsets(0)
		.Add(fView);
}


SuggestPopup::~SuggestPopup()
{
	delete fOwner;
}


void
SuggestPopup::Go(BRect fieldFrame)
{
	if (!Lock())
		return;

	// Field-wide popup, anchored under the field.
	float width = fieldFrame.Width();
	float height = fView->PreferredSize().height;
	ResizeTo(width, height);

	// Keep the list on the screen it was opened on, flipping up when
	// the anchor leaves no room below.
	BRect frame(0, 0, width - 1, height - 1);
	frame.OffsetTo(fieldFrame.LeftBottom() + BPoint(0, 2));
	BScreen screen(B_MAIN_SCREEN_ID);
	BRect screenFrame = screen.Frame();
	if (frame.bottom > screenFrame.bottom)
		frame.OffsetBy(0, screenFrame.bottom - frame.bottom);
	else if (frame.top < screenFrame.top)
		frame.OffsetBy(0, screenFrame.top - frame.top);
	if (frame.left < screenFrame.left)
		frame.OffsetBy(screenFrame.left - frame.left, 0);
	MoveTo(frame.LeftTop());

	fView->Invalidate();
	// Show/Hide nest; keep the count at one.
	if (IsHidden())
		Show();
	Unlock();
}


void
SuggestPopup::Update(const std::vector<SuggestMatch>& matches,
	int32_t selection)
{
	BMessage message(kSuggestUpdate);
	for (size_t i = 0; i < matches.size(); i++) {
		message.AddString("text", matches[i].text.c_str());
		message.AddString("title", matches[i].title.c_str());
		message.AddInt32("kind", (int32_t)matches[i].kind);
		message.AddInt32("match_start", matches[i].matchStart);
		message.AddInt32("match_length", matches[i].matchLength);
	}
	message.AddInt32("selection", selection);
	PostMessage(&message);
}


bool
SuggestPopup::QuitRequested()
{
	return true;
}


void
SuggestPopup::MessageReceived(BMessage* message)
{
	switch (message->what) {
		case kSuggestUpdate:
		{
			std::vector<SuggestMatch> matches;
			const char* text = NULL;
			for (int32 i = 0;
				message->FindString("text", i, &text) == B_OK; i++) {
				SuggestMatch match;
				match.text = text;
				match.historyIndex = -1;

				int32 kind = kSuggestHistory;
				message->FindInt32("kind", i, &kind);
				match.kind = (SuggestKind)kind;

				const char* title = NULL;
				if (message->FindString("title", i, &title) == B_OK)
					match.title = title;

				match.matchStart = -1;
				match.matchLength = -1;
				message->FindInt32("match_start", i, &match.matchStart);
				message->FindInt32("match_length", i, &match.matchLength);
				matches.push_back(match);
			}

			int32 selection = -1;
			message->FindInt32("selection", &selection);

			if (matches.empty()) {
				if (!IsHidden())
					Hide();
				break;
			}

			fView->SetContent(matches, selection);
			BSize size = fView->PreferredSize();
			ResizeTo(Frame().Width(), size.height);
			fView->Invalidate();
			break;
		}

		default:
			BWindow::MessageReceived(message);
			break;
	}
}
