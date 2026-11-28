/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */
#ifndef _FLEXIBLE_LABELS_H
#define _FLEXIBLE_LABELS_H


#include <CheckBox.h>
#include <Font.h>
#include <Layout.h>
#include <MenuField.h>
#include <RadioButton.h>
#include <Size.h>
#include <StringView.h>
#include <TextControl.h>
#include <View.h>
#include <Window.h>


namespace BPrivate {


// A string view asks for its text's width as minimum and maximum, so a
// status line that changes text resizes the window and caps how far a
// layout can grow. Let it truncate and stretch instead.
static inline void
MakeLabelFlexible(BStringView* label)
{
	float width = label->StringWidth(label->Text());
	float limit = be_plain_font->Size() * 10;
	label->SetTruncation(B_TRUNCATE_END);
	label->SetExplicitMinSize(BSize(width < limit ? width : limit,
		B_SIZE_UNSET));
	label->SetExplicitMaxSize(BSize(B_SIZE_UNLIMITED, B_SIZE_UNSET));
}


// Applies MakeLabelFlexible to every string view below 'root' that has
// no explicit size of its own.
static inline void
MakeLabelsFlexible(BView* root)
{
	for (int32 i = 0; i < root->CountChildren(); i++) {
		BView* child = root->ChildAt(i);
		if (BStringView* label = dynamic_cast<BStringView*>(child)) {
			if (!label->ExplicitMaxSize().IsWidthSet()
				|| label->ExplicitMaxSize().width != B_SIZE_UNLIMITED) {
				MakeLabelFlexible(label);
			}
		}
		else if (dynamic_cast<BCheckBox*>(child) != NULL
			|| dynamic_cast<BRadioButton*>(child) != NULL
			|| dynamic_cast<BMenuField*>(child) != NULL
			|| dynamic_cast<BTextControl*>(child) != NULL) {
			// Fixed-width controls cap how far their layout can grow.
			if (!child->ExplicitMaxSize().IsWidthSet()) {
				child->SetExplicitMaxSize(BSize(B_SIZE_UNLIMITED,
					child->ExplicitMaxSize().IsHeightSet()
						? child->ExplicitMaxSize().height : B_SIZE_UNSET));
			}
		}
		MakeLabelsFlexible(child);
	}
}


static inline void
MakeLabelsFlexible(BWindow* window)
{
	// A form may stay narrower than its window; what the contents
	// cannot use is empty, so no control's fixed width pins the window.
	if (window->GetLayout() != NULL) {
		window->GetLayout()->SetExplicitMaxSize(
			BSize(B_SIZE_UNLIMITED, B_SIZE_UNLIMITED));
	}
	for (int32 i = 0; i < window->CountChildren(); i++)
		MakeLabelsFlexible(window->ChildAt(i));
}


}	// namespace BPrivate

using namespace BPrivate;


#endif	// _FLEXIBLE_LABELS_H
