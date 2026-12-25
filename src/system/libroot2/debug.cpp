/*
 * Copyright 2026, Dario Casalinuovo
 * Distributed under the terms of the LGPL License.
 */

#include <debugger.h>
#include <OS.h>

#include <DebuggerPrivate.h>

#include <cxxabi.h>
#include <errno.h>
#include <execinfo.h>
#include <fcntl.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>


bool _rtDebugFlag = true;

#ifndef PR_SET_PTRACER
#	define PR_SET_PTRACER 0x59616d61
#endif
#ifndef PR_SET_PTRACER_ANY
#	define PR_SET_PTRACER_ANY (-1UL)
#endif

extern "C" char* program_invocation_short_name;

static bool sGUIApp = false;


void
__set_gui_app(bool gui)
{
	sGUIApp = gui;
}


namespace BKernelPrivate {


#ifdef HAVE_LIBBACKTRACE
#include <backtrace.h>
static struct backtrace_state* sBacktraceState = NULL;
#endif


static void
PrintStackTrace()
{
#ifdef HAVE_LIBBACKTRACE
	if (sBacktraceState == NULL) {
		sBacktraceState = backtrace_create_state(NULL, 1, NULL, NULL);
	}

	if (sBacktraceState) {
		fprintf(stderr, "Stack trace:\n");
		int frame = 0;
		backtrace_full(sBacktraceState, 1,
			[](void* data, uintptr_t pc, const char* filename,
			   int lineno, const char* function) -> int {
				int* f = (int*)data;
				if (function) {
					int status;
					char* demangled = abi::__cxa_demangle(function, NULL, NULL, &status);
					fprintf(stderr, "  #%d  %s", (*f)++,
						demangled ? demangled : function);
					free(demangled);
					if (filename)
						fprintf(stderr, " at %s:%d", filename, lineno);
					fprintf(stderr, "\n");
				} else {
					fprintf(stderr, "  #%d  0x%lx\n", (*f)++, (unsigned long)pc);
				}
				return 0;
			},
			NULL, &frame);
		return;
	}
#endif

	fprintf(stderr, "WARNING: Fallback to glibc backtrace!");

	void* buffer[64];
	int nframes = backtrace(buffer, 64);
	char** symbols = backtrace_symbols(buffer, nframes);

	fprintf(stderr, "Stack trace:\n");
	for (int i = 1; i < nframes; i++) {
		if (symbols) {
			char* sym = symbols[i];
			char* begin = strchr(sym, '(');
			char* end = begin ? strchr(begin, '+') : NULL;

			if (begin && end) {
				*end = '\0';
				int status;
				char* demangled = abi::__cxa_demangle(begin + 1, NULL, NULL, &status);
				if (demangled) {
					*end = '+';
					fprintf(stderr, "  #%d  %s\n", i - 1, demangled);
					free(demangled);
					continue;
				}
				*end = '+';
			}
			fprintf(stderr, "  #%d  %s\n", i - 1, sym);
		} else {
			fprintf(stderr, "  #%d  %p\n", i - 1, buffer[i]);
		}
	}

	free(symbols);
}


// Terminal runs its command without a PATH search.
static bool
FindInPath(const char* tool, char* candidate, size_t size)
{
	const char* path = getenv("PATH");
	if (path == NULL)
		path = "/usr/bin:/bin";

	size_t toolLength = strlen(tool);
	while (*path != '\0') {
		const char* end = strchr(path, ':');
		size_t length = end != NULL ? (size_t)(end - path) : strlen(path);
		if (length > 0 && length + toolLength + 2 <= size) {
			memcpy(candidate, path, length);
			candidate[length] = '/';
			memcpy(candidate + length + 1, tool, toolLength + 1);
			if (access(candidate, X_OK) == 0)
				return true;
		}
		if (end == NULL)
			break;
		path = end + 1;
	}
	return false;
}


// Creates the directory the crash records go to: the user's log directory,
// or /run/vos/crashes for root and for processes without a home.
static bool
CrashDirectory(char* dir, size_t size)
{
	if (geteuid() == 0) {
		mkdir("/run/vos", 0755);
		snprintf(dir, size, "/run/vos/crashes");
		mkdir(dir, 0755);
		return true;
	}

	const char* home = getenv("HOME");
	if (home == NULL || *home == '\0')
		return false;

	snprintf(dir, size, "%s/config", home);
	mkdir(dir, 0755);
	snprintf(dir, size, "%s/config/logs", home);
	mkdir(dir, 0755);
	snprintf(dir, size, "%s/config/logs/crashes", home);
	mkdir(dir, 0755);
	return true;
}


// A supervisor starts its servers with their own pid in VOS_SUPERVISED: such
// a process restarts through the supervisor and never opens a Terminal. The
// pid check keeps the variable from meaning anything to the programs the
// server starts.
static bool
IsSupervised()
{
	const char* value = getenv("VOS_SUPERVISED");
	return value != NULL && atoi(value) == (int)getpid();
}


// Saves the trace for the crash report; the supervisor restarts us. Leaves
// the path of the record in path, empty when it could not be written.
static void
WriteCrashRecord(const char* message, char* path, size_t pathSize)
{
	path[0] = '\0';
	const char* name = program_invocation_short_name;
	if (name == NULL || *name == '\0')
		name = "app";

	char dir[3072];
	if (!CrashDirectory(dir, sizeof(dir)))
		return;
	const int pid = (int)getpid();
	char file[4096];
	snprintf(file, sizeof(file), "%s/%s-%d.txt", dir, name, pid);
	if (strlen(file) >= pathSize)
		return;

	// The atfork handlers could deadlock in a crashed process.
	pid_t child = syscall(SYS_clone, SIGCHLD, 0, NULL, NULL, 0);
	if (child < 0)
		return;
	if (child > 0) {
		int status;
		while (waitpid(child, &status, 0) < 0 && errno == EINTR)
			;
		if (WIFEXITED(status) && WEXITSTATUS(status) == 0)
			strcpy(path, file);
		return;
	}

	int fd = open(file, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0)
		_exit(1);
	char header[512];
	int length = snprintf(header, sizeof(header), "%s (pid %d) crashed: %s\n",
		name, pid, message != NULL ? message : "unknown");
	if (length > 0) {
		ssize_t written = write(fd, header, length);
		(void)written;
	}
	dup2(fd, STDERR_FILENO);
	close(fd);
	BKernelPrivate::PrintStackTrace();
	fflush(stderr);
	_exit(0);
}


// Opens a Terminal showing gdb attached to us, or a saved trace when gdb is
// missing. Only fork/exec/open/write here.
static void
OpenTerminal(bool restartsOnClose = false, const char* record = NULL)
{
	const char* name = program_invocation_short_name;
	if (name == NULL || *name == '\0')
		name = "app";

	char pidString[16];
	snprintf(pidString, sizeof(pidString), "%d", getpid());
	char title[256];
	snprintf(title, sizeof(title), "%s crashed", name);

	prctl(PR_SET_PTRACER, PR_SET_PTRACER_ANY, 0, 0, 0);

	char banner[300];
	snprintf(banner, sizeof(banner), "echo %s crashed. It restarts when you "
		"close this window.\\n\\n", name);

	char showRecord[4200];
	showRecord[0] = '\0';
	if (record != NULL && *record != '\0')
		snprintf(showRecord, sizeof(showRecord), "shell cat '%s'", record);

	char gdbPath[4096];
	char lessPath[4096];
	bool gdb = FindInPath("gdb", gdbPath, sizeof(gdbPath));
	char file[4096];
	file[0] = '\0';
	if (!gdb) {
		char dir[3072];
		if (!CrashDirectory(dir, sizeof(dir))
			|| !FindInPath("less", lessPath, sizeof(lessPath))) {
			return;
		}
		snprintf(file, sizeof(file), "%s/%s-%s.txt", dir, name, pidString);
	}

	// The atfork handlers could deadlock in a crashed process.
	pid_t child = syscall(SYS_clone, SIGCHLD, 0, NULL, NULL, 0);
	if (child < 0)
		return;
	if (child > 0) {
		// gdb needs this process to stay until its window closes; the trace
		// file does not.
		if (gdb || restartsOnClose) {
			int status;
			while (waitpid(child, &status, 0) < 0 && errno == EINTR)
				;
		}
		return;
	}

	sigset_t none;
	sigemptyset(&none);
	sigprocmask(SIG_SETMASK, &none, NULL);

	if (gdb) {
		if (restartsOnClose && showRecord[0] != '\0') {
			execl("/system/apps/Terminal", "Terminal", "-t", title, gdbPath,
				"-p", pidString, "-ex", banner, "-ex", showRecord, "-ex",
				"thread apply all bt", (char*)NULL);
		}
		if (restartsOnClose) {
			execl("/system/apps/Terminal", "Terminal", "-t", title, gdbPath,
				"-p", pidString, "-ex", banner, "-ex", "thread apply all bt",
				(char*)NULL);
		}
		execl("/system/apps/Terminal", "Terminal", "-t", title, gdbPath, "-p",
			pidString, "-ex", "thread apply all bt", (char*)NULL);
		_exit(1);
	}

	int fd = open(file, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0)
		_exit(1);
	static const char kNotice[] = "gdb is not installed; install it to "
		"debug crashes interactively.\n";
	ssize_t written = write(fd, kNotice, sizeof(kNotice) - 1);
	(void)written;
	char header[300];
	int length = snprintf(header, sizeof(header), "%s (pid %s) crashed\n",
		name, pidString);
	written = write(fd, header, length);
	(void)written;
	if (restartsOnClose) {
		static const char kRestart[] = "It restarts when you close this "
			"window.\n";
		written = write(fd, kRestart, sizeof(kRestart) - 1);
		(void)written;
	}
	fflush(stderr);
	dup2(fd, STDERR_FILENO);
	close(fd);
	BKernelPrivate::PrintStackTrace();
	fflush(stderr);
	execl("/system/apps/Terminal", "Terminal", "-t", title, lessPath, file,
		(char*)NULL);
	_exit(1);
}


} // namespace BKernelPrivate


