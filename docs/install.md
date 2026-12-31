# Install

This page is about phones and tablets, where PocketNT needs nothing else: no computer, no adb, no root. For computers there are betas,
with pages of their own: [Linux](linux.md) and [the Mac](macos.md).

## What you need

- An **arm64 phone or tablet with Android 10 or later**. Android's settings say which version it is, under *About phone*.
- About **14 GB of free space**. The download is 6.4 GB of it.
- A **license for Windows 11**.

Phones with memory pages of 16 KB cannot run Windows; the app says so when it starts. The graphics are drawn with the phone's GPU if it
fits, and with the processor if not. The app finds out by itself.

The app contains no Windows files. It gets them from Microsoft.

## Step by step

1. Download the APK from the [releases](https://github.com/everettjf/PocketNT/releases) and open it on the phone.
   Android asks first whether your browser may install apps.
2. Choose the language of Windows, one of 19, and accept Microsoft's terms.
3. Tap *Download and install*. The app downloads Windows from Microsoft's server, checks it and installs it. You can
   use other apps meanwhile, and a download that was interrupted goes on where it stopped.

If you would rather download on a computer, *Copy link* has the address, and *Choose file* takes the file.
[The Windows image](windows-image.md) has the details.

The first start of the desktop takes longer, since Windows creates its accounts then.

## Afterwards

- [How to use it](use.md): touch, keyboard, files, windows of their own
- [Programs that work](programs.md), and how to install each. The website has [a list to search](https://pocketnt.com/software)
- Take a program's ARM64 version where there is one, else the x64 one. 32-bit programs run too, since 0.2.5

## Update

Install the new APK over the old one. Windows, your programs and your files stay. The [changelog](../CHANGELOG.md) says when something new
needs *Install Windows again*.

## If it does not work

Three things that many reports turn out to be:

- **Slow drawing.** Without the phone's GPU, Windows' own software renderer draws. The first lines of a log say `without the GPU` then, and what
  the GPU lacks. That Task Manager shows no GPU does not mean that it is not used.
- **Windows is gone after a while.** Android ended it to get memory back. Close other apps before a browser is opened, and see
  [When Android ends Windows](use.md#when-android-ends-windows).
- **An installer fails.** Many installers are 32-bit programs, also those of 64-bit programs. They need PocketNT 0.2.5 or later, and a Windows
  that was installed with it.

*Help and feedback* → *Report a problem* → *Save and open GitHub* puts a log into the phone's `Download/PocketNT` folder and opens the page for
a new [issue](https://github.com/everettjf/PocketNT/issues/new/choose): attach the file there. PocketNT is developed on two phones, a Pixel 10 Pro and a Pixel 6, so reports from others help most.
Nothing is sent by itself.
