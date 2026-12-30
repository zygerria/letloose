/*
 * The locked room. The command sees the folder through an overlay: it can change
 * everything there, and every change lands in a folder of its own instead. Its HOME
 * and /tmp are its own, too. All other files are read-only to it, by two separate
 * locks: read-only mounts and Landlock. It has no network, except HTTPS to the hosts
 * it was given, through a gate we answer from the outside. If any of this can't be
 * set up, the command doesn't run.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/landlock.h>
#include <net/if.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <sched.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/pidfd.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

#include "letloose.h"

#define WRITES (LANDLOCK_ACCESS_FS_WRITE_FILE | LANDLOCK_ACCESS_FS_REMOVE_DIR | \
	LANDLOCK_ACCESS_FS_REMOVE_FILE | LANDLOCK_ACCESS_FS_MAKE_CHAR | \
	LANDLOCK_ACCESS_FS_MAKE_DIR | LANDLOCK_ACCESS_FS_MAKE_REG | \
	LANDLOCK_ACCESS_FS_MAKE_SOCK | LANDLOCK_ACCESS_FS_MAKE_FIFO | \
	LANDLOCK_ACCESS_FS_MAKE_BLOCK | LANDLOCK_ACCESS_FS_MAKE_SYM | \
	LANDLOCK_ACCESS_FS_REFER | LANDLOCK_ACCESS_FS_TRUNCATE)

static char **hosts;
static size_t nhosts;
static int refusals = -1;	/* the gate's processes report here */
static struct termios before;
static pid_t raw_owner;
static volatile sig_atomic_t resized, stopping;

/* Ubuntu lets anyone make a namespace, but then refuses to let them set it up */
static void die_setup(const char *what)
{
	if (errno == EACCES || errno == EPERM)
		die("%s was refused. On Ubuntu, install the AppArmor profile first, see letloose.apparmor", what);
	die("%s", what);
}

static void write_file(const char *path, const char *text)
{
	int fd = open(path, O_WRONLY | O_CLOEXEC);

	if (fd < 0 || write(fd, text, strlen(text)) != (ssize_t)strlen(text))
		die_setup(path);
	(void)close(fd);
}

/* The folders are given by number, as a comma or colon in a name would end the option */
static void mount_overlay(const char *folder, const struct run *run)
{
	char opt[160];
	int lower = open_dir(folder), upper = open_dir(run->upper), work = open_dir(run->work);

	(void)snprintf(opt, sizeof opt, "userxattr,lowerdir=/proc/self/fd/%d,upperdir=/proc/self/fd/%d,workdir=/proc/self/fd/%d",
		lower, upper, work);
	if (mount("overlay", folder, "overlay", MS_NOSUID | MS_NODEV, opt)) {
		if (errno == ENODEV)
			die("this kernel has no OverlayFS");
		die_setup("mounting an overlay");
	}
	(void)close(lower);
	(void)close(upper);
	(void)close(work);
}

static void lock_mounts(const struct run *run)
{
	struct mount_attr ro = { .attr_set = MOUNT_ATTR_RDONLY }, rw = { .attr_clr = MOUNT_ATTR_RDONLY };
	char map[64];
	uid_t uid = getuid();
	gid_t gid = getgid();

	/* No network also means no way to ask a program outside to do things
	 * through an abstract socket, such as the X server's. */
	if (unshare(CLONE_NEWUSER | CLONE_NEWNS | CLONE_NEWPID | CLONE_NEWNET | CLONE_NEWIPC))
		die("making a separate namespace");
	write_file("/proc/self/setgroups", "deny");
	(void)snprintf(map, sizeof map, "%u %u 1", uid, uid);
	write_file("/proc/self/uid_map", map);
	(void)snprintf(map, sizeof map, "%u %u 1", gid, gid);
	write_file("/proc/self/gid_map", map);

	if (mount(NULL, "/", NULL, MS_REC | MS_PRIVATE, NULL))
		die_setup("making mounts private");
	mount_overlay(run->folder, run);
	if (mount(run->home, run->home, NULL, MS_BIND | MS_NOSUID | MS_NODEV, NULL))
		die("%s", run->home);
	if (mount_setattr(AT_FDCWD, "/", AT_RECURSIVE, &ro, sizeof ro))
		die("making everything read-only");
	if (mount_setattr(AT_FDCWD, run->folder, 0, &rw, sizeof rw) ||
	    mount_setattr(AT_FDCWD, run->home, 0, &rw, sizeof rw))
		die("making the overlay writable");
	/* These hold the sockets of running programs, which a read-only mount
	 * would still let the command talk to. */
	if (mount("tmpfs", "/run", "tmpfs", MS_NOSUID | MS_NODEV, "mode=0755"))
		die("hiding /run");
	if (mount("tmpfs", "/tmp", "tmpfs", MS_NOSUID | MS_NODEV, "mode=1777"))
		die("hiding /tmp");
	if (mount("tmpfs", "/dev/shm", "tmpfs", MS_NOSUID | MS_NODEV, "mode=1777"))
		die("hiding /dev/shm");
	/* Its own terminals: what is typed into the others could be read otherwise */
	if (mount("devpts", "/dev/pts", "devpts", MS_NOSUID | MS_NOEXEC, "ptmxmode=0666") ||
	    mount("/dev/pts/ptmx", "/dev/ptmx", NULL, MS_BIND, NULL))
		die("making separate terminals");
}

