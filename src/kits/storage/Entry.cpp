/*
 * Copyright 2002-2012, Haiku Inc.
 * Distributed under the terms of the MIT License.
 *
 * Authors:
 *		Tyler Dauwalder
 *		Ingo Weinhold, bonefish@users.sf.net
 *		Dario Casalinuovo
 */


#include <Entry.h>

#include <fcntl.h>
#include <new>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <compat/sys/stat.h>

#include <Directory.h>
#include <Path.h>
#include <SymLink.h>

#include <syscalls.h>
#include <VRefCache.h>

#include "storage_support.h"


using namespace std;


//	#pragma mark - struct entry_ref


void
entry_ref::_AcquireDirSlot()
{
	if (!is_virtual() || virtual_directory == B_INVALID_INO)
		return;

	cache_ticket = BPrivate::VRefCache::Acquire((vref_id)virtual_directory);
	if (cache_ticket == BPrivate::B_INVALID_VREF_TICKET) {
		virtual_device = B_INVALID_DEV;
		virtual_directory = B_INVALID_INO;
	}
}


void
entry_ref::_ReleaseDirSlot()
{
	if (cache_ticket == BPrivate::B_INVALID_VREF_TICKET)
		return;

	BPrivate::VRefCache::Release((vref_id)virtual_directory, cache_ticket);
	cache_ticket = BPrivate::B_INVALID_VREF_TICKET;
}


entry_ref::entry_ref()
	:
	virtual_device(B_INVALID_DEV),
	virtual_directory(B_INVALID_INO),
	name(NULL),
	real_device(B_INVALID_DEV),
	real_directory(B_INVALID_INO),
	cache_ticket(BPrivate::B_INVALID_VREF_TICKET),
	team(-1)
{
}


entry_ref::entry_ref(dev_t dev, ino_t dir, const char* name)
	:
	virtual_device(dev),
	virtual_directory(dir),
	name(NULL),
	real_device(dev),
	real_directory(dir),
	cache_ticket(BPrivate::B_INVALID_VREF_TICKET),
	team(getpid())
{
	set_name(name);

	// A physical ref carries real (dev, dir) directly, so the ctor args are
	// the real identity — keep them. Only a virtual ref (sentinel device)
	// carries sentinel+vref_id and must resolve real_* via the vref cache;
	// it stays B_INVALID if resolution fails (so an unresolvable ref never
	// masquerades as a valid identity in operator==). Capture virtual-ness
	// before _AcquireDirSlot, which clears virtual_* on a failed acquire.
	bool wasVirtual = is_virtual();
	_AcquireDirSlot();

	if (!wasVirtual)
		return;

	real_device = B_INVALID_DEV;
	real_directory = B_INVALID_INO;

	if (cache_ticket == BPrivate::B_INVALID_VREF_TICKET)
		return;

	int fd = BPrivate::VRefCache::OpenPath((vref_id)dir);
	if (fd < 0)
		return;

	struct stat st;
	if (fstat(fd, &st) == 0) {
		real_device = st.st_dev;
		real_directory = st.st_ino;
	}
	close(fd);
}


entry_ref::entry_ref(int entryFd, const char* name)
	:
	virtual_device(B_INVALID_DEV),
	virtual_directory(B_INVALID_INO),
	name(NULL),
	real_device(B_INVALID_DEV),
	real_directory(B_INVALID_INO),
	cache_ticket(BPrivate::B_INVALID_VREF_TICKET),
	team(-1)
{
	struct stat st;
	if (fstat(entryFd, &st) == 0) {
		real_device = st.st_dev;
		real_directory = st.st_ino;
	}

	BPrivate::vref_handle h = BPrivate::VRefCache::AcquireFromFd(entryFd);
	if (h.id < 0)
		return;

	virtual_device = get_vref_dev();
	virtual_directory = h.id;
	cache_ticket = h.ticket;
	set_name(name);
	team = getpid();
}


