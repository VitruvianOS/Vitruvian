/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the GPL License.
 */

// janus_session: bounded-lifetime login layer of the janus split, forked
// fresh per login. Owns that login's PAM session, seat, and fan-out.

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <limits.h>
#include <poll.h>
#include <pthread.h>
#include <pwd.h>
#include <locale.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#include <string>

extern "C" {
#include <drm/drm.h>
#include <drm/virtgpu_drm.h>
#include <libseat.h>
#include <libudev.h>
#include <security/pam_appl.h>

#include <File.h>
#include <DataIO.h>
#include <Message.h>

#include <locale/LinuxLocale.h>
}

#include <AppDefs.h>
#include <File.h>
#include <Message.h>
#include <Messenger.h>
#include <OS.h>
#include <BFutexLocker.h>

#include <device/DrmDeviceSelect.h>
#include <kernel/util/KMessage.h>

#include <LaunchDaemonDefs.h>
#include <MessengerPrivate.h>
#include <NexusNamespace.h>
#include <RegistrarDefs.h>
#include <syscalls.h>

#include <SupervisionRules.h>

#include "RestrictedSession.h"


// The login's own fan-out, direct children of this process.
struct KnownServer {
	const char* name;
	const char* signature;
	bool        needs_drm;
	bool        essential;
	// A crash shows a Terminal and the restart waits for it to close.
	bool        crash_window;
	// Runs in the user's cell when the account is restricted.
	bool        user_side;
	// NULL takes the default burst limit below.
	const RestartPolicy* restart;
};

// 5 restarts inside 30 s, then give up for this login; each wait doubles
// from a second up to the cap.
static const RestartPolicy kDefaultRestartPolicy = { 5, 30 * 1000000LL, 8 * 1000000LL };
// The window server is the whole session: shorter cap so a black screen
// comes back inside the same half minute.
static const RestartPolicy kDisplayRestartPolicy = { 5, 30 * 1000000LL, 4 * 1000000LL };

static const KnownServer kFanOutServers[] = {
	// A relaunched registrar keeps no roster: live apps never re-register
	// with it, so only future launches show up until they restart.
	{ "registrar",           B_REGISTRAR_SIGNATURE,                     false, true,  false, false, NULL },
	{ "app_server",          "application/x-vnd.vos-app_server",      true,  true,  false, false, &kDisplayRestartPolicy },
	// Relaunching input_server mid-session strands the pointer: it cannot
	// re-attach the cursor channel it inherited from app_server at login.
	{ "input_server",        "application/x-vnd.Be-input_server",       false, false, false, false, NULL },
	{ "mount_server",        "application/x-vnd.vos-mount_server",    false, true,  true, false, NULL },
	{ "notification_server", "application/x-vnd.vos-notification_server", false, true, true, false, NULL },
	{ "keystore_server",     "application/x-vnd.vos-keystore_server", false, true,  true, false, NULL },
	{ "policy_server",       "application/x-vnd.vos-policy_server", false, true,  true, false, NULL },
	{ "Deskbar",             "application/x-vnd.Be-TSKB",               false, true,  true, true, NULL },
	{ "Tracker",             "application/x-vnd.Be-TRAK",               false, true,  true, true, NULL },
	{ "vitruvian-login",     "application/x-vnd.vos-login",       false, false, false, false, NULL },
	{ "FirstBootPrompt",     "application/x-vnd.vos-FirstBootPrompt", false, false, false, true, NULL },
	{ NULL, NULL, false, false, false, false, NULL }
};

#define JANUS_FANOUT_COUNT \
	((int)(sizeof(kFanOutServers) / sizeof(kFanOutServers[0])) - 1)


static char  sUserName[64]       = "";
static char  sUserHome[PATH_MAX] = "";
static uid_t sUserUid            = (uid_t)-1;
static gid_t sUserGid            = (gid_t)-1;
static bool  sGreeterMode        = false;
// The VT logind binds this session to, and whether janus wants it brought
// to the foreground once the seat is open.
static int   sSessionVt          = 1;
static bool  sActivateOnStart    = false;
static char  sRuntimeDir[PATH_MAX] = "";


