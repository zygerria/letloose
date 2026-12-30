/*
 * For tests on a kernel without OverlayFS: the command gets a plain copy of the
 * folder, and what it did there is then written down the way OverlayFS would.
 * Everything else, the locks included, is the real thing. Linked in with --wrap.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "letloose.h"

int __real_mount(const char *, const char *, const char *, unsigned long, const void *);
int __wrap_mount(const char *, const char *, const char *, unsigned long, const void *);
int __real_run_locked(const struct run *, char **, size_t, char **, char *, size_t);
int __wrap_run_locked(const struct run *, char **, size_t, char **, char *, size_t);

static char copy[PATH_MAX];

int __wrap_mount(const char *what, const char *where, const char *type, unsigned long flags, const void *opt)
{
	if (type && !strcmp(type, "overlay"))
		return __real_mount(copy, where, NULL, MS_BIND, NULL);
	return __real_mount(what, where, type, flags, opt);
}

static void tool(const char *a, const char *b, const char *c, const char *d, const char *e)
{
	int st;
	pid_t pid = fork();

	if (!pid) {
		(void)execlp(a, a, b, c, d, e, (char *)NULL);
		_exit(127);
	}
	if (pid < 0 || waitpid(pid, &st, 0) != pid || st)
		die("stand-in: %s %s", a, b);
}

int __wrap_run_locked(const struct run *run, char **hosts, size_t nhosts, char **cmd, char *refused, size_t size)
{
	char script[PATH_MAX], self[PATH_MAX] = "";

	if (readlink("/proc/self/exe", self, sizeof self - 1) < 0)
		die("stand-in: finding this program");
	*strrchr(self, '/') = 0;
	join(script, self, "standin.py");
	join(copy, run->dir, "copy");
	tool("cp", "-aT", run->folder, copy, NULL);
	int status = __real_run_locked(run, hosts, nhosts, cmd, refused, size);

	if (status >= 0)
		tool("python3", script, run->folder, copy, run->upper);
	return status;
}