entry_ref::entry_ref(const node_ref& ref, const char* name)
	:
	virtual_device(ref.vdevice()),
	virtual_directory(ref.vnode()),
	name(NULL),
	real_device(ref.real_device),
	real_directory(ref.real_node),
	cache_ticket(BPrivate::B_INVALID_VREF_TICKET),
	team(getpid())
{
	set_name(name);
	_AcquireDirSlot();
}


entry_ref::entry_ref(const entry_ref& ref)
	:
	virtual_device(ref.virtual_device),
	virtual_directory(ref.virtual_directory),
	name(NULL),
	real_device(ref.real_device),
	real_directory(ref.real_directory),
	cache_ticket(BPrivate::B_INVALID_VREF_TICKET),
	team(ref.team)
{
	set_name(ref.name);
	_AcquireDirSlot();
}


entry_ref::~entry_ref()
{
	free(name);
	_ReleaseDirSlot();
}


void
entry_ref::set_to(dev_t dev, ino_t dir, const char* name)
{
	*this = entry_ref(dev, dir, name);
}


status_t
entry_ref::set_name(const char* name)
{
	free(this->name);

	if (name == NULL) {
		this->name = NULL;
	} else {
		this->name = strdup(name);
		if (!this->name)
			return B_NO_MEMORY;
	}

	return B_OK;
}


dev_t
entry_ref::vdevice() const
{
	return virtual_device;
}


ino_t
entry_ref::vdirectory() const
{
	return virtual_directory;
}


dev_t
entry_ref::device() const
{
	return real_device;
}


ino_t
entry_ref::directory() const
{
	return real_directory;
}


status_t
entry_ref::init_check() const
{
	if (virtual_device == B_INVALID_DEV && virtual_directory == B_INVALID_INO)
		return B_ENTRY_NOT_FOUND;
	return B_OK;
}


bool
entry_ref::is_virtual() const
{
	dev_t dev = get_vref_dev();
	return dev != B_INVALID_DEV && virtual_device == dev;
}


vref_id
entry_ref::id() const
{
	if (is_virtual())
		return (vref_id)virtual_directory;
	return B_BAD_VALUE;
}


void
entry_ref::unset()
{
	// operator= handles releasing the old vref; releasing here would
	// double-release.
	*this = entry_ref();
}


bool
entry_ref::operator==(const entry_ref& ref) const
{
	bool sameName = name == ref.name
		|| (name != NULL && ref.name != NULL && strcmp(name, ref.name) == 0);
	if (!sameName)
		return false;

	return real_device == ref.real_device && real_directory == ref.real_directory;
}


bool
entry_ref::operator!=(const entry_ref& ref) const
{
	return !(*this == ref);
}


entry_ref&
entry_ref::operator=(const entry_ref& ref)
{
	if (this == &ref)
		return *this;

	dev_t oldDevice = virtual_device;
	ino_t oldDirectory = virtual_directory;
	uint64 oldTicket = cache_ticket;

	virtual_device = ref.virtual_device;
	virtual_directory = ref.virtual_directory;
	set_name(ref.name);
	team = ref.team;
	real_device = ref.real_device;
	real_directory = ref.real_directory;
	cache_ticket = BPrivate::B_INVALID_VREF_TICKET;

	_AcquireDirSlot();

	if (oldDevice == get_vref_dev() && oldDirectory != B_INVALID_INO
		&& oldTicket != BPrivate::B_INVALID_VREF_TICKET) {
		BPrivate::VRefCache::Release((vref_id)oldDirectory, oldTicket);
	}

	return *this;
}


//	#pragma mark - BEntry


BEntry::BEntry()
	:
	fDirFd(-1),
	fName(NULL),
	fCStatus(B_NO_INIT)
{
}


BEntry::BEntry(const BDirectory* dir, const char* path, bool traverse)
	:
	fDirFd(-1),
	fName(NULL),
	fCStatus(B_NO_INIT)
{
	SetTo(dir, path, traverse);
}