static bool
kernel_cmdline_has(const char* option)
{
	char cmdline[4096];
	int fd = open("/proc/cmdline", O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return false;
	ssize_t n = read(fd, cmdline, sizeof(cmdline) - 1);
	close(fd);
	if (n <= 0)
		return false;
	cmdline[n] = '\0';

	char* save = NULL;
	for (char* token = strtok_r(cmdline, " \n", &save); token != NULL;
			token = strtok_r(NULL, " \n", &save)) {
		if (strcmp(token, option) == 0)
			return true;
	}
	return false;
}


static const char*
runtime_dir()
{
	if (sRuntimeDir[0] != '\0')
		return sRuntimeDir;
	snprintf(sRuntimeDir, sizeof(sRuntimeDir), "/run/vos");
	mkdir(sRuntimeDir, 0755);
	return sRuntimeDir;
}


// Reads the identity the supervisor decided on; never re-derives login
// policy itself.
static bool
resolve_identity()
{
	const char* name = getenv("JANUS_SESSION_USER");
	if (name == NULL || *name == '\0') {
		fprintf(stderr, "janus_session: JANUS_SESSION_USER not set\n");
		return false;
	}
	sGreeterMode = getenv("JANUS_SESSION_GREETER") != NULL;
	const char* vt = getenv("JANUS_SESSION_VT");
	if (vt != NULL && atoi(vt) >= 1 && atoi(vt) <= 63)
		sSessionVt = atoi(vt);
	sActivateOnStart = getenv("JANUS_SESSION_ACTIVATE") != NULL;

	struct passwd* pw = getpwnam(name);
	if (pw == NULL) {
		fprintf(stderr, "janus_session: getpwnam(%s) failed\n", name);
		return false;
	}
	strlcpy(sUserName, pw->pw_name, sizeof(sUserName));
	strlcpy(sUserHome, pw->pw_dir,  sizeof(sUserHome));
	sUserUid = pw->pw_uid;
	sUserGid = pw->pw_gid;
	return true;
}


// PR_SET_NAME sets the short comm field; argv[] is overwritten in place so
// ps/proc/cmdline show the full "janus_session (<user>)" title.
static void
set_proc_title(int argc, char** argv, const char* title)
{
	prctl(PR_SET_NAME, "janus_session", 0, 0, 0);

	if (argc <= 0 || argv == NULL || argv[0] == NULL)
		return;

	char* start = argv[0];
	char* end = argv[argc - 1] + strlen(argv[argc - 1]) + 1;
	size_t avail = (size_t)(end - start);
	if (avail <= 1)
		return;

	size_t len = strlen(title);
	if (len >= avail)
		len = avail - 1;
	memset(start, 0, avail);
	memcpy(start, title, len);
	for (int i = 1; i < argc; i++)
		argv[i] = start + len;
}


// --- PAM session -----------------------------------------------------
//
// A fresh process opens its own PAM session exactly once, so loginuid is
// unset going in and logind keys a genuine session on THIS pid.

static pam_handle_t* sPamHandle = NULL;
static char**        sPamEnv    = NULL;


static int
pam_null_conv(int num, const struct pam_message**, struct pam_response** resp, void*)
{
	*resp = (struct pam_response*)calloc(num, sizeof(struct pam_response));
	return *resp != NULL ? PAM_SUCCESS : PAM_BUF_ERR;
}


static void
close_pam_session()
{
	if (sPamHandle == NULL)
		return;
	pam_close_session(sPamHandle, 0);
	pam_setcred(sPamHandle, PAM_DELETE_CRED);
	pam_end(sPamHandle, PAM_SUCCESS);
	sPamHandle = NULL;

	if (sPamEnv != NULL) {
		for (char** e = sPamEnv; *e != NULL; e++)
			free(*e);
		free(sPamEnv);
		sPamEnv = NULL;
	}
}


static bool
init_pam_session()
{
	static struct pam_conv conv = { pam_null_conv, NULL };
	const char* stack = sGreeterMode ? "vitruvian-greeter" : "vitruvian-session";
	int r = pam_start(stack, sUserName, &conv, &sPamHandle);
	if (r != PAM_SUCCESS) {
		fprintf(stderr, "janus_session: pam_start failed (%d)\n", r);
		sPamHandle = NULL;
		return false;
	}
	char tty[16];
	snprintf(tty, sizeof(tty), "tty%d", sSessionVt);
	char vtnr[32];
	snprintf(vtnr, sizeof(vtnr), "XDG_VTNR=%d", sSessionVt);
	pam_set_item(sPamHandle, PAM_TTY,   tty);
	pam_set_item(sPamHandle, PAM_RUSER, "root");

	pam_putenv(sPamHandle, "XDG_SEAT=seat0");
	pam_putenv(sPamHandle, vtnr);
	pam_putenv(sPamHandle, "XDG_SESSION_TYPE=wayland");

	r = pam_setcred(sPamHandle, PAM_ESTABLISH_CRED);
	if (r != PAM_SUCCESS) {
		fprintf(stderr, "janus_session: pam_setcred failed: %s\n",
			pam_strerror(sPamHandle, r));
		pam_end(sPamHandle, r);
		sPamHandle = NULL;
		return false;
	}

	r = pam_open_session(sPamHandle, 0);
	if (r != PAM_SUCCESS) {
		fprintf(stderr, "janus_session: pam_open_session failed: %s\n",
			pam_strerror(sPamHandle, r));
		pam_setcred(sPamHandle, PAM_DELETE_CRED);
		pam_end(sPamHandle, r);
		sPamHandle = NULL;
		return false;
	}

	sPamEnv = pam_getenvlist(sPamHandle);
	printf("janus_session: PAM session opened for %s\n", sUserName);
	return true;
}


// getgrouplist() goes through NSS which can block a forked child of a
// threaded process; resolve before any fork, hand the result to
// drop_to_user().
static bool
resolve_user_groups(gid_t** _groups, int* _count)
{
	int count = 32;
	gid_t* groups = (gid_t*)malloc(count * sizeof(gid_t));
	if (groups == NULL)
		return false;

	if (getgrouplist(sUserName, sUserGid, groups, &count) < 0) {
		gid_t* resized = (gid_t*)realloc(groups, count * sizeof(gid_t));
		if (resized != NULL) {
			groups = resized;
			if (getgrouplist(sUserName, sUserGid, groups, &count) < 0) {
				groups[0] = sUserGid;
				count = 1;
			}
		} else {
			groups[0] = sUserGid;
			count = 1;
		}
	}
	*_groups = groups;
	*_count = count;
	return true;
}


static bool
drop_to_user(const gid_t* groups, int count)
{
	return setgroups(count, groups) == 0
		&& setgid(sUserGid) == 0
		&& setuid(sUserUid) == 0;
}


// Mutes the user's default sink while the session is in the background and
// unmutes it on return, unless the user had muted it already. Runs as the
// user so it reaches the user's own PipeWire; the reaper collects it. Both
// wait for WirePlumber to finish re-probing the card after logind
// moves its ACL, which would otherwise restore the previous state.
static void
set_background_audio(bool background)
{
	if (sGreeterMode || sUserUid == (uid_t)-1)
		return;

	static const char* kMute =
		"sleep 2;"
		"wpctl get-volume @DEFAULT_AUDIO_SINK@ | grep -q MUTED && exit 0;"
		"wpctl set-mute @DEFAULT_AUDIO_SINK@ 1"
		" && : > \"$XDG_RUNTIME_DIR/vos-background-muted\"";
	static const char* kUnmute =
		"sleep 2;"
		"rm \"$XDG_RUNTIME_DIR/vos-background-muted\" 2>/dev/null"
		" && wpctl set-mute @DEFAULT_AUDIO_SINK@ 0";

	gid_t* groups = NULL;
	int count = 0;
	if (!resolve_user_groups(&groups, &count))
		return;

	char runtimeDir[64];
	snprintf(runtimeDir, sizeof(runtimeDir), "/run/user/%u",
		(unsigned)sUserUid);

	pid_t pid = fork();
	if (pid == 0) {
		if (!drop_to_user(groups, count))
			_exit(1);
		setenv("XDG_RUNTIME_DIR", runtimeDir, 1);
		int null = open("/dev/null", O_RDWR);
		if (null >= 0) {
			dup2(null, STDIN_FILENO);
			dup2(null, STDOUT_FILENO);
			dup2(null, STDERR_FILENO);
		}
		execl("/bin/sh", "sh", "-c", background ? kMute : kUnmute,
			(char*)NULL);
		_exit(127);
	}
	free(groups);
}


// --- App registry / readiness -----------------------------------------
//
// Local mirror scoped to this login's own children; each ready app is also
// reported to the supervisor (register_app_with_supervisor()).

struct JanusApp {
	char    name[64];
	char    signature[256];
	pid_t   pid;
	// The app's own team; a cell app runs below the juno process in pid.
	team_id team;
	port_id port;
};

#define JANUS_MAX_APPS 16
static JanusApp        sApps[JANUS_MAX_APPS];
static int              sAppCount = 0;
static BFutexLocker     sAppsLock;

struct PendingLaunch {
	bool      active;
	int       app_idx;
	pid_t     pid;
	int       ready_fd;
	port_id   reply_port;
	int32     reply_token;
	bigtime_t deadline;
	bool      restarted;
};

#define JANUS_MAX_PENDING 8
static PendingLaunch sPending[JANUS_MAX_PENDING];
// Relaunches run on the daemon loop thread while the launch thread drains
// readiness; sPending[] needs a lock now that two threads claim slots.
static pthread_mutex_t sPendingLock = PTHREAD_MUTEX_INITIALIZER;
static const bigtime_t kLaunchReadinessTimeoutUsec = 10 * 1000000LL;

static port_id sLaunchPort = -1;

// Session apps run in a keyed child port namespace of this one, created at
// login. JANUS_SESSION_NS=0 opts out.
static bool sSessionNs = false;
static nexus_ns_token sSessionNsToken;
static char    sLaunchPortName[64] = "";


// In a forked child: join the session namespace. nexus drops a team with
// its last /dev/nexus fd and libroot's is close-on-exec, so one fd stays
// open across exec to carry the team into the new image.
static bool
join_session_ns()
{
	if (open("/dev/nexus", O_RDWR) < 0)
		return false;
	return _kern_ns_join(&sSessionNsToken) == B_OK;
}

// libseat's logind backend drives an sd_bus connection that is not
// thread-safe, so the seat belongs to daemon_loop()'s thread alone.
static struct libseat* sSeat        = NULL;
static int              sDrmFd       = -1;
static int              sDrmDeviceId = -1;
static struct drm_extra_card sDrmExtras[DRM_MAX_EXTRA_CARDS];
static int              sDrmExtraCount = 0;
// Set once the GPU wait and the seat are done: until then a needs_drm
// server would be relaunched with JANUS_FBDEV=1 on a machine that has a
// card, which is not a session anybody can use.
static volatile bool    sDrmReady      = false;
static volatile bool    sSessionActive = false;
static volatile bool    sFrontendUp = false;
static volatile bool    sRunning       = true;
static volatile bool    sShuttingDown  = false;
static volatile bool    sSessionEnding = false;

static int              sSeatWakeFd  = -1;
static pthread_mutex_t  sSeatReqLock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t   sSeatReqCond = PTHREAD_COND_INITIALIZER;
static int              sSeatReqVt   = 0;
static bool             sSeatReqPending = false;
static bool             sSeatReqDone = true;
static status_t         sSeatReqResult = B_OK;
static volatile bool    sDaemonLoopActive = false;


static status_t
submit_switch_vt(int vt)
{
	pthread_mutex_lock(&sSeatReqLock);

	if (!sDaemonLoopActive || sSeatWakeFd < 0) {
		pthread_mutex_unlock(&sSeatReqLock);
		return B_NO_INIT;
	}

	while (sSeatReqPending)
		pthread_cond_wait(&sSeatReqCond, &sSeatReqLock);

	sSeatReqVt      = vt;
	sSeatReqPending = true;
	sSeatReqDone    = false;

	uint64_t one = 1;
	if (write(sSeatWakeFd, &one, sizeof(one)) < 0) {
		sSeatReqPending = false;
		pthread_mutex_unlock(&sSeatReqLock);
		return B_ERROR;
	}

	struct timespec ts;
	clock_gettime(CLOCK_REALTIME, &ts);
	ts.tv_sec += 5;

	while (!sSeatReqDone) {
		if (pthread_cond_timedwait(&sSeatReqCond, &sSeatReqLock, &ts) != 0)
			break;
	}

	status_t result = sSeatReqDone ? sSeatReqResult : B_TIMED_OUT;
	sSeatReqPending = false;
	pthread_cond_broadcast(&sSeatReqCond);
	pthread_mutex_unlock(&sSeatReqLock);
	return result;
}


static int
find_app_by_sig(const char* sig)
{
	for (int i = 0; i < sAppCount; i++)
		if (strcmp(sApps[i].signature, sig) == 0)
			return i;
	return -1;
}


static void unregister_app_with_supervisor(const char* signature, pid_t pid);


// Clears the row for pid and copies the server name out, so the reaper
// can decide on a supervised restart before the row is reusable.
static bool
invalidate_app_by_pid(pid_t pid, char* nameOut, size_t nameSize)
{
	char signature[256] = "";
	team_id team = pid;
	nameOut[0] = '\0';

	sAppsLock.Lock();
	for (int i = 0; i < sAppCount; i++) {
		if (sApps[i].pid == pid) {
			strlcpy(nameOut, sApps[i].name, nameSize);
			strlcpy(signature, sApps[i].signature, sizeof(signature));
			team = sApps[i].team;
			sApps[i].pid  = -1;
			sApps[i].port = -1;
			break;
		}
	}
	sAppsLock.Unlock();

	if (signature[0] != '\0')
		unregister_app_with_supervisor(signature, team);
	return nameOut[0] != '\0';
}


// Fire-and-forget mirror into the supervisor's registry.
static void
register_app_with_supervisor(const char* name, const char* signature,
	pid_t pid, port_id port)
{
	port_id supervisorPort = find_port(B_LAUNCH_DAEMON_PORT_NAME);
	if (supervisorPort < 0)
		return;

	BPrivate::KMessage msg(BPrivate::B_JANUS_REGISTER_APP);
	msg.AddString("name", name);
	msg.AddString("signature", signature);
	msg.AddInt32("pid", (int32)pid);
	msg.AddInt32("port", (int32)port);
	msg.SendTo(supervisorPort, -1);
}


static void
unregister_app_with_supervisor(const char* signature, pid_t pid)
{
	port_id supervisorPort = find_port(B_LAUNCH_DAEMON_PORT_NAME);
	if (supervisorPort < 0)
		return;

	BPrivate::KMessage msg(BPrivate::B_JANUS_UNREGISTER_APP);
	msg.AddString("signature", signature);
	msg.AddInt32("pid", (int32)pid);
	msg.SendTo(supervisorPort, -1);
}


static void
send_seat_message(const char* signature, int32 what, bigtime_t timeout)
{
	sAppsLock.Lock();
	int idx = find_app_by_sig(signature);
	port_id port = (idx >= 0) ? sApps[idx].port : -1;
	team_id team = (idx >= 0) ? sApps[idx].team : -1;
	sAppsLock.Unlock();

	if (port < 0)
		return;

	BMessenger app;
	BMessenger::Private(app).SetTo(team, port, B_PREFERRED_TOKEN);
	BMessage msg(what);
	if (timeout > 0) {
		BMessage reply;
		app.SendMessage(&msg, &reply, timeout, timeout);
	} else {
		app.SendMessage(&msg);
	}
}


static void
handle_get_launch_data(BMessage* msg)
{
	const char* signature = NULL;
	if (msg->FindString("name", &signature) != B_OK || signature == NULL) {
		BMessage reply(B_ERROR);
		msg->SendReply(&reply);
		return;
	}

	sAppsLock.Lock();
	int idx = find_app_by_sig(signature);
	if (idx >= 0 && sApps[idx].port >= 0) {
		port_id port = sApps[idx].port;
		team_id team = sApps[idx].team;
		sAppsLock.Unlock();
		BMessage reply(B_OK);
		reply.AddInt32("port", (int32)port);
		reply.AddInt32("team", (int32)team);
		msg->SendReply(&reply);
		return;
	}
	sAppsLock.Unlock();

	BMessage reply(B_NAME_NOT_FOUND);
	msg->SendReply(&reply);
}


static bool
wait_for_server_ready(const char* name, int timeout_ms)
{
	for (int waited = 0; waited < timeout_ms; waited += 50) {
		sAppsLock.Lock();
		bool ready = false;
		for (int i = 0; i < sAppCount; i++) {
			if (strcmp(sApps[i].name, name) == 0 && sApps[i].port > 0) {
				ready = true;
				break;
			}
		}
		sAppsLock.Unlock();
		if (ready)
			return true;
		usleep(50 * 1000);
	}
	return false;
}


static void
launch_reply(port_id replyPort, int32 replyToken, status_t error)
{
	if (replyPort < 0)
		return;
	BPrivate::KMessage reply(error);
	reply.SendTo(replyPort, replyToken);
}


// Exporting a locale the system lacks makes every shell warn about it.
static bool
locale_installed(const char* name)
{
	locale_t locale = newlocale(LC_ALL_MASK, name, (locale_t)0);
	if (locale == (locale_t)0)
		return false;
	freelocale(locale);
	return true;
}


// The user's V\\OS language and formatting choice, as glibc/gettext env.
// It wins over what PAM or /etc/default/locale set; without settings
// those stay. Runs in a forked child, so the euid switch is safe.
static void
apply_user_locale()
{
	if (sUserHome[0] == '\0' || seteuid(sUserUid) != 0)
		return;

	BMessage settings;
	char path[PATH_MAX + 32];
	snprintf(path, sizeof(path), "%s/config/settings/Locale settings",
		sUserHome);
	BFile file(path, B_READ_ONLY);
	status_t status = file.InitCheck();
	if (status == B_OK)
		status = settings.Unflatten(&file);
	if (seteuid(0) != 0)
		_exit(126);
	if (status != B_OK)
		return;

	std::string lang;
	std::string languages;
	const char* id;
	for (int32 i = 0; settings.FindString("language", i, &id) == B_OK; i++) {
		std::string locale = BPrivate::linux_locale_for_language(id);
		std::string base(locale, 0, locale.find('_'));
		if (i == 0)
			lang = locale;
		std::string entries[] = { locale, base };
		for (int e = 0; e < 2; e++) {
			// Colon-delimited, so match whole entries.
			std::string wrapped = ":" + languages + ":";
			if (wrapped.find(":" + entries[e] + ":") == std::string::npos) {
				if (!languages.empty())
					languages += ":";
				languages += entries[e];
			}
		}
	}
	if (lang.empty())
		return;

	// gettext language names carry no codeset.
	std::string gettext;
	for (size_t pos = 0; pos <= languages.size();) {
		size_t end = languages.find(':', pos);
		if (end == std::string::npos)
			end = languages.size();
		std::string entry = languages.substr(pos, end - pos);
		entry = entry.substr(0, entry.find('.'));
		if (!entry.empty()) {
			if (!gettext.empty())
				gettext += ":";
			gettext += entry;
		}
		pos = end + 1;
	}

	if (locale_installed(lang.c_str()))
		setenv("LANG", lang.c_str(), 1);
	setenv("LANGUAGE", gettext.c_str(), 1);

	const char* conventions;
	if (settings.FindString("conventions", &conventions) == B_OK
		&& conventions[0] != '\0' && strcmp(conventions, "root") != 0) {
		std::string format = BPrivate::linux_locale_for_language(conventions);
		if (!locale_installed(format.c_str()))
			return;
		static const char* const kFormatVars[] = { "LC_TIME", "LC_NUMERIC",
			"LC_MONETARY", "LC_MEASUREMENT", "LC_PAPER" };
		for (size_t i = 0; i < sizeof(kFormatVars) / sizeof(kFormatVars[0]); i++)
			setenv(kFormatVars[i], format.c_str(), 1);
	}
}


// Environment shared by every process the session starts.
static void
apply_session_env(const char* name)
{
	char buf[32];
	snprintf(buf, sizeof(buf), "%u", (unsigned)sUserUid);
	setenv("SUDO_UID", buf, 1);
	snprintf(buf, sizeof(buf), "%u", (unsigned)sUserGid);
	setenv("SUDO_GID", buf, 1);

	setenv("XDG_SESSION_TYPE",    "vos",       1);
	setenv("XDG_CURRENT_DESKTOP", "vos",       1);
	setenv("XDG_SESSION_DESKTOP", "vos",       1);
	// Native plugin first; Qt falls back to X when it is missing.
	setenv("QT_QPA_PLATFORM", "haiku;xcb", 0);
	// Firefox uses the native tab; other GTK clients keep their default.
	setenv("MOZ_GTK_TITLEBAR_DECORATION", "system", 0);
	// Debian's user PATH: games live outside the system default.
	setenv("PATH", "/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin"
		":/usr/local/games:/usr/games", 1);
	// No portal backend runs here, and GTK blocks ~20s on its D-Bus
	// activation otherwise.
	setenv("GTK_USE_PORTAL", "0", 0);
	setenv("XDG_DATA_DIRS",   "/system/data:/usr/local/share:/usr/share", 0);
	setenv("XDG_CONFIG_DIRS", "/system/settings:/etc/xdg",                0);

	if (sUserHome[0] != '\0') {
		char xdgPath[PATH_MAX + 32];
		snprintf(xdgPath, sizeof(xdgPath), "%s/config/settings", sUserHome);
		setenv("XDG_CONFIG_HOME", xdgPath, 0);
		snprintf(xdgPath, sizeof(xdgPath), "%s/config/data", sUserHome);
		setenv("XDG_DATA_HOME", xdgPath, 0);
		snprintf(xdgPath, sizeof(xdgPath), "%s/config/cache", sUserHome);
		setenv("XDG_CACHE_HOME", xdgPath, 0);
	}

	char runtimeDir[64];
	snprintf(runtimeDir, sizeof(runtimeDir), "/run/user/%u", (unsigned)sUserUid);
	struct stat st;
	if (stat(runtimeDir, &st) == 0 && S_ISDIR(st.st_mode))
		setenv("XDG_RUNTIME_DIR", runtimeDir, 0);
	else {
		fprintf(stderr, "janus_session: %s not usable for %s, "
			"XDG_RUNTIME_DIR left unset (%s)\n", runtimeDir, name, strerror(errno));
	}

	if (sPamEnv != NULL) {
		for (char** e = sPamEnv; *e != NULL; ++e) {
			char* eq = strchr(*e, '=');
			if (eq == NULL)
				continue;
			*eq = '\0';
			setenv(*e, eq + 1, 1);
			*eq = '=';
		}
	}
	// PAM sets "wayland" for logind. Clients must not take it for a
	// Wayland session (Chromium, SDL pick their backend from it).
	setenv("XDG_SESSION_TYPE", "vos", 1);

	// Session apps are forked here, not by the user manager: export the
	// session bus address unless pam_systemd already set it.
	if (runtimeDir[0] != '\0') {
		char busAddr[128];
		snprintf(busAddr, sizeof(busAddr), "unix:path=%s/bus",
			runtimeDir);
		setenv("DBUS_SESSION_BUS_ADDRESS", busAddr, 0);
	}

	setenv("HOME",    sUserHome, 1);
	setenv("USER",    sUserName, 1);
	setenv("LOGNAME", sUserName, 1);

	apply_user_locale();
}


// Runs path, with an optional argument, inside a junovm cell built from the
// user's profile. Only returns on failure.
static void
exec_in_cell(const char* profile, const char* path, const char* name,
	const char* arg = NULL)
{
	const char* juno = restricted_juno_path();
	if (juno == NULL) {
		fprintf(stderr, "janus_session: junovm missing for %s\n", name);
		_exit(127);
	}

	char file[PATH_MAX];
	snprintf(file, sizeof(file), "%s/%s.args", kRestrictedProfileDir,
		profile);
	FILE* f = fopen(file, "r");
	if (f == NULL) {
		fprintf(stderr, "janus_session: profile %s: %s\n", file,
			strerror(errno));
		_exit(127);
	}

	const int kMaxArgs = 64;
	char* argv[kMaxArgs + 10];
	int argc = 0;
	argv[argc++] = (char*)"juno";
	argv[argc++] = (char*)"sh";
	argv[argc++] = (char*)"--legacy";

	// The readiness pipe has to survive juno closing every other fd.
	char readyCap[32];
	const char* readyFd = getenv("JANUS_READY_FD");
	if (readyFd != NULL && readyFd[0] != '\0') {
		snprintf(readyCap, sizeof(readyCap), "fd:%s", readyFd);
		argv[argc++] = (char*)"--ns-cap";
		argv[argc++] = readyCap;
	}

	char line[PATH_MAX];
	while (argc < kMaxArgs && fgets(line, sizeof(line), f) != NULL) {
		line[strcspn(line, "\r\n")] = '\0';
		if (line[0] == '\0' || line[0] == '#')
			continue;
		if (strcmp(line, kRestrictedUntrusted) == 0) {
			argv[argc++] = (char*)"--ns";
			argv[argc++] = (char*)"child";
			continue;
		}
		argv[argc++] = strdup(line);
	}
	fclose(f);

	argv[argc++] = (char*)"--";
	argv[argc++] = (char*)path;
	if (arg != NULL)
		argv[argc++] = (char*)arg;
	argv[argc] = NULL;

	// juno is no V\OS team: an inherited /dev/nexus fd would make nexus
	// count it as one and file the cell's first process under it.
	int keepFd = readyFd != NULL ? atoi(readyFd) : -1;
	if (keepFd > 3)
		close_range(3, keepFd - 1, 0);
	close_range(keepFd >= 3 ? keepFd + 1 : 3, ~0U, 0);

	execv(juno, argv);
	fprintf(stderr, "janus_session: exec %s failed: %s\n", juno,
		strerror(errno));
	_exit(127);
}


// Fork+exec with privilege drop; this process never runs anything as root.
// replyPort < 0 marks a supervised relaunch: nobody waits on a reply.

// Written here and not only by janus_launch, so a supervised relaunch
// after a crash leaves /run/vos/<name>.pid pointing at the live server.
static void
write_server_pid(const char* name, pid_t pid)
{
	mkdir("/run/vos", 0755);
	char path[128];
	snprintf(path, sizeof(path), "/run/vos/%s.pid", name);
	FILE* f = fopen(path, "w");
	if (f == NULL)
		return;
	fprintf(f, "%d\n", (int)pid);
	fclose(f);
}


// The one live instance of name in this login, or 0. systemd's janus_launch
// and a supervised relaunch must adopt it instead of forking a duplicate.
static pid_t
live_server_pid(const char* name)
{
	pid_t found = 0;

	sAppsLock.Lock();
	for (int i = 0; i < sAppCount; i++) {
		if (sApps[i].pid > 0 && strcmp(sApps[i].name, name) == 0) {
			found = sApps[i].pid;
			break;
		}
	}
	sAppsLock.Unlock();

	if (found > 0 && kill(found, 0) != 0 && errno == ESRCH)
		found = 0;
	return found;
}


static void
launch_fanout_server(const KnownServer* ks, port_id replyPort, int32 replyToken,
	bool restarted)
{
	const char* name = ks->name;

	char path[256];
	snprintf(path, sizeof(path), "/system/servers/%s", name);
	if (access(path, X_OK) != 0) {
		snprintf(path, sizeof(path), "/system/apps/%s", name);
		if (access(path, X_OK) != 0) {
			snprintf(path, sizeof(path), "/system/%s", name);
			if (access(path, X_OK) != 0) {
				fprintf(stderr, "janus_session: binary not found: %s\n", name);
				launch_reply(replyPort, replyToken, B_ERROR);
				return;
			}
		}
	}

	gid_t* groups = NULL;
	int ngroups = 0;
	if (!resolve_user_groups(&groups, &ngroups)) {
		fprintf(stderr, "janus_session: cannot resolve groups for %s\n", sUserName);
		launch_reply(replyPort, replyToken, B_ERROR);
		return;
	}

	int fds[2];
	if (pipe(fds) != 0) {
		perror("janus_session: pipe");
		free(groups);
		launch_reply(replyPort, replyToken, B_ERROR);
		return;
	}
	fcntl(fds[0], F_SETFD, FD_CLOEXEC);

	pid_t pid = fork();
	if (pid < 0) {
		perror("janus_session: fork");
		close(fds[0]);
		close(fds[1]);
		free(groups);
		launch_reply(replyPort, replyToken, B_ERROR);
		return;
	}

	if (pid == 0) {
		close(fds[0]);

		// stdout/stderr stay inherited: the fan-out runs inside
		// janus.service, so the journal holds every server's output.

		char buf[32];
		snprintf(buf, sizeof(buf), "%d", fds[1]);
		setenv("JANUS_READY_FD", buf, 1);

		// The crash handler then writes a record and leaves the restart to
		// this supervisor instead of opening a Terminal.
		snprintf(buf, sizeof(buf), "%d", (int)getpid());
		setenv("VOS_SUPERVISED", buf, 1);
		if (ks->crash_window && !sGreeterMode)
			setenv("VOS_CRASH_WINDOW", "1", 1);

		if (ks->needs_drm && sDrmFd >= 0) {
			int ifd = dup(sDrmFd);
			if (ifd >= 0) {
				snprintf(buf, sizeof(buf), "%d", ifd);
				setenv("JANUS_DRM_FD", buf, 1);
			}

			// The other cards with connectors, as "fd:card,fd:card".
			char extras[128];
			extras[0] = '\0';
			for (int i = 0; i < sDrmExtraCount; i++) {
				int efd = dup(sDrmExtras[i].fd);
				if (efd < 0)
					continue;
				size_t used = strlen(extras);
				snprintf(extras + used, sizeof(extras) - used, "%s%d:%d",
					used > 0 ? "," : "", efd, sDrmExtras[i].cardIndex);
			}
			if (extras[0] != '\0')
				setenv("JANUS_DRM_FDS", extras, 1);
		} else if (ks->needs_drm) {
			// Safe Mode / nomodeset: no DRM device. Tell app_server to skip
			// DRM entirely and fall back to fbdev instead of hanging in
			// DrmHWInterface's standalone libseat wait.
			setenv("JANUS_FBDEV", "1", 1);
			fprintf(stderr, "janus_session: no DRM device; setting "
				"JANUS_FBDEV=1 for %s\n", name);
		}

		apply_session_env(name);
		if (!drop_to_user(groups, ngroups)) {
			fprintf(stderr, "janus_session: drop-priv for %s failed: %s\n",
				name, strerror(errno));
			_exit(126);
		}
		if (chdir(sUserHome) != 0) {
			fprintf(stderr, "janus_session: chdir(%s) for %s: %s\n",
				sUserHome, name, strerror(errno));
		}

		if (sSessionNs && !join_session_ns()) {
			fprintf(stderr, "janus_session: ns join for %s failed\n", name);
			_exit(126);
		}

		if (ks->user_side && !sGreeterMode) {
			char profile[128];
			if (restricted_profile_for(sUserName, profile, sizeof(profile)))
				exec_in_cell(profile, path, name);
		}

		execl(path, name, NULL);
		fprintf(stderr, "janus_session: execl(%s) failed: %s\n", path, strerror(errno));
		_exit(127);
	}

	close(fds[1]);
	free(groups);

	sAppsLock.Lock();
	int app_idx = -1;
	for (int i = 0; i < sAppCount; i++) {
		if (sApps[i].pid == -1 && strcmp(sApps[i].signature, ks->signature) == 0) {
			app_idx = i;
			break;
		}
	}
	if (app_idx < 0 && sAppCount < JANUS_MAX_APPS)
		app_idx = sAppCount++;
	if (app_idx >= 0) {
		strlcpy(sApps[app_idx].name,      name,          sizeof(sApps[app_idx].name));
		strlcpy(sApps[app_idx].signature, ks->signature, sizeof(sApps[app_idx].signature));
		sApps[app_idx].pid  = pid;
		sApps[app_idx].team = pid;
		sApps[app_idx].port = -1;
	}
	sAppsLock.Unlock();

	if (app_idx < 0) {
		fprintf(stderr, "janus_session: sApps[] full\n");
		close(fds[0]);
		launch_reply(replyPort, replyToken, B_NO_MEMORY);
		return;
	}

	write_server_pid(name, pid);

	pthread_mutex_lock(&sPendingLock);
	for (int i = 0; i < JANUS_MAX_PENDING; i++) {
		if (!sPending[i].active) {
			sPending[i].active      = true;
			sPending[i].app_idx     = app_idx;
			sPending[i].pid         = pid;
			sPending[i].ready_fd    = fds[0];
			sPending[i].reply_port  = replyPort;
			sPending[i].reply_token = replyToken;
			sPending[i].deadline    = system_time() + kLaunchReadinessTimeoutUsec;
			sPending[i].restarted   = restarted;
			pthread_mutex_unlock(&sPendingLock);
			printf("janus_session: launched %s pid=%d, awaiting readiness\n",
				name, (int)pid);
			return;
		}
	}
	pthread_mutex_unlock(&sPendingLock);

	fprintf(stderr, "janus_session: sPending[] full for %s\n", name);
	close(fds[0]);
	if (replyPort >= 0) {
		BPrivate::KMessage reply(B_OK);
		reply.AddInt32("pid", (int32)pid);
		reply.AddString("via", "/system/servers/janus_session");
		reply.SendTo(replyPort, replyToken);
	}
}


static void
handle_launch_job(BPrivate::KMessage& kmsg, uid_t sender_uid)
{
	// Not a public port: only our own fork()ed children learn its name, so
	// accepting uid 0 here is the actual trust boundary.
	if (sender_uid != 0) {
		fprintf(stderr, "janus_session: B_LAUNCH_JOB rejected from uid=%u\n",
			(unsigned)sender_uid);
		BPrivate::KMessage reply(B_NOT_ALLOWED);
		kmsg.SendReply(&reply);
		return;
	}

	const char* name = NULL;
	if (kmsg.FindString("name", &name) != B_OK || name == NULL) {
		BPrivate::KMessage reply(B_BAD_VALUE);
		kmsg.SendReply(&reply);
		return;
	}

	const KnownServer* ks = NULL;
	for (int i = 0; kFanOutServers[i].name != NULL; i++) {
		if (strcmp(kFanOutServers[i].name, name) == 0) {
			ks = &kFanOutServers[i];
			break;
		}
	}
	if (ks == NULL) {
		fprintf(stderr, "janus_session: unknown server: %s\n", name);
		BPrivate::KMessage reply(B_NAME_NOT_FOUND);
		kmsg.SendReply(&reply);
		return;
	}

	// The fan-out, systemd's janus_launch and a supervised relaunch all
	// arrive here: adopt the instance that is already up, never add one.
	pid_t existing = live_server_pid(name);
	if (existing > 0) {
		BPrivate::KMessage reply(B_OK);
		reply.AddInt32("pid", (int32)existing);
		reply.AddString("via", "/system/servers/janus_session");
		kmsg.SendReply(&reply);
		return;
	}

	// Too early for a display server: the seat and the card are still
	// coming up. B_BUSY makes janus_launch come back for it.
	if (ks->needs_drm && !sDrmReady) {
		BPrivate::KMessage reply(B_BUSY);
		kmsg.SendReply(&reply);
		return;
	}

	launch_fanout_server(ks, kmsg.ReplyPort(), kmsg.ReplyToken(), false);
}


// Resolved slots are drained from sPending[] under the lock, then
// replied to outside it: a port send can block on a full queue.
struct ResolvedLaunch {
	int       app_idx;
	port_id   port;
	pid_t     pid;
	port_id   reply_port;
	int32     reply_token;
	team_id   team;
	bool      restarted;
	char      name[64];
	char      signature[256];
};


static void
check_pending_launches()
{
	ResolvedLaunch done[JANUS_MAX_PENDING];
	int nDone = 0;

	pthread_mutex_lock(&sPendingLock);
	for (int i = 0; i < JANUS_MAX_PENDING; i++) {
		if (!sPending[i].active)
			continue;

		struct pollfd pfd;
		pfd.fd = sPending[i].ready_fd;
		pfd.events = POLLIN;
		pfd.revents = 0;
		int ret = poll(&pfd, 1, 0);

		port_id port = -1;
		bool resolved = false;

		if (ret > 0 && (pfd.revents & (POLLIN | POLLHUP))) {
			ssize_t n = read(sPending[i].ready_fd, &port, sizeof(port));
			resolved = true;
			if (n != (ssize_t)sizeof(port))
				port = -1;
		} else if (system_time() > sPending[i].deadline) {
			char name[64];
			sAppsLock.Lock();
			strlcpy(name, sApps[sPending[i].app_idx].name,
				sizeof(name));
			sAppsLock.Unlock();
			fprintf(stderr, "janus_session: readiness timeout for %s\n",
				name);
			resolved = true;
		}

		if (!resolved)
			continue;

		close(sPending[i].ready_fd);

		ResolvedLaunch* r = &done[nDone++];
		r->app_idx     = sPending[i].app_idx;
		r->port        = port;
		r->pid         = sPending[i].pid;
		r->team        = sPending[i].pid;
		r->reply_port  = sPending[i].reply_port;
		r->reply_token = sPending[i].reply_token;
		r->restarted   = sPending[i].restarted;
		r->name[0]      = '\0';
		r->signature[0] = '\0';

		sPending[i].active = false;
	}
	pthread_mutex_unlock(&sPendingLock);

	for (int d = 0; d < nDone; d++) {
		ResolvedLaunch* doneEntry = &done[d];
		int idx = doneEntry->app_idx;

		if (doneEntry->port >= 0) {
			sAppsLock.Lock();
			bool stale = sApps[idx].pid != doneEntry->pid;
			if (!stale) {
				sApps[idx].port = doneEntry->port;
				port_info info;
				sApps[idx].team = get_port_info(doneEntry->port, &info) == B_OK
					? info.team : doneEntry->pid;
				doneEntry->team = sApps[idx].team;
				strlcpy(doneEntry->name, sApps[idx].name,
					sizeof(doneEntry->name));
				strlcpy(doneEntry->signature, sApps[idx].signature,
					sizeof(doneEntry->signature));
			}
			sAppsLock.Unlock();
			if (stale)
				doneEntry->port = -1;
		}

		if (doneEntry->port >= 0) {
			printf("janus_session: %s ready, pid=%d port=%d\n",
				doneEntry->name, (int)doneEntry->pid,
				(int)doneEntry->port);

	// Truncation only makes open() fail below.
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wformat-truncation"
#endif
			char pidpath[128];
			snprintf(pidpath, sizeof(pidpath), "%s/%s.pid",
				runtime_dir(), doneEntry->name);
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif
			FILE* f = fopen(pidpath, "w");
			if (f != NULL) {
				fprintf(f, "%d\n", (int)doneEntry->pid);
				fclose(f);
			}

			register_app_with_supervisor(doneEntry->name,
				doneEntry->signature, doneEntry->team,
				doneEntry->port);

			if (doneEntry->restarted
					&& strcmp(doneEntry->name, "app_server") == 0) {
				port_id supervisorPort = find_port(B_LAUNCH_DAEMON_PORT_NAME);
				if (supervisorPort >= 0) {
					BPrivate::KMessage msg(BPrivate::B_JANUS_APP_SERVER_RESTARTED);
					msg.SendTo(supervisorPort, -1);
				}
			}
		}

		if (doneEntry->reply_port < 0)
			continue;

		BPrivate::KMessage reply(doneEntry->port >= 0 ? B_OK : B_ERROR);
		if (doneEntry->port >= 0) {
			reply.AddInt32("pid", (int32)doneEntry->pid);
			reply.AddString("via", "/system/servers/janus_session");
		}
		reply.SendTo(doneEntry->reply_port, doneEntry->reply_token);
	}
}


static void
fire_launch(const char* name)
{
	pid_t pid = fork();
	if (pid < 0) {
		fprintf(stderr, "janus_session: fork(%s): %s\n", name, strerror(errno));
		return;
	}
	if (pid == 0) {
		execl("/system/servers/janus_launch", "janus_launch", name, NULL);
		_exit(127);
	}
}


static void
handle_switch_vt(BPrivate::KMessage& kmsg, uid_t sender_uid)
{
	// Authorization already happened at the supervisor; this port trusts
	// uid 0 (the relay), not sUserUid.
	if (sender_uid != 0) {
		fprintf(stderr, "janus_session: B_JANUS_SWITCH_VT rejected from uid=%u\n",
			(unsigned)sender_uid);
		BPrivate::KMessage reply(B_NOT_ALLOWED);
		kmsg.SendReply(&reply);
		return;
	}

	int32 vt = 0;
	if (kmsg.FindInt32("vt", &vt) != B_OK || vt < 1 || vt > 63) {
		BPrivate::KMessage reply(B_BAD_VALUE);
		kmsg.SendReply(&reply);
		return;
	}
	if (sSeat == NULL) {
		BPrivate::KMessage reply(B_NO_INIT);
		kmsg.SendReply(&reply);
		return;
	}

	status_t status = submit_switch_vt((int)vt);
	BPrivate::KMessage reply(status);
	kmsg.SendReply(&reply);
}


// --- Relays for the supervisor's screen lock ---------------------------
//
// janus sits outside the session namespace, so the lookups that reach
// app_server, the polkit agent and the locker happen here.

static pid_t sUnlockAppPid = -1;


static status_t
relay_to_app_server(int32 what, int32 team)
{
	port_id port = -1;
	pid_t pid = -1;

	sAppsLock.Lock();
	for (int i = 0; i < sAppCount; i++) {
		if (strcmp(sApps[i].signature,
				"application/x-vnd.vos-app_server") == 0
				&& sApps[i].port >= 0) {
			port_info info;
			if (get_port_info(sApps[i].port, &info) == B_OK) {
				port = sApps[i].port;
				pid = sApps[i].team;
			} else {
				sApps[i].port = -1;
				sApps[i].pid = -1;
			}
			break;
		}
	}
	sAppsLock.Unlock();

	if (port < 0)
		port = find_port("picasso");
	if (port < 0)
		return B_NAME_NOT_FOUND;

	BMessenger app;
	if (pid > 0)
		BMessenger::Private(app).SetTo(pid, port, B_PREFERRED_TOKEN);
	else {
		port_info info;
		if (get_port_info(port, &info) != B_OK)
			return B_NAME_NOT_FOUND;
		BMessenger::Private(app).SetTo(info.team, port, B_PREFERRED_TOKEN);
	}

	BMessage msg(what);
	if (team >= 0)
		msg.AddInt32("team", team);
	BMessage reply;
	if (app.SendMessage(&msg, &reply, 2000000LL, 2000000LL) != B_OK)
		return B_ERROR;
	return reply.what == B_REPLY || reply.what == B_OK ? B_OK : B_ERROR;
}


static pid_t
start_unlocker()
{
	if (sGreeterMode || sUserUid == (uid_t)-1)
		return -1;

	if (sUnlockAppPid > 0) {
		int status = 0;
		if (waitpid(sUnlockAppPid, &status, WNOHANG) == 0)
			return sUnlockAppPid;
		sUnlockAppPid = -1;
	}

	const char* path = "/system/servers/vitruvian-login";
	if (access(path, X_OK) != 0) {
		path = "/system/apps/vitruvian-login";
		if (access(path, X_OK) != 0)
			return -1;
	}

	gid_t* groups = NULL;
	int ngroups = 0;
	if (!resolve_user_groups(&groups, &ngroups))
		return -1;

	pid_t pid = fork();
	if (pid < 0) {
		free(groups);
		return -1;
	}
	if (pid == 0) {
		apply_session_env("vitruvian-login");
		setenv("HOME", sUserHome[0] != '\0' ? sUserHome : "/", 1);
		setenv("USER", sUserName, 1);
		setenv("LOGNAME", sUserName, 1);
		if (!drop_to_user(groups, ngroups))
			_exit(127);
		if (sSessionNs && !join_session_ns())
			_exit(127);
		// A crashed locker leaves through the crash handler, not a Terminal.
		char self[16];
		snprintf(self, sizeof(self), "%d", (int)getpid());
		setenv("VOS_SUPERVISED", self, 1);
		execl(path, "vitruvian-login", "--unlock", NULL);
		_exit(127);
	}
	free(groups);
	sUnlockAppPid = pid;
	printf("janus_session: unlock app pid=%d for %s\n", (int)pid, sUserName);
	return pid;
}


// SIGTERM, short grace, SIGKILL, so a wedged process can't block the login.
static void
stop_unlocker()
{
	pid_t pid = sUnlockAppPid;
	sUnlockAppPid = -1;
	if (pid <= 0)
		return;

	kill(pid, SIGTERM);
	for (int i = 0; i < 10; i++) {
		int status = 0;
		if (waitpid(pid, &status, WNOHANG) == pid)
			return;
		usleep(10000);
	}
	kill(pid, SIGKILL);
	waitpid(pid, NULL, WNOHANG);
}


static void
handle_lock_relay(BPrivate::KMessage& kmsg, uid_t sender_uid)
{
	if (sender_uid != 0) {
		fprintf(stderr, "janus_session: lock relay 0x%x rejected from "
			"uid=%u\n", (unsigned)kmsg.What(), (unsigned)sender_uid);
		BPrivate::KMessage reply(B_NOT_ALLOWED);
		kmsg.SendReply(&reply);
		return;
	}

	switch (kmsg.What()) {
		case BPrivate::B_JANUS_SESSION_APP_SERVER:
		{
			int32 what = 0;
			int32 team = -1;
			kmsg.FindInt32("what", &what);
			kmsg.FindInt32("team", &team);
			if (what != B_SESSION_LOCK && what != B_SESSION_UNLOCK) {
				BPrivate::KMessage reply(B_BAD_VALUE);
				kmsg.SendReply(&reply);
				return;
			}
			BPrivate::KMessage reply(relay_to_app_server(what, team));
			kmsg.SendReply(&reply);
			break;
		}

		case BPrivate::B_JANUS_SESSION_LOCK_NOTIFY:
		{
			port_id watchers = find_port("policy_server:session-lock");
			if (watchers >= 0) {
				write_port(watchers, BPrivate::B_JANUS_SESSION_LOCKED, NULL,
					0);
			}
			BPrivate::KMessage reply(B_OK);
			kmsg.SendReply(&reply);
			break;
		}

		case BPrivate::B_JANUS_SESSION_UNLOCKER_START:
		{
			pid_t pid = start_unlocker();
			BPrivate::KMessage reply(pid > 0 ? B_OK : B_ERROR);
			if (pid > 0)
				reply.AddInt32("pid", (int32)pid);
			kmsg.SendReply(&reply);
			break;
		}

		case BPrivate::B_JANUS_SESSION_UNLOCKER_STOP:
		{
			stop_unlocker();
			BPrivate::KMessage reply(B_OK);
			kmsg.SendReply(&reply);
			break;
		}
	}
}


static void
launch_port_dispatch()
{
	port_message_info mi = {};
	status_t infoRc = get_port_message_info_etc(sLaunchPort, &mi,
		B_RELATIVE_TIMEOUT, 50000);
	if (infoRc == B_TIMED_OUT || infoRc == B_INTERRUPTED) {
		check_pending_launches();
		return;
	}
	if (infoRc < B_OK)
		return;

	ssize_t bufSize = (ssize_t)mi.size;
	int32 code = 0;
	void* buf = (bufSize > 0) ? malloc(bufSize) : NULL;

	ssize_t r = read_port(sLaunchPort, &code, buf, bufSize > 0 ? bufSize : 0);
	if (r < B_OK) {
		free(buf);
		check_pending_launches();
		return;
	}

	if (code == 'KMSG') {
		BPrivate::KMessage kmsg;
		if (bufSize > 0)
			kmsg.SetTo((const void*)buf, bufSize);
		if (kmsg.What() == BPrivate::B_LAUNCH_JOB) {
			if (!sShuttingDown)
				handle_launch_job(kmsg, mi.sender);
		} else if (kmsg.What() == BPrivate::B_JANUS_SWITCH_VT) {
			if (!sShuttingDown)
				handle_switch_vt(kmsg, mi.sender);
		} else if (kmsg.What() == BPrivate::B_JANUS_SESSION_APP_SERVER
				|| kmsg.What() == BPrivate::B_JANUS_SESSION_LOCK_NOTIFY
				|| kmsg.What() == BPrivate::B_JANUS_SESSION_UNLOCKER_START
				|| kmsg.What() == BPrivate::B_JANUS_SESSION_UNLOCKER_STOP) {
			if (!sShuttingDown)
				handle_lock_relay(kmsg, mi.sender);
		} else if (kmsg.What() == BPrivate::B_JANUS_SESSION_ENDING) {
			bool ending = true;
			kmsg.FindBool("ending", &ending);
			if (mi.sender == 0 || mi.sender == sUserUid)
				sSessionEnding = ending;
		}
	} else {
		BMessage* msg = new BMessage();
		BMemoryIO flat(buf, bufSize > 0 ? (size_t)bufSize : 0);
		if (bufSize > 0 && msg->Unflatten(&flat) == B_OK) {
			if (msg->what == BPrivate::B_GET_LAUNCH_DATA)
				handle_get_launch_data(msg);
			else if (msg->IsSourceWaiting()) {
				BMessage reply(B_NOT_SUPPORTED);
				msg->SendReply(&reply);
			}
		}
		delete msg;
	}

	free(buf);
	check_pending_launches();
}


static int32
launch_daemon_thread(void*)
{
	while (sRunning)
		launch_port_dispatch();
	return 0;
}


// --- Seat / DRM -----------------------------------------------------

static void
janus_teardown_seat()
{
	send_seat_message("application/x-vnd.Be-input_server", B_SEAT_DISABLED, 2000000LL);
	send_seat_message("application/x-vnd.vos-app_server", B_SEAT_DISABLED, 2000000LL);

	sAppsLock.Lock();
	int count = sAppCount;
	sAppsLock.Unlock();

	for (int i = 0; i < count; i++) {
		sAppsLock.Lock();
		const char* sig  = sApps[i].signature;
		port_id     port = sApps[i].port;
		team_id     pid  = sApps[i].team;
		sAppsLock.Unlock();

		if (port < 0)
			continue;
		if (strcmp(sig, "application/x-vnd.Be-input_server") == 0
				|| strcmp(sig, "application/x-vnd.vos-app_server") == 0)
			continue;

		BMessenger app;
		BMessenger::Private(app).SetTo(pid, port, B_PREFERRED_TOKEN);
		BMessage msg(B_SEAT_DISABLED);
		app.SendMessage(&msg);
	}
}


static void
seat_enable_cb(struct libseat*, void*)
{
	printf("janus_session: seat enabled\n");
	sSessionActive = true;
	set_background_audio(false);

	// The greeter stays alive while a user session runs; its login
	// frontend may have quit after handing the login over.
	if (sGreeterMode && sFrontendUp) {
		bool firstBootDone
			= access("/var/lib/vos/first-boot-done", F_OK) == 0;
		sAppsLock.Lock();
		int idx = find_app_by_sig(firstBootDone
			? "application/x-vnd.vos-login"
			: "application/x-vnd.vos-FirstBootPrompt");
		bool running = idx >= 0 && sApps[idx].port >= 0;
		sAppsLock.Unlock();
		if (!running)
			fire_launch(firstBootDone ? "vitruvian-login" : "FirstBootPrompt");
	}

	sAppsLock.Lock();
	int count = sAppCount;
	sAppsLock.Unlock();

	for (int i = 0; i < count; i++) {
		sAppsLock.Lock();
		port_id port = sApps[i].port;
		team_id pid  = sApps[i].team;
		sAppsLock.Unlock();
		if (port < 0)
			continue;
		BMessenger app;
		BMessenger::Private(app).SetTo(pid, port, B_PREFERRED_TOKEN);
		BMessage msg(B_SEAT_ENABLED);
		app.SendMessage(&msg);
	}
}


static void
seat_disable_cb(struct libseat* seat, void*)
{
	printf("janus_session: seat disabled\n");
	sSessionActive = false;
	if (!sShuttingDown)
		set_background_audio(true);
	if (!sShuttingDown)
		janus_teardown_seat();
	libseat_disable_seat(seat);
}


static struct libseat_seat_listener sSeatListener = {
	.enable_seat  = seat_enable_cb,
	.disable_seat = seat_disable_cb,
};


static bool
init_seat()
{
	sSeat = libseat_open_seat(&sSeatListener, NULL);
	if (!sSeat) {
		fprintf(stderr, "janus_session: libseat_open_seat failed\n");
		return false;
	}
	for (int i = 0; i < 10 && !sSessionActive; i++)
		libseat_dispatch(sSeat, 100);

	// A session janus started for the user's benefit brings its own VT to
	// the foreground; the DRM device is only usable once the seat is on.
	if (!sSessionActive && sActivateOnStart) {
		if (libseat_switch_session(sSeat, sSessionVt) != 0)
			fprintf(stderr, "janus_session: libseat_switch_session(%d) "
				"failed\n", sSessionVt);
		for (int i = 0; i < 300 && !sSessionActive; i++)
			libseat_dispatch(sSeat, 100);
	}
	if (!sSessionActive)
		fprintf(stderr, "janus_session: seat did not activate quickly; continuing\n");
	return true;
}


static const bigtime_t kUdevSettleUsec = 30 * 1000000LL;
static const bigtime_t kDrmCardWaitUsec = 5 * 1000000LL;


static bool
drm_card_present()
{
	// A firmware-only card (simpledrm/efidrm) is not a GPU driver yet:
	// i915/amdgpu may still be coming and will remove that card.
	for (int i = 0; i <= 9; i++) {
		char path[64];
		snprintf(path, sizeof(path), "/dev/dri/card%d", i);
		if (access(path, F_OK) == 0 && !drm_card_is_firmware(i))
			return true;
	}
	return false;
}


static void
console_message(const char* text)
{
	int fd = open("/dev/console", O_WRONLY | O_NOCTTY | O_CLOEXEC);
	if (fd < 0)
		return;
	ssize_t written = write(fd, text, strlen(text));
	(void)written;
	close(fd);
}


static bool
is_drm_card(struct udev_device* device)
{
	// Connectors are drm devices too ("card0-eDP-1").
	const char* name = udev_device_get_sysname(device);
	if (name == NULL || strncmp(name, "card", 4) != 0
			|| strchr(name, '-') != NULL)
		return false;
	return !drm_card_is_firmware(atoi(name + 4));
}


// Coldplug loads the GPU driver; wait until udev has worked through it.
static void
wait_for_udev_settle(struct udev* udev)
{
	struct udev_queue* queue = udev_queue_new(udev);
	if (queue == NULL)
		return;

	bigtime_t start = system_time();
	bool settled = false;
	while (!drm_card_present()
		&& system_time() - start < kUdevSettleUsec) {
		if (udev_queue_get_udev_is_active(queue)
			&& udev_queue_get_queue_is_empty(queue)) {
			settled = true;
			break;
		}
		usleep(100 * 1000);
	}
	if (!settled && !drm_card_present()) {
		fprintf(stderr, "janus_session: udev not settled after %" B_PRId64
			" s\n", kUdevSettleUsec / 1000000);
	}
	udev_queue_unref(queue);
}


// Says why no card came: a display device without a driver, or none at all.
static void
report_missing_gpu(struct udev* udev)
{
	bool unbound = false;
	struct udev_enumerate* e = udev_enumerate_new(udev);
	if (e != NULL) {
		udev_enumerate_add_match_subsystem(e, "pci");
		udev_enumerate_scan_devices(e);
		struct udev_list_entry* entry;
		udev_list_entry_foreach(entry, udev_enumerate_get_list_entry(e)) {
			struct udev_device* device = udev_device_new_from_syspath(udev,
				udev_list_entry_get_name(entry));
			if (device == NULL)
				continue;
			const char* cls = udev_device_get_sysattr_value(device, "class");
			if (cls != NULL && strncmp(cls, "0x03", 4) == 0
				&& udev_device_get_driver(device) == NULL) {
				const char* model = udev_device_get_property_value(device,
					"ID_MODEL_FROM_DATABASE");
				char line[256];
				snprintf(line, sizeof(line), "Graphics device %s (%s) has no "
					"driver; using the firmware framebuffer.\n",
					udev_device_get_sysname(device),
					model != NULL ? model : "unknown");
				fprintf(stderr, "janus_session: %s", line);
				console_message(line);
				unbound = true;
			}
			udev_device_unref(device);
		}
		udev_enumerate_unref(e);
	}
	if (!unbound) {
		bool firmwareOnly = false;
		for (int i = 0; i <= 9; i++) {
			char path[64];
			snprintf(path, sizeof(path), "/dev/dri/card%d", i);
			if (access(path, F_OK) == 0 && drm_card_is_firmware(i))
				firmwareOnly = true;
		}
		const char* kLine = firmwareOnly
			? "Only a firmware framebuffer DRM card; no GPU driver; "
				"using the firmware framebuffer.\n"
			: "No graphics driver found; using the firmware framebuffer.\n";
		fprintf(stderr, "janus_session: %s", kLine);
		console_message(kLine);
	}
}


// The GPU driver can bind after we start; fbdev would leave app_server on
// a framebuffer the driver then removes.
static void
wait_for_drm_card()
{
	if (kernel_cmdline_has("nomodeset")) {
		console_message("Safe Mode: using the firmware framebuffer.\n");
		return;
	}
	if (drm_card_present()) {
		printf("janus_session: KMS DRM device present at start\n");
		return;
	}

	struct udev* udev = udev_new();
	if (udev == NULL) {
		fprintf(stderr, "janus_session: no DRM device and no udev; "
			"using fbdev\n");
		return;
	}

	printf("janus_session: no KMS DRM device yet; waiting for the GPU driver\n");
	console_message("Waiting for the graphics driver...\n");
	bigtime_t start = system_time();

	// Listen before looking, or a card added in between is missed.
	struct udev_monitor* monitor = udev_monitor_new_from_netlink(udev, "udev");
	if (monitor != NULL) {
		udev_monitor_filter_add_match_subsystem_devtype(monitor, "drm", NULL);
		udev_monitor_enable_receiving(monitor);
	}

	wait_for_udev_settle(udev);

	// Some drivers finish probing after udev is done with them.
	bigtime_t graceStart = system_time();
	bool found = drm_card_present();
	while (!found && monitor != NULL) {
		bigtime_t left = kDrmCardWaitUsec - (system_time() - graceStart);
		if (left <= 0)
			break;
		struct pollfd pfd = { udev_monitor_get_fd(monitor), POLLIN, 0 };
		if (poll(&pfd, 1, (int)(left / 1000) + 1) <= 0)
			continue;
		struct udev_device* device = udev_monitor_receive_device(monitor);
		if (device == NULL)
			continue;
		const char* action = udev_device_get_action(device);
		found = action != NULL && strcmp(action, "add") == 0
			&& is_drm_card(device);
		udev_device_unref(device);
	}
	found = found || drm_card_present();

	if (found) {
		printf("janus_session: KMS DRM device appeared after %" B_PRId64
			" ms\n", (system_time() - start) / 1000);
	} else
		report_missing_gpu(udev);

	if (monitor != NULL)
		udev_monitor_unref(monitor);
	udev_unref(udev);
}


static bool
open_drm_device()
{
	if (!sSeat)
		return false;
	// Safe Mode: wait_for_drm_card() already declined; never open a card.
	if (kernel_cmdline_has("nomodeset"))
		return false;

	int deviceId = -1;
	int fd = -1;
	int cardIndex = -1;
	const char* why = NULL;
	if (!drm_select_seat_device(sSeat, deviceId, fd, cardIndex, why,
			sDrmExtras, &sDrmExtraCount)) {
		fprintf(stderr, "janus_session: could not open any KMS DRM device\n");
		return false;
	}

	char path[64];
	snprintf(path, sizeof(path), "/dev/dri/card%d", cardIndex);
	sDrmDeviceId = deviceId;
	sDrmFd = fd;
	printf("janus_session: opened DRM device %s fd=%d (%s)\n",
		path, sDrmFd, why);
	return true;
}


// --- Fan-out lifecycle --------------------------------------------------

static void
kill_fanout()
{
	pid_t victims[JANUS_MAX_APPS];
	int n = 0;

	sAppsLock.Lock();
	for (int i = 0; i < sAppCount; i++) {
		if (sApps[i].pid > 0)
			victims[n++] = sApps[i].pid;
	}
	sAppsLock.Unlock();

	for (int i = 0; i < n; i++)
		kill(victims[i], SIGTERM);

	// DRM master isn't released until app_server exits.
	for (int wait_ms = 0; wait_ms < 3000; wait_ms += 20) {
		bool all_gone = true;
		for (int i = 0; i < n; i++) {
			if (victims[i] <= 0)
				continue;
			int status = 0;
			pid_t r = waitpid(victims[i], &status, WNOHANG);
			if (r == victims[i] || (r < 0 && errno == ECHILD))
				victims[i] = 0;
			else
				all_gone = false;
		}
		if (all_gone)
			break;
		usleep(20 * 1000);
	}
	for (int i = 0; i < n; i++) {
		if (victims[i] > 0) {
			fprintf(stderr, "janus_session: pid=%d slow to exit; SIGKILL\n", (int)victims[i]);
			kill(victims[i], SIGKILL);
			waitpid(victims[i], NULL, 0);
		}
	}

	sAppsLock.Lock();
	sAppCount = 0;
	sAppsLock.Unlock();
}


// Logs on timeout instead of failing; the fan-out proceeds regardless.
static void
fire_and_wait(const char* name)
{
	fire_launch(name);
	if (!wait_for_server_ready(name, 5000))
		fprintf(stderr, "janus_session: %s not ready in 5s\n", name);
}


// Fired by main, before the GPU wait.
static void
wait_for_registrar()
{
	if (!wait_for_server_ready("registrar", 5000))
		fprintf(stderr, "janus_session: registrar not ready in 5s\n");
}


static void*
fanout_thread(void*)
{
	if (sGreeterMode) {
		const char* frontend =
			access("/var/lib/vos/first-boot-done", F_OK) == 0
				? "vitruvian-login" : "FirstBootPrompt";

		wait_for_registrar();
		fire_and_wait("app_server");
		// Fired explicitly, or app_server self-launches it as an untracked
		// orphan child that survives this session's teardown.
		fire_and_wait("input_server");
		fire_and_wait(frontend);
		sFrontendUp = true;
	} else {
		wait_for_registrar();
		fire_launch("mount_server");
		fire_and_wait("app_server");

		// policy_server is non-greeter only: it registers itself as the
		// authentication agent for this logind session, and there is no
		// authenticated subject before login.
		static const char* const kFanOut[] = {
			"input_server", "notification_server", "keystore_server",
			"policy_server", "Deskbar", "Tracker", NULL
		};
		for (int i = 0; kFanOut[i] != NULL; i++)
			fire_launch(kFanOut[i]);
	}
	return NULL;
}


static void
spawn_fanout()
{
	pthread_t th;
	if (pthread_create(&th, NULL, fanout_thread, NULL) != 0) {
		fprintf(stderr, "janus_session: fanout_thread: %s\n", strerror(errno));
		return;
	}
	pthread_detach(th);
}


// --- First login -----------------------------------------------------

static int
first_login_filter(const struct dirent* de)
{
	return de->d_name[0] != '.';
}


static void
run_first_login_for_user()
{
	if (sUserUid == (uid_t)-1 || sUserHome[0] == '\0')
		return;

	char marker[PATH_MAX + 32];
	snprintf(marker, sizeof(marker), "%s/config/settings/first_login", sUserHome);
	if (access(marker, F_OK) == 0)
		return;

	static const char kDir[] = "/system/boot/first_login";
	struct dirent** entries = NULL;
	int n = scandir(kDir, &entries, first_login_filter, alphasort);
	if (n < 0)
		return;

	gid_t* groups = NULL;
	int ngroups = 0;
	if (!resolve_user_groups(&groups, &ngroups)) {
		fprintf(stderr, "janus_session: first_login: cannot resolve groups for %s\n",
			sUserName);
		for (int i = 0; i < n; i++)
			free(entries[i]);
		free(entries);
		return;
	}

	for (int i = 0; i < n; i++) {
		char path[PATH_MAX];
		snprintf(path, sizeof(path), "%s/%s", kDir, entries[i]->d_name);
		if (access(path, X_OK) != 0)
			continue;

		pid_t child = fork();
		if (child < 0)
			continue;
		if (child == 0) {
			setenv("HOME",    sUserHome, 1);
			setenv("USER",    sUserName, 1);
			setenv("LOGNAME", sUserName, 1);
			if (!drop_to_user(groups, ngroups)) {
				fprintf(stderr, "janus_session: first_login setuid failed: %s\n",
					strerror(errno));
				_exit(1);
			}
			char* const argv[] = { path, NULL };
			execv(path, argv);
			_exit(127);
		}
		int status;
		waitpid(child, &status, 0);
		if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
			fprintf(stderr, "janus_session: first_login: %s exited %d\n",
				entries[i]->d_name, status);
		}
	}

	for (int i = 0; i < n; i++)
		free(entries[i]);
	free(entries);
	free(groups);

	// The directories belong to the user: walk them by descriptor and refuse
	// symbolic links, the ownership change runs with the session's privileges.
	int dirFd = open(sUserHome,
		O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
	static const char* const kDirs[] = { "config", "settings" };
	for (size_t i = 0; dirFd >= 0 && i < 2; i++) {
		if (mkdirat(dirFd, kDirs[i], 0755) < 0 && errno != EEXIST) {
			close(dirFd);
			dirFd = -1;
			break;
		}
		int next = openat(dirFd, kDirs[i],
			O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
		close(dirFd);
		dirFd = next;
		if (dirFd >= 0) {
			int result = fchown(dirFd, sUserUid, sUserGid);
			(void)result;
		}
	}
	if (dirFd < 0)
		return;

	int fd = openat(dirFd, "first_login",
		O_WRONLY | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0644);
	if (fd >= 0) {
		int result = fchown(fd, sUserUid, sUserGid);
		(void)result;
		close(fd);
	}
	close(dirFd);
}


// ~/config/settings/boot/UserBootscript, on every login, inside the session
// so the apps it starts stay up.
static void
run_user_script(const char* path)
{
	if (sUserUid == (uid_t)-1 || sUserHome[0] == '\0')
		return;
	if (access(path, R_OK) != 0)
		return;

	gid_t* groups = NULL;
	int ngroups = 0;
	if (!resolve_user_groups(&groups, &ngroups)) {
		fprintf(stderr, "janus_session: %s: cannot resolve groups for %s\n",
			path, sUserName);
		return;
	}

	pid_t child = fork();
	if (child == 0) {
		setenv("HOME",    sUserHome, 1);
		setenv("USER",    sUserName, 1);
		setenv("LOGNAME", sUserName, 1);
		if (!drop_to_user(groups, ngroups))
			_exit(1);
		if (chdir(sUserHome) != 0)
			_exit(1);
		// A script from the user's home runs in a restricted user's cell
		// like the rest of their apps.
		char profile[128];
		size_t homeLength = strlen(sUserHome);
		if (strncmp(path, sUserHome, homeLength) == 0
			&& path[homeLength] == '/'
			&& restricted_profile_for(sUserName, profile, sizeof(profile)))
			exec_in_cell(profile, "/bin/sh", path, path);
		char* const argv[] = { (char*)"/bin/sh", (char*)path, NULL };
		execv("/bin/sh", argv);
		_exit(127);
	}
	free(groups);
	if (child < 0)
		return;

	int status;
	waitpid(child, &status, 0);
	if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
		fprintf(stderr, "janus_session: %s exited %d\n", path, status);
}


static void
run_user_bootscript()
{
	char path[PATH_MAX + 64];
	snprintf(path, sizeof(path), "%s/config/settings/boot/UserBootscript",
		sUserHome);
	run_user_script(path);
}


static void*
_first_login_thread(void*)
{
	// The first-login scripts install the Deskbar replicants; without a
	// Deskbar they would be lost, so they wait for the next login.
	if (wait_for_server_ready("Deskbar", 15000))
		run_first_login_for_user();
	else {
		fprintf(stderr, "janus_session: first_login: Deskbar not ready in "
			"15s; deferred to the next login\n");
	}
	// Every login, so apps installed since the last one are registered.
	run_user_script("/system/boot/RegisterAppTypes");
	run_user_bootscript();
	return NULL;
}


static void
run_first_login_for_user_detached()
{
	pthread_t th;
	if (pthread_create(&th, NULL, _first_login_thread, NULL) != 0) {
		fprintf(stderr, "janus_session: first_login pthread_create: %s\n",
			strerror(errno));
		return;
	}
	pthread_detach(th);
}


// Signature migration has its own marker so upgraded users, who already
// carry the first_login marker, still get the one-shot rewrite.
static void
run_signature_migration_for_user()
{
	if (sUserUid == (uid_t)-1 || sUserHome[0] == '\0')
		return;

	char marker[PATH_MAX + 48];
	snprintf(marker, sizeof(marker),
		"%s/config/settings/vos-signature-migrated", sUserHome);
	if (access(marker, F_OK) == 0)
		return;

	gid_t* groups = NULL;
	int ngroups = 0;
	if (!resolve_user_groups(&groups, &ngroups)) {
		fprintf(stderr, "janus_session: signature-migrate: groups for %s\n",
			sUserName);
		return;
	}

	pid_t child = fork();
	if (child < 0) {
		free(groups);
		return;
	}
	if (child == 0) {
		setenv("HOME", sUserHome, 1);
		setenv("USER", sUserName, 1);
		setenv("LOGNAME", sUserName, 1);
		if (!drop_to_user(groups, ngroups)) {
			fprintf(stderr, "janus_session: signature-migrate setuid: %s\n",
				strerror(errno));
			_exit(1);
		}
		char* const argv[] = { (char*)"/bin/vos-signature-migrate", NULL };
		execv(argv[0], argv);
		fprintf(stderr, "janus_session: signature-migrate exec: %s\n",
			strerror(errno));
		_exit(127);
	}
	int status;
	waitpid(child, &status, 0);
	free(groups);
	if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
		fprintf(stderr, "janus_session: signature-migrate exited %d\n",
			status);
	}
}


// --- X server on demand ------------------------------------------------
//
// The session owns the display socket and starts Xvitr on the first
// connection. The socket outlives the server, so a later client restarts it.
// The socket exists even without Xvitr installed; clients are then refused.

static const char* const kXServer = "/usr/bin/Xvitr";
static int    sXDisplay  = -1;
static int    sXSocket   = -1;
static pid_t  sXPid      = -1;
static bigtime_t sXStarted = 0;
static char   sXSockPath[64] = "";
static char   sXLockPath[64] = "";
static char   sXAuthPath[PATH_MAX] = "";
static pid_t  sXAlertPid = -1;


static bool
x_pid_alive(const char* lockPath)
{
	FILE* f = fopen(lockPath, "r");
	if (f == NULL)
		return false;
	int pid = 0;
	bool alive = fscanf(f, " %d", &pid) == 1 && pid > 0
		&& (kill(pid, 0) == 0 || errno == EPERM);
	fclose(f);
	return alive;
}


// True when something accepts connections at the (path or abstract) name.
static bool
x_endpoint_live(int n, bool abstract)
{
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (fd < 0)
		return false;
	struct sockaddr_un addr;
	memset(&addr, 0, sizeof(addr));
	addr.sun_family = AF_UNIX;
	int len = snprintf(addr.sun_path + (abstract ? 1 : 0),
		sizeof(addr.sun_path) - 1, "/tmp/.X11-unix/X%d", n);
	socklen_t size = offsetof(struct sockaddr_un, sun_path) + len
		+ (abstract ? 1 : 0);
	bool live = connect(fd, (struct sockaddr*)&addr, size) == 0
		|| (errno != ECONNREFUSED && errno != ENOENT);
	close(fd);
	return live;
}


static bool
x_auth_dir(char* out, size_t size)
{
	struct stat st;
	snprintf(out, size, "/run/user/%u", (unsigned)sUserUid);
	if (stat(out, &st) == 0 && S_ISDIR(st.st_mode) && st.st_uid == sUserUid)
		return true;
	snprintf(out, size, "%s/x-%u", runtime_dir(), (unsigned)sUserUid);
	if (mkdir(out, 0700) != 0 && errno != EEXIST)
		return false;
	return chown(out, sUserUid, sUserGid) == 0 && chmod(out, 0700) == 0;
}


// MIT-MAGIC-COOKIE-1 entry for the local display, the format Xauth reads.
static bool
x_write_auth(const char* path, int n)
{
	unsigned char cookie[16];
	int rnd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
	if (rnd < 0 || read(rnd, cookie, sizeof(cookie)) != (ssize_t)sizeof(cookie)) {
		if (rnd >= 0)
			close(rnd);
		return false;
	}
	close(rnd);

	char host[256] = "";
	gethostname(host, sizeof(host) - 1);
	char number[16];
	snprintf(number, sizeof(number), "%d", n);
	const char* name = "MIT-MAGIC-COOKIE-1";

	std::string blob;
	auto put16 = [&](size_t v) {
		blob += (char)(v >> 8);
		blob += (char)(v & 0xff);
	};
	auto field = [&](const void* data, size_t len) {
		put16(len);
		blob.append((const char*)data, len);
	};
	put16(256);		// FamilyLocal
	field(host, strlen(host));
	field(number, strlen(number));
	field(name, strlen(name));
	field(cookie, sizeof(cookie));

	unlink(path);
	int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC,
		0600);
	if (fd < 0)
		return false;
	bool ok = write(fd, blob.data(), blob.size()) == (ssize_t)blob.size()
		&& fchown(fd, sUserUid, sUserGid) == 0;
	close(fd);
	if (!ok)
		unlink(path);
	return ok;
}


