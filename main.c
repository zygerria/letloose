/*
 * letloose: let a command do what it likes to a folder, then pick what stays.
 * Copyright (C) 2026 zygerria
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _GNU_SOURCE
#include <errno.h>
#include <limits.h>
#include <locale.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "letloose.h"

/* What each agent needs to work and to log in. Everything else is up to -n. */
static const struct {
	const char *command, *hosts[4];
} known[] = {
	{ "claude", { "api.anthropic.com", "platform.claude.com", "claude.ai" } },
	{ "codex", { "api.openai.com", "auth.openai.com", "chatgpt.com" } },
};

static int usage(FILE *f)
{
	(void)fputs("usage: letloose [-d FOLDER] [-n HOST]... COMMAND [ARG]...\n\n"
		"Runs COMMAND on a see-through copy of the current folder, then lets you\n"
		"pick which of its changes to keep.\n\n"
		"  -d FOLDER  work on this folder instead\n"
		"  -n HOST    let it reach https://HOST (claude and codex can reach their own)\n"
		"  -h         show this\n", f);
	return f == stderr ? 2 : 0;
}

static int is_inside(const char *path, const char *folder)
{
	size_t len = strlen(folder);

	return !strncmp(path, folder, len) && (path[len] == '/' || !path[len]);
}

/* mkdir -p, for us only */
static int make_dirs(const char *path)
{
	char p[PATH_MAX];

	(void)snprintf(p, sizeof p, "%s", path);
	for (char *s = p + 1; (s = strchr(s, '/')); *s++ = '/') {
		*s = 0;
		if (mkdir(p, 0700) && errno != EEXIST)
			return -1;
	}
	return mkdir(p, 0700) && errno != EEXIST ? -1 : 0;
}

/* Where runs are stored. Keeping is made of renames and an overlay can't be inside
 * itself, so this has to be on the folder's filesystem and outside of the folder. */
static void find_store(const char *folder, char store[PATH_MAX])
{
	const char *state = getenv("XDG_STATE_HOME"), *home = getenv("HOME");
	char base[PATH_MAX] = "", real[PATH_MAX];
	struct stat a, b;

	if (stat(folder, &a))
		die("%s", folder);
	if (state && *state == '/')
		join(base, state, "letloose");
	else if (home && *home == '/')
		join(base, home, ".local/state/letloose");
	if (*base && realpath(base, real) && is_inside(folder, real)) {
		errno = EPERM;
		die("%s is where letloose keeps its own things", folder);
	}
	if (*base && !is_inside(base, folder) && !make_dirs(base) && realpath(base, real) &&
	    !is_inside(real, folder) && !stat(real, &b) && a.st_dev == b.st_dev) {
		(void)snprintf(store, PATH_MAX, "%s", real);
	} else {
		(void)snprintf(base, sizeof base, "%.*s", (int)(strrchr(folder, '/') - folder), folder);
		join(store, base, ".letloose");
		if (make_dirs(store))
			die("%s: its changes need a place next to it, but making %s failed", folder, store);
		if (stat(store, &b))
			die("%s", store);
		if (a.st_dev != b.st_dev) {
			errno = EXDEV;
			die("%s and %s", folder, store);
		}
	}
	if (is_inside(folder, store)) {
		errno = EPERM;
		die("%s is where letloose keeps its own things", folder);
	}
}

/* The command gets these new and empty, so nothing in them can be worked on */
static void refuse_hidden(const char *path)
{
	static const char *const hidden[] = { "/tmp", "/run", "/dev", "/proc" };

	for (size_t i = 0; i < sizeof hidden / sizeof *hidden; i++)
		if (is_inside(path, hidden[i])) {
			errno = ENOTSUP;
			die("%s: folders in %s can't be used, move it somewhere else", path, hidden[i]);
		}
}

static void make_run(const char *arg, struct run *run)
{
	char store[PATH_MAX], name[32];
	time_t now = time(NULL);
	struct tm tm;
	struct stat st;

	if (!realpath(arg, run->folder) || stat(run->folder, &st))
		die("%s", arg);
	if (!S_ISDIR(st.st_mode)) {
		errno = ENOTDIR;
		die("%s", run->folder);
	}
	if (access(run->folder, W_OK))
		die("%s", run->folder);
	refuse_hidden(run->folder);
	find_store(run->folder, store);
	refuse_hidden(store);
	join(run->home, store, "home");
	if (mkdir(run->home, 0700) && errno != EEXIST)
		die("%s", run->home);
	if (!localtime_r(&now, &tm) || !strftime(name, sizeof name, "%Y-%m-%d-%H%M-XXXXXX", &tm))
		die("the time");
	join(run->dir, store, name);
	if (!mkdtemp(run->dir))
		die("%s", run->dir);
	join(run->upper, run->dir, "changes");
	join(run->work, run->dir, "work");
	if (mkdir(run->upper, 0700) || mkdir(run->work, 0700))
		die("making folders in %s", run->dir);
	/* the overlay's top folder takes its mode from here */
	if (chmod(run->upper, st.st_mode & 07777))
		die("%s", run->upper);
}

