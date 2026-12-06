/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */

#include "ServicesList.h"

#include <Button.h>
#include <Catalog.h>
#include <ControlLook.h>
#include <Font.h>
#include <Locale.h>
#include <Message.h>
#include <String.h>
#include <Window.h>


#undef B_TRANSLATION_CONTEXT
#define B_TRANSLATION_CONTEXT "ServicesList"


enum {
	kNameColumn		= 0,
	kDescriptionColumn,
	kActiveColumn,
	kSubColumn,
	kEnabledColumn,

	kColumnCount
};


static float
text_width(const char* text)
{
	return be_plain_font->StringWidth(text)
		+ be_control_look->DefaultItemSpacing() * 2;
}


static BString
cell(const BString& value)
{
	return value.Length() > 0 ? value : BString("-");
}


// Centered message over the list while it has nothing to show.
class ServicesHintView : public BView {
public:
	ServicesHintView()
		:
		BView("hint", B_WILL_DRAW | B_FRAME_EVENTS),
		fRetry(new BButton("retry", B_TRANSLATE("Retry"),
			new BMessage(kMsgReload)))
	{
		SetViewUIColor(B_LIST_BACKGROUND_COLOR);
		SetLowUIColor(B_LIST_BACKGROUND_COLOR);
		SetHighUIColor(B_LIST_ITEM_TEXT_COLOR);
		AddChild(fRetry);
		fRetry->Hide();
	}

	virtual void AttachedToWindow()
	{
		BView::AttachedToWindow();
		fRetry->SetTarget(Window());
		_Place();
	}

	virtual void FrameResized(float, float)
	{
		_Place();
		Invalidate();
	}

	void SetHint(const char* title, const char* detail, bool retry)
	{
		fTitle = title;
		fDetail = detail != NULL ? detail : "";
		if (retry && fRetry->IsHidden())
			fRetry->Show();
		else if (!retry && !fRetry->IsHidden())
			fRetry->Hide();
		_Place();
		Invalidate();
	}

	virtual void Draw(BRect)
	{
		font_height fh;
		GetFontHeight(&fh);
		float line = ceilf(fh.ascent + fh.descent + fh.leading);
		float y = _Top() + fh.ascent;

		BFont bold(be_bold_font);
		SetFont(&bold);
		DrawString(fTitle.String(), BPoint(_Left(fTitle), y));
		SetFont(be_plain_font);
		y += line;

		if (fDetail.Length() > 0) {
			BString detail(fDetail);
			be_plain_font->TruncateString(&detail, B_TRUNCATE_MIDDLE,
				Bounds().Width() - text_width(""));
			DrawString(detail.String(), BPoint(_Left(detail), y));
		}
	}

private:
	float _Left(const BString& text) const
	{
		return floorf((Bounds().Width()
			- be_plain_font->StringWidth(text.String())) / 2);
	}

	float _Block(float* line) const
	{
		font_height fh;
		be_plain_font->GetHeight(&fh);
		*line = ceilf(fh.ascent + fh.descent + fh.leading);
		float height = *line;
		if (fDetail.Length() > 0)
			height += *line;
		if (!fRetry->IsHidden()) {
			height += be_control_look->DefaultItemSpacing()
				+ fRetry->PreferredSize().height;
		}
		return height;
	}

	float _Top() const
	{
		float line;
		return floorf((Bounds().Height() - _Block(&line)) / 2);
	}

	void _Place()
	{
		if (fRetry->IsHidden())
			return;
		float line;
		float top = _Top() + _Block(&line)
			- fRetry->PreferredSize().height;
		BSize size = fRetry->PreferredSize();
		fRetry->MoveTo(floorf((Bounds().Width() - size.width) / 2), top);
		fRetry->ResizeTo(size.width, size.height);
	}

	BString		fTitle;
	BString		fDetail;
	BButton*	fRetry;
};


ServicesRow::ServicesRow(const ServicesUnit& unit)
	:
	fUnit(unit)
{
	Update(unit);
}


void
ServicesRow::Update(const ServicesUnit& unit)
{
	fUnit = unit;
	SetField(new BStringField(unit.fName.String()), kNameColumn);
	SetField(new BStringField(cell(unit.fDescription).String()),
		kDescriptionColumn);
	SetField(new BStringField(cell(unit.fActiveState).String()),
		kActiveColumn);
	SetField(new BStringField(cell(unit.fSubState).String()), kSubColumn);
	SetField(new BStringField(cell(unit.fUnitFileState).String()),
		kEnabledColumn);
}


ServicesList::ServicesList()
	:
	// No horizontal scrollbar: the columns are bounded to fit.
	Inherited("services", B_NAVIGABLE, B_FANCY_BORDER, false),
	fHintView(new ServicesHintView()),
	fState(kListLoading),
	fSortingEnabled(false),
	fUnitFilter(kFilterServicesOnly)
{
	// Must precede _AddColumns(): SetSortColumn() is a no-op while
	// sorting is disabled.
	SetSortingEnabled(true);
	fSortingEnabled = true;
	_AddColumns();
	SetSelectionMode(B_SINGLE_SELECTION_LIST);
	AddChild(fHintView);
	_UpdateHint();
}


ServicesList::~ServicesList()
{
	ClearUnits();
}


void
ServicesList::AttachedToWindow()
{
	Inherited::AttachedToWindow();

	SetSelectionMessage(new BMessage(kMsgUnitSelected));
	SetTarget(Window());
}