static bool
x_claim_display(int n)
{
	char lock[64], sock[64];
	snprintf(lock, sizeof(lock), "/tmp/.X%d-lock", n);
	snprintf(sock, sizeof(sock), "/tmp/.X11-unix/X%d", n);

	if (access(lock, F_OK) == 0) {
		if (x_pid_alive(lock))
			return false;
		unlink(lock);
	}
	if (x_endpoint_live(n, false) || x_endpoint_live(n, true))
		return false;

	int lfd = open(lock, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC,
		0644);
	if (lfd < 0)
		return false;
	char pidText[16];
	int pidLen = snprintf(pidText, sizeof(pidText), "%10d\n", (int)getpid());
	bool wrote = write(lfd, pidText, pidLen) == pidLen;
	close(lfd);
	if (!wrote) {
		unlink(lock);
		return false;
	}

	// No live endpoint: a socket file left behind is stale.
	unlink(sock);
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (fd >= 0) {
		struct sockaddr_un addr;
		memset(&addr, 0, sizeof(addr));
		addr.sun_family = AF_UNIX;
		strlcpy(addr.sun_path, sock, sizeof(addr.sun_path));
		mode_t old = umask(077);
		int bound = bind(fd, (struct sockaddr*)&addr, sizeof(addr));
		umask(old);
		if (bound == 0 && chown(sock, sUserUid, sUserGid) == 0
				&& listen(fd, 128) == 0) {
			sXSocket = fd;
			strlcpy(sXSockPath, sock, sizeof(sXSockPath));
			strlcpy(sXLockPath, lock, sizeof(sXLockPath));
			return true;
		}
		if (bound == 0)
			unlink(sock);
		close(fd);
	}
	unlink(lock);
	return false;
}


