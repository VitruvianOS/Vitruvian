/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Copyright 2002-2009, Haiku Inc.
 * Distributed under the terms of the MIT License.
 *
 * Authors:
 *		Tyler Dauwalder
 *		Ingo Weinhold, bonefish@users.sf.net
 *		Axel Dörfler, axeld@pinc-software.de
 */


#include "storage_support.h"

#include <fcntl.h>
#include <stdlib.h>
#include <string.h>

#include <compat/sys/stat.h>

#include <Directory.h>
#include <Entry.h>
#include <File.h>
#include <fs_info.h>
#include <Path.h>
#include <SymLink.h>

#include <sys/stat.h>
#include <syscalls.h>
#include <umask.h>


// Linux's open() doesn't enforce O_DIRECTORY here; fstat to match
// Haiku's _kern_open_dir_entry_ref semantics.
static status_t
_validate_directory_fd(int fd)
{
	struct stat st;
	if (fstat(fd, &st) != 0)
		return B_FILE_ERROR;
	if (!S_ISDIR(st.st_mode))
		return B_NOT_A_DIRECTORY;
	return B_OK;
}


BDirectory::BDirectory()
	:
	fDentLastOffset(0),
	fDirFd(-1),
	fDentBuffer(NULL),
	fDentBytes(0),
	fDentPos(0)
{
}


BDirectory::BDirectory(const BDirectory& dir)
	:
	fDentLastOffset(0),
	fDirFd(-1),
	fDentBuffer(NULL),
	fDentBytes(0),
	fDentPos(0)
{
	*this = dir;
}


BDirectory::BDirectory(const entry_ref* ref)
	:
	fDentLastOffset(0),
	fDirFd(-1),
	fDentBuffer(NULL),
	fDentBytes(0),
	fDentPos(0)
{
	SetTo(ref);
}


BDirectory::BDirectory(const node_ref* nref)
	:
	fDentLastOffset(0),
	fDirFd(-1),
	fDentBuffer(NULL),
	fDentBytes(0),
	fDentPos(0)
{
	SetTo(nref);
}


BDirectory::BDirectory(const BEntry* entry)
	:
	fDentLastOffset(0),
	fDirFd(-1),
	fDentBuffer(NULL),
	fDentBytes(0),
	fDentPos(0)
{
	SetTo(entry);
}


BDirectory::BDirectory(const char* path)
	:
	fDentLastOffset(0),
	fDirFd(-1),
	fDentBuffer(NULL),
	fDentBytes(0),
	fDentPos(0)
{
	SetTo(path);
}


BDirectory::BDirectory(const BDirectory* dir, const char* path)
	:
	fDentLastOffset(0),
	fDirFd(-1),
	fDentBuffer(NULL),
	fDentBytes(0),
	fDentPos(0)
{
	SetTo(dir, path);
}


BDirectory::~BDirectory()
{
	// Also called by the BNode destructor, but we rather try to avoid
	// problems with calling virtual functions in the base class destructor.
	// Depending on the compiler implementation an object may be degraded to
	// an object of the base class after the destructor of the derived class
	// has been executed.
	close_fd();
}


status_t
BDirectory::SetTo(const entry_ref* ref)
{
	// open node
	status_t error = _SetTo(ref, true);
	if (error != B_OK)
		return error;

	// reuse the fd _SetTo already opened — dup so fFd and fDirFd are independent
	fDirFd = _kern_dup(fFd);
	if (fDirFd < 0) {
		Unset();
		return (fCStatus = fDirFd);
	}

	error = _validate_directory_fd(fDirFd);
	if (error != B_OK) {
		Unset();
		return (fCStatus = error);
	}

	fDirRef = node_ref(fDirFd);
	fCStatus = B_OK;
	fcntl(fDirFd, F_SETFD, FD_CLOEXEC);

	return B_OK;
}


status_t
BDirectory::SetTo(const node_ref* nref)
{
	Unset();
	status_t error = (nref ? B_OK : B_BAD_VALUE);
	if (error == B_OK) {
		entry_ref ref(nref->vdevice(), nref->vnode(), ".");
		error = SetTo(&ref);
	}
	set_status(error);
	return error;
}