BEntry::BEntry(const entry_ref* ref, bool traverse)
	:
	fDirFd(-1),
	fName(NULL),
	fCStatus(B_NO_INIT)
{
	SetTo(ref, traverse);
}


BEntry::BEntry(const char* path, bool traverse)
	:
	fDirFd(-1),
	fName(NULL),
	fCStatus(B_NO_INIT)
{
	SetTo(path, traverse);
}


BEntry::BEntry(const BEntry& entry)
	:
	fDirFd(-1),
	fName(NULL),
	fCStatus(B_NO_INIT)
{
	*this = entry;
}


BEntry::~BEntry()
{
	Unset();
}


status_t
BEntry::InitCheck() const
{
	return fCStatus;
}


bool
BEntry::Exists() const
{
	// just stat the beast
	struct stat st;
	return GetStat(&st) == B_OK;
}


const char*
BEntry::Name() const
{
	if (fCStatus != B_OK)
		return NULL;

	return fName;
}


status_t
BEntry::SetTo(const BDirectory* dir, const char* path, bool traverse)
{
	// check params
	if (!dir)
		return (fCStatus = B_BAD_VALUE);
	if (path && path[0] == '\0')	// R5 behaviour
		path = NULL;

	// if path is absolute, let the path-only SetTo() do the job
	if (BPrivate::Storage::is_absolute_path(path))
		return SetTo(path, traverse);

	Unset();

	if (dir->InitCheck() != B_OK)
		fCStatus = B_BAD_VALUE;

	// dup() the dir's FD and let set() do the rest
	int dirFD = _kern_dup(dir->get_fd());
	if (dirFD < 0)
		return (fCStatus = dirFD);
	return (fCStatus = _SetTo(dirFD, path, traverse));
}


status_t
BEntry::SetTo(const entry_ref* ref, bool traverse)
{
	Unset();
	if (ref == NULL)
		return (fCStatus = B_BAD_VALUE);

	// if ref-name is absolute, let the path-only SetTo() do the job
	if (BPrivate::Storage::is_absolute_path(ref->name))
		return SetTo(ref->name, traverse);

	// open the directory and let set() do the rest
	int dirFD = _kern_open_dir_entry_ref(ref->vdevice(), ref->vdirectory(), NULL);

	// A directory we may search but not read still resolves entries.
	if (dirFD == B_PERMISSION_DENIED && ref->is_virtual())
		dirFD = BPrivate::VRefCache::OpenPath((vref_id)ref->vdirectory());

	if (dirFD < 0)
		return (fCStatus = dirFD);
	return (fCStatus = _SetTo(dirFD, ref->name, traverse));
}


status_t
BEntry::SetTo(const char* path, bool traverse)
{
	Unset();
	// check the argument
	if (!path)
		return (fCStatus = B_BAD_VALUE);
	return (fCStatus = _SetTo(AT_FDCWD, path, traverse));
}


void
BEntry::Unset()
{
	// Close the directory
	if (fDirFd >= 0)
		_kern_close(fDirFd);

	// Free our leaf name
	free(fName);

	fDirFd = -1;
	fDirRef.unset();
	fName = NULL;
	fCStatus = B_NO_INIT;
}


status_t
BEntry::GetRef(entry_ref* ref) const
{
	if (fCStatus != B_OK)
		return B_NO_INIT;

	if (ref == NULL)
		return B_BAD_VALUE;

	struct stat st;
	status_t error = _kern_read_stat(fDirFd, NULL, false, &st,
		sizeof(struct stat));
	if (error == B_OK)
		*ref = entry_ref(fDirRef, fName);

	return error;
}


status_t
BEntry::GetPath(BPath* path) const
{
	if (fCStatus != B_OK)
		return B_NO_INIT;

	if (path == NULL)
		return B_BAD_VALUE;

	return path->SetTo(this);
}


