/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */


#include "AccessibilityWindow.h"

#include <ScrollView.h>
#include <FlexibleLabels.h>
#include <WindowFrameSettings.h>


#include <Application.h>
#include <Button.h>
#include <Catalog.h>
#include <LayoutBuilder.h>
#include <Locale.h>
#include <SeparatorView.h>

#include "AccessibilityView.h"


#undef B_TRANSLATION_CONTEXT
#define B_TRANSLATION_CONTEXT "AccessibilityWindow"


static const uint32 kMsgSetDefaults = 'dflt';
static const uint32 kMsgRevert = 'rvrt';


AccessibilityWindow::AccessibilityWindow()
	:
	BWindow(BRect(100, 100, 580, 640), B_TRANSLATE("Accessibility"),
		B_TITLED_WINDOW_LOOK, B_NORMAL_WINDOW_FEEL,
		B_ASYNCHRONOUS_CONTROLS | B_NOT_ZOOMABLE
		| B_AUTO_UPDATE_SIZE_LIMITS)
{
	fView = new AccessibilityView();

	fDefaultsButton = new BButton("defaults", B_TRANSLATE("Defaults"),
		new BMessage(kMsgSetDefaults), B_WILL_DRAW);
	fRevertButton = new BButton("revert", B_TRANSLATE("Revert"),
		new BMessage(kMsgRevert), B_WILL_DRAW);

	// The sections are taller than a small screen; scroll instead of
	// forcing the window to their height.
	BScrollView* scroll = new BScrollView("scroll", fView, B_FRAME_EVENTS,
		false, true, B_NO_BORDER);
	scroll->SetExplicitMinSize(BSize(B_SIZE_UNSET, 240));

	BLayoutBuilder::Group<>(this, B_VERTICAL, 0)
		.SetInsets(0, 0, 0, B_USE_DEFAULT_SPACING)
		.Add(scroll)
		.Add(new BSeparatorView(B_HORIZONTAL))
		.AddGroup(B_HORIZONTAL)
			.Add(fDefaultsButton)
			.Add(fRevertButton)
			.SetInsets(B_USE_WINDOW_SPACING, B_USE_DEFAULT_SPACING,
				B_USE_DEFAULT_SPACING, 0)
			.AddGlue();

	_UpdateButtons();

	MakeLabelsFlexible(this);
	RestoreWindowFrame(this, "Accessibility", BSize(480, 540));
}


AccessibilityWindow::~AccessibilityWindow()
{
}


bool
AccessibilityWindow::QuitRequested()
{
	SaveWindowFrame(this, "Accessibility");
	be_app->PostMessage(B_QUIT_REQUESTED);
	return true;
}


void
AccessibilityWindow::MessageReceived(BMessage* message)
{
	switch (message->what) {
		case kMsgSetDefaults:
			fView->SetDefaults();
			_UpdateButtons();
			break;

		case kMsgRevert:
			fView->Revert();
			_UpdateButtons();
			break;

		case kAccessibilitySettingsChanged:
			_UpdateButtons();
			break;

		default:
			BWindow::MessageReceived(message);
			break;
	}
}


void
AccessibilityWindow::_UpdateButtons()
{
	fDefaultsButton->SetEnabled(fView->IsDefaultable());
	fRevertButton->SetEnabled(fView->IsRevertable());
}
