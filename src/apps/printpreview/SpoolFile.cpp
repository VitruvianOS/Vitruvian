/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */


#include "SpoolFile.h"

#include <File.h>
#include <Picture.h>
#include <PrintJob.h>

#include "pr_server.h"


struct _page_header_ {
	int32 number_of_pictures;
	off_t next_page;
	int32 reserved[10];
} _PACKED;


SpoolFile::SpoolFile()
	:
	fPaper(0, 0, 594, 841),
	fPrintable(0, 0, 594, 841)
{
}


SpoolFile::~SpoolFile()
{
	_Unset();
}


void
SpoolFile::_Unset()
{
	for (int32 i = 0; i < fPages.CountItems(); i++) {
		SpoolPage* page = static_cast<SpoolPage*>(fPages.ItemAt(i));
		for (int32 p = 0; p < page->pictures.CountItems(); p++) {
			SpoolPicture* item
				= static_cast<SpoolPicture*>(page->pictures.ItemAt(p));
			delete item->picture;
			delete item;
		}
		delete page;
	}
	fPages.MakeEmpty();
	fSettings.MakeEmpty();
}


status_t
SpoolFile::Load(const char* path)
{
	_Unset();

	BFile file(path, B_READ_ONLY);
	if (file.InitCheck() != B_OK)
		return file.InitCheck();

	print_file_header header;
	if (file.Read(&header, sizeof(header)) != (ssize_t)sizeof(header)
		|| header.page_count <= 0)
		return B_BAD_DATA;
	if (fSettings.Unflatten(&file) != B_OK)
		return B_BAD_DATA;

	fSettings.FindRect(PSRV_FIELD_PAPER_RECT, &fPaper);
	fSettings.FindRect(PSRV_FIELD_PRINTABLE_RECT, &fPrintable);

	for (int32 i = 0; i < header.page_count; i++) {
		_page_header_ pageHeader;
		if (file.Read(&pageHeader, sizeof(pageHeader))
				!= (ssize_t)sizeof(pageHeader))
			break;

		SpoolPage* page = new SpoolPage;
		fPages.AddItem(page);
		for (int32 p = 0; p < pageHeader.number_of_pictures; p++) {
			SpoolPicture* item = new SpoolPicture;
			item->picture = NULL;
			if (file.Read(&item->where, sizeof(BPoint)) != sizeof(BPoint)
				|| file.Read(&item->bounds, sizeof(BRect)) != sizeof(BRect)) {
				delete item;
				return fPages.CountItems() > 0 ? B_OK : B_BAD_DATA;
			}
			item->picture = new BPicture;
			if (item->picture->Unflatten(&file) != B_OK) {
				delete item->picture;
				delete item;
				return B_OK;
			}
			page->pictures.AddItem(item);
		}
	}

	return fPages.CountItems() > 0 ? B_OK : B_BAD_DATA;
}


int32
SpoolFile::CountPages() const
{
	return fPages.CountItems();
}


const SpoolPage*
SpoolFile::PageAt(int32 index) const
{
	return static_cast<const SpoolPage*>(fPages.ItemAt(index));
}
