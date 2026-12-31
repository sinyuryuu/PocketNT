import React from 'react';
import Head from '@docusaurus/Head';
import Link from '@docusaurus/Link';
import Layout from '@theme/Layout';
import Video from '@site/src/components/Video';
import styles from './index.module.css';

const github = 'https://github.com/everettjf/PocketNT';

function Picture({name, alt, height = 717, children}: {name: string; alt: string; height?: number; children: React.ReactNode}) {
  return (
    <figure className={styles.figure}>
      <a href={`/images/${name}.jpg`} target="_blank">
        <img loading="lazy" src={`/images/${name}.jpg`} width={1600} height={height} alt={alt} />
      </a>
      <figcaption>{children}</figcaption>
    </figure>
  );
}

export default function Home() {
  return (
    <Layout description="PocketNT is a user-mode NT kernel. It runs unmodified Windows programs on Android phones and tablets, and in beta on computers with Linux and on Macs: ARM64 natively, x64 and 32-bit x86 too.">
      <Head>
        <title>PocketNT: Windows programs on Android, Linux and Mac</title>
      </Head>
      <div className={styles.wrap}>
        <header>
          <h1 className={styles.title}>Windows programs on Android, Linux and Mac</h1>
          <p className={styles.lead}>
            PocketNT is an NT kernel that runs as an ordinary Android app, without a virtual machine. ARM64 programs run on the
            phone's own processor as they are. Programs for Intel and AMD (x64, and 32-bit x86) run too, with Prism, the translator
            that Windows 11 for Arm brings. Linux and Mac are in beta, new in version 0.5.0.
          </p>
          <div className={styles.go}>
            <Link className={styles.main} to={`${github}/releases/latest`}>Download the APK</Link>
            <Link to="/docs/install">How to install it</Link>
            <Link to="/blog/how-pocketnt-works">How it works</Link>
          </div>
          <div className={styles.phone}>
            <img src="/images/start.jpg" width={1600} height={717} alt="A Windows desktop on a phone, with the Start menu open: File Explorer, Notepad, Command Prompt, Task Manager, Registry Editor and a list of programs" />
          </div>
        </header>
        <main>
          <section id="systems">
            <h2>One kernel, three systems</h2>
            <div className={styles.systems}>
              <div>
                <h3>Android</h3>
                <p>Phones and tablets with an arm64 processor and Android 10 or later. No root, no computer.</p>
                <p><Link to="/docs/install">Install it</Link></p>
              </div>
              <div>
                <h3>Linux <span className={styles.beta}>Beta</span></h3>
                <p>Computers with ARM64 or x64. No root and no virtual machine. On x64, programs for x64 and x86 need no translator.</p>
                <p><Link to="/docs/linux">PocketNT on Linux</Link></p>
              </div>
              <div>
                <h3>macOS <span className={styles.beta}>Beta</span></h3>
                <p>Macs with an Apple chip, drawing with their GPU. PocketNT brings the Linux that it needs, 8 MB in a small virtual machine.</p>
                <p><Link to="/docs/macos">PocketNT on a Mac</Link></p>
              </div>
            </div>
            <div className={styles.two}>
              <Picture name="linux" height={900} alt="Ubuntu with a window in which the Windows desktop has File Explorer open">The Windows desktop in a window on Ubuntu.</Picture>
              <Picture name="mac-game" height={900} alt="A window on a Mac desktop in which SuperTuxKart runs: a kart on a sandy track">SuperTuxKart for Windows on a Mac's GPU. The desktop around the window is drawn.</Picture>
            </div>
            <p>
              On computers, <code>cmd.exe</code>, PowerShell and other console programs run in the terminal, too. The downloads
              for all three systems are on <Link to={`${github}/releases/latest`}>the page of the latest version</Link>.
            </p>
          </section>

          <section id="video">
            <h2>See it run</h2>
            <Video />
          </section>

          <section id="how" className={styles.two}>
            <div>
              <h2>The DLLs are Microsoft's. The kernel is not.</h2>
              <p>
                A phone and a Windows on Arm laptop have the same kind of processor. What a Windows program lacks on Android, and on
                Linux, is the kernel it calls: for memory, files, windows, and everything else.
              </p>
              <p>
                PocketNT is that kernel. It loads the program and Windows' own DLLs into an ordinary process, catches each system
                call they make, and answers it.
              </p>
              <p>Every Windows process is a Linux process, on a phone an Android one. Direct3D 11 and OpenGL draw through the Vulkan driver, on a Mac through Metal.</p>
              <p>
                <Link to="/blog/how-pocketnt-works">The ideas behind it</Link>, or <Link to="/docs/architecture">the architecture, part by part</Link>
              </p>
            </div>
            <div className={styles.stack}>
              <div><strong>A Windows program</strong><span>unmodified, ARM64, x64 or x86</span></div>
              <div><strong>Windows' own DLLs</strong><span>ntdll, kernel32, user32, d3d11 and the rest</span></div>
              <div className={styles.cross}>system calls, caught with seccomp</div>
              <div className={styles.ours}><strong>PocketNT</strong><span>NT kernel, window manager, GDI, graphics and sound drivers</span></div>
              <div><strong>Android, Linux or macOS</strong><span>Linux kernel, Vulkan or Metal; the last two in beta</span></div>
            </div>
          </section>

          <section>
            <h2>Programs you know</h2>
            <p>All on a phone. The first two are x64 programs, the others ARM64.</p>
            <div className={styles.two}>
              <Picture name="calc-x64" alt="LibreOffice Calc with a table of sales by month and a chart">LibreOffice Calc, its x64 version.</Picture>
              <Picture name="audacity-x64" alt="Audacity 4 playing a stereo track">Audacity 4, for x64, with sound.</Picture>
              <Picture name="firefox" alt="Firefox showing the website of PocketNT">Firefox. Microsoft Edge runs too.</Picture>
              <Picture name="vscode" alt="Visual Studio Code with a small web server in JavaScript">Visual Studio Code, an Electron program.</Picture>
              <Picture name="libreoffice" alt="LibreOffice Writer with a short letter">LibreOffice Writer, installed from its MSI package.</Picture>
              <Picture name="paintnet" alt="Paint.NET with a picture, its tools, history, layers and colors">Paint.NET, on a current .NET.</Picture>
            </div>
            <p>
              Git, Node.js, Python, PowerShell 7, 7-Zip, Notepad++, VLC and others are tested,{' '}
              and so are LibreOffice, Audacity, Obsidian and more for x64. <Link to="/software">All tested software</Link>
            </p>
          </section>

          <section>
            <h2>A desktop, and more than one program on it</h2>
            <div className={styles.two}>
              <Picture name="explorer" alt="File Explorer with its ribbon and the folders Desktop, Documents, Downloads, Pictures, Music and Videos">File Explorer: copy, move, rename, undo, the Recycle Bin.</Picture>
              <Picture name="switcher" alt="The window switcher with thumbnails of PowerShell, Task Manager and File Explorer">PocketNT's own taskbar and window switcher.</Picture>
            </div>
            <p>
              On the phone, one finger scrolls and two zoom, the keyboard comes when you tap a text field, and any program can have
              an Android window of its own, with an icon on the Home screen.
            </p>
          </section>

          <section id="install" className={styles.two}>
            <div>
              <h2>Install it with nothing but the phone</h2>
              <p>You need an arm64 phone or tablet with Android 10 or later, about 14 GB of free space, and a license for Windows 11.</p>
              <ol>
                <li><Link to={`${github}/releases/latest`}>Download the APK</Link> and open it. Android asks first whether your browser may install apps.</li>
                <li>Choose the language of Windows, one of 19, and accept Microsoft's terms.</li>
                <li>Tap <em>Download and install</em>. The app gets Windows 11 for Arm from Microsoft's server, checks it and installs it.</li>
              </ol>
              <p>The app itself contains no Windows files. <Link to="/docs/windows-image">Where they come from</Link></p>
            </div>
            <Picture name="setup" alt="The setup page with two choices: download Windows from Microsoft, or choose an ESD file">Or bring the file from a computer.</Picture>
          </section>

          <section id="limits">
            <h2>What to know before you try</h2>
            <dl className={styles.limits}>
              <div><dt>Young</dt><dd>The first public version came out on 25 December 2026. Many programs will not start yet.</dd></div>
              <div><dt>Beta on computers</dt><dd>Linux was tried on Ubuntu 24.04, with Mesa's software driver but no real GPU, and the Mac version on a single Mac, with an M6.</dd></div>
              <div><dt>Two phones</dt><dd>It is developed and tested on a Pixel 10 Pro and a Pixel 6. On other phones it depends on what their owners report. <Link to={`${github}/issues`}>Tell us how yours does.</Link></dd></div>
              <div><dt>ARM64 first</dt><dd>On a phone or a Mac, ARM64 programs run best and start faster. x64 and 32-bit programs go through a translator.</dd></div>
              <div><dt>No Store apps</dt><dd>Settings, the Store and other packaged apps do not run.</dd></div>
              <div><dt>Security</dt><dd>Windows programs have the rights of the app and no more, but the walls Windows puts between programs are not enforced. Open only what you trust.</dd></div>
            </dl>
            <p><Link to="/docs/roadmap">The roadmap and all known limits</Link></p>
          </section>
        </main>
      </div>
    </Layout>
  );
}