status_t
BEntry::GetParent(BEntry* entry) const
{
	// check parameter and initialization
	if (fCStatus != B_OK)
		return B_NO_INIT;
	if (entry == NULL)
		return B_BAD_VALUE;

	// check whether we are the root directory
	// It is sufficient to check whether our leaf name is ".".
	if (strcmp(fName, ".") == 0)
		return B_ENTRY_NOT_FOUND;

	// open the parent directory
	char leafName[B_FILE_NAME_LENGTH];
	int parentFD = _kern_open_parent_dir(fDirFd, leafName, B_FILE_NAME_LENGTH);
	if (parentFD < 0)
		return parentFD;

	// set close on exec flag on dir FD
	fcntl(parentFD, F_SETFD, FD_CLOEXEC);

	// init the entry
	entry->Unset();
	entry->fDirFd = parentFD;
	entry->fDirRef = node_ref(parentFD);

	entry->fCStatus = entry->_SetName(leafName);
	if (entry->fCStatus != B_OK)
		entry->Unset();
	return entry->fCStatus;
}


status_t
BEntry::GetParent(BDirectory* dir) const
{
	// check initialization and parameter
	if (fCStatus != B_OK)
		return B_NO_INIT;
	if (dir == NULL)
		return B_BAD_VALUE;
	// check whether we are the root directory
	// It is sufficient to check whether our leaf name is ".".
	if (strcmp(fName, ".") == 0)
		return B_ENTRY_NOT_FOUND;

	BEntry parent;
	entry_ref ref;
	status_t ret = GetParent(&parent);
	if (ret != B_OK)
		return ret;

	ret = parent.GetRef(&ref);
	if (ret != B_OK)
		return ret;

	return dir->SetTo(&ref);
}


status_t
BEntry::GetName(char* buffer) const
{
	if (fCStatus != B_OK)
		return B_NO_INIT;
	if (buffer == NULL)
		return B_BAD_VALUE;

	// API requires caller to provide at least B_FILE_NAME_LENGTH+1 bytes;
	// use strlcpy as a safety net against oversized names.
	strlcpy(buffer, fName, B_FILE_NAME_LENGTH + 1);
	return B_OK;
}


status_t
BEntry::GetNodeRef(node_ref* ref) const
{
	if (fCStatus != B_OK)
		return B_NO_INIT;

	if (ref == NULL)
		return B_BAD_VALUE;

	// TODO(vref->path): when path-backed handles land, restore the full
	// stat + re-open liveness check that was here — path refs can go stale
	// on any rename, unlike vref (fd-backed, inode kept alive) or fh
	// (survives rename but not unlink).
	// Special files are identified with O_PATH: opening a device needs
	// permission (fresh /dev nodes are 0600 until udev widens them) and
	// has side effects. Files and directories keep a readable open, since
	// the vref reopens with the mode it was created with.
	int openMode = O_RDONLY | O_NONBLOCK | O_NOTRAVERSE;
	struct stat st;
	if (fstatat(fDirFd >= 0 ? fDirFd : AT_FDCWD, fName, &st,
			AT_SYMLINK_NOFOLLOW) == 0
		&& (S_ISCHR(st.st_mode) || S_ISBLK(st.st_mode)
			|| S_ISFIFO(st.st_mode) || S_ISSOCK(st.st_mode))) {
		openMode = O_PATH | O_NOTRAVERSE;
	}
	int tempFd = _kern_open(fDirFd, fName, openMode, 0);
	if (tempFd < 0)
		return tempFd;

	*ref = node_ref(tempFd);
	close(tempFd);
	return B_OK;
}


status_t
BEntry::Rename(const char* path, bool clobber)
{
	// check parameter and initialization
	if (path == NULL)
		return B_BAD_VALUE;
	if (fCStatus != B_OK)
		return B_NO_INIT;
	// get an entry representing the target location
	BEntry target;
	status_t error;
	if (BPrivate::Storage::is_absolute_path(path)) {
		error = target.SetTo(path);
	} else {
		int dirFD = _kern_dup(fDirFd);
		if (dirFD < 0)
			return dirFD;
		// init the entry
		error = target.fCStatus = target._SetTo(dirFD, path, false);
	}
	if (error != B_OK)
		return error;
	return _Rename(target, clobber);
}


