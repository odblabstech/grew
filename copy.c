// Grew's own copying. Windows still copies each file (CopyFileExW, which keeps dates, attributes and
// what is attached to a file), but several at a time, and Grew decides everything around it.
//
// Three rules keep files safe:
// - Nothing is ever replaced. What has a taken name is left out and reported.
// - A file of 1 MB or more has a temporary name until it is complete, so half a file doesn't look like a
//   whole one. Smaller ones don't: they take about a millisecond, and renaming doubled the time.
// - Every folder is checked against the fence (see guard.c) before anything goes into it.
#include "guard.h"
#include <windows.h>
#include <winioctl.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

enum { IDLE = 0, WORKING = 1, ENDED = 2 };
enum { LONGEST = 32768, MOST_THREADS = 32, CAREFUL_FROM = 1 << 20 };
// Options for `grew_copy_start`.
enum { KEEP_BOTH = 1 };
// Where `grew_copy_look` puts its numbers. COUNTED is 1 once the totals are final.
enum { FILES, FILES_ALL, BYTES, BYTES_ALL, COUNTED, CLASHES, FAILURES, REFUSED, STOPPED, FULL, NUMBERS };
// What a line of the report is about.
enum { MADE = L'M', CLASH = L'C', FAILED = L'F' };

// A folder being copied. It goes once everything in it is done; only then its date is set, because
// each file put in it changes that.
typedef struct Dir {
    struct Dir *up;
    WCHAR *from, *to;  // Both start with `\\?\`, so long paths work.
    BOOL fresh;        // Made by this copy, so everything in it is ours.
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
    WCHAR name[];
} Job;

static volatile LONG state = IDLE;
static volatile LONG64 numbers[NUMBERS];
static WCHAR *fence;
static int thread_count;

static SRWLOCK lock = SRWLOCK_INIT;  // For everything up to `report_room`.
static CONDITION_VARIABLE more = CONDITION_VARIABLE_INIT;
static Job *folders, *files, *files_last;
static size_t waiting, listing;  // Jobs not finished, and folders among them.
static WCHAR *report;
static size_t report_units, report_room;

static BOOL stop;  // CopyFileExW watches this one too.
static HANDLE go;  // Not signalled while paused.
static volatile LONG temp_number;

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

// Gives a complete copy its real name. Another program may be looking at it just then, so it tries for a while.
static DWORD give_name(const WCHAR *temp, const WCHAR *to) {
    for (int i = 0;; i++) {
        if (MoveFileExW(temp, to, 0)) return 0;
        DWORD e = GetLastError();
        // Windows also says "access denied" when a folder has the name.
        if (e == ERROR_ACCESS_DENIED && GetFileAttributesW(to) != INVALID_FILE_ATTRIBUTES) return ERROR_ALREADY_EXISTS;
        if ((e != ERROR_ACCESS_DENIED && e != ERROR_SHARING_VIOLATION) || i == 20) return e;
        Sleep(25);
    }
}

// Only ever for a temporary file made here.
static void drop_temp(const WCHAR *temp) {
    SetFileAttributesW(temp, FILE_ATTRIBUTE_NORMAL);
    DeleteFileW(temp);
}

static void copy_file(Job *j) {
    WCHAR *from = join(j->dir->from, j->name), *to = join(j->dir->to, j->as ? j->as : j->name), *temp = NULL;
    Share share = {0};
    if (j->size >= CAREFUL_FROM) {
        WCHAR name[48];
        swprintf(name, 48, L"~grew-%lx-%lx.tmp", GetCurrentProcessId(), (DWORD)InterlockedIncrement(&temp_number));
        temp = join(j->dir->to, name);
    }
    DWORD error = from && to && (temp || j->size < CAREFUL_FROM) ? 0 : ERROR_NOT_ENOUGH_MEMORY;
    // Looked at first, so a large file isn't copied for nothing. `give_name` makes sure.
    if (!error && !j->dir->fresh && GetFileAttributesW(to) != INVALID_FILE_ATTRIBUTES) error = ERROR_ALREADY_EXISTS;
    if (!error) {
        if (CopyFileExW(from, temp ? temp : to, on_progress, &share, &stop, COPY_FILE_FAIL_IF_EXISTS)) {
            if (temp && (error = give_name(temp, to))) drop_temp(temp);
        } else {
            // Windows takes away what it didn't finish. Never delete `to` here: it may be the user's own file.
            error = GetLastError();
            if (temp && !is_taken(error)) drop_temp(temp);
            // Windows also says "access denied" when a folder has the name.
            if (!temp && error == ERROR_ACCESS_DENIED && GetFileAttributesW(to) != INVALID_FILE_ATTRIBUTES) error = ERROR_ALREADY_EXISTS;
        }
    }
    if (!error) {
        InterlockedIncrement64(&numbers[FILES]);
        if (!j->dir->fresh) tell(MADE, 0, from, to);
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
    if (!error && IsReparseTagNameSurrogate(j->tag)) {
        error = copy_link(from, to);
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
            *d = (Dir){ .up = j->dir, .from = from, .to = to, .fresh = fresh, .left = 1, .attributes = j->attributes, .written = j->written };
            list_folder(d);
            leave(d);
            return;
        }
    }
    if (error && from && to) tell(is_taken(error) ? CLASH : FAILED, is_taken(error) ? 0 : error, from, to);
    free(from); free(to); free(d);
}

