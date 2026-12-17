/*
 * Copyright 2002-2011 Haiku, Inc. All rights reserved.
 * Distributed under the terms of the MIT License.
 *
 * Authors:
 *		Tyler Dauwalder
 *		Ingo Weinhold, bonefish@users.sf.net
 *		Dario Casalinuovo
 */


#include <Node.h>

#include <errno.h>
#include <fcntl.h>
#include <new>
#include <string.h>
#include <unistd.h>

#include <compat/sys/stat.h>

#include <Directory.h>
#include <Entry.h>
#include <fs_attr.h>
#include <String.h>
#include <TypeConstants.h>

#include <syscalls.h>
#include <VRefCache.h>

#include "storage_support.h"


//	#pragma mark - node_ref


void
node_ref::_AcquireNodeSlot()
{
	if (!is_virtual() || virtual_node == B_INVALID_INO)
		return;

	cache_ticket = BPrivate::VRefCache::Acquire((vref_id)virtual_node);
	if (cache_ticket == BPrivate::B_INVALID_VREF_TICKET) {
		virtual_device = B_INVALID_DEV;
		virtual_node = B_INVALID_INO;
	}
}


void
node_ref::_ReleaseNodeSlot()
{
	if (cache_ticket == BPrivate::B_INVALID_VREF_TICKET)
		return;

	BPrivate::VRefCache::Release((vref_id)virtual_node, cache_ticket);
	cache_ticket = BPrivate::B_INVALID_VREF_TICKET;
}


node_ref::node_ref()
	:
	virtual_device(B_INVALID_DEV),
	virtual_node(B_INVALID_INO),
	real_device(B_INVALID_DEV),
	real_node(B_INVALID_INO),
	cache_ticket(BPrivate::B_INVALID_VREF_TICKET),
	team(-1)
{
}


node_ref::node_ref(dev_t device, ino_t node)
	:
	virtual_device(device),
	virtual_node(node),
	real_device(device),
	real_node(node),
	cache_ticket(BPrivate::B_INVALID_VREF_TICKET),
	team(-1)
{
	// A physical ref carries real (dev, ino) directly, so the ctor args are
	// the real identity — keep them. Only a virtual ref (sentinel device)
	// carries sentinel+vref_id and must resolve real_* via the vref cache;
	// it stays B_INVALID if resolution fails (so an unresolvable ref never
	// masquerades as a valid identity in operator==). Capture virtual-ness
	// before _AcquireNodeSlot, which clears virtual_* on a failed acquire.
	bool wasVirtual = is_virtual();
	_AcquireNodeSlot();

	if (!wasVirtual)
		return;

	real_device = B_INVALID_DEV;
	real_node = B_INVALID_INO;

	if (cache_ticket == BPrivate::B_INVALID_VREF_TICKET)
		return;

	int fd = BPrivate::VRefCache::OpenPath((vref_id)node);
	if (fd < 0)
		return;

	struct stat st;
	if (fstat(fd, &st) == 0) {
		real_device = st.st_dev;
		real_node = st.st_ino;
	}
	close(fd);
}


node_ref::node_ref(int fd)
	:
	virtual_device(B_INVALID_DEV),
	virtual_node(B_INVALID_INO),
	real_device(B_INVALID_DEV),
	real_node(B_INVALID_INO),
	cache_ticket(BPrivate::B_INVALID_VREF_TICKET),
	team(-1)
{
	struct stat st;
	if (fstat(fd, &st) == 0) {
		real_device = st.st_dev;
		real_node = st.st_ino;
	}

	BPrivate::vref_handle h = BPrivate::VRefCache::AcquireFromFd(fd);
	if (h.id < 0)
		return;

	virtual_device = get_vref_dev();
	virtual_node = h.id;
	cache_ticket = h.ticket;
}


node_ref::node_ref(const node_ref& other)
	:
	virtual_device(other.virtual_device),
	virtual_node(other.virtual_node),
	real_device(other.real_device),
	real_node(other.real_node),
	cache_ticket(BPrivate::B_INVALID_VREF_TICKET),
	team(other.team)
{
	_AcquireNodeSlot();
}


