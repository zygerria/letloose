/* What the command changed, and making the picked part of it real */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/xattr.h>
#include <unistd.h>

#include "letloose.h"

static unsigned long nnew, nchanged, ndeleted, nunread;
static int silent;

static void show(const char *what, const char *path)
{
	if (silent)
		return;
	(void)printf("  %-8s ", what);
	put_clean(path);
	(void)putchar('\n');
}

static int same_link(int a, int b, const char *name)
{
	char x[PATH_MAX], y[PATH_MAX];
	ssize_t n = readlinkat(a, name, x, sizeof x), m = readlinkat(b, name, y, sizeof y);

	return n >= 0 && n == m && !memcmp(x, y, (size_t)n);
}

/* Anything that can't be read counts as different */
static int same_content(int a, int b, const char *name)
{
	char x[16384], y[16384];
	int same = 0;
	FILE *g = NULL, *f = NULL;
	int fa = openat(a, name, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
	int fb = openat(b, name, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);

	if (fa < 0 || fb < 0)
		goto out;
	f = fdopen(fa, "r");
	if (!f)
		goto out;
	fa = -1;
	g = fdopen(fb, "r");
	if (!g)
		goto out;
	fb = -1;
	for (;;) {
		size_t n = fread(x, 1, sizeof x, f), m = fread(y, 1, sizeof y, g);

		if (n != m || memcmp(x, y, n) || ferror(f) || ferror(g))
			goto out;
		if (n < sizeof x)
			break;
	}
	same = 1;
out:
	if (f)
		(void)fclose(f);
	if (g)
		(void)fclose(g);
	if (fa >= 0)
		(void)close(fa);
	if (fb >= 0)
		(void)close(fb);
	return same;
}

/* How OverlayFS notes that a file from the real folder is gone */
static int is_whiteout(const struct stat *st)
{
	return S_ISCHR(st->st_mode) && !st->st_rdev;
}

/* A folder made anew where an old one was: nothing of the old one shows through */
static int is_opaque(int dir)
{
	char c;

	return fgetxattr(dir, "user.overlay.opaque", &c, 1) == 1 && c == 'y';
}

static int open_sub(int dir, const char *name)
{
	return openat(dir, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
}

/* Calls fn for each name in dir */
static void each(int dir, const char *path, void (*fn)(const char *name, const char *path, const int *arg), const int *arg)
{
	char sub[PATH_MAX];
	struct dirent *e;
	int fd = open_sub(dir, ".");
	DIR *d = fd < 0 ? NULL : fdopendir(fd);

	if (!d)
		die("reading folder %s", *path ? path : ".");
	while ((errno = 0, e = readdir(d))) {
		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
			continue;
		if (*path)
			join(sub, path, e->d_name);
		else
			(void)snprintf(sub, sizeof sub, "%s", e->d_name);
		fn(e->d_name, sub, arg);
	}
	if (errno)
		die("reading folder %s", *path ? path : ".");
	(void)closedir(d);
}

static void compare(int old, int upper, int hidden, const char *path);

/* arg: the real folder, the changes to it (-1 for none, never both), and whether
 * the changes hide all of the real one. That goes for every folder below, too, but
 * OverlayFS only notes it on the top one. */
static void compare_entry(const char *name, const char *path, const int *arg)
{
	int old = arg[0], upper = arg[1];
	struct stat o, n;
	int was = old >= 0 && !fstatat(old, name, &o, AT_SYMLINK_NOFOLLOW);
	int is = upper >= 0 && !fstatat(upper, name, &n, AT_SYMLINK_NOFOLLOW);

	if (is && is_whiteout(&n)) {
		is = 0;
		if (!was)	/* never seen in practice, and keeping doesn't know it */
			nunread++;
	}
	if (was && !is) {
		ndeleted++;
		show("deleted", path);
	} else if (is && !was) {
		nnew++;
		show("new", path);
	} else if (was && is) {
		int changed = o.st_mode != n.st_mode;

		if (!changed && S_ISREG(o.st_mode))
			changed = o.st_size != n.st_size || !same_content(old, upper, name);
		else if (!changed && S_ISLNK(o.st_mode))
			changed = !same_link(old, upper, name);
		if (changed) {
			nchanged++;
			show("changed", path);
		}
	}
	/* go into folders on either side, so every file is named */
	int od = was && S_ISDIR(o.st_mode) ? open_sub(old, name) : -1;
	int nd = is && S_ISDIR(n.st_mode) ? open_sub(upper, name) : -1;

	if ((was && S_ISDIR(o.st_mode) && od < 0) || (is && S_ISDIR(n.st_mode) && nd < 0)) {
		nunread++;
		show("unread", path);
	} else if (od >= 0 || nd >= 0) {
		compare(od, nd, arg[2], path);
	}
	if (od >= 0)
		(void)close(od);
	if (nd >= 0)
		(void)close(nd);
}

/* For what only the real folder has */
static void compare_rest(const char *name, const char *path, const int *arg)
{
	struct stat st;

	if (arg[1] < 0 || fstatat(arg[1], name, &st, AT_SYMLINK_NOFOLLOW))
		compare_entry(name, path, arg);
}

static void compare(int old, int upper, int hidden, const char *path)
{
	int arg[3] = { old, upper, hidden || upper < 0 || is_opaque(upper) };

	if (upper >= 0)
		each(upper, path, compare_entry, arg);
	if (old >= 0 && arg[2])
		each(old, path, compare_rest, arg);
}

void print_names(const struct run *run)
{
	int old = open_dir(run->folder), upper = open_dir(run->upper);

	compare(old, upper, 0, "");
	(void)printf("\n%lu new, %lu changed, %lu deleted\n", nnew, nchanged, ndeleted);
	(void)close(old);
	(void)close(upper);
}

/* ---- changes to pick from ---- */

/* A repository is kept or undone as a whole, as half of one is a broken one: for
 * anything in a .git folder, this is the length of the path to that folder. */
static size_t unit_length(const char *path)
{
	for (const char *p = path; (p = strstr(p, ".git/")); p++)
		if (p == path || p[-1] == '/')
			return (size_t)(p - path) + 4;
	return strlen(path);
}

/* files: how many are in it, for a folder. partial: only some of it changed. */
static void add(struct changes *c, enum kind kind, const char *path, int is_dir, unsigned long files, int partial)
{
	size_t len = unit_length(path);

	if (path[len]) {
		struct change *last = c->n ? &c->v[c->n - 1] : NULL;

		/* all of one folder comes in a row */
		if (last && strlen(last->path) == len && !strncmp(last->path, path, len)) {
			last->files += files ? files : 1;
			return;
		}
		kind = CHANGED;
		is_dir = partial = 1;
		files = files ? files : 1;
	}
	if (c->n == c->cap) {
		size_t cap = c->cap ? c->cap * 2 : 64;
		struct change *v = reallocarray(c->v, cap, sizeof *v);

		if (!v)
			die("out of memory for %zu changes", cap);
		c->v = v;
		c->cap = cap;
	}
	c->v[c->n] = (struct change){
		.kind = kind, .path = strndup(path, len), .is_dir = is_dir, .files = files, .partial = partial, .picked = 1,
	};
	if (!c->v[c->n].path)
		die("out of memory for %s", path);
	c->n++;
}

static struct changes *found;
static unsigned long counted;

static void count_entry(const char *name, const char *path, const int *arg)
{
	int sub = open_sub(arg[0], name);

	if (sub < 0) {
		counted++;
		return;
	}
	each(sub, path, count_entry, &sub);
	(void)close(sub);
}

static unsigned long count(int dir, const char *name, const char *path)
{
	int sub = open_sub(dir, name);

	counted = 0;
	if (sub >= 0) {
		each(sub, path, count_entry, &sub);
		(void)close(sub);
	}
	return counted;
}

/* Goes through the same steps as apply_entry below: one change here is one there */
static void find_entry(const char *name, const char *path, const int *arg)
{
	int real = arg[0], upper = arg[1];
	struct stat r, u;
	int was = !fstatat(real, name, &r, AT_SYMLINK_NOFOLLOW);

	if (fstatat(upper, name, &u, AT_SYMLINK_NOFOLLOW))
		die("%s", path);
	if (is_whiteout(&u)) {
		if (was)
			add(found, DELETED, path, S_ISDIR(r.st_mode), S_ISDIR(r.st_mode) ? count(real, name, path) : 0, 0);
		return;
	}
	if (was && S_ISDIR(r.st_mode) && S_ISDIR(u.st_mode)) {
		int sub[2] = { open_sub(real, name), open_sub(upper, name) };

		if (sub[0] < 0 || sub[1] < 0)
			die("opening %s", path);
		int anew = is_opaque(sub[1]);

		if (!anew) {
			if (r.st_mode != u.st_mode)
				add(found, CHANGED, path, 1, 0, 1);
			each(sub[1], path, find_entry, sub);
		}
		(void)close(sub[0]);
		(void)close(sub[1]);
		if (!anew)
			return;
	} else if (was && r.st_mode == u.st_mode &&
	    ((S_ISREG(r.st_mode) && r.st_size == u.st_size && same_content(real, upper, name)) ||
	     (S_ISLNK(r.st_mode) && same_link(real, upper, name)))) {
		return;
	}
	add(found, was ? CHANGED : NEW, path, S_ISDIR(u.st_mode), S_ISDIR(u.st_mode) ? count(upper, name, path) : 0, 0);
}

static int by_path(const void *a, const void *b)
{
	return strcmp(((const struct change *)a)->path, ((const struct change *)b)->path);
}

/* Returns how many things couldn't be read. If any, nothing can be kept safely. */
size_t find_changes(const struct run *run, struct changes *c)
{
	int fds[2] = { open_dir(run->folder), open_dir(run->upper) };

	silent = 1;
	nunread = 0;
	compare(fds[0], fds[1], 0, "");
	silent = 0;
	nnew = nchanged = ndeleted = 0;
	if (!nunread) {
		found = c;
		each(fds[1], "", find_entry, fds);
		if (c->n)
			qsort(c->v, c->n, sizeof *c->v, by_path);
	}
	(void)close(fds[0]);
	(void)close(fds[1]);
	return nunread;
}

/* ---- keep ---- */

static int is_picked(const char *path)
{
	char unit[PATH_MAX];
	struct change key = { .path = unit };

	(void)snprintf(unit, sizeof unit, "%.*s", (int)unit_length(path), path);
	const struct change *c = found->n ? bsearch(&key, found->v, found->n, sizeof key, by_path) : NULL;

	return c && c->picked;
}

/* Takes OverlayFS's notes off a file or a whole folder before it becomes real.
 * One that stays behind does no harm, so failing is fine. */
static void strip_notes(const char *name, const char *path, const int *arg)
{
	static const char *const note[] = {
		"user.overlay.opaque", "user.overlay.origin", "user.overlay.impure",
		"user.overlay.nlink", "user.overlay.upper", "user.overlay.uuid",
	};
	char at[PATH_MAX];

	if (snprintf(at, sizeof at, "/proc/self/fd/%d/%s", arg[0], name) < (int)sizeof at)
		for (size_t i = 0; i < sizeof note / sizeof *note; i++)
			(void)lremovexattr(at, note[i]);
	int sub = open_sub(arg[0], name);

	if (sub >= 0) {
		each(sub, path, strip_notes, &sub);
		(void)close(sub);
	}
}

/* arg: the real folder, the changes, and where replaced things go. Everything is
 * a rename: at any moment each file is whole, in one of the three. */
static void apply_entry(const char *name, const char *path, const int *arg)
{
	int real = arg[0], upper = arg[1], old = arg[2];
	struct stat r, u;
	int was = !fstatat(real, name, &r, AT_SYMLINK_NOFOLLOW);

	if (fstatat(upper, name, &u, AT_SYMLINK_NOFOLLOW))
		die("%s", path);
	if (is_whiteout(&u)) {
		if (was && is_picked(path) && renameat2(real, name, old, name, RENAME_NOREPLACE))
			die("setting aside %s", path);
		return;
	}
	if (was && S_ISDIR(r.st_mode) && S_ISDIR(u.st_mode)) {
		int sub[3] = { open_sub(real, name), open_sub(upper, name), -1 };

		if (sub[0] < 0 || sub[1] < 0)
			die("opening %s", path);
		if (!is_opaque(sub[1])) {
			if (mkdirat(old, name, 0700) || (sub[2] = open_sub(old, name)) < 0)
				die("a place for what %s had", path);
			each(sub[1], path, apply_entry, sub);
			if (r.st_mode != u.st_mode && is_picked(path) && fchmod(sub[0], u.st_mode & 07777))
				die("changing the mode of %s", path);
			for (int i = 0; i < 3; i++)
				(void)close(sub[i]);
			return;
		}
		(void)close(sub[0]);
		(void)close(sub[1]);
	}
	if (!is_picked(path))
		return;
	strip_notes(name, path, &upper);
	if (!was) {
		if (renameat2(upper, name, real, name, RENAME_NOREPLACE))
			die("putting %s in place", path);
	} else if (renameat2(upper, name, real, name, RENAME_EXCHANGE) ||
	    renameat2(upper, name, old, name, RENAME_NOREPLACE)) {
		die("replacing %s", path);
	}
}

/* old is set to where the replaced things went */
void keep_picked(const struct run *run, const struct changes *c, char old[PATH_MAX])
{
	struct changes all = *c;

	join(old, run->dir, "replaced");
	if (mkdir(old, 0700))
		die("%s", old);
	int fds[3] = { open_dir(run->folder), open_dir(run->upper), open_dir(old) };

	found = &all;
	each(fds[1], "", apply_entry, fds);
	for (int i = 0; i < 3; i++)
		(void)close(fds[i]);
}
