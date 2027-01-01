# Guide to Grew

The details behind the [README](../README.md): every key, what Grew changes and what it leaves alone, and what it
keeps on your PC.

- [Use](#use)
- [Search](#search)
- [Recent](#recent)
- [Tabs](#tabs)
- [The drawer](#the-drawer)
- [Favourites](#favourites)
- [Icons](#icons)
- [Preview](#preview)
- [Changing files](#changing-files)
- [How it keeps up](#how-it-keeps-up)
- [The daily scan](#the-daily-scan)
- [Administrator permission](#administrator-permission)
- [Your data](#your-data)

## Use

Run `grew` with no arguments to open the window, or `grew --open FOLDER` to open it there.
Rest the mouse on an icon at the top to see its name and its key.

| Keys | |
|---|---|
| Ctrl+F | search |
| Letters | go to the first name that starts with them; the same letter again goes to the next one |
| Enter | open |
| Backspace, Alt+Left / Alt+Right | back / forward |
| Alt+Up | up one folder |
| Ctrl+H | show or hide hidden files |
| Space | show the picked file large, and close it again |
| Alt+P | show or hide the preview |
| Alt+I | show folders as icons or as a list |
| Ctrl+mouse wheel | from the list to small, medium, large and extra large icons, and back |
| Ctrl+T, middle button on a folder | new tab, or that folder in one behind the open tab |
| Ctrl+W, middle button on a tab | close the tab |
| Ctrl+Shift+T | bring back the tab that was closed last |
| Ctrl+Tab, Ctrl+Shift+Tab, Ctrl+1 to 8 | next tab, the one before, or that one; Ctrl+9 is the last |
| Ctrl+K | keep what is picked in the drawer |
| Alt+K | show or hide the drawer |
| F5 | read the folder again |
| Right-click, Shift+F10 | menu for what is picked, or for the open folder |

The menu can also open a file with another program, copy its path, and show it in Windows Explorer or in
Windows' Properties window.

## Search

Type in the box at the top right, or press Ctrl+F. Every word has to be in the name or in the folders above it, so `trip .jpg`
finds the photos in a folder called Trip. The best matches come first: what you use, then names with all the words, and then the largest.

Grew learns what you use from what you open in it. Files count when you open them, and folders when you open them from a
search or in a new tab, or stay in them for a few seconds, so those on the way to another one don't. Often and lately both count: the points of a thing fade
to half in two weeks, and opened only once, it is forgotten after about two months. Up to 10 of these come first, with every word you typed still in
the name or the folders above. They follow what you rename or move in Grew. Settings can clear the list or turn this off, which
erases it too. On other drives than C:, they come first only while a folder on that drive is open.

Click Name, Changed or Size above the results to sort them, and again to turn the order around. Best match goes back to
how it was. Grew lists up to 200 results, and picks them from everything it found: sorted by Changed, you see the newest of
all PDFs on C: and not only the best 200 in another order. The line at the bottom says which ones they are. Files and folders are
mixed. The order stays while you change the words, and is forgotten when you close the search.

Next to the preview there is less room, so the dates show only while you sort by them. Without a full scan there are no dates to sort by.

## Recent

Recent, at the top of the sidebar, lists up to 100 files and folders you opened, the latest first. Click the empty search box, or
press Ctrl+F, to see the last 8 below it: click one, or use the arrow keys and Enter. Escape closes that list, and typing searches as always.

It is made of what you opened in Grew and of Windows' own list of recent files, so files you opened in other programs are there too.
Of that list Grew looks at the newest 150, and only reads it. Folders are only those you used in Grew, because Windows also lists
the folder of each file. Things that are gone don't show, hidden ones only with "Show hidden", and nothing from network folders or USB
sticks, unless a folder on that stick is open. The list below the search box leaves out other drives than C: and that of the open folder, so it never waits for one.

Clear in Settings starts again from nothing: what Windows listed before then stays out of sight in Grew, though Windows keeps its list. The
switch there takes Recent away.

## Tabs

The plus next to the path opens a second tab, and the tabs then stand above it. Each keeps its own folder, way back,
search, order and what was picked. Pull one sideways to move it. Files can be dropped on a tab, and resting them there for a moment opens it,
so they can go into a folder inside.

Only the open tab is loaded, so the others take almost no memory. There can be 20. They are forgotten when you close Grew.

## The drawer

The drawer collects things from different folders and searches. It opens at the bottom as soon as you drag files, so
drop them there, or press Ctrl+K for what is picked. Then open the folder where you need them and drag them out of the drawer, or
copy or cut them there and paste. Dragging works as everywhere in Grew: it moves on the same drive, and copies while you hold Ctrl.

Pick several with Ctrl+click, Shift+click or Ctrl+A. Dragging the drawer's title takes everything. A double click opens something, and a
right-click can show it in its folder. Delete only takes it out of the drawer, and so does Clear for all.

The drawer only remembers where things are: they stay in their folders until you move them. What you copied stays in it, for
another folder; what you moved leaves it. It follows what you rename or move in Grew, and what isn't there at the moment is grey.
The drawer is the same in all tabs and is forgotten when you close Grew.

## Favourites

The star at the end of the path marks the open folder as a favourite, and takes the mark away again. A right-click on
any folder does the same. Favourites are at the top of the sidebar, in your order: right-click one to move it up or down. When two have the same
name, the folder they are in stands next to it, and resting the mouse on one shows its path.

A favourite goes along when you rename or move it in Grew. When you do that in another program, or the folder is gone, it
turns grey and stays until you remove it; one on a USB stick is back when the stick is. Removing a favourite never touches the
folder. Like the other folders in the sidebar, you can drop files on it.

## Icons

Folders can be shown as icons next to each other, with small pictures of photos, videos, PDFs and album covers, and
the icons of apps. Grew remembers the choice and the size. The arrow keys go in all four directions, and a click on Name, Changed or
Size sorts as in the list. Search results and the largest files stay a list, because it says where each of them is.

Shortcuts get a plain icon: they can point to a picture on another computer, and asking for it would tell that
computer. What can be shown besides common pictures and PDFs depends on what is installed. The window takes about 20 MB more
memory with icons.

## Preview

Pick a file and its preview appears on the right, with its size in pixels, length or number of pages. Windows' own
readers do the work, so what else can be shown, such as HEIC photos or a cover of an Office file, depends on
what is installed. Text shows its first 64 KB; scroll with the mouse wheel.

Press Space, or click the preview, to see the file large over the window. Left and Right go to the file before and the next one; with several
picked, only through those. Page Up, Page Down and the mouse wheel turn the pages of a PDF or scroll a text. Enter opens the file in its own app, and
Space, Escape or a click beside it closes it. It also works with the panel hidden, in search results and in the drawer.
While you type a name that has a space, Space belongs to the name.

A hidden second Grew opens the file and hands over only pixels or text, so a broken file can't harm the window.
It may take 10 seconds for a file, and goes away after 15 seconds without work. On the test PC a 12-megapixel
photo took about 50 ms and a PDF about 250 ms.

The preview only reads. It doesn't download files that are only online, and Grew keeps nothing of what it
shows. For videos and such, and for all pictures among the icons, Windows may keep a small picture in its own store, as it does
for Windows Explorer.

## Changing files

This part is new, so keep a backup of what matters to you.

| Keys | |
|---|---|
| Ctrl+click, Shift+click, Shift+arrows, Ctrl+A | pick several |
| Ctrl+C, Ctrl+X, Ctrl+V | copy, cut, paste, also to and from Windows Explorer |
| Delete | move to the Recycle Bin, after asking |
| F2 | rename, right in the list: Enter or a click elsewhere keeps the new name, Escape the old one |
| Ctrl+Shift+N | new folder; type its name right away |
| Ctrl+Z | undo the last of these, one step at a time |
| Escape | stop dragging |

Files can be dragged onto a folder in the list, a part of the path at the top, or the open folder. That moves them,
or copies them while you hold Ctrl. To another drive it copies, and moves while you hold Shift. Dragging to and
from Windows Explorer works too. What you drag out of Grew is copied, unless you hold Shift. Dragging with the right button, and things that aren't files on
your PC yet, such as mail attachments, aren't supported.

Undo never replaces or erases anything: what comes back gets a number when its name is taken, and undoing a
copy moves the copy to the Recycle Bin. What you replaced comes back too, except on a drive without a Recycle Bin. The
steps are forgotten when you close Grew; what you deleted is still in the Recycle Bin then.

Grew copies and moves by itself, several files at a time. On the PC it was made on:

| | Windows' own engine | Grew |
|---|---|---|
| Copy 3,000 small files | 17 s | 1 s |
| Copy a folder with 10,000 files (771 MB) | 31 s | 2.9 s |
| Copy one file of 2 GB | 1 s | 1 s |
| Move 3,000 small files on the same drive | 14 s | 1 s |

- When names are taken, everything else goes first. Then one list asks about all of them: skip, keep both or replace.
  What you replace goes to the Recycle Bin. On a drive without one, such as most USB sticks, it is gone for good, and
  Grew says so before you choose.
- What didn't work is listed with the reason, and can be tried again.
- You can pause and stop. Ctrl+Z takes back what was already done.
- When you close Grew halfway, it goes on, with a small window that can stop it.
- When Grew is cut off halfway, the next start moves files that are incomplete to the Recycle Bin. A power cut may
  leave some that it doesn't know about.
- To another drive, each original goes only once its copy is complete and written to that drive.
- Windows' engine still does it where administrator rights are needed, and when you move files out of OneDrive or the like.
  It also does the deleting.

This is about what you paste or drop in Grew. When you paste or drop somewhere else, such as in Windows Explorer, that
does the work in its own way, and undo in Grew doesn't cover it.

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

Copying and moving between drives, USB sticks included, and undoing that, hasn't been tried on real ones yet: the PC
Grew is made on has one drive. Use files you have elsewhere too when you try it.

To try things out safely, put an empty file called `grew-test-folder.txt` in a folder and run
`grew --test-changes FOLDER`. Grew then changes things only in that folder.

## How it keeps up

Windows logs every file change on an NTFS drive (the USN change journal). Grew notes its place in that
log when it scans, and from then on reads only what is new, without administrator rights. When the log
no longer reaches back far enough, or the last scan is over a day old, it scans again by itself.

This works on C: once you have given the permission below. Without it, only the open folder keeps up.
A USB stick or other drive shows in the sidebar a moment after you plug it in, and goes when it does.
On other drives than C:, press F5 to see what changed. A second name (hard link) given to an existing file isn't found by search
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

Your favourites are in `%LOCALAPPDATA%\grew\favourites.txt`, one path on each line.

What you opened in Grew is in `used.txt` next to it, at most 400 files and folders, each with its points and when you last opened
it. Search uses it to show those first, and Recent to list them. Clear in Settings deletes the file, and so does the switch; `used.since` then
keeps the time you did that. Nothing from Windows' list of recent files is saved. Something you deleted no longer shows,
but its path stays in the file until it fades or you clear it.

Scans contain file and folder names. They are saved in `%LOCALAPPDATA%\grew` and
`C:\Program Files\Grew\data` on your PC, and Grew has no code that sends them anywhere. Every day is kept
for two weeks, then one scan a week for ten weeks, then one a month; each was about 1.6 MB on the test PC. The full index
there includes names from folders your account can't open; Grew doesn't show them, but another
program running as you could read that file.