status_t
BDirectory::SetTo(const BEntry* entry)
{
	if (!entry) {
		Unset();
		return (fCStatus = B_BAD_VALUE);
	}

	// open node
	status_t error = _SetTo(entry->fDirFd, entry->fName, true);
	if (error != B_OK)
		return error;

	fDirFd = _kern_dup(fFd);
	if (fDirFd < 0) {
		Unset();
		return (fCStatus = fDirFd);
	}

	error = _validate_directory_fd(fDirFd);
	if (error != B_OK) {
		Unset();
		return (fCStatus = error);
	}

	fDirRef = node_ref(fDirFd);
	fcntl(fDirFd, F_SETFD, FD_CLOEXEC);

	return B_OK;
}


status_t
BDirectory::SetTo(const char* path)
{
	// open node
	status_t error = _SetTo(AT_FDCWD, path, true);
	if (error != B_OK)
		return error;

	fDirFd = _kern_dup(fFd);
	if (fDirFd < 0) {
		Unset();
		return (fCStatus = fDirFd);
	}

	error = _validate_directory_fd(fDirFd);
	if (error != B_OK) {
		Unset();
		return (fCStatus = error);
	}

	fDirRef = node_ref(fDirFd);
	fcntl(fDirFd, F_SETFD, FD_CLOEXEC);

	return B_OK;
}


status_t
BDirectory::SetTo(const BDirectory* dir, const char* path)
{
	if (!dir || !path || BPrivate::Storage::is_absolute_path(path)) {
		Unset();
		return (fCStatus = B_BAD_VALUE);
	}

	int dirFD = dir->fDirFd;
	if (dir == this) {
		// prevent that our file descriptor goes away in _SetTo()
		fDirFd = -1;
	}

	// open node
	status_t error = _SetTo(dirFD, path, true);
	if (error != B_OK)
		return error;

	if (dir == this)
		_kern_close(dirFD);

	fDirFd = _kern_dup(fFd);
	if (fDirFd < 0) {
		Unset();
		return (fCStatus = fDirFd);
	}

	error = _validate_directory_fd(fDirFd);
	if (error != B_OK) {
		Unset();
		return (fCStatus = error);
	}

	fDirRef = node_ref(fDirFd);
	fcntl(fDirFd, F_SETFD, FD_CLOEXEC);

	return B_OK;
}


status_t
BDirectory::GetEntry(BEntry* entry) const
{
	if (!entry)
		return B_BAD_VALUE;
	if (InitCheck() != B_OK)
		return B_NO_INIT;

	entry_ref ref(fDirRef, NULL);
	return entry->SetTo(&ref);
}


status_t
BDirectory::GetRef(entry_ref* ref) const
{
	if (!ref)
		return B_BAD_VALUE;
	if (InitCheck() != B_OK)
		return B_NO_INIT;

	char name[B_FILE_NAME_LENGTH];
	int parentFd = _kern_open_parent_dir(fDirFd, name, sizeof(name));
	if (parentFd < 0)
		return parentFd;

	node_ref parentRef(parentFd);
	close(parentFd);

	*ref = entry_ref(parentRef, name);
	return B_OK;
}


bool
BDirectory::IsRootDirectory() const
{
	node_ref ref;
	if (GetNodeRef(&ref) != B_OK)
		return false;
	fs_info info;
	if (fs_stat_dev(ref.device(), &info) != 0)
		return false;
	return ref.node() == info.root;
}


status_t
BDirectory::FindEntry(const char* path, BEntry* entry, bool traverse) const
{
	if (path == NULL || entry == NULL)
		return B_BAD_VALUE;

	entry->Unset();

	// init a potentially abstract entry
	status_t status;
	if (InitCheck() == B_OK)
		status = entry->SetTo(this, path, traverse);
	else
		status = entry->SetTo(path, traverse);

	// fail, if entry is abstract
	if (status == B_OK && !entry->Exists()) {
		status = B_ENTRY_NOT_FOUND;
		entry->Unset();
	}

	return status;
}


