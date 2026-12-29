/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 */
#ifndef _LOADED_ADD_ON_H
#define _LOADED_ADD_ON_H


#include <Entry.h>
#include <image.h>
#include <OS.h>


namespace BPrivate {


class LoadedAddOn {
public:
	static	LoadedAddOn*		Load(const entry_ref& ref, status_t* error = NULL);
	static	LoadedAddOn*		Load(const char* path, status_t* error = NULL);

			status_t			FindSymbol(const char* name, void** _symbol,
									int32 type = B_SYMBOL_TYPE_TEXT) const;

			void				SetInstance(void* instance,
									void (*destroy)(void*));

			image_id			Image() const	{ return fImage; }
			const entry_ref&	Ref() const		{ return fRef; }

			void				Acquire();
			void				Release();

private:
								LoadedAddOn(image_id image,
									const entry_ref& ref);
								~LoadedAddOn();
								LoadedAddOn(const LoadedAddOn&);
			LoadedAddOn&		operator=(const LoadedAddOn&);

			image_id			fImage;
			entry_ref			fRef;
			void*				fInstance;
			void				(*fDestroy)(void*);
			int32				fReferenceCount;
};


}	// namespace BPrivate


#endif	// _LOADED_ADD_ON_H
