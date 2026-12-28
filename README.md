# Grew

A small, fast file explorer for Windows, written in [Blood](https://github.com/anomalyco/blood).
It searches every file as you type, shows how big folders are, and what has grown since earlier scans.

Early work: expect rough edges. Blood's Windows support is experimental too.

## What it does

- Browses folders live, with folder sizes from the last scan. Double-click opens a file.
- Searches every file and folder on C: by name. It leaves out what your account can't open, and
  hidden things unless you ask for them.
- Scans a whole NTFS drive by reading its file table, or any folder by walking it.
- Lists the largest files.
- Keeps past scans and shows what grew between them.

On one test PC with 2.1 million files, the file table took about 2.4 seconds to scan and the
folder walk about 9 to 11 seconds.

## Build

You need Blood 0.0.25, LLVM/Clang and the Visual Studio C++ build tools.

```powershell
mkdir target
blood build grew.main -o target\grew.exe
blood test
```

## Use

Run `grew` with no arguments to open the window, or `grew --open FOLDER` to open it there.

| Keys | |
|---|---|
| Ctrl+F | search |
| Enter | open |
| Backspace, Alt+Left / Alt+Right | back / forward |
| Alt+Up | up one folder |
| Ctrl+H | show or hide hidden files |
| F5 | read the folder again |

It can't copy, move, rename or delete yet. Search and folder sizes are as fresh as the last scan.

To scan from a terminal:

```
grew [PATH] [--walk] [--threads N]
```

`--walk` skips the file table. Grew is a windowed program, so its text appears only when piped or
redirected, for example `grew C:\ | more`.

## Administrator permission

Windows only lets administrators read the file table. If you agree, Grew asks once, installs a copy
of itself in `C:\Program Files\Grew` and adds a Windows task called "Grew scan", which later scans
start. "Remove permission" in the app is there to take both away again. Without permission, Grew can
still browse and walk folders, but search only knows large files and folders.

## Your data

Scans contain file and folder names. They are saved in `%LOCALAPPDATA%\grew` and
`C:\Program Files\Grew\data` on your PC, and Grew has no code that sends them anywhere. The full index
there includes names from folders your account can't open; Grew doesn't show them, but another
program running as you could read that file.

## License

MIT, see [LICENSE](LICENSE).