static void
x_release_display()
{
	if (sXSocket >= 0)
		close(sXSocket);
	sXSocket = -1;
	if (sXSockPath[0] != '\0')
		unlink(sXSockPath);
	if (sXLockPath[0] != '\0')
		unlink(sXLockPath);
	if (sXAuthPath[0] != '\0')
		unlink(sXAuthPath);
	sXSockPath[0] = sXLockPath[0] = sXAuthPath[0] = '\0';
	sXDisplay = -1;
}


// D-Bus-activated services (portals, gvfs) start from the user manager, which
// knows nothing of the display reserved here; without it GTK portal backends
// fail with "cannot open display" and apps wait out the activation timeout.
// The same goes for XDG_CONFIG_HOME (set in apply_session_env): dconf-service
// would write ~/.config/dconf/user while the session's programs read
// $XDG_CONFIG_HOME/dconf/user, so a GSettings change was never read back.
static void
x_export_env()
{
	gid_t* groups = NULL;
	int ngroups = 0;
	if (!resolve_user_groups(&groups, &ngroups))
		return;

	pid_t pid = fork();
	if (pid == 0) {
		apply_session_env("systemctl");
		if (!drop_to_user(groups, ngroups))
			_exit(126);
		execlp("systemctl", "systemctl", "--user", "import-environment",
			"DISPLAY", "XAUTHORITY", "LANG", "LANGUAGE", "LC_TIME",
			"LC_NUMERIC", "LC_MONETARY", "LC_MEASUREMENT", "LC_PAPER",
			"XDG_CONFIG_HOME",
			getenv("GSK_RENDERER") != NULL ? "GSK_RENDERER" : (char*)NULL,
			(char*)NULL);
		_exit(127);
	}
	free(groups);
	if (pid > 0)
		waitpid(pid, NULL, 0);
}


