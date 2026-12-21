/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 */

#include "ConversationView.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include <Font.h>
#include <ListItem.h>
#include <ScrollBar.h>
#include <View.h>


static void
_WrapText(const BString& text, float width, const BFont* font,
	BObjectList<BString>& out){
	if (width < 60.0f)
		width = 60.0f;

	const char* paragraphStart = text.String();
	for (;;) {
		const char* newline = strchr(paragraphStart, '\n');
		BString paragraph;
		if (newline == NULL)
			paragraph = paragraphStart;
		else
			paragraph.SetTo(paragraphStart, newline - paragraphStart);

		// greedy word wrap of one paragraph
		const char* wordStart = paragraph.String();
		BString line;
		for (;;) {
			const char* space = strchr(wordStart, ' ');
			BString word;
			if (space == NULL) {
				word = wordStart;
				wordStart = NULL;
			} else {
				word.SetTo(wordStart, space - wordStart);
				wordStart = space + 1;
			}
			BString candidate(line);
			if (!candidate.IsEmpty() && !word.IsEmpty())
				candidate << ' ';
			candidate << word;
			if (!line.IsEmpty()
				&& font->StringWidth(candidate.String()) > width) {
				out.AddItem(new BString(line));
				line = word;
			} else {
				line = candidate;
			}
			if (wordStart == NULL)
				break;
		}
		out.AddItem(new BString(line));

		if (newline == NULL)
			break;
		paragraphStart = newline + 1;
	}
	if (out.CountItems() == 0)
		out.AddItem(new BString(""));
}


static float
_LineHeight(const BFont* font)
{
	font_height metrics;
	font->GetHeight(&metrics);
	return ceilf(metrics.ascent + metrics.descent + metrics.leading) + 2;
}


static const rgb_color kPromptBackground = { 225, 236, 252, 255 };
static const rgb_color kErrorBackground = { 255, 232, 232, 255 };
static const rgb_color kAskBackground = { 255, 249, 224, 255 };
static const rgb_color kToolBackground = { 242, 242, 238, 255 };
static const rgb_color kStatusText = { 120, 120, 120, 255 };
static const rgb_color kErrorText = { 170, 30, 30, 255 };
static const rgb_color kPromptAccent = { 70, 120, 200, 255 };
static const rgb_color kErrorAccent = { 190, 60, 60, 255 };
static const rgb_color kDisclosureBorder = { 150, 150, 145, 255 };
static const rgb_color kDetailText = { 90, 90, 90, 255 };


static rgb_color
_BackgroundFor(CoderItem::ItemKind kind, bool selected)
{
	if (selected)
		return ui_color(B_LIST_SELECTED_BACKGROUND_COLOR);
	switch (kind) {
		case CoderItem::kPrompt:
			return kPromptBackground;
		case CoderItem::kError:
			return kErrorBackground;
		case CoderItem::kAsk:
			return kAskBackground;
		case CoderItem::kTool:
			return kToolBackground;
		case CoderItem::kStatus:
			return ui_color(B_PANEL_BACKGROUND_COLOR);
		case CoderItem::kText:
		default:
			return ui_color(B_LIST_BACKGROUND_COLOR);
	}
}


static rgb_color
_TextFor(CoderItem::ItemKind kind, bool selected)
{
	if (selected)
		return ui_color(B_LIST_SELECTED_ITEM_TEXT_COLOR);
	switch (kind) {
		case CoderItem::kStatus:
			return kStatusText;
		case CoderItem::kError:
			return kErrorText;
		default:
			return ui_color(B_PANEL_TEXT_COLOR);
	}
}


CoderItem::CoderItem(ItemKind kind, const BString& text)
	:
	BListItem(),
	fKind(kind),
	fText(text),
	fDirty(true),
	fToolDone(false),
	fToolExpanded(false)
{
}


CoderItem::~CoderItem()
{
}


CoderItem::ItemKind
CoderItem::Kind() const
{
	return fKind;
}


