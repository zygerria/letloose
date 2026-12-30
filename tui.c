/* The screen to pick on. Plain escape codes and the terminal's own colours. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

#include "letloose.h"

#define DIM "\033[2m"
#define BOLD "\033[1m"
#define OFF "\033[0m"

enum key { UP = 256, DOWN, PAGE_UP, PAGE_DOWN, HOME, END, OTHER };

static struct termios before;

static void text(FILE *f, const char *s, size_t columns)
{
	char buf[4 * PATH_MAX];
	size_t used = clean(buf, sizeof buf, s, columns);

	(void)fputs(buf, f);
	(void)fprintf(f, "%*s", (int)(used < columns ? columns - used : 0), "");
}

static void line(FILE *f, const char *what, size_t n)
{
	while (n--)
		(void)fputs(what, f);
}

static void put_screen(const char *s, size_t n)
{
	while (n) {
		ssize_t w = write(1, s, n);

		if (w < 0 && errno == EINTR)
			continue;
		if (w <= 0)
			return;
		s += w;
		n -= (size_t)w;
	}
}

static void put_code(const char *s)
{
	put_screen(s, strlen(s));
}

static size_t list_rows(size_t n)
{
	struct winsize ws;
	size_t rows = !ioctl(1, TIOCGWINSZ, &ws) && ws.ws_row ? ws.ws_row : 24;

	rows = rows > 10 ? rows - 9 : 1;
	return n < rows ? n : rows;
}

static void draw(const struct run *run, const char *command, const char *blocked, const struct changes *c, size_t at, size_t top)
{
	static const char *const word[] = { "new", "changed", "deleted" };
	static const char *const colour[] = { "\033[32m", "\033[33m", "\033[35m" };
	int utf8 = MB_CUR_MAX > 1;
	const char *h = utf8 ? "─" : "-", *v = utf8 ? "│" : "|";
	struct winsize ws;
	size_t cols = !ioctl(1, TIOCGWINSZ, &ws) && ws.ws_col ? ws.ws_col : 80, rows = list_rows(c->n), picked = 0;
	char *out = NULL, note[64], head[PATH_MAX + 64], name[PATH_MAX];
	size_t size = 0;
	FILE *f = open_memstream(&out, &size);

	if (!f)
		die("out of memory");
	cols = cols < 44 ? 44 : cols > 100 ? 100 : cols;
	size_t in = cols - 6;	/* between the frame's sides */

	for (size_t i = 0; i < c->n; i++)
		picked += (size_t)c->v[i].picked;
	size_t used = clean(name, sizeof name, base_name(run->folder), in - 16);

	(void)fprintf(f, "\033[H\033[K\r\n " DIM "%s%s" OFF " letloose " DIM, utf8 ? "╭" : "+", h);
	line(f, h, in - used - 12);
	(void)fprintf(f, " %s %s%s" OFF "\033[K\r\n", name, h, utf8 ? "╮" : "+");
	(void)snprintf(head, sizeof head, "%s is done. what should stay?", command);
	(void)fprintf(f, " " DIM "%s" OFF " ", v);
	text(f, head, in);
	(void)fprintf(f, " " DIM "%s" OFF "\033[K\r\n " DIM "%s%*s%s" OFF "\033[K\r\n", v, v, (int)in + 2, "", v);
	for (size_t i = top; i < top + rows; i++) {
		const struct change *e = &c->v[i];

		*note = 0;
		if (e->is_dir && e->files)
			(void)snprintf(note, sizeof note, "%lu file%s", e->files, e->files == 1 ? "" : "s");
		else if (e->is_dir && e->partial)
			(void)snprintf(note, sizeof note, "permissions");
		else if (e->is_dir)
			(void)snprintf(note, sizeof note, "empty");
		(void)snprintf(name, sizeof name, "%s%s", e->path, e->is_dir ? "/" : "");
		(void)fprintf(f, " " DIM "%s" OFF " %s%s" OFF " ", v, i == at ? BOLD : "", i == at ? (utf8 ? "›" : ">") : " ");
		(void)fprintf(f, "%s%s %-8s" OFF " %s", e->picked ? colour[e->kind] : DIM,
			e->picked ? (utf8 ? "●" : "*") : (utf8 ? "○" : "o"), word[e->kind],
			i == at ? BOLD : e->picked ? "" : DIM);
		text(f, name, in - 13 - (*note ? strlen(note) + 1 : 0));
		(void)fprintf(f, OFF DIM "%s%s %s" OFF "\033[K\r\n", *note ? " " : "", note, v);
	}
	if (*blocked) {
		(void)fprintf(f, " " DIM "%s%*s%s\033[K\r\n %s blocked: ", v, (int)in + 2, "", v, v);
		text(f, blocked, in - 9);
		(void)fprintf(f, " %s" OFF "\033[K\r\n", v);
	}
	int n = snprintf(note, sizeof note, "keeping %zu of %zu", picked, c->n);

	(void)fprintf(f, " " DIM "%s%s " OFF "%s " DIM, utf8 ? "╰" : "+", h, note);
	line(f, h, in - (size_t)n - 1);
	(void)fprintf(f, "%s" OFF "\033[K\r\n", utf8 ? "╯" : "+");
	(void)fprintf(f, "   space" DIM " pick  " OFF "a" DIM " all  " OFF "d" DIM " diff  "
		OFF "enter" DIM " done  " OFF "u" DIM " undo all" OFF "\033[K\033[J");
	if (fclose(f))
		die("out of memory");
	put_screen(out, size);
	free(out);
}

