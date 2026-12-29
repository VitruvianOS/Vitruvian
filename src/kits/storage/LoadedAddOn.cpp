/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 */


#include <LoadedAddOn.h>

#include <new>

#include <Path.h>


namespace BPrivate {


LoadedAddOn::LoadedAddOn(image_id image, const entry_ref& ref)
	:
	fImage(image),
	fRef(ref),
	fInstance(NULL),
	fDestroy(NULL),
	fReferenceCount(1)
{
}


LoadedAddOn::~LoadedAddOn()
{
}


/*static*/ LoadedAddOn*
LoadedAddOn::Load(const entry_ref& ref, status_t* _error)
{
	BPath path(&ref);
	status_t status = path.InitCheck();
	if (status != B_OK) {
		if (_error != NULL)
			*_error = status;
		return NULL;
	}

	image_id image = load_add_on(path.Path());
	if (image < 0) {
		if (_error != NULL)
			*_error = image;
		return NULL;
	}

	LoadedAddOn* addOn = new(std::nothrow) LoadedAddOn(image, ref);
	if (addOn == NULL) {
		unload_add_on(image);
		if (_error != NULL)
			*_error = B_NO_MEMORY;
		return NULL;
	}

	if (_error != NULL)
		*_error = B_OK;
	return addOn;
}


/*static*/ LoadedAddOn*
LoadedAddOn::Load(const char* path, status_t* _error)
{
	entry_ref ref;
	status_t status = path != NULL ? get_ref_for_path(path, &ref) : B_BAD_VALUE;
	if (status != B_OK) {
		if (_error != NULL)
			*_error = status;
		return NULL;
	}

	return Load(ref, _error);
}


status_t
LoadedAddOn::FindSymbol(const char* name, void** _symbol, int32 type) const
{
	if (name == NULL || _symbol == NULL)
		return B_BAD_VALUE;

	return get_image_symbol(fImage, name, type, _symbol);
}


void
LoadedAddOn::SetInstance(void* instance, void (*destroy)(void*))
{
	fInstance = instance;
	fDestroy = destroy;
}


void
LoadedAddOn::Acquire()
{
	atomic_add(&fReferenceCount, 1);
}


void
LoadedAddOn::Release()
{
	if (atomic_add(&fReferenceCount, -1) != 1)
		return;

	if (fDestroy != NULL && fInstance != NULL)
		fDestroy(fInstance);

	unload_add_on(fImage);
	delete this;
}


}	// namespace BPrivate