static void allow(int rules, const char *path, uint64_t access)
{
	struct landlock_path_beneath_attr a = { .allowed_access = access };

	a.parent_fd = open(path, O_PATH | O_CLOEXEC);
	if (a.parent_fd < 0 || syscall(SYS_landlock_add_rule, rules, LANDLOCK_RULE_PATH_BENEATH, &a, 0))
		die("Landlock rule for %s", path);
	(void)close(a.parent_fd);
}

static void lock_writes(const struct run *run)
{
	struct landlock_ruleset_attr attr = { .handled_access_fs = WRITES };
	long abi = syscall(SYS_landlock_create_ruleset, NULL, 0, LANDLOCK_CREATE_RULESET_VERSION);

	if (abi < 3) {
		errno = abi < 0 ? errno : ENOSYS;
		die("Landlock version 3 is needed, this kernel has %ld", abi);
	}
	int rules = (int)syscall(SYS_landlock_create_ruleset, &attr, sizeof attr, 0);

	if (rules < 0)
		die("Landlock ruleset");
	allow(rules, run->folder, WRITES);
	allow(rules, run->home, WRITES);
	allow(rules, "/tmp", WRITES);
	allow(rules, "/dev/shm", WRITES);
	allow(rules, "/dev/null", LANDLOCK_ACCESS_FS_WRITE_FILE | LANDLOCK_ACCESS_FS_TRUNCATE);
	allow(rules, "/dev/pts", LANDLOCK_ACCESS_FS_WRITE_FILE);
	allow(rules, "/dev/ptmx", LANDLOCK_ACCESS_FS_WRITE_FILE);
	allow(rules, "/dev/tty", LANDLOCK_ACCESS_FS_WRITE_FILE);
	if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0))
		die("no_new_privs");
	if (syscall(SYS_landlock_restrict_self, rules, 0))
		die("Landlock");
	(void)close(rules);
}

static pid_t fork_or_die(void)
{
	(void)fflush(NULL);
	pid_t pid = fork();

	if (pid < 0)
		die("fork");
	if (!pid && prctl(PR_SET_PDEATHSIG, SIGKILL))
		die("tying a process to its parent");
	return pid;
}

/* Waits for pid, and reaps whatever else ends meanwhile */
static int wait_for(pid_t pid)
{
	int st;

	for (;;) {
		pid_t p = waitpid(-1, &st, 0);

		if (p == pid)
			return WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st);
		if (p < 0 && errno != EINTR)
			die("waiting for process %d", (int)pid);
	}
}

/* ---- handing an open file to the parent ---- */

static void send_fd(int to_parent, int fd)
{
	char c = 0;
	union { struct cmsghdr h; char room[CMSG_SPACE(sizeof(int))]; } u;
	struct iovec v = { &c, 1 };
	struct msghdr m = { .msg_iov = &v, .msg_iovlen = 1, .msg_control = u.room, .msg_controllen = sizeof u.room };

	memset(&u, 0, sizeof u);
	u.h.cmsg_level = SOL_SOCKET;
	u.h.cmsg_type = SCM_RIGHTS;
	u.h.cmsg_len = CMSG_LEN(sizeof(int));
	memcpy(CMSG_DATA(&u.h), &fd, sizeof fd);
	if (sendmsg(to_parent, &m, 0) != 1)
		die("handing over a file");
}

/* Returns -1 if the child gave up */
static int take_fd(int from_child)
{
	char c;
	int fd;
	union { struct cmsghdr h; char room[CMSG_SPACE(sizeof(int))]; } u;
	struct iovec v = { &c, 1 };
	struct msghdr m = { .msg_iov = &v, .msg_iovlen = 1, .msg_control = u.room, .msg_controllen = sizeof u.room };

	if (recvmsg(from_child, &m, MSG_CMSG_CLOEXEC) != 1 || !CMSG_FIRSTHDR(&m) || u.h.cmsg_type != SCM_RIGHTS)
		return -1;
	memcpy(&fd, CMSG_DATA(&u.h), sizeof fd);
	return fd;
}