status_t
BEntry::MoveTo(BDirectory* dir, const char* path, bool clobber)
{
	// check parameters and initialization
	if (fCStatus != B_OK)
		return B_NO_INIT;
	if (dir == NULL)
		return B_BAD_VALUE;
	if (dir->InitCheck() != B_OK)
		return B_BAD_VALUE;
	// NULL path simply means move without renaming
	if (path == NULL)
		path = fName;
	// get an entry representing the target location
	BEntry target;
	status_t error = target.SetTo(dir, path);
	if (error != B_OK)
		return error;
	return _Rename(target, clobber);
}


status_t
BEntry::Remove()
{
	if (fCStatus != B_OK)
		return B_NO_INIT;

	if (IsDirectory())
		return _kern_remove_dir(fDirFd, fName);

	return _kern_unlink(fDirFd, fName);
}


bool
BEntry::operator==(const BEntry& item) const
{
	// First check statuses
	if (this->InitCheck() != B_OK && item.InitCheck() != B_OK) {
		return true;
	} else if (this->InitCheck() == B_OK && item.InitCheck() == B_OK) {

		// Directories don't compare well directly, so we'll
		// compare entry_refs instead
		entry_ref ref1, ref2;
		if (this->GetRef(&ref1) != B_OK)
			return false;
		if (item.GetRef(&ref2) != B_OK)
			return false;
		return (ref1 == ref2);

	} else {
		return false;
	}

}


bool
BEntry::operator!=(const BEntry& item) const
{
	return !(*this == item);
}


BEntry&
BEntry::operator=(const BEntry& item)
{
	if (this == &item)
		return *this;

	Unset();
	if (item.fCStatus == B_OK) {
		fDirFd = _kern_dup(item.fDirFd);
		if (fDirFd >= 0) {
#if 0
			/* VOS_ENTRY_OWN_VREF: each BEntry owns a distinct vref for its
			 * fDirFd. Blocked on create_vref() transferring fd ownership to
			 * nexus — fDirFd would become invalid after node_ref(fDirFd).
			 * Needs node_ref(open_vref(existing_id)) pattern instead, or a
			 * dedicated ctor that acquires without consuming the fd. */
			fDirRef = node_ref(fDirFd);
#else
			fDirRef = item.fDirRef;
#endif
			fCStatus = _SetName(item.fName);
		} else
			fCStatus = fDirFd;

		if (fCStatus != B_OK)
			Unset();
	}

	return *this;
}


void BEntry::_PennyEntry1(){}
void BEntry::_PennyEntry2(){}
void BEntry::_PennyEntry3(){}
void BEntry::_PennyEntry4(){}
void BEntry::_PennyEntry5(){}
void BEntry::_PennyEntry6(){}


/*!	Updates the BEntry with the data from the stat structure according
	to the \a what mask.

	\param st The stat structure to set.
	\param what A mask

	\returns A status code.
	\retval B_OK Everything went fine.
	\retval B_FILE_ERROR There was an error writing to the BEntry object.
*/
status_t
BEntry::set_stat(struct stat& st, uint32 what)
{
	if (fCStatus != B_OK)
		return B_FILE_ERROR;

	return _kern_write_stat(fDirFd, fName, false, &st, sizeof(struct stat),
		what);
}


