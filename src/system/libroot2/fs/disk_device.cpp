/*
 *  Copyright 2019-2026, Dario Casalinuovo. All rights reserved.
 *  Distributed under the terms of the LGPL License.
 */

#include "disk_device.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <linux/fs.h>
#include <linux/loop.h>
#include <syscalls.h>
#include <sys/ioctl.h>
#include <sys/mount.h>

#include <atomic>
#include <map>
#include <mutex>
#include <thread>

#include <AutoDeleterPosix.h>

#include "KernelDebug.h"
#include <MountInfo.h>

#define MOUNT_OPTIONS_SIZE 256


struct DiskSystemInfo {
	disk_system_id	id;
	char			name[B_FILE_NAME_LENGTH];
	char			shortName[B_FILE_NAME_LENGTH];
	char			prettyName[B_FILE_NAME_LENGTH];
	uint32			flags;
	bool			isFileSystem;
	bool			isReadOnly;
};

#define PARTITIONING_SYSTEM_BASE \
	(B_DISK_SYSTEM_SUPPORTS_RESIZING | B_DISK_SYSTEM_SUPPORTS_MOVING \
		| B_DISK_SYSTEM_SUPPORTS_SETTING_TYPE \
		| B_DISK_SYSTEM_SUPPORTS_RESIZING_CHILD \
		| B_DISK_SYSTEM_SUPPORTS_MOVING_CHILD \
		| B_DISK_SYSTEM_SUPPORTS_CREATING_CHILD \
		| B_DISK_SYSTEM_SUPPORTS_DELETING_CHILD)
#define PARTITIONING_SYSTEM_NAMED \
	(PARTITIONING_SYSTEM_BASE | B_DISK_SYSTEM_SUPPORTS_SETTING_NAME \
		| B_DISK_SYSTEM_SUPPORTS_NAME)

// Every FS entry needs this or the kit treats it as a partitioning system.
#define FS (B_DISK_SYSTEM_IS_FILE_SYSTEM)

// INIT only where vos-install-helper can really do the job.
#define INIT (B_DISK_SYSTEM_SUPPORTS_INITIALIZING)

static DiskSystemInfo gDiskSystems[] = {
	// SETTING_PARAMETERS: the table owns the partition parameters the
	// DriveSetup editor writes back (active on mbr, LegacyBIOSBootable on gpt).
	{ 0, "intel", "intel", "Intel Partition Map", INIT | PARTITIONING_SYSTEM_BASE | B_DISK_SYSTEM_SUPPORTS_SETTING_PARAMETERS, false, false },
	{ 1, "gpt", "gpt", "GUID Partition Table", INIT | PARTITIONING_SYSTEM_NAMED | B_DISK_SYSTEM_SUPPORTS_SETTING_PARAMETERS, false, false },
	{ 2, "apple", "apple", "Apple Partition Map", PARTITIONING_SYSTEM_NAMED, false, false },

	// "befs" is the Linux name ("bfs" is SCO's); driver read-only, no mkfs.
	{ 3, "befs", "befs", "Be File System", FS | B_DISK_SYSTEM_SUPPORTS_CONTENT_NAME, true, true },
	{ 4, "ext2", "ext2", "EXT2 File System", FS | B_DISK_SYSTEM_SUPPORTS_WRITING | B_DISK_SYSTEM_SUPPORTS_CONTENT_NAME, true, false },
	{ 5, "ext3", "ext3", "EXT3 File System", FS | B_DISK_SYSTEM_SUPPORTS_WRITING | B_DISK_SYSTEM_SUPPORTS_CONTENT_NAME, true, false },
	// resize2fs grows and shrinks ext4; others have no shrink tool.
	{ 6, "ext4", "ext4", "EXT4 File System", INIT | FS | B_DISK_SYSTEM_SUPPORTS_WRITING | B_DISK_SYSTEM_SUPPORTS_CONTENT_NAME | B_DISK_SYSTEM_SUPPORTS_RESIZING | B_DISK_SYSTEM_SUPPORTS_RESIZING_WHILE_MOUNTED | B_DISK_SYSTEM_SUPPORTS_SETTING_CONTENT_PARAMETERS | B_DISK_SYSTEM_SUPPORTS_DEFRAGMENTING | B_DISK_SYSTEM_SUPPORTS_DEFRAGMENTING_WHILE_MOUNTED, true, false },
	{ 7, "ntfs", "ntfs", "NTFS File System", FS | B_DISK_SYSTEM_SUPPORTS_WRITING | B_DISK_SYSTEM_SUPPORTS_CONTENT_NAME, true, false },
	{ 8, "fat", "fat", "FAT File System", INIT | FS | B_DISK_SYSTEM_SUPPORTS_WRITING | B_DISK_SYSTEM_SUPPORTS_CONTENT_NAME, true, false },
	{ 9, "exfat", "exfat", "exFAT File System", FS | B_DISK_SYSTEM_SUPPORTS_WRITING | B_DISK_SYSTEM_SUPPORTS_CONTENT_NAME, true, false },
	// Online grow for ext4/xfs/btrfs; the helper refuses mounted shrinks.
	{ 10, "xfs", "xfs", "XFS File System", INIT | FS | B_DISK_SYSTEM_SUPPORTS_WRITING | B_DISK_SYSTEM_SUPPORTS_CONTENT_NAME | B_DISK_SYSTEM_SUPPORTS_RESIZING | B_DISK_SYSTEM_SUPPORTS_RESIZING_WHILE_MOUNTED, true, false },
	{ 11, "btrfs", "btrfs", "Btrfs File System", INIT | FS | B_DISK_SYSTEM_SUPPORTS_WRITING | B_DISK_SYSTEM_SUPPORTS_CONTENT_NAME | B_DISK_SYSTEM_SUPPORTS_RESIZING | B_DISK_SYSTEM_SUPPORTS_RESIZING_WHILE_MOUNTED | B_DISK_SYSTEM_SUPPORTS_DEFRAGMENTING | B_DISK_SYSTEM_SUPPORTS_DEFRAGMENTING_WHILE_MOUNTED, true, false },
	// f2fs.resize grows only.
	{ 12, "f2fs", "f2fs", "F2FS File System", FS | B_DISK_SYSTEM_SUPPORTS_WRITING | B_DISK_SYSTEM_SUPPORTS_CONTENT_NAME, true, false },
	{ 13, "linux-swap", "swap", "Linux Swap", INIT | FS | B_DISK_SYSTEM_SUPPORTS_WRITING | B_DISK_SYSTEM_SUPPORTS_CONTENT_NAME, true, false },
	// cryptsetup luksFormat/luksAddKey; LUKS2 grows only (no shrink tool).
	{ 14, "luks", "luks", "LUKS Encrypted Volume", FS | B_DISK_SYSTEM_SUPPORTS_WRITING | B_DISK_SYSTEM_SUPPORTS_CONTENT_NAME, true, false },

	{ 15, "squashfs", "squashfs", "SquashFS File System", FS | B_DISK_SYSTEM_SUPPORTS_CONTENT_NAME, true, true },
	{ 16, "iso9660", "iso9660", "ISO9660 File System", FS | B_DISK_SYSTEM_SUPPORTS_CONTENT_NAME, true, true },
	{ 17, "udf", "udf", "UDF File System", FS | B_DISK_SYSTEM_SUPPORTS_CONTENT_NAME, true, true },
	{ 18, "erofs", "erofs", "EROFS File System", FS | B_DISK_SYSTEM_SUPPORTS_CONTENT_NAME, true, true },

	{ -1, "", "", "", 0, false, false }
};