bool
BDirectory::Contains(const char* path, int32 nodeFlags) const
{
	// check initialization and parameters
	if (InitCheck() != B_OK)
		return false;
	if (!path)
		return true;	// mimic R5 behavior

	// turn the path into a BEntry and let the other version do the work
	BEntry entry;
	if (BPrivate::Storage::is_absolute_path(path))
		entry.SetTo(path);
	else
		entry.SetTo(this, path);

	return Contains(&entry, nodeFlags);
}


bool
BDirectory::Contains(const BEntry* entry, int32 nodeFlags) const
{
	// check, if the entry exists at all
	if (entry == NULL || !entry->Exists() || InitCheck() != B_OK)
		return false;

	if (nodeFlags != B_ANY_NODE) {
		// test the node kind
		bool result = false;
		if ((nodeFlags & B_FILE_NODE) != 0)
			result = entry->IsFile();
		if (!result && (nodeFlags & B_DIRECTORY_NODE) != 0)
			result = entry->IsDirectory();
		if (!result && (nodeFlags & B_SYMLINK_NODE) != 0)
			result = entry->IsSymLink();
		if (!result)
			return false;
	}

	// If the directory is initialized, get the canonical paths of the dir and
	// the entry and check, if the latter is a prefix of the first one.
	BPath dirPath(this, ".", true);
	BPath entryPath(entry);
	if (dirPath.InitCheck() != B_OK || entryPath.InitCheck() != B_OK)
		return false;

	uint32 dirLen = strlen(dirPath.Path());

	if (!strncmp(dirPath.Path(), entryPath.Path(), dirLen)) {
		// if the paths are identical, return a match to stay consistent with
		// BeOS behavior.
		if (entryPath.Path()[dirLen] == '\0' || entryPath.Path()[dirLen] == '/')
			return true;
	}
	return false;
}


status_t
BDirectory::GetNextEntry(BEntry* entry, bool traverse)
{
	if (entry == NULL)
		return B_BAD_VALUE;

	entry_ref ref;
	status_t status = GetNextRef(&ref);
	if (status != B_OK) {
		entry->Unset();
		return status;
	}

 	return entry->SetTo(&ref, traverse);
}


status_t
BDirectory::GetNextRef(entry_ref* ref)
{
	if (ref == NULL)
		return B_BAD_VALUE;
	if (InitCheck() != B_OK)
		return B_FILE_ERROR;

	static const size_t kDentBufSize = 8192;

	if (fDentBuffer == NULL) {
		fDentBuffer = (char*)malloc(kDentBufSize);
		if (fDentBuffer == NULL)
			return B_NO_MEMORY;
	}

	for (;;) {
		if (fDentPos >= (size_t)fDentBytes) {
			fDentBytes = _kern_read_dents(fDirFd, fDentBuffer, kDentBufSize);
			if (fDentBytes < 0) {
				status_t error = (status_t)fDentBytes;
				fDentBytes = 0;
				fDentPos = 0;
				return error;
			}
			if (fDentBytes == 0)
				return B_ENTRY_NOT_FOUND;
			fDentPos = 0;
		}

		linux_dirent64* entry = (linux_dirent64*)(fDentBuffer + fDentPos);
		fDentPos += entry->d_reclen;
		fDentLastOffset = entry->d_off;

		if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
			continue;

		*ref = entry_ref(fDirRef, entry->d_name);
		return B_OK;
	}
}


int32
BDirectory::GetNextDirents(dirent* buf, size_t bufSize, int32 count)
{
	if (buf == NULL)
		return B_BAD_VALUE;
	if (InitCheck() != B_OK)
		return B_FILE_ERROR;
	if (fDentPos < (size_t)fDentBytes) {
		_kern_seek(fDirFd, fDentLastOffset, SEEK_SET);
		fDentBytes = 0;
		fDentPos = 0;
	}
	return _kern_read_dir(fDirFd, buf, bufSize, count);
}


status_t
BDirectory::Rewind()
{
	if (InitCheck() != B_OK)
		return B_FILE_ERROR;
	fDentBytes = 0;
	fDentPos = 0;
	return _kern_rewind_dir(fDirFd);
}


