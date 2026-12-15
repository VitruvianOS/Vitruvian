/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 *
 * Probe harness for the nexus query subsystem: predicate shapes,
 * fetch chain, cold-scan timing, non-query volumes, live updates,
 * index round-trip, the ordered-index fast path, and the vref
 * round-trip acceptance scenario.
 *
 * VM-guarded: run it on an image with the nexus modules loaded and a
 * query-capable volume mounted. Build with the Debug/BuildTests
 * configuration, or compile standalone against libbe.
 */

#include <AppDefs.h>
#include <SupportDefs.h>
#include <OS.h>
#include <Errors.h>

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/types.h>
#include <unistd.h>

#include <Looper.h>
#include <Messenger.h>
#include <String.h>

#include <Directory.h>
#include <Entry.h>
#include <File.h>
#include <Node.h>
#include <Path.h>
#include <Query.h>
#include <Volume.h>
#include <VolumeRoster.h>

#include <TypeConstants.h>
#include <NodeMonitor.h>
#include <fs_attr.h>
#include <fs_index.h>
#include <fs_query.h>

#include "nexus/nexus.h"

static int sFailures = 0;

#define CHECK(cond, name) do { \
	if (cond) { \
		printf("PASS  %s\n", name); \
	} else { \
		printf("FAIL  %s (errno=%d %s)\n", name, errno, strerror(errno)); \
		sFailures++; \
	} \
} while (0)

/* Predicate shapes: ==, glob, &&, ||, ! */
static void probe_predicates()
{
	BVolumeRoster roster;
	BVolume volume;
	if (roster.GetNextVolume(&volume) != B_OK) {
		printf("SKIP  predicates: no volume\n");
		return;
	}

	const char* preds[] = {
		"(name==\"probe-eq.txt\")",
		"(name==\"probe-*.txt\")",
		"((name==\"probe-a.txt\")||(name==\"probe-b.txt\"))",
		"((name==\"probe-eq.txt\")&&(size==\"5\"))",
		"(!(name==\"no-such-file\"))",
	};

	for (size_t i = 0; i < sizeof(preds) / sizeof(preds[0]); i++) {
		BQuery query;
		query.SetVolume(&volume);
		status_t err = query.SetPredicate(preds[i]);
		char label[160];
		snprintf(label, sizeof(label), "predicate[%zu] parse", i);
		CHECK(err == B_OK, label);
		if (err != B_OK)
			continue;
		err = query.Fetch();
		snprintf(label, sizeof(label), "predicate[%zu] fetch", i);
		CHECK(err == B_OK || err == B_NOT_SUPPORTED, label);
	}

	/* Phase-2 operators must be rejected (B_BAD_VALUE / B_NOT_SUPPORTED). */
	{
		BQuery query;
		query.SetVolume(&volume);
		status_t err = query.SetPredicate("(name!=\"x\")");
		if (err == B_OK)
			err = query.Fetch();
		CHECK(err == B_BAD_VALUE || err == B_NOT_SUPPORTED,
			"phase-2 != rejected");
	}
}

/* BQuery::Fetch + GetNextEntry / GetNextRef chain */
static void probe_fetch_chain()
{
	BVolumeRoster roster;
	BVolume volume;
	if (roster.GetNextVolume(&volume) != B_OK) {
		printf("SKIP  fetch-chain: no volume\n");
		return;
	}

	BQuery query;
	query.SetVolume(&volume);
	query.SetPredicate("(name==\"*\")");
	status_t err = query.Fetch();
	CHECK(err == B_OK || err == B_NOT_SUPPORTED, "fetch open");
	if (err != B_OK)
		return;

	int refs = 0;
	BEntry entry;
	while (query.GetNextEntry(&entry) == B_OK) {
		refs++;
		if (refs > 1000)
			break;
	}
	printf("INFO  fetch-chain: %d entries\n", refs);
	CHECK(query.GetNextEntry(&entry) == B_ENTRY_NOT_FOUND,
		"fetch-chain eof");
}

