#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "letloose.h"

void die(const char *fmt, ...)
{
	int e = errno;
	va_list ap;

	va_start(ap, fmt);
	(void)fputs("letloose: ", stderr);
	(void)vfprintf(stderr, fmt, ap);
	va_end(ap);
	(void)fprintf(stderr, ": %s\n", strerror(e));
	exit(1);
}

void join(char out[PATH_MAX], const char *a, const char *b)
{
	if (snprintf(out, PATH_MAX, "%s/%s", a, b) >= PATH_MAX) {
		errno = ENAMETOOLONG;
		die("%s/%s", a, b);
	}
}

int open_dir(const char *path)
{
	int fd = open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);

	if (fd < 0)
		die("%s", path);
	return fd;
}

/* Reads one character of s. Returns its length and sets its width, or gives 1 and
 * 0 for anything that isn't plainly visible: file names come from the command, and
 * must not be able to fake what we show (escape codes, text that runs backwards). */
static size_t next(const char *s, int *width)
{
	mbstate_t st;
	wchar_t c;

	memset(&st, 0, sizeof st);
	size_t n = mbrtowc(&c, s, MB_CUR_MAX, &st);

	*width = n == (size_t)-1 || n == (size_t)-2 || !n ? 0 : wcwidth(c);
	if (*width > 0)
		return n;
	*width = 0;
	return 1;
}

/* Copies s, made safe to print, into out. If it needs more columns than there are,
 * its start is left out, as the end of a path says more. Returns the columns used. */
size_t clean(char *out, size_t size, const char *s, size_t columns)
{
	size_t total = 0, used = 0, o = 0;
	int w, cut = 0;

	for (const char *p = s; *p; p += next(p, &w))
		total += next(p, &w) && w ? (size_t)w : 1;
	while (*s && total + (size_t)cut > columns) {
		size_t n = next(s, &w);

		cut = 1;
		total -= w ? (size_t)w : 1;
		s += n;
	}
	if (cut && size > 4) {
		o = MB_CUR_MAX > 1 ? 3 : 1;
		memcpy(out, MB_CUR_MAX > 1 ? "…" : "<", o);
		used = 1;
	}
	while (*s) {
		size_t n = next(s, &w);

		if (o + n + 1 > size)
			break;
		if (w)
			memcpy(out + o, s, n);
		else
			out[o] = '?';
		o += n;
		used += w ? (size_t)w : 1;
		s += n;
	}
	out[o] = 0;
	return used;
}

void put_clean(const char *s)
{
	char buf[4 * PATH_MAX];

	(void)clean(buf, sizeof buf, s, SIZE_MAX / 2);
	(void)fputs(buf, stdout);
}

const char *base_name(const char *path)
{
	const char *slash = strrchr(path, '/');

	return slash ? slash + 1 : path;
}