node_ref::~node_ref()
{
	_ReleaseNodeSlot();
}


void
node_ref::set_to(dev_t device, ino_t node)
{
	*this = node_ref(device, node);
}


dev_t
node_ref::vdevice() const
{
	return virtual_device;
}


ino_t
node_ref::vnode() const
{
	return virtual_node;
}


dev_t
node_ref::device() const
{
	return real_device;
}


ino_t
node_ref::node() const
{
	return real_node;
}


status_t
node_ref::init_check() const
{
	if (virtual_device == B_INVALID_DEV && virtual_node == B_INVALID_INO)
		return B_ENTRY_NOT_FOUND;
	return B_OK;
}


bool
node_ref::is_virtual() const
{
	dev_t dev = get_vref_dev();
	return dev != B_INVALID_DEV && virtual_device == dev;
}


vref_id
node_ref::id() const
{
	if (!is_virtual())
		return B_BAD_VALUE;
	return (vref_id)virtual_node;
}


void
node_ref::unset()
{
	// operator= handles releasing the old vref; releasing here would
	// double-release.
	*this = node_ref();
}


bool
node_ref::operator==(const node_ref& other) const
{
	return real_device == other.real_device && real_node == other.real_node;
}


bool
node_ref::operator!=(const node_ref& other) const
{
	return !(*this == other);
}


bool
node_ref::operator<(const node_ref& other) const
{
	if (real_device != other.real_device)
		return real_device < other.real_device;
	return real_node < other.real_node;
}


node_ref&
node_ref::operator=(const node_ref& other)
{
	if (this == &other)
		return *this;

	dev_t oldDevice = virtual_device;
	ino_t oldNode = virtual_node;
	uint64 oldTicket = cache_ticket;

	virtual_device = other.virtual_device;
	virtual_node = other.virtual_node;
	team = other.team;
	real_device = other.real_device;
	real_node = other.real_node;
	cache_ticket = BPrivate::B_INVALID_VREF_TICKET;

	_AcquireNodeSlot();

	if (oldDevice == get_vref_dev() && oldNode != B_INVALID_INO
		&& oldTicket != BPrivate::B_INVALID_VREF_TICKET) {
		BPrivate::VRefCache::Release((vref_id)oldNode, oldTicket);
	}

	return *this;
}


//	#pragma mark - BNode


BNode::BNode()
	:
	fFd(-1),
	fAttrFd(-1),
	fCStatus(B_NO_INIT)
{
}


BNode::BNode(const entry_ref* ref)
	:
	fFd(-1),
	fAttrFd(-1),
	fCStatus(B_NO_INIT)
{
	// fCStatus is set by SetTo(), ignore return value
	(void)SetTo(ref);
}


BNode::BNode(const BEntry* entry)
	:
	fFd(-1),
	fAttrFd(-1),
	fCStatus(B_NO_INIT)
{
	// fCStatus is set by SetTo(), ignore return value
	(void)SetTo(entry);
}


BNode::BNode(const char* path)
	:
	fFd(-1),
	fAttrFd(-1),
	fCStatus(B_NO_INIT)
{
	// fCStatus is set by SetTo(), ignore return value
	(void)SetTo(path);
}


BNode::BNode(const BDirectory* dir, const char* path)
	:
	fFd(-1),
	fAttrFd(-1),
	fCStatus(B_NO_INIT)
{
	// fCStatus is set by SetTo(), ignore return value
	(void)SetTo(dir, path);
}


BNode::BNode(const BNode& node)
	:
	fFd(-1),
	fAttrFd(-1),
	fCStatus(B_NO_INIT)
{
	*this = node;
}


BNode::~BNode()
{
	Unset();
}


status_t
BNode::InitCheck() const
{
	return fCStatus;
}


status_t
BNode::SetTo(const entry_ref* ref)
{
	return _SetTo(ref, false);
}


status_t
BNode::SetTo(const BEntry* entry)
{
	if (entry == NULL) {
		Unset();
		return (fCStatus = B_BAD_VALUE);
	}

	return _SetTo(entry->fDirFd, entry->fName, false);
}