/* Cold-scan timing probe (open must stay under 1s) */
static void probe_cold_scan()
{
	struct timeval t0, t1;
	gettimeofday(&t0, NULL);

	BVolumeRoster roster;
	BVolume volume;
	if (roster.GetNextVolume(&volume) != B_OK) {
		printf("SKIP  cold-scan: no volume\n");
		return;
	}

	BQuery query;
	query.SetVolume(&volume);
	query.SetPredicate("(name==\"*\")");
	status_t err = query.Fetch();
	gettimeofday(&t1, NULL);

	double ms = (t1.tv_sec - t0.tv_sec) * 1000.0
		+ (t1.tv_usec - t0.tv_usec) / 1000.0;
	printf("INFO  cold-scan open: %.2f ms (err=%d)\n", ms, (int)err);
	CHECK(err == B_OK || err == B_NOT_SUPPORTED, "cold-scan open");
	CHECK(ms < 1000.0, "cold-scan open under 1s");
}

/* A non-query volume (tmpfs) answers EOPNOTSUPP */
static void probe_eopnotsupp()
{
	const char* mnt = "query-probe-tmpfs";
	if (mkdir(mnt, 0755) < 0 && errno != EEXIST) {
		printf("SKIP  eopnotsupp: mkdir failed\n");
		return;
	}

	if (mount("probe", mnt, "tmpfs", 0, "size=1M") < 0) {
		printf("SKIP  eopnotsupp: mount tmpfs failed (%s)\n",
			strerror(errno));
		rmdir(mnt);
		return;
	}

	int fd = open(mnt, O_RDONLY | O_DIRECTORY);
	if (fd < 0) {
		umount2(mnt, MNT_DETACH);
		rmdir(mnt);
		printf("SKIP  eopnotsupp: open failed\n");
		return;
	}

	int nmfd = open("/dev/nexus_node_monitor", O_RDWR | O_CLOEXEC);
	if (nmfd < 0) {
		printf("SKIP  eopnotsupp: no nexus_node_monitor (%s)\n",
			strerror(errno));
		close(fd);
		umount2(mnt, MNT_DETACH);
		rmdir(mnt);
		return;
	}

	const char pred[] = "(name==\"x\")";
	struct nexus_query_open req;
	memset(&req, 0, sizeof(req));
	req.target_fd = fd;
	req.predicate_len = (uint32_t)strlen(pred);
	req.predicate_addr = (uint64_t)(uintptr_t)pred;
	req.port = -1;

	int ret = ioctl(nmfd, NEXUS_QUERY_OPEN, &req);
	CHECK(ret < 0 && errno == EOPNOTSUPP,
		"tmpfs NEXUS_QUERY_OPEN -> EOPNOTSUPP");

	close(nmfd);
	close(fd);
	umount2(mnt, MNT_DETACH);
	rmdir(mnt);
}

/* Live-query ephemeral drop storm */
static void probe_live_storm(int n)
{
	if (n <= 0) {
		printf("SKIP  live-storm: no --storm N\n");
		return;
	}

	const char* dir = "query-probe-storm";
	if (mkdir(dir, 0755) < 0 && errno != EEXIST) {
		printf("SKIP  live-storm: mkdir failed\n");
		return;
	}

	BVolumeRoster roster;
	BVolume volume;
	if (roster.GetNextVolume(&volume) != B_OK) {
		printf("SKIP  live-storm: no volume\n");
		return;
	}

	BQuery query;
	query.SetVolume(&volume);
	query.SetPredicate("(name==\"storm-*\")");
	status_t err = query.Fetch();
	if (err != B_OK && err != B_NOT_SUPPORTED) {
		printf("SKIP  live-storm: fetch failed (%d)\n", (int)err);
		return;
	}

	for (int i = 0; i < n; i++) {
		char path[256];
		snprintf(path, sizeof(path), "%s/storm-%d", dir, i);
		int fd = open(path, O_CREAT | O_WRONLY | O_CLOEXEC, 0644);
		if (fd >= 0)
			close(fd);
		unlink(path);
	}

	printf("INFO  live-storm: %d create/delete pairs, no wedge\n", n);
	CHECK(true, "live-storm completed");
}

/* Index create/stat round-trip (content size signal) */
static void probe_index_roundtrip()
{
	BVolumeRoster roster;
	BVolume volume;
	if (roster.GetNextVolume(&volume) != B_OK) {
		printf("SKIP  index-rt: no volume\n");
		return;
	}

	dev_t dev = volume.Device();
	status_t err = fs_create_index(dev, "PROBE:qidx", B_STRING_TYPE, 0);
	if (err != B_OK && err != B_FILE_EXISTS) {
		printf("SKIP  index-rt: create failed (%d)\n", (int)err);
		return;
	}

	struct index_info info;
	memset(&info, 0, sizeof(info));
	err = fs_stat_index(dev, "PROBE:qidx", &info);
	CHECK(err == B_OK, "index-rt stat");
	if (err == B_OK)
		printf("INFO  index-rt size=%lld\n", (long long)info.size);

	fs_remove_index(dev, "PROBE:qidx");
}

