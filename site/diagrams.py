#!/usr/bin/env python3
"""Draws the diagrams of the blog into static/diagrams: NAME.svg for wide screens, NAME-tall.svg for phones."""
import html
import os

OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'static/diagrams')
INK, CARD = '#33302b', '#fffdf7'
COLORS = {'coral': ('#ff9a76', '#ffb3a7'), 'sun': ('#ffd23f', '#ffe48a'), 'sky': ('#5cc8ff', '#8fe3ff'), 'lime': ('#a5e65a', '#cdf28a')}


class Drawing:
    def __init__(self, width, title):
        self.width, self.title, self.parts = width, title, []

    def box(self, x, y, w, h, fill, rx=12):
        fill = f'url(#{fill})' if fill in COLORS else fill
        self.parts.append(f'<rect x="{x:g}" y="{y:g}" width="{w:g}" height="{h:g}" rx="{rx}" fill="{fill}"/>')

    def text(self, x, y, text, size=14.5, weight=400, anchor='middle'):
        self.parts.append(f'<text x="{x:g}" y="{y:g}" font-size="{size}" font-weight="{weight}" text-anchor="{anchor}">{html.escape(text)}</text>')

    def card(self, x, y, w, h, fill, title, *lines, size=18):
        self.box(x, y, w, h, fill)
        top = y + h / 2 - len(lines) * 9.5 + size * .35
        self.text(x + w / 2, top, title, size, 700)
        for i, line in enumerate(lines):
            self.text(x + w / 2, top + 20 + i * 19, line)

    def arrow(self, x1, y1, x2, y2, both=False):
        start = ' marker-start="url(#a)"' if both else ''
        self.parts.append(f'<path d="M{x1:g} {y1:g}L{x2:g} {y2:g}" stroke="{INK}" stroke-width="2.2" marker-end="url(#a)"{start}/>')

    def save(self, name, height):
        shades = ''.join(f'<linearGradient id="{n}"><stop stop-color="{a}"/><stop offset="1" stop-color="{b}"/></linearGradient>' for n, (a, b) in COLORS.items())
        with open(os.path.join(OUT, name + '.svg'), 'w') as f:
            f.write(f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {self.width} {height:g}" width="{self.width}" height="{height:g}" '
                    f'''fill="{INK}" font-family="-apple-system,BlinkMacSystemFont,'Segoe UI',Roboto,Helvetica,Arial,sans-serif">'''
                    f'<title>{html.escape(self.title)}</title><defs>{shades}<marker id="a" viewBox="0 0 10 10" refX="8" refY="5" markerWidth="6" markerHeight="6" '
                    f'orient="auto-start-reverse"><path d="M0 0L10 5L0 10z"/></marker></defs>\n'
                    f'<rect width="{self.width}" height="{height:g}" rx="16" fill="#fff9ec"/>\n' + '\n'.join(self.parts) + '\n</svg>\n')


