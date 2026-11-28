/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */
#ifndef _DISCLOSURE_SWITCH_H
#define _DISCLOSURE_SWITCH_H


#include <Control.h>
#include <ControlLook.h>
#include <LayoutUtils.h>
#include <Window.h>

#include <stdlib.h>
#include <string.h>


namespace BPrivate {


// An arrow and a label that open or close a section of the view in place.
// The value is B_CONTROL_ON while the section is open.
class DisclosureSwitch : public BControl {
public:
	DisclosureSwitch(const char* name, const char* label, BMessage* message)
		:
		BControl(name, "", message, B_WILL_DRAW | B_NAVIGABLE),
		fLabel(strdup(label))
	{
		SetExplicitAlignment(BAlignment(B_ALIGN_LEFT, B_ALIGN_VERTICAL_CENTER));
	}

	virtual ~DisclosureSwitch()
	{
		free(fLabel);
	}

	virtual void Draw(BRect)
	{
		float size = be_plain_font->Size();
		BRect arrow(0, 0, size, size);
		float top = (Bounds().Height() - size) / 2;
		arrow.OffsetBy(1, top);

		SetDrawingMode(B_OP_COPY);
		SetLowUIColor(ViewUIColor());
		FillRect(Bounds(), B_SOLID_LOW);
		be_control_look->DrawArrowShape(this, arrow, arrow,
			ui_color(B_PANEL_TEXT_COLOR),
			Value() == B_CONTROL_ON ? BControlLook::B_DOWN_ARROW
				: BControlLook::B_RIGHT_ARROW,
			0, B_DARKEN_1_TINT);

		SetHighUIColor(B_PANEL_TEXT_COLOR);
		font_height height;
		GetFontHeight(&height);
		DrawString(fLabel, BPoint(size + ceilf(size / 2),
			(Bounds().Height() - ceilf(height.ascent) - ceilf(height.descent))
				/ 2 + ceilf(height.ascent)));

		if (IsFocus() && Window()->IsActive()) {
			SetHighUIColor(B_KEYBOARD_NAVIGATION_COLOR);
			StrokeLine(BPoint(size + ceilf(size / 2), Bounds().bottom),
				BPoint(Bounds().right, Bounds().bottom));
		}
	}

	virtual void MouseDown(BPoint)
	{
		if (IsEnabled())
			_Toggle();
	}

	virtual void KeyDown(const char* bytes, int32 numBytes)
	{
		if (numBytes == 1 && (bytes[0] == B_SPACE || bytes[0] == B_ENTER))
			_Toggle();
		else
			BControl::KeyDown(bytes, numBytes);
	}

	virtual BSize MinSize()
	{
		float size = be_plain_font->Size();
		font_height height;
		GetFontHeight(&height);
		BSize min(size + ceilf(size / 2) + StringWidth(fLabel),
			max_c(size, ceilf(height.ascent) + ceilf(height.descent)));
		return BLayoutUtils::ComposeSize(ExplicitMinSize(), min);
	}

	virtual BSize MaxSize()
	{
		BSize min = MinSize();
		return BLayoutUtils::ComposeSize(ExplicitMaxSize(),
			BSize(B_SIZE_UNLIMITED, min.height));
	}

	virtual BSize PreferredSize()
	{
		return BLayoutUtils::ComposeSize(ExplicitPreferredSize(), MinSize());
	}

private:
	void _Toggle()
	{
		SetValue(Value() == B_CONTROL_ON ? B_CONTROL_OFF : B_CONTROL_ON);
		Invoke();
	}

	char*	fLabel;
};


}	// namespace BPrivate

using namespace BPrivate;


#endif	// _DISCLOSURE_SWITCH_H