/* One key, or -1 when the terminal is gone, or OTHER when there's nothing to do but
 * draw again. Answers the terminal gives to a command that has ended are skipped. */
static int read_key(void)
{
	enum { PLAIN, ESCAPE, SEQUENCE, STRING, STRING_ESCAPE } state = PLAIN;
	unsigned char c;
	char arg = 0;

	for (;;) {
		ssize_t n = read(0, &c, 1);

		if (n < 0 && errno == EINTR)
			return OTHER;
		if (n <= 0)
			return -1;
		if (state == STRING) {
			state = c == 033 ? STRING_ESCAPE : c == 07 ? PLAIN : STRING;
		} else if (state == STRING_ESCAPE) {
			state = c == '\\' ? PLAIN : STRING;
		} else if (c == 033) {
			state = ESCAPE;
		} else if (state == ESCAPE && (c == '[' || c == 'O')) {
			state = SEQUENCE;
			arg = 0;
		} else if (state == ESCAPE && strchr("P]_^X", c) && c) {
			state = STRING;
		} else if (state == SEQUENCE) {
			if (c < '@') {
				arg = arg ? arg : (char)c;
				continue;
			}
			switch (c) {
			case 'A': return UP;
			case 'B': return DOWN;
			case 'H': return HOME;
			case 'F': return END;
			case '~': return arg == '5' ? PAGE_UP : arg == '6' ? PAGE_DOWN : arg == '1' ? HOME : arg == '4' ? END : OTHER;
			default: state = PLAIN;
			}
		} else {
			return c;
		}
	}
}

static void enter_screen(void)
{
	struct termios raw = before;

	cfmakeraw(&raw);
	(void)tcsetattr(0, TCSAFLUSH, &raw);
	put_code("\033[?1049h\033[?25l");
}

static void leave_screen(void)
{
	put_code("\033[?25h\033[?1049l");
	(void)tcsetattr(0, TCSAFLUSH, &before);
}

/* "diff | less". The command chose the names and the contents, so no shell is used,
 * links aren't followed, and less makes escape codes visible. */