def architecture():
    title = 'PocketNT from top to bottom: programs, Windows\u2019 DLLs, system calls, PocketNT, and below it Android, Linux (beta) or macOS (beta)'
    layers = [
        ('coral', 'Programs', 'unmodified', ['Explorer', 'PowerShell', 'Firefox', 'LibreOffice', '.NET', 'your own'], None),
        ('sun', 'Windows\u2019 DLLs', 'Microsoft\u2019s', ['ntdll', 'kernel32', 'user32', 'd3d11', 'shell32', '\u2026'], 'system calls, caught with seccomp'),
        ('sky', 'PocketNT', 'our kernel', ['Memory', 'Processes', 'Files', 'Messages', 'Network', 'Registry', 'Windows', 'GDI', 'Direct3D', 'Sound', 'Shell', 'Security'],
         'ordinary processes, without root'),
    ]
    hosts = [
        ('Android', '', 'phones and tablets, ARM64', ['Linux', 'Vulkan', 'AAudio']),
        ('Linux', 'Beta', 'computers, ARM64 and x64', ['Linux', 'Vulkan', 'PipeWire']),
        ('macOS', 'Beta', 'Macs with an Apple chip', ['Linux VM', 'Metal', 'Audio']),
    ]
    for tall in (False, True):
        d = Drawing(400 if tall else 800, title)
        y = 16
        for color, name, about, chips, below in layers:
            columns, left, top = (3, 28, 42) if tall else (6, 174, 12)
            rows = -(-len(chips) // columns)
            w = (d.width - 28 - left - (columns - 1) * 8) / columns
            h = top + rows * 46 + 4
            d.box(16, y, d.width - 32, h, color, 16)
            if tall:
                d.text(30, y + 28, name, 19, 700, 'start')
                d.text(d.width - 30, y + 28, about, 14.5, 400, 'end')
            else:
                d.text(30, y + h / 2 - 1, name, 18, 700, 'start')
                d.text(30, y + h / 2 + 19, about, 14.5, 400, 'start')
            for i, chip in enumerate(chips):
                x = left + i % columns * (w + 8)
                d.box(x, y + top + i // columns * 46, w, 38, CARD, 9)
                d.text(x + w / 2, y + top + i // columns * 46 + 24, chip, 15, 600)
            y += h
            if below:
                d.arrow(d.width / 2 - 150, y + 4, d.width / 2 - 150, y + 32, True)
                d.arrow(d.width / 2 + 150, y + 4, d.width / 2 + 150, y + 32, True)
                d.text(d.width / 2, y + 23, below, 15, 600)
                y += 36
            else:
                y += 10
        w = d.width - 32 if tall else (d.width - 32 - 20) / 3
        for i, (name, stage, about, chips) in enumerate(hosts):
            x, top = (16, y + i * 114) if tall else (16 + i * (w + 10), y)
            d.box(x, top, w, 106, 'lime', 16)
            d.text(x + 14, top + 28, name, 18, 700, 'start')
            if stage:
                d.box(x + 80, top + 12, 48, 22, 'sun', 11)
                d.text(x + 104, top + 28, stage, 13.5, 700)
            d.text(x + 14, top + 48, about, 14.5, 400, 'start')
            chip = (w - 20 - 12) / 3
            for j, text in enumerate(chips):
                d.box(x + 10 + j * (chip + 6), top + 60, chip, 36, CARD, 9)
                d.text(x + 10 + j * (chip + 6) + chip / 2, top + 83, text, 13.5, 600)
        y += 3 * 114 - 8 if tall else 106
        d.save('architecture' + '-tall' * tall, y + 16)


def syscall():
    title = 'The way of a system call: Notepad, kernel32, ntdll, svc, seccomp, PocketNT\u2019s handler, Linux, and back'
    ours = [('SIGSYS handler', 'saves the registers,', 'looks the number up'), ('NtCreateFile', 'our own: paths, rights,', 'share modes, handles'), ('Linux', 'openat, fcntl, \u2026')]
    theirs = [('Notepad', 'wants to open a file'), ('kernel32', 'CreateFileW'), ('ntdll', 'NtCreateFile:', 'svc, number in x8')]
    d = Drawing(800, title)
    xs = (32, 291, 550)
    d.box(16, 16, 768, 142, 'coral', 16)
    d.text(32, 43, 'Windows code, on the phone\u2019s processor', 16, 700, 'start')
    d.box(16, 212, 768, 142, 'lime', 16)
    d.text(32, 239, 'PocketNT, in the same process', 16, 700, 'start')
    for i in range(3):
        d.card(xs[i], 56, 218, 88, CARD, *theirs[i])
        d.card(xs[i], 252, 218, 88, CARD, *ours[2 - i])
        if i < 2:
            d.arrow(xs[i] + 222, 100, xs[i + 1] - 4, 100)
            d.arrow(xs[i] + 222, 296, xs[i + 1] - 4, 296, True)
    d.arrow(690, 148, 690, 248)
    d.text(700, 190, 'seccomp', 15, 600, 'start')
    d.arrow(606, 248, 606, 148)
    d.text(596, 190, 'the answer, in x0', 15, 600, 'end')
    d.save('syscall', 370)

    d = Drawing(400, title)
    d.box(16, 16, 368, 288, 'coral', 16)
    d.text(32, 43, 'Windows code', 16, 700, 'start')
    d.box(16, 360, 368, 320, 'lime', 16)
    d.text(32, 387, 'PocketNT', 16, 700, 'start')
    y = 56
    for i, (card, h) in enumerate(zip(theirs, (60, 60, 76))):
        d.card(32, y, 336, h, CARD, *card)
        if i < 2:
            d.arrow(200, y + h + 3, 200, y + h + 17)
        y += h + 20
    d.arrow(140, 294, 140, 398)
    d.text(152, 338, 'seccomp', 15, 600, 'start')
    d.arrow(236, 398, 236, 294)
    d.text(248, 338, 'the answer, in x0', 15, 600, 'start')
    y = 402
    for i, (card, h) in enumerate(zip(ours, (78, 78, 60))):
        d.card(32, y, 336, h, CARD, *card)
        if i < 2:
            d.arrow(200, y + h + 2, 200, y + h + 20, True)
        y += h + 22
    d.save('syscall-tall', 696)


def shared_images():
    title = 'Loaded the simple way, each process has a copy of user32.dll; with shared images all of them map one file'
    names = ('Explorer', 'Notepad', 'Taskbar')

    def simple(d, x, y):
        d.text(x + 184, y + 20, 'A DLL loaded the simple way', 17, 700)
        for i, n in enumerate(names):
            top = y + 38 + i * 68
            d.box(x, top, 368, 58, 'coral')
            d.text(x + 16, top + 35, n, 17, 700, 'start')
            d.box(x + 112, top + 9, 246, 40, CARD, 9)
            d.text(x + 235, top + 34, 'user32.dll, its own copy', 15, 600)
        d.box(x, y + 246, 368, 44, CARD)
        d.text(x + 184, y + 274, 'the desktop: 620 MB', 18, 700)

    def shared(d, x, y):
        d.text(x + 184, y + 20, 'One copy, laid out as in memory', 17, 700)
        for i, n in enumerate(names):
            top = y + 38 + i * 68
            d.box(x, top, 130, 58, 'lime')
            d.text(x + 65, top + 35, n, 17, 700)
            d.arrow(x + 134, top + 29, x + 188, y + 135 + (i - 1) * 14)
        d.card(x + 194, y + 72, 174, 126, 'sun', 'user32.dll', 'one file, one address,', 'in memory once')
        d.box(x, y + 246, 368, 44, CARD)
        d.text(x + 184, y + 274, 'the desktop: 255 MB', 18, 700)

    d = Drawing(800, title)
    simple(d, 16, 16)
    shared(d, 416, 16)
    d.save('shared-images', 322)
    d = Drawing(400, title)
    simple(d, 16, 16)
    shared(d, 16, 336)
    d.save('shared-images-tall', 642)


def windows():
    title = 'Programs draw into surfaces in shared memory, the session host puts them together, the app shows the picture'
    d = Drawing(800, title)
    for i, n in enumerate(('Notepad', 'Paint.NET', 'Taskbar')):
        y = 16 + i * 78
        d.card(16, y, 140, 66, 'coral', n, 'a process')
        d.arrow(160, y + 33, 192, y + 33)
        d.box(196, y + 6, 124, 54, 'sun')
        d.text(258, y + 38, 'its surface', 15, 600)
        d.arrow(324, y + 33, 382, 127 + (i - 1) * 16)
    d.text(196, 268, 'in memory that all share', 14.5, 400, 'start')
    d.card(388, 76, 178, 102, 'lime', 'Session host', 'puts the surfaces', 'together')
    d.arrow(570, 127, 602, 127, True)
    d.card(606, 62, 178, 130, 'sky', 'The app', 'shows the picture,', 'hands back', 'touch and keys')
    d.save('windows', 284)

    d = Drawing(400, title)
    for i, n in enumerate(('Notepad', 'Paint.NET', 'Taskbar')):
        x = 16 + i * 126
        d.card(x, 16, 116, 64, 'coral', n, 'a process', size=17)
        d.arrow(x + 58, 84, x + 58, 104)
        d.box(x, 108, 116, 48, 'sun')
        d.text(x + 58, 137, 'its surface', 15, 600)
        d.arrow(x + 58, 184, 200 + (i - 1) * 60, 212)
    d.text(200, 176, 'in memory that all of them share', 14.5)
    d.card(16, 216, 368, 70, 'lime', 'Session host', 'puts the surfaces together')
    d.arrow(200, 290, 200, 314, True)
    d.card(16, 318, 368, 86, 'sky', 'The app', 'shows the picture,', 'hands back touch and keys')
    d.save('windows-tall', 420)


def graphics():
    title = 'Direct3D on the phone: the program, Microsoft\u2019s d3d11.dll, our display driver, shared memory, our Vulkan process, the GPU'
    steps = [('coral', 'Program', 'draws a', 'triangle'), ('sun', 'd3d11.dll', 'Microsoft\u2019s', 'runtime'), ('lime', 'pntd3d.dll', 'our driver', 'writes commands'),
             ('lime', 'pntgpu', 'our process', 'speaks Vulkan'), ('sky', 'GPU', 'the phone\u2019s', 'Vulkan driver')]
    d = Drawing(800, title)
    for i, (color, *card) in enumerate(steps):
        x = 16 + i * 158
        d.card(x, 16, 136, 100, color, *card)
        if i in (0, 1, 3):
            d.arrow(x + 138, 66, x + 156, 66)
    d.box(238, 158, 480, 62, '#fff')
    d.text(478, 184, 'a ring and Vulkan memory, mapped in both', 16, 600)
    d.text(478, 205, 'nothing is copied, and no call for each command')
    d.arrow(400, 120, 400, 154)
    d.arrow(558, 154, 558, 120)
    d.save('graphics', 236)

    d = Drawing(400, title)
    y = 16
    flat = [('coral', 'Program', 'draws a triangle'), ('sun', 'd3d11.dll', 'Microsoft\u2019s runtime'), ('lime', 'pntd3d.dll', 'our display driver writes commands'),
            ('#fff', 'A ring and Vulkan memory', 'mapped in both, so nothing is copied'), ('lime', 'pntgpu', 'our Android process speaks Vulkan'), ('sky', 'GPU', 'the phone\u2019s Vulkan driver')]
    for i, (color, *card) in enumerate(flat):
        d.card(16, y, 368, 62, color, *card, size=17)
        y += 62
        if i < 5:
            d.arrow(200, y + 4, 200, y + 20)
            y += 24
    d.save('graphics-tall', y + 16)


for draw in (architecture, syscall, shared_images, windows, graphics):
    draw()
