PREFIX ?= /usr/local
CFLAGS ?= -O2 -g
WARN = -std=c11 -Wall -Wextra -Wshadow
SRC = main.c sandbox.c review.c tui.c util.c
# The tests can replace OverlayFS, for kernels without it. See test/standin.c.
STANDIN = -Wl,--wrap=mount,--wrap=run_locked test/standin.c

letloose: $(SRC) letloose.h
	$(CC) $(CFLAGS) $(WARN) $(LDFLAGS) -o $@ $(SRC)

test/letloose-standin: $(SRC) letloose.h test/standin.c
	$(CC) -g $(WARN) -I. -fsanitize=address,undefined -fno-sanitize-recover=all -o $@ $(SRC) $(STANDIN)

test/letloose-asan: $(SRC) letloose.h
	$(CC) -g $(WARN) -fsanitize=address,undefined -fno-sanitize-recover=all -o $@ $(SRC)

# with the real OverlayFS
test: test/letloose-asan
	test/test.sh test/letloose-asan

test-standin: test/letloose-standin
	test/test.sh test/letloose-standin

install: letloose
	install -D -m 755 letloose $(DESTDIR)$(PREFIX)/bin/letloose

clean:
	rm -f letloose test/letloose-asan test/letloose-standin

.PHONY: test test-standin install clean
