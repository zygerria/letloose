#ifndef LETLOOSE_H
#define LETLOOSE_H

#include <limits.h>
#include <stddef.h>

/* One run's own folder, on the same filesystem as the folder it is about */
struct run {
	char dir[PATH_MAX];
	char folder[PATH_MAX];	/* the real folder */
	char upper[PATH_MAX];	/* what the command changed, as OverlayFS stores it */
	char work[PATH_MAX];	/* OverlayFS's own */
	char home[PATH_MAX];	/* the HOME that all commands share */
};

enum kind { NEW, CHANGED, DELETED };

/* A change that is kept or undone as a whole: a file, or a folder that is
 * new, gone or made anew, with all that is in it */
struct change {
	enum kind kind;
	char *path;
	int is_dir;
	unsigned long files;	/* in it, for a folder */
	int partial;	/* a folder of which only some, or only the mode, changed */
	int picked;
};

struct changes {
	struct change *v;
	size_t n, cap;
};

/* util.c */
void die(const char *fmt, ...) __attribute__((format(printf, 1, 2), noreturn));
void join(char out[PATH_MAX], const char *a, const char *b);
int open_dir(const char *path);
size_t clean(char *out, size_t size, const char *s, size_t columns);
void put_clean(const char *s);
const char *base_name(const char *path);

/* sandbox.c: returns the command's status, or -1 if it was never started.
 * refused gets one line for each address the command wasn't let through to. */
int run_locked(const struct run *run, char **hosts, size_t nhosts, char **cmd, char *refused, size_t size);

/* review.c */
void print_names(const struct run *run);
size_t find_changes(const struct run *run, struct changes *c);
void keep_picked(const struct run *run, const struct changes *c, char old[PATH_MAX]);

/* tui.c: lets the user pick, returns 0 for "undo all" */
int pick(const struct run *run, const char *command, const char *blocked, struct changes *c);

#endif
