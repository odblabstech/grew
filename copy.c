// Grew's own copying and moving. Windows still copies each file (CopyFileExW, which keeps dates, attributes and
// what is attached to a file), but several at a time, and Grew decides everything around it.
//
// These rules keep files safe:
// - Nothing is ever replaced. What has a taken name is left out and reported.
// - A file of 1 MB or more has a temporary name until it is complete, so half a file doesn't look like a
//   whole one. Smaller ones don't: they take about a millisecond, and renaming doubled the time.
// - What is being copied is written down in a small file (see `Slot`), so that the next start of Grew can clear
//   away what was only half done when it was cut off.
// - A copy that is to replace something is made next to it first, and waits there (see `hold`).
// - Moving to another drive is copying first. An original goes only when its copy is complete and written to the
//   drive, and nobody can change it in between (see `lock_original` and `take_away`).
// - Every folder is checked against the fence (see guard.c) before anything goes into it.
#include "guard.h"
#include <windows.h>
#include <winioctl.h>
#include <shlobj.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

enum { IDLE = 0, WORKING = 1, ENDED = 2 };
enum { LONGEST = 32768, MOST_THREADS = 32, CAREFUL_FROM = 1 << 20 };
// Options for `grew_copy_start`.
// PRETEND_FAR moves as if to another drive, for tests on a PC with one drive.
enum { KEEP_BOTH = 1, MOVING = 2, PRETEND_FAR = 4 };
// Where `grew_copy_look` puts its numbers. COUNTED is 1 once the totals are final.
enum { FILES, FILES_ALL, BYTES, BYTES_ALL, COUNTED, CLASHES, FAILURES, REFUSED, STOPPED, FULL, NUMBERS };
// What a line of the report is about.
enum { MADE = L'M', CLASH = L'C', FAILED = L'F', HELD = L'H', OVER = L'E' };
// What `grew_copy_again` does with something.
// ERASE replaces for good, for drives without a Recycle Bin. The user was told so before choosing it.
enum { BOTH = L'K', REPLACE = L'R', ERASE = L'E' };

// A folder being copied. It goes once everything in it is done; only then its date is set, because
// each file put in it changes that.
typedef struct Dir {
    struct Dir *up;
    WCHAR *from, *to;  // Both start with `\\?\`, so long paths work.
    BOOL fresh;        // Made by this copy, so everything in it is ours.
    BOOL away;         // On another drive than where it comes from.
    BOOL take;         // It moves, so the old folder goes once it is empty.
    volatile LONG left;
    DWORD attributes;
    FILETIME written;
} Dir;

// A file to copy, or a folder to list. `dir` is where it is in.
typedef struct Job {
    struct Job *next;
    Dir *dir;
    uint64_t size;
    DWORD attributes, tag;
    FILETIME written;
    WCHAR *as;  // Another name for the copy, or NULL.
    BOOL hold;  // Leave the copy under its temporary name, next to what it is to replace.
    BOOL erase; // Replace what has the name, once the copy is complete.
    WCHAR name[];
} Job;

static volatile LONG state = IDLE;
static volatile LONG64 numbers[NUMBERS];
static WCHAR *fence;
static int thread_count;
static BOOL moving, pretend_far;

static SRWLOCK lock = SRWLOCK_INIT;  // For everything up to `report_room`.
static CONDITION_VARIABLE more = CONDITION_VARIABLE_INIT;
static Job *folders, *files, *files_last;
static size_t waiting, listing;  // Jobs not finished, and folders among them.
static WCHAR *report;
static size_t report_units, report_room;

static BOOL stop;  // CopyFileExW watches this one too.
static HANDLE go;  // Not signalled while paused.
static volatile LONG temp_number;

// What a thread is copying right now. The slots are in a file that is mapped into memory, so they are still
// there when Grew is killed, and cost next to nothing. Behind them come the paths of copies on hold.
typedef struct {
    volatile LONG busy;
    FILETIME began, written;  // When this copy began, and the date the file has once it is complete.
    WCHAR path[LONGEST];
} Slot;

static WCHAR *notes_folder;
static HANDLE notes = INVALID_HANDLE_VALUE;
static Slot *slots;
static uint64_t notes_end;
static volatile LONG on_hold;
static _Thread_local Slot *slot;

static void close_notes(void) {
    if (slots) UnmapViewOfFile(slots);
    slots = NULL;
    // It is made to go away when it is closed properly.
    if (notes != INVALID_HANDLE_VALUE) {
        FILE_DISPOSITION_INFO gone = { TRUE };
        SetFileInformationByHandle(notes, FileDispositionInfo, &gone, sizeof gone);
        CloseHandle(notes);
    }
    notes = INVALID_HANDLE_VALUE;
    on_hold = 0;
}

