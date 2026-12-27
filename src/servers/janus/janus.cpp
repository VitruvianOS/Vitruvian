/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the GPL License.
 */

#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <limits.h>
#include <poll.h>
#include <pthread.h>
#include <pwd.h>
#include <shadow.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>
#include <dirent.h>
#include <sys/sysmacros.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <sys/xattr.h>
#include <unistd.h>

#include <linux/input.h>

extern "C" {
#include <security/pam_appl.h>
#include <systemd/sd-bus.h>
#include <systemd/sd-daemon.h>
}

#include <AppDefs.h>
#include <DataIO.h>
#include <Message.h>
#include <Messenger.h>
#include <MessengerPrivate.h>
#include <OS.h>
#include <BFutexLocker.h>
#include <TokenSpace.h>

#include <kernel/util/KMessage.h>

#include <LaunchDaemonDefs.h>
#include <NexusNamespace.h>
#include <RegistrarDefs.h>
#include <SupervisionRules.h>
#include <syscalls.h>


// System-wide root daemons only; login-specific servers are janus_session's
// own fan-out (kFanOutServers in janus_session.cpp).
struct KnownServer {
	const char* name;
	const char* signature;
	const char* port_name;
};

static const KnownServer kKnownServers[] = {
	{ "mount_server",  // root: mount(2) needs CAP_SYS_ADMIN
	  "application/x-vnd.vos-mount_server",
	  NULL },
	{ NULL, NULL, NULL }
};


static bool is_graphical_login_allowed(struct passwd* pw);


static const char*
runtime_dir()
{
	static char dir[PATH_MAX] = "";
	if (dir[0] != '\0')
		return dir;

	const char* xdg = getenv("XDG_RUNTIME_DIR");
	if (xdg != NULL && *xdg != '\0')
		snprintf(dir, sizeof(dir), "%s/vos", xdg);
	else
		snprintf(dir, sizeof(dir), "/run/vos");
	mkdir(dir, 0755);
	return dir;
}


struct CurrentSession {
	pid_t   pid;
	char    user[64];
	char    home[PATH_MAX];
	uid_t   uid;
	gid_t   gid;
	bool    greeter;
	char    controlPort[64];	// set once janus_session's HELLO arrives
};

static CurrentSession       sSession = { -1, "", "", (uid_t)-1, (gid_t)-1, false, "" };
static BFutexLocker         sSessionLock;
// Set when the login's registrar registers: mount_server attaches to that
// roster, so its unit's launch waits for this instead of racing it.
static volatile bool        sRegistrarReady = false;


static bool  sSystemMode = false;
static bool  sGreeterMode = false;


static bool
resolve_initial_identity(char* outUser, size_t outUserSize, bool* outGreeter)
{
	if (getuid() != 0) {
		struct passwd* pw = getpwuid(getuid());
		if (pw == NULL)
			return false;
		strlcpy(outUser, pw->pw_name, outUserSize);
		*outGreeter = false;
		sSystemMode = false;
		return true;
	}

	sSystemMode = true;

	char autoName[64] = "";
	FILE* alf = fopen("/etc/vos/autologin", "r");
	if (alf != NULL) {
		if (fgets(autoName, sizeof(autoName), alf) != NULL) {
			size_t len = strlen(autoName);
			while (len > 0 && (autoName[len - 1] == '\n'
					|| autoName[len - 1] == '\r'
					|| autoName[len - 1] == ' '
					|| autoName[len - 1] == '\t'))
				autoName[--len] = '\0';
		}
		fclose(alf);
	}

	if (autoName[0] != '\0' && is_graphical_login_allowed(getpwnam(autoName))) {
		strlcpy(outUser, autoName, outUserSize);
		*outGreeter = false;
	} else if (sGreeterMode) {
		strlcpy(outUser, "vos_login", outUserSize);
		*outGreeter = true;
	} else {
		const char* name = getenv("VOS_DEFAULT_USER");
		if (name == NULL || *name == '\0')
			name = "vos-live";
		strlcpy(outUser, name, outUserSize);
		*outGreeter = false;
	}
	return true;
}


struct JanusApp {
	char    name[64];
	char    signature[256];
	pid_t   pid;
	port_id port;
};

#define JANUS_MAX_APPS 32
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
};

#define JANUS_MAX_PENDING 8
static PendingLaunch sPending[JANUS_MAX_PENDING];

static const bigtime_t kLaunchReadinessTimeoutUsec = 10 * 1000000LL;

static volatile bool   sRunning       = true;
static volatile bool   sShuttingDown  = false;

static port_id sLaunchPort = -1;

static void janus_handle_shutdown(bool reboot);
static void jdbg(const char* fmt, ...);
static void drop_stale_mount_server();


static int
find_app_by_sig(const char* sig)
{
	for (int i = 0; i < sAppCount; i++)
		if (strcmp(sApps[i].signature, sig) == 0)
			return i;
	return -1;
}


static bool
app_is_mount_server(pid_t pid)
{
	sAppsLock.Lock();
	bool match = false;
	for (int i = 0; i < sAppCount; i++) {
		if (sApps[i].pid == pid) {
			match = strcmp(sApps[i].name, "mount_server") == 0;
			break;
		}
	}
	sAppsLock.Unlock();
	return match;
}


static bool
mount_server_running()
{
	sAppsLock.Lock();
	bool running = false;
	for (int i = 0; i < sAppCount; i++) {
		if (strcmp(sApps[i].name, "mount_server") == 0 && sApps[i].pid > 0) {
			running = true;
			break;
		}
	}
	sAppsLock.Unlock();
	return running;
}


static void
invalidate_app_by_pid(pid_t pid)
{
	sAppsLock.Lock();
	for (int i = 0; i < sAppCount; i++) {
		if (sApps[i].pid == pid) {
			sApps[i].pid  = -1;
			sApps[i].port = -1;
			break;
		}
	}
	sAppsLock.Unlock();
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

	// janus_session mirrors its fan-out here fire-and-forget, and those are
	// not our children to reap, so a row can outlive the server it names.
	sAppsLock.Lock();
	int idx = find_app_by_sig(signature);
	port_id port = -1;
	pid_t   pid  = -1;
	if (idx >= 0 && sApps[idx].port >= 0) {
		port_info info;
		if (get_port_info(sApps[idx].port, &info) == B_OK) {
			port = sApps[idx].port;
			pid  = sApps[idx].pid;
		} else {
			sApps[idx].pid  = -1;
			sApps[idx].port = -1;
		}
	}
	sAppsLock.Unlock();

	if (port >= 0) {
		BMessage reply(B_OK);
		reply.AddInt32("port", (int32)port);
		reply.AddInt32("team", (int32)pid);
		msg->SendReply(&reply);
		return;
	}

	for (int i = 0; kKnownServers[i].name != NULL; i++) {
		if (strcmp(kKnownServers[i].signature, signature) == 0
				&& kKnownServers[i].port_name != NULL) {
			port_id port = find_port(kKnownServers[i].port_name);
			if (port >= 0) {
				port_info pInfo;
				if (get_port_info(port, &pInfo) == B_OK) {
					BMessage reply(B_OK);
					reply.AddInt32("port", (int32)port);
					reply.AddInt32("team", (int32)pInfo.team);
					msg->SendReply(&reply);
					return;
				}
			}
			break;
		}
	}

	BMessage reply(B_NAME_NOT_FOUND);
	msg->SendReply(&reply);
}


// Messages that steer the session or the machine come from the processes of
// the current session (or root). With no user session, the greeter's own
// processes are the only senders there are.
static bool
sender_may_control_session(uid_t sender_uid)
{
	sSessionLock.Lock();
	uid_t sessionUid = sSession.uid;
	bool greeter = sSession.greeter;
	sSessionLock.Unlock();

	return sender_uid == 0 || greeter || sessionUid == (uid_t)-1
		|| sender_uid == sessionUid;
}


static void
handle_register_app(BPrivate::KMessage& kmsg, uid_t sender_uid)
{
	if (!sender_may_control_session(sender_uid)) {
		fprintf(stderr, "janus: B_JANUS_REGISTER_APP rejected from uid=%u\n",
			(unsigned)sender_uid);
		return;
	}

	const char* name = NULL;
	const char* signature = NULL;
	int32 pid = -1;
	int32 port = -1;
	if (kmsg.FindString("name", &name) != B_OK
			|| kmsg.FindString("signature", &signature) != B_OK
			|| kmsg.FindInt32("pid", &pid) != B_OK
			|| kmsg.FindInt32("port", &port) != B_OK
			|| name == NULL || signature == NULL
			|| name[0] == '\0' || strchr(name, '/') != NULL)
		return;

	sAppsLock.Lock();
	// Match live rows too: find_app_by_sig() returns the first hit, so a
	// row left behind by a dead server would shadow its replacement.
	int idx = find_app_by_sig(signature);
	if (idx < 0 && sAppCount < JANUS_MAX_APPS)
		idx = sAppCount++;
	if (idx >= 0) {
		strlcpy(sApps[idx].name,      name,      sizeof(sApps[idx].name));
		strlcpy(sApps[idx].signature, signature, sizeof(sApps[idx].signature));
		sApps[idx].pid  = (pid_t)pid;
		sApps[idx].port = (port_id)port;
	}
	sAppsLock.Unlock();

	// mount_server needs the login's registrar: mark the roster live, and
	// retire a survivor of the last login so systemd brings a fresh one up
	// against this registrar.
	if (strcmp(name, "registrar") == 0) {
		sRegistrarReady = true;
		drop_stale_mount_server();
	}
}


