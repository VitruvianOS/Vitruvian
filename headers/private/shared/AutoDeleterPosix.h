/*
 * Copyright 2020, Haiku, Inc.
 * Distributed under the terms of the MIT License.
 */
#ifndef _AUTO_DELETER_POSIX_H
#define _AUTO_DELETER_POSIX_H


#include <AutoDeleter.h>
#include <dirent.h>
#include <errno.h>
#include <dlfcn.h>
#include <stdio.h>
#include <sys/mman.h>
#include <fs_attr.h>


namespace BPrivate {


typedef CObjectDeleter<FILE, int, fclose> FileCloser;
typedef CObjectDeleter<DIR, int, closedir> DirCloser;
typedef CObjectDeleter<DIR, int, fs_close_attr_dir> AttrDirCloser;
typedef CObjectDeleter<void, int, dlclose> DlCloser;


// MappingDeleter: unmaps a mmap() region, remembering its length.
class MappingDeleter {
public:
	inline MappingDeleter()
		:
		fAddress(MAP_FAILED),
		fLength(0)
	{
	}

	inline MappingDeleter(void* address, size_t length)
		:
		fAddress(address),
		fLength(length)
	{
	}

	inline ~MappingDeleter()
	{
		_Unmap();
	}

	inline void SetTo(void* address, size_t length)
	{
		_Unmap();
		fAddress = address;
		fLength = length;
	}

	inline void Unset()
	{
		_Unmap();
		fAddress = MAP_FAILED;
		fLength = 0;
	}

	inline bool IsSet() const
	{
		return fAddress != MAP_FAILED && fAddress != NULL && fLength != 0;
	}

	inline void* Get() const
	{
		return fAddress;
	}

	inline size_t Length() const
	{
		return fLength;
	}

	inline void* Detach()
	{
		void* address = fAddress;
		fAddress = MAP_FAILED;
		fLength = 0;
		return address;
	}

private:
	MappingDeleter(const MappingDeleter&);
	MappingDeleter& operator=(const MappingDeleter&);

	inline void _Unmap()
	{
		if (IsSet()) {
			int savedErrno = errno;
			munmap(fAddress, fLength);
			errno = savedErrno;
		}
	}

	void*	fAddress;
	size_t	fLength;
};


}


using ::BPrivate::FileCloser;
using ::BPrivate::DirCloser;
using ::BPrivate::AttrDirCloser;
using ::BPrivate::DlCloser;
using ::BPrivate::MappingDeleter;


#endif	// _AUTO_DELETER_POSIX_H
