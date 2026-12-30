// Copies, moves and recycles files with Windows' own IFileOperation, and passes files through the
// clipboard. In C because Windows offers the first only as COM objects, which Blood can't call yet.
//
// Windows asks the user about files with the same name, and shows how far a long copy is.
#define COBJMACROS
#include "guard.h"
#include <windows.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <shellapi.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

enum { IDLE = 0, WORKING = 1, ENDED = 2 };
// PUT_BACK moves each thing to a place and name of its own: `paths` has where it is and where it goes in turn.
enum { RECYCLE = 1, COPY = 2, MOVE = 3, PUT_BACK = 4 };
// Where `counts` keeps what happened.
enum { ERASED = 0, NO_BIN = 1, REFUSED = 2, STOPPED = 3, FAILED = 4, SKIPPED = 5, REPLACED = 6, COUNTS = 7 };
enum { LONGEST = 32768 };
// The user told Windows to leave a file out. It counts as a success.
#define USER_SKIPPED ((HRESULT)0x00270005L)
// A folder joins one of the same name, or the user still has to be asked: nothing has happened yet.
#define FOLDER_MERGED ((HRESULT)0x00270006L)
#define ASKS_LATER ((HRESULT)0x0027000BL)

// One at a time: `state` is WORKING while the thread below owns the others.
static volatile LONG state = IDLE;
static uint32_t counts[COUNTS];
static int32_t kind;
static BOOL keep_both;
static BOOL from_clip;  // What is moved was cut, and not dragged.
static WCHAR *paths;  // Each ends with a NUL, and the last with two.
static WCHAR *dest;
static WCHAR *fence;  // What may change; see guard.c.
static DWORD clip;    // Which clipboard the files came from.

// What really happened, so it can be undone: where each thing was and where it is now, both with a
// NUL behind them. What moved along inside a folder isn't told apart.
static WCHAR *story;
static size_t story_units, story_room;
static WCHAR *last_from, *last_to;
// Something was already there under the name the next copy or move would get.
static BOOL taken;
static WCHAR *will_be;

static void forget_story(void) {
    free(story); free(last_from); free(last_to); free(will_be);
    story = last_from = last_to = will_be = NULL;
    taken = FALSE;
    story_units = story_room = 0;
}

static BOOL below(const WCHAR *path, const WCHAR *folder) {
    size_t n = folder ? wcslen(folder) : 0;
    return n > 0 && wcsncmp(path, folder, n) == 0 && path[n] == L'\\';
}

static WCHAR *path_of(IShellItem *item) {
    WCHAR *shell = NULL;
    if (!item || FAILED(IShellItem_GetDisplayName(item, SIGDN_FILESYSPATH, &shell)) || !shell) return NULL;
    WCHAR *own = _wcsdup(shell);
    CoTaskMemFree(shell);
    return own;
}

// Without memory for it the change still counts, but can't be undone.
static void note(IShellItem *old, IShellItem *made) {
    WCHAR *from = path_of(old), *to = path_of(made);
    if (from && to && !(below(from, last_from) && below(to, last_to))) {
        size_t a = wcslen(from) + 1, b = wcslen(to) + 1;
        if (story_units + a + b > story_room) {
            size_t room = (story_units + a + b) * 2;
            WCHAR *more = realloc(story, room * sizeof(WCHAR));
            if (more) { story = more; story_room = room; }
        }
        if (story_units + a + b <= story_room) {
            memcpy(story + story_units, from, a * sizeof(WCHAR));
            memcpy(story + story_units + a, to, b * sizeof(WCHAR));
            story_units += a + b;
        }
        free(last_from); free(last_to);
        last_from = from; last_to = to;
        return;
    }
    free(from); free(to);
}

// Whether this may be moved, renamed or deleted.
static BOOL may_take(IShellItem *item) {
    WCHAR *path = path_of(item);
    BOOL ok = path && grew_item_ok(path, fence);
    free(path);
    return ok;
}