static void
handle_unregister_app(BPrivate::KMessage& kmsg, uid_t sender_uid)
{
	if (!sender_may_control_session(sender_uid)) {
		fprintf(stderr, "janus: B_JANUS_UNREGISTER_APP rejected from uid=%u\n",
			(unsigned)sender_uid);
		return;
	}

	const char* signature = NULL;
	int32 pid = -1;
	if (kmsg.FindString("signature", &signature) != B_OK
			|| kmsg.FindInt32("pid", &pid) != B_OK || signature == NULL)
		return;

	sAppsLock.Lock();
	int idx = find_app_by_sig(signature);
	// Only if the pid still matches: a replacement may already have
	// registered, and this late notice must not clear the live row.
	if (idx >= 0 && sApps[idx].pid == (pid_t)pid) {
		sApps[idx].pid  = -1;
		sApps[idx].port = -1;
	}
	sAppsLock.Unlock();
}


static void
handle_session_hello(BPrivate::KMessage& kmsg, pid_t sender_pid)
{
	const char* port = NULL;
	int32 uid = -1;
	bool greeter = false;
	if (kmsg.FindString("port", &port) != B_OK || port == NULL
			|| kmsg.FindInt32("uid", &uid) != B_OK) {
		fprintf(stderr, "janus_session HELLO missing fields\n");
		return;
	}
	kmsg.FindBool("greeter", &greeter);

	sSessionLock.Lock();
	if (sender_pid != sSession.pid) {
		fprintf(stderr, "janus: HELLO from pid=%d, expected current "
			"session pid=%d; ignoring\n", (int)sender_pid, (int)sSession.pid);
	} else {
		strlcpy(sSession.controlPort, port, sizeof(sSession.controlPort));
		sSession.uid = (uid_t)uid;
		sSession.greeter = greeter;
	}
	sSessionLock.Unlock();
}


