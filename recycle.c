// Moves one file or folder to the Recycle Bin. In C because Windows offers this only as COM objects,
// which Blood can't call yet.
//
// Windows erases for good what it can't recycle, in two cases:
// - The place has no Recycle Bin. Windows says so in `pre_delete`, and we stop it there.
// - The thing is too large. `pre_delete` isn't told (tried on Windows 11), so FOF_WANTNUKEWARNING must
//   stay: with it Windows asks the user first, and without it the file is silently gone.
#define COBJMACROS
#include <windows.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <shellapi.h>
#include <stdint.h>

enum { IDLE = 0, WORKING = 1, DONE = 2, FAILED = 3, NO_BIN = 4, CANCELLED = 5, ERASED = 6 };

// One at a time: `state` is WORKING while the thread below owns the others.
static volatile LONG state = IDLE;
static WCHAR target[32768];
static HWND owner;

typedef struct {
    IFileOperationProgressSink sink;
    BOOL no_bin;
    BOOL moved;
    BOOL erased;
} Watcher;

static HRESULT STDMETHODCALLTYPE query(IFileOperationProgressSink *me, REFIID id, void **out) {
    if (IsEqualIID(id, &IID_IUnknown) || IsEqualIID(id, &IID_IFileOperationProgressSink)) {
        *out = me;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}
// It lives on the thread's stack for as long as the operation, so nothing is counted.
static ULONG STDMETHODCALLTYPE add_ref(IFileOperationProgressSink *me) { (void)me; return 2; }
static ULONG STDMETHODCALLTYPE release(IFileOperationProgressSink *me) { (void)me; return 1; }
static HRESULT STDMETHODCALLTYPE nothing(IFileOperationProgressSink *me) { (void)me; return S_OK; }
static HRESULT STDMETHODCALLTYPE finish(IFileOperationProgressSink *me, HRESULT hr) { (void)me; (void)hr; return S_OK; }

// Only deleting is ever asked for, so everything else is refused.
static HRESULT STDMETHODCALLTYPE pre_rename(IFileOperationProgressSink *me, DWORD f, IShellItem *i, LPCWSTR n) {
    (void)me; (void)f; (void)i; (void)n; return E_ABORT;
}
static HRESULT STDMETHODCALLTYPE post_rename(IFileOperationProgressSink *me, DWORD f, IShellItem *i, LPCWSTR n, HRESULT hr, IShellItem *c) {
    (void)me; (void)f; (void)i; (void)n; (void)hr; (void)c; return S_OK;
}
static HRESULT STDMETHODCALLTYPE pre_move(IFileOperationProgressSink *me, DWORD f, IShellItem *i, IShellItem *to, LPCWSTR n) {
    (void)me; (void)f; (void)i; (void)to; (void)n; return E_ABORT;
}
static HRESULT STDMETHODCALLTYPE post_move(IFileOperationProgressSink *me, DWORD f, IShellItem *i, IShellItem *to, LPCWSTR n, HRESULT hr, IShellItem *c) {
    (void)me; (void)f; (void)i; (void)to; (void)n; (void)hr; (void)c; return S_OK;
}
static HRESULT STDMETHODCALLTYPE pre_new(IFileOperationProgressSink *me, DWORD f, IShellItem *to, LPCWSTR n) {
    (void)me; (void)f; (void)to; (void)n; return E_ABORT;
}
static HRESULT STDMETHODCALLTYPE post_new(IFileOperationProgressSink *me, DWORD f, IShellItem *to, LPCWSTR n, LPCWSTR t, DWORD a, HRESULT hr, IShellItem *c) {
    (void)me; (void)f; (void)to; (void)n; (void)t; (void)a; (void)hr; (void)c; return S_OK;
}
static HRESULT STDMETHODCALLTYPE progress(IFileOperationProgressSink *me, UINT all, UINT now) {
    (void)me; (void)all; (void)now; return S_OK;
}

static HRESULT STDMETHODCALLTYPE pre_delete(IFileOperationProgressSink *me, DWORD flags, IShellItem *item) {
    (void)item;
    if (flags & TSF_DELETE_RECYCLE_IF_POSSIBLE) return S_OK;
    ((Watcher *)me)->no_bin = TRUE;
    return E_ABORT;
}
static HRESULT STDMETHODCALLTYPE post_delete(IFileOperationProgressSink *me, DWORD flags, IShellItem *item, HRESULT hr, IShellItem *in_bin) {
    (void)flags; (void)item;
    if (SUCCEEDED(hr)) {
        if (in_bin) ((Watcher *)me)->moved = TRUE; else ((Watcher *)me)->erased = TRUE;
    }
    return S_OK;
}

static IFileOperationProgressSinkVtbl calls = {
    query, add_ref, release, nothing, finish, pre_rename, post_rename, pre_move, post_move,
    pre_move, post_move, pre_delete, post_delete, pre_new, post_new, progress, nothing, nothing, nothing,
};

static LONG recycle(void) {
    Watcher w = { .sink = { .lpVtbl = &calls } };
    IFileOperation *op = NULL;
    IShellItem *item = NULL;
    BOOL aborted = FALSE;
    HRESULT hr = CoCreateInstance(&CLSID_FileOperation, NULL, CLSCTX_ALL, &IID_IFileOperation, (void **)&op);
    // Without the warning nothing may be deleted at all, so a failure here ends it.
    if (SUCCEEDED(hr)) hr = IFileOperation_SetOperationFlags(op, FOF_WANTNUKEWARNING | FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOFX_RECYCLEONDELETE | FOFX_ADDUNDORECORD);
    if (SUCCEEDED(hr) && owner) hr = IFileOperation_SetOwnerWindow(op, owner);
    if (SUCCEEDED(hr)) hr = SHCreateItemFromParsingName(target, NULL, &IID_IShellItem, (void **)&item);
    if (SUCCEEDED(hr)) hr = IFileOperation_DeleteItem(op, item, &w.sink);
    if (SUCCEEDED(hr)) hr = IFileOperation_PerformOperations(op);
    if (op) IFileOperation_GetAnyOperationsAborted(op, &aborted);
    if (item) IShellItem_Release(item);
    if (op) IFileOperation_Release(op);
    if (w.no_bin) return NO_BIN;
    if (w.erased && GetFileAttributesW(target) == INVALID_FILE_ATTRIBUTES) return ERASED;
    if (w.moved) return DONE;
    return aborted ? CANCELLED : FAILED;
}

static DWORD WINAPI work(void *unused) {
    (void)unused;
    LONG end = FAILED;
    if (SUCCEEDED(CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE))) {
        end = recycle();
        CoUninitialize();
    }
    InterlockedExchange(&state, end);
    return 0;
}

static BOOL CALLBACK find_window(HWND h, LPARAM unused) {
    (void)unused;
    if (!IsWindowVisible(h)) return TRUE;
    owner = h;
    return FALSE;
}

// Starts it on a thread of its own, because Windows may show a question that waits for an answer.
// `path` ends with a NUL. Returns 0 when it couldn't start.
int32_t grew_recycle(const uint16_t *path) {
    if (InterlockedCompareExchange(&state, WORKING, IDLE) != IDLE) return 0;
    size_t n = 0;
    while (n < 32767 && path[n]) { target[n] = path[n]; n++; }
    target[n] = 0;
    owner = NULL;
    EnumThreadWindows(GetCurrentThreadId(), find_window, 0);
    HANDLE t = path[n] ? NULL : CreateThread(NULL, 0, work, NULL, 0, NULL);
    if (!t) {
        InterlockedExchange(&state, IDLE);
        return 0;
    }
    CloseHandle(t);
    return 1;
}

// How it is going. An end is told once; after that the next one can start.
int32_t grew_recycle_state(void) {
    LONG now = InterlockedCompareExchange(&state, 0, 0);
    if (now > WORKING) InterlockedExchange(&state, IDLE);
    return now;
}