/*!	Sets the entry to point to the entry specified by the path \a path
	relative to the given directory.

	If \a traverse is \c true and the given entry is a symbolic link, the
	object is recursively set to point to the entry pointed to by the symlink.

	If \a path is an absolute path, \a dirFD is ignored.

	If \a dirFD is -1, \a path is considered relative to the current directory
	(unless it is an absolute path).

	The ownership of the file descriptor \a dirFD is transferred to the
	method, regardless of whether it succeeds or fails. The caller must not
	close the FD afterwards.

	\param dirFD File descriptor of a directory relative to which path is to
		be considered. May be AT_FDCWD if the current directory shall be considered.
	\param path Pointer to a path relative to the given directory.
	\param traverse If \c true and the given entry is a symbolic link, the
		object is recursively set to point to the entry linked to by the
		symbolic link.

	\returns \c B_OK on success, or an error code on failure.
*/
status_t
BEntry::_SetTo(int dirFD, const char* path, bool traverse)
{
	bool requireConcrete = false;
	FDCloser fdCloser(dirFD);
	char tmpPath[B_PATH_NAME_LENGTH];
	char leafName[B_FILE_NAME_LENGTH];
	int32 linkLimit = B_MAX_SYMLINKS;
	while (true) {
		if (!path || strcmp(path, ".") == 0) {
			// "."
			// if no dir FD is supplied, we need to open the current directory
			// first
			if (dirFD < 0) {
				dirFD = _kern_open_dir(-1, ".");
				if (dirFD < 0)
					return dirFD;
				fdCloser.SetTo(dirFD);
			}
			// get the parent directory
			int parentFD = _kern_open_parent_dir(dirFD, leafName,
				B_FILE_NAME_LENGTH);
			if (parentFD < 0)
				return parentFD;
			dirFD = parentFD;
			fdCloser.SetTo(dirFD);
			break;
		} else if (strcmp(path, "..") == 0) {
			// ".."
			// open the parent directory
			int parentFD = _kern_open_dir(dirFD, "..");
			if (parentFD < 0)
				return parentFD;
			dirFD = parentFD;
			fdCloser.SetTo(dirFD);
			// get the parent's parent directory
			parentFD = _kern_open_parent_dir(dirFD, leafName,
				B_FILE_NAME_LENGTH);
			if (parentFD < 0)
				return parentFD;
			dirFD = parentFD;
			fdCloser.SetTo(dirFD);
			break;
		} else {
			// an ordinary path; analyze it
			char dirPath[B_PATH_NAME_LENGTH];
			status_t error = BPrivate::Storage::parse_path(path, dirPath,
				leafName);
			if (error != B_OK)
				return error;
			// special case: root directory ("/")
			if (leafName[0] == '\0' && dirPath[0] == '/')
				strcpy(leafName, ".");
			if (leafName[0] == '\0') {
				// the supplied path is already a leaf
				error = BPrivate::Storage::check_entry_name(dirPath);
				if (error != B_OK)
					return error;
				strcpy(leafName, dirPath);
				// if no directory was given, we need to open the current dir
				// now
				if (dirFD < 0) {
					char* cwd = getcwd(tmpPath, B_PATH_NAME_LENGTH);
					if (!cwd)
						return B_ERROR;
					dirFD = _kern_open_dir(-1, cwd);
					if (dirFD < 0)
						return dirFD;
					fdCloser.SetTo(dirFD);
				}
			} else if (strcmp(leafName, ".") == 0
					|| strcmp(leafName, "..") == 0) {
				// We have to resolve this to get the entry name. Just open
				// the dir and let the next iteration deal with it.
				dirFD = _kern_open_dir(-1, path);
				if (dirFD < 0)
					return dirFD;
				fdCloser.SetTo(dirFD);
				path = NULL;
				continue;
			} else {
				int parentFD = _kern_open_dir(dirFD, dirPath);
				if (parentFD < 0)
					return parentFD;
				dirFD = parentFD;
				fdCloser.SetTo(dirFD);
			}
			// traverse symlinks, if desired
			if (!traverse)
				break;
			struct stat st;
			error = _kern_read_stat(dirFD, leafName, false, &st,
				sizeof(struct stat));
			if (error == B_ENTRY_NOT_FOUND && !requireConcrete) {
				// that's fine -- the entry is abstract and was not target of
				// a symlink we resolved
				break;
			}
			if (error != B_OK)
				return error;
			// the entry is concrete
			if (!S_ISLNK(st.st_mode))
				break;
			requireConcrete = true;
			// we need to traverse the symlink
			if (--linkLimit < 0)
				return B_LINK_LIMIT;
			size_t bufferSize = B_PATH_NAME_LENGTH - 1;
			error = _kern_read_link(dirFD, leafName, tmpPath, &bufferSize);
			if (error < 0)
				return error;
			if (bufferSize >= B_PATH_NAME_LENGTH)
				return B_NAME_TOO_LONG;
			tmpPath[bufferSize] = '\0';
			path = tmpPath;
			// next round...
		}
	}

	// set close on exec flag on dir FD
	fcntl(dirFD, F_SETFD, FD_CLOEXEC);

	// set the result
	status_t error = _SetName(leafName);
	if (error != B_OK)
		return error;
	fdCloser.Detach();
	fDirFd = dirFD;
	fDirRef = node_ref(fDirFd);
	return B_OK;
}