// True when no render node can draw in hardware: no node at all, or a
// virtio GPU without 3D.
static bool
x_gpu_is_software()
{
	DIR* dir = opendir("/dev/dri");
	if (dir == NULL)
		return true;

	bool software = true;
	while (struct dirent* entry = readdir(dir)) {
		if (strncmp(entry->d_name, "renderD", 7) != 0)
			continue;
		char path[PATH_MAX];
		snprintf(path, sizeof(path), "/dev/dri/%s", entry->d_name);
		int fd = open(path, O_RDWR | O_CLOEXEC);
		if (fd < 0)
			continue;

		char name[32] = "";
		struct drm_version version = {};
		version.name = name;
		version.name_len = sizeof(name) - 1;
		bool hardware = ioctl(fd, DRM_IOCTL_VERSION, &version) == 0;
		if (hardware && strcmp(name, "virtio_gpu") == 0) {
			int features = 0;
			struct drm_virtgpu_getparam param = {};
			param.param = VIRTGPU_PARAM_3D_FEATURES;
			param.value = (uint64_t)(uintptr_t)&features;
			hardware = ioctl(fd, DRM_IOCTL_VIRTGPU_GETPARAM, &param) == 0
				&& features != 0;
		}
		close(fd);
		if (hardware) {
			software = false;
			break;
		}
	}
	closedir(dir);
	return software;
}