// Copying goes on without it when this fails.
static void open_notes(int threads) {
    close_notes();
    if (!notes_folder) return;
    size_t n = wcslen(notes_folder) + 64;
    WCHAR *path = malloc(n * sizeof(WCHAR));
    if (!path) return;
    swprintf(path, n, L"%ls\\copying-%lx-%llx.note", notes_folder, GetCurrentProcessId(), GetTickCount64());
    // Nobody else can open it as long as this program runs.
    notes = CreateFileW(path, GENERIC_READ | GENERIC_WRITE | DELETE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    free(path);
    if (notes == INVALID_HANDLE_VALUE) return;
    notes_end = sizeof(Slot) * (uint64_t)threads;
    HANDLE map = CreateFileMappingW(notes, NULL, PAGE_READWRITE, (DWORD)(notes_end >> 32), (DWORD)notes_end, NULL);
    if (map) {
        slots = MapViewOfFile(map, FILE_MAP_WRITE, 0, 0, 0);
        CloseHandle(map);
    }
    if (!slots) close_notes();
}

static void note_start(const WCHAR *path, FILETIME written) {
    size_t n = wcslen(path) + 1;
    if (!slot || n > LONGEST) return;
    memcpy(slot->path, path, n * sizeof(WCHAR));
    slot->written = written;
    GetSystemTimeAsFileTime(&slot->began);
    InterlockedExchange(&slot->busy, 1);
}

static void note_end(void) { if (slot) InterlockedExchange(&slot->busy, 0); }

static void note_held(const WCHAR *path) {
    InterlockedIncrement(&on_hold);
    if (notes == INVALID_HANDLE_VALUE) return;
    DWORD bytes = (DWORD)((wcslen(path) + 1) * sizeof(WCHAR)), done;
    AcquireSRWLockExclusive(&lock);
    OVERLAPPED at = { .Offset = (DWORD)notes_end, .OffsetHigh = (DWORD)(notes_end >> 32) };
    if (WriteFile(notes, path, bytes, &done, &at)) notes_end += bytes;
    ReleaseSRWLockExclusive(&lock);
}

static WCHAR *join(const WCHAR *a, const WCHAR *b) {
    size_t n = wcslen(a), m = wcslen(b);
    WCHAR *out = malloc((n + m + 2) * sizeof(WCHAR));
    if (!out) return NULL;
    memcpy(out, a, n * sizeof(WCHAR));
    out[n] = L'\\';
    memcpy(out + n + 1, b, (m + 1) * sizeof(WCHAR));
    return out;
}

// The form of a path that may be longer than 260 letters.
static WCHAR *lengthen(const WCHAR *path) {
    const WCHAR *start = L"\\\\?\\";
    if (wcsncmp(path, start, 4) == 0) start = L"";
    else if (wcsncmp(path, L"\\\\", 2) == 0) { start = L"\\\\?\\UNC\\"; path += 2; }
    size_t n = wcslen(start), m = wcslen(path);
    WCHAR *out = malloc((n + m + 1) * sizeof(WCHAR));
    if (!out) return NULL;
    memcpy(out, start, n * sizeof(WCHAR));
    memcpy(out + n, path, (m + 1) * sizeof(WCHAR));
    return out;
}

static size_t put_text(WCHAR *out, const WCHAR *path) {
    if (wcsncmp(path, L"\\\\?\\UNC\\", 8) == 0) { *out++ = L'\\'; path += 7; size_t n = wcslen(path) + 1; memcpy(out, path, n * sizeof(WCHAR)); return n + 1; }
    if (wcsncmp(path, L"\\\\?\\", 4) == 0) path += 4;
    size_t n = wcslen(path) + 1;
    memcpy(out, path, n * sizeof(WCHAR));
    return n;
}

// Adds a line: what it is about and Windows' error number, where it came from, and where it goes.
static void tell(WCHAR what, DWORD error, const WCHAR *from, const WCHAR *to) {
    if (what == CLASH) InterlockedIncrement64(&numbers[CLASHES]);
    if (what == FAILED) InterlockedIncrement64(&numbers[FAILURES]);
    AcquireSRWLockExclusive(&lock);
    size_t need = report_units + wcslen(from) + wcslen(to) + 20;
    if (need > report_room) {
        WCHAR *bigger = realloc(report, need * 2 * sizeof(WCHAR));
        if (bigger) { report = bigger; report_room = need * 2; }
    }
    if (need <= report_room) {
        report_units += (size_t)swprintf(report + report_units, 16, L"%lc%lu", what, error) + 1;
        report_units += put_text(report + report_units, from);
        report_units += put_text(report + report_units, to);
    }
    ReleaseSRWLockExclusive(&lock);
}

// Takes away a folder whose things have all moved. Windows refuses when something is still in it, because it
// was left out or didn't work.
static void take_folder(const Dir *d) {
    if (RemoveDirectoryW(d->from)) return;
    DWORD error = GetLastError(), a = GetFileAttributesW(d->from);
    if (error == ERROR_ACCESS_DENIED && a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_READONLY)) {
        SetFileAttributesW(d->from, a & ~(DWORD)FILE_ATTRIBUTE_READONLY);
        if (RemoveDirectoryW(d->from)) return;
        error = GetLastError();
        SetFileAttributesW(d->from, a);
    }
    if (error != ERROR_DIR_NOT_EMPTY && error != ERROR_FILE_NOT_FOUND) tell(FAILED, error, d->from, d->to);
}