// Whether things may be put in this folder.
static BOOL may_fill(IShellItem *folder) {
    WCHAR *path = path_of(folder);
    BOOL ok = path && grew_place_ok(path, fence);
    free(path);
    return ok;
}

typedef IFileOperationProgressSink Sink;

static HRESULT allow(BOOL ok) {
    if (ok) return S_OK;
    counts[REFUSED]++;
    return E_ABORT;
}

static HRESULT STDMETHODCALLTYPE query(Sink *me, REFIID id, void **out) {
    if (IsEqualIID(id, &IID_IUnknown) || IsEqualIID(id, &IID_IFileOperationProgressSink)) {
        *out = me;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}
// There is only one and it is never freed, so nothing is counted.
static ULONG STDMETHODCALLTYPE add_ref(Sink *me) { (void)me; return 2; }
static ULONG STDMETHODCALLTYPE release(Sink *me) { (void)me; return 1; }
static HRESULT STDMETHODCALLTYPE nothing(Sink *me) { (void)me; return S_OK; }
static HRESULT STDMETHODCALLTYPE finish(Sink *me, HRESULT hr) { (void)me; (void)hr; return S_OK; }
static HRESULT STDMETHODCALLTYPE progress(Sink *me, UINT all, UINT now) { (void)me; (void)all; (void)now; return S_OK; }

#ifdef TRY
#include <stdio.h>
static void tell(const char *what, DWORD f, IShellItem *item, IShellItem *to, HRESULT hr) {
    WCHAR *a = NULL, *b = NULL;
    if (item) IShellItem_GetDisplayName(item, SIGDN_FILESYSPATH, &a);
    if (to) IShellItem_GetDisplayName(to, SIGDN_FILESYSPATH, &b);
    printf("  %s flags %lx hr %lx  %ls -> %ls\n", what, f, hr, a ? a : L"-", b ? b : L"-");
    fflush(stdout);
}
#else
#define tell(what, f, item, to, hr) ((void)0)
#endif

// Windows tells about each thing just before it changes it, also those deep in a folder.
static HRESULT STDMETHODCALLTYPE pre_rename(Sink *me, DWORD f, IShellItem *i, LPCWSTR n) {
    (void)me; (void)f; (void)n;
    tell("pre-rename", f, i, NULL, 0);
    return allow(may_take(i));
}
static HRESULT STDMETHODCALLTYPE post_rename(Sink *me, DWORD f, IShellItem *i, LPCWSTR n, HRESULT hr, IShellItem *c) {
    (void)me; (void)f; (void)i; (void)n; (void)hr; (void)c; return S_OK;
}
// Notes whether the name is taken, to tell afterwards whether something was replaced.
static void look_ahead(IShellItem *item, IShellItem *to, LPCWSTR name) {
    WCHAR *from = path_of(item), *folder = path_of(to);
    taken = FALSE;
    if (from && folder) {
        const WCHAR *last = wcsrchr(from, L'\\');
        const WCHAR *as = name && *name ? name : last ? last + 1 : L"";
        size_t n = wcslen(folder) + wcslen(as) + 2;
        WCHAR *path = malloc(n * sizeof(WCHAR));
        if (path) {
            swprintf(path, n, L"%ls\\%ls", folder, as);
            taken = GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES;
            free(will_be);
            will_be = path;
        }
    }
    free(from); free(folder);
}

static HRESULT STDMETHODCALLTYPE pre_move(Sink *me, DWORD f, IShellItem *i, IShellItem *to, LPCWSTR n) {
    (void)me; (void)f;
    tell("pre-move", f, i, to, 0);
    look_ahead(i, to, n);
    return allow((kind == MOVE || kind == PUT_BACK) && may_take(i) && may_fill(to));
}
static HRESULT STDMETHODCALLTYPE pre_copy(Sink *me, DWORD f, IShellItem *i, IShellItem *to, LPCWSTR n) {
    (void)me; (void)f;
    tell("pre-copy", f, i, to, 0);
    look_ahead(i, to, n);
    return allow(kind != RECYCLE && may_fill(to));
}
static HRESULT STDMETHODCALLTYPE post_put(Sink *me, DWORD f, IShellItem *i, IShellItem *to, LPCWSTR n, HRESULT hr, IShellItem *c) {
    (void)me; (void)f; (void)to; (void)n;
    tell("post-copy/move", f, i, to, hr);
    if (hr == USER_SKIPPED) counts[SKIPPED]++;
    if (FAILED(hr) || !c || hr == USER_SKIPPED || hr == FOLDER_MERGED || hr == ASKS_LATER) return S_OK;
    WCHAR *made = path_of(c);
    BOOL replaced = taken && made && will_be && _wcsicmp(made, will_be) == 0;
    free(made);
    if (replaced) counts[REPLACED]++;
    // Taking away a copy that replaced something wouldn't bring that back, so it isn't noted.
    if (kind != COPY || !replaced) note(i, c);
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE pre_new(Sink *me, DWORD f, IShellItem *to, LPCWSTR n) {
    (void)me; (void)f; (void)n;
    tell("pre-new", f, NULL, to, 0);
    return allow(may_fill(to));
}
static HRESULT STDMETHODCALLTYPE post_new(Sink *me, DWORD f, IShellItem *to, LPCWSTR n, LPCWSTR t, DWORD a, HRESULT hr, IShellItem *c) {
    (void)me; (void)f; (void)to; (void)n; (void)t; (void)a; (void)hr; (void)c; return S_OK;
}

// Windows erases for good what it can't recycle, in two cases:
// - The place has no Recycle Bin. Windows says so in `pre_delete`, and we stop it there.
// - The thing is too large. `pre_delete` isn't told (tried on Windows 11), so FOF_WANTNUKEWARNING must
//   stay: with it Windows asks the user first, and without it the file is silently gone.
static HRESULT STDMETHODCALLTYPE pre_delete(Sink *me, DWORD flags, IShellItem *item) {
    (void)me;
    tell("pre-delete", flags, item, NULL, 0);
    if (kind == RECYCLE && !(flags & TSF_DELETE_RECYCLE_IF_POSSIBLE)) {
        counts[NO_BIN]++;
        return E_ABORT;
    }
    return allow(may_take(item));
}
static HRESULT STDMETHODCALLTYPE post_delete(Sink *me, DWORD flags, IShellItem *item, HRESULT hr, IShellItem *in_bin) {
    (void)me; (void)flags; (void)item;
    tell(in_bin ? "post-delete (in bin)" : "post-delete (not in bin)", flags, item, NULL, hr);
    if (kind == RECYCLE && SUCCEEDED(hr)) {
        if (in_bin) note(item, in_bin); else counts[ERASED]++;
    }
    return S_OK;
}

static IFileOperationProgressSinkVtbl calls = {
    query, add_ref, release, nothing, finish, pre_rename, post_rename, pre_move, post_put,
    pre_copy, post_put, pre_delete, post_delete, pre_new, post_new, progress, nothing, nothing, nothing,
};
static Sink sink = { .lpVtbl = &calls };

static HRESULT add(IFileOperation *op, const WCHAR *path, IShellItem *to) {
    IShellItem *item = NULL;
    HRESULT hr = SHCreateItemFromParsingName(path, NULL, &IID_IShellItem, (void **)&item);
    if (FAILED(hr)) return hr;
    if (kind == RECYCLE) hr = IFileOperation_DeleteItem(op, item, NULL);
    else if (kind == COPY) hr = IFileOperation_CopyItem(op, item, to, NULL, NULL);
    else hr = IFileOperation_MoveItem(op, item, to, NULL, NULL);
    IShellItem_Release(item);
    return hr;
}

// Splits where something goes into the folder and the name.
static HRESULT add_back(IFileOperation *op, const WCHAR *path, const WCHAR *goal) {
    IShellItem *item = NULL, *to = NULL;
    const WCHAR *name = wcsrchr(goal, L'\\');
    WCHAR *folder = _wcsdup(goal);
    HRESULT hr = name && folder ? S_OK : E_FAIL;
    if (SUCCEEDED(hr)) {
        folder[name - goal + (name > goal && name[-1] == L':')] = 0;  // `C:\` keeps its backslash.
        hr = SHCreateItemFromParsingName(path, NULL, &IID_IShellItem, (void **)&item);
    }
    if (SUCCEEDED(hr)) hr = SHCreateItemFromParsingName(folder, NULL, &IID_IShellItem, (void **)&to);
    if (SUCCEEDED(hr)) hr = IFileOperation_MoveItem(op, item, to, name + 1, NULL);
    if (item) IShellItem_Release(item);
    if (to) IShellItem_Release(to);
    free(folder);
    return hr;
}

static void change(void) {
    IFileOperation *op = NULL;
    IShellItem *to = NULL;
    BOOL stopped = FALSE;
    DWORD cookie = 0;
    DWORD flags = FOF_ALLOWUNDO | FOFX_ADDUNDORECORD;
    if (kind == RECYCLE) flags |= FOF_WANTNUKEWARNING | FOF_NOCONFIRMATION | FOFX_RECYCLEONDELETE;
    else flags |= FOF_NOCONFIRMMKDIR | (keep_both ? FOF_RENAMEONCOLLISION | FOFX_PRESERVEFILEEXTENSIONS : 0);
    HRESULT hr = CoCreateInstance(&CLSID_FileOperation, NULL, CLSCTX_ALL, &IID_IFileOperation, (void **)&op);
    // Without the flags or the checks nothing may change at all, so a failure anywhere ends it.
    if (SUCCEEDED(hr)) hr = IFileOperation_SetOperationFlags(op, flags);
    if (SUCCEEDED(hr)) hr = IFileOperation_Advise(op, &sink, &cookie);
    if (SUCCEEDED(hr) && (kind == COPY || kind == MOVE)) hr = SHCreateItemFromParsingName(dest, NULL, &IID_IShellItem, (void **)&to);
    for (const WCHAR *p = paths; SUCCEEDED(hr) && *p; p += wcslen(p) + 1) {
        const WCHAR *item = p;
        if (kind == PUT_BACK) {
            p += wcslen(p) + 1;
            hr = *p ? add_back(op, item, p) : E_FAIL;
        } else hr = add(op, item, to);
    }
    if (SUCCEEDED(hr)) hr = IFileOperation_PerformOperations(op);
    if (op) IFileOperation_GetAnyOperationsAborted(op, &stopped);
    if (stopped) counts[STOPPED]++;
    if (FAILED(hr)) counts[FAILED]++;
    if (to) IShellItem_Release(to);
    if (op) IFileOperation_Release(op);
}

static BOOL any_left(void) {
    for (const WCHAR *p = paths; *p; p += wcslen(p) + 1) if (GetFileAttributesW(p) != INVALID_FILE_ATTRIBUTES) return TRUE;
    return FALSE;
}

static BOOL open_clipboard(HWND h) {
    // Another app may be reading it, which takes a moment.
    for (int i = 0; i < 20; i++) {
        if (OpenClipboard(h)) return TRUE;
        Sleep(10);
    }
    return FALSE;
}

static void drop_lists(void) {
    free(paths); free(dest); free(fence);
    paths = dest = fence = NULL;
}

static DWORD WINAPI work(void *unused) {
    (void)unused;
    if (SUCCEEDED(CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE))) {
        change();
        CoUninitialize();
    } else {
        counts[FAILED]++;
    }
    // What was cut and is now moved can't be pasted again.
    if (kind == MOVE && from_clip && !any_left() && GetClipboardSequenceNumber() == clip && open_clipboard(NULL)) {
        EmptyClipboard();
        CloseClipboard();
    }
    drop_lists();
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

// Starts it on a thread of its own, because Windows may show questions that wait for an answer.
// Each text's length counts its units without the last NUL. `options`: 1 gives copies another name when
// theirs is taken, 2 empties the clipboard once all is moved. Returns 0 when it couldn't start.
int32_t grew_change(int32_t what, const uint16_t *list, uint32_t list_units, const uint16_t *to, uint32_t to_units,
                    const uint16_t *only_in, uint32_t only_in_units, int32_t options) {
    if (only_in_units == 0 || list_units == 0) return 0;
    if (InterlockedCompareExchange(&state, WORKING, IDLE) != IDLE) return 0;
    memset(counts, 0, sizeof counts);
    forget_story();
    kind = what;
    keep_both = (options & 1) != 0;
    from_clip = (options & 2) != 0;
    clip = GetClipboardSequenceNumber();
    paths = keep(list, list_units);
    dest = keep(to, to_units);
    fence = keep(only_in, only_in_units);
    HANDLE t = paths && dest && fence ? CreateThread(NULL, 0, work, NULL, 0, NULL) : NULL;
    if (!t) {
        drop_lists();
        InterlockedExchange(&state, IDLE);
        return 0;
    }
    CloseHandle(t);
    return 1;
}

// How it is going. An end is told once, with what happened; after that the next one can start.
int32_t grew_change_state(uint32_t *out) {
    LONG now = InterlockedCompareExchange(&state, 0, 0);
    if (now == ENDED) {
        memcpy(out, counts, sizeof counts);
        InterlockedExchange(&state, IDLE);
    }
    return now;
}

// What the change that just ended did. Returns how many units that takes, and hands it over when it fits.
uint32_t grew_change_story(uint16_t *out, uint32_t room) {
    if (InterlockedCompareExchange(&state, 0, 0) != IDLE || story_units > UINT32_MAX) return 0;
    uint32_t n = (uint32_t)story_units;
    if (n > 0 && n <= room) {
        memcpy(out, story, n * sizeof(WCHAR));
        forget_story();
    }
    return n;
}

static BOOL CALLBACK find_window(HWND h, LPARAM out) {
    if (!IsWindowVisible(h)) return TRUE;
    *(HWND *)out = h;
    return FALSE;
}

static UINT drop_effect(void) { return RegisterClipboardFormatW(L"Preferred DropEffect"); }

// Puts files on the clipboard as Windows Explorer does, so either can paste what the other copied.
// `list` holds paths that end with a NUL each.
int32_t grew_clip_set(const uint16_t *list, uint32_t units, int32_t cut) {
    HWND h = NULL;
    EnumThreadWindows(GetCurrentThreadId(), find_window, (LPARAM)&h);
    size_t bytes = sizeof(DROPFILES) + ((size_t)units + 1) * sizeof(WCHAR);
    HGLOBAL files = GlobalAlloc(GHND, bytes);
    HGLOBAL effect = GlobalAlloc(GHND, sizeof(DWORD));
    DROPFILES *d = files ? GlobalLock(files) : NULL;
    DWORD *e = effect ? GlobalLock(effect) : NULL;
    BOOL ok = FALSE;
    if (d && e) {
        d->pFiles = sizeof(DROPFILES);
        d->fWide = TRUE;
        memcpy(d + 1, list, units * sizeof(WCHAR));
        *e = cut ? DROPEFFECT_MOVE : DROPEFFECT_COPY;
        GlobalUnlock(files);
        GlobalUnlock(effect);
        if (open_clipboard(h)) {
            // The files go last: a cut must never be taken for a copy, or the other way around.
            ok = EmptyClipboard() && SetClipboardData(drop_effect(), effect);
            if (ok) {
                effect = NULL;
                ok = SetClipboardData(CF_HDROP, files) != NULL;
                if (ok) files = NULL; else EmptyClipboard();
            }
            CloseClipboard();
        }
    }
    if (files) GlobalFree(files);
    if (effect) GlobalFree(effect);
    return ok;
}

// Empties the clipboard after what was cut on it has moved, unless something else is on it by now.
int32_t grew_clip_clear(uint32_t number) {
    if (GetClipboardSequenceNumber() != number || !open_clipboard(NULL)) return 0;
    BOOL ok = EmptyClipboard();
    CloseClipboard();
    return ok;
}

// Puts text on the clipboard. `units` counts the last NUL too.
int32_t grew_clip_text(const uint16_t *text, uint32_t units) {
    HWND h = NULL;
    EnumThreadWindows(GetCurrentThreadId(), find_window, (LPARAM)&h);
    HGLOBAL block = GlobalAlloc(GMEM_MOVEABLE, (size_t)units * sizeof(WCHAR));
    void *into = block ? GlobalLock(block) : NULL;
    BOOL ok = FALSE;
    if (into) {
        memcpy(into, text, (size_t)units * sizeof(WCHAR));
        GlobalUnlock(block);
        if (open_clipboard(h)) {
            ok = EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, block);
            if (ok) block = NULL;
            CloseClipboard();
        }
    }
    if (block) GlobalFree(block);
    return ok;
}

// Reads the paths of files on the clipboard. Returns how many units they need, and fills `out` when
// that fits. 0 means there are no files.
uint32_t grew_clip_get(uint16_t *out, uint32_t room, int32_t *cut) {
    *cut = 0;
    if (!IsClipboardFormatAvailable(CF_HDROP) || !open_clipboard(NULL)) return 0;
    size_t need = 0;
    HDROP files = GetClipboardData(CF_HDROP);
    UINT n = files ? DragQueryFileW(files, 0xFFFFFFFF, NULL, 0) : 0;
    for (UINT i = 0; i < n; i++) need += DragQueryFileW(files, i, NULL, 0) + 1;
    if (need > 0 && need <= room) {
        size_t at = 0;
        for (UINT i = 0; i < n; i++) at += DragQueryFileW(files, i, out + at, (UINT)(room - at)) + 1;
    }
    HGLOBAL effect = GetClipboardData(drop_effect());
    DWORD *e = effect ? GlobalLock(effect) : NULL;
    if (e) {
        *cut = GlobalSize(effect) >= sizeof(DWORD) && (*e & DROPEFFECT_MOVE) && !(*e & DROPEFFECT_COPY);
        GlobalUnlock(effect);
    }
    CloseClipboard();
    return need > UINT32_MAX ? 0 : (uint32_t)need;
}

#ifdef TRY
// try KIND BOTH FENCE DEST PATH... : runs it and prints everything Windows says.
int wmain(int c, WCHAR **a) {
    static WCHAR list[LONGEST];
    uint32_t units = 0, out[COUNTS] = {0};
    for (int i = 5; i < c; i++) { wcscpy(list + units, a[i]); units += (uint32_t)wcslen(a[i]) + 1; }
    if (!grew_change(_wtoi(a[1]), list, units, a[4], (uint32_t)wcslen(a[4]), a[3], (uint32_t)wcslen(a[3]), _wtoi(a[2]))) { printf("didn't start\n"); return 1; }
    while (grew_change_state(out) != ENDED) Sleep(20);
    printf("erased %u, no bin %u, refused %u, stopped %u, failed %u, skipped %u, replaced %u\n", out[0], out[1], out[2], out[3], out[4], out[5], out[6]);
    static uint16_t text[LONGEST];
    uint32_t n = grew_change_story(text, LONGEST);
    for (uint32_t i = 0; i < n; i += (uint32_t)wcslen(text + i) + 1) printf("  story: %ls\n", (WCHAR *)text + i);
    return 0;
}
#endif