/* ---- the only way to the network ---- */

/* Inside: opens a port on the command's own 127.0.0.1 and hands it to the parent,
 * who can answer on it from the outside. */
static void open_gate(int to_parent)
{
	struct sockaddr_in a = { .sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
	socklen_t len = sizeof a;
	struct ifreq lo = { .ifr_name = "lo", .ifr_flags = IFF_UP };
	char url[64];
	int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);

	if (fd < 0 || ioctl(fd, SIOCSIFFLAGS, &lo) || bind(fd, (struct sockaddr *)&a, sizeof a) ||
	    listen(fd, 64) || getsockname(fd, (struct sockaddr *)&a, &len))
		die("opening the network gate");
	send_fd(to_parent, fd);
	(void)close(fd);
	(void)snprintf(url, sizeof url, "http://127.0.0.1:%u", ntohs(a.sin_port));
	if (setenv("HTTPS_PROXY", url, 1) || setenv("https_proxy", url, 1) ||
	    setenv("HTTP_PROXY", url, 1) || setenv("http_proxy", url, 1) ||
	    unsetenv("NO_PROXY") || unsetenv("no_proxy") || unsetenv("ALL_PROXY") || unsetenv("all_proxy"))
		die("setting the proxy");
}

static int write_all(int fd, const char *b, size_t n)
{
	while (n) {
		ssize_t w = send(fd, b, n, MSG_NOSIGNAL);

		if (w < 0 && errno == EINTR)
			continue;
		if (w <= 0)
			return -1;
		b += w;
		n -= (size_t)w;
	}
	return 0;
}

static void relay(int a, int b)
{
	struct pollfd p[2] = { { a, POLLIN, 0 }, { b, POLLIN, 0 } };
	char buf[65536];

	while (p[0].fd >= 0 || p[1].fd >= 0) {
		if (poll(p, 2, -1) < 0) {
			if (errno == EINTR)
				continue;
			return;
		}
		for (int i = 0; i < 2; i++) {
			if (p[i].fd < 0 || !p[i].revents)
				continue;
			int to = i ? a : b;
			ssize_t n = read(p[i].fd, buf, sizeof buf);

			if (n > 0 && !write_all(to, buf, (size_t)n))
				continue;
			(void)shutdown(to, SHUT_WR);
			p[i].fd = -1;
		}
	}
}

static int connect_to(const char *host)
{
	struct addrinfo hint = { .ai_socktype = SOCK_STREAM }, *list = NULL;
	int fd = -1;

	if (getaddrinfo(host, "443", &hint, &list))
		return -1;
	for (struct addrinfo *i = list; i && fd < 0; i = i->ai_next) {
		fd = socket(i->ai_family, i->ai_socktype | SOCK_CLOEXEC, i->ai_protocol);
		if (fd >= 0 && connect(fd, i->ai_addr, i->ai_addrlen)) {
			(void)close(fd);
			fd = -1;
		}
	}
	freeaddrinfo(list);
	return fd;
}

/* One connection: "CONNECT host:443 HTTP/1.1", and only to the hosts given with -n */
static void serve(int client)
{
	char req[8192], line[256], *end;
	size_t n = 0;

	do {
		ssize_t r = read(client, req + n, sizeof req - 1 - n);

		if (r <= 0)
			return;
		n += (size_t)r;
		req[n] = 0;
	} while (!strstr(req, "\r\n\r\n") && n < sizeof req - 1);
	/* the first line, without its "HTTP/1.1", is what we compare and show */
	req[strcspn(req, "\r\n")] = 0;
	end = strrchr(req, ' ');
	if (end)
		*end = 0;
	if (!strncmp(req, "CONNECT ", 8))
		for (size_t i = 0; i < nhosts; i++) {
			size_t len = strlen(hosts[i]);

			if (strncasecmp(req + 8, hosts[i], len) || strcmp(req + 8 + len, ":443"))
				continue;
			int server = connect_to(hosts[i]);

			if (server < 0) {
				(void)write_all(client, "HTTP/1.1 502 Bad Gateway\r\n\r\n", 28);
				return;
			}
			if (!write_all(client, "HTTP/1.1 200 OK\r\n\r\n", 19))
				relay(client, server);
			return;
		}
	/* one short write to a pipe never mixes with another; a full pipe loses it */
	int len = snprintf(line, sizeof line, "%.200s\n", strncmp(req, "CONNECT ", 8) ? req : req + 8);

	(void)!write(refusals, line, (size_t)len);
	(void)write_all(client, "HTTP/1.1 403 Forbidden\r\n\r\n", 26);
}