#undef PARTITIONING_SYSTEM_BASE
#undef PARTITIONING_SYSTEM_NAMED
#undef FS

static int gDiskSystemCount = -1;

static int
get_disk_system_count()
{
	if (gDiskSystemCount < 0) {
		gDiskSystemCount = 0;
		while (gDiskSystems[gDiskSystemCount].id >= 0)
			gDiskSystemCount++;
	}
	return gDiskSystemCount;
}


struct FileDiskDevice {
	partition_id	id;
	char			filePath[PATH_MAX];
	char			loopPath[PATH_MAX];
	int				loopNumber;
	bool			isReadOnly;
};

static std::mutex gFileDiskLock;
static std::map<partition_id, FileDiskDevice*> gFileDevices;


struct DiskIterator {
	DIR*			dir;
	char			currentDevice[NAME_MAX];
	int				partitionIndex;
	bool			deviceReturned;
};

static std::mutex gIteratorLock;
static std::map<int32, DiskIterator*> gIterators;
static int32 gNextIteratorCookie = 1;


static bool
should_include_device(const char* devName)
{
	if (devName[0] == '.')
		return false;

	if (strncmp(devName, "ram", 3) == 0)
		return false;

	// a floppy drive can't tell an empty slot from a disk without reading it
	if (strncmp(devName, "fd", 2) == 0)
		return false;

	if (strncmp(devName, "loop", 4) == 0) {
		char sysPath[PATH_MAX];
		snprintf(sysPath, sizeof(sysPath), "%s/%s/loop/backing_file",
			SYS_BLOCK_PATH, devName);

		if (!BKernelPrivate::file_exists(sysPath)) {
			char devPath[PATH_MAX];
			snprintf(devPath, sizeof(devPath), "/dev/%s", devName);

			std::lock_guard<std::mutex> lock(gFileDiskLock);
			for (const auto& pair : gFileDevices) {
				if (strcmp(pair.second->loopPath, devPath) == 0)
					return true;
			}
			return false;
		}
	}

	if (strncmp(devName, "dm-", 3) == 0) {
		char sizePath[PATH_MAX];

		snprintf(sizePath, sizeof(sizePath), "%s/%s/size",
			SYS_BLOCK_PATH, devName);

		uint64_t size = 0;
		if (!read_sysfs_uint64(sizePath, &size) || size == 0)
			return false;
	}

	return true;
}


/*!	GetDiskSystem() reads disk_system as a gDiskSystems[] index.*/
static void
apply_disk_system_id(user_partition_data* data)
{
	data->disk_system = -1;

	if (data->content_type == NULL || data->content_type[0] == '\0')
		return;

	for (int i = 0; gDiskSystems[i].id >= 0; i++) {
		if (strcmp(data->content_type, gDiskSystems[i].name) == 0
			|| strcmp(data->content_type, gDiskSystems[i].shortName) == 0
			|| strcmp(data->content_type, gDiskSystems[i].prettyName) == 0) {
			data->disk_system = gDiskSystems[i].id;
			return;
		}
	}
}


/*!	Map Linux probe names so _kern_find_disk_system() can find them.*/
static const char*
normalize_fs_content_type(const char* fsType)
{
	static const struct { const char* linux_; const char* haiku; } kMap[] = {
		{ "vfat",    "fat" },
		{ "msdos",   "fat" },
		{ "ntfs3",   "ntfs" },
		{ "ntfs-3g", "ntfs" },
		{ "fuseblk", "ntfs" },
		{ "swap",    "linux-swap" },
		{ NULL, NULL }
	};

	if (fsType == NULL)
		return NULL;

	for (int i = 0; kMap[i].linux_ != NULL; i++) {
		if (strcmp(fsType, kMap[i].linux_) == 0)
			return kMap[i].haiku;
	}

	return fsType;
}