static void
x_session_setup()
{
	if (sGreeterMode)
		return;

	mkdir("/tmp/.X11-unix", 01777);
	chmod("/tmp/.X11-unix", 01777);

	char dir[128];
	if (!x_auth_dir(dir, sizeof(dir))) {
		fprintf(stderr, "janus_session: no auth dir for X\n");
		return;
	}
	for (int n = 0; n < 256; n++) {
		if (!x_claim_display(n))
			continue;
		snprintf(sXAuthPath, sizeof(sXAuthPath), "%s/Xauthority", dir);
		if (!x_write_auth(sXAuthPath, n)) {
			fprintf(stderr, "janus_session: cannot write %s\n", sXAuthPath);
			x_release_display();
			return;
		}
		sXDisplay = n;
		char name[16];
		snprintf(name, sizeof(name), ":%d", n);
		setenv("DISPLAY", name, 1);
		setenv("XAUTHORITY", sXAuthPath, 1);
		// GTK's GL renderer on llvmpipe shows black first frames and is
		// slower than its software one.
		if (x_gpu_is_software())
			setenv("GSK_RENDERER", "cairo", 0);
		printf("janus_session: X display %s reserved\n", name);
		x_export_env();
		return;
	}
	fprintf(stderr, "janus_session: no free X display\n");
}


