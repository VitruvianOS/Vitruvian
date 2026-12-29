/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 */
#ifndef _ADD_ON_DIRECTORIES_H
#define _ADD_ON_DIRECTORIES_H


#include <ObjectList.h>
#include <Path.h>


namespace BPrivate {


status_t FindAddOnDirectories(const char* leafPath, BObjectList<BPath, true>& out,
	bool createMissing = false, bool applySafeMode = true);
	// Appends the add-on directories for leafPath, user ones first, honouring
	// the user add-on and safe mode boot options when applySafeMode is set.


}	// namespace BPrivate


#endif	// _ADD_ON_DIRECTORIES_H