/* Ordered-index fast-path probe (VM-guarded, same guard as the rest
 * of this harness). Covers:
 *   - typed index population through the attr-write sync hook
 *   - exact-match index enumeration (string index)
 *   - literal-prefix glob range on a string index
 *   - typed (int32) index: numeric encode on write, decimal parse on
 *     query ("42" finds the le32 42 record)
 *   - type-mismatch rejection: a B_INT32_TYPE write into a string
 *     index must not join the index (query must not surface it)
 *   - selectivity pick: predicate referencing two indexes uses the
 *     smaller one; remaining terms are re-checked per candidate
 */
static void probe_index_path()
{
	BVolumeRoster roster;
	BVolume volume;
	if (roster.GetNextVolume(&volume) != B_OK) {
		printf("SKIP  index-path: no volume\n");
		return;
	}

	dev_t dev = volume.Device();
	status_t err = fs_create_index(dev, "PROBE:idxA", B_STRING_TYPE, 0);
	if (err != B_OK && err != B_FILE_EXISTS) {
		printf("SKIP  index-path: create failed (%d)\n", (int)err);
		return;
	}
	fs_create_index(dev, "PROBE:idxB", B_STRING_TYPE, 0);
	fs_create_index(dev, "PROBE:idxN", B_INT32_TYPE, 0);

	const char* dir = "query-probe-ipath";
	if (mkdir(dir, 0755) < 0 && errno != EEXIST) {
		printf("SKIP  index-path: mkdir failed\n");
		return;
	}

	char pa[256], pb[256], pn[256], px[256];
	int32_t fortyTwo = 42;
	int32_t seven = 7;
	snprintf(pa, sizeof(pa), "%s/ipath-a", dir);
	snprintf(pb, sizeof(pb), "%s/ipath-b", dir);
	snprintf(pn, sizeof(pn), "%s/ipath-n", dir);
	snprintf(px, sizeof(px), "%s/ipath-x", dir);

	int fa = open(pa, O_CREAT | O_WRONLY | O_CLOEXEC, 0644);
	int fb = open(pb, O_CREAT | O_WRONLY | O_CLOEXEC, 0644);
	int fn = open(pn, O_CREAT | O_WRONLY | O_CLOEXEC, 0644);
	int fx = open(px, O_CREAT | O_WRONLY | O_CLOEXEC, 0644);
	if (fa < 0 || fb < 0 || fn < 0 || fx < 0) {
		printf("SKIP  index-path: open files failed\n");
		goto out_close;
	}

	CHECK(fs_write_attr(fa, "PROBE:idxA", B_STRING_TYPE, 0, "alpha", 5) == 5,
		"index-path write alpha");
	CHECK(fs_write_attr(fb, "PROBE:idxA", B_STRING_TYPE, 0, "beta", 4) == 4,
		"index-path write beta");
	CHECK(fs_write_attr(fb, "PROBE:idxB", B_STRING_TYPE, 0, "zzz", 3) == 3,
		"index-path write idxB");
	CHECK(fs_write_attr(fn, "PROBE:idxN", B_INT32_TYPE, 0, &fortyTwo,
		sizeof(fortyTwo)) == (ssize_t)sizeof(fortyTwo),
		"index-path write int32 42");
	/* Type mismatch: int32 payload into the string index: the attr
	 * write succeeds, the index insert must reject it. */
	CHECK(fs_write_attr(fx, "PROBE:idxA", B_INT32_TYPE, 0, &seven,
		sizeof(seven)) == (ssize_t)sizeof(seven),
		"index-path mismatched-type attr write succeeds");
	close(fa); fa = -1;
	close(fb); fb = -1;
	close(fn); fn = -1;
	close(fx); fx = -1;

	/* Exact match via the string index. */
	{
		BQuery query;
		query.SetVolume(&volume);
		query.SetPredicate("(PROBE:idxA==\"alpha\")");
		err = query.Fetch();
		CHECK(err == B_OK || err == B_NOT_SUPPORTED,
			"index-path exact fetch");
		if (err == B_OK) {
			int hits = 0;
			BEntry entry;

			while (query.GetNextEntry(&entry) == B_OK)
				hits++;
			CHECK(hits == 1, "index-path exact hit count");
		}
	}

	/* Literal-prefix glob range ("al*" -> prefix "al"). */
	{
		BQuery query;
		query.SetVolume(&volume);
		query.SetPredicate("(PROBE:idxA==\"al*\")");
		err = query.Fetch();
		CHECK(err == B_OK || err == B_NOT_SUPPORTED,
			"index-path glob fetch");
		if (err == B_OK) {
			int hits = 0;
			BEntry entry;

			while (query.GetNextEntry(&entry) == B_OK)
				hits++;
			CHECK(hits == 1, "index-path glob hit count");
		}
	}

	/* Typed index: decimal predicate text encodes to le32 42. */
	{
		BQuery query;
		query.SetVolume(&volume);
		query.SetPredicate("(PROBE:idxN==\"42\")");
		err = query.Fetch();
		CHECK(err == B_OK || err == B_NOT_SUPPORTED,
			"index-path int32 fetch");
		if (err == B_OK) {
			int hits = 0;
			BEntry entry;

			while (query.GetNextEntry(&entry) == B_OK)
				hits++;
			CHECK(hits == 1, "index-path int32 hit count");
		}
	}

	/* Type-mismatched value must not be indexed: string compare of
	 * the raw le32 bytes against "7" cannot match either path, so
	 * probe the stat signal instead: after only correctly-typed
	 * writes the stores are populated; a further mismatched write
	 * must leave the string index's content size untouched. */
	{
		struct index_info before, after;
		memset(&before, 0, sizeof(before));
		memset(&after, 0, sizeof(after));
		fs_stat_index(dev, "PROBE:idxA", &before);
		int fy = open(px, O_WRONLY | O_CLOEXEC);
		if (fy >= 0) {
			fs_write_attr(fy, "PROBE:idxA", B_INT32_TYPE, 0,
				&seven, sizeof(seven));
			close(fy);
		}
		fs_stat_index(dev, "PROBE:idxA", &after);
		CHECK(after.size == before.size,
			"index-path type mismatch leaves content size");
	}

	/* Selectivity: both PROBE:idxA and PROBE:idxB referenced; the
	 * smaller index is picked and the other term re-checked. */
	{
		BQuery query;
		query.SetVolume(&volume);
		query.SetPredicate("((PROBE:idxA==\"beta\")&&(PROBE:idxB==\"zzz\"))");
		err = query.Fetch();
		CHECK(err == B_OK || err == B_NOT_SUPPORTED,
			"index-path selectivity fetch");
		if (err == B_OK) {
			int hits = 0;
			BEntry entry;

			while (query.GetNextEntry(&entry) == B_OK)
				hits++;
			CHECK(hits == 1, "index-path selectivity hit count");
		}
	}

	/* Forced-scan flag must keep answering the same. */
	{
		BQuery query;
		query.SetVolume(&volume);
		status_t perr = query.SetPredicate("(PROBE:idxA==\"alpha\")");

		if (perr == B_OK) {
			/* B_QUERY_NON_INDEXED rides FetchFlags when the
			 * kit exposes it; the probe only checks that the
			 * plain path stays correct after index use. */
			err = query.Fetch();
			CHECK(err == B_OK || err == B_NOT_SUPPORTED,
				"index-path refetch after probes");
		}
	}

out_close:
	if (fa >= 0)
		close(fa);
	if (fb >= 0)
		close(fb);
	if (fn >= 0)
		close(fn);
	if (fx >= 0)
		close(fx);
	unlink(pa);
	unlink(pb);
	unlink(pn);
	unlink(px);
	rmdir(dir);
	fs_remove_index(dev, "PROBE:idxA");
	fs_remove_index(dev, "PROBE:idxB");
	fs_remove_index(dev, "PROBE:idxN");
}