status_t
BNode::SetTo(const char* path)
{
	return _SetTo(AT_FDCWD, path, false);
}


status_t
BNode::SetTo(const BDirectory* dir, const char* path)
{
	if (dir == NULL || path == NULL
		|| BPrivate::Storage::is_absolute_path(path)) {
		Unset();
		return (fCStatus = B_BAD_VALUE);
	}

	return _SetTo(dir->fDirFd, path, false);
}


void
BNode::Unset()
{
	close_fd();

	if (fNodeRef.is_virtual())
		fNodeRef.unset();

	fCStatus = B_NO_INIT;
}


status_t
BNode::Lock()
{
	if (fCStatus != B_OK)
		return fCStatus;

	return _kern_lock_node(fFd);
}


status_t
BNode::Unlock()
{
	if (fCStatus != B_OK)
		return fCStatus;

	return _kern_unlock_node(fFd);
}


status_t
BNode::Sync()
{
	return (fCStatus != B_OK) ? B_FILE_ERROR : _kern_fsync(fFd);
}


ssize_t
BNode::WriteAttr(const char* attr, type_code type, off_t offset,
	const void* buffer, size_t length)
{
	if (fCStatus != B_OK)
		return B_FILE_ERROR;

	if (attr == NULL || buffer == NULL)
		return B_BAD_VALUE;

	ssize_t result = fs_write_attr(fFd, attr, type, offset, buffer, length);

	return result;
}


ssize_t
BNode::ReadAttr(const char* attr, type_code type, off_t offset,
	void* buffer, size_t length) const
{
	if (fCStatus != B_OK)
		return B_FILE_ERROR;

	if (attr == NULL || buffer == NULL)
		return B_BAD_VALUE;

	ssize_t result = fs_read_attr(fFd, attr, type, offset, buffer, length);

	return result;
}


status_t
BNode::RemoveAttr(const char* name)
{
	return fCStatus != B_OK ? B_FILE_ERROR : _kern_remove_attr(fFd, name);
}


status_t
BNode::RenameAttr(const char* oldName, const char* newName)
{
	if (fCStatus != B_OK)
		return B_FILE_ERROR;

	return _kern_rename_attr(fFd, oldName, fFd, newName);
}


status_t
BNode::GetAttrInfo(const char* name, struct attr_info* info) const
{
	if (fCStatus != B_OK)
		return B_FILE_ERROR;

	if (name == NULL || info == NULL)
		return B_BAD_VALUE;

	return fs_stat_attr(fFd, name, info);
}


status_t
BNode::GetNextAttrName(char* buffer)
{
	// We're allowed to assume buffer is at least
	// B_ATTR_NAME_LENGTH chars long, but NULLs
	// are not acceptable.

	// BeOS R5 crashed when passed NULL
	if (buffer == NULL)
		return B_BAD_VALUE;

	if (InitAttrDir() != B_OK)
		return B_FILE_ERROR;

	BPrivate::Storage::LongDirEntry longEntry;
	struct dirent* entry = longEntry.dirent();
	ssize_t result = _kern_read_dir(fAttrFd, entry, sizeof(longEntry), 1);
	if (result < 0)
		return result;

	if (result == 0)
		return B_ENTRY_NOT_FOUND;

	strlcpy(buffer, entry->d_name, B_ATTR_NAME_LENGTH);

	return B_OK;
}


status_t
BNode::RewindAttrs()
{
	if (fAttrFd >= 0) {
		_kern_close(fAttrFd);
		fAttrFd = -1;
	}

	if (InitAttrDir() != B_OK)
		return B_FILE_ERROR;

	return B_OK;
}


status_t
BNode::WriteAttrString(const char* name, const BString* data)
{
	status_t error = (!name || !data)  ? B_BAD_VALUE : B_OK;
	if (error == B_OK) {
		int32 length = data->Length() + 1;
		ssize_t sizeWritten = WriteAttr(name, B_STRING_TYPE, 0, data->String(),
			length);
		if (sizeWritten != length)
			error = sizeWritten;
	}

	return error;
}