/*!	Handles string allocation, deallocation, and copying for the
	leaf name of the entry.

	\param name The leaf \a name of the entry.

	\returns A status code.
	\retval B_OK Everything went fine.
	\retval B_BAD_VALUE \a name is \c NULL.
	\retval B_NO_MEMORY Ran out of memory trying to allocate \a name.
*/
status_t
BEntry::_SetName(const char* name)
{
	if (name == NULL)
		return B_BAD_VALUE;

	free(fName);

	fName = strdup(name);
	if (fName == NULL)
		return B_NO_MEMORY;

	return B_OK;
}


/*!	Renames the entry referred to by this object to the location
	specified by \a target.

	If an entry exists at the target location, the method fails, unless
	\a clobber is \c true, in which case that entry is overwritten (doesn't
	work for non-empty directories, though).

	If the operation was successful, this entry is made a clone of the
	supplied one and the supplied one is uninitialized.

	\param target The entry specifying the target location.
	\param clobber If \c true, the an entry existing at the target location
		   will be overwritten.

	\return \c B_OK, if everything went fine, another error code otherwise.
*/
status_t
BEntry::_Rename(BEntry& target, bool clobber)
{
	// check, if there's an entry in the way
	if (target.Exists()) {
		if (!clobber)
			return B_FILE_EXISTS;
		// Renaming an entry onto itself is not allowed.
		struct stat srcSt, dstSt;
		if (_kern_read_stat(fDirFd, fName, false, &srcSt, sizeof(srcSt)) == B_OK
			&& _kern_read_stat(target.fDirFd, target.fName, false, &dstSt,
				sizeof(dstSt)) == B_OK) {
			if (srcSt.st_dev == dstSt.st_dev && srcSt.st_ino == dstSt.st_ino)
				return B_NOT_ALLOWED;
			// On Linux, renaming onto a directory always fails (EISDIR).
			// Haiku removes empty target dirs and returns B_DIRECTORY_NOT_EMPTY
			// for non-empty ones.
			if (S_ISDIR(dstSt.st_mode)) {
				status_t removeErr = _kern_remove_dir(target.fDirFd, target.fName);
				if (removeErr != B_OK)
					return B_DIRECTORY_NOT_EMPTY;
				// Empty dir removed; fall through to rename
			}
		}
	}
	// rename
	status_t error = _kern_rename(fDirFd, fName, target.fDirFd, target.fName);
	if (error == B_OK) {
		Unset();
		fCStatus = target.fCStatus;
		fDirFd = target.fDirFd;
		// TODO __VOS__ check acquire here
		fDirRef = target.fDirRef;
		fName = target.fName;
		target.fCStatus = B_NO_INIT;
		target.fDirFd = -1;
		target.fDirRef.unset();
		target.fName = NULL;
	}
	return error;
}


