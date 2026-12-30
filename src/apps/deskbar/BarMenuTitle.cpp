/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 */
/*
Open Tracker License

Terms and Conditions

Copyright (c) 1991-2000, Be Incorporated. All rights reserved.

Permission is hereby granted, free of charge, to any person obtaining a copy of
this software and associated documentation files (the "Software"), to deal in
the Software without restriction, including without limitation the rights to
use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies
of the Software, and to permit persons to whom the Software is furnished to do
so, subject to the following conditions:

The above copyright notice and this permission notice applies to all licensees
and shall be included in all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF TITLE, MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
BE INCORPORATED BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN
AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF, OR IN CONNECTION
WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

Except as contained in this notice, the name of Be Incorporated shall not be
used in advertising or otherwise to promote the sale, use or other dealings in
this Software without prior written authorization from Be Incorporated.

Tracker(TM), Be(R), BeOS(R), and BeIA(TM) are trademarks or registered
trademarks of Be Incorporated in the United States and other countries. Other
brand product names are registered trademarks or trademarks of their respective
holders.
All rights reserved.
*/


#include "BarMenuTitle.h"

#include <ControlLook.h>
#include <Debug.h>

#include <Bitmap.h>
#include <IconUtils.h>
#include <Region.h>

#include "BarApp.h"
#include "BarView.h"
#include "BarWindow.h"
#include "DeskbarMenu.h"
#include "ResourceSet.h"
#include "icons.h"


TBarMenuTitle::TBarMenuTitle(float width, float height, BMenu* menu,
	TBarView* barView)
	:
	BMenuItem(menu, new BMessage(B_REFS_RECEIVED)),
	fWidth(width),
	fHeight(height),
	fMenu(menu),
	fBarView(barView),
	fInitStatus(B_NO_INIT),
	fLogo(NULL)
{
	if (fMenu == NULL || fBarView == NULL)
		fInitStatus = B_BAD_VALUE;
	else
		fInitStatus = B_OK;
}


TBarMenuTitle::~TBarMenuTitle()
{
	delete fLogo;
}


void
TBarMenuTitle::SetContentSize(float width, float height)
{
	fWidth = width;
	fHeight = height;
}


void
TBarMenuTitle::GetContentSize(float* width, float* height)
{
	*width = fWidth;
	*height = fHeight;
}


void
TBarMenuTitle::Draw()
{
	BMenu* menu = Menu();
	if (fInitStatus != B_OK || menu == NULL)
		return;

	BRect frame(Frame());
	rgb_color base = ui_color(B_MENU_BACKGROUND_COLOR);

	menu->PushState();

	BRect windowBounds = menu->Window()->Bounds();
	if (frame.right > windowBounds.right)
		frame.right = windowBounds.right;

	// fill in background
	if (IsSelected()) {
		be_control_look->DrawMenuItemBackground(menu, frame, frame, base,
			BControlLook::B_ACTIVATED);
	} else
		be_control_look->DrawButtonBackground(menu, frame, frame, base);

	menu->MovePenTo(ContentLocation());
	DrawContent();

	menu->PopState();
}


void
TBarMenuTitle::DrawContent()
{
	BMenu* menu = Menu();
	if (menu == NULL)
		return;

	const BRect frame(Frame());

	if (dynamic_cast<TDeskbarMenu*>(fMenu) != NULL) {
		_DrawLogo(menu, frame);
		return;
	}

	if (fBarView != NULL && fBarView->MiniState()) {
		// Mini mode: the team menu shows the team icon
		size_t iconSize = 0;
		const uint8* iconData = (const uint8*)AppResSet()->FindResource(
			B_VECTOR_ICON_TYPE, R_TeamIcon, &iconSize);

		if (iconData != NULL && iconSize > 0) {
			float side = floorf(min_c(frame.Width(), frame.Height())) - 4;
			if (side < 8) side = 8;
			BRect iconRect(0, 0, side - 1, side - 1);
			BBitmap* icon = new(std::nothrow) BBitmap(iconRect, B_RGBA32);
			if (icon != NULL && icon->InitCheck() == B_OK
				&& BIconUtils::GetVectorIcon(iconData, iconSize, icon) == B_OK) {
				float x = frame.left
					+ rintf((frame.Width() - side) / 2);
				float y = frame.top
					+ rintf((frame.Height() - side) / 2);
				menu->SetDrawingMode(B_OP_ALPHA);
				menu->DrawBitmap(icon, BPoint(x, y));
				menu->SetDrawingMode(B_OP_COPY);
			}
			delete icon;
		}
	}
}


/*!	Draws the logo larger than the title, which cuts it off at the bottom. If
	the title is too narrow for that, the whole logo is shown in the center.
*/
void
TBarMenuTitle::_DrawLogo(BMenu* menu, BRect frame)
{
	const float kTopMargin = 2;
	float side = rintf(frame.Height() * 1.16f);
	BPoint where(0, frame.top + kTopMargin);
	if (side > frame.Width() - 4) {
		side = floorf(min_c(frame.Width(), frame.Height())) - 4;
		where.y = frame.top + rintf((frame.Height() - side) / 2);
	}
	side = max_c(side, 8);
	where.x = frame.left + rintf((frame.Width() - side) / 2);

	if (fLogo == NULL || fLogo->Bounds().Width() + 1 != side) {
		delete fLogo;
		fLogo = NULL;

		size_t size = 0;
		const uint8* data = (const uint8*)AppResSet()->FindResource(
			B_VECTOR_ICON_TYPE, R_LogoIcon, &size);
		if (data == NULL)
			return;

		BBitmap* logo = new(std::nothrow) BBitmap(
			BRect(0, 0, side - 1, side - 1), B_RGBA32);
		if (logo == NULL || logo->InitCheck() != B_OK
			|| BIconUtils::GetVectorIcon(data, size, logo) != B_OK) {
			delete logo;
			return;
		}
		fLogo = logo;
	}

	BRegion clipping(frame);
	menu->ConstrainClippingRegion(&clipping);
	menu->SetDrawingMode(B_OP_ALPHA);
	menu->SetBlendingMode(B_PIXEL_ALPHA, B_ALPHA_OVERLAY);
	menu->DrawBitmap(fLogo, where);
	menu->SetDrawingMode(B_OP_COPY);
	menu->ConstrainClippingRegion(NULL);
}


status_t
TBarMenuTitle::Invoke(BMessage* message)
{
	if (fInitStatus != B_OK || fBarView == NULL)
		return fInitStatus;

	BLooper* looper = fBarView->Looper();
	if (looper->Lock()) {
		// tell barview to add the refs to the deskbar menu
		fBarView->HandleDeskbarMenu(NULL);
		looper->Unlock();
	}

	return BMenuItem::Invoke(message);
}