status_t
BNode::ReadAttrString(const char* name, BString* result) const
{
	if (name == NULL || result == NULL)
		return B_BAD_VALUE;

	attr_info info;
	status_t error;

	error = GetAttrInfo(name, &info);
	if (error != B_OK)
		return error;

	// Lock the string's buffer so we can meddle with it
	char* data = result->LockBuffer(info.size + 1);
	if (data == NULL)
		return B_NO_MEMORY;

	// Read the attribute
	ssize_t bytes = ReadAttr(name, B_STRING_TYPE, 0, data, info.size);
	// Check for failure
	if (bytes < 0) {
		error = bytes;
		bytes = 0;
			// In this instance, we simply clear the string
	} else
		error = B_OK;

	// Null terminate the new string just to be sure (since it *is*
	// possible to read and write non-NULL-terminated strings)
	data[bytes] = 0;
	result->UnlockBuffer();

	return error;
}


status_t
BNode::GetNodeRef(node_ref* ref) const
{
	if (fCStatus != B_OK)
		return B_NO_INIT;

	if (ref == NULL)
		return B_BAD_VALUE;

	// The open fd pins the node.
	if (fNodeRef != node_ref()) {
		*ref = fNodeRef;
		return B_OK;
	}

	struct stat st;
	status_t error = _kern_read_stat(fFd, NULL, false, &st,
		sizeof(struct stat));
	if (error == B_OK)
		*ref = fNodeRef;

	return error;
}


BNode&
BNode::operator=(const BNode& node)
{
	// No need to do any assignment if already equal
	if (*this == node)
		return *this;

	// Close down out current state
	Unset();
	// We have to manually dup the node, because R5::BNode::Dup()
	// is not declared to be const (which IMO is retarded).
	fFd = _kern_dup(node.fFd);
	fNodeRef = node.fNodeRef;
	fCStatus = (fFd < 0) ? B_NO_INIT : B_OK ;

	return *this;
}


bool
BNode::operator==(const BNode& node) const
{
	if (fCStatus == B_NO_INIT && node.InitCheck() == B_NO_INIT)
		return true;

	if (fCStatus == B_OK && node.InitCheck() == B_OK) {
		node_ref ref1, ref2;
		if (GetNodeRef(&ref1) != B_OK)
			return false;

		if (node.GetNodeRef(&ref2) != B_OK)
			return false;

		return (ref1 == ref2);
	}

	return false;
}


bool
BNode::operator!=(const BNode& node) const
{
	return !(*this == node);
}


int
BNode::Dup() const
{
	int fd = _kern_dup(fFd);

	return (fd >= 0 ? fd : -1);
		// comply with R5 return value
}


/*! (currently unused) */
void BNode::_RudeNode1() { }
void BNode::_RudeNode2() { }
void BNode::_RudeNode3() { }
void BNode::_RudeNode4() { }
void BNode::_RudeNode5() { }
void BNode::_RudeNode6() { }


/*!	Sets the node's file descriptor.

	Used by each implementation (i.e. BNode, BFile, BDirectory, etc.) to set
	the node's file descriptor. This allows each subclass to use the various
	file-type specific system calls for opening file descriptors.

	\note This method calls close_fd() to close previously opened FDs. Thus
		derived classes should take care to first call set_fd() and set
		class specific resources freed in their close_fd() version
		thereafter.

	\param fd the file descriptor this BNode should be set to (may be -1).

	\returns \c B_OK if everything went fine, or an error code if something
		went wrong.
*/
status_t
BNode::set_fd(int fd)
{
	if (fFd != -1) {
		close_fd();
		fNodeRef.unset();
	}

	fFd = fd;
	fNodeRef = node_ref(fd);
	fCStatus = (fd >= 0) ? B_OK : B_NO_INIT;

	return B_OK;
}


/*!	Closes the node's file descriptor(s).

	To be implemented by subclasses to close the file descriptor using the
	proper system call for the given file-type. This implementation calls
	_kern_close(fFd) and also _kern_close(fAttrDir) if necessary.
*/
void
BNode::close_fd()
{
	if (fAttrFd >= 0) {
		_kern_close(fAttrFd);
		fAttrFd = -1;
	}
	if (fFd >= 0) {
		_kern_close(fFd);
		fFd = -1;
		fNodeRef.unset();
	}
}


