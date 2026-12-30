# On an ARM64 computer with Linux

**This is a preview, for the command line only.** PocketNT runs `cmd.exe`, PowerShell and other console programs of Windows on an ordinary
ARM64 Linux, without a virtual machine and without root. What programs print and their exit codes are passed on, so scripts can use them.
There are no windows, no sound and no GPU yet.

It is the kernel of the Android app, the same program file, with a script that installs Windows. The archive is not among the downloads yet;
[development.md](development.md) says how to build it.

## What you need

- A computer with an **ARM64 processor** and Linux with **memory pages of 4 KB**. `getconf PAGESIZE` has to say `4096`. Some systems for
  ARM64 use 16 or 64 KB; Windows cannot run there.
- About **14 GB of free space** while Windows is installed. The download is 6.4 GB of it, and is removed afterwards.
- `curl`, `awk`, `tar` and `sha256sum`, which most systems have.
- A **license for Windows 11**.

The archive contains no Windows. The script gets it from Microsoft, whose license terms apply to it. Whether they allow what you have in mind
is for you to find out. In particular, **it is not settled whether they cover use in CI**, on computers that are not yours.

For a Mac there is [an archive of its own](macos.md). This one also runs in a Linux container or virtual machine on a Mac with an Apple chip. Windows' code reads the processor's cycle counter, at which some
virtual machines there end as a whole, with all that runs in them. PocketNT replaces that instruction in every program and DLL it loads, but not in
code that a program makes or unpacks while it runs. None of what was tried does that.

## Install

```bash
tar -xzf PocketNT-linux-arm64.tar.gz
cd PocketNT-linux-arm64
./setup.sh
```

It says what the computer lacks, asks whether you accept Microsoft's terms, downloads Windows, checks every byte and unpacks what is needed into
`rootfs`. A download that was interrupted goes on where it stopped.

| Option | |
| --- | --- |
| `--accept-license` | does not ask, for scripts. It says that you have a license and accept Microsoft's terms |
| `--language de` | Windows in another language; `./setup.sh --help` lists them |
| `--image FILE` | takes one of [these files](windows-image.md) that you have already |
| `--keep-image` | keeps the downloaded file |
| `--root DIR` | puts Windows somewhere else; `pocketnt --root DIR` or the variable `POCKETNT_ROOT` says so later |

To remove everything, delete the directory. Nothing is written anywhere else.

## Run

```bash
./pocketnt cmd.exe /c ver
./pocketnt powershell.exe -NoProfile -Command "Get-Date"
./pocketnt cmd.exe
./pocketnt /home/me/build/test.exe --verbose
```

A program is a name in the folders of Windows' `PATH`, a path of Windows (`C:\Tools\a.exe`) or a file of Linux. Options of `pocketnt` come before it, all after
it belongs to the program. The first start takes longer, since Windows creates its accounts then.

- **Files.** `C:` is `rootfs`, and `Z:` is `/`, the whole Linux. Programs start in `C:\Users\user`; `--cwd 'Z:\home\me\build'` starts them elsewhere,
  and `--drive D=/home/me` makes a drive of a folder.
- **Exit codes.** Linux has 8 bits for them, Windows 32. The lowest 8 are passed on; if those are 0 and the code is not, it becomes 1. So success and
  failure are never confused.
- **Ctrl+C** goes to every program at the terminal, as in Windows: `ping.exe` prints its statistics and ends, `cmd.exe` stays. A program that does
  not handle it ends with code 58, the lowest 8 bits of Windows' code for it.
- **Variables.** Programs get the environment of Windows, not that of Linux. Set what they need in a command:
  `./pocketnt cmd.exe /c "set CI=1&& test.exe"`.
- **x64 programs** run through Windows' own translator, Prism.
- **Screen.** There is a desktop that nobody sees. `screen.bmp` beside `rootfs` has its picture, which helps with a program that waits in a message box.
- **Log.** `--log k.log -v` writes what the kernel does. Attach it when you
  [report a problem](https://github.com/everettjf/PocketNT/issues/new/choose), and name your distribution and processor.

Time zone, name servers, `/etc/hosts` and trusted certificate authorities are those of the computer.

## Update

Unpack the new archive over the old one, then give Windows the new drivers:

```bash
./setup.sh --update
```

## Where the system has to allow something

Nothing of this needs a change on an ordinary Debian, Ubuntu or Fedora.

- `kernel.yama.ptrace_scope` may be 0 or 1. With 2 or 3, processes cannot work together as those of Windows do, and `pocketnt` says so. Only an
  administrator can change it: `sudo sysctl kernel.yama.ptrace_scope=1`.
- A program that lowers its priority and raises it again stays low, unless the user may do that (`ulimit -e`, set in `/etc/security/limits.conf`).
- `ping.exe` prints "No resources." where users may not send pings. An administrator can allow it:
  `sudo sysctl net.ipv4.ping_group_range="0 2147483647"`.

## What does not work yet

- Windows on your screen, sound and the GPU. Direct3D is drawn with the processor.
- 32-bit programs: the script does not install the part of Windows they need.
- Drivers, and what depends on them.
- Computers with an x64 processor.

The [roadmap](roadmap.md) has the limits that PocketNT has everywhere.
