<div align="center">

<img src="icon/grew.svg" width="112" alt="">

# Grew

**The featherweight file explorer for Windows.**<br>
It finds any file as you type, and knows what is eating your disk.

[**Download**](https://github.com/odblabstech/grew/releases/latest) ·
[Guide](docs/guide.md) ·
[Report a problem](https://github.com/odblabstech/grew/issues)

![Windows 10 and 11, 64-bit](https://img.shields.io/badge/Windows-10%20%7C%2011-27272a?style=flat-square)
[![Written in Blood](https://img.shields.io/badge/written%20in-Blood-dc1f3a?style=flat-square)](https://github.com/anomalyco/blood)
[![MIT license](https://img.shields.io/badge/license-MIT-27272a?style=flat-square)](LICENSE)

<p><img src="docs/browse.png" width="880" alt="Grew's window: a folder with its files, newest first, and a preview of the picked photo"></p>

<p><img src="docs/numbers.svg" width="880" alt="2.9 MB: the whole app in one file. 0.04 s: from a letter to its results. 43 MB of memory. 0% processor when idle."></p>

</div>

> [!NOTE]
> Grew is new, so expect rough edges and keep a backup of what matters to you.
> So far it has only been tested on one Windows 11 PC.

## What it does

### Finds any file as you type

Every letter searches all the names on C:, not only the open folder. Sort what it finds by name, date or size: the
newest PDF on the whole drive is one click away.

<p><img src="docs/search.png" width="880" alt="Search results for two words, with the folder and size of each"></p>

### Shows what grew

Your disk was fine last week and now it is full? See which day it happened, and which app or folder did it.
By week, month or year, and what was freed too.

<p><img src="docs/what-grew.png" width="880" alt="A bar for each day of the week, and a list of the apps and folders that added or freed space"></p>

### And does what a file explorer should

- **Folder sizes**, right in the list. They keep up by themselves.
- **Preview** of pictures, text, code, videos and PDFs next to the list, and large with the space bar.
- **List or icons** in four sizes, with pictures of your photos, videos and PDFs.
- **Tabs** for several folders in one window.
- **A drawer** at the bottom to collect files from different folders and searches, and drag them out together where you need them.
- **Favourites:** a star puts any folder at the top of the sidebar.
- **Copy, move, rename and delete** to the Recycle Bin, by key, menu or dragging, also to and from Windows Explorer.
- **Undo** with Ctrl+Z.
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
| Search index on disk | 93 MB |

<details>
<summary>How this was measured</summary>

<br>

One desktop PC in December 2026: Intel Core i5-12400, 16 GB of memory, an NVMe SSD and Windows 11. Drive C:
holds 2.1 million files. It is one PC, so yours will give other numbers.

- **Search:** the time from a letter arriving at the window until it answers again with the results drawn. The
  middle one of 39 letters took 40 ms, the fastest 30 and the slowest 117. File Explorer searched C: for `package.json`; after
  420 seconds it was still finding more, and we stopped.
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

Handy keys: **Ctrl+F** search, **Space** big preview, **Backspace** back, **Ctrl+T** new tab, **Ctrl+K** keep in the drawer, **Alt+P** preview, **Ctrl+wheel** icons and their size, **Ctrl+H** hidden files. The [guide](docs/guide.md) has them all.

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