const BString&
CoderItem::Text() const
{
	return fText;
}


void
CoderItem::SetText(const BString& text)
{
	fText = text;
	fDirty = true;
}


void
CoderItem::AppendText(const BString& text)
{
	fText << text;
	fDirty = true;
}


void
CoderItem::SetToolHeader(const BString& name)
{
	fText = name;
	fDirty = true;
}


void
CoderItem::SetToolResult(bool ok, const BString& summary,
	const BString& details)
{
	fSummary = summary;
	fDetails = details;
	fToolDone = true;
	if (!ok && fSummary.IsEmpty())
		fSummary = "failed";
	fDirty = true;
}


bool
CoderItem::IsToolDone() const
{
	return fToolDone;
}


void
CoderItem::SetToolExpanded(bool expanded)
{
	if (fToolExpanded != expanded) {
		fToolExpanded = expanded;
		fDirty = true;
	}
}


bool
CoderItem::IsToolExpanded() const
{
	return fToolExpanded;
}


void
CoderItem::_Wrap(float width, const BFont* font)
{
	fLines.MakeEmpty();
	fDetailLines.MakeEmpty();

	BString header(fText);
	if (fKind == kTool && !fSummary.IsEmpty())
		header << "  " << fSummary;
	_WrapText(header, width, font, fLines);

	if (fKind == kTool && fToolExpanded && !fDetails.IsEmpty())
		_WrapText(fDetails, width - 14, font, fDetailLines);
}


void
CoderItem::Update(BView* owner, const BFont* font)
{
	BListItem::Update(owner, font);

	float width = owner->Bounds().Width() - 20;
	_Wrap(width, font);

	float lineHeight = _LineHeight(font);
	float height = fLines.CountItems() * lineHeight + 8;
	if (fDetailLines.CountItems() > 0)
		height += fDetailLines.CountItems() * lineHeight + 6;
	SetHeight(height);
	fDirty = false;
}


void
CoderItem::DrawItem(BView* owner, BRect frame, bool complete)
{
	bool selected = IsSelected();
	rgb_color background = _BackgroundFor(fKind, selected);
	rgb_color textColor = _TextFor(fKind, selected);

	owner->SetHighColor(background);
	owner->FillRect(frame);

	BFont font;
	owner->GetFont(&font);
	owner->SetFont(&font);
	owner->SetHighColor(textColor);

	float lineHeight = _LineHeight(&font);
	font_height metrics;
	font.GetHeight(&metrics);

	float x = frame.left + 6;
	float y = frame.top + 4;

	// accent bar on prompts and errors
	if (fKind == kPrompt || fKind == kError) {
		rgb_color accent = fKind == kPrompt ? kPromptAccent : kErrorAccent;
		owner->SetHighColor(accent);
		owner->FillRect(BRect(frame.left, frame.top, frame.left + 3,
			frame.bottom - 1));
		owner->SetHighColor(textColor);
		x += 6;
	}

	// disclosure box on tool rows
	if (fKind == kTool) {
		BRect box(x, y + 1, x + 11, y + 12);
		owner->SetHighColor(selected
			? ui_color(B_LIST_SELECTED_ITEM_TEXT_COLOR)
			: kDisclosureBorder);
		owner->StrokeRect(box);
		owner->SetHighColor(textColor);
		owner->DrawString(fToolExpanded ? "-" : "+",
			BPoint(x + 3, y + 1 + metrics.ascent));
		x += 16;
	}

	for (int32 i = 0; i < fLines.CountItems(); i++) {
		owner->DrawString(fLines.ItemAt(i)->String(),
			BPoint(x, y + metrics.ascent));
		y += lineHeight;
	}

	if (fDetailLines.CountItems() > 0) {
		x += 14;
		y += 2;
		owner->SetHighColor(selected
			? ui_color(B_LIST_SELECTED_ITEM_TEXT_COLOR)
			: kDetailText);
		for (int32 i = 0; i < fDetailLines.CountItems(); i++) {
			owner->DrawString(fDetailLines.ItemAt(i)->String(),
				BPoint(x, y + metrics.ascent));
			y += lineHeight;
		}
	}
}