static void
fill_partition_info(const char* devPath, const char* sysPath,
	user_partition_data* data, bool wholeDevice, int partIndex)
{
	memset(data, 0, sizeof(*data));

	data->id = make_partition_id(devPath);

	char sizePath[PATH_MAX];
	snprintf(sizePath, sizeof(sizePath), "%s/size", sysPath);
	uint64_t sectors = 0;
	read_sysfs_uint64(sizePath, &sectors);
	data->size = sectors * 512;
	data->content_size = data->size;

	if (!wholeDevice) {
		char startPath[PATH_MAX];
		snprintf(startPath, sizeof(startPath), "%s/start", sysPath);
		uint64_t startSector = 0;
		read_sysfs_uint64(startPath, &startSector);
		data->offset = startSector * 512;
	}

	data->block_size = get_block_size(devPath);
	data->index = partIndex;
	data->status = B_PARTITION_VALID;

	bool hasPartitionTable = false;
	if (wholeDevice) {
		data->flags |= B_PARTITION_IS_DEVICE;

		char ptType[32] = {0};
		if (BKernelPrivate::get_partition_table_type(devPath, ptType,
				sizeof(ptType)) && ptType[0]) {
			const char* name = ptType;
			if (strcmp(ptType, "dos") == 0)
				name = "intel";
			else if (strcmp(ptType, "mac") == 0)
				name = "apple";

			data->content_type = strdup(name);
			data->flags |= B_PARTITION_PARTITIONING_SYSTEM;
			hasPartitionTable = true;
		}
	}

	char namePath[PATH_MAX];
	snprintf(namePath, sizeof(namePath), "%s/partition", sysPath);
	FileCloser f(fopen(namePath, "r"));
	if (f.IsSet()) {
		char buf[256];
		if (fgets(buf, sizeof(buf), f.Get())) {
			size_t l = strlen(buf);
			if (l && buf[l-1] == '\n') buf[l-1] = '\0';
			data->name = (buf[0] ? strdup(buf) : NULL);
		}
	}

	// Partition type is udev's ID_PART_ENTRY_TYPE property, not a sysfs
	// attribute (partitions have no /sys/.../type file).
	const char* typeSysname = strrchr(devPath, '/');
	typeSysname = typeSysname ? typeSysname + 1 : devPath;
	char partType[128] = {0};
	if (BKernelPrivate::get_udev_part_type(typeSysname, partType,
			sizeof(partType)) && partType[0]) {
		data->type = strdup(partType);
	}

	if (hasPartitionTable) {
		apply_disk_system_id(data);
		return;
	}

	char fsType[64] = {0};
	char mountPoint[PATH_MAX] = {0};
	bool mounted = false;

	char realDev[PATH_MAX];
	if (!realpath(devPath, realDev))
		strlcpy(realDev, devPath, sizeof(realDev));

	BPrivate::MountEntry e;
	bool found = BPrivate::MountInfo::FindByDevicePath(devPath, &e)
		|| BPrivate::MountInfo::FindByDevicePath(realDev, &e);
	if (!found) {
		auto snap = BPrivate::MountInfo::Snapshot();
		if (snap) {
			for (const auto& m : *snap) {
				char realMntDev[PATH_MAX];
				if (realpath(m.device_path.String(), realMntDev) == NULL)
					continue;
				if (strcmp(realDev, realMntDev) == 0) {
					e = m;
					found = true;
					break;
				}
			}
		}
	}
	if (found) {
		strlcpy(mountPoint, e.mount_point.String(), sizeof(mountPoint));
		strlcpy(fsType, e.fs_type.String(), sizeof(fsType));
		mounted = true;
	}

	if (mounted) {
		data->flags |= B_PARTITION_FILE_SYSTEM;
		data->flags |= B_PARTITION_MOUNTED;

		const char* sysname = strrchr(devPath, '/');
		sysname = sysname ? sysname + 1 : devPath;

		char label[256] = {0};
		if (BKernelPrivate::get_udev_fs_label(sysname, label, sizeof(label))
			&& label[0] != '\0') {
			data->content_name = strdup(label);
		} else if (BKernelPrivate::get_volume_label(devPath, label,
				sizeof(label)) && label[0] != '\0') {
			data->content_name = strdup(label);
		}

		if (fsType[0])
			data->content_type = strdup(normalize_fs_content_type(fsType));
		// parameters stay empty; mount options are not partition parameters

		struct stat st;
		if (stat(mountPoint, &st) == 0)
			data->volume = st.st_dev;
		else
			data->volume = -1;

		if (BKernelPrivate::is_readonly_filesystem(fsType))
			data->flags |= B_PARTITION_READ_ONLY;
	} else {
		data->volume = -1;

		// Prefer udev's already-probed property: needs no open() of the
		// device node, unlike the blkid fallback below.
		const char* sysname = strrchr(devPath, '/');
		sysname = sysname ? sysname + 1 : devPath;

		char udevType[64] = {0};
		if (BKernelPrivate::get_udev_fs_type(sysname, udevType,
				sizeof(udevType))) {
			data->flags |= B_PARTITION_FILE_SYSTEM;
			data->content_type = strdup(normalize_fs_content_type(udevType));
			if (BKernelPrivate::is_readonly_filesystem(udevType))
				data->flags |= B_PARTITION_READ_ONLY;

			char udevLabel[256] = {0};
			if (BKernelPrivate::get_udev_fs_label(sysname, udevLabel,
					sizeof(udevLabel))) {
				data->content_name = strdup(udevLabel);
			}
		} else if (BKernelPrivate::detect_filesystem(devPath, fsType,
				sizeof(fsType), true)) {
			data->flags |= B_PARTITION_FILE_SYSTEM;
			data->content_type = (fsType[0]
				? strdup(normalize_fs_content_type(fsType)) : NULL);
			if (BKernelPrivate::is_readonly_filesystem(fsType))
				data->flags |= B_PARTITION_READ_ONLY;

			char label[256] = {0};
			if (BKernelPrivate::get_volume_label(devPath, label,
					sizeof(label)) && label[0]) {
				data->content_name = strdup(label);
			}
		}
	}

	apply_disk_system_id(data);
}