void
debugger(const char* message)
{
	thread_id thread = find_thread(NULL);

	fprintf(stderr, "\n");
	fprintf(stderr, "=========================================\n");
	fprintf(stderr, "======== *** Guru Meditation *** ========\n");
	fprintf(stderr, "DEBUGGER: %s\n", message ? message : "(no message)");
	thread_info info;
	const char* threadName = get_thread_info(thread, &info) == B_OK
		? info.name : "?";
	fprintf(stderr, "Thread: %" B_PRId32 " (%s)\n", thread, threadName);
	fprintf(stderr, "PID: %d\n", getpid());
	fprintf(stderr, "=========================================\n");
	BKernelPrivate::PrintStackTrace();
	fprintf(stderr, "=========================================\n");

	if (BKernelPrivate::IsSupervised()) {
		char record[4096];
		BKernelPrivate::WriteCrashRecord(message, record, sizeof(record));
		// A user server shows the crash and restarts once it is closed.
		if (getenv("VOS_CRASH_WINDOW") != NULL)
			BKernelPrivate::OpenTerminal(true, record);
		_exit(-1);
	}

	const char* action = getenv("VOS_DEBUGGER_ACTION");

	if (action == NULL && sGUIApp)
		action = "terminal";

	if (action && strcmp(action, "terminal") == 0) {
		BKernelPrivate::OpenTerminal();
		_exit(-1);
	} else if (action && strcmp(action, "gdb") == 0) {
		fprintf(stderr, "Launching GDB...\n");

		char pid_str[16];
		snprintf(pid_str, sizeof(pid_str), "%d", getpid());

		pid_t child = fork();
		if (child == 0) {
			execlp("gdb", "gdb", "-p", pid_str, NULL);
			_exit(1);
		} else if (child > 0) {
			int status;
			while (waitpid(child, &status, 0) < 0 && errno == EINTR)
				;
		}
	} else if (action && strcmp(action, "wait") == 0) {
		fprintf(stderr, "Waiting for debugger. Attach with:\n");
		fprintf(stderr, "  gdb -p %d\n", getpid());
		pause();
	} else if (action && strcmp(action, "core") == 0) {
		char cwd[4096];
		if (getcwd(cwd, sizeof(cwd)) != NULL)
			fprintf(stderr, "Generating core dump in: %s/core\n", cwd);
		else
			fprintf(stderr, "Generating core dump...\n");
		fflush(stderr);
		abort();
	} else {
		fprintf(stderr, "Exiting. Set VOS_DEBUGGER_ACTION=terminal|gdb|wait|core for debugging.\n");
		// _exit(), not exit(): exit() finalizers could race live threads.
		fflush(stderr);
		_exit(-1);
	}
}


