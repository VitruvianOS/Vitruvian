/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */

#include "DeviceListItem.h"

#include <algorithm>

#include <Catalog.h>
#include <ControlLook.h>
#include <View.h>


#undef B_TRANSLATION_CONTEXT
#define B_TRANSLATION_CONTEXT "Remote devices"


using namespace Bluetooth;


static const int kTextRows = 2;


DeviceListItem::DeviceListItem(const RemoteDevice& device)
{
	UpdateFrom(device);
}


DeviceListItem::~DeviceListItem()
{
}


void
DeviceListItem::_AppendBadge(BString& badges, const char* badge)
{
	if (badge == NULL)
		return;
	if (!badges.IsEmpty())
		badges << B_TRANSLATE(", ");
	badges << badge;
}


void
DeviceListItem::UpdateFrom(const RemoteDevice& device)
{
	fPath = device.Path();
	fAddress = device.GetBluetoothAddress();
	fName = device.GetFriendlyName();
	fClass = device.GetDeviceClass();
	fPaired = device.IsPaired();
	fConnected = device.IsConnected();
	fTrusted = device.IsTrustedDevice();
	fBlocked = device.IsBlockedDevice();
}


void
DeviceListItem::DrawItem(BView* owner, BRect itemRect, bool complete)
{
	rgb_color highColor = owner->HighColor();
	rgb_color lowColor = owner->LowColor();

	if (IsSelected() || complete) {
		rgb_color color = IsSelected()
			? ui_color(B_LIST_SELECTED_BACKGROUND_COLOR)
			: owner->ViewColor();
		owner->SetHighColor(color);
		owner->SetLowColor(color);
		owner->FillRect(itemRect);
	} else
		owner->SetLowColor(owner->ViewColor());

	rgb_color textColor = IsSelected()
		? ui_color(B_LIST_SELECTED_ITEM_TEXT_COLOR)
		: ui_color(B_LIST_ITEM_TEXT_COLOR);
	rgb_color backColor = IsSelected()
		? ui_color(B_LIST_SELECTED_BACKGROUND_COLOR) : owner->ViewColor();

	font_height finfo;
	be_plain_font->GetHeight(&finfo);
	const float inset = be_control_look->DefaultItemSpacing();

	BPoint iconPoint(itemRect.left + inset, itemRect.top
		+ std::max(0.0f, (itemRect.Height() - DeviceClass::PixelsForIcon) / 2));
	fClass.Draw(owner, iconPoint);

	BPoint textPoint(itemRect.left + inset + DeviceClass::PixelsForIcon
		+ inset, itemRect.top + inset + finfo.ascent);
	float available = itemRect.right - inset - textPoint.x;

	BString badges;
	_AppendBadge(badges, fConnected ? B_TRANSLATE("connected")
		: fPaired ? B_TRANSLATE("paired") : NULL);
	_AppendBadge(badges, fTrusted ? B_TRANSLATE("trusted") : NULL);
	_AppendBadge(badges, fBlocked ? B_TRANSLATE("blocked") : NULL);

	BString firstLine(fName);
	if (!badges.IsEmpty()) {
		firstLine = B_TRANSLATE("%name% (%badges%)");
		firstLine.ReplaceFirst("%name%", fName);
		firstLine.ReplaceFirst("%badges%", badges);
	}
	owner->TruncateString(&firstLine, B_TRUNCATE_END, available);

	owner->SetHighColor(textColor);
	owner->SetFont(be_plain_font);
	owner->MovePenTo(textPoint);
	owner->DrawString(firstLine.String());

	// Secondary line: text color pulled toward the row background, kept
	// readable on both normal and selected rows.
	textPoint.y += finfo.ascent + finfo.descent + finfo.leading + inset;
	owner->SetHighColor(mix_color(textColor, backColor, 80));
	owner->SetFont(be_fixed_font);
	owner->MovePenTo(textPoint);
	BString address(fAddress);
	owner->TruncateString(&address, B_TRUNCATE_END, available);
	owner->DrawString(address.String());

	owner->SetHighColor(highColor);
	owner->SetLowColor(lowColor);
}


void
DeviceListItem::Update(BView* owner, const BFont* font)
{
	BListItem::Update(owner, font);

	font_height height;
	font->GetHeight(&height);
	const float inset = be_control_look->DefaultItemSpacing();
	float textHeight = (height.ascent + height.descent + height.leading)
		* kTextRows + (kTextRows + 1) * inset;
	float iconHeight = DeviceClass::PixelsForIcon + 2 * inset;
	SetHeight(std::max(textHeight, iconHeight));
}
