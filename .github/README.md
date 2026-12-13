# powwow

Powwow is a client for playing MUDs in a terminal, with TLS, MCCP and
Unicode.  It saves aliases, actions and other definitions in a file
for each MUD.  The powwow launcher lets you list, edit and start
playing your MUDs.

Powwow also supports the [MUME](https://mume.org) client protocol,
with which you edit and view the texts of MUME in your own editor and
pager, several at once if the editor opens its own window.

## Download

The [latest release](https://github.com/MUME/powwow/releases/latest)
has:

- an installer for Windows, `powwow-VERSION-windows-x64-setup.exe`,
  of powwow and the launcher, which needs Windows Terminal;
- a disk image for macOS on Apple silicon,
  `powwow-VERSION-macos-arm64.dmg`, with an app to drag into
  Applications; macOS asks before opening it the first time, as it
  is not signed by a developer that Apple knows;
- the sources, `powwow-VERSION.tar.gz`.

## Building

Powwow builds on Linux, macOS, FreeBSD and Windows, with WSL2 or
Cygwin.  On Debian and Ubuntu, in a git checkout:

```sh
sudo apt install build-essential pkg-config autoconf automake \
    libgnutls28-dev libncurses-dev zlib1g-dev libpcre2-dev
./autogen.sh
make
sudo make install
```

In a release tarball, run `./configure` instead of `./autogen.sh`.
The [README](../README) tells how to build on the other systems, and
how to build the launcher, the Windows installer and the macOS disk
image.

## Documentation

- [The manual](../doc/powwow.md.in)
- [The changes](../ChangeLog.md) in each release
- [The coding conventions](../AGENTS.md), and how to test, document
  and commit a change

## Bugs

Report bugs as [issues](https://github.com/MUME/powwow/issues), and
send patches as pull requests.  Say how to reproduce the bug, and give
the version of powwow (`powwow --version`), the system and the
configure options.

## License

Powwow is under the GNU General Public License, version 2 or later; see
[COPYING](../COPYING).