// System-wide daemons only; login-specific servers go through the current
// janus_session's own local launch port instead. Root-only.
static void
handle_launch_job(BPrivate::KMessage& kmsg, uid_t sender_uid)
{
	if (sender_uid != 0) {
		fprintf(stderr, "janus: B_LAUNCH_JOB rejected from uid=%u\n",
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
	for (int i = 0; kKnownServers[i].name != NULL; i++) {
		if (strcmp(kKnownServers[i].name, name) == 0) {
			ks = &kKnownServers[i];
			break;
		}
	}
	if (ks == NULL) {
		// Everything else belongs to the login: hand the job to that
		// session's janus_session so systemctl and the fan-out share one
		// instance instead of janus forking a second root copy.
		sSessionLock.Lock();
		char control[64];
		strlcpy(control, sSession.controlPort, sizeof(control));
		sSessionLock.Unlock();

		port_id sessionPort = control[0] != '\0' ? find_port(control) : -1;
		if (sessionPort >= 0) {
			BPrivate::KMessage fwd(BPrivate::B_LAUNCH_JOB);
			fwd.AddString("name", name);
			if (fwd.SendTo(sessionPort, -1, kmsg.ReplyPort(),
					kmsg.ReplyToken()) >= B_OK)
				return;
		}
		// No session yet: tell the caller to come back rather than fail.
		BPrivate::KMessage reply(B_BUSY);
		kmsg.SendReply(&reply);
		return;
	}

	// mount_server attaches to the login's registrar roster; the unit
	// starts it, but only once that registrar has registered.
	if (strcmp(name, "mount_server") == 0 && !sRegistrarReady) {
		BPrivate::KMessage reply(B_BUSY);
		kmsg.SendReply(&reply);
		return;
	}

	char path[256];
	snprintf(path, sizeof(path), "/system/servers/%s", name);
	if (access(path, X_OK) != 0) {
		snprintf(path, sizeof(path), "/system/apps/%s", name);
		if (access(path, X_OK) != 0) {
			snprintf(path, sizeof(path), "/system/%s", name);
			if (access(path, X_OK) != 0) {
				fprintf(stderr, "janus: binary not found: %s\n", name);
				BPrivate::KMessage reply(B_ERROR);
				kmsg.SendReply(&reply);
				return;
			}
		}
	}

	int fds[2];
	if (pipe(fds) != 0) {
		perror("janus: pipe");
		BPrivate::KMessage reply(B_ERROR);
		kmsg.SendReply(&reply);
		return;
	}
	fcntl(fds[0], F_SETFD, FD_CLOEXEC);

	// mount_server runs as root from its own unit: tell it whose session it
	// serves. It is restarted for every login.
	uid_t sessionOwner = (uid_t)-1;
	sSessionLock.Lock();
	if (!sSession.greeter)
		sessionOwner = sSession.uid;
	sSessionLock.Unlock();

	pid_t pid = fork();
	if (pid < 0) {
		perror("janus: fork");
		close(fds[0]);
		close(fds[1]);
		BPrivate::KMessage reply(B_ERROR);
		kmsg.SendReply(&reply);
		return;
	}

	if (pid == 0) {
		close(fds[0]);

		// stdout/stderr stay inherited: a unit-launched server reaches
		// the journal, and everything else lands in janus.service's stream.

		char buf[32];
		snprintf(buf, sizeof(buf), "%d", fds[1]);
		setenv("JANUS_READY_FD", buf, 1);

		// A crash of a server janus restarts leaves a record, not a Terminal.
		if (strcmp(name, "mount_server") == 0) {
			snprintf(buf, sizeof(buf), "%d", (int)getpid());
			setenv("VOS_SUPERVISED", buf, 1);
			if (sessionOwner != (uid_t)-1) {
				snprintf(buf, sizeof(buf), "%u", (unsigned)sessionOwner);
				setenv("VOS_SESSION_UID", buf, 1);
			} else
				unsetenv("VOS_SESSION_UID");
		}

		setenv("XDG_SESSION_TYPE",    "vos",       1);
		setenv("XDG_DATA_DIRS",   "/system/data:/usr/local/share:/usr/share", 0);
		setenv("XDG_CONFIG_DIRS", "/system/settings:/etc/xdg",                0);

		execl(path, name, NULL);
		fprintf(stderr, "janus: execl(%s) failed: %s\n", path, strerror(errno));
		_exit(127);
	}

	close(fds[1]);

	sAppsLock.Lock();
	int app_idx = -1;
	for (int i = 0; i < sAppCount; i++) {
		if (sApps[i].pid == -1
				&& strcmp(sApps[i].signature, ks->signature) == 0) {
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
		sApps[app_idx].port = -1;
	}
	sAppsLock.Unlock();

	if (app_idx < 0) {
		fprintf(stderr, "janus: sApps[] full\n");
		close(fds[0]);
		BPrivate::KMessage reply(B_NO_MEMORY);
		kmsg.SendReply(&reply);
		return;
	}

	port_id replyPort  = kmsg.ReplyPort();
	int32   replyToken = kmsg.ReplyToken();

	for (int i = 0; i < JANUS_MAX_PENDING; i++) {
		if (!sPending[i].active) {
			sPending[i].active      = true;
			sPending[i].app_idx     = app_idx;
			sPending[i].pid         = pid;
			sPending[i].ready_fd    = fds[0];
			sPending[i].reply_port  = replyPort;
			sPending[i].reply_token = replyToken;
			sPending[i].deadline    = system_time() + kLaunchReadinessTimeoutUsec;
			printf("janus: launched %s pid=%d, awaiting readiness\n",
				name, (int)pid);
			return;
		}
	}

	fprintf(stderr, "janus: sPending[] full for %s, replying without port\n", name);
	close(fds[0]);
	BPrivate::KMessage reply(B_OK);
	reply.AddInt32("pid", (int32)pid);
	reply.SendTo(replyPort, replyToken);
}


static int
pam_auth_conv(int num, const struct pam_message** msg,
	struct pam_response** resp, void* data)
{
	const char* password = (const char*)data;
	if (num <= 0 || msg == NULL || resp == NULL)
		return PAM_CONV_ERR;

	struct pam_response* r = (struct pam_response*)calloc(num,
		sizeof(struct pam_response));
	if (r == NULL)
		return PAM_BUF_ERR;

	for (int i = 0; i < num; i++) {
		const char* answer = NULL;
		if (msg[i]->msg_style == PAM_PROMPT_ECHO_OFF)
			answer = (password != NULL) ? password : "";
		else if (msg[i]->msg_style == PAM_PROMPT_ECHO_ON)
			answer = "";
		if (answer == NULL)
			continue;
		r[i].resp = strdup(answer);
		if (r[i].resp == NULL) {
			for (int j = 0; j < i; j++)
				free(r[j].resp);
			free(r);
			return PAM_BUF_ERR;
		}
	}
	*resp = r;
	return PAM_SUCCESS;
}


static char      sAuthenticatedUser[64] = "";
static bigtime_t sAuthenticatedAt = 0;
static const bigtime_t kAuthWindowUsec = 30 * 1000000LL;


static bool
is_live_persona_allowed()
{
	struct stat st;
	if (stat("/etc/vos/live", &st) != 0)
		return false;
	if (stat("/var/lib/vos/first-boot-done", &st) == 0)
		return false;
	return true;
}


static bool
is_graphical_login_allowed(struct passwd* pw)
{
	if (pw == NULL)
		return false;
	if (pw->pw_uid == 0)
		return false;
	if (strcmp(pw->pw_name, "vos_login") == 0)
		return false;
	if (pw->pw_shell != NULL
			&& (strstr(pw->pw_shell, "nologin") != NULL
				|| strstr(pw->pw_shell, "/false") != NULL))
		return false;
	if (strcmp(pw->pw_name, "vos-live") == 0)
		return is_live_persona_allowed();
	if (pw->pw_uid < 1000)
		return false;
	return true;
}


// Credential verification only (pam_authenticate/pam_acct_mgmt); never
// opens a session.
static bool
verify_password(const char* username, const char* password)
{
	if (username == NULL || *username == '\0' || password == NULL)
		return false;
	if (!is_graphical_login_allowed(getpwnam(username))) {
		fprintf(stderr, "janus: graphical login refused for %s\n", username);
		return false;
	}

	struct pam_conv conv = { pam_auth_conv, (void*)password };
	pam_handle_t* h = NULL;
	int r = pam_start("vitruvian-auth", username, &conv, &h);
	if (r != PAM_SUCCESS)
		return false;

	// PAM_TTY must be a real device name (not ":0"), or pam_faillock keys
	// every failure across every seat into a single bucket.
	pam_set_item(h, PAM_RUSER, "vos_login");
	pam_set_item(h, PAM_RHOST, "");
	pam_set_item(h, PAM_TTY,   "tty1");

	r = pam_authenticate(h, 0);
	if (r == PAM_SUCCESS)
		r = pam_acct_mgmt(h, 0);
	bool ok = (r == PAM_SUCCESS);
	if (!ok)
		fprintf(stderr, "janus: PAM auth for %s: %s\n", username,
			pam_strerror(h, r));

	pam_end(h, r);
	return ok;
}


// Screen lock: janus is the auth broker; app_server shows only the unlock
// app. The automatic sleep lock skips autologin users; a manual one doesn't.

static bool		sScreenLocked = false;
static pid_t	sUnlockAppPid = -1;
static int32	sUnlockFailures = 0;
static bigtime_t	sUnlockLockedUntil = 0;
static const int32	kMaxUnlockFailures = 5;
static const bigtime_t	kUnlockLockoutUsec = 30 * 1000000LL;


static bool
user_is_autologin(const char* username)
{
	if (username == NULL || *username == '\0')
		return false;

	char autoName[64] = "";
	FILE* alf = fopen("/etc/vos/autologin", "r");
	if (alf != NULL) {
		if (fgets(autoName, sizeof(autoName), alf) != NULL) {
			size_t len = strlen(autoName);
			while (len > 0 && (autoName[len - 1] == '\n'
					|| autoName[len - 1] == '\r'
					|| autoName[len - 1] == ' '
					|| autoName[len - 1] == '\t'))
				autoName[--len] = '\0';
		}
		fclose(alf);
	}
	return autoName[0] != '\0' && strcmp(autoName, username) == 0;
}


static bool
user_has_usable_password(const char* username)
{
	if (username == NULL || *username == '\0')
		return false;

	// Live ISO persona has no password.
	if (strcmp(username, "vos-live") == 0)
		return false;

	struct spwd* sp = getspnam(username);
	const char* hash = NULL;
	if (sp != NULL && sp->sp_pwdp != NULL)
		hash = sp->sp_pwdp;
	else {
		struct passwd* pw = getpwnam(username);
		if (pw != NULL && pw->pw_passwd != NULL)
			hash = pw->pw_passwd;
	}

	if (hash == NULL || hash[0] == '\0')
		return false;
	// Locked, never-usable, or unset markers.
	if (hash[0] == '!' || hash[0] == '*')
		return false;
	if (strcmp(hash, "x") == 0)
		return false;
	return true;
}


static bool
send_to_app_server(int32 what, bigtime_t timeout, int32 unlockTeam = -1)
{
	sAppsLock.Lock();
	port_id port = -1;
	pid_t pid = -1;
	for (int i = 0; i < sAppCount; i++) {
		if (strcmp(sApps[i].signature,
				"application/x-vnd.vos-app_server") == 0
				&& sApps[i].port >= 0) {
			port_info info;
			if (get_port_info(sApps[i].port, &info) == B_OK) {
				port = sApps[i].port;
				pid = sApps[i].pid;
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
		return false;

	BMessenger app;
	if (pid > 0)
		BMessenger::Private(app).SetTo(pid, port, B_PREFERRED_TOKEN);
	else {
		port_info info;
		if (get_port_info(port, &info) == B_OK)
			BMessenger::Private(app).SetTo(info.team, port, B_PREFERRED_TOKEN);
		else
			return false;
	}

	BMessage msg(what);
	if (unlockTeam >= 0)
		msg.AddInt32("team", unlockTeam);
	BMessage reply;
	if (app.SendMessage(&msg, &reply, timeout, timeout) != B_OK)
		return false;
	return reply.what == B_REPLY || reply.what == B_OK;
}


static bool
launch_unlock_app()
{
	sSessionLock.Lock();
	char user[64];
	char home[PATH_MAX];
	uid_t uid = sSession.uid;
	gid_t gid = sSession.gid;
	bool greeter = sSession.greeter;
	strlcpy(user, sSession.user, sizeof(user));
	strlcpy(home, sSession.home, sizeof(home));
	sSessionLock.Unlock();

	if (greeter || uid == (uid_t)-1 || user[0] == '\0')
		return false;

	if (sUnlockAppPid > 0) {
		int status = 0;
		pid_t r = waitpid(sUnlockAppPid, &status, WNOHANG);
		if (r == 0)
			return true;
		sUnlockAppPid = -1;
	}

	// Resolve groups in the parent: NSS may block in a forked child of a
	// multithreaded process.
	int count = 32;
	gid_t* groups = (gid_t*)malloc(count * sizeof(gid_t));
	if (groups == NULL)
		return false;
	if (getgrouplist(user, gid, groups, &count) < 0) {
		gid_t* resized = (gid_t*)realloc(groups, count * sizeof(gid_t));
		if (resized != NULL) {
			groups = resized;
			if (getgrouplist(user, gid, groups, &count) < 0) {
				groups[0] = gid;
				count = 1;
			}
		} else {
			groups[0] = gid;
			count = 1;
		}
	}

	const char* path = "/system/servers/vitruvian-login";
	if (access(path, X_OK) != 0) {
		path = "/system/apps/vitruvian-login";
		if (access(path, X_OK) != 0) {
			free(groups);
			return false;
		}
	}

	pid_t pid = fork();
	if (pid < 0) {
		free(groups);
		return false;
	}
	if (pid == 0) {
		setenv("HOME", home[0] != '\0' ? home : "/", 1);
		setenv("USER", user, 1);
		setenv("LOGNAME", user, 1);
		if (setgroups(count, groups) != 0 || setgid(gid) != 0
				|| setuid(uid) != 0)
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
	printf("janus: unlock app pid=%d for %s\n", (int)pid, user);
	return true;
}


// Stop the locker when the lock didn't take: SIGTERM, short grace, SIGKILL,
// so a wedged process can't block janus.
static void
stop_unlock_app()
{
	sSessionLock.Lock();
	pid_t pid = sUnlockAppPid;
	sUnlockAppPid = -1;
	sSessionLock.Unlock();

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
notify_session_lock_watchers()
{
	port_id watchers = find_port("vos-polkit-agent:session-lock");
	if (watchers < 0)
		return;

	write_port(watchers, BPrivate::B_JANUS_SESSION_LOCKED, NULL, 0);
}


// logind is the seat authority, and its hints are what loginctl reports
// for the login's session. janus runs outside that session, so ask for
// it by the pid of the janus_session that opened it via pam_systemd.
static void
set_session_hint(sd_bus* bus, const char* path, const char* member, bool value)
{
	sd_bus_error error = SD_BUS_ERROR_NULL;
	int r = sd_bus_call_method(bus, "org.freedesktop.login1", path,
		"org.freedesktop.login1.Session", member, &error, NULL, "b",
		value ? 1 : 0);
	if (r < 0)
		fprintf(stderr, "janus: %s(%d): %s\n", member, (int)value,
			error.message != NULL ? error.message : strerror(-r));
	sd_bus_error_free(&error);
}


static void
report_session_hints(bool locked)
{
	sSessionLock.Lock();
	pid_t sessionPid = sSession.pid;
	sSessionLock.Unlock();
	if (sessionPid <= 0)
		return;

	sd_bus* bus = NULL;
	if (sd_bus_open_system(&bus) < 0)
		return;

	const char* path = NULL;
	sd_bus_error error = SD_BUS_ERROR_NULL;
	sd_bus_message* reply = NULL;
	int r = sd_bus_call_method(bus, "org.freedesktop.login1",
		"/org/freedesktop/login1", "org.freedesktop.login1.Manager",
		"GetSessionByPID", &error, &reply, "u", (uint32_t)sessionPid);
	if (r >= 0)
		sd_bus_message_read(reply, "o", &path);
	else
		fprintf(stderr, "janus: GetSessionByPID(%d): %s\n",
			(int)sessionPid,
			error.message != NULL ? error.message : strerror(-r));
	sd_bus_message_unref(reply);
	sd_bus_error_free(&error);

	if (path != NULL) {
		set_session_hint(bus, path, "SetLockedHint", locked);
		// A locked session takes no input: logind should treat it as
		// idle too, or an idle timeout cannot see it.
		set_session_hint(bus, path, "SetIdleHint", locked);
	}
	sd_bus_flush_close_unref(bus);
}


static void
handle_lock_session(BPrivate::KMessage& kmsg, uid_t sender_uid)
{
	sSessionLock.Lock();
	uid_t sessionUid = sSession.uid;
	bool greeter = sSession.greeter;
	char user[64];
	strlcpy(user, sSession.user, sizeof(user));
	sSessionLock.Unlock();

	bool allowed = sender_uid == 0 || sender_uid == sessionUid;
	if (!allowed || greeter || sessionUid == (uid_t)-1) {
		fprintf(stderr, "janus: B_JANUS_LOCK_SESSION rejected from uid=%u "
			"(session uid=%u greeter=%d)\n",
			(unsigned)sender_uid, (unsigned)sessionUid, (int)greeter);
		BPrivate::KMessage reply(B_NOT_ALLOWED);
		kmsg.SendReply(&reply);
		return;
	}

	// Sleep path sets "automatic"; Deskbar's manual lock does not.
	bool automatic = false;
	kmsg.FindBool("automatic", &automatic);

	if (!user_has_usable_password(user)) {
		fprintf(stderr, "janus: lock skipped — %s has no password\n", user);
		BPrivate::KMessage reply(B_NOT_ALLOWED);
		kmsg.SendReply(&reply);
		return;
	}

	// Autologin users may lock by hand; only the automatic sleep lock
	// backs off so a suspend does not strand them at a password prompt.
	if (automatic && user_is_autologin(user)) {
		fprintf(stderr, "janus: auto-lock skipped — %s is autologin\n",
			user);
		BPrivate::KMessage reply(B_NOT_ALLOWED);
		kmsg.SendReply(&reply);
		return;
	}

	// Launch the locker first so app_server can be told its team; any
	// app can claim kPasswordWindowFeel, so feel alone is not identity.
	if (!launch_unlock_app()) {
		fprintf(stderr, "janus: unlock app failed to launch\n");
		BPrivate::KMessage reply(B_ERROR);
		kmsg.SendReply(&reply);
		return;
	}

	if (!send_to_app_server(B_SESSION_LOCK, 2000000LL,
			(int32)sUnlockAppPid)) {
		fprintf(stderr, "janus: app_server lock failed\n");
		// The locker is already up; stop it or it sits over an
		// unlocked desktop.
		stop_unlock_app();
		BPrivate::KMessage reply(B_ERROR);
		kmsg.SendReply(&reply);
		return;
	}

	sScreenLocked = true;
	sUnlockFailures = 0;
	sUnlockLockedUntil = 0;
	notify_session_lock_watchers();
	report_session_hints(true);

	BPrivate::KMessage reply(B_OK);
	kmsg.SendReply(&reply);
}


static void
handle_unlock_auth(BPrivate::KMessage& kmsg, uid_t sender_uid)
{
	sSessionLock.Lock();
	uid_t sessionUid = sSession.uid;
	bool greeter = sSession.greeter;
	sSessionLock.Unlock();

	if (sender_uid != sessionUid || greeter || sessionUid == (uid_t)-1) {
		fprintf(stderr, "janus: B_JANUS_UNLOCK_AUTH rejected from uid=%u\n",
			(unsigned)sender_uid);
		BPrivate::KMessage reply(B_NOT_ALLOWED);
		kmsg.SendReply(&reply);
		return;
	}

	if (!sScreenLocked) {
		BPrivate::KMessage reply(B_NOT_ALLOWED);
		kmsg.SendReply(&reply);
		return;
	}

	bigtime_t now = system_time();
	if (sUnlockLockedUntil > now) {
		fprintf(stderr, "janus: unlock rate-limited\n");
		BPrivate::KMessage reply(B_PERMISSION_DENIED);
		kmsg.SendReply(&reply);
		return;
	}

	const char* user = NULL;
	const char* pass = NULL;
	if (kmsg.FindString("user", &user) != B_OK
			|| kmsg.FindString("password", &pass) != B_OK
			|| user == NULL || pass == NULL) {
		BPrivate::KMessage reply(B_BAD_VALUE);
		kmsg.SendReply(&reply);
		return;
	}

	// Unlock only accepts the session's own user.
	sSessionLock.Lock();
	char sessionUser[64];
	strlcpy(sessionUser, sSession.user, sizeof(sessionUser));
	sSessionLock.Unlock();
	if (strcmp(user, sessionUser) != 0) {
		explicit_bzero(const_cast<char*>(pass), strlen(pass));
		BPrivate::KMessage reply(B_PERMISSION_DENIED);
		kmsg.SendReply(&reply);
		return;
	}

	bool ok = verify_password(user, pass);
	explicit_bzero(const_cast<char*>(pass), strlen(pass));

	if (!ok) {
		sUnlockFailures++;
		if (sUnlockFailures >= kMaxUnlockFailures)
			sUnlockLockedUntil = system_time()
				+ kUnlockLockoutUsec * (sUnlockFailures - kMaxUnlockFailures + 1);
		fprintf(stderr, "janus: unlock auth failed for %s (failures=%d)\n",
			user, sUnlockFailures);
		BPrivate::KMessage reply(B_PERMISSION_DENIED);
		kmsg.SendReply(&reply);
		return;
	}

	sUnlockFailures = 0;
	sUnlockLockedUntil = 0;

	if (!send_to_app_server(B_SESSION_UNLOCK, 2000000LL)) {
		BPrivate::KMessage reply(B_ERROR);
		kmsg.SendReply(&reply);
		return;
	}

	sScreenLocked = false;
	report_session_hints(false);
	printf("janus: session unlocked for %s\n", user);

	BPrivate::KMessage reply(B_OK);
	kmsg.SendReply(&reply);
}


static void
handle_locker_died(BPrivate::KMessage& kmsg, uid_t sender_uid)
{
	sSessionLock.Lock();
	uid_t sessionUid = sSession.uid;
	sSessionLock.Unlock();

	// app_server (runs as the session user) or root may report this.
	if (sender_uid != sessionUid && sender_uid != 0)
		return;

	if (!sScreenLocked)
		return;

	fprintf(stderr, "janus: locker died while locked; relaunching\n");
	if (!launch_unlock_app())
		return;
	// New locker, new team: app_server must exempt only this one.
	send_to_app_server(B_SESSION_LOCK, 2000000LL, (int32)sUnlockAppPid);
}


// A relaunched app_server comes up unlocked; replay the lock so the
// display and janus's auth state agree again.
static void
handle_app_server_restarted(BPrivate::KMessage& kmsg, uid_t sender_uid)
{
	if (sender_uid != 0)
		return;

	if (!sScreenLocked)
		return;

	fprintf(stderr, "janus: app_server restarted while locked; re-locking\n");
	// The locker survives a server death; launch_unlock_app() only
	// relaunches it if it died too.
	if (launch_unlock_app())
		send_to_app_server(B_SESSION_LOCK, 2000000LL, (int32)sUnlockAppPid);
}


static void
copy_attributes(int srcFd, int dstFd)
{
	ssize_t listSize = flistxattr(srcFd, NULL, 0);
	if (listSize <= 0)
		return;

	char* names = (char*)malloc(listSize);
	if (names == NULL)
		return;

	listSize = flistxattr(srcFd, names, listSize);
	if (listSize <= 0) {
		free(names);
		return;
	}

	static const char kPrefix[] = "user.beos.";
	for (ssize_t i = 0; i < listSize; i += strlen(names + i) + 1) {
		const char* name = names + i;
		if (strncmp(name, kPrefix, sizeof(kPrefix) - 1) != 0)
			continue;

		ssize_t size = fgetxattr(srcFd, name, NULL, 0);
		if (size < 0)
			continue;

		char* value = (char*)malloc(size > 0 ? size : 1);
		if (value == NULL)
			continue;
		if (fgetxattr(srcFd, name, value, size) == size)
			fsetxattr(dstFd, name, value, size, 0);
		free(value);
	}

	free(names);
}


// Root creates these files inside a directory the user controls, so every
// step is relative to a descriptor and refuses symbolic links.
static int
open_dir_at(int parentFd, const char* name, uid_t uid, gid_t gid)
{
	if (mkdirat(parentFd, name, 0755) < 0 && errno != EEXIST)
		return -1;

	int fd = openat(parentFd, name,
		O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
	if (fd < 0)
		return -1;

	if (fchown(fd, uid, gid) < 0) { /* best effort */ }
	return fd;
}


static void
copy_settings_file(const char* srcPath, int dstDirFd, const char* fileName,
	uid_t uid, gid_t gid)
{
	int src = open(srcPath, O_RDONLY | O_CLOEXEC);
	if (src < 0)
		return;

	int dst = openat(dstDirFd, fileName,
		O_WRONLY | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0644);
	if (dst < 0) {
		close(src);
		return;
	}

	// A hard link to someone else's file must not be truncated.
	struct stat st;
	if (fstat(dst, &st) < 0 || !S_ISREG(st.st_mode) || st.st_nlink != 1
		|| ftruncate(dst, 0) < 0) {
		close(src);
		close(dst);
		return;
	}

	char buf[8192];
	ssize_t n;
	while ((n = read(src, buf, sizeof(buf))) > 0) {
		ssize_t off = 0;
		while (off < n) {
			ssize_t w = write(dst, buf + off, n - off);
			if (w < 0) { if (errno == EINTR) continue; goto done; }
			off += w;
		}
	}
done:
	copy_attributes(src, dst);
	close(src);
	if (fchown(dst, uid, gid) < 0) { /* best effort */ }
	close(dst);
}


static void
seed_user_settings_from_preauth(const char* userHome, uid_t uid, gid_t gid)
{
	if (userHome == NULL || userHome[0] == '\0')
		return;

	int homeFd = open(userHome,
		O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
	if (homeFd < 0)
		return;

	int configFd = open_dir_at(homeFd, "config", uid, gid);
	close(homeFd);
	if (configFd < 0)
		return;

	int settingsFd = open_dir_at(configFd, "settings", uid, gid);
	close(configFd);
	if (settingsFd < 0)
		return;

	static const char* kSrcDir = "/system/login/config/settings";

	static const struct {
		const char*	subDir;		// relative to settings/, "" for none
		const char*	name;
	} kFiles[] = {
		{ "",		"Locale settings" },
		{ "",		"Key_map" },
		{ "input",	"layout" },
		{ "input",	"xkb_layout" },
	};

	for (size_t i = 0; i < sizeof(kFiles) / sizeof(kFiles[0]); i++) {
		char src[PATH_MAX];
		int dirFd = settingsFd;

		if (kFiles[i].subDir[0] != '\0') {
			snprintf(src, sizeof(src), "%s/%s/%s", kSrcDir,
				kFiles[i].subDir, kFiles[i].name);
			dirFd = open_dir_at(settingsFd, kFiles[i].subDir, uid, gid);
			if (dirFd < 0)
				continue;
		} else
			snprintf(src, sizeof(src), "%s/%s", kSrcDir, kFiles[i].name);

		copy_settings_file(src, dirFd, kFiles[i].name, uid, gid);
		if (dirFd != settingsFd)
			close(dirFd);
	}

	close(settingsFd);
}


static void
jdbg(const char* fmt, ...)
{
	// janus.service's stderr is the journal; keep the monotonic stamp so
	// ordering against the servers' own lines stays visible.
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	fprintf(stderr, "[%ld.%03ld] ", (long)ts.tv_sec, ts.tv_nsec / 1000000);
	va_list ap;
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
	fflush(stderr);
}


static pid_t
fork_janus_session(const char* user, bool greeter)
{
	pid_t pid = fork();
	if (pid < 0) {
		fprintf(stderr, "janus: fork(janus_session) for %s: %s\n",
			user, strerror(errno));
		return -1;
	}
	if (pid == 0) {
		setenv("JANUS_SESSION_USER", user, 1);
		if (greeter)
			setenv("JANUS_SESSION_GREETER", "1", 1);
		else
			unsetenv("JANUS_SESSION_GREETER");
		// argv is repeated here only so janus_session has room to rewrite
		// its process title into /proc/<pid>/cmdline.
		execl("/system/servers/janus_session", "janus_session", user,
			greeter ? "greeter" : "session", NULL);
		fprintf(stderr, "janus: execl(janus_session) failed: %s\n",
			strerror(errno));
		_exit(127);
	}
	printf("janus: forked janus_session pid=%d for %s (greeter=%d)\n",
		(int)pid, user, (int)greeter);
	return pid;
}


static void
terminate_and_wait_session(pid_t pid)
{
	if (pid <= 0)
		return;

	kill(pid, SIGTERM);
	for (int wait_ms = 0; wait_ms < 5000; wait_ms += 20) {
		int status = 0;
		pid_t r = waitpid(pid, &status, WNOHANG);
		if (r == pid || (r < 0 && errno == ECHILD))
			return;
		usleep(20 * 1000);
	}
	fprintf(stderr, "janus: janus_session pid=%d slow to exit; SIGKILL\n",
		(int)pid);
	kill(pid, SIGKILL);
	waitpid(pid, NULL, 0);
}


// A dead login's ports must not survive into the next one's
// B_GET_LAUNCH_DATA answers.
static void
purge_session_apps()
{
	sAppsLock.Lock();
	int keep = 0;
	for (int i = 0; i < sAppCount; i++) {
		bool owned = false;
		for (int k = 0; kKnownServers[k].name != NULL; k++) {
			if (strcmp(sApps[i].name, kKnownServers[k].name) == 0) {
				owned = true;
				break;
			}
		}
		if (owned) {
			if (i != keep)
				sApps[keep] = sApps[i];
			keep++;
		}
	}
	sAppCount = keep;
	sAppsLock.Unlock();
}


struct SessionTransition {
	char user[64];
	bool greeter;
};

static volatile bool sTransitionActive = false;

static void*
session_transition_thread(void* arg)
{
	SessionTransition* t = (SessionTransition*)arg;

	sSessionLock.Lock();
	pid_t oldPid = sSession.pid;
	sSessionLock.Unlock();

	// Two janus_sessions alive at once would race libseat over the seat.
	terminate_and_wait_session(oldPid);
	purge_session_apps();

	pid_t newPid = fork_janus_session(t->user, t->greeter);

	sSessionLock.Lock();
	sSession.pid = newPid;
	strlcpy(sSession.user, t->user, sizeof(sSession.user));
	sSession.greeter = t->greeter;
	sSession.controlPort[0] = '\0';
	// The new login's registrar has not registered yet.
	sRegistrarReady = false;
	struct passwd* pw = getpwnam(t->user);
	if (pw != NULL) {
		strlcpy(sSession.home, pw->pw_dir, sizeof(sSession.home));
		sSession.uid = pw->pw_uid;
		sSession.gid = pw->pw_gid;
	}
	sSessionLock.Unlock();

	sGreeterMode = t->greeter;
	sTransitionActive = false;

	delete t;
	return NULL;
}


static void
spawn_session_transition(const char* user, bool greeter)
{
	SessionTransition* t = new SessionTransition();
	strlcpy(t->user, user, sizeof(t->user));
	t->greeter = greeter;

	sTransitionActive = true;
	pthread_t th;
	if (pthread_create(&th, NULL, session_transition_thread, t) != 0) {
		fprintf(stderr, "janus: session_transition_thread: %s\n", strerror(errno));
		sTransitionActive = false;
		delete t;
		return;
	}
	pthread_detach(th);
}


static volatile bool sShutdownInFlight = false;


static void*
logind_watch_thread(void* /*arg*/)
{
	sd_bus* bus = NULL;
	if (sd_bus_open_system(&bus) < 0)
		return NULL;

	sd_bus_match_signal(bus, NULL, "org.freedesktop.login1",
		"/org/freedesktop/login1", "org.freedesktop.login1.Manager",
		"PrepareForShutdown", NULL, NULL);

	while (sRunning) {
		sd_bus_message* m = NULL;
		int r = sd_bus_process(bus, &m);
		if (r < 0)
			break;
		if (m != NULL) {
			const char* member = sd_bus_message_get_member(m);
			int active = 0;
			if (member != NULL
					&& strcmp(member, "PrepareForShutdown") == 0
					&& sd_bus_message_read(m, "b", &active) >= 0
					&& active != 0) {
				sShutdownInFlight = true;
			}
			sd_bus_message_unref(m);
		}
		if (r == 0)
			sd_bus_wait(bus, UINT64_MAX);
	}
	sd_bus_unref(bus);
	return NULL;
}


static void
handle_switch_vt(BPrivate::KMessage& kmsg, uid_t sender_uid)
{
	int32 vt = 0;
	if (kmsg.FindInt32("vt", &vt) != B_OK || vt < 1 || vt > 63) {
		BPrivate::KMessage reply(B_BAD_VALUE);
		kmsg.SendReply(&reply);
		return;
	}

	sSessionLock.Lock();
	bool allowed = sender_uid == sSession.uid;
	char controlPort[64];
	strlcpy(controlPort, sSession.controlPort, sizeof(controlPort));
	sSessionLock.Unlock();

	if (!allowed) {
		fprintf(stderr, "janus: B_JANUS_SWITCH_VT rejected from uid=%u\n",
			(unsigned)sender_uid);
		BPrivate::KMessage reply(B_NOT_ALLOWED);
		kmsg.SendReply(&reply);
		return;
	}
	if (controlPort[0] == '\0') {
		BPrivate::KMessage reply(B_NO_INIT);
		kmsg.SendReply(&reply);
		return;
	}

	port_id port = find_port(controlPort);
	if (port < 0) {
		BPrivate::KMessage reply(B_NO_INIT);
		kmsg.SendReply(&reply);
		return;
	}

	jdbg("handle_switch_vt() relaying vt=%d to %s", (int)vt, controlPort);

	BPrivate::KMessage relay(BPrivate::B_JANUS_SWITCH_VT);
	relay.AddInt32("vt", vt);
	BPrivate::KMessage relayReply;
	status_t err = relay.SendTo(port, -1, &relayReply, 2000000LL, 2000000LL,
		getpid());

	BPrivate::KMessage reply(err == B_OK ? relayReply.What() : B_ERROR);
	kmsg.SendReply(&reply);
}


static bool
udev_is_joystick(const char* devPath)
{
	struct stat st;
	if (stat(devPath, &st) < 0 || !S_ISCHR(st.st_mode))
		return false;
	char file[PATH_MAX];
	snprintf(file, sizeof(file), "/run/udev/data/c%u:%u",
		major(st.st_rdev), minor(st.st_rdev));
	FILE* f = fopen(file, "re");
	if (f == NULL)
		return false;
	char line[512];
	bool joystick = false;
	while (fgets(line, sizeof(line), f) != NULL) {
		if (strcmp(line, "E:ID_INPUT_JOYSTICK=1\n") == 0) {
			joystick = true;
			break;
		}
	}
	fclose(f);
	return joystick;
}


// A hidraw node qualifies when udev tags it as a joystick, or when an
// input node of the same HID device is tagged.
static bool
hidraw_is_joystick(const char* path)
{
	if (udev_is_joystick(path))
		return true;

	char sysPath[PATH_MAX];
	snprintf(sysPath, sizeof(sysPath), "/sys/class/hidraw/%s/device/input",
		path + 5);
	DIR* dir = opendir(sysPath);
	if (dir == NULL)
		return false;
	bool joystick = false;
	struct dirent* entry;
	while (!joystick && (entry = readdir(dir)) != NULL) {
		if (strncmp(entry->d_name, "input", 5) != 0)
			continue;
		char inputPath[PATH_MAX];
		snprintf(inputPath, sizeof(inputPath), "%s/%s", sysPath,
			entry->d_name);
		DIR* inputDir = opendir(inputPath);
		if (inputDir == NULL)
			continue;
		struct dirent* node;
		while (!joystick && (node = readdir(inputDir)) != NULL) {
			if (strncmp(node->d_name, "event", 5) != 0)
				continue;
			char devPath[PATH_MAX];
			snprintf(devPath, sizeof(devPath), "/dev/input/%s", node->d_name);
			joystick = udev_is_joystick(devPath);
		}
		closedir(inputDir);
	}
	closedir(dir);
	return joystick;
}


// uinput goes to input_server only.
static bool
peer_is_input_server(pid_t pid)
{
	char link[64];
	snprintf(link, sizeof(link), "/proc/%d/exe", (int)pid);
	char exe[PATH_MAX];
	ssize_t length = readlink(link, exe, sizeof(exe) - 1);
	if (length <= 0)
		return false;
	exe[length] = '\0';
	return strcmp(exe, "/system/servers/input_server") == 0;
}


// Hands uinput (input_server only), joystick hidraw and joystick event
// nodes to the session user for clients that missed the uaccess ACL.
// Nothing else may pass.
static bool
input_device_path_allowed(const char* path, bool checkJoystick, pid_t peer)
{
	if (path == NULL)
		return false;

	if (strcmp(path, "/dev/uinput") == 0)
		return peer_is_input_server(peer);

	size_t len = strlen(path);
	if (strncmp(path, "/dev/hidraw", 11) == 0) {
		for (size_t i = 11; i < len; i++) {
			if (path[i] < '0' || path[i] > '9')
				return false;
		}
		return len > 11 && hidraw_is_joystick(path);
	}

	if (strncmp(path, "/dev/input/event", 16) != 0)
		return false;
	for (size_t i = 16; i < len; i++) {
		if (path[i] < '0' || path[i] > '9')
			return false;
	}
	if (len <= 16)
		return false;
	if (!checkJoystick)
		return true;

	// Only controllers, never arbitrary evdev nodes.
	int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0)
		return false;
	unsigned char bits[(KEY_MAX + 7) / 8];
	memset(bits, 0, sizeof(bits));
	bool joystick = false;
	if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(bits)), bits) >= 0) {
		joystick = (bits[BTN_JOYSTICK / 8] & (1 << (BTN_JOYSTICK % 8)))
			|| (bits[BTN_GAMEPAD / 8] & (1 << (BTN_GAMEPAD % 8)));
	}
	close(fd);
	return joystick;
}


static void
handle_input_open(int client)
{
	// A silent client must not stall the bridge.
	struct timeval timeout = { 2, 0 };
	setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));

	char request[PATH_MAX + 8];
	ssize_t size = read(client, request, sizeof(request) - 1);
	if (size <= 0)
		return;
	request[size] = '\0';

	if (strncmp(request, "OPEN ", 5) != 0)
		return;
	char* path = request + 5;
	char* newline = strchr(path, '\n');
	if (newline != NULL)
		*newline = '\0';

	struct ucred cred;
	socklen_t credSize = sizeof(cred);
	if (getsockopt(client, SOL_SOCKET, SO_PEERCRED, &cred, &credSize) < 0)
		return;

	bool allowed = false;
	sSessionLock.Lock();
	allowed = sSession.pid >= 0 && !sSession.greeter
		&& cred.uid == sSession.uid;
	sSessionLock.Unlock();
	if (!allowed) {
		jdbg("input open rejected: peer uid=%u", (unsigned)cred.uid);
		char deny = 'E';
		send(client, &deny, 1, MSG_NOSIGNAL);
		return;
	}

	if (!input_device_path_allowed(path, true, cred.pid)) {
		char deny = 'E';
		send(client, &deny, 1, MSG_NOSIGNAL);
		return;
	}

	int fd = open(path, O_RDWR | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0)
		fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0) {
		char deny = 'E';
		send(client, &deny, 1, MSG_NOSIGNAL);
		return;
	}

	char ok = 'K';
	struct iovec iov = { &ok, 1 };
	struct msghdr msg;
	memset(&msg, 0, sizeof(msg));
	msg.msg_iov = &iov;
	msg.msg_iovlen = 1;
	char control[CMSG_SPACE(sizeof(int))];
	memset(control, 0, sizeof(control));
	msg.msg_control = control;
	msg.msg_controllen = sizeof(control);
	struct cmsghdr* cmsg = CMSG_FIRSTHDR(&msg);
	cmsg->cmsg_level = SOL_SOCKET;
	cmsg->cmsg_type = SCM_RIGHTS;
	cmsg->cmsg_len = CMSG_LEN(sizeof(int));
	memcpy(CMSG_DATA(cmsg), &fd, sizeof(int));

	if (sendmsg(client, &msg, MSG_NOSIGNAL) < 0)
		jdbg("input open: sendmsg failed: %s", strerror(errno));
	close(fd);
}


static void*
input_device_socket_thread(void*)
{
	// /run/vos is root-only, clients need a traversable directory.
	const char* socketPath = "/run/vos-input/janus.sock";
	mkdir("/run/vos-input", 0755);

	int server = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (server < 0)
		return NULL;

	struct sockaddr_un address;
	memset(&address, 0, sizeof(address));
	address.sun_family = AF_UNIX;
	strlcpy(address.sun_path, socketPath, sizeof(address.sun_path));
	unlink(socketPath);

	if (bind(server, (struct sockaddr*)&address, sizeof(address)) < 0
		|| listen(server, 8) < 0) {
		fprintf(stderr, "janus: input socket %s: %s\n", socketPath,
			strerror(errno));
		close(server);
		return NULL;
	}

	// Access is checked with SO_PEERCRED, not the mode.
	chmod(socketPath, 0666);
	jdbg("input device socket at %s", socketPath);

	while (sRunning) {
		struct pollfd pollFd = { server, POLLIN, 0 };
		int ready = poll(&pollFd, 1, 500);
		if (ready <= 0)
			continue;

		int client = accept4(server, NULL, NULL, SOCK_CLOEXEC);
		if (client < 0)
			continue;
		handle_input_open(client);
		close(client);
	}

	close(server);
	unlink(socketPath);
	return NULL;
}


static void
handle_logout(BPrivate::KMessage& kmsg, uid_t sender_uid)
{
	sSessionLock.Lock();
	uid_t sessionUid = sSession.uid;
	bool  greeter    = sSession.greeter;
	sSessionLock.Unlock();

	jdbg("handle_logout() ENTER sender_uid=%u session_uid=%u shutdownInFlight=%d",
		(unsigned)sender_uid, (unsigned)sessionUid, (int)sShutdownInFlight);
	printf("janus: B_JANUS_LOGOUT received from uid=%u (session uid=%u)\n",
		(unsigned)sender_uid, (unsigned)sessionUid);

	if (greeter || sessionUid == (uid_t)-1 || sender_uid != sessionUid) {
		fprintf(stderr, "janus: B_JANUS_LOGOUT rejected sender_uid=%u "
			"(session uid=%u)\n",
			(unsigned)sender_uid, (unsigned)sessionUid);
		BPrivate::KMessage reply(B_NOT_ALLOWED);
		kmsg.SendReply(&reply);
		return;
	}

	if (sShutdownInFlight) {
		fprintf(stderr, "janus: B_JANUS_LOGOUT ignored (shutdown in flight)\n");
		BPrivate::KMessage reply(B_BUSY);
		kmsg.SendReply(&reply);
		return;
	}

	printf("janus: LOGOUT — tearing down session for uid=%u\n",
		(unsigned)sessionUid);

	BPrivate::KMessage reply(B_OK);
	kmsg.SendReply(&reply);

	spawn_session_transition("vos_login", true);
}


static void
handle_login_ok(BPrivate::KMessage& kmsg, uid_t sender_uid)
{
	struct passwd* vl = getpwnam("vos_login");
	uid_t allowed = (vl != NULL) ? vl->pw_uid : (uid_t)-1;
	if (allowed == (uid_t)-1 || sender_uid != allowed) {
		fprintf(stderr, "janus: B_JANUS_LOGIN_OK rejected from uid=%u "
			"(expected vos_login=%u)\n",
			(unsigned)sender_uid, (unsigned)allowed);
		BPrivate::KMessage reply(B_NOT_ALLOWED);
		kmsg.SendReply(&reply);
		return;
	}

	const char* user = NULL;
	if (kmsg.FindString("user", &user) != B_OK || user == NULL) {
		BPrivate::KMessage reply(B_BAD_VALUE);
		kmsg.SendReply(&reply);
		return;
	}

	const char* mode = NULL;
	bool livePath = kmsg.FindString("mode", &mode) == B_OK
		&& mode != NULL && strcmp(mode, "live") == 0
		&& strcmp(user, "vos-live") == 0;

	if (livePath) {
		if (!is_live_persona_allowed()) {
			fprintf(stderr, "janus: live LOGIN_OK refused — persona "
				"not enabled on this root\n");
			BPrivate::KMessage reply(B_NOT_ALLOWED);
			kmsg.SendReply(&reply);
			return;
		}
	} else {
		bigtime_t now = system_time();
		if (sAuthenticatedUser[0] == '\0'
				|| strcmp(sAuthenticatedUser, user) != 0
				|| (now - sAuthenticatedAt) > kAuthWindowUsec) {
			fprintf(stderr, "janus: LOGIN_OK for %s without matching "
				"AUTH\n", user);
			sAuthenticatedUser[0] = '\0';
			sAuthenticatedAt = 0;
			BPrivate::KMessage reply(B_NOT_ALLOWED);
			kmsg.SendReply(&reply);
			return;
		}
		sAuthenticatedUser[0] = '\0';
		sAuthenticatedAt = 0;
	}

	struct passwd* pw = getpwnam(user);
	if (pw == NULL) {
		fprintf(stderr, "janus: LOGIN_OK for unknown user %s\n", user);
		BPrivate::KMessage reply(B_NAME_NOT_FOUND);
		kmsg.SendReply(&reply);
		return;
	}
	if (!is_graphical_login_allowed(pw)) {
		fprintf(stderr, "janus: LOGIN_OK refused for %s (root/system)\n", user);
		BPrivate::KMessage reply(B_NOT_ALLOWED);
		kmsg.SendReply(&reply);
		return;
	}

	printf("janus: LOGIN_OK — switching session to %s (uid=%u)\n",
		user, (unsigned)pw->pw_uid);

	BPrivate::KMessage reply(B_OK);
	kmsg.SendReply(&reply);

	seed_user_settings_from_preauth(pw->pw_dir, pw->pw_uid, pw->pw_gid);

	spawn_session_transition(user, false);
}


static void
handle_auth_request(BPrivate::KMessage& kmsg, uid_t sender_uid)
{
	struct passwd* vl = getpwnam("vos_login");
	uid_t allowed = (vl != NULL) ? vl->pw_uid : (uid_t)-1;
	if (allowed == (uid_t)-1 || sender_uid != allowed) {
		fprintf(stderr, "janus: B_JANUS_AUTH_REQUEST rejected from uid=%u "
			"(expected vos_login=%u)\n",
			(unsigned)sender_uid, (unsigned)allowed);
		BPrivate::KMessage reply(B_NOT_ALLOWED);
		kmsg.SendReply(&reply);
		return;
	}

	const char* user = NULL;
	const char* pass = NULL;
	if (kmsg.FindString("user", &user) != B_OK
			|| kmsg.FindString("password", &pass) != B_OK
			|| user == NULL || pass == NULL) {
		BPrivate::KMessage reply(B_BAD_VALUE);
		kmsg.SendReply(&reply);
		return;
	}

	bool ok = verify_password(user, pass);

	explicit_bzero(const_cast<char*>(pass), strlen(pass));

	if (!ok) {
		sAuthenticatedUser[0] = '\0';
		sAuthenticatedAt = 0;
		BPrivate::KMessage reply(B_PERMISSION_DENIED);
		kmsg.SendReply(&reply);
		return;
	}

	strncpy(sAuthenticatedUser, user, sizeof(sAuthenticatedUser) - 1);
	sAuthenticatedUser[sizeof(sAuthenticatedUser) - 1] = '\0';
	sAuthenticatedAt = system_time();

	BPrivate::KMessage reply(B_OK);
	reply.AddString("user", user);
	kmsg.SendReply(&reply);
}


static void
check_pending_launches()
{
	for (int i = 0; i < JANUS_MAX_PENDING; i++) {
		if (!sPending[i].active)
			continue;

		struct pollfd pfd;
		pfd.fd      = sPending[i].ready_fd;
		pfd.events  = POLLIN;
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
			int idx = sPending[i].app_idx;
			fprintf(stderr, "janus: readiness timeout for %s\n",
				sApps[idx].name);
			resolved = true;
		}

		if (!resolved)
			continue;

		close(sPending[i].ready_fd);
		int idx = sPending[i].app_idx;

		if (port >= 0) {
			sAppsLock.Lock();
			bool stale = sApps[idx].pid != sPending[i].pid;
			if (!stale)
				sApps[idx].port = port;
			sAppsLock.Unlock();
			if (stale)
				port = -1;
		}

		if (port >= 0) {

			printf("janus: %s ready, pid=%d port=%d\n",
				sApps[idx].name, (int)sApps[idx].pid, (int)port);

	// Truncation only makes open() fail below.
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wformat-truncation"
#endif
			char pidpath[128];
			snprintf(pidpath, sizeof(pidpath), "%s/%s.pid",
				runtime_dir(), sApps[idx].name);
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif
			FILE* f = fopen(pidpath, "w");
			if (f != NULL) {
				fprintf(f, "%d\n", (int)sApps[idx].pid);
				fclose(f);
			} else {
				fprintf(stderr, "janus: could not write %s: %s\n",
					pidpath, strerror(errno));
			}
		}

		BPrivate::KMessage reply(port >= 0 ? B_OK : B_ERROR);
		if (port >= 0)
			reply.AddInt32("pid", (int32)sApps[idx].pid);
		reply.SendTo(sPending[i].reply_port, sPending[i].reply_token);

		sPending[i].active = false;
	}
}


static int32
launch_daemon_thread(void* /*data*/)
{
	while (sRunning) {
		port_message_info mi = {};
		status_t infoRc = get_port_message_info_etc(sLaunchPort, &mi,
			B_RELATIVE_TIMEOUT, 50000);

		if (infoRc == B_TIMED_OUT || infoRc == B_INTERRUPTED) {
			check_pending_launches();
			continue;
		}
		if (infoRc < B_OK)
			break;

		ssize_t bufSize = (ssize_t)mi.size;
		int32 code = 0;
		void* buf = (bufSize > 0) ? malloc(bufSize) : NULL;

		ssize_t r = read_port(sLaunchPort, &code, buf,
			bufSize > 0 ? bufSize : 0);
		if (r < B_OK) {
			free(buf);
			check_pending_launches();
			continue;
		}

		if (code == 'KMSG') {
			BPrivate::KMessage kmsg;
			if (bufSize > 0)
				kmsg.SetTo((const void*)buf, bufSize);
			if (kmsg.What() == BPrivate::B_LAUNCH_JOB) {
				if (!sShuttingDown)
					handle_launch_job(kmsg, mi.sender);
			} else if (kmsg.What() == BPrivate::B_JANUS_AUTH_REQUEST) {
				if (!sShuttingDown)
					handle_auth_request(kmsg, mi.sender);
			} else if (kmsg.What() == BPrivate::B_JANUS_LOGIN_OK) {
				if (!sShuttingDown)
					handle_login_ok(kmsg, mi.sender);
			} else if (kmsg.What() == BPrivate::B_JANUS_SWITCH_VT) {
				if (!sShuttingDown)
					handle_switch_vt(kmsg, mi.sender);
			} else if (kmsg.What() == BPrivate::B_JANUS_LOGOUT) {
				jdbg("MSG B_JANUS_LOGOUT received (shuttingDown=%d)",
					(int)sShuttingDown);
				if (!sShuttingDown)
					handle_logout(kmsg, mi.sender);
			} else if (kmsg.What() == BPrivate::B_JANUS_LOCK_SESSION) {
				if (!sShuttingDown)
					handle_lock_session(kmsg, mi.sender);
			} else if (kmsg.What() == BPrivate::B_JANUS_UNLOCK_AUTH) {
				if (!sShuttingDown)
					handle_unlock_auth(kmsg, mi.sender);
			} else if (kmsg.What() == BPrivate::B_JANUS_LOCKER_DIED) {
				handle_locker_died(kmsg, mi.sender);
			} else if (kmsg.What() == BPrivate::B_JANUS_APP_SERVER_RESTARTED) {
				handle_app_server_restarted(kmsg, mi.sender);
			} else if (kmsg.What() == BPrivate::B_JANUS_SESSION_HELLO) {
				handle_session_hello(kmsg, mi.sender_team);
			} else if (kmsg.What() == BPrivate::B_JANUS_REGISTER_APP) {
				handle_register_app(kmsg, mi.sender);
			} else if (kmsg.What() == BPrivate::B_JANUS_UNREGISTER_APP) {
				handle_unregister_app(kmsg, mi.sender);
			}
		} else {
			BMessage* msg = new BMessage();
			BMemoryIO flat(buf, bufSize > 0 ? (size_t)bufSize : 0);
			if (bufSize > 0 && msg->Unflatten(&flat) == B_OK) {
				switch (msg->what) {
					case BPrivate::B_GET_LAUNCH_DATA:
						handle_get_launch_data(msg);
						break;
					case BPrivate::B_REG_SHUTDOWN_FINISHED: {
						if (!sender_may_control_session(mi.sender)) {
							fprintf(stderr, "janus: shutdown request rejected "
								"from uid=%u\n", (unsigned)mi.sender);
							break;
						}
						bool reboot = false;
						msg->FindBool("reboot", &reboot);
						jdbg("MSG B_REG_SHUTDOWN_FINISHED received reboot=%d",
							(int)reboot);
						delete msg;
						msg = NULL;
						free(buf);
						buf = NULL;
						janus_handle_shutdown(reboot);
						break;
					}
					default:
						if (msg->IsSourceWaiting()) {
							BMessage reply(B_NOT_SUPPORTED);
							msg->SendReply(&reply);
						}
						break;
				}
			}
			delete msg;
		}

		free(buf);

		check_pending_launches();
	}
	return 0;
}


static bool
init_launch_daemon_port()
{
	sLaunchPort = create_port(50, B_LAUNCH_DAEMON_PORT_NAME);
	if (sLaunchPort < 0) {
		fprintf(stderr, "janus: failed to create launch daemon port: %s\n",
			strerror(errno));
		return false;
	}
	_kern_port_set_visible(sLaunchPort, 1);

	thread_id t = spawn_thread(launch_daemon_thread, "janus:launch_daemon",
		B_NORMAL_PRIORITY, NULL);
	if (t < 0) {
		fprintf(stderr, "janus: failed to spawn launch daemon thread\n");
		delete_port(sLaunchPort);
		sLaunchPort = -1;
		return false;
	}

	resume_thread(t);
	printf("janus: launch daemon port created (port=%d)\n", (int)sLaunchPort);
	return true;
}


// mount_server attaches to the login's registrar roster, so it is brought up
// again whenever a registrar registers: a survivor of the last login holds a
// dead roster, and one that died with the session leaves the unit marked
// active. The unit owns it, restart it through systemd: a clean SIGTERM exit
// would not trigger Restart=on-failure.
static void
drop_stale_mount_server()
{
	pid_t pid = fork();
	if (pid == 0) {
		execlp("systemctl", "systemctl", "restart", "--no-block",
			"mount_server.service", (char*)NULL);
		fprintf(stderr, "janus: execl(systemctl) for mount_server "
			"restart: %s\n", strerror(errno));
		_exit(127);
	}
	if (pid < 0)
		fprintf(stderr, "janus: fork for mount_server restart: %s\n",
			strerror(errno));
}


// Burst limit shared by the units janus supervises: five restarts in 30 s,
// the wait before each doubling up to 8 s.
static const RestartPolicy kSupervisedPolicy = { 5, 30 * 1000000LL,
	8 * 1000000LL };

struct RestartState {
	bigtime_t windowStart;
	int       attempts;
	bigtime_t due;
};

static RestartState sMountRestart;
static RestartState sGreeterRestart;


// Charges one restart against the policy; false once the budget is spent.
static bool
schedule_supervised_restart(RestartState& state, const char* what)
{
	bigtime_t now = system_time();
	if (restart_window_expired(now, state.windowStart,
			kSupervisedPolicy.windowUsec)) {
		state.windowStart = now;
		state.attempts = 0;
	}
	if (!restart_within_budget(state.attempts, &kSupervisedPolicy)) {
		fprintf(stderr, "janus: %s keeps dying; not restarting it again "
			"for now\n", what);
		return false;
	}
	state.attempts++;
	bigtime_t delay = restart_delay_usec(state.attempts,
		kSupervisedPolicy.maxDelayUsec);
	state.due = now + delay;
	fprintf(stderr, "janus: %s died; restart %d/%d in %" B_PRId64 " s\n", what,
		state.attempts, kSupervisedPolicy.budget, delay / 1000000);
	return true;
}


static void
sig_handler(int /*sig*/)
{
	sRunning = false;
}


static void
daemon_loop()
{
	uint64_t watchdogUsec = 0;
	if (sd_watchdog_enabled(0, &watchdogUsec) <= 0)
		watchdogUsec = 0;
	bigtime_t lastPing = 0;

	while (sRunning) {
		usleep(200 * 1000);

		if (watchdogUsec != 0
				&& system_time() - lastPing >= (bigtime_t)watchdogUsec / 2) {
			sd_notify(0, "WATCHDOG=1");
			lastPing = system_time();
		}

		if (!sShuttingDown && sMountRestart.due != 0
				&& system_time() >= sMountRestart.due) {
			sMountRestart.due = 0;
			if (!mount_server_running())
				drop_stale_mount_server();
		}
		if (!sShuttingDown && sGreeterRestart.due != 0
				&& system_time() >= sGreeterRestart.due) {
			sGreeterRestart.due = 0;
			if (!sTransitionActive)
				spawn_session_transition("vos_login", true);
		}

		pid_t reaped;
		int status = 0;
		while (!sShuttingDown
				&& (reaped = waitpid(-1, &status, WNOHANG)) > 0) {
			bool mountServer = app_is_mount_server(reaped);
			invalidate_app_by_pid(reaped);

			// SIGTERM is systemd stopping the unit, not a crash.
			bool stopped = WIFSIGNALED(status) && WTERMSIG(status) == SIGTERM;
			if (mountServer && !stopped && exit_warrants_restart(status)) {
				schedule_supervised_restart(sMountRestart, "mount_server");
				continue;
			}

			// A user session that ended on its own (its window server
			// went away) returns to the greeter.
			if (sTransitionActive)
				continue;
			sSessionLock.Lock();
			bool isSession = reaped == sSession.pid;
			bool greeter = sSession.greeter;
			sSessionLock.Unlock();
			if (isSession && !greeter) {
				fprintf(stderr, "janus: session pid=%d ended; "
					"returning to greeter\n", (int)reaped);
				spawn_session_transition("vos_login", true);
			} else if (isSession && exit_warrants_restart(status)) {
				// A greeter that died leaves the seat without a login
				// screen.
				schedule_supervised_restart(sGreeterRestart, "greeter");
			}
		}
	}
}


static void
janus_handle_shutdown(bool reboot)
{
	jdbg("janus_handle_shutdown() ENTER reboot=%d", reboot);
	fprintf(stderr, "janus: shutdown handover received, reboot=%d\n", reboot);

	int shutdownMarkerFd = open("/run/vos/shutting-down",
		O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
	if (shutdownMarkerFd >= 0)
		close(shutdownMarkerFd);

	// Set BEFORE _kern_shutdown so the poll-loop reaper doesn't steal the
	// systemctl child's waitpid status.
	sShuttingDown = true;

	sSessionLock.Lock();
	pid_t currentPid = sSession.pid;
	sSession.pid = -1;
	sSessionLock.Unlock();
	terminate_and_wait_session(currentPid);

	sync();

	status_t status = _kern_shutdown(reboot);
	if (status != B_OK) {
		fprintf(stderr, "janus: _kern_shutdown failed (0x%x); "
			"returning to main loop so systemd can retry\n", status);
		unlink("/run/vos/shutting-down");
		sShuttingDown = false;
		return;
	}
}


int
main(int argc, char** argv)
{
	setvbuf(stdout, NULL, _IONBF, 0);
	setvbuf(stderr, NULL, _IONBF, 0);


	signal(SIGTERM, sig_handler);
	signal(SIGINT,  sig_handler);
	signal(SIGCHLD, SIG_DFL);

	runtime_dir();

	if (access("/var/lib/vos/greeter-enabled", F_OK) == 0)
		sGreeterMode = true;

	char initialUser[64] = "";
	bool initialGreeter = sGreeterMode;
	bool haveIdentity = resolve_initial_identity(initialUser,
		sizeof(initialUser), &initialGreeter);
	if (!haveIdentity) {
		fprintf(stderr, "janus: initial login identity not resolved "
			"(user-mode: getpwuid failed; system-mode: check "
			"VOS_DEFAULT_USER)\n");
	}
	sGreeterMode = initialGreeter;

	if (!init_launch_daemon_port())
		return 1;

	{
		pthread_t th;
		if (pthread_create(&th, NULL, logind_watch_thread, NULL) == 0)
			pthread_detach(th);
		else
			fprintf(stderr, "janus: logind_watch_thread: %s\n",
				strerror(errno));
	}

	// Only the root janus can open these nodes.
	if (sSystemMode) {
		pthread_t th;
		if (pthread_create(&th, NULL, input_device_socket_thread, NULL) == 0)
			pthread_detach(th);
		else
			fprintf(stderr, "janus: input_device_socket_thread: %s\n",
				strerror(errno));
	}

	sd_notify(0, "READY=1");

	// mount_server starts from its own unit once the login's registrar
	// registers (see handle_register_app).

	if (sSystemMode && haveIdentity) {
		// A janus restarted during a reboot must not flash the greeter.
		if (access("/run/vos/shutting-down", F_OK) == 0) {
			jdbg("startup: shutdown in progress — NOT spawning session chain");
			fprintf(stderr, "janus: shutdown in progress; not spawning session\n");
		} else {
			printf("janus: spawning initial janus_session for %s "
				"(greeter=%d)\n", initialUser, (int)initialGreeter);
			spawn_session_transition(initialUser, initialGreeter);
		}
	} else if (!sSystemMode && haveIdentity) {
		spawn_session_transition(initialUser, false);
	}

	daemon_loop();

	sRunning = false;

	sSessionLock.Lock();
	pid_t currentPid = sSession.pid;
	sSession.pid = -1;
	sSessionLock.Unlock();
	terminate_and_wait_session(currentPid);

	if (sLaunchPort >= 0) {
		delete_port(sLaunchPort);
		sLaunchPort = -1;
	}
	return 0;
}