static int
find_free_loop_device()
{
	FileDescriptorCloser fd(open(DEV_LOOP_CONTROL, O_RDWR));
	if (fd.Get() < 0)
		return -1;

	return ioctl(fd.Get(), LOOP_CTL_GET_FREE);
}


static status_t
setup_loop_device(const char* filePath, int loopNum, bool readOnly,
	char* loopPath, size_t loopPathSize)
{
	snprintf(loopPath, loopPathSize, "/dev/loop%d", loopNum);

	FileDescriptorCloser fileFd(
		open(filePath, readOnly ? O_RDONLY : O_RDWR));
	if (fileFd.Get() < 0) {
		fileFd.SetTo(open(filePath, O_RDONLY));

		if (fileFd.Get() < 0)
			return -errno;

		readOnly = true;
	}

	FileDescriptorCloser loopFd(
		open(loopPath, readOnly ? O_RDONLY : O_RDWR));
	if (loopFd.Get() < 0)
		return -errno;

	if (ioctl(loopFd.Get(), LOOP_SET_FD, fileFd.Get()) < 0)
		return -errno;

	struct loop_info64 info;
	memset(&info, 0, sizeof(info));
	strlcpy((char*)info.lo_file_name, filePath, LO_NAME_SIZE);

	if (readOnly)
		info.lo_flags |= LO_FLAGS_READ_ONLY;

	info.lo_flags |= LO_FLAGS_AUTOCLEAR;

	ioctl(loopFd.Get(), LOOP_SET_STATUS64, &info);

	return B_OK;
}


static status_t
detach_loop_device(const char* loopPath)
{
	FileDescriptorCloser loopFd(open(loopPath, O_RDONLY));
	if (loopFd.Get() < 0)
		return -errno;

	return ioctl(loopFd.Get(), LOOP_CLR_FD) < 0 ? -errno : B_OK;
}