static void show_diff(const struct run *run, const struct change *c)
{
	char a[PATH_MAX], b[PATH_MAX], la[PATH_MAX + 2], lb[PATH_MAX + 2];
	const char *none = "/dev/null";
	struct stat st;
	int p[2];

	join(a, run->folder, c->path);
	join(b, run->upper, c->path);
	(void)snprintf(la, sizeof la, "a/%s", c->path);
	(void)snprintf(lb, sizeof lb, "b/%s", c->path);
	const char *old = c->kind == NEW ? none : a, *new = c->kind == DELETED ? none : b;

	/* a pipe or a device would make diff wait forever */
	for (int i = 0; i < 2; i++) {
		const char *path = i ? new : old;

		if (path != none && (lstat(path, &st) || !(S_ISREG(st.st_mode) || S_ISDIR(st.st_mode) || S_ISLNK(st.st_mode))))
			return;
	}
	if (c->partial || pipe2(p, O_CLOEXEC))
		return;
	leave_screen();
	pid_t diff = fork();

	if (!diff) {
		if (dup2(p[1], 1) < 0 || dup2(p[1], 2) < 0)
			_exit(1);
		if (c->is_dir)	/* -N: what is missing counts as empty */
			(void)execlp("diff", "diff", "-ruN", "--no-dereference", "--", a, b, (char *)NULL);
		else
			(void)execlp("diff", "diff", "-uN", "--no-dereference", "--label", la, "--label", lb, "--", a, b, (char *)NULL);
		(void)fprintf(stderr, "diff: %s\n", strerror(errno));
		_exit(1);
	}
	pid_t less = diff < 0 ? -1 : fork();

	if (!less) {
		if (dup2(p[0], 0) < 0 || setenv("LESS", "", 1) || unsetenv("LESSOPEN"))
			_exit(1);
		(void)execlp("less", "less", (char *)NULL);
		(void)execlp("more", "more", (char *)NULL);
		_exit(1);
	}
	(void)close(p[0]);
	(void)close(p[1]);
	while (diff > 0 && waitpid(diff, NULL, 0) < 0 && errno == EINTR)
		;
	while (less > 0 && waitpid(less, NULL, 0) < 0 && errno == EINTR)
		;
	enter_screen();
}

int pick(const struct run *run, const char *command, const char *blocked, struct changes *c)
{
	size_t at = 0, top = 0;
	int answer = -1;

	if (tcgetattr(0, &before))
		die("reading the terminal's settings");
	/* modes the command may have left on: mouse, focus, paste, keyboard, colours */
	put_code("\033[?1000l\033[?1002l\033[?1003l\033[?1006l\033[?1004l\033[?2004l\033[<u\033[>4;0m\033[0m");
	enter_screen();
	while (answer < 0) {
		size_t rows = list_rows(c->n);

		if (at < top)
			top = at;
		if (at >= top + rows)
			top = at - rows + 1;
		if (top + rows > c->n)
			top = c->n - rows;
		draw(run, command, blocked, c, at, top);

		int key = read_key(), all = 1;

		switch (key) {
		case 'k': case UP: at -= at > 0; break;
		case 'j': case DOWN: at += at + 1 < c->n; break;
		case PAGE_UP: at -= at < rows ? at : rows; break;
		case PAGE_DOWN: at = at + rows < c->n ? at + rows : c->n - 1; break;
		case 'g': case HOME: at = 0; break;
		case 'G': case END: at = c->n - 1; break;
		case ' ': c->v[at].picked = !c->v[at].picked; break;
		case 'a':
			for (size_t i = 0; i < c->n; i++)
				all &= c->v[i].picked;
			for (size_t i = 0; i < c->n; i++)
				c->v[i].picked = !all;
			break;
		case 'd': show_diff(run, &c->v[at]); break;
		case '\r': answer = 1; break;
		case 'u': case 'q': case 3: case -1: answer = 0; break;	/* 3 is ctrl-c */
		default: break;
		}
	}
	leave_screen();
	return answer;
}