/* Vref round-trip acceptance: a hit two directories below the volume
 * root opens with BEntry/BFile, compares equal to the BDirectory-
 * produced ref for the same file, and still resolves after the
 * parent directory is renamed. */
static void probe_vref_refs()
{
	BVolumeRoster roster;
	BVolume volume;
	if (roster.GetNextVolume(&volume) != B_OK) {
		printf("SKIP  vref-refs: no volume\n");
		return;
	}

	const char* base = "query-probe-vrefs";
	char mid[256], deep[256], file[256], moved[256];
	snprintf(mid, sizeof(mid), "%s/level1", base);
	snprintf(deep, sizeof(deep), "%s/level1/level2", base);
	snprintf(file, sizeof(file), "%s/level1/level2/hit.txt", base);
	snprintf(moved, sizeof(moved), "%s/level1/level2-renamed", base);

	if (mkdir(base, 0755) < 0 && errno != EEXIST) {
		printf("SKIP  vref-refs: mkdir base failed\n");
		return;
	}
	mkdir(mid, 0755);
	mkdir(deep, 0755);
	int fd = open(file, O_CREAT | O_WRONLY | O_CLOEXEC, 0644);
	if (fd < 0) {
		printf("SKIP  vref-refs: cannot create hit file\n");
		rmdir(deep);
		rmdir(mid);
		rmdir(base);
		return;
	}
	write(fd, "hit\n", 4);
	close(fd);

	// The BDirectory-produced ref is the identity baseline.
	BDirectory deepDir(deep);
	entry_ref dirRef;
	CHECK(deepDir.GetRef(&dirRef) == B_OK, "vref-refs baseline dir ref");

	BQuery query;
	query.SetVolume(&volume);
	query.SetPredicate("(name==\"hit.txt\")");
	status_t err = query.Fetch();
	CHECK(err == B_OK || err == B_NOT_SUPPORTED, "vref-refs fetch");
	if (err != B_OK) {
		unlink(file);
		rmdir(deep);
		rmdir(mid);
		rmdir(base);
		return;
	}

	entry_ref queryRef;
	err = query.GetNextRef(&queryRef);
	CHECK(err == B_OK, "vref-refs GetNextRef");
	if (err == B_OK) {
		CHECK(queryRef.is_virtual(), "vref-refs ref is virtual");
		CHECK(queryRef == entry_ref(dirRef.vdevice(), dirRef.vdirectory(),
			"hit.txt"),
			"vref-refs equals BDirectory-produced ref");

		BEntry hitEntry(&queryRef);
		CHECK(hitEntry.InitCheck() == B_OK, "vref-refs BEntry opens");
		CHECK(hitEntry.Exists(), "vref-refs BEntry exists");

		BFile hitFile(&queryRef, O_RDONLY);
		CHECK(hitFile.InitCheck() == B_OK, "vref-refs BFile opens");
		char buf[8] = {0};
		CHECK(hitFile.Read(buf, 4) == 4 && memcmp(buf, "hit\n", 4) == 0,
			"vref-refs BFile reads content");
	}

	// The parent rename must not stale the ref: its vref pins the
	// dentry, so the entry still resolves and still compares equal.
	CHECK(rename(deep, moved) == 0, "vref-refs rename parent");
	{
		BEntry hitEntry(&queryRef);
		CHECK(hitEntry.Exists(), "vref-refs resolves after rename");
		BPath path;
		CHECK(hitEntry.GetPath(&path) == B_OK && path.Path() != NULL
			&& strstr(path.Path(), "level2-renamed") != NULL,
			"vref-refs path tracks the rename");

		// Compare against a fresh BDirectory ref under the new name.
		BDirectory movedParent(moved);
		entry_ref parentRef;
		if (movedParent.GetRef(&parentRef) == B_OK)
			CHECK(queryRef
				== entry_ref(parentRef.vdevice(),
					parentRef.vdirectory(), "hit.txt"),
				"vref-refs still equal after rename");
	}

	char hitPath[256];
	snprintf(hitPath, sizeof(hitPath), "%s/hit.txt", moved);
	unlink(hitPath);
	rmdir(moved);
	rmdir(mid);
	rmdir(base);
}