extern "C" {


int
_debuggerAssert(const char* file, int line, const char* message)
{
	char buffer[1024];
	const char *msg = (message && *message) ? message : "(no message)";
	const char *fname = file ? file : "(unknown)";

	int needed = snprintf(buffer, sizeof(buffer),
		"ASSERT FAILED: %s\n  File: %s\n  Line: %d",
		msg, fname, line);

	if (needed < 0) {
		debugger("ASSERT FAILED: <format error>");
	} else
		debugger(buffer);

	return 0;
}


status_t
debug_thread(thread_id thread)
{
	fprintf(stderr, "debug_thread(%" B_PRId32 "): Not implemented\n", thread);
	return B_UNSUPPORTED;
}


void
debug_printf(const char *format, ...)
{
	va_list ap;
	va_start(ap, format);
	debug_vprintf(format, ap);
	va_end(ap);
}

void
debug_vprintf(const char *format, va_list args)
{
	char buffer[1024];
	va_list ap;

	va_copy(ap, args);
	int needed = vsnprintf(buffer, sizeof(buffer), format, ap);
	va_end(ap);

	if (needed < 0) {
		fputs("<debug_vprintf format error>\n", stdout);
		return;
	}

	size_t to_write = (size_t)(needed < (int)sizeof(buffer)
		? needed : (int)sizeof(buffer) - 1);
   
	if (to_write > 0)
		fwrite(buffer, 1, to_write, stdout);
}


int
_debugPrintf(const char *fmt, ...)
{
	if (!_rtDebugFlag)
		return 0;

	va_list ap;
	int ret;

	va_start(ap, fmt);
	ret = vfprintf(stdout, fmt, ap);
	va_end(ap);

	return ret;
}


int
_sPrintf(const char *fmt, ...)
{
	if (!_rtDebugFlag)
		return 0;

	char buffer[512];
	va_list ap;
	int ret;

	va_start(ap, fmt);
	ret = vsnprintf(buffer, sizeof(buffer), fmt, ap);
	va_end(ap);

	if (ret < 0)
		return ret;

	size_t len = (size_t)(ret < (int)sizeof(buffer)
		? ret : sizeof(buffer) - 1);

	if (len == 0 || buffer[len - 1] != '\n') {
		if (len > 0)
			fwrite(buffer, 1, len, stdout);
		putchar('\n');
	} else
		fwrite(buffer, 1, len, stdout);

	return ret;
}


status_t
_kern_kernel_debugger(const char* message)
{
	debugger(message);
	return B_OK;
}


} // extern "C"