/* ---- the command's terminal ---- */

/* It gets one of its own, and we pass everything on. With ours it could type
 * into our shell once it has ended. */

static void on_signal(int sig)
{
	if (sig == SIGWINCH)
		resized = 1;
	else
		stopping = 1;
}

static void cook(void)
{
	if (raw_owner == getpid())
		(void)tcsetattr(0, TCSAFLUSH, &before);
	raw_owner = 0;
}

static void copy_size(int terminal)
{
	struct winsize ws;

	if (!ioctl(0, TIOCGWINSZ, &ws))
		(void)ioctl(terminal, TIOCSWINSZ, &ws);
}

/* Inside: makes the command's terminal and hands our end of it to the parent */
static void open_terminal(int to_parent, char *name, size_t size)
{
	int fd = posix_openpt(O_RDWR | O_NOCTTY | O_CLOEXEC);

	if (fd < 0 || grantpt(fd) || unlockpt(fd) || ptsname_r(fd, name, size) || fcntl(fd, F_SETFL, O_NONBLOCK))
		die("opening a terminal");
	copy_size(fd);
	send_fd(to_parent, fd);
	(void)close(fd);
}

static void go_raw(void)
{
	struct termios raw;

	if (tcgetattr(0, &before) || atexit(cook))
		die("setting up the terminal");
	raw = before;
	cfmakeraw(&raw);
	raw_owner = getpid();
	if (tcsetattr(0, TCSAFLUSH, &raw))
		die("setting up the terminal");
}

/* Shows what the command printed. Returns 0 when there is no more for now, -1 at the end. */
static int show_output(int terminal)
{
	char buf[16384];
	ssize_t n = read(terminal, buf, sizeof buf);

	if (n <= 0)
		return n < 0 && (errno == EAGAIN || errno == EINTR) ? 0 : -1;
	for (ssize_t at = 0; at < n;) {
		ssize_t w = write(1, buf + at, (size_t)(n - at));

		if (w < 0 && errno != EINTR)
			return -1;
		if (w > 0)
			at += w;
	}
	return 1;
}

/* The gate's processes that are done. The command's own status is for wait_for. */
static void reap_all_but(pid_t command)
{
	siginfo_t si = { 0 };

	while (!waitid(P_ALL, 0, &si, WEXITED | WNOHANG | WNOWAIT) && si.si_pid && si.si_pid != command) {
		(void)waitpid(si.si_pid, NULL, 0);
		si.si_pid = 0;
	}
}

/* Until the command has ended: answers the gate, and passes on what is typed and
 * printed. gate and terminal can be -1. */
static void attend(pid_t command, int gate, int terminal)
{
	enum { ENDED, GATE, OUTPUT, KEYS, NFDS };
	struct pollfd p[NFDS] = {
		[ENDED] = { pidfd_open(command, 0), POLLIN, 0 }, [GATE] = { gate, POLLIN, 0 },
		[OUTPUT] = { terminal, POLLIN, 0 }, [KEYS] = { terminal < 0 ? -1 : 0, POLLIN, 0 },
	};
	char keys[4096];
	size_t have = 0;

	if (p[ENDED].fd < 0)
		die("watching process %d", (int)command);
	while (!p[ENDED].revents) {
		/* read on only when what was typed before is passed on */
		p[KEYS].events = have ? 0 : POLLIN;
		p[OUTPUT].events = have ? POLLIN | POLLOUT : POLLIN;
		int n = poll(p, NFDS, -1);

		if (stopping) {
			(void)kill(command, SIGKILL);
			stopping = 0;
		}
		if (resized && terminal >= 0) {
			resized = 0;
			copy_size(terminal);
		}
		if (n < 0) {
			if (errno != EINTR)
				die("watching the command");
			p[ENDED].revents = 0;
			continue;
		}
		if (p[GATE].revents) {
			int client = accept4(gate, NULL, NULL, SOCK_CLOEXEC);

			if (client >= 0 && !fork_or_die()) {
				(void)close(gate);
				serve(client);
				_exit(0);
			}
			if (client >= 0)
				(void)close(client);
			reap_all_but(command);
		}
		if (p[KEYS].revents) {
			ssize_t r = read(0, keys, sizeof keys);

			if (r > 0)
				have = (size_t)r;
			else if (!r || errno != EINTR)
				p[KEYS].fd = -1;
		}
		if (have && p[OUTPUT].fd >= 0) {
			ssize_t w = write(terminal, keys, have);

			if (w > 0) {
				have -= (size_t)w;
				memmove(keys, keys + w, have);
			}
		}
		if (p[OUTPUT].revents & (POLLIN | POLLHUP) && show_output(terminal) < 0) {
			p[OUTPUT].fd = -1;
			have = 0;
		}
	}
	if (p[OUTPUT].fd >= 0)
		while (show_output(terminal) > 0)
			;
	(void)close(p[ENDED].fd);
}

