/*
 * Copyright 2026, VitruvianOS Project.
 * Distributed under the terms of the LGPL License.
 */


#include "StatusBarView.h"

#include <algorithm>
#include <math.h>


StatusBarView::StatusBarView()
	:
	BView(BRect(0, 0, 0, 0), "statusbar", B_FOLLOW_LEFT | B_FOLLOW_BOTTOM,
		B_WILL_DRAW | B_FULL_UPDATE_ON_RESIZE)
{
	SetViewUIColor(B_PANEL_BACKGROUND_COLOR);
	SetHighUIColor(B_PANEL_TEXT_COLOR);
	Hide();
}


StatusBarView::~StatusBarView() = default;


void
StatusBarView::Draw(BRect updateRect)
{
	BRect bounds = Bounds();
	SetHighUIColor(B_PANEL_BACKGROUND_COLOR, B_DARKEN_2_TINT);
	StrokeLine(bounds.LeftTop(), bounds.RightTop());
	StrokeLine(bounds.RightTop(), bounds.RightBottom());

	font_height metrics;
	GetFontHeight(&metrics);
	BString text(fText);
	TruncateString(&text, B_TRUNCATE_MIDDLE, bounds.Width() - 8);
	SetHighUIColor(B_PANEL_TEXT_COLOR);
	DrawString(text.String(), BPoint(4, 2 + ceilf(metrics.ascent)));
}


void
StatusBarView::SetStatusText(const char* text)
{
	fText = text != NULL ? text : "";
	if (fText.IsEmpty()) {
		if (!IsHidden())
			Hide();
		return;
	}
	Relayout();
	Invalidate();
	if (IsHidden())
		Show();
}


void
StatusBarView::Relayout()
{
	BView* parent = Parent();
	if (parent == NULL || fText.IsEmpty())
		return;

	// Sized to the text, at most half the page wide.
	font_height metrics;
	GetFontHeight(&metrics);
	float height = ceilf(metrics.ascent + metrics.descent) + 4;
	BRect page = parent->Bounds();
	float width = std::min(ceilf(StringWidth(fText.String())) + 9,
		floorf(page.Width() / 2));
	MoveTo(page.left, page.bottom - height + 1);
	ResizeTo(width, height - 1);
}