static DWORD WINAPI work(void *unused) {
    (void)unused;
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

// `photo - Copy.jpg`, then `photo - Copy (2).jpg` and so on, as Windows does. NULL when the name is free.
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
        if (n == 0) swprintf(out, room, L"%.*ls - Copy%ls", (int)stem, name, dot ? dot : L"");
        else swprintf(out, room, L"%.*ls - Copy (%u)%ls", (int)stem, name, n + 1, dot ? dot : L"");
    }
    return out;
}

// Puts one of the things the user picked in the queue.
static void add_picked(const WCHAR *path, const WCHAR *dest, int32_t options) {
    WCHAR *from = lengthen(path), *to = _wcsdup(dest);
    WCHAR *cut = from ? wcsrchr(from, L'\\') : NULL;
    Dir *d = calloc(1, sizeof(Dir));
    WIN32_FIND_DATAW f;
    HANDLE h = cut && cut[1] && !wcspbrk(cut, L"*?") ? FindFirstFileExW(from, FindExInfoBasic, &f, FindExSearchNameMatch, NULL, 0) : INVALID_HANDLE_VALUE;
    DWORD error = h == INVALID_HANDLE_VALUE ? GetLastError() : 0;
    if (h != INVALID_HANDLE_VALUE) FindClose(h);
    Job *j = !error && d && to ? new_job(d, &f) : NULL;
    if (j && (f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && !IsReparseTagNameSurrogate(j->tag) && holds(from, dest)) {
        error = ERROR_BAD_PATHNAME;
        free(j);
        j = NULL;
    }
    if (!j) {
        tell(FAILED, error ? error : ERROR_NOT_ENOUGH_MEMORY, path, L"");
        free(from); free(to); free(d);
        return;
    }
    *cut = 0;
    *d = (Dir){ .from = from, .to = to, .left = 1 };
    if (options & KEEP_BOTH) j->as = other_name(dest, j->name, (j->attributes & FILE_ATTRIBUTE_DIRECTORY) != 0);
    add(j);
    leave(d);
}

typedef struct { WCHAR *paths, *dest; int32_t options; } Order;

static DWORD WINAPI run(void *mine) {
    Order *o = mine;
    HANDLE threads[MOST_THREADS];
    DWORD n = 0;
    if (grew_place_ok(o->dest, fence)) {
        // This counts as a job, so the threads don't leave before all is in the queue.
        AcquireSRWLockExclusive(&lock);
        waiting++; listing++;
        ReleaseSRWLockExclusive(&lock);
        for (; n < (DWORD)thread_count; n++) if (!(threads[n] = CreateThread(NULL, 0, work, NULL, 0, NULL))) break;
        for (const WCHAR *p = o->paths; *p && !stop; p += wcslen(p) + 1) add_picked(p, o->dest, o->options);
        AcquireSRWLockExclusive(&lock);
        if (--listing == 0) InterlockedExchange64(&numbers[COUNTED], 1);
        if (--waiting == 0) WakeAllConditionVariable(&more);
        ReleaseSRWLockExclusive(&lock);
        work(NULL);
        if (n > 0) WaitForMultipleObjects(n, threads, TRUE, INFINITE);
        while (n > 0) CloseHandle(threads[--n]);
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
// NUL. `threads` is how many files are copied at once. Returns 0 when it couldn't start.
int32_t grew_copy_start(const uint16_t *list, uint32_t list_units, const uint16_t *to, uint32_t to_units,
                        const uint16_t *only_in, uint32_t only_in_units, int32_t options, int32_t threads) {
    if (only_in_units == 0 || list_units == 0 || to_units == 0) return 0;
    if (InterlockedCompareExchange(&state, WORKING, IDLE) != IDLE) return 0;
    for (int i = 0; i < NUMBERS; i++) numbers[i] = 0;
    free(report);
    report = NULL;
    report_units = report_room = 0;
    stop = FALSE;
    // `run` works too, so one less has to be started.
    thread_count = threads < 1 ? 0 : threads > MOST_THREADS ? MOST_THREADS - 1 : threads - 1;
    if (!go) go = CreateEventW(NULL, TRUE, TRUE, NULL); else SetEvent(go);
    Order *o = calloc(1, sizeof(Order));
    WCHAR *dest = keep(to, to_units);
    fence = keep(only_in, only_in_units);
    HANDLE t = NULL;
    if (o && dest && fence && go) {
        *o = (Order){ .paths = keep(list, list_units), .dest = lengthen(dest), .options = options };
        if (o->paths && o->dest) t = CreateThread(NULL, 0, run, o, 0, NULL);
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

#ifdef TRY
#include <stdio.h>
// try THREADS OPTIONS STOP_AFTER_MS FENCE DEST PATH... : copies and tells how it went.
int wmain(int c, WCHAR **a) {
    static WCHAR list[1 << 20];
    static uint16_t text[1 << 20];
    uint32_t units = 0;
    uint64_t n[NUMBERS];
    for (int i = 6; i < c; i++) { wcscpy(list + units, a[i]); units += (uint32_t)wcslen(a[i]) + 1; }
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