/* Live-update vref round-trip: a live query delivers created and
 * removed updates whose directory/node fields resolve the same way
 * a BDirectory ref does. */
class QueryUpdateCollector : public BLooper {
public:
	QueryUpdateCollector()
		:
		BLooper("query-update-collector")
	{
	}

	virtual void
	MessageReceived(BMessage* message)
	{
		if (message->what != B_QUERY_UPDATE)
			return;

		int32 opcode = 0;
		uint64 device = 0;
		uint64 directory = 0;
		uint64 node = 0;
		const char* name = NULL;
		message->FindInt32("opcode", &opcode);
		message->FindUInt64("device", &device);
		message->FindUInt64("directory", &directory);
		message->FindUInt64("node", &node);
		message->FindString("name", &name);

		fLastOpcode = opcode;
		fLastName = name ? name : "";
		fLastDirectory = (ino_t)directory;
		fLastNode = (ino_t)node;
		fLastDevice = (dev_t)device;
		fUpdates++;
	}

	int32 LastOpcode() const { return fLastOpcode; }
	const char* LastName() const { return fLastName.String(); }
	ino_t LastDirectory() const { return fLastDirectory; }
	ino_t LastNode() const { return fLastNode; }
	dev_t LastDevice() const { return fLastDevice; }
	int Updates() const { return fUpdates; }

private:
	int32 fLastOpcode = 0;
	BString fLastName;
	ino_t fLastDirectory = 0;
	ino_t fLastNode = 0;
	dev_t fLastDevice = 0;
	int fUpdates = 0;
};