int32
BDirectory::CountEntries()
{
	status_t error = Rewind();
	if (error != B_OK)
		return error;
	int32 count = 0;
	BPrivate::Storage::LongDirEntry longEntry;
	struct dirent* entry = longEntry.dirent();
	while (error == B_OK) {
		if (GetNextDirents(entry, sizeof(longEntry), 1) != 1)
			break;
		if (strcmp(entry->d_name, ".") != 0 && strcmp(entry->d_name, "..") != 0)
			count++;
	}
	Rewind();
	return (error == B_OK ? count : error);
}


status_t
BDirectory::CreateDirectory(const char* path, BDirectory* dir)
{
	if (!path)
		return B_BAD_VALUE;

	// create the dir
	status_t error = _kern_create_dir(fDirFd, path,
		(S_IRWXU | S_IRWXG | S_IRWXO) & ~__gUmask);
	if (error != B_OK)
		return error;

	if (dir == NULL)
		return B_OK;

	// init the supplied BDirectory
	if (InitCheck() != B_OK || BPrivate::Storage::is_absolute_path(path))
		return dir->SetTo(path);

	return dir->SetTo(this, path);
}


status_t
BDirectory::CreateFile(const char* path, BFile* file, bool failIfExists)
{
	if (!path)
		return B_BAD_VALUE;

	// Let BFile do the dirty job.
	uint32 openMode = B_READ_WRITE | B_CREATE_FILE | B_ERASE_FILE
		| (failIfExists ? B_FAIL_IF_EXISTS : 0);
	BFile tmpFile;
	BFile* realFile = file ? file : &tmpFile;
	status_t error = B_OK;
	if (InitCheck() == B_OK && !BPrivate::Storage::is_absolute_path(path))
		error = realFile->SetTo(this, path, openMode);
	else
		error = realFile->SetTo(path, openMode);
	if (error != B_OK && file) // mimic R5 behavior
		file->Unset();
	return error;
}


status_t
BDirectory::CreateSymLink(const char* path, const char* linkToPath,
	BSymLink* link)
{
	if (!path || !linkToPath)
		return B_BAD_VALUE;

	// create the symlink
	status_t error = _kern_create_symlink(fDirFd, path, linkToPath,
		(S_IRWXU | S_IRWXG | S_IRWXO) & ~__gUmask);
	if (error != B_OK)
		return error;

	if (link == NULL)
		return B_OK;

	// init the supplied BSymLink
	if (InitCheck() != B_OK || BPrivate::Storage::is_absolute_path(path))
		return link->SetTo(path);

	return link->SetTo(this, path);
}


BDirectory&
BDirectory::operator=(const BDirectory& dir)
{
	if (&dir != this) {	// no need to assign us to ourselves
		Unset();
		if (dir.InitCheck() == B_OK)
			SetTo(&dir, ".");
	}
	return *this;
}


status_t
BDirectory::_GetStatFor(const char* path, struct stat* st) const
{
	if (!st)
		return B_BAD_VALUE;
	if (InitCheck() != B_OK)
		return B_NO_INIT;

	if (path != NULL) {
		if (path[0] == '\0')
			return B_ENTRY_NOT_FOUND;
		return _kern_read_stat(fDirFd, path, false, st, sizeof(struct stat));
	}
	return GetStat(st);
}


status_t
BDirectory::_GetStatFor(const char* path, struct stat_beos* st) const
{
	struct stat newStat;
	status_t error = _GetStatFor(path, &newStat);
	if (error != B_OK)
		return error;

	convert_to_stat_beos(&newStat, st);
	return B_OK;
}


// FBC
void BDirectory::_ErectorDirectory1() {}
void BDirectory::_ErectorDirectory2() {}
void BDirectory::_ErectorDirectory3() {}
void BDirectory::_ErectorDirectory4() {}
void BDirectory::_ErectorDirectory5() {}
void BDirectory::_ErectorDirectory6() {}


//! Closes the BDirectory's file descriptor.
void
BDirectory::close_fd()
{
	if (fDirFd >= 0) {
		_kern_close(fDirFd);
		fDirFd = -1;
		fDirRef = node_ref();
	}
	free(fDentBuffer);
	fDentBuffer = NULL;
	fDentBytes = 0;
	fDentPos = 0;
	BNode::close_fd();
}


int
BDirectory::get_fd() const
{
	return fDirFd;
}


//	#pragma mark - C functions