static void
x_start_server()
{
	gid_t* groups = NULL;
	int ngroups = 0;
	if (!resolve_user_groups(&groups, &ngroups))
		return;

	char number[16], fdText[16];
	snprintf(number, sizeof(number), ":%d", sXDisplay);
	snprintf(fdText, sizeof(fdText), "%d", sXSocket);

	pid_t pid = fork();
	if (pid < 0) {
		free(groups);
		return;
	}
	if (pid == 0) {
		// Xvitr's output goes to the journal with the rest of the session.
		fcntl(sXSocket, F_SETFD, 0);
		apply_session_env("Xvitr");
		if (!drop_to_user(groups, ngroups)) {
			fprintf(stderr, "janus_session: drop-priv for Xvitr failed\n");
			_exit(126);
		}
		if (chdir(sUserHome) != 0 && chdir("/") != 0)
			_exit(126);
		execl(kXServer, "Xvitr", number, "-auth", sXAuthPath, "-listenfd",
			fdText, "-nolisten", "tcp", "-noreset", (char*)NULL);
		fprintf(stderr, "janus_session: execl(%s): %s\n", kXServer,
			strerror(errno));
		_exit(127);
	}
	free(groups);
	sXPid = pid;
	sXStarted = system_time();
	printf("janus_session: Xvitr started pid=%d on %s\n", (int)pid, number);
}


// Tells the user why the X client got no display; one alert at a time.
static void
x_alert_missing_server()
{
	if (sXAlertPid > 0)
		return;

	gid_t* groups = NULL;
	int ngroups = 0;
	if (!resolve_user_groups(&groups, &ngroups))
		return;

	pid_t pid = fork();
	if (pid < 0) {
		free(groups);
		return;
	}
	if (pid == 0) {
		apply_session_env("alert");
		if (!drop_to_user(groups, ngroups))
			_exit(126);
		if (chdir(sUserHome) != 0 && chdir("/") != 0)
			_exit(126);
		execl("/bin/alert", "alert", "--warning",
			"This application needs the X Window System, which is not "
			"installed.\n\nInstall the X Window System component from the "
			"Store, or run \"sudo apt install xvitruvian-launcher\" in "
			"Terminal.", "OK", (char*)NULL);
		_exit(127);
	}
	free(groups);
	sXAlertPid = pid;
}


// A client connected: start the server, or refuse the client without one.
static void
x_client_pending()
{
	if (access(kXServer, X_OK) == 0) {
		x_start_server();
		return;
	}
	int flags = fcntl(sXSocket, F_GETFL);
	fcntl(sXSocket, F_SETFL, flags | O_NONBLOCK);
	bool alert = false;
	int fd;
	while ((fd = accept4(sXSocket, NULL, NULL, SOCK_CLOEXEC)) >= 0) {
		char comm[64] = "?";
		struct ucred cred = {};
		socklen_t len = sizeof(cred);
		if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cred, &len) == 0) {
			char path[32];
			snprintf(path, sizeof(path), "/proc/%d/comm", (int)cred.pid);
			FILE* f = fopen(path, "r");
			if (f != NULL) {
				if (fgets(comm, sizeof(comm), f) != NULL)
					comm[strcspn(comm, "\n")] = '\0';
				fclose(f);
			}
		}
		// The GStreamer plugin scanner constructs every frei0r effect while
		// it rebuilds the registry, and some of them probe the display.
		bool probe = strcmp(comm, "gst-plugin-scan") == 0;
		printf("janus_session: refused X client %s pid=%d%s\n", comm,
			(int)cred.pid, probe ? " (probe)" : "");
		if (!probe)
			alert = true;
		close(fd);
	}
	fcntl(sXSocket, F_SETFL, flags);
	if (alert)
		x_alert_missing_server();
}


static void
x_session_teardown()
{
	if (sXPid > 0) {
		kill(sXPid, SIGTERM);
		for (int i = 0; i < 100; i++) {
			if (waitpid(sXPid, NULL, WNOHANG) != 0)
				break;
			usleep(20 * 1000);
			if (i == 99) {
				kill(sXPid, SIGKILL);
				waitpid(sXPid, NULL, 0);
			}
		}
		sXPid = -1;
	}
	x_release_display();
}


// --- Teardown / main -----------------------------------------------------

static void
sig_handler(int)
{
	sRunning = false;
}


// cgroup membership, not parentage, pins a logind session open: a
// user-started app reparents to init on logout but stays in this cgroup,
// keeping the session (and user@<uid>.service) alive unless swept here too.
static char sSessionCgroup[PATH_MAX] = "";


// This login's cgroup as /proc prints it; "-" marks an unresolvable
// environment, resolved once and never retried.
static void
resolve_session_cgroup()
{
	if (sSessionCgroup[0] != '\0')
		return;

	char line[PATH_MAX];
	FILE* f = fopen("/proc/self/cgroup", "r");
	if (f != NULL) {
		while (fgets(line, sizeof(line), f) != NULL) {
			if (strncmp(line, "0::", 3) != 0)
				continue;
			strlcpy(sSessionCgroup, line + 3, sizeof(sSessionCgroup));
			size_t len = strlen(sSessionCgroup);
			while (len > 0 && (sSessionCgroup[len - 1] == '\n'
					|| sSessionCgroup[len - 1] == '\r'))
				sSessionCgroup[--len] = '\0';
			break;
		}
		fclose(f);
	}
	if (sSessionCgroup[0] == '\0')
		strlcpy(sSessionCgroup, "-", sizeof(sSessionCgroup));
}


// True when the process lives in the given cgroup.
static bool
process_in_cgroup(pid_t pid, const char* cgroup)
{
	char path[64];
	snprintf(path, sizeof(path), "/proc/%d/cgroup", (int)pid);
	FILE* f = fopen(path, "r");
	if (f == NULL)
		return false;

	char line[PATH_MAX];
	bool same = false;
	while (fgets(line, sizeof(line), f) != NULL) {
		if (strncmp(line, "0::", 3) != 0)
			continue;
		size_t len = strlen(line);
		while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r'))
			line[--len] = '\0';
		same = strcmp(line + 3, cgroup) == 0;
		break;
	}
	fclose(f);
	return same;
}


static void
kill_session_cgroup()
{
	resolve_session_cgroup();
	if (sSessionCgroup[0] != '/' || strcmp(sSessionCgroup, "/") == 0)
		return;

	// A cgroup shared with the launching janus is not ours to sweep.
	if (process_in_cgroup(getppid(), sSessionCgroup))
		return;

	char procsPath[PATH_MAX + 64];
	if (snprintf(procsPath, sizeof(procsPath), "/sys/fs/cgroup%s/cgroup.procs",
			sSessionCgroup) >= (int)sizeof(procsPath)) {
		return;
	}

	char line[PATH_MAX];
	pid_t self = getpid();
	for (int round = 0; round < 2; round++) {
		int sig = round == 0 ? SIGTERM : SIGKILL;
		FILE* p = fopen(procsPath, "r");
		if (p == NULL)
			return;
		int killed = 0;
		while (fgets(line, sizeof(line), p) != NULL) {
			pid_t pid = (pid_t)strtol(line, NULL, 10);
			if (pid <= 1 || pid == self)
				continue;
			fprintf(stderr, "janus_session: stray pid=%d in session cgroup;"
				" %s\n", (int)pid, sig == SIGTERM ? "SIGTERM" : "SIGKILL");
			kill(pid, sig);
			killed++;
		}
		fclose(p);
		if (killed == 0)
			return;
		// Strays are not our children; poll the cgroup until init reaps them.
		for (int waited = 0; waited < 2000; waited += 50) {
			usleep(50 * 1000);
			FILE* check = fopen(procsPath, "r");
			if (check == NULL)
				return;
			bool empty = true;
			while (fgets(line, sizeof(line), check) != NULL) {
				pid_t pid = (pid_t)strtol(line, NULL, 10);
				if (pid > 1 && pid != self) {
					empty = false;
					break;
				}
			}
			fclose(check);
			if (empty)
				return;
		}
	}
}


static void
teardown_and_exit()
{
	sShuttingDown = true;
	x_session_teardown();
	kill_fanout();
	kill_session_cgroup();

	for (int i = 0; i < sDrmExtraCount && sSeat; i++)
		libseat_close_device(sSeat, sDrmExtras[i].deviceId);
	if (sDrmDeviceId >= 0 && sSeat)
		libseat_close_device(sSeat, sDrmDeviceId);
	if (sSeat) {
		libseat_disable_seat(sSeat);
		libseat_close_seat(sSeat);
		sSeat = NULL;
	}
	close_pam_session();
	_exit(0);
}


static void
process_seat_request()
{
	pthread_mutex_lock(&sSeatReqLock);
	bool pending = sSeatReqPending && !sSeatReqDone;
	int vt = sSeatReqVt;
	pthread_mutex_unlock(&sSeatReqLock);

	if (!pending)
		return;

	status_t result = B_OK;
	if (sSeat == NULL)
		result = B_NO_INIT;
	else if (libseat_switch_session(sSeat, vt) != 0) {
		result = B_ERROR;
		fprintf(stderr, "janus_session: libseat_switch_session(%d) failed\n",
			vt);
	}

	pthread_mutex_lock(&sSeatReqLock);
	sSeatReqResult = result;
	sSeatReqDone   = true;
	pthread_cond_broadcast(&sSeatReqCond);
	pthread_mutex_unlock(&sSeatReqLock);
}


// Supervised restarts: an essential fan-out server is relaunched on
// death under its RestartPolicy (burst limit with backoff), then given
// up on for this login.
static bigtime_t sRestartDue[JANUS_FANOUT_COUNT];
static int       sRestartAttempts[JANUS_FANOUT_COUNT];
static bigtime_t sRestartWindow[JANUS_FANOUT_COUNT];


// /proc/<pid>/cgroup is world-readable; membership beats a bare uid here
// because two logins can share one uid.
static bool
process_in_session(const char* pidName)
{
	char path[64];
	snprintf(path, sizeof(path), "/proc/%s/cgroup", pidName);
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return false;

	char buf[512];
	ssize_t n = read(fd, buf, sizeof(buf) - 1);
	close(fd);
	if (n <= 0)
		return false;
	buf[n] = '\0';

	char* line = buf;
	while (*line != '\0') {
		char* nl = strchr(line, '\n');
		if (nl != NULL)
			*nl = '\0';
		if (strncmp(line, "0::", 3) == 0)
			return cgroup_in_session(line + 3, sSessionCgroup);
		if (nl == NULL)
			break;
		line = nl + 1;
	}
	return false;
}