extern "C" {


partition_id
_kern_get_next_disk_device_id(int32* cookie, size_t* neededSize)
{
	CALLED();

	if (cookie == nullptr)
		return B_BAD_VALUE;

	std::lock_guard<std::mutex> lock(gIteratorLock);

	DiskIterator* iter = nullptr;

	if (*cookie == 0) {
		ObjectDeleter<DiskIterator> newIter(new DiskIterator());
		newIter->dir = opendir(SYS_BLOCK_PATH);
		if (!newIter->dir)
			return B_ERROR;

		newIter->currentDevice[0] = '\0';
		newIter->partitionIndex = -1;
		newIter->deviceReturned = false;

		*cookie = gNextIteratorCookie++;
		iter = newIter.Detach();
		gIterators[*cookie] = iter;
	} else {
		auto it = gIterators.find(*cookie);
		if (it == gIterators.end())
			return B_BAD_VALUE;
		iter = it->second;
	}

	while (true) {
		if (iter->currentDevice[0] != '\0' && !iter->deviceReturned) {
			iter->deviceReturned = true;

			char devPath[PATH_MAX];
			snprintf(devPath, sizeof(devPath), "/dev/%s", iter->currentDevice);

			if (neededSize) {
				*neededSize = sizeof(user_disk_device_data)
					+ 8 * sizeof(user_partition_data);
			}

			return make_partition_id(devPath);
		}

		struct dirent* entry = readdir(iter->dir);
		if (entry == nullptr) {
			closedir(iter->dir);
			gIterators.erase(*cookie);
			delete iter;
			*cookie = -1;
			return B_ENTRY_NOT_FOUND;
		}

		if (!should_include_device(entry->d_name))
			continue;

		char devPath[PATH_MAX];
		snprintf(devPath, sizeof(devPath), "/dev/%s", entry->d_name);
		if (!BKernelPrivate::file_exists(devPath))
			continue;

		struct udev* udev = BKernelPrivate::Team::GetUDev();
		if (udev) {
			struct udev_device* udev_dev = udev_device_new_from_subsystem_sysname(udev, "block", entry->d_name);
			if (udev_dev) {
				struct udev_device* parent = udev_device_get_parent_with_subsystem_devtype(udev_dev, "block", "disk");
				if (parent) {
					udev_device_unref(udev_dev);
					continue;
				}
				udev_device_unref(udev_dev);
			}
		}

		strlcpy(iter->currentDevice, entry->d_name, sizeof(iter->currentDevice));
		iter->deviceReturned = false;
	}
}


partition_id
_kern_find_disk_device(const char* filename, size_t* neededSize)
{
	CALLED();

	if (filename == nullptr)
		return B_BAD_VALUE;

	char realPath[PATH_MAX];
	if (realpath(filename, realPath) == nullptr)
		strlcpy(realPath, filename, sizeof(realPath));

	struct stat st;
	if (stat(realPath, &st) < 0)
		return B_ENTRY_NOT_FOUND;

	if (!S_ISBLK(st.st_mode))
		return B_BAD_VALUE;

	const char* devName = strrchr(realPath, '/');
	if (!devName)
		return B_BAD_VALUE;
	devName++;

	struct udev* udev = BKernelPrivate::Team::GetUDev();
	bool is_whole_disk = false;
	if (udev) {
		struct udev_device* udev_dev = udev_device_new_from_subsystem_sysname(udev, "block", devName);
		if (udev_dev) {
			struct udev_device* parent = udev_device_get_parent_with_subsystem_devtype(udev_dev, "block", "disk");
			if (!parent)
				is_whole_disk = true;
			else
				is_whole_disk = false;

			udev_device_unref(udev_dev);
		}
	}

	char sysPath[PATH_MAX];
	snprintf(sysPath, sizeof(sysPath), "%s/%s", SYS_BLOCK_PATH, devName);

	if (!is_whole_disk && !BKernelPrivate::file_exists(sysPath))
		return B_ENTRY_NOT_FOUND;

	if (!is_whole_disk)
		return B_ENTRY_NOT_FOUND;

	if (neededSize) {
		int partCount = BKernelPrivate::count_partitions(devName);
		*neededSize = sizeof(user_disk_device_data) +
					  partCount * sizeof(user_partition_data);
	}

	return make_partition_id(realPath);
}


partition_id
_kern_find_partition(const char* filename, size_t* neededSize)
{
	CALLED();

	if (filename == nullptr)
		return B_BAD_VALUE;

	char realPath[PATH_MAX];
	if (realpath(filename, realPath) == nullptr)
		strlcpy(realPath, filename, sizeof(realPath));

	struct stat st;
	if (stat(realPath, &st) < 0)
		return B_ENTRY_NOT_FOUND;

	if (!S_ISBLK(st.st_mode))
		return B_BAD_VALUE;

	if (neededSize)
		*neededSize = sizeof(user_partition_data);

	return make_partition_id(realPath);
}


partition_id
_kern_find_file_disk_device(const char* filename, size_t* neededSize)
{
	CALLED();

	if (filename == nullptr)
		return B_BAD_VALUE;

	char realPath[PATH_MAX];
	if (realpath(filename, realPath) == nullptr)
		strlcpy(realPath, filename, sizeof(realPath));

	std::lock_guard<std::mutex> lock(gFileDiskLock);

	for (const auto& pair : gFileDevices) {
		if (strcmp(pair.second->filePath, realPath) == 0) {
			if (neededSize)
				*neededSize = sizeof(user_disk_device_data);
			return pair.first;
		}
	}

	return B_ENTRY_NOT_FOUND;
}


	status_t
_kern_get_disk_device_data(partition_id deviceID, bool deviceOnly,
	struct user_disk_device_data* buffer, size_t bufferSize, size_t* neededSize)
{
	CALLED();

	if (buffer == nullptr && neededSize == nullptr)
		return B_BAD_VALUE;

	DirCloser devDir(opendir("/dev"));
	if (!devDir.IsSet())
		return B_ERROR;

	char devPath[PATH_MAX] = {0};
	char devName[NAME_MAX] = {0};
	struct dirent* entry;

	while ((entry = readdir(devDir.Get())) != nullptr) {
		if (entry->d_name[0] == '.')
			continue;

		char testPath[PATH_MAX];
		snprintf(testPath, sizeof(testPath), "/dev/%s", entry->d_name);

		struct stat st;
		if (stat(testPath, &st) == 0 && S_ISBLK(st.st_mode)) {
			if ((partition_id)st.st_rdev == deviceID) {
				strlcpy(devPath, testPath, sizeof(devPath));
				strlcpy(devName, entry->d_name, sizeof(devName));
				break;
			}
		}
	}

	if (devPath[0] == '\0')
		return B_ENTRY_NOT_FOUND;

	dev_t devNum = (dev_t)deviceID;
	char realSysName[NAME_MAX] = {0};

	// Resolve via udev first: a partition id (e.g. "vda1") has no
	// top-level /sys/block entry, so resolve to its parent disk instead.
	struct udev* udev = BKernelPrivate::Team::GetUDev();
	if (udev) {
		struct udev_device* dev = udev_device_new_from_devnum(udev, 'b', devNum);
		if (dev) {
			const char* devtype = udev_device_get_devtype(dev);
			if (devtype && strcmp(devtype, "partition") == 0) {
				// Parent is owned by dev; do not unref it separately.
				struct udev_device* parent
					= udev_device_get_parent_with_subsystem_devtype(
						dev, "block", "disk");
				if (parent) {
					const char* parentName = udev_device_get_sysname(parent);
					if (parentName)
						strlcpy(realSysName, parentName, sizeof(realSysName));
				}
			} else {
				const char* name = udev_device_get_sysname(dev);
				if (name)
					strlcpy(realSysName, name, sizeof(realSysName));
			}
			udev_device_unref(dev);
		}
	}

	if (realSysName[0] == '\0') {
		// Fallback when udev is unavailable: only resolves whole-disk ids.
		DirCloser sysDir(opendir(SYS_BLOCK_PATH));
		if (sysDir.IsSet()) {
			struct dirent* sysEntry;
			while ((sysEntry = readdir(sysDir.Get())) != nullptr) {
				if (sysEntry->d_name[0] == '.')
					continue;

				char devFile[PATH_MAX];
				snprintf(devFile, sizeof(devFile), "%s/%s/dev",
					SYS_BLOCK_PATH, sysEntry->d_name);
				char buf[32];
				if (read_sysfs_string(devFile, buf, sizeof(buf))) {
					unsigned major = 0, minor = 0;
					if (sscanf(buf, "%u:%u", &major, &minor) == 2) {
						if (makedev(major, minor) == devNum) {
							strlcpy(realSysName, sysEntry->d_name,
								sizeof(realSysName));
							break;
						}
					}
				}
			}
		}
	}

	if (realSysName[0] == '\0')
		return B_ENTRY_NOT_FOUND;

	// realSysName may be the parent disk of the id's own partition; rebuild
	// devPath/devName to refer to it so fill_partition_info() fills the
	// disk's data, not the partition's.
	if (strcmp(devName, realSysName) != 0) {
		strlcpy(devName, realSysName, sizeof(devName));
		snprintf(devPath, sizeof(devPath), "/dev/%s", devName);
	}

	char sysPath[PATH_MAX];
	snprintf(sysPath, sizeof(sysPath), "%s/%s", SYS_BLOCK_PATH, devName);
	if (!BKernelPrivate::file_exists(sysPath))
		return B_ENTRY_NOT_FOUND;

	// deviceOnly limits accepted ids; children are always returned.
	int partCount = BKernelPrivate::count_partitions(devName);

	// GPT caps at 128 partitions; clamp paranoidly to keep the allocation
	// bounded if count_partitions ever returns nonsense.
	if (partCount < 0)
		partCount = 0;
	if (partCount > 128)
		partCount = 128;

	// user_partition_data carries children[1] as a flexible array; for N
	// children we need (N-1) more pointer slots laid out immediately after
	// the parent struct, before the child user_partition_data array.
	size_t childPtrExtra = (partCount > 0)
		? (partCount - 1) * sizeof(user_partition_data*) : 0;
	size_t needed = sizeof(user_disk_device_data) + childPtrExtra
		+ partCount * sizeof(user_partition_data);

	if (neededSize)
		*neededSize = needed;

	// Always signal B_BUFFER_OVERFLOW for a missing/too-small buffer, even
	// when the caller passed buffer==NULL to discover the size.
	if (buffer == nullptr || bufferSize < needed)
		return B_BUFFER_OVERFLOW;

	memset(buffer, 0, bufferSize);

	buffer->path = strdup(devPath);
	buffer->device_flags = B_DISK_DEVICE_HAS_MEDIA;

	if (is_removable_device(sysPath))
		buffer->device_flags |= B_DISK_DEVICE_REMOVABLE;
	if (is_readonly_device(sysPath))
		buffer->device_flags |= B_DISK_DEVICE_READ_ONLY;

	if (strncmp(devName, "loop", 4) == 0)
		buffer->device_flags |= B_DISK_DEVICE_IS_FILE;

	fill_partition_info(devPath, sysPath, &buffer->device_partition_data, true, -1);
	buffer->device_partition_data.child_count = partCount;

	if (partCount > 0) {
		// Last resort: only when the udev probe named no table type.
		if (buffer->device_partition_data.content_type == NULL) {
			buffer->device_partition_data.content_type = strdup("intel");
			buffer->device_partition_data.flags
				|= B_PARTITION_PARTITIONING_SYSTEM;
			apply_disk_system_id(&buffer->device_partition_data);
		}

		user_partition_data* partData = (user_partition_data*)
			((char*)buffer + sizeof(user_disk_device_data) + childPtrExtra);

		// Only publish children that actually populated. Failed lookups are
		// skipped instead of leaving a zero-memset struct dangling off
		// children[i], which would crash BPartition::_SetTo downstream.
		int published = 0;
		for (int i = 0; i < partCount; i++) {
			char partName[NAME_MAX];
			if (!BKernelPrivate::get_partition_name(devName, i, partName,
					sizeof(partName))) {
				continue;
			}

			char partDevPath[PATH_MAX];
			char partSysPath[PATH_MAX];
			snprintf(partDevPath, sizeof(partDevPath), "/dev/%s", partName);
			snprintf(partSysPath, sizeof(partSysPath), "%s/%s/%s",
				SYS_BLOCK_PATH, devName, partName);

			fill_partition_info(partDevPath, partSysPath, &partData[published],
				false, published);
			buffer->device_partition_data.children[published] =
				&partData[published];
			published++;
		}
		buffer->device_partition_data.child_count = published;
	}

	return B_OK;
}


partition_id
_kern_register_file_device(const char* filename)
{
	CALLED();

	if (filename == nullptr)
		return B_BAD_VALUE;

	if (!BKernelPrivate::is_regular_file(filename))
		return B_ENTRY_NOT_FOUND;

	char realPath[PATH_MAX];
	if (realpath(filename, realPath) == nullptr)
		return -errno;

	std::lock_guard<std::mutex> lock(gFileDiskLock);

	for (const auto& pair : gFileDevices) {
		if (strcmp(pair.second->filePath, realPath) == 0)
			return pair.first;
	}

	int loopNum = find_free_loop_device();
	if (loopNum < 0)
		return B_NO_MORE_FDS;

	ObjectDeleter<FileDiskDevice> fileDev(new FileDiskDevice());
	strlcpy(fileDev->filePath, realPath, sizeof(fileDev->filePath));
	fileDev->loopNumber = loopNum;
	fileDev->isReadOnly = (access(realPath, W_OK) != 0);

	status_t status = setup_loop_device(realPath, loopNum, fileDev->isReadOnly,
		fileDev->loopPath, sizeof(fileDev->loopPath));
	if (status != B_OK)
		return status;

	fileDev->id = make_partition_id(fileDev->loopPath);
	FileDiskDevice* device = fileDev.Detach();
	gFileDevices[device->id] = device;

	return device->id;
}


status_t
_kern_unregister_file_device(partition_id deviceID, const char* filename)
{
	CALLED();

	std::lock_guard<std::mutex> lock(gFileDiskLock);

	FileDiskDevice* fileDev = nullptr;

	if (deviceID != B_INVALID_DEV) {
		auto it = gFileDevices.find(deviceID);
		if (it != gFileDevices.end())
			fileDev = it->second;
	} else if (filename) {
		char realPath[PATH_MAX];
		if (realpath(filename, realPath) == nullptr)
			strlcpy(realPath, filename, sizeof(realPath));

		for (auto& pair : gFileDevices) {
			if (strcmp(pair.second->filePath, realPath) == 0) {
				fileDev = pair.second;
				break;
			}
		}
	}

	if (!fileDev)
		return B_ENTRY_NOT_FOUND;

	detach_loop_device(fileDev->loopPath);
	gFileDevices.erase(fileDev->id);

	delete fileDev;
	return B_OK;
}


status_t
_kern_get_file_disk_device_path(partition_id id, char* buffer, size_t bufferSize)
{
	CALLED();

	if (buffer == nullptr || bufferSize == 0)
		return B_BAD_VALUE;

	std::lock_guard<std::mutex> lock(gFileDiskLock);

	auto it = gFileDevices.find(id);
	if (it == gFileDevices.end())
		return B_ENTRY_NOT_FOUND;

	if (strlcpy(buffer, it->second->filePath, bufferSize) >= bufferSize)
		return B_BUFFER_OVERFLOW;

	return B_OK;
}


status_t
_kern_get_disk_system_info(disk_system_id id, struct user_disk_system_info* info)
{
	CALLED();

	if (info == nullptr)
		return B_BAD_VALUE;

	int count = get_disk_system_count();
	if (id < 0 || id >= count)
		return B_ENTRY_NOT_FOUND;

	info->id = gDiskSystems[id].id;
	strlcpy(info->name, gDiskSystems[id].name, sizeof(info->name));
	strlcpy(info->short_name, gDiskSystems[id].shortName, sizeof(info->short_name));
	strlcpy(info->pretty_name, gDiskSystems[id].prettyName, sizeof(info->pretty_name));
	info->flags = gDiskSystems[id].flags;

	return B_OK;
}


status_t
_kern_get_next_disk_system_info(int32* cookie, struct user_disk_system_info* info)
{
	CALLED();

	if (cookie == nullptr || info == nullptr)
		return B_BAD_VALUE;

	int count = get_disk_system_count();
	if (*cookie < 0 || *cookie >= count)
		return B_ENTRY_NOT_FOUND;

	int idx = *cookie;
	(*cookie)++;

	info->id = gDiskSystems[idx].id;
	strlcpy(info->name, gDiskSystems[idx].name, sizeof(info->name));
	strlcpy(info->short_name, gDiskSystems[idx].shortName, sizeof(info->short_name));
	strlcpy(info->pretty_name, gDiskSystems[idx].prettyName, sizeof(info->pretty_name));
	info->flags = gDiskSystems[idx].flags;

	return B_OK;
}


status_t
_kern_find_disk_system(const char* name, struct user_disk_system_info* info)
{
	CALLED();

	if (name == nullptr || info == nullptr)
		return B_BAD_VALUE;

	int count = get_disk_system_count();
	for (int i = 0; i < count; i++) {
		if (strcmp(gDiskSystems[i].name, name) == 0 ||
			strcmp(gDiskSystems[i].shortName, name) == 0 ||
			strcmp(gDiskSystems[i].prettyName, name) == 0) {
			info->id = gDiskSystems[i].id;
			strlcpy(info->name, gDiskSystems[i].name, sizeof(info->name));
			strlcpy(info->short_name, gDiskSystems[i].shortName, sizeof(info->short_name));
			strlcpy(info->pretty_name, gDiskSystems[i].prettyName, sizeof(info->pretty_name));
			info->flags = gDiskSystems[i].flags;
			return B_OK;
		}
	}

	return B_ENTRY_NOT_FOUND;
}


// Stubs
status_t _kern_defragment_partition(partition_id, int32*) { return B_NOT_SUPPORTED; }
status_t _kern_repair_partition(partition_id, int32*, bool) { return B_NOT_SUPPORTED; }
status_t _kern_resize_partition(partition_id, int32*, partition_id, int32*, off_t, off_t) { return B_NOT_SUPPORTED; }
status_t _kern_move_partition(partition_id, int32*, partition_id, int32*, off_t, partition_id*, int32*, int32) { return B_NOT_SUPPORTED; }
status_t _kern_set_partition_name(partition_id, int32*, partition_id, int32*, const char*) { return B_NOT_SUPPORTED; }
status_t _kern_set_partition_content_name(partition_id, int32*, const char*) { return B_NOT_SUPPORTED; }
status_t _kern_set_partition_type(partition_id, int32*, partition_id, int32*, const char*) { return B_NOT_SUPPORTED; }
status_t _kern_set_partition_parameters(partition_id, int32*, partition_id, int32*, const char*) { return B_NOT_SUPPORTED; }
status_t _kern_set_partition_content_parameters(partition_id, int32*, const char*) { return B_NOT_SUPPORTED; }
status_t _kern_initialize_partition(partition_id, int32*, const char*, const char*, const char*) { return B_NOT_SUPPORTED; }
status_t _kern_uninitialize_partition(partition_id, int32*, partition_id, int32*) { return B_NOT_SUPPORTED; }
status_t _kern_create_child_partition(partition_id, int32*, off_t, off_t, const char*, const char*, const char*, partition_id*, int32*) { return B_NOT_SUPPORTED; }
status_t _kern_delete_child_partition(partition_id, int32*, partition_id, int32) { return B_NOT_SUPPORTED; }


status_t
_kern_get_partition_path(partition_id id, char* buffer, size_t bufferSize)
{
	CALLED();

	if (buffer == nullptr || bufferSize == 0)
		return B_BAD_VALUE;

	DirCloser devDir(opendir("/dev"));
	if (!devDir.IsSet())
		return B_ERROR;

	struct dirent* entry;
	while ((entry = readdir(devDir.Get())) != nullptr) {
		if (entry->d_name[0] == '.')
			continue;

		char devPath[PATH_MAX];
		snprintf(devPath, sizeof(devPath), "/dev/%s", entry->d_name);

		struct stat st;
		if (stat(devPath, &st) == 0 && S_ISBLK(st.st_mode)) {
			if ((partition_id)st.st_rdev == id) {
				if (strlcpy(buffer, devPath, bufferSize) >= bufferSize)
					return B_BUFFER_OVERFLOW;
				return B_OK;
			}
		}
	}

	return B_ENTRY_NOT_FOUND;
}


status_t
_kern_get_partition_mount_point(partition_id id, char* buffer, size_t bufferSize)
{
	CALLED();

	if (buffer == nullptr || bufferSize == 0)
		return B_BAD_VALUE;

	char devPath[PATH_MAX];
	status_t status = _kern_get_partition_path(id, devPath, sizeof(devPath));
	if (status != B_OK)
		return status;

	if (!BKernelPrivate::get_mount_info_by_device(devPath, buffer, bufferSize,
			nullptr, 0)) {
		return B_ERROR;
	}

	return B_OK;
}


status_t
_kern_mount_partition(partition_id id, const char* mountPoint,
	const char* diskSystem, const char* parameters, uint32 flags)
{
	CALLED();

	char devPath[PATH_MAX];
	status_t status = _kern_get_partition_path(id, devPath, sizeof(devPath));
	if (status != B_OK)
		return status;

	char existingMount[PATH_MAX];
	if (BKernelPrivate::get_mount_info_by_device(devPath, existingMount,
			sizeof(existingMount), nullptr, 0)) {
		return B_BUSY;
	}

	const char* fsType = nullptr;
	char detectedFs[64] = {0};

	if (diskSystem && diskSystem[0] != '\0') {
		// Callers pass legacy names; mount(2) wants Linux names.
		fsType = BKernelPrivate::translate_fs_to_linux(diskSystem);
	} else if (BKernelPrivate::detect_filesystem(devPath, detectedFs,
			sizeof(detectedFs))) {
		fsType = detectedFs;
	}

	if (!fsType || fsType[0] == '\0')
		return B_ERROR;

	char mountDir[PATH_MAX];
	if (mountPoint && mountPoint[0] != '\0') {
		strlcpy(mountDir, mountPoint, sizeof(mountDir));
	} else {
		const char* devName = strrchr(devPath, '/');
		devName = devName ? devName + 1 : devPath;
		// Truncation only makes mkdir() fail below.
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wformat-truncation"
#endif
		snprintf(mountDir, sizeof(mountDir), "%s/%s", DEFAULT_MOUNT_BASE, devName);
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif
	}

	if (mkdir(mountDir, 0755) < 0 && errno != EEXIST)
		return -errno;

	unsigned long mountFlags = 0;
	if (flags & B_MOUNT_READ_ONLY)
		mountFlags |= MS_RDONLY;
	if (BKernelPrivate::is_readonly_filesystem(fsType))
		mountFlags |= MS_RDONLY;

	char options[MOUNT_OPTIONS_SIZE] = {0};
	// _kern_mount_partition has no threaded owner, so pass (uid_t)-1 ->
	// the caller's own ids.
	BKernelPrivate::build_mount_options(fsType, nullptr, (uid_t)-1, (gid_t)-1,
		options, sizeof(options));

	status = BKernelPrivate::add_device_mount_options(fsType, devPath,
		options, sizeof(options));
	if (status != B_OK) {
		rmdir(mountDir);
		return status;
	}

	const char* mountData = options[0] != '\0' ? options : nullptr;

	int ret = mount(devPath, mountDir, fsType, mountFlags, mountData);
	if (ret < 0) {
		status_t err = -errno;

		if (mountData)
			ret = mount(devPath, mountDir, fsType, mountFlags, nullptr);

		if (ret < 0) {
			rmdir(mountDir);
			return BKernelPrivate::explain_mount_failure(fsType, devPath,
				err);
		}
	}

	return B_OK;
}


status_t
_kern_unmount_partition(partition_id id, uint32 flags)
{
	CALLED();

	char devPath[PATH_MAX];
	status_t status = _kern_get_partition_path(id, devPath, sizeof(devPath));
	if (status != B_OK)
		return status;

	char mountPoint[PATH_MAX];
	if (!BKernelPrivate::get_mount_info_by_device(devPath, mountPoint, sizeof(mountPoint), nullptr, 0))
		return B_ERROR;

	int umountFlags = 0;
	if (flags & B_FORCE_UNMOUNT)
		umountFlags |= MNT_FORCE;

	int ret = umount2(mountPoint, umountFlags);
	if (ret < 0) {
		int err = errno;

		if (err == EBUSY && (flags & B_FORCE_UNMOUNT)) {
			ret = umount2(mountPoint, MNT_DETACH);
			if (ret < 0)
				return -errno;
		} else {
			return -err;
		}
	}

	rmdir(mountPoint);
	return B_OK;
}


} // extern "C"


__attribute__((destructor))
static void
disk_device_cleanup()
{
	std::lock_guard<std::mutex> iteratorLock(gIteratorLock);
	for (auto& pair : gIterators) {
		if (pair.second->dir)
			closedir(pair.second->dir);
		delete pair.second;
	}
	gIterators.clear();

	std::lock_guard<std::mutex> fileDiskLock(gFileDiskLock);
	for (auto& pair : gFileDevices) {
		if (pair.second->loopPath[0] != '\0')
			detach_loop_device(pair.second->loopPath);
		delete pair.second;
	}
	gFileDevices.clear();
}
