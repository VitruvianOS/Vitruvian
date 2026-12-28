/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */
#ifndef _SPOOL_FILE_H
#define _SPOOL_FILE_H


#include <List.h>
#include <Message.h>
#include <Point.h>
#include <Rect.h>


class BPicture;


struct SpoolPicture {
	BPicture*	picture;
	BRect		bounds;
	BPoint		where;
};


struct SpoolPage {
	BList	pictures;	// SpoolPicture*
};


// Reads a spool file written by BPrintJob.
class SpoolFile {
public:
							SpoolFile();
							~SpoolFile();

			status_t		Load(const char* path);

			int32			CountPages() const;
			const SpoolPage*	PageAt(int32 index) const;
			const BMessage&	Settings() const { return fSettings; }
			BRect			PaperRect() const { return fPaper; }
			BRect			PrintableRect() const { return fPrintable; }

private:
			void			_Unset();

			BList			fPages;
			BMessage		fSettings;
			BRect			fPaper;
			BRect			fPrintable;
};


#endif	// _SPOOL_FILE_H