ConversationView::ConversationView(const char* name)
	:
	BListView(name, B_SINGLE_SELECTION_LIST)
{
	SetViewUIColor(B_LIST_BACKGROUND_COLOR);
}


void
ConversationView::AddPrompt(const BString& text)
{
	BString line("> ");
	line << text;
	AddItem(new CoderItem(CoderItem::kPrompt, line));
	ScrollToEnd();
}


CoderItem*
ConversationView::AddText(const BString& text)
{
	CoderItem* item = new CoderItem(CoderItem::kText, text);
	AddItem(item);
	ScrollToEnd();
	return item;
}


CoderItem*
ConversationView::AddStatus(const BString& text)
{
	CoderItem* item = new CoderItem(CoderItem::kStatus, text);
	AddItem(item);
	ScrollToEnd();
	return item;
}


void
ConversationView::AddError(const BString& text)
{
	AddItem(new CoderItem(CoderItem::kError, text));
	ScrollToEnd();
}


CoderItem*
ConversationView::AddAsk()
{
	CoderItem* item = new CoderItem(CoderItem::kAsk, "");
	AddItem(item);
	ScrollToEnd();
	return item;
}


CoderItem*
ConversationView::AddTool(const BString& name)
{
	CoderItem* item = new CoderItem(CoderItem::kTool, name);
	item->SetToolHeader(name);
	AddItem(item);
	ScrollToEnd();
	return item;
}


void
ConversationView::AppendTo(CoderItem* item, const BString& text)
{
	if (item == NULL)
		return;
	item->AppendText(text);
	int32 index = IndexOf(item);
	if (index >= 0) {
		BFont font;
		GetFont(&font);
		item->Update(this, &font);
		InvalidateItem(index);
	}
	ScrollToEnd();
}


void
ConversationView::RefreshItem(CoderItem* item)
{
	if (item == NULL)
		return;
	int32 index = IndexOf(item);
	if (index < 0)
		return;
	BFont font;
	GetFont(&font);
	item->Update(this, &font);
	InvalidateItem(index);
}


void
ConversationView::_RewrapAll()
{
	BFont font;
	GetFont(&font);
	for (int32 i = 0; i < CountItems(); i++)
		ItemAt(i)->Update(this, &font);
	Invalidate();
}


void
ConversationView::FrameResized(float newWidth, float newHeight)
{
	_RewrapAll();
	BListView::FrameResized(newWidth, newHeight);
}


void
ConversationView::MouseDown(BPoint where)
{
	// tool rows toggle their disclosure when clicked anywhere on the row
	float top = 0;
	for (int32 i = 0; i < CountItems(); i++) {
		BListItem* base = ItemAt(i);
		float height = base->Height();
		if (where.y >= top && where.y < top + height) {
			CoderItem* item = dynamic_cast<CoderItem*>(base);
			if (item != NULL && item->Kind() == CoderItem::kTool) {
				item->SetToolExpanded(!item->IsToolExpanded());
				RefreshItem(item);
			}
			break;
		}
		top += height;
	}
	BListView::MouseDown(where);
}


void
ConversationView::ScrollToEnd()
{
	if (CountItems() == 0)
		return;

	// keep the user's place when they scrolled back to read
	BScrollBar* bar = ScrollBar(B_VERTICAL);
	if (bar != NULL) {
		float rangeStart = 0;
		float rangeEnd = 0;
		bar->GetRange(&rangeStart, &rangeEnd);
		if (rangeEnd > 0 && Bounds().bottom < rangeEnd - 48)
			return;
	}

	float bottom = 0;
	for (int32 i = 0; i < CountItems(); i++)
		bottom += ItemAt(i)->Height();
	float target = bottom - Bounds().Height() + 8;
	if (target < 0)
		target = 0;
	ScrollTo(BPoint(0, target));
}