/*!	Sets the BNode's status.

	To be used by derived classes instead of accessing the BNode's private
	\c fCStatus member directly.

	\param newStatus the new value for the status variable.
*/
void
BNode::set_status(status_t newStatus)
{
	fCStatus = newStatus;
}


/*!	Initializes the BNode's file descriptor to the node referred to
	by the given FD and path combo.

	\a path must either be \c NULL, an absolute or a relative path.
	In the first case, \a fd must not be \c NULL; the node it refers to will
	be opened. If absolute, \a fd is ignored. If relative and \a fd is >= 0,
	it will be reckoned off the directory identified by \a fd, otherwise off
	the current working directory.

	The method will first try to open the node with read and write permission.
	If that fails due to a read-only FS or because the user has no write
	permission for the node, it will re-try opening the node read-only.

	The \a fCStatus member will be set to the return value of this method.

	\param fd Either a directory FD or a value < 0. In the latter case \a path
		   must be specified.
	\param path Either \a NULL in which case \a fd must be given, absolute, or
		   relative to the directory specified by \a fd (if given) or to the
		   current working directory.
	\param traverse If the node identified by \a fd and \a path is a symlink
		   and \a traverse is \c true, the symlink will be resolved recursively.

	\returns \c B_OK if everything went fine, or an error code otherwise.
*/
status_t
BNode::_SetTo(int fd, const char* path, bool traverse)
{
	Unset();

	status_t error = (fd >= 0 || path ? B_OK : B_BAD_VALUE);
	if (error == B_OK) {
		int traverseFlag = (traverse ? 0 : O_NOTRAVERSE);
		fFd = _kern_open(fd, path, O_RDWR | O_CLOEXEC | traverseFlag, 0);
		if (fFd < B_OK && fFd != B_ENTRY_NOT_FOUND) {
			// opening read-write failed, re-try read-only
			fFd = _kern_open(fd, path, O_RDONLY | O_CLOEXEC | traverseFlag, 0);
		}

		if (fFd >= 0)
			fNodeRef = node_ref(fFd);
		else
			error = fFd;
	}

	return fCStatus = error;
}


/*!	Initializes the BNode's file descriptor to the node referred to
	by the given entry_ref.

	The method will first try to open the node with read and write permission.
	If that fails due to a read-only FS or because the user has no write
	permission for the node, it will re-try opening the node read-only.

	The \a fCStatus member will be set to the return value of this method.

	\param ref An entry_ref identifying the node to be opened.
	\param traverse If the node identified by \a ref is a symlink and
		   \a traverse is \c true, the symlink will be resolved recursively.

	\returns \c B_OK if everything went fine, or an error code otherwise.
*/
status_t
BNode::_SetTo(const entry_ref* ref, bool traverse)
{
	Unset();

	status_t result = (ref ? B_OK : B_BAD_VALUE);
	if (result == B_OK) {
		int traverseFlag = (traverse ? 0 : O_NOTRAVERSE);

		if (ref->is_virtual()) {
			fFd = _kern_open_virtual_ref(ref->vdirectory(), ref->name,
					O_RDWR | O_CLOEXEC | traverseFlag, 0);
			if (fFd < B_OK && fFd != B_ENTRY_NOT_FOUND) {
				fFd = _kern_open_virtual_ref(ref->vdirectory(), ref->name,
					O_RDONLY | O_CLOEXEC | traverseFlag, 0);
			}
		} else {
			fFd = _kern_open_entry_ref(ref->device(), ref->directory(), ref->name,
				O_RDWR | O_CLOEXEC | traverseFlag, 0);
			if (fFd < B_OK && fFd != B_ENTRY_NOT_FOUND) {
				// opening read-write failed, re-try read-only
				fFd = _kern_open_entry_ref(ref->device(), ref->directory(), ref->name,
					O_RDONLY | O_CLOEXEC | traverseFlag, 0);
			}
		}
		if (result != B_OK || fFd < 0)
			result = fFd;
		else
			fNodeRef = node_ref(fFd);
	}

	return fCStatus = result;
}