// Fallback when the cgroup cannot be resolved: uid at least separates
// concurrent logins of different users.
static bool
process_is_session_user(const char* pidName)
{
	char path[64];
	snprintf(path, sizeof(path), "/proc/%s/status", pidName);
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return false;

	char buf[1024];
	ssize_t n = read(fd, buf, sizeof(buf) - 1);
	close(fd);
	if (n <= 0)
		return false;
	buf[n] = '\0';

	const char* field = strstr(buf, "Uid:");
	if (field == NULL)
		return false;
	return (uid_t)strtoul(field + 4, NULL, 10) == sUserUid;
}


// True when a process of this login's own carries name. Avoids
// double-launching a server somebody else already revived.
static bool
process_running(const char* name)
{
	resolve_session_cgroup();

	DIR* dir = opendir("/proc");
	if (dir == NULL)
		return false;

	bool found = false;
	struct dirent* de;
	while (!found && (de = readdir(dir)) != NULL) {
		// Pids only; also keeps the path below in bounds.
		if (de->d_name[0] < '1' || de->d_name[0] > '9'
				|| strlen(de->d_name) > 10)
			continue;
		char path[64];
		snprintf(path, sizeof(path), "/proc/%.10s/comm", de->d_name);
		int fd = open(path, O_RDONLY | O_CLOEXEC);
		if (fd < 0)
			continue;
		char comm[32] = "";
		ssize_t n = read(fd, comm, sizeof(comm) - 1);
		close(fd);
		if (n <= 0)
			continue;
		comm[n] = '\0';
		if (!comm_matches(comm, name))
			continue;
		// Another login's server with the same comm must not count
		// against this one.
		found = sSessionCgroup[0] == '-'
			? process_is_session_user(de->d_name)
			: process_in_session(de->d_name);
	}
	closedir(dir);
	return found;
}


static void
schedule_restart(const char* name)
{
	if (sShuttingDown)
		return;

	for (int i = 0; kFanOutServers[i].name != NULL; i++) {
		if (strcmp(kFanOutServers[i].name, name) != 0)
			continue;
		if (!kFanOutServers[i].essential)
			return;

		bigtime_t now = system_time();
		const RestartPolicy* policy = kFanOutServers[i].restart != NULL
			? kFanOutServers[i].restart : &kDefaultRestartPolicy;

		if (restart_window_expired(now, sRestartWindow[i],
				policy->windowUsec)) {
			sRestartWindow[i]  = now;
			sRestartAttempts[i] = 0;
		}
		if (!restart_within_budget(sRestartAttempts[i], policy)) {
			// The one line this is allowed: a server that cannot hold
			// still stops here, and the rest of the login goes on.
			fprintf(stderr, "janus_session: %s died %d times within "
				"%" B_PRId64 " s; not restarting\n", name,
				policy->budget, policy->windowUsec / 1000000);
			// A login without its window server is not a session: end
			// it deliberately instead of limping headless.
			if (strcmp(name, "app_server") == 0)
				teardown_and_exit();
			return;
		}

		sRestartAttempts[i]++;
		bigtime_t delay = restart_delay_usec(sRestartAttempts[i],
			policy->maxDelayUsec);
		sRestartDue[i] = now + delay;
		printf("janus_session: %s died; restart %d/%d in %" B_PRId64 " s\n",
			name, sRestartAttempts[i], policy->budget, delay / 1000000);
		return;
	}
}


// Runs on the daemon loop thread, which owns the seat; the wait is spread
// over its poll ticks so libseat stays responsive.
static void
process_restarts()
{
	if (sShuttingDown)
		return;

	bigtime_t now = system_time();
	for (int i = 0; kFanOutServers[i].name != NULL; i++) {
		if (sRestartDue[i] == 0 || now < sRestartDue[i])
			continue;
		sRestartDue[i] = 0;

		// app_server relaunches input_server itself on a dead event
		// stream; a user can restart the Deskbar by hand.
		if (process_running(kFanOutServers[i].name)) {
			printf("janus_session: %s is running again; no restart\n",
				kFanOutServers[i].name);
			continue;
		}

		printf("janus_session: restarting %s\n", kFanOutServers[i].name);
		launch_fanout_server(&kFanOutServers[i], -1, -1, true);
	}
}


static void
daemon_loop()
{
	int seat_fd = sSeat ? libseat_get_fd(sSeat) : -1;

	sDaemonLoopActive = true;

	while (sRunning) {
		struct pollfd pfds[3];
		int count = 0;
		// Back off for a second after a server dies so a crash cannot spin.
		bool xWatch = sXSocket >= 0 && sXPid <= 0
			&& system_time() - sXStarted > 1000000;
		int xIndex = -1;
		if (xWatch) {
			xIndex = count;
			pfds[count].fd = sXSocket;
			pfds[count].events = POLLIN;
			pfds[count].revents = 0;
			count++;
		}
		if (seat_fd >= 0) {
			pfds[count].fd = seat_fd;
			pfds[count].events = POLLIN;
			pfds[count].revents = 0;
			count++;
		}
		if (sSeatWakeFd >= 0) {
			pfds[count].fd = sSeatWakeFd;
			pfds[count].events = POLLIN;
			pfds[count].revents = 0;
			count++;
		}

		if (count == 0)
			usleep(200 * 1000);
		else if (poll(pfds, count, 200) > 0) {
			for (int i = 0; i < count; i++) {
				if ((pfds[i].revents & POLLIN) == 0)
					continue;
				if (i == xIndex) {
					x_client_pending();
				} else if (pfds[i].fd == seat_fd) {
					if (sSeat)
						libseat_dispatch(sSeat, 0);
				} else {
					uint64_t value;
					ssize_t drained = read(sSeatWakeFd, &value,
						sizeof(value));
					(void)drained;
				}
			}
		}

		process_seat_request();
		process_restarts();

		pid_t reaped;
		int status = 0;
		char name[64];
		while ((reaped = waitpid(-1, &status, WNOHANG)) > 0) {
			if (reaped == sXPid) {
				sXPid = -1;
				continue;
			}
			if (reaped == sXAlertPid) {
				sXAlertPid = -1;
				continue;
			}
			// A zero exit during the registrar's logout quit dance is
			// expected; any other exit earns a supervised restart.
			if (invalidate_app_by_pid(reaped, name, sizeof(name))) {
				bool appServer = strcmp(name, "app_server") == 0;
				bool ending = sSessionEnding || sShuttingDown || appServer;
				if (session_exit_warrants_restart(status, ending))
					schedule_restart(name);
				else if (!sShuttingDown && appServer) {
					// Nobody asked for this exit (SIGTERM, say); the
					// session has no window server, so end it.
					fprintf(stderr, "janus_session: app_server exited "
						"cleanly; ending session\n");
					teardown_and_exit();
				}
			}
		}
	}

	pthread_mutex_lock(&sSeatReqLock);
	sDaemonLoopActive = false;
	sSeatReqDone = true;
	pthread_cond_broadcast(&sSeatReqCond);
	pthread_mutex_unlock(&sSeatReqLock);
}


// Matches ProxySettings::Mode written by the Network preflet.
enum {
	kProxyModeNone = 0,
	kProxyModeManual = 1,
	kProxyModeAutomatic = 2
};


// Export the Network preflet's proxy into this process so the fan-out
// children and everything they launch inherit http_proxy and friends.
static void
apply_session_proxy_env()
{
	if (sGreeterMode || sUserHome[0] == '\0')
		return;

	// Truncation only makes open() fail below.
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wformat-truncation"
#endif
	char path[PATH_MAX];
	snprintf(path, sizeof(path), "%s/config/settings/network_proxy",
		sUserHome);
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

	BFile file(path, B_READ_ONLY);
	if (file.InitCheck() != B_OK)
		return;

	BMessage settings;
	if (settings.Unflatten(&file) != B_OK)
		return;

	uint32 mode = kProxyModeNone;
	settings.FindUInt32("Mode", &mode);

	static const char* kClear[] = {
		"http_proxy", "HTTP_PROXY", "https_proxy", "HTTPS_PROXY",
		"ftp_proxy", "FTP_PROXY", "all_proxy", "ALL_PROXY",
		"no_proxy", "NO_PROXY", NULL
	};

	if (mode == kProxyModeNone) {
		for (int i = 0; kClear[i] != NULL; i++)
			unsetenv(kClear[i]);
		return;
	}

	// PAC is stored for future consumers; nothing here can honour it.
	if (mode == kProxyModeAutomatic)
		return;

	static const struct {
		const char*	hostKey;
		const char*	portKey;
		const char*	scheme;
		const char*	lower;
		const char*	upper;
	} kMap[] = {
		{ "HTTPHost",  "HTTPPort",  "http",   "http_proxy",  "HTTP_PROXY" },
		{ "HTTPSHost", "HTTPSPort", "https",  "https_proxy", "HTTPS_PROXY" },
		{ "FTPHost",   "FTPPort",   "ftp",    "ftp_proxy",   "FTP_PROXY" },
		{ "SOCKSHost", "SOCKSPort", "socks5", "all_proxy",   "ALL_PROXY" },
	};

	for (size_t i = 0; i < sizeof(kMap) / sizeof(kMap[0]); i++) {
		const char* host = NULL;
		if (settings.FindString(kMap[i].hostKey, &host) != B_OK
				|| host == NULL || host[0] == '\0')
			continue;
		uint16 port = 0;
		if (settings.FindUInt16(kMap[i].portKey, &port) != B_OK
				|| port == 0)
			continue;
		char url[600];
		snprintf(url, sizeof(url), "%s://%s:%u",
			kMap[i].scheme, host, (unsigned)port);
		setenv(kMap[i].lower, url, 1);
		setenv(kMap[i].upper, url, 1);
	}

	const char* ignore = NULL;
	if (settings.FindString("IgnoreHosts", &ignore) == B_OK
			&& ignore != NULL && ignore[0] != '\0') {
		setenv("no_proxy", ignore, 1);
		setenv("NO_PROXY", ignore, 1);
	}
}


int
main(int argc, char** argv)
{
	setvbuf(stdout, NULL, _IONBF, 0);
	setvbuf(stderr, NULL, _IONBF, 0);

	setsid();
	signal(SIGTERM, sig_handler);
	signal(SIGINT,  SIG_IGN);
	signal(SIGCHLD, SIG_DFL);

	if (!resolve_identity())
		return 1;

	char title[128];
	snprintf(title, sizeof(title), "janus_session (%s)", sUserName);
	set_proc_title(argc, argv, title);

	runtime_dir();

	if (!init_pam_session()) {
		fprintf(stderr, "janus_session: PAM open failed for %s; exiting\n", sUserName);
		return 1;
	}

	apply_session_proxy_env();
	x_session_setup();

	const char* nsOption = getenv("JANUS_SESSION_NS");
	if (nsOption == NULL || nsOption[0] != '0') {
		if (_kern_ns_create(&sSessionNsToken, NULL) == B_OK)
			sSessionNs = true;
		else
			fprintf(stderr, "janus_session: ns create failed; flat\n");
	}

	sSeatWakeFd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
	if (sSeatWakeFd < 0)
		fprintf(stderr, "janus_session: eventfd: %s\n", strerror(errno));

	// A unique local port per instance, not the supervisor's well-known name.
	snprintf(sLaunchPortName, sizeof(sLaunchPortName),
		"vos:janus_session_launch.%d", (int)getpid());
	setenv("JANUS_LAUNCH_PORT_NAME", sLaunchPortName, 1);

	sLaunchPort = create_port(50, sLaunchPortName);
	if (sLaunchPort < 0) {
		fprintf(stderr, "janus_session: create_port failed: %s\n", strerror(errno));
		teardown_and_exit();
	}
	_kern_port_set_visible(sLaunchPort, 1);

	{
		thread_id t = spawn_thread(launch_daemon_thread, "janus_session:launch",
			B_NORMAL_PRIORITY, NULL);
		if (t < 0) {
			fprintf(stderr, "janus_session: spawn_thread failed\n");
			teardown_and_exit();
		}
		resume_thread(t);
	}

	{
		port_id supervisorPort = find_port(B_LAUNCH_DAEMON_PORT_NAME);
		if (supervisorPort >= 0) {
			BPrivate::KMessage hello(BPrivate::B_JANUS_SESSION_HELLO);
			hello.AddString("port", sLaunchPortName);
			hello.AddInt32("uid", (int32)sUserUid);
			hello.AddBool("greeter", sGreeterMode);
			hello.SendTo(supervisorPort, -1);
		} else {
			fprintf(stderr, "janus_session: supervisor port not found at startup\n");
		}
	}

	// Rewrite settings before registrar, Tracker and Deskbar read them.
	if (!sGreeterMode)
		run_signature_migration_for_user();

	// The registrar needs no display, so it starts during the wait. The wait
	// precedes the seat, which switches the console to graphics.
	fire_launch("registrar");
	wait_for_drm_card();

	if (!init_seat())
		fprintf(stderr, "janus_session: running without seat session\n");
	else
		open_drm_device();

	sDrmReady = true;

	spawn_fanout();
	if (!sGreeterMode)
		run_first_login_for_user_detached();

	daemon_loop();

	teardown_and_exit();
	return 0; // unreachable
}