/* rmdir only ever removes empty folders */
static void tidy(const struct run *run)
{
	char inner[PATH_MAX];

	join(inner, run->work, "work");	/* made by OverlayFS */
	(void)rmdir(inner);
	(void)rmdir(run->work);
	(void)rmdir(run->upper);
	(void)rmdir(run->dir);
}

/* Prints a path, with ~ for the home folder */
static void put_path(const char *path)
{
	const char *home = getenv("HOME");

	if (home && *home == '/' && home[1] && is_inside(path, home)) {
		(void)putchar('~');
		path += strlen(home);
	}
	put_clean(path);
	(void)putchar('\n');
}

/* "a:443\nb:443\na:443\n" -> "a:443, b:443" */
static void once_each(char *lines)
{
	char *copy = strdup(lines), *save, *out = lines;

	if (!copy)
		die("out of memory");
	*lines = 0;
	for (char *l = strtok_r(copy, "\n", &save); l; l = strtok_r(NULL, "\n", &save)) {
		size_t len = strlen(l);
		int seen = 0;

		for (const char *p = lines; !seen && (p = strstr(p, l)); p++)
			seen = (p == lines || p[-1] == ' ') && (!p[len] || p[len] == ',');
		if (!seen)
			out += sprintf(out, "%s%s", out == lines ? "" : ", ", l);
	}
	free(copy);
}

int main(int argc, char **argv)
{
	const char *folder = ".";
	char refused[8192], old[PATH_MAX], line[16];
	size_t nhosts = 0, npicked = 0, nreplaced = 0;
	struct changes c = { 0 };
	struct run run;
	int opt, keep;
	char **hosts = calloc((size_t)argc + 4, sizeof *hosts);

	if (!hosts)
		die("out of memory");
	(void)setlocale(LC_ALL, "");
	while ((opt = getopt(argc, argv, "+d:n:h")) != -1) {
		if (opt == 'h')
			return usage(stdout);
		if (opt == '?' || !*optarg)
			return usage(stderr);
		if (opt == 'd')
			folder = optarg;
		else
			hosts[nhosts++] = optarg;
	}
	argv += optind;
	if (!*argv)
		return usage(stderr);
	const char *command = base_name(*argv);

	for (size_t i = 0; i < sizeof known / sizeof *known; i++)
		for (size_t j = 0; !strcmp(command, known[i].command) && known[i].hosts[j]; j++)
			hosts[nhosts++] = (char *)known[i].hosts[j];
	make_run(folder, &run);

	int status = run_locked(&run, hosts, nhosts, argv, refused, sizeof refused);

	free(hosts);
	if (status < 0) {
		tidy(&run);
		(void)fputs("letloose: the command was not started, nothing has changed\n", stderr);
		return 1;
	}
	tidy(&run);
	once_each(refused);
	if (access(run.upper, F_OK)) {	/* tidy took it: it was empty */
		(void)printf("\n%s changed nothing.\n", command);
		if (*refused) {
			(void)printf("blocked: ");
			put_clean(refused);
			(void)putchar('\n');
		}
		return 0;
	}
	if (find_changes(&run, &c)) {
		(void)printf("\nSome of what %s made can't be read, so nothing was kept.\nIt is in ", command);
		put_path(run.upper);
		return 1;
	}
	if (!c.n) {
		(void)printf("\n%s changed nothing.\n", command);
		return 0;
	}
	if (isatty(0) && isatty(1)) {
		keep = pick(&run, command, refused, &c);
	} else {
		(void)printf("\n%s ended with status %d. What it changed:\n\n", command, status);
		print_names(&run);
		if (*refused) {
			(void)printf("blocked: ");
			put_clean(refused);
			(void)putchar('\n');
		}
		(void)printf("[k]eep all  [u]ndo all: ");
		(void)fflush(stdout);
		keep = fgets(line, sizeof line, stdin) && !strcmp(line, "k\n");
		(void)putchar('\n');
	}
	for (size_t i = 0; i < c.n; i++) {
		npicked += keep && c.v[i].picked;
		nreplaced += keep && c.v[i].picked && c.v[i].kind != NEW;
	}
	if (npicked)
		keep_picked(&run, &c, old);
	(void)printf("kept %zu, undid %zu.\n", npicked, c.n - npicked);
	if (nreplaced) {
		(void)printf("the old versions are in ");
		put_path(old);
	}
	if (npicked < c.n) {
		(void)printf("what you undid is in ");
		put_path(run.upper);
	}
	for (size_t i = 0; i < c.n; i++)
		free(c.v[i].path);
	free(c.v);
	return 0;
}
