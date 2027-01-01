<div align="center">

<img src="icon/grew.svg" width="112" alt="">

# Grew

**The featherweight file explorer for Windows.**<br>
It finds any file as you type, copies thousands in seconds, and knows what is eating your disk.

[**Download**](https://github.com/odblabstech/grew/releases/latest) ·
[Guide](docs/guide.md) ·
[Report a problem](https://github.com/odblabstech/grew/issues)

![Windows 10 and 11, 64-bit](https://img.shields.io/badge/Windows-10%20%7C%2011-27272a?style=flat-square)
[![Written in Blood](https://img.shields.io/badge/written%20in-Blood-dc1f3a?style=flat-square)](https://github.com/anomalyco/blood)
[![MIT license](https://img.shields.io/badge/license-MIT-27272a?style=flat-square)](LICENSE)

<p><img src="docs/icons.png" width="880" alt="Grew's window: a folder of photos shown as large pictures, with favourite folders on the left"></p>

<p><img src="docs/numbers.svg" width="880" alt="3.1 MB: the whole app in one file. 0.04 s: from a letter to its results. 43 MB of memory. 0% processor when idle."></p>

</div>

> [!NOTE]
> Grew is new, so expect rough edges and keep a backup of what matters to you.
> So far it has only been tested on one Windows 11 PC.

**New in 0.2:** [sorted search results](#finds-any-file-as-you-type) ·
[folders as pictures](#shows-your-files-not-only-their-names) ·
[big preview with Space](#shows-your-files-not-only-their-names) ·
[tabs and the drawer](#collect-first-drop-once) ·
[much faster copying](#copies-thousands-of-files-in-seconds) ·
[favourites and typing to a name](#and-the-rest)

## What it does

### Finds any file as you type

Every letter searches all the names on C:, not only the open folder. Then sort what it found: click **Changed**, and
the newest report on the whole drive is at the top.

It also learns: what you open often or opened lately comes first the next time you search for it. Click the empty search box for the
last few things you opened, or **Recent** in the sidebar for more. All of that stays on your PC, and Settings can clear it or turn it off.

<p><img src="docs/search.png" width="880" alt="Search results for the word report from all over the drive, the newest first, with the folder, date and size of each"></p>

### Shows your files, not only their names

Turn any folder into icons, with real pictures of your photos, videos and PDFs. **Ctrl+wheel** makes them larger or smaller.

Press **Space** to see a file large without opening it, and the arrow keys for the next one. It works for photos, PDFs,
text and code.

<p><img src="docs/big.png" width="880" alt="A photo shown large over the window, with buttons for the file before and the next one"></p>

Or keep the preview next to the list while you look through a folder:

<p><img src="docs/browse.png" width="880" alt="A folder as a list, newest first, and a preview of the picked photo on the right"></p>

### Collect first, drop once

Need three photos from one folder and a report from another? Open both as **tabs**, and keep what you pick in the
**drawer** at the bottom, with **Ctrl+K** or by dragging. Then go where it all belongs and drag everything out together.
Until then your files stay where they are.

<p><img src="docs/drawer.png" width="880" alt="Two tabs, and below the folder a drawer with five files from two folders"></p>

### Copies thousands of files in seconds

A folder with 10,000 files is copied about ten times faster than Windows does it. If something is there already, Grew
asks once, with one list for everything. **Ctrl+Z** takes a copy or a move back.

<p><img src="docs/copy.svg" width="880" alt="Copying a folder with 10,000 files, 771 MB. Grew: 2.9 seconds. Windows: 31 seconds."></p>

### Shows what grew

Your disk was fine last week and now it is full? See which day it happened, and which app or folder did it.
By week, month or year, and what was freed too.

<p><img src="docs/what-grew.png" width="880" alt="A bar for each day of the week, and a list of the apps and folders that added or freed space"></p>

### And the rest

- **Folder sizes**, right in the list. They keep up by themselves.
- **Favourites:** a star puts any folder at the top of the sidebar.
- **Typing** a name in a folder goes straight to it.
- **Copy, move, rename and delete** to the Recycle Bin, by key, menu or dragging, also to and from Windows Explorer.
- **Drives** show up in the sidebar when you plug them in.
- **Largest files** on the whole drive.
- **Leaves Windows alone:** it changes nothing in `C:\Windows`, `C:\Program Files` and `C:\ProgramData`.

*The files in these pictures are made up.*

## How fast, how light

<p><img src="docs/speed.svg" width="880" alt="Finding a file on a drive with 2.1 million files. Grew: 0.04 seconds after each letter. File Explorer: still searching after 7 minutes, when we stopped."></p>

<p><img src="docs/memory.svg" width="880" alt="Memory in Task Manager with drive C: open. Grew: 43 MB. TreeSize Free: 376 MB. WizTree: 1,081 MB."></p>

| On the same PC | |
|---|---|
| Scan the whole drive, 2.1 million files | 3 to 4 seconds |
| The same without administrator permission | 9 to 11 seconds |
| Notice a changed file | within about 2 seconds |
| Find and sort 2 million names | about 0.02 seconds |
| Copy 10,000 files, 771 MB | 2.9 seconds (Windows: 31) |
| Move 3,000 picked files on the same drive | 1 second (Windows: 14) |
| Search index on disk | 93 MB |

<details>
<summary>How this was measured</summary>

<br>

One desktop PC in December 2026: Intel Core i5-12400, 16 GB of memory, an NVMe SSD and Windows 11. Drive C:
holds 2.1 million files. It is one PC, so yours will give other numbers.

- **Search:** the time from a letter arriving at the window until it answers again with the results drawn. The
  middle one of 39 letters took 40 ms, the fastest 30 and the slowest 117. File Explorer searched C: for `package.json`; after
  420 seconds it was still finding more, and we stopped.
- **Sorting:** the search itself, without drawing, for all 2.07 million names with an "e": 15 ms by size, 18 by date
  and 24 by name.
- **Copying and moving:** the middle one of three rounds, against the engine of Windows that Explorer uses too. How much
  faster it is depends on the drive and on how many files there are. One large file takes as long as in Windows.
- **Memory:** the "Memory" column of Task Manager, a few seconds after opening. All programs ran without
  administrator rights. TreeSize Free 4.8.1 and WizTree 4.35 do a different job than Grew, so this is about
  size, not about which one is better.
- **What the 43 MB leaves out:** the scanner is a separate program that takes about 430 MB for the 3 to 4
  seconds of a scan. The preview is another, with about 65 MB while you look at files, and closes after 15 seconds without work.

</details>

## Get started

1. Download `grew.exe` from the [latest release](https://github.com/odblabstech/grew/releases/latest). It is one file, there is nothing to install.
2. Open it. Windows will probably say it **protected your PC**, because Grew isn't signed. If you trust it, choose
   **More info**, then **Run anyway**. Each release lists the file's SHA-256, so you can check your download.
3. Click **Scan** and say yes once. That gives you search over every file, folder sizes that keep up, and a
   small daily scan for What grew.

It needs 64-bit Windows 10 or 11 and a processor with AVX2, which most made since about 2013 have.

Handy keys: **Ctrl+F** search, **Space** big preview, **Alt+I** icons or list, **Ctrl+wheel** icon size, **Backspace** back, **Ctrl+T** new tab, **Ctrl+K** keep in the drawer, **Alt+P** preview, **Ctrl+H** hidden files. The [guide](docs/guide.md) has them all.

## Permission and privacy

**Nothing leaves your PC.** Grew has no code that sends your files or their names anywhere.

**Why it asks for administrator permission.** Windows only lets administrators read the list of all files on a
drive. If you agree, Grew installs a copy of its scanner in `C:\Program Files\Grew` and adds two tasks to Windows: one
that scans, and one that starts it once a day. The window itself always runs without those rights. If you say no, you can still browse and scan, but
search only knows large files and folders.

**You can turn it off.** Settings shows what is on. Switch off the daily scan there, or press **Remove** to take the
copy and both tasks away again.

**Good to know:** scans hold the names of your files and folders, also from folders your account can't open. Grew doesn't
show those names, but another program running as you could read them. [More about your data](docs/guide.md#your-data)

**To remove Grew completely:** press **Remove** in Settings, delete `grew.exe`, and delete the folder `%LOCALAPPDATA%\grew`.

## Build it yourself

You need [Blood](https://github.com/anomalyco/blood) 0.0.25, LLVM/Clang and the Visual Studio C++ build tools.

```powershell
mkdir target
blood build grew.main -o target\grew.exe
blood test
```

Built like this, Grew sets aside about 45 MB more memory than the published `grew.exe`. With ClearType on, Blood's
`ui` library keeps the letters it has drawn on three sheets of 2048 x 2048 pixels, far more than Grew needs. The published one is built
with `UI_ATLAS_DIM` in the library's `pkg/ui/win/ui_win.h` set to 1024 instead, and is otherwise the same. Blood's
[issue 440](https://github.com/anomalyco/blood/issues/440) is about this.

## Found a problem?

[Open an issue](https://github.com/odblabstech/grew/issues) and say what you did, what happened, and your version of Windows. Pictures help, but
they show the names of your files, so look them over first.

## Not an official Blood app

Grew is an independent project, not affiliated with or endorsed by the Blood project. The drop in its icon is a
nod to Blood's logo, because Grew is written in Blood.

## License

MIT, see [LICENSE](LICENSE).