/*!	Modifies a certain setting for this node based on \a what and the
	corresponding value in \a st.

	Inherited from and called by BStatable.

	\param st a stat structure containing the value to be set.
	\param what specifies what setting to be modified.

	\returns \c B_OK if everything went fine, or an error code otherwise.
*/
status_t
BNode::set_stat(struct stat& stat, uint32 what)
{
	if (fCStatus != B_OK)
		return B_FILE_ERROR;

	return _kern_write_stat(fFd, NULL, false, &stat, sizeof(struct stat),
		what);
}



/*!	Verifies that the BNode has been properly initialized, and then
	(if necessary) opens the attribute directory on the node's file
	descriptor, storing it in fAttrDir.

	\returns \c B_OK if everything went fine, or an error code otherwise.
*/
status_t
BNode::InitAttrDir()
{
	if (fCStatus == B_OK && fAttrFd < 0) {
		fAttrFd = _kern_open_attr_dir(fFd, NULL, false);
		if (fAttrFd < 0)
			return fAttrFd;

		// set close on exec flag
		fcntl(fAttrFd, F_SETFD, FD_CLOEXEC);
	}

	return fCStatus;
}


status_t
BNode::_GetStat(struct stat* stat) const
{
	return fCStatus != B_OK
		? fCStatus
		: _kern_read_stat(fFd, NULL, false, stat, sizeof(struct stat));
}


status_t
BNode::_GetStat(struct stat_beos* stat) const
{
	struct stat newStat;
	status_t error = _GetStat(&newStat);
	if (error != B_OK)
		return error;

	convert_to_stat_beos(&newStat, stat);

	return B_OK;
}


#ifdef __VOS__
status_t
BNode::GetStat(struct stat* stat) const
{
	return _GetStat(stat);
}


status_t
BNode::GetStatX(struct statx* stx) const
{
	return fCStatus != B_OK
		? fCStatus
		: _kern_read_statx(fFd, NULL, false, STATX_BASIC_STATS | STATX_BTIME,
			stx);
}
#endif


//	#pragma mark - symbol versions


#ifndef __VOS__
#ifdef HAIKU_TARGET_PLATFORM_LIBBE_TEST
#	if __GNUC__ == 2	// gcc 2

	B_DEFINE_SYMBOL_VERSION("_GetStat__C5BNodeP4stat",
		"GetStat__C5BNodeP4stat@@LIBBE_TEST");

#	else	// gcc 4

	B_DEFINE_SYMBOL_VERSION("_ZNK5BNode8_GetStatEP4stat",
		"_ZNK5BNode7GetStatEP4stat@@LIBBE_TEST");

#	endif	// gcc 4
#else	// !HAIKU_TARGET_PLATFORM_LIBBE_TEST
#	if __GNUC__ == 2	// gcc 2

	// BeOS compatible GetStat()
	B_DEFINE_SYMBOL_VERSION("_GetStat__C5BNodeP9stat_beos",
		"GetStat__C5BNodeP4stat@LIBBE_BASE");

	// Haiku GetStat()
	B_DEFINE_SYMBOL_VERSION("_GetStat__C5BNodeP4stat",
		"GetStat__C5BNodeP4stat@@LIBBE_1_ALPHA1");

#	else	// gcc 4

	// BeOS compatible GetStat()
	B_DEFINE_SYMBOL_VERSION("_ZNK5BNode8_GetStatEP9stat_beos",
		"_ZNK5BNode7GetStatEP4stat@LIBBE_BASE");

	// Haiku GetStat()
	B_DEFINE_SYMBOL_VERSION("_ZNK5BNode8_GetStatEP4stat",
		"_ZNK5BNode7GetStatEP4stat@@LIBBE_1_ALPHA1");

#	endif	// gcc 4
#endif	// !HAIKU_TARGET_PLATFORM_LIBBE_TEST
#endif