// TODO: Check this method for efficiency.
status_t
create_directory(const char* path, mode_t mode)
{
	if (!path)
		return B_BAD_VALUE;

	// That's the strategy: We start with the first component of the supplied
	// path, create a BPath object from it and successively add the following
	// components. Each time we get a new path, we check, if the entry it
	// refers to exists and is a directory. If it doesn't exist, we try
	// to create it. This goes on, until we're done with the input path or
	// an error occurs.
	BPath dirPath;
	char* component;
	int32 nextComponent;
	do {
		// get the next path component
		status_t error = BPrivate::Storage::parse_first_path_component(path,
			component, nextComponent);
		if (error != B_OK)
			return error;

		// append it to the BPath
		if (dirPath.InitCheck() == B_NO_INIT)	// first component
			error = dirPath.SetTo(component);
		else
			error = dirPath.Append(component);
		delete[] component;
		if (error != B_OK)
			return error;
		path += nextComponent;

		// create a BEntry from the BPath
		BEntry entry;
		error = entry.SetTo(dirPath.Path(), true);
		if (error != B_OK)
			return error;

		// check, if it exists
		if (entry.Exists()) {
			// yep, it exists
			if (!entry.IsDirectory())	// but is no directory
				return B_NOT_A_DIRECTORY;
		} else {
			// it doesn't exist -- create it
			error = _kern_create_dir(AT_FDCWD, dirPath.Path(), mode & ~__gUmask);
			if (error != B_OK)
				return error;
		}
	} while (nextComponent != 0);
	return B_OK;
}


#ifdef __VOS__
status_t
BDirectory::GetStatFor(const char* path, struct stat* st) const
{
	return _GetStatFor(path, st);
}


status_t
BDirectory::GetStatXFor(const char* path, struct statx* stx) const
{
	if (stx == NULL)
		return B_BAD_VALUE;
	if (InitCheck() != B_OK)
		return B_NO_INIT;
	if (path != NULL) {
		if (path[0] == '\0')
			return B_ENTRY_NOT_FOUND;
		return _kern_read_statx(fDirFd, path, false,
			STATX_BASIC_STATS | STATX_BTIME, stx);
	}
	return GetStatX(stx);
}
#endif


// #pragma mark - symbol versions

#ifndef __VOS__
#ifdef HAIKU_TARGET_PLATFORM_LIBBE_TEST
#	if __GNUC__ == 2	// gcc 2

	B_DEFINE_SYMBOL_VERSION("_GetStatFor__C10BDirectoryPCcP4stat",
		"GetStatFor__C10BDirectoryPCcP4stat@@LIBBE_TEST");

#	else	// gcc 4

	B_DEFINE_SYMBOL_VERSION("_ZNK10BDirectory11_GetStatForEPKcP4stat",
		"_ZNK10BDirectory10GetStatForEPKcP4stat@@LIBBE_TEST");

#	endif	// gcc 4
#else	// !HAIKU_TARGET_PLATFORM_LIBBE_TEST
#	if __GNUC__ == 2	// gcc 2

	// BeOS compatible GetStatFor()
	B_DEFINE_SYMBOL_VERSION("_GetStatFor__C10BDirectoryPCcP9stat_beos",
		"GetStatFor__C10BDirectoryPCcP4stat@LIBBE_BASE");

	// Haiku GetStatFor()
	B_DEFINE_SYMBOL_VERSION("_GetStatFor__C10BDirectoryPCcP4stat",
		"GetStatFor__C10BDirectoryPCcP4stat@@LIBBE_1_ALPHA1");

#	else	// gcc 4

	// BeOS compatible GetStatFor()
	B_DEFINE_SYMBOL_VERSION("_ZNK10BDirectory11_GetStatForEPKcP9stat_beos",
		"_ZNK10BDirectory10GetStatForEPKcP4stat@LIBBE_BASE");

	// Haiku GetStatFor()
	B_DEFINE_SYMBOL_VERSION("_ZNK10BDirectory11_GetStatForEPKcP4stat",
		"_ZNK10BDirectory10GetStatForEPKcP4stat@@LIBBE_1_ALPHA1");

#	endif	// gcc 4
#endif	// !HAIKU_TARGET_PLATFORM_LIBBE_TEST
#endif
