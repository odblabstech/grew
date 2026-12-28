# Grew

A small, fast disk-space app for Windows, written in [Blood](https://github.com/anomalyco/blood).
It shows what fills your drive and what has grown since earlier scans.

Early work: expect rough edges. Blood's Windows support is experimental too.

## What it does

- Scans a whole NTFS drive by reading its file table, or any folder by walking it.
- Shows the largest folders and files, with search.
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

Run `grew` with no arguments to open the window, or scan from a terminal:

```
grew [PATH] [--walk] [--threads N]
```

`--walk` skips the file table. Grew is a windowed program, so its text appears only when piped or
redirected, for example `grew C:\ | more`.

## Administrator permission

Windows only lets administrators read the file table. If you agree, Grew asks once, installs a copy
of itself in `C:\Program Files\Grew` and adds a Windows task called "Grew scan", which later scans
start. "Remove permission" in the app is there to take both away again. Without permission, Grew can
still walk folders.

## Your data

Scans contain file and folder names. They are saved in `%LOCALAPPDATA%\grew` on your PC, and Grew
has no code that sends them anywhere.

## License

MIT, see [LICENSE](LICENSE).