// One thing in this folder is done. The last one finishes the folder, and that may finish the one above.
static void leave(Dir *d) {
    while (d && InterlockedDecrement(&d->left) == 0) {
        Dir *up = d->up;
        if (d->fresh) {
            HANDLE h = CreateFileW(d->to, FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                                   OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
            if (h != INVALID_HANDLE_VALUE) {
                const DWORD same = FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_ARCHIVE | FILE_ATTRIBUTE_NOT_CONTENT_INDEXED;
                FILE_BASIC_INFO info = {0};  // What stays 0 isn't changed.
                info.LastWriteTime.LowPart = d->written.dwLowDateTime;
                info.LastWriteTime.HighPart = (LONG)d->written.dwHighDateTime;
                info.FileAttributes = (d->attributes & same) | FILE_ATTRIBUTE_DIRECTORY;
                SetFileInformationByHandle(h, FileBasicInfo, &info, sizeof info);
                CloseHandle(h);
            }
        }
        if (d->take) take_folder(d);
        free(d->from); free(d->to); free(d);
        d = up;
    }
}

static void add(Job *j) {
    BOOL folder = (j->attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    InterlockedIncrement(&j->dir->left);
    if (!folder) {
        InterlockedIncrement64(&numbers[FILES_ALL]);
        InterlockedAdd64(&numbers[BYTES_ALL], (LONG64)j->size);
    }
    AcquireSRWLockExclusive(&lock);
    waiting++;
    if (folder) {
        listing++;
        j->next = folders;
        folders = j;
    } else {
        j->next = NULL;
        if (files_last) files_last->next = j; else files = j;
        files_last = j;
    }
    ReleaseSRWLockExclusive(&lock);
    WakeConditionVariable(&more);
}

static Job *new_job(Dir *dir, const WIN32_FIND_DATAW *f) {
    size_t n = wcslen(f->cFileName) + 1;
    Job *j = malloc(sizeof(Job) + n * sizeof(WCHAR));
    if (!j) return NULL;
    j->next = NULL;
    j->dir = dir;
    j->size = (uint64_t)f->nFileSizeHigh << 32 | f->nFileSizeLow;
    j->attributes = f->dwFileAttributes;
    j->tag = f->dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT ? f->dwReserved0 : 0;
    j->written = f->ftLastWriteTime;
    j->as = NULL;
    j->hold = j->erase = FALSE;
    memcpy(j->name, f->cFileName, n * sizeof(WCHAR));
    return j;
}

typedef struct { uint64_t told; } Share;

static DWORD CALLBACK on_progress(LARGE_INTEGER all, LARGE_INTEGER now, LARGE_INTEGER stream_all, LARGE_INTEGER stream_now,
                                  DWORD stream, DWORD why, HANDLE from, HANDLE to, void *mine) {
    (void)all; (void)stream_all; (void)stream_now; (void)stream; (void)why; (void)from; (void)to;
    Share *s = mine;
    InterlockedAdd64(&numbers[BYTES], (LONG64)((uint64_t)now.QuadPart - s->told));
    s->told = (uint64_t)now.QuadPart;
    WaitForSingleObject(go, INFINITE);
    return PROGRESS_CONTINUE;
}

static BOOL is_taken(DWORD error) { return error == ERROR_FILE_EXISTS || error == ERROR_ALREADY_EXISTS; }

// Moves something on the same drive, or gives a complete copy its real name. Another program may be looking at
// it just then, so it tries for a while. One at a time: two in the same folder get in each other's way, and then
// 3000 files took 10 seconds instead of 1.
static DWORD give_name(const WCHAR *temp, const WCHAR *to, BOOL replace) {
    static SRWLOCK one = SRWLOCK_INIT;
    for (int i = 0;; i++) {
        AcquireSRWLockExclusive(&one);
        DWORD e = MoveFileExW(temp, to, replace ? MOVEFILE_REPLACE_EXISTING : 0) ? 0 : GetLastError();
        ReleaseSRWLockExclusive(&one);
        if (!e) return 0;
        // Windows also says "access denied" when a folder has the name.
        if (!replace && e == ERROR_ACCESS_DENIED && GetFileAttributesW(to) != INVALID_FILE_ATTRIBUTES) return ERROR_ALREADY_EXISTS;
        if ((e != ERROR_ACCESS_DENIED && e != ERROR_SHARING_VIOLATION) || i == 20) return e;
        Sleep(25);
    }
}

// Only ever for a file that was just made here.
static void drop_temp(const WCHAR *temp) {
    SetFileAttributesW(temp, FILE_ATTRIBUTE_NORMAL);
    DeleteFileW(temp);
}

// The first step of moving a file to another drive: from now on nobody can write to it. It fails when somebody
// is doing that already, or when it couldn't be taken away afterwards.
static HANDLE lock_original(const WCHAR *from, DWORD *error) {
    const DWORD all = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
    HANDLE h = CreateFileW(from, DELETE, all, NULL, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (h != INVALID_HANDLE_VALUE) {
        CloseHandle(h);
        h = CreateFileW(from, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    }
    if (h == INVALID_HANDLE_VALUE) *error = GetLastError();
    return h;
}

// Makes sure that a copy is complete and really on its drive.
static DWORD make_sure(const WCHAR *from, const WCHAR *to) {
    WIN32_FILE_ATTRIBUTE_DATA a, b;
    if (!GetFileAttributesExW(from, GetFileExInfoStandard, &a) || !GetFileAttributesExW(to, GetFileExInfoStandard, &b)) return GetLastError();
    int64_t x = (int64_t)((uint64_t)a.ftLastWriteTime.dwHighDateTime << 32 | a.ftLastWriteTime.dwLowDateTime);
    int64_t y = (int64_t)((uint64_t)b.ftLastWriteTime.dwHighDateTime << 32 | b.ftLastWriteTime.dwLowDateTime);
    // Memory cards and sticks keep dates only to two seconds.
    if (a.nFileSizeHigh != b.nFileSizeHigh || a.nFileSizeLow != b.nFileSizeLow || x - y > 20000000 || y - x > 20000000) return ERROR_CRC;
    // Windows writes only later by itself, and a stick may be pulled out before that.
    BOOL locked = (b.dwFileAttributes & FILE_ATTRIBUTE_READONLY) != 0;
    if (locked) SetFileAttributesW(to, b.dwFileAttributes & ~(DWORD)FILE_ATTRIBUTE_READONLY);
    DWORD error = 0;
    HANDLE h = CreateFileW(to, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (h == INVALID_HANDLE_VALUE || !FlushFileBuffers(h)) error = GetLastError();
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    if (locked) SetFileAttributesW(to, b.dwFileAttributes);
    return error;
}

// The last step: the original goes. When that fails its copy goes instead, so there is always one of it. The copy
// stays when it replaced something, because then nothing would be left there.
static DWORD take_away(const WCHAR *from, const WCHAR *to, BOOL replaced) {
    DWORD error = make_sure(from, to);
    if (!error) {
        // From here on the copy may be the only one, so nothing may take it for half a file any more. Its date
        // can't tell on drives that keep dates less precisely.
        note_end();
        HANDLE h = CreateFileW(from, DELETE | FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, NULL);
        if (h == INVALID_HANDLE_VALUE) error = GetLastError();
        else {
            FILE_DISPOSITION_INFO_EX now = { FILE_DISPOSITION_FLAG_DELETE | FILE_DISPOSITION_FLAG_POSIX_SEMANTICS | FILE_DISPOSITION_FLAG_IGNORE_READONLY_ATTRIBUTE };
            if (!SetFileInformationByHandle(h, FileDispositionInfoEx, &now, sizeof now)) {
                // Drives that aren't NTFS know only the older way, which refuses files that are read-only.
                DWORD a = GetFileAttributesW(from);
                FILE_DISPOSITION_INFO gone = { TRUE };
                if (a & FILE_ATTRIBUTE_READONLY) SetFileAttributesW(from, a & ~(DWORD)FILE_ATTRIBUTE_READONLY);
                if (!SetFileInformationByHandle(h, FileDispositionInfo, &gone, sizeof gone)) {
                    error = GetLastError();
                    if (a & FILE_ATTRIBUTE_READONLY) SetFileAttributesW(from, a);
                }
            }
            CloseHandle(h);
        }
    }
    if (error && !replaced) drop_temp(to);
    return error;
}

// FAT32 takes files up to 4 GB. Windows would only say that the drive is full.
static BOOL too_large_for(uint64_t size, const WCHAR *folder) {
    WCHAR root[MAX_PATH + 1], system[MAX_PATH + 1];
    if (size <= UINT32_MAX || !GetVolumePathNameW(folder, root, MAX_PATH) || !GetVolumeInformationW(root, NULL, 0, NULL, NULL, NULL, system, MAX_PATH)) return FALSE;
    return wcsncmp(system, L"FAT", 3) == 0;
}

static void copy_file(Job *j) {
    WCHAR *from = join(j->dir->from, j->name), *to = join(j->dir->to, j->as ? j->as : j->name), *temp = NULL;
    Share share = {0};
    BOOL careful = j->hold || j->erase || j->size >= CAREFUL_FROM, moved = FALSE;
    DWORD first = 0;
    if (moving && !j->dir->away && from && to) {
        first = pretend_far ? ERROR_NOT_SAME_DEVICE : give_name(from, to, j->erase);
        moved = !first;
        if (first == ERROR_NOT_SAME_DEVICE) first = 0;
    }
    if (careful && !moved && !first) {
        WCHAR name[48];
        swprintf(name, 48, L"~grew-%lx-%lx.tmp", GetCurrentProcessId(), (DWORD)InterlockedIncrement(&temp_number));
        temp = join(j->dir->to, name);
    }
    DWORD error = first ? first : from && to && (temp || !careful || moved) ? 0 : ERROR_NOT_ENOUGH_MEMORY;
    // Looked at first, so a large file isn't copied for nothing. `give_name` makes sure.
    if (!error && !moved && too_large_for(j->size, j->dir->to)) error = ERROR_FILE_TOO_LARGE;
    if (!error && !moved && !j->hold && !j->erase && !j->dir->fresh && GetFileAttributesW(to) != INVALID_FILE_ATTRIBUTES) error = ERROR_ALREADY_EXISTS;
    HANDLE original = INVALID_HANDLE_VALUE;
    if (!error && moving && !moved) original = lock_original(from, &error);
    if (moved) InterlockedAdd64(&numbers[BYTES], (LONG64)j->size);
    else if (!error) {
        note_start(temp ? temp : to, j->written);
        if (CopyFileExW(from, temp ? temp : to, on_progress, &share, &stop, COPY_FILE_FAIL_IF_EXISTS | (moving ? COPY_FILE_COPY_SYMLINK : 0))) {
            if (j->hold) note_held(temp);
            else if (temp && (error = give_name(temp, to, j->erase))) drop_temp(temp);
            if (!error && moving) error = take_away(from, to, j->erase);
        } else {
            // Windows takes away what it didn't finish. Never delete `to` here: it may be the user's own file.
            error = GetLastError();
            if (temp && !is_taken(error)) drop_temp(temp);
            // Windows also says "access denied" when a folder has the name.
            if (!temp && error == ERROR_ACCESS_DENIED && GetFileAttributesW(to) != INVALID_FILE_ATTRIBUTES) error = ERROR_ALREADY_EXISTS;
        }
        note_end();
    }
    if (original != INVALID_HANDLE_VALUE) CloseHandle(original);
    if (!error) {
        InterlockedIncrement64(&numbers[FILES]);
        if (j->hold) tell(HELD, 0, temp, to);
        if (j->erase) tell(OVER, 0, from, to);
        // Taking away a copy wouldn't bring back what it erased, so that isn't offered.
        if (!j->hold && !(j->erase && !moving) && !j->dir->fresh) tell(MADE, 0, from, to);
    } else {
        InterlockedAdd64(&numbers[BYTES], -(LONG64)share.told);
        if (error == ERROR_DISK_FULL || error == ERROR_HANDLE_DISK_FULL) {
            InterlockedExchange64(&numbers[FULL], 1);
            stop = TRUE;
        }
        if (is_taken(error)) tell(CLASH, 0, from, to);
        else if (error != ERROR_REQUEST_ABORTED && from && to) tell(FAILED, error, from, to);
    }
    free(from); free(to); free(temp);
}

// Makes the same link again instead of copying what it leads to: that could be a whole drive, or the
// folder it is in.
static DWORD copy_link(const WCHAR *from, const WCHAR *to) {
    BYTE *data = malloc(MAXIMUM_REPARSE_DATA_BUFFER_SIZE);
    if (!data) return ERROR_NOT_ENOUGH_MEMORY;
    DWORD error = 0, got = 0;
    HANDLE h = CreateFileW(from, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                           FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (h == INVALID_HANDLE_VALUE) error = GetLastError();
    else {
        if (!DeviceIoControl(h, FSCTL_GET_REPARSE_POINT, NULL, 0, data, MAXIMUM_REPARSE_DATA_BUFFER_SIZE, &got, NULL)) error = GetLastError();
        CloseHandle(h);
    }
    if (!error && !CreateDirectoryW(to, NULL)) error = GetLastError();
    else if (!error) {
        h = CreateFileW(to, GENERIC_WRITE, 0, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
        if (h == INVALID_HANDLE_VALUE) error = GetLastError();
        else {
            if (!DeviceIoControl(h, FSCTL_SET_REPARSE_POINT, data, got, NULL, 0, &got, NULL)) error = GetLastError();
            CloseHandle(h);
        }
        // An empty folder would look as if the link had been copied.
        if (error) RemoveDirectoryW(to);
    }
    free(data);
    return error;
}

static void list_folder(Dir *d) {
    WCHAR *all = join(d->from, L"*");
    WIN32_FIND_DATAW f;
    HANDLE h = all ? FindFirstFileExW(all, FindExInfoBasic, &f, FindExSearchNameMatch, NULL, FIND_FIRST_EX_LARGE_FETCH) : INVALID_HANDLE_VALUE;
    DWORD error = all ? 0 : ERROR_NOT_ENOUGH_MEMORY;
    if (all && h == INVALID_HANDLE_VALUE) error = GetLastError();
    while (h != INVALID_HANDLE_VALUE && !stop) {
        if (wcscmp(f.cFileName, L".") != 0 && wcscmp(f.cFileName, L"..") != 0) {
            Job *j = new_job(d, &f);
            if (!j) { error = ERROR_NOT_ENOUGH_MEMORY; break; }
            add(j);
        }
        if (!FindNextFileW(h, &f)) {
            error = GetLastError();
            break;
        }
    }
    if (h != INVALID_HANDLE_VALUE) FindClose(h);
    if (error && error != ERROR_NO_MORE_FILES && error != ERROR_FILE_NOT_FOUND) tell(FAILED, error, d->from, d->to);
    free(all);
}

static void copy_folder(Job *j) {
    WCHAR *from = join(j->dir->from, j->name), *to = join(j->dir->to, j->as ? j->as : j->name);
    Dir *d = calloc(1, sizeof(Dir));
    DWORD error = from && to && d ? 0 : ERROR_NOT_ENOUGH_MEMORY;
    BOOL link = IsReparseTagNameSurrogate(j->tag), away = j->dir->away;
    if (!error && moving && !away) {
        error = pretend_far ? ERROR_NOT_SAME_DEVICE : give_name(from, to, FALSE);
        if (!error) {
            if (!j->dir->fresh) tell(MADE, 0, from, to);
            free(from); free(to); free(d);
            return;
        }
        DWORD a = GetFileAttributesW(to);
        if (error == ERROR_NOT_SAME_DEVICE) { away = TRUE; error = 0; }
        else if (is_taken(error) && !link && a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY)) error = 0;
    }
    if (!error && link) {
        error = copy_link(from, to);
        // Only the link goes, not what it leads to.
        if (!error && moving && !RemoveDirectoryW(from)) {
            error = GetLastError();
            RemoveDirectoryW(to);
        }
        if (!error && !j->dir->fresh) tell(MADE, 0, from, to);
    } else if (!error) {
        BOOL fresh = CreateDirectoryW(to, NULL);
        if (!fresh) error = GetLastError();
        if (error == ERROR_ALREADY_EXISTS) {
            // It joins a folder of the same name, but a file stays as it is.
            DWORD a = GetFileAttributesW(to);
            if (a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY)) error = 0;
        }
        // What is there may be a link that leads somewhere else.
        if (!error && !grew_place_ok(to, fence)) {
            if (fresh) RemoveDirectoryW(to);
            InterlockedIncrement64(&numbers[REFUSED]);
            error = ERROR_ACCESS_DENIED;
        }
        if (!error) {
            if (fresh && !j->dir->fresh) tell(MADE, 0, from, to);
            InterlockedIncrement(&j->dir->left);
            *d = (Dir){ .up = j->dir, .from = from, .to = to, .fresh = fresh, .away = away, .take = moving, .left = 1, .attributes = j->attributes, .written = j->written };
            list_folder(d);
            leave(d);
            return;
        }
    }
    if (error && from && to) tell(is_taken(error) ? CLASH : FAILED, is_taken(error) ? 0 : error, from, to);
    free(from); free(to); free(d);
}

static DWORD WINAPI work(void *mine) {
    slot = slots ? slots + (size_t)mine : NULL;
    AcquireSRWLockExclusive(&lock);
    for (;;) {
        // Folders first: the sooner all are listed, the sooner it is known how much there is to do.
        Job *j = folders ? folders : files;
        if (!j) {
            if (waiting == 0) break;
            SleepConditionVariableSRW(&more, &lock, INFINITE, 0);
            continue;
        }
        BOOL folder = j == folders;
        if (folder) folders = j->next;
        else if (!(files = j->next)) files_last = NULL;
        ReleaseSRWLockExclusive(&lock);
        WaitForSingleObject(go, INFINITE);
        if (!stop) { if (folder) copy_folder(j); else copy_file(j); }
        leave(j->dir);
        free(j->as); free(j);
        AcquireSRWLockExclusive(&lock);
        if (folder && --listing == 0) InterlockedExchange64(&numbers[COUNTED], 1);
        if (--waiting == 0) WakeAllConditionVariable(&more);
    }
    ReleaseSRWLockExclusive(&lock);
    return 0;
}

// Where an open folder really is, or NULL.
static WCHAR *real_of(const WCHAR *path) {
    WCHAR *out = malloc(LONGEST * sizeof(WCHAR));
    DWORD got = 0;
    HANDLE h = CreateFileW(path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    if (h != INVALID_HANDLE_VALUE) {
        if (out) got = GetFinalPathNameByHandleW(h, out, LONGEST, 0);
        CloseHandle(h);
    }
    if (got == 0 || got >= LONGEST) { free(out); return NULL; }
    return out;
}

// Copying a folder into itself would never end.
static BOOL holds(const WCHAR *folder, const WCHAR *dest) {
    WCHAR *a = real_of(folder), *b = real_of(dest);
    size_t n = a ? wcslen(a) : 0;
    BOOL yes = !a || !b || (_wcsnicmp(a, b, n) == 0 && (b[n] == 0 || b[n] == L'\\' || a[n - 1] == L'\\'));
    free(a); free(b);
    return yes;
}

// `photo - Copy.jpg`, then `photo - Copy (2).jpg` and so on, as Windows does. What moves is no copy, so that
// becomes `photo (2).jpg`. NULL when the name is free.
static WCHAR *other_name(const WCHAR *dest, const WCHAR *name, BOOL folder) {
    const WCHAR *dot = folder ? NULL : wcsrchr(name, L'.');
    if (dot == name) dot = NULL;
    size_t stem = dot ? (size_t)(dot - name) : wcslen(name), room = wcslen(name) + 32;
    WCHAR *out = NULL;
    for (unsigned n = 0; n < 100000; n++) {
        WCHAR *path = join(dest, out ? out : name);
        BOOL is_free = !path || GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES;
        free(path);
        if (is_free) return out;
        if (!out && !(out = malloc(room * sizeof(WCHAR)))) return NULL;
        if (moving) swprintf(out, room, L"%.*ls (%u)%ls", (int)stem, name, n + 2, dot ? dot : L"");
        else if (n == 0) swprintf(out, room, L"%.*ls - Copy%ls", (int)stem, name, dot ? dot : L"");
        else swprintf(out, room, L"%.*ls - Copy (%u)%ls", (int)stem, name, n + 1, dot ? dot : L"");
    }
    return out;
}

// Puts something in the queue, to be copied into `dest`. `as` is the name it gets, or NULL for its own. With
// BOTH it gets another one when that is taken, with REPLACE it waits next to what has the name, and with ERASE it
// takes the place of that.
static void add_one(const WCHAR *path, const WCHAR *dest, const WCHAR *as, WCHAR how) {
    WCHAR *from = lengthen(path), *to = _wcsdup(dest);
    WCHAR *cut = from ? wcsrchr(from, L'\\') : NULL;
    Dir *d = calloc(1, sizeof(Dir));
    WIN32_FIND_DATAW f;
    HANDLE h = cut && cut[1] && !wcspbrk(cut, L"*?") ? FindFirstFileExW(from, FindExInfoBasic, &f, FindExSearchNameMatch, NULL, 0) : INVALID_HANDLE_VALUE;
    DWORD error = h == INVALID_HANDLE_VALUE ? GetLastError() : 0;
    if (h != INVALID_HANDLE_VALUE) FindClose(h);
    Job *j = !error && d && to ? new_job(d, &f) : NULL;
    BOOL folder = j && (j->attributes & FILE_ATTRIBUTE_DIRECTORY);
    if (folder && !IsReparseTagNameSurrogate(j->tag) && holds(from, dest)) error = ERROR_BAD_PATHNAME;
    WCHAR *goal = join(dest, as ? as : j ? j->name : L"");
    // What moves has to be allowed to go, and what it replaces is out of the way before.
    if (moving && how == REPLACE) how = 0;
    if (j && !error && moving && !grew_item_ok(from, fence)) {
        InterlockedIncrement64(&numbers[REFUSED]);
        error = ERROR_ACCESS_DENIED;
    }
    // What it would replace may be gone by now.
    if ((how == REPLACE || how == ERASE) && goal && GetFileAttributesW(goal) == INVALID_FILE_ATTRIBUTES) how = 0;
    if (j && !error && how == ERASE && goal && !grew_item_ok(goal, fence)) {
        InterlockedIncrement64(&numbers[REFUSED]);
        error = ERROR_ACCESS_DENIED;
    }
    // A file can't replace itself, whatever paths lead to it, and folders aren't replaced.
    if (j && !error && (how == REPLACE || how == ERASE) && (folder || !goal || holds(from, goal))) error = ERROR_BAD_PATHNAME;
    if (j && error) { free(j); j = NULL; }
    if (!j) {
        tell(FAILED, error ? error : ERROR_NOT_ENOUGH_MEMORY, path, goal && as ? goal : L"");
        free(goal);
        free(from); free(to); free(d);
        return;
    }
    *cut = 0;
    *d = (Dir){ .from = from, .to = to, .left = 1 };
    free(goal);
    if (how == BOTH) j->as = other_name(dest, as ? as : j->name, folder);
    if (as && !j->as) j->as = _wcsdup(as);
    j->hold = how == REPLACE;
    j->erase = how == ERASE;
    add(j);
    leave(d);
}

// `dest` is NULL when `paths` has three texts for each thing: what to do, where it is, and where it goes.
typedef struct { WCHAR *paths, *dest; int32_t options; } Order;

static void add_again(const WCHAR *p) {
    while (*p && !stop) {
        WCHAR how = *p;
        const WCHAR *from = p + wcslen(p) + 1, *to = from + wcslen(from) + 1;
        p = to + wcslen(to) + 1;
        WCHAR *dest = lengthen(to), *cut = dest ? wcsrchr(dest, L'\\') : NULL;
        if (cut) *cut = 0;
        if (cut && cut[1] && grew_place_ok(dest, fence)) add_one(from, dest, cut + 1, how);
        else {
            InterlockedIncrement64(&numbers[REFUSED]);
            tell(FAILED, ERROR_ACCESS_DENIED, from, to);
        }
        free(dest);
    }
}

static DWORD WINAPI run(void *mine) {
    Order *o = mine;
    HANDLE threads[MOST_THREADS];
    DWORD n = 0;
    if (!o->dest || grew_place_ok(o->dest, fence)) {
        open_notes(thread_count + 1);
        // This counts as a job, so the threads don't leave before all is in the queue.
        AcquireSRWLockExclusive(&lock);
        waiting++; listing++;
        ReleaseSRWLockExclusive(&lock);
        for (; n < (DWORD)thread_count; n++) if (!(threads[n] = CreateThread(NULL, 0, work, (void *)(size_t)(n + 1), 0, NULL))) break;
        if (!o->dest) add_again(o->paths);
        else for (const WCHAR *p = o->paths; *p && !stop; p += wcslen(p) + 1) add_one(p, o->dest, NULL, o->options & KEEP_BOTH ? BOTH : 0);
        AcquireSRWLockExclusive(&lock);
        if (--listing == 0) InterlockedExchange64(&numbers[COUNTED], 1);
        if (--waiting == 0) WakeAllConditionVariable(&more);
        ReleaseSRWLockExclusive(&lock);
        work(NULL);
        if (n > 0) WaitForMultipleObjects(n, threads, TRUE, INFINITE);
        while (n > 0) CloseHandle(threads[--n]);
        if (on_hold == 0) close_notes();
    } else {
        InterlockedIncrement64(&numbers[REFUSED]);
    }
    if (stop) InterlockedExchange64(&numbers[STOPPED], 1);
    free(o->paths); free(o->dest); free(o); free(fence);
    fence = NULL;
    InterlockedExchange(&state, ENDED);
    return 0;
}

static WCHAR *keep(const uint16_t *text, size_t units) {
    WCHAR *out = malloc((units + 2) * sizeof(WCHAR));
    if (!out) return NULL;
    memcpy(out, text, units * sizeof(WCHAR));
    out[units] = out[units + 1] = 0;
    return out;
}

// Starts copying `list`, paths with a NUL behind each, into the folder `to`. Lengths leave out the last
// NUL. `threads` is how many files are copied at once. Without `to` it is a second go; see `Order`.
// Returns 0 when it couldn't start.
int32_t grew_copy_start(const uint16_t *list, uint32_t list_units, const uint16_t *to, uint32_t to_units,
                        const uint16_t *only_in, uint32_t only_in_units, int32_t options, int32_t threads) {
    if (only_in_units == 0 || list_units == 0) return 0;
    if (InterlockedCompareExchange(&state, WORKING, IDLE) != IDLE) return 0;
    for (int i = 0; i < NUMBERS; i++) numbers[i] = 0;
    free(report);
    report = NULL;
    report_units = report_room = 0;
    stop = FALSE;
    // `run` works too, so one less has to be started.
    moving = (options & MOVING) != 0;
    pretend_far = (options & PRETEND_FAR) != 0;
    thread_count = threads < 1 ? 0 : threads > MOST_THREADS ? MOST_THREADS - 1 : threads - 1;
    if (!go) go = CreateEventW(NULL, TRUE, TRUE, NULL); else SetEvent(go);
    Order *o = calloc(1, sizeof(Order));
    WCHAR *dest = to_units ? keep(to, to_units) : NULL;
    fence = keep(only_in, only_in_units);
    HANDLE t = NULL;
    if (o && (dest || !to_units) && fence && go) {
        *o = (Order){ .paths = keep(list, list_units), .dest = dest ? lengthen(dest) : NULL, .options = options };
        if (o->paths && (o->dest || !to_units)) t = CreateThread(NULL, 0, run, o, 0, NULL);
    }
    free(dest);
    if (!t) {
        if (o) { free(o->paths); free(o->dest); }
        free(o); free(fence);
        fence = NULL;
        InterlockedExchange(&state, IDLE);
        return 0;
    }
    CloseHandle(t);
    return 1;
}

// How it is going. An end is told once; after that the next copy can start.
int32_t grew_copy_look(uint64_t *out) {
    LONG now = InterlockedCompareExchange(&state, 0, 0);
    for (int i = 0; i < NUMBERS; i++) out[i] = (uint64_t)InterlockedCompareExchange64(&numbers[i], 0, 0);
    if (now == ENDED) InterlockedExchange(&state, IDLE);
    return now;
}

void grew_copy_pause(int32_t on) { if (go) { if (on) ResetEvent(go); else SetEvent(go); } }

// What is complete stays. Files being copied right now go away again.
void grew_copy_stop(void) {
    stop = TRUE;
    if (go) SetEvent(go);
}

// What the copy that just ended did, three texts for each line: see `tell`. Returns how many units that
// takes, and hands it over when it fits.
uint32_t grew_copy_report(uint16_t *out, uint32_t room) {
    if (InterlockedCompareExchange(&state, 0, 0) != IDLE || report_units > UINT32_MAX) return 0;
    uint32_t n = (uint32_t)report_units;
    if (n > 0 && n <= room) memcpy(out, report, n * sizeof(WCHAR));
    return n;
}

static BOOL is_temp(const WCHAR *path) {
    const WCHAR *name = wcsrchr(path, L'\\'), *end = wcsrchr(path, L'.');
    return name && end && wcsncmp(name, L"\\~grew-", 7) == 0 && wcscmp(end, L".tmp") == 0;
}

// Ends the wait of a copy that is to replace something, once that is out of the way. Without `to` the copy
// goes instead. Returns Windows' error number, or 0.
uint32_t grew_copy_settle(const uint16_t *temp, const uint16_t *to) {
    const WCHAR *name = wcsrchr((const WCHAR *)temp, L'\\');
    // Nothing but the temporary files made here can be moved or erased with this.
    if (!is_temp((const WCHAR *)temp)) return ERROR_INVALID_PARAMETER;
    size_t n = (size_t)(name - (const WCHAR *)temp) + 1;
    if (to[0] && (wcsncmp((const WCHAR *)temp, (const WCHAR *)to, n) != 0 || wcschr((const WCHAR *)to + n, L'\\'))) return ERROR_INVALID_PARAMETER;
    WCHAR *from = lengthen((const WCHAR *)temp), *goal = lengthen((const WCHAR *)to);
    DWORD error = from && goal ? 0 : ERROR_NOT_ENOUGH_MEMORY;
    if (!error && to[0]) error = give_name(from, goal, FALSE);
    if (from && (error || !to[0])) drop_temp(from);
    free(from); free(goal);
    if (InterlockedDecrement(&on_hold) <= 0) close_notes();
    return error;
}

// Whether files of this folder come and go through OneDrive or something like it.
static BOOL in_cloud(const WCHAR *folder) {
    typedef HRESULT (WINAPI *Ask)(const WCHAR *, int, void *, DWORD, DWORD *);
    static Ask ask;
    static BOOL looked;
    if (!looked) {
        HMODULE m = LoadLibraryExW(L"cldapi.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (m) ask = (Ask)(void *)GetProcAddress(m, "CfGetSyncRootInfoByPath");
        looked = TRUE;
    }
    int64_t id;  // CF_SYNC_ROOT_INFO_BASIC
    DWORD got = 0;
    return ask && SUCCEEDED(ask(folder, 0, &id, sizeof id, &got));
}

static const WCHAR *without_start(const WCHAR *path) { return wcsncmp(path, L"\\\\?\\", 4) == 0 ? path + 4 : path; }

// Whether this can be done without administrator rights and without the help of a cloud's own program: filling
// a folder, or with `take` moving something out of its folder. If not, Windows' engine does it, which can ask.
int32_t grew_copy_able(const uint16_t *path, int32_t take) {
    const WCHAR *p = (const WCHAR *)path;
    const DWORD all = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
    HANDLE h = CreateFileW(p, take ? DELETE : FILE_ADD_FILE | FILE_ADD_SUBDIRECTORY, all, NULL, OPEN_EXISTING,
                           FILE_FLAG_BACKUP_SEMANTICS | (take ? FILE_FLAG_OPEN_REPARSE_POINT : 0), NULL);
    if (h == INVALID_HANDLE_VALUE) return GetLastError() != ERROR_ACCESS_DENIED;
    CloseHandle(h);
    return 1;
}

int32_t grew_copy_in_cloud(const uint16_t *folder) { return in_cloud(without_start((const WCHAR *)folder)); }

// Whether the drive of a path has a Recycle Bin. Windows keeps none on sticks and memory cards.
int32_t grew_copy_has_bin(const uint16_t *path) {
    WCHAR root[] = L"?:\\";
    root[0] = without_start((const WCHAR *)path)[0];
    return GetDriveTypeW(root) == DRIVE_FIXED;
}

// Attributes, size and date of a file, without opening it. Returns 0 when there is none.
int32_t grew_copy_facts(const uint16_t *path, uint64_t *out) {
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExW((const WCHAR *)path, GetFileExInfoStandard, &a)) return 0;
    out[0] = a.dwFileAttributes;
    out[1] = (uint64_t)a.nFileSizeHigh << 32 | a.nFileSizeLow;
    out[2] = (uint64_t)a.ftLastWriteTime.dwHighDateTime << 32 | a.ftLastWriteTime.dwLowDateTime;
    return 1;
}

// Says in which folder to write down what is being copied.
void grew_copy_notes(const uint16_t *folder) {
    free(notes_folder);
    notes_folder = _wcsdup((const WCHAR *)folder);
}

// Whether the file in a slot was cut off. One that was already there is older than the copy, and a complete
// one has the date of its original.
static BOOL is_half(const Slot *s) {
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExW(s->path, GetFileExInfoStandard, &a) || (a.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) return FALSE;
    return is_temp(s->path) || (CompareFileTime(&a.ftCreationTime, &s->began) >= 0 && CompareFileTime(&a.ftLastWriteTime, &s->written) != 0);
}

typedef struct { WCHAR *text; size_t units, room; } List;

static void add_text(List *l, const WCHAR *path) {
    size_t need = l->units + wcslen(path) + 2;
    if (need > l->room) {
        WCHAR *bigger = realloc(l->text, need * 2 * sizeof(WCHAR));
        if (!bigger) return;
        l->text = bigger;
        l->room = need * 2;
    }
    l->units += put_text(l->text + l->units, path);
}

// Goes through what copies that were cut off left behind. The notes of a Grew that still runs can't be opened.
static void read_notes(List *out, BOOL forget) {
    WCHAR *all = notes_folder ? join(notes_folder, L"copying-*.note") : NULL;
    WIN32_FIND_DATAW f;
    HANDLE find = all ? FindFirstFileW(all, &f) : INVALID_HANDLE_VALUE;
    free(all);
    if (find == INVALID_HANDLE_VALUE) return;
    do {
        WCHAR *path = join(notes_folder, f.cFileName);
        HANDLE h = path ? CreateFileW(path, GENERIC_READ | DELETE, 0, NULL, OPEN_EXISTING, 0, NULL) : INVALID_HANDLE_VALUE;
        free(path);
        if (h == INVALID_HANDLE_VALUE) continue;
        if (forget) {
            FILE_DISPOSITION_INFO gone = { TRUE };
            SetFileInformationByHandle(h, FileDispositionInfo, &gone, sizeof gone);
        } else {
            DWORD size = GetFileSize(h, NULL), got = 0;
            // One more letter, so the last text always ends.
            BYTE *data = size < (1u << 28) ? calloc(1, (size_t)size + sizeof(WCHAR)) : NULL;
            if (data && ReadFile(h, data, size, &got, NULL) && got == size) {
                // The slots come first, as many as there were threads; a path on hold can't look like one.
                size_t at = 0;
                for (; at + sizeof(Slot) <= size && (((Slot *)(data + at))->busy | 1) == 1; at += sizeof(Slot)) {
                    Slot *s = (Slot *)(data + at);
                    s->path[LONGEST - 1] = 0;
                    if (s->busy == 1 && is_half(s)) add_text(out, s->path);
                }
                for (const WCHAR *p = (WCHAR *)(data + at); (BYTE *)p < data + size; p += wcslen(p) + 1) {
                    if (is_temp(p) && GetFileAttributesW(p) != INVALID_FILE_ATTRIBUTES) add_text(out, p);
                }
            }
            free(data);
        }
        CloseHandle(h);
    } while (FindNextFileW(find, &f));
    FindClose(find);
}

// The files that copies left half done when they were cut off. Returns how many units their paths take, and
// hands them over when that fits.
uint32_t grew_copy_leftovers(uint16_t *out, uint32_t room) {
    List l = {0};
    read_notes(&l, FALSE);
    uint32_t n = l.units > UINT32_MAX ? 0 : (uint32_t)l.units;
    if (n > 0 && n <= room) memcpy(out, l.text, n * sizeof(WCHAR));
    free(l.text);
    return n;
}

void grew_copy_forget(void) { read_notes(NULL, TRUE); }

// Windows' header leaves the first three out in C, which would make every call land on the wrong one.
typedef struct Progress Progress;
struct Progress {
    const struct {
        HRESULT (STDMETHODCALLTYPE *QueryInterface)(Progress *, REFIID, void **);
        ULONG (STDMETHODCALLTYPE *AddRef)(Progress *);
        ULONG (STDMETHODCALLTYPE *Release)(Progress *);
        HRESULT (STDMETHODCALLTYPE *StartProgressDialog)(Progress *, HWND, IUnknown *, DWORD, const void *);
        HRESULT (STDMETHODCALLTYPE *StopProgressDialog)(Progress *);
        HRESULT (STDMETHODCALLTYPE *SetTitle)(Progress *, const WCHAR *);
        HRESULT (STDMETHODCALLTYPE *SetAnimation)(Progress *, HINSTANCE, UINT);
        BOOL (STDMETHODCALLTYPE *HasUserCancelled)(Progress *);
        HRESULT (STDMETHODCALLTYPE *SetProgress)(Progress *, DWORD, DWORD);
        HRESULT (STDMETHODCALLTYPE *SetProgress64)(Progress *, ULONGLONG, ULONGLONG);
        HRESULT (STDMETHODCALLTYPE *SetLine)(Progress *, DWORD, const WCHAR *, BOOL, const void *);
    } *lpVtbl;
};

// Waits for a copy to end after Grew's window is closed, with a small window of Windows' own that shows how
// far it is and can stop it. The report stays for `grew_copy_report`.
void grew_copy_finish(void) {
    if (InterlockedCompareExchange(&state, 0, 0) == IDLE) return;
    uint64_t n[NUMBERS];
    Progress *d = NULL;
    BOOL com = SUCCEEDED(CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE));
    grew_copy_pause(FALSE);
    if (SUCCEEDED(CoCreateInstance(&CLSID_ProgressDialog, NULL, CLSCTX_INPROC_SERVER, &IID_IProgressDialog, (void **)&d))) {
        d->lpVtbl->SetTitle(d, L"Grew");
        d->lpVtbl->SetLine(d, 1, moving ? L"Still moving. Cancel keeps what is already moved." : L"Still copying. Cancel keeps what is already copied.", FALSE, NULL);
        d->lpVtbl->StartProgressDialog(d, NULL, NULL, PROGDLG_AUTOTIME, NULL);
    }
    while (grew_copy_look(n) != ENDED) {
        if (d) {
            d->lpVtbl->SetProgress64(d, n[COUNTED] ? n[BYTES] : 0, n[BYTES_ALL] ? n[BYTES_ALL] : 1);
            if (d->lpVtbl->HasUserCancelled(d)) grew_copy_stop();
        }
        Sleep(50);
    }
    if (d) { d->lpVtbl->StopProgressDialog(d); d->lpVtbl->Release(d); }
    if (com) CoUninitialize();
    if (!n[STOPPED] && n[CLASHES] + n[FAILURES] > 0) {
        WCHAR text[200];
        swprintf(text, 200, moving ? L"Moved, except for %llu whose names are taken and %llu that couldn't be moved." : L"Copied, except for %llu whose names are taken and %llu that couldn't be copied.", n[CLASHES], n[FAILURES]);
        MessageBoxW(NULL, text, L"Grew", MB_OK | MB_ICONINFORMATION | MB_SETFOREGROUND);
    }
}

#ifdef TRY
#include <stdio.h>
// try THREADS OPTIONS STOP_AFTER_MS FENCE DEST PATH... : copies and tells how it went.
int wmain(int c, WCHAR **a) {
    static WCHAR list[1 << 20];
    static uint16_t text[1 << 20];
    uint32_t units = 0;
    uint64_t n[NUMBERS];
    for (int i = 6; i < c; i++) { wcscpy(list + units, a[i]); units += (uint32_t)wcslen(a[i]) + 1; }
    if (_wgetenv(L"NOTES")) grew_copy_notes((uint16_t *)_wgetenv(L"NOTES"));
    if (c == 2) {
        uint32_t left = grew_copy_leftovers(text, 1 << 20);
        for (uint32_t i = 0; i < left; i += (uint32_t)wcslen(text + i) + 1) printf("%ls\n", (WCHAR *)text + i);
        if (a[1][0] == L'f') grew_copy_forget();
        return 0;
    }
    ULONGLONG start = GetTickCount64(), limit = (ULONGLONG)_wtoi(a[3]);
    if (!grew_copy_start(list, units, a[5], (uint32_t)wcslen(a[5]), a[4], (uint32_t)wcslen(a[4]), _wtoi(a[2]), _wtoi(a[1]))) { printf("didn't start\n"); return 1; }
    while (grew_copy_look(n) != ENDED) {
        if (limit && GetTickCount64() - start > limit) grew_copy_stop();
        Sleep(2);
    }
    printf("%llu ms: %llu of %llu files, %llu of %llu bytes, clashes %llu, failed %llu, refused %llu, stopped %llu, full %llu\n", GetTickCount64() - start,
           n[FILES], n[FILES_ALL], n[BYTES], n[BYTES_ALL], n[CLASHES], n[FAILURES], n[REFUSED], n[STOPPED], n[FULL]);
    uint32_t got = grew_copy_report(text, 1 << 20);
    for (uint32_t i = 0, k = 0; got <= 1 << 20 && i < got && k < 36; i += (uint32_t)wcslen(text + i) + 1, k++) printf(k % 3 == 2 ? " -> %ls\n" : k % 3 ? " %ls" : "  %ls", (WCHAR *)text + i);
    return 0;
}
#endif
