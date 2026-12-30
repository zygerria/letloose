# letloose

Let an AI agent do whatever it wants in a folder, then pick what stays.

![an agent fixes a bug and deletes two folders, and only the fix is kept](docs/demo.svg)

(The agent in the recording is a small script, and the waiting is cut short.)

The agents are at their best when you stop answering "may I run this?" every ten
seconds. They're also at their worst then. This is the skip-all-permissions mode
without the part where it eats your files:

```sh
cd my-project
letloose claude --dangerously-skip-permissions
```

It works like it always does. But it works on a see-through copy of the folder, and
when it's done you get a list of all it did. Untick what you don't like, press enter,
and only the rest becomes real. Not sure about something? `d` shows the diff.

It isn't only for agents. `letloose make install-weird-thing` or
`letloose ./script-from-the-internet.sh` work just as well.

## Install

You need Linux 6.2 or newer and a C compiler. There are no other dependencies.

```sh
make
sudo make install
```

On Ubuntu, do the two steps in [letloose.apparmor](letloose.apparmor), too. If
something it needs is missing, letloose says so and doesn't run the command at all.

## What it can and can't touch

- **The folder**: anything. None of it is real until you say so.
- **Your other files**: it can read them, but not change them.
- **The network**: only what it needs. `claude` and `codex` can reach their own
  servers, and you add others by name: `letloose -n registry.npmjs.org claude`.
  What was blocked is on the list at the end.
- **Your login**: agents get a home folder of their own, so you log in once more the
  first time. It's kept in `~/.local/state/letloose/home`.

All of `.git` counts as one change, because half a commit is a broken repository.

Nothing gets deleted, not even what you undo. Each run keeps the old versions and the
undone changes in `~/.local/state/letloose`, by date. Clear that out when you like.

## What it won't save you from

- It can read your files, and send them to the servers it can reach. If there's
  something an agent must never see, this is not enough.
- What it does online stays done.
- What it leaves in its own home folder isn't on the list.
- A program outside that listens on a socket somewhere in your home folder can still
  be talked to. Those in `/run` and `/tmp` can't.
- It's a seat belt for an agent that means well, not a cage for malware.

You can't use it on your whole home folder, or on one in `/tmp`.

## How it works

The folder is an [OverlayFS](https://docs.kernel.org/filesystems/overlayfs.html)
mount in a namespace of its own: reads come from your files, writes go somewhere else.
All the rest is mounted read-only, and [Landlock](https://landlock.io) forbids writing
there a second time, in case I got the first one wrong. The only way to the network is a
small proxy that knows which names are allowed. Keeping a change is a rename, so
each file is always whole.

It's less than 1800 lines of C. No root, no daemon, no containers, no images to download.

## Tests

`make test` runs a few hundred random sessions and checks that keeping, undoing and
picking end up exactly right. If your kernel has no OverlayFS, `make test-standin`
does the same with a stand-in for it.

It's made with Claude Code in mind. Codex should work too, but hasn't been tried yet.

## Thanks

[try](https://github.com/binpash/try) had the idea of running a command first and
deciding later, for shell scripts. [bubblewrap](https://github.com/containers/bubblewrap)
is where to look if you want to know how to build a sandbox without root.

GPL-3.0-or-later
