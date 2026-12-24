/*
 * Copyright 2025-2026, Dario Casalinuovo. All Rights Reserved.
 * Distributed under the terms of the LGPL License.
 */

#include <media2/MediaTheme.h>

#include <stdio.h>

#include <Box.h>
#include <GroupLayout.h>
#include <GroupView.h>
#include <MenuField.h>
#include <MenuItem.h>
#include <PopUpMenu.h>
#include <Slider.h>
#include <StringView.h>
#include <SpaceLayoutItem.h>

#include <media2/ParameterWeb.h>

#include <private/media/DefaultMediaTheme.h>


namespace {



static BMediaTheme*	sPreferredTheme = NULL;


static BMediaTheme*
GetOrInitTheme()
{
	if (sPreferredTheme == NULL)
		sPreferredTheme = new BPrivate::DefaultMediaTheme();
	return sPreferredTheme;
}

} // anonymous namespace


// #pragma mark - BMediaTheme


BMediaTheme::BMediaTheme(const char* /*name*/, const char* /*info*/,
	const entry_ref* /*addOn*/, int32 /*themeID*/)
{
}


BMediaTheme::~BMediaTheme()
{
}


const char*  BMediaTheme::Name()                { return "Default"; }
const char*  BMediaTheme::Info()                { return "Default Vitruvian theme"; }
int32        BMediaTheme::ID()                  { return 0; }
bool         BMediaTheme::GetRef(entry_ref*)    { return false; }


BView*
BMediaTheme::ViewFor(BParameterWeb* web, const BRect* hintRect,
	BMediaTheme* usingTheme)
{
	BMediaTheme* theme = usingTheme != NULL ? usingTheme : GetOrInitTheme();
	if (theme == NULL || web == NULL)
		return NULL;
	return theme->MakeViewFor(web, hintRect);
}


status_t
BMediaTheme::SetPreferredTheme(BMediaTheme* defaultTheme)
{
	if (sPreferredTheme != NULL && sPreferredTheme != defaultTheme)
		delete sPreferredTheme;
	sPreferredTheme = defaultTheme;
	return B_OK;
}


BMediaTheme*
BMediaTheme::PreferredTheme()
{
	return GetOrInitTheme();
}


BBitmap*
BMediaTheme::BackgroundBitmapFor(bg_kind)
{
	return NULL;
}


rgb_color
BMediaTheme::BackgroundColorFor(bg_kind)
{
	const rgb_color c = { 216, 216, 216, 255 };
	return c;
}


rgb_color
BMediaTheme::ForegroundColorFor(fg_kind)
{
	const rgb_color c = { 0, 0, 0, 255 };
	return c;
}


BControl*
BMediaTheme::MakeFallbackViewFor(BParameter* parameter)
{
	BMediaTheme* t = GetOrInitTheme();
	return t != NULL ? t->MakeControlFor(parameter) : NULL;
}


// FBC reserved
status_t BMediaTheme::_Reserved_ControlTheme_0(void*) { return B_ERROR; }
status_t BMediaTheme::_Reserved_ControlTheme_1(void*) { return B_ERROR; }
status_t BMediaTheme::_Reserved_ControlTheme_2(void*) { return B_ERROR; }
status_t BMediaTheme::_Reserved_ControlTheme_3(void*) { return B_ERROR; }
status_t BMediaTheme::_Reserved_ControlTheme_4(void*) { return B_ERROR; }
status_t BMediaTheme::_Reserved_ControlTheme_5(void*) { return B_ERROR; }
status_t BMediaTheme::_Reserved_ControlTheme_6(void*) { return B_ERROR; }
status_t BMediaTheme::_Reserved_ControlTheme_7(void*) { return B_ERROR; }