void
ServicesList::DoLayout()
{
	Inherited::DoLayout();

	// Cover the list inside its border.
	fHintView->MoveTo(2, 2);
	fHintView->ResizeTo(Bounds().Width() - 4, Bounds().Height() - 4);
}


void
ServicesList::SetState(list_state state, const char* detail)
{
	fState = state;
	fErrorDetail = detail != NULL ? detail : "";
	_UpdateHint();
}


void
ServicesList::_UpdateHint()
{
	if (fRowByKey.Size() > 0 && fState != kListError) {
		if (!fHintView->IsHidden())
			fHintView->Hide();
		return;
	}

	switch (fState) {
		case kListLoading:
			fHintView->SetHint(B_TRANSLATE("Loading units" B_UTF8_ELLIPSIS),
				NULL, false);
			break;
		case kListError:
			fHintView->SetHint(
				B_TRANSLATE("Can't reach the service manager."),
				fErrorDetail.String(), true);
			break;
		default:
			fHintView->SetHint(B_TRANSLATE("No units match the filter."),
				NULL, false);
			break;
	}
	if (fHintView->IsHidden())
		fHintView->Show();
}


void
ServicesList::_AddColumns()
{
	float nameWidth = text_width("bluetooth.service");
	float descWidth = text_width("Bluetooth service for audio devices");
	float stateWidth = text_width("deactivating");
	float subWidth = text_width("running");
	float minWidth = text_width("MMMM");

	AddColumn(new BStringColumn(B_TRANSLATE("Unit"), nameWidth, minWidth,
		nameWidth * 2, B_TRUNCATE_END), kNameColumn);
	AddColumn(new BStringColumn(B_TRANSLATE("Description"), descWidth,
		minWidth, descWidth * 2, B_TRUNCATE_END), kDescriptionColumn);
	AddColumn(new BStringColumn(B_TRANSLATE("Active"), subWidth, minWidth,
		stateWidth * 2, B_TRUNCATE_END), kActiveColumn);
	AddColumn(new BStringColumn(B_TRANSLATE("Sub"), subWidth, minWidth,
		stateWidth * 2, B_TRUNCATE_END), kSubColumn);
	AddColumn(new BStringColumn(B_TRANSLATE("Enabled"), subWidth, minWidth,
		stateWidth * 2, B_TRUNCATE_END), kEnabledColumn);

	SetSortColumn(ColumnAt(kNameColumn), false, true);
}


bool
ServicesList::_Matches(const ServicesUnit& unit) const
{
	return unit.MatchesFilter(fUnitFilter)
		&& unit.MatchesText(fFilterText);
}


void
ServicesList::ClearUnits()
{
	Inherited::Clear();
	fSource.MakeEmpty();
	fRowByKey.Clear();
	_UpdateHint();
}


void
ServicesList::SetUnits(BObjectList<ServicesUnit, true>& units,
	const BString& filter, unit_filter unitFilter)
{
	fFilterText = filter;
	fUnitFilter = unitFilter;
	ClearUnits();

	BList rows;
	for (int32 i = 0; i < units.CountItems(); i++) {
		const ServicesUnit* source = units.ItemAt(i);
		if (source == NULL)
			continue;
		ServicesUnit unit = *source;
		if (!_Matches(unit))
			continue;

		fSource.AddItem(new ServicesUnit(unit));
		ServicesRow* row = new ServicesRow(unit);
		fRowByKey.Put(HashString(unit.fName.String()), row);
		rows.AddItem(row);
	}

	if (!rows.IsEmpty())
		AddRows(&rows, -1, NULL);
	_UpdateHint();
}


void
ServicesList::UpdateUnit(const ServicesUnit& unit)
{
	// Keep the source copy current so later filter passes see it.
	ServicesUnit* existing = NULL;
	for (int32 i = 0; i < fSource.CountItems(); i++) {
		ServicesUnit* item = fSource.ItemAt(i);
		if (item != NULL && item->fName == unit.fName) {
			existing = item;
			break;
		}
	}
	if (existing != NULL)
		*existing = unit;

	ServicesRow* row = _FindRow(unit.fName);
	if (!_Matches(unit)) {
		if (row != NULL) {
			RemoveRow(row);
			fRowByKey.Remove(HashString(unit.fName.String()));
			delete row;
		}
		_UpdateHint();
		return;
	}

	if (row == NULL) {
		fSource.AddItem(new ServicesUnit(unit));
		row = new ServicesRow(unit);
		fRowByKey.Put(HashString(unit.fName.String()), row);
		AddRow(row);
		_UpdateHint();
		return;
	}

	row->Update(unit);
	UpdateRow(row);
}


void
ServicesList::RemoveUnit(const BString& name)
{
	ServicesRow* row = _FindRow(name);
	if (row != NULL) {
		RemoveRow(row);
		fRowByKey.Remove(HashString(name.String()));
		delete row;
	}
	_UpdateHint();

	for (int32 i = 0; i < fSource.CountItems(); i++) {
		ServicesUnit* existing = fSource.ItemAt(i);
		if (existing != NULL && existing->fName == name) {
			fSource.RemoveItem(existing);
			break;
		}
	}
}


ServicesUnit
ServicesList::SelectedUnit() const
{
	ServicesUnit empty;
	ServicesRow* row = dynamic_cast<ServicesRow*>(CurrentSelection());
	if (row == NULL)
		return empty;
	return row->fUnit;
}


bool
ServicesList::HasSelection() const
{
	return CurrentSelection() != NULL;
}


ServicesRow*
ServicesList::_FindRow(const BString& name) const
{
	return fRowByKey.Get(HashString(name.String()));
}
