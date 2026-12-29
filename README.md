<img src="icon/grew.svg" width="96" alt="">

# Grew

A small, fast file explorer for Windows, written in [Blood](https://github.com/anomalyco/blood).
It searches every file as you type, shows how big folders are, and what has grown since earlier scans.

Early work: expect rough edges. Blood's Windows support is experimental too.

## What it does

- Browses folders with their sizes, newest first until you click another column. Double-click opens a file.
- Shows what is in the picked file next to the list: pictures, text and code, the first page of a PDF, and
  a frame of a video.
- Copies, moves, renames and deletes to the Recycle Bin, also by dragging, with undo. It leaves Windows'
  and programs' folders alone.
- Keeps up by itself: new, renamed, moved and deleted files show up within about a second, in folders,
  sizes and search, also those that changed while Grew was closed.
- Searches every file and folder on C: by name. It leaves out what your account can't open, and
  hidden things unless you ask for them.
- Scans a whole NTFS drive by reading its file table, or any folder by walking it.
- Lists the largest files.
- Shows what grew: a chart by day, week or month, and which apps and folders added or freed space.
  Click a bar to see only that day, week or month. A folder your account can't open, such as the one
  with Windows' restore points, has a lock and only its total.

On one test PC with 2.1 million files, the file table took about 2.4 seconds to scan and the
folder walk about 9 to 11 seconds.
The window of the published `grew.exe` took about 70 MB of memory there, and about 100 MB after searching
all those files. The full index took 93 MB on disk.

## What you need

`grew.exe` is a single file: nothing to install and nothing else to download. It needs 64-bit Windows 10
or 11 and a processor with AVX2, which most made since about 2013 have. So far it has only been tested on
one Windows 11 PC.

## Build

You need Blood 0.0.25, LLVM/Clang and the Visual Studio C++ build tools.

```powershell
mkdir target
blood build grew.main -o target\grew.exe
blood test
```

Built like this, Grew takes about 45 MB more memory than the published `grew.exe`. With ClearType on,
Blood's `ui` library keeps the letters it has drawn on three sheets of 2048 x 2048 pixels, far more than
Grew needs. The published one is built with `UI_ATLAS_DIM` in the library's `pkg/ui/win/ui_win.h` set to
1024 instead, and is otherwise the same. Blood's [issue 440](https://github.com/anomalyco/blood/issues/440)
is about this.

## Use

Run `grew` with no arguments to open the window, or `grew --open FOLDER` to open it there.
Rest the mouse on an icon at the top to see its name and its key.

| Keys | |
|---|---|
| Ctrl+F | search |
| Enter | open |
| Backspace, Alt+Left / Alt+Right | back / forward |
| Alt+Up | up one folder |
| Ctrl+H | show or hide hidden files |
| Alt+P | show or hide the preview |
| F5 | read the folder again |
| Right-click, Shift+F10 | menu for what is picked, or for the open folder |

The menu can also open a file with another program, copy its path, and show it in Windows Explorer or in
Windows' Properties window.

### Preview

Pick a file and its preview appears on the right, with its size in pixels, length or number of pages. Windows' own
readers do the work, so what else can be shown, such as HEIC photos or a cover of an Office file, depends on
what is installed. Text shows its first 64 KB; scroll with the mouse wheel.

A hidden second Grew opens the file and hands over only pixels or text, so a broken file can't harm the window.
It may take 10 seconds for a file, and goes away after 15 seconds without work. On the test PC a 12-megapixel
photo took about 50 ms and a PDF about 250 ms.

The preview only reads. It doesn't download files that are only online, and Grew keeps nothing of what it
shows. For videos and such, Windows may keep a small picture in its own store, as it does for Windows Explorer.

### Changing files

This part is new, so keep a backup of what matters to you.

| Keys | |
|---|---|
| Ctrl+click, Shift+click, Shift+arrows, Ctrl+A | pick several |
| Ctrl+C, Ctrl+X, Ctrl+V | copy, cut, paste, also to and from Windows Explorer |
| Delete | move to the Recycle Bin, after asking |
| F2 | rename |
| Ctrl+Shift+N | new folder |
| Ctrl+Z | undo the last of these, one step at a time |
| Escape | stop dragging |

Files can be dragged onto a folder in the list, a part of the path at the top, or the open folder. That moves them,
or copies them while you hold Ctrl. To another drive it copies, and moves while you hold Shift. Dragging to and
from Windows Explorer works too. What you drag out of Grew is copied, unless you hold Shift. Dragging with the right button, and things that aren't files on
your PC yet, such as mail attachments, aren't supported.

Undo never replaces or erases anything: what comes back gets a number when its name is taken, and undoing a
copy moves the copy to the Recycle Bin. It can't bring back a file that you told Windows to replace. The
steps are forgotten when you close Grew; what you deleted is still in the Recycle Bin then.

Windows itself does the copying and moving: it asks about files with the same name and shows how far a long
copy is. A copy goes on when you close Grew. Undo in Grew doesn't cover what Windows Explorer did, such as pasting
there what you cut in Grew.

Renaming never replaces another file. When something is too large for the Recycle Bin, Windows asks before it
erases it for good. That was tried on Windows 11 with the Recycle Bin's normal settings only.
Where there is no Recycle Bin, such as on many USB sticks, Grew doesn't delete at all.

What Grew leaves alone:

- Everything in `C:\Windows`, `C:\Program Files`, `C:\Program Files (x86)` and `C:\ProgramData`, and what Windows
  keeps at the top of a drive. You can copy from there.
- Your main folders themselves, such as Desktop, Documents, Downloads and AppData, and the folders they are in.
  What is in them can change.
- Network folders. They aren't supported yet.

It follows links to where they really lead before it decides. Everything else your account may change, Grew can
change too, including the files that apps keep in AppData.

Moving between drives, and undoing that, hasn't been tried on a PC with two drives yet.

To try things out safely, put an empty file called `grew-test-folder.txt` in a folder and run
`grew --test-changes FOLDER`. Grew then changes things only in that folder.

## How it keeps up

Windows logs every file change on an NTFS drive (the USN change journal). Grew notes its place in that
log when it scans, and from then on reads only what is new, without administrator rights. When the log
no longer reaches back far enough, or the last scan is over a day old, it scans again by itself.

This works on C: once you have given the permission below. Without it, only the open folder keeps up.
On other drives, press F5. A second name (hard link) given to an existing file isn't found by search
until the next scan.

## The daily scan

What grew needs a scan from each day. Once you have given the permission below, a Windows task called
"Grew daily scan" starts one just after midnight, or when the PC is next on, also while Grew is closed.
On the test PC it took about 4 seconds. It keeps the first scan of each day, so the bar of a day shows
what changed until the next scan; days when the PC was off say "no scan".

You can turn it off under Settings, which removes the task from Windows. Nothing then runs while Grew is
closed, and What grew misses the days when you don't open it. Everything else works the same.

To scan from a terminal:

```
grew [PATH] [--walk] [--threads N]
```

`--walk` skips the file table. Grew is a windowed program, so its text appears only when piped or
redirected, for example `grew C:\ | more`.

## Administrator permission

Windows only lets administrators read the file table. If you agree, Grew asks once, installs a copy
of itself in `C:\Program Files\Grew` and adds a Windows task called "Grew scan", which later scans
start. The daily scan is a second task without administrator rights that only starts the first one.
Settings shows what is on, and "Remove" there takes the copy and both tasks away again.
Without permission, Grew can still browse and walk folders, but search only knows large files and
folders, and there is no daily scan.

## Your data

Scans contain file and folder names. They are saved in `%LOCALAPPDATA%\grew` and
`C:\Program Files\Grew\data` on your PC, and Grew has no code that sends them anywhere. Every day is kept
for two weeks, then one scan a week for ten weeks, then one a month; each was about 1.6 MB on the test PC. The full index
there includes names from folders your account can't open; Grew doesn't show them, but another
program running as you could read that file.

## Not an official Blood app

Grew is an independent project, not affiliated with or endorsed by the Blood project. The drop in its
icon is a nod to Blood's logo, because Grew is written in Blood.

## License

MIT, see [LICENSE](LICENSE).