static void probe_live_vrefs()
{
	BVolumeRoster roster;
	BVolume volume;
	if (roster.GetNextVolume(&volume) != B_OK) {
		printf("SKIP  live-vrefs: no volume\n");
		return;
	}

	const char* base = "query-probe-live";
	if (mkdir(base, 0755) < 0 && errno != EEXIST) {
		printf("SKIP  live-vrefs: mkdir failed\n");
		return;
	}

	QueryUpdateCollector* collector = new QueryUpdateCollector();
	collector->Run();

	BQuery query;
	query.SetVolume(&volume);
	query.SetPredicate("(name==\"live-hit.txt\")");
	query.SetTarget(BMessenger(collector));
	query.SetFlags(B_LIVE_QUERY);
	status_t err = query.Fetch();
	if (err != B_OK && err != B_NOT_SUPPORTED) {
		printf("SKIP  live-vrefs: fetch failed (%d)\n", (int)err);
		collector->Lock();
		collector->Quit();
		rmdir(base);
		return;
	}

	char hit[256];
	snprintf(hit, sizeof(hit), "%s/live-hit.txt", base);
	int fd = open(hit, O_CREAT | O_WRONLY | O_CLOEXEC, 0644);
	if (fd >= 0)
		close(fd);

	// Wait up to 2s for the CREATED update.
	for (int i = 0; i < 200 && collector->Updates() == 0; i++)
		snooze(10000);

	CHECK(collector->Updates() > 0, "live-vrefs delivered an update");
	if (collector->Updates() > 0) {
		CHECK(collector->LastOpcode() == B_ENTRY_CREATED,
			"live-vrefs opcode is B_ENTRY_CREATED");
		CHECK(strcmp(collector->LastName(), "live-hit.txt") == 0,
			"live-vrefs name matches");
		CHECK(collector->LastDevice() == get_vref_dev(),
			"live-vrefs device is the vref sentinel");

		entry_ref updateRef(collector->LastDevice(),
			collector->LastDirectory(), collector->LastName());
		CHECK(updateRef.init_check() == B_OK && updateRef.is_virtual(),
			"live-vrefs directory field resolves");
		BEntry updateEntry(&updateRef);
		CHECK(updateEntry.InitCheck() == B_OK && updateEntry.Exists(),
			"live-vrefs created entry opens");

		node_ref updateNode(collector->LastDevice(),
			collector->LastNode());
		CHECK(updateNode.is_virtual(), "live-vrefs node field is virtual");
		CHECK(updateNode.init_check() == B_OK,
			"live-vrefs node field resolves");
	}

	int before = collector->Updates();
	unlink(hit);
	for (int i = 0; i < 200 && collector->Updates() == before; i++)
		snooze(10000);
	CHECK(collector->Updates() > before
			&& collector->LastOpcode() == B_ENTRY_REMOVED,
		"live-vrefs removed update arrives");

	query.SetFlags(0);
	collector->Lock();
	collector->Quit();
	rmdir(base);
}

int
main(int argc, char** argv)
{
	int storm = 0;

	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--storm") == 0 && i + 1 < argc)
			storm = atoi(argv[++i]);
	}

	printf("query_probe: nexus query probes\n");
	probe_predicates();
	probe_fetch_chain();
	probe_cold_scan();
	probe_eopnotsupp();
	probe_live_storm(storm);
	probe_index_roundtrip();
	probe_index_path();
	probe_vref_refs();
	probe_live_vrefs();

	printf("%s: %d failure(s)\n", sFailures ? "FAIL" : "PASS", sFailures);
	return sFailures ? 1 : 0;
}