/* In the command's process, just before it starts */
static void take_terminal(const char *tty)
{
	int fd = -1;

	if (setsid() < 0)
		die("setsid");
	if (tty) {
		fd = open(tty, O_RDWR);
		if (fd < 0 || ioctl(fd, TIOCSCTTY, 0) || dup2(fd, 0) < 0 || dup2(fd, 1) < 0 || dup2(fd, 2) < 0)
			die("the command's terminal %s", tty);
	} else {
		fd = open("/dev/null", O_RDONLY);
		if (fd < 0 || dup2(fd, 0) < 0)
			die("/dev/null");
	}
	if (close_range(3, ~0U, CLOSE_RANGE_CLOEXEC))
		die("closing files");
}

/* What points into the real home or at hidden sockets would only lead to errors */
static void set_env(const struct run *run)
{
	static const char *const drop[] = {
		"XDG_CONFIG_HOME", "XDG_DATA_HOME", "XDG_CACHE_HOME", "XDG_STATE_HOME", "XDG_RUNTIME_DIR", "TMPDIR",
	};

	for (size_t i = 0; i < sizeof drop / sizeof *drop; i++)
		if (unsetenv(drop[i]))
			die("clearing %s", drop[i]);
	if (setenv("HOME", run->home, 1) || setenv("PWD", run->folder, 1))
		die("setting HOME");
}

int run_locked(const struct run *run, char **allowed, size_t nallowed, char **cmd, char *refused, size_t size)
{
	int started[2], files[2], report[2], port = -1, terminal = -1;
	int interactive = isatty(0) && isatty(1);
	char c, tty[64];
	struct sigaction sa = { .sa_handler = on_signal };

	hosts = allowed;
	nhosts = nallowed;
	if (pipe2(started, O_CLOEXEC) || pipe2(report, O_CLOEXEC | O_NONBLOCK) ||
	    socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, files))
		die("pipe");
	refusals = report[1];
	pid_t outer = fork_or_die();

	if (!outer) {
		(void)close(started[0]);
		(void)close(files[0]);
		lock_mounts(run);
		if (nhosts)
			open_gate(files[1]);
		if (interactive)
			open_terminal(files[1], tty, sizeof tty);
		(void)close(files[1]);
		pid_t first = fork_or_die();	/* process 1 of the new namespace */

		if (first)
			exit(wait_for(first));
		if (mount("proc", "/proc", "proc", MS_RDONLY | MS_NOSUID | MS_NODEV | MS_NOEXEC, NULL))
			die("a separate /proc");
		lock_writes(run);
		pid_t command = fork_or_die();

		if (command)
			exit(wait_for(command));	/* ends process 1, which kills any leftovers */
		if (chdir(run->folder))
			die("%s", run->folder);
		set_env(run);
		if (write(started[1], "y", 1) != 1)
			die("reporting the start");
		take_terminal(interactive ? tty : NULL);
		(void)execvp(cmd[0], cmd);
		(void)fprintf(stderr, "letloose: %s: %s\n", cmd[0], strerror(errno));
		_exit(127);
	}
	(void)close(started[1]);
	(void)close(files[1]);
	if (nhosts)
		port = take_fd(files[0]);
	if (interactive)
		terminal = take_fd(files[0]);
	int ok = read(started[0], &c, 1) == 1;

	(void)close(files[0]);
	(void)close(started[0]);
	if (ok) {
		if (sigaction(SIGWINCH, &sa, NULL) || sigaction(SIGTERM, &sa, NULL) || sigaction(SIGHUP, &sa, NULL) ||
		    (!interactive && sigaction(SIGINT, &sa, NULL)))
			die("signals");
		if (interactive)
			go_raw();
		attend(outer, port, terminal);
		cook();
	}
	int status = wait_for(outer);

	if (port >= 0)
		(void)close(port);
	if (terminal >= 0)
		(void)close(terminal);
	ssize_t n = read(report[0], refused, size - 1);

	refused[n > 0 ? n : 0] = 0;
	(void)close(report[0]);
	(void)close(report[1]);
	return ok ? status : -1;
}