/*!	Debugging function, dumps the given entry to stdout.

	\param name A pointer to a string to be printed along with the dump for
		   identification purposes.
*/
void
BEntry::_Dump(const char* name)
{
	if (name != NULL) {
		printf("------------------------------------------------------------\n");
		printf("%s\n", name);
		printf("------------------------------------------------------------\n");
	}

	printf("fCStatus == %" B_PRId32 "\n", fCStatus);

	struct stat st;
	if (fDirFd != -1
		&& _kern_read_stat(fDirFd, NULL, false, &st,
				sizeof(struct stat)) == B_OK) {
		printf("dir.device == %" B_PRIdDEV "\n", st.st_dev);
		printf("dir.inode  == %" B_PRIdINO "\n", st.st_ino);
	} else {
		printf("dir == NullFd\n");
	}

	printf("leaf == '%s'\n", fName);
	printf("\n");

}


status_t
BEntry::_GetStat(struct stat* st) const
{
	if (fCStatus != B_OK)
		return B_NO_INIT;

	return _kern_read_stat(fDirFd, fName, false, st, sizeof(struct stat));
}


status_t
BEntry::_GetStat(struct stat_beos* st) const
{
	struct stat newStat;
	status_t error = _GetStat(&newStat);
	if (error != B_OK)
		return error;

	convert_to_stat_beos(&newStat, st);
	return B_OK;
}


// #pragma mark -


status_t
get_ref_for_path(const char* path, entry_ref* ref)
{
	status_t error = path && ref ? B_OK : B_BAD_VALUE;
	if (error == B_OK) {
		BEntry entry(path);
		error = entry.InitCheck();
		if (error == B_OK)
			error = entry.GetRef(ref);
	}
	return error;
}


bool
operator<(const entry_ref& a, const entry_ref& b)
{
	if (a.device() != b.device())
		return (int64)a.device() < (int64)b.device();
	if (a.directory() != b.directory())
		return (int64)a.directory() < (int64)b.directory();
	if (a.name == NULL)
		return b.name != NULL;
	if (b.name == NULL)
		return false;
	return strcmp(a.name, b.name) < 0;
}


#ifdef __VOS__
status_t
BEntry::GetStat(struct stat* st) const
{
	return _GetStat(st);
}


status_t
BEntry::GetStatX(struct statx* stx) const
{
	if (fCStatus != B_OK)
		return B_NO_INIT;
	return _kern_read_statx(fDirFd, fName, false,
		STATX_BASIC_STATS | STATX_BTIME, stx);
}
#endif


// #pragma mark - symbol versions


#ifndef __VOS__
#ifdef HAIKU_TARGET_PLATFORM_LIBBE_TEST
#	if __GNUC__ == 2	// gcc 2

	B_DEFINE_SYMBOL_VERSION("_GetStat__C6BEntryP4stat",
		"GetStat__C6BEntryP4stat@@LIBBE_TEST");

#	else	// gcc 4

	// Haiku GetStat()
	B_DEFINE_SYMBOL_VERSION("_ZNK6BEntry8_GetStatEP4stat",
		"_ZNK6BEntry7GetStatEP4stat@@LIBBE_TEST");

#	endif	// gcc 4
#else	// !HAIKU_TARGET_PLATFORM_LIBBE_TEST
#	if __GNUC__ == 2	// gcc 2

	// BeOS compatible GetStat()
	B_DEFINE_SYMBOL_VERSION("_GetStat__C6BEntryP9stat_beos",
		"GetStat__C6BEntryP4stat@LIBBE_BASE");

	// Haiku GetStat()
	B_DEFINE_SYMBOL_VERSION("_GetStat__C6BEntryP4stat",
		"GetStat__C6BEntryP4stat@@LIBBE_1_ALPHA1");

#	else	// gcc 4

	// BeOS compatible GetStat()
	B_DEFINE_SYMBOL_VERSION("_ZNK6BEntry8_GetStatEP9stat_beos",
		"_ZNK6BEntry7GetStatEP4stat@LIBBE_BASE");

	// Haiku GetStat()
	B_DEFINE_SYMBOL_VERSION("_ZNK6BEntry8_GetStatEP4stat",
		"_ZNK6BEntry7GetStatEP4stat@@LIBBE_1_ALPHA1");

#	endif	// gcc 4
#endif	// !HAIKU_TARGET_PLATFORM_LIBBE_TEST
#endif
