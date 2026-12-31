// Drags files to and from other apps, and within Grew, with Windows' own drag and drop. In C because
// Windows offers it only as COM objects, which Blood can't call yet.
//
// Nothing here changes a file. It tells the window what is over it and where, passes on the window's
// answer, and says when something was dropped. What a drop does goes the same way as pasting.
#define COBJMACROS
#define UNICODE  // The names of the formats below, as wide text.
#include <windows.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <shellapi.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

enum { AWAY = 0, OVER = 1, DROPPED = 2 };
// Where `grew_drop_look` puts what it knows.
enum { PHASE = 0, AT_X = 1, AT_Y = 2, KEYS = 3, OFFERED = 4, OWN = 5, VISIT = 6, UNITS = 7, FACTS = 8 };

// All of this belongs to the window's thread. Windows calls the drop target there too.
static HWND window;
static int32_t facts[FACTS];
static WCHAR *files;        // What is being dragged over the window; each path ends with a NUL.
static IDataObject *data;   // The same, as Windows passes it. Only while it is over the window.
static IDropTargetHelper *helper;
static DWORD answer;        // What dropping here would do, as the window last said.
static WCHAR into[MAX_PATH];
static DWORD told;          // What the label next to the mouse says now.
static WCHAR told_into[MAX_PATH];

// The drag that started here, on a thread of its own so the window keeps drawing.
static volatile LONG dragging;
static DWORD drag_thread, window_thread;

struct load { DWORD effects; size_t units; WCHAR paths[]; };

static void set_data(IDataObject *to, const WCHAR *format, const void *bytes, size_t n) {
    HGLOBAL block = GlobalAlloc(GHND, n);
    void *p = block ? GlobalLock(block) : NULL;
    if (p) {
        memcpy(p, bytes, n);
        GlobalUnlock(block);
        FORMATETC f = { (CLIPFORMAT)RegisterClipboardFormatW(format), NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL };
        STGMEDIUM m = { .tymed = TYMED_HGLOBAL, .hGlobal = block };
        if (SUCCEEDED(IDataObject_SetData(to, &f, &m, TRUE))) return;
    }
    if (block) GlobalFree(block);
}

// Sets the label next to the mouse, such as "Move to Letters". Not every app that drags shows it.
static void label(DWORD effect) {
    if (!data || (effect == told && wcscmp(into, told_into) == 0)) return;
    told = effect;
    memcpy(told_into, into, sizeof into);
    DROPDESCRIPTION d = { .type = DROPIMAGE_NONE };
    if (effect == DROPEFFECT_COPY && !into[0]) {
        // No folder: it goes in the drawer.
        d.type = DROPIMAGE_LINK;
        memcpy(d.szMessage, L"Keep in the drawer", sizeof L"Keep in the drawer");
    } else if (effect == DROPEFFECT_MOVE || effect == DROPEFFECT_COPY) {
        d.type = effect == DROPEFFECT_MOVE ? DROPIMAGE_MOVE : DROPIMAGE_COPY;
        memcpy(d.szMessage, effect == DROPEFFECT_MOVE ? L"Move to %1" : L"Copy to %1", sizeof L"Move to %1");
        memcpy(d.szInsert, into, sizeof into);
    }
    set_data(data, CFSTR_DROPDESCRIPTION, &d, sizeof d);
}

static void clear_label(void) {
    if (!data) return;
    DROPDESCRIPTION d = { .type = DROPIMAGE_INVALID };
    set_data(data, CFSTR_DROPDESCRIPTION, &d, sizeof d);
}

static void read_files(IDataObject *from) {
    free(files);
    files = NULL;
    facts[UNITS] = 0;
    FORMATETC f = { CF_HDROP, NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL };
    STGMEDIUM m = {0};
    if (FAILED(IDataObject_GetData(from, &f, &m))) return;
    // Read directly: asking Windows for one file after another starts from the first each time.
    size_t size = GlobalSize(m.hGlobal);
    const DROPFILES *list = GlobalLock(m.hGlobal);
    // Only programs from before Windows 2000 leave out `fWide`.
    if (list && size > sizeof *list && list->fWide && list->pFiles < size && list->pFiles % sizeof(WCHAR) == 0) {
        const WCHAR *all = (const WCHAR *)((const char *)list + list->pFiles);
        size_t room = (size - list->pFiles) / sizeof(WCHAR), need = 0;
        while (need < room && all[need]) {
            size_t n = wcsnlen(all + need, room - need);
            if (n == room - need) break;  // Its end is missing.
            need += n + 1;
        }
        files = need > 0 && need <= INT32_MAX ? malloc(need * sizeof(WCHAR)) : NULL;
        if (files) {
            memcpy(files, all, need * sizeof(WCHAR));
            facts[UNITS] = (int32_t)need;
        }
    }
    if (list) GlobalUnlock(m.hGlobal);
    ReleaseStgMedium(&m);
}

// The point in tenths of the window's own unit, which is a pixel at 96 dots per inch.
static void note(DWORD keys, POINTL at, DWORD offered) {
    POINT p = { at.x, at.y };
    ScreenToClient(window, &p);
    int dpi = (int)GetDpiForWindow(window);
    facts[AT_X] = MulDiv(p.x, 960, dpi ? dpi : 96);
    facts[AT_Y] = MulDiv(p.y, 960, dpi ? dpi : 96);
    facts[KEYS] = (int32_t)keys;
    facts[OFFERED] = (int32_t)offered;
}

static void leave(void) {
    if (data) IDataObject_Release(data);
    data = NULL;
    answer = DROPEFFECT_NONE;
    into[0] = 0;
}

static HRESULT STDMETHODCALLTYPE query(IDropTarget *me, REFIID id, void **out) {
    if (IsEqualIID(id, &IID_IUnknown) || IsEqualIID(id, &IID_IDropTarget)) {
        *out = me;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}
// There is only one and it is never freed, so nothing is counted.
static ULONG STDMETHODCALLTYPE add_ref(IDropTarget *me) { (void)me; return 2; }
static ULONG STDMETHODCALLTYPE release(IDropTarget *me) { (void)me; return 1; }

// The window hasn't seen this point yet, so until it has nothing can be dropped.
static HRESULT STDMETHODCALLTYPE enter(IDropTarget *me, IDataObject *d, DWORD keys, POINTL at, DWORD *effect) {
    (void)me;
    leave();
    IDataObject_AddRef(d);
    data = d;
    told = ~0u;
    read_files(d);
    note(keys, at, *effect);
    facts[OWN] = InterlockedCompareExchange(&dragging, 0, 0) != 0;
    facts[VISIT]++;
    facts[PHASE] = OVER;
    *effect = DROPEFFECT_NONE;
    label(*effect);
    POINT p = { at.x, at.y };
    if (helper) IDropTargetHelper_DragEnter(helper, window, d, &p, *effect);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE over(IDropTarget *me, DWORD keys, POINTL at, DWORD *effect) {
    (void)me;
    note(keys, at, *effect);
    *effect &= answer;
    label(*effect);
    POINT p = { at.x, at.y };
    if (helper) IDropTargetHelper_DragOver(helper, &p, *effect);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE away(IDropTarget *me) {
    (void)me;
    clear_label();
    if (helper) IDropTargetHelper_DragLeave(helper);
    leave();
    facts[PHASE] = AWAY;
    return S_OK;
}

// The window looks once more at where it was dropped, because the answer may be about an earlier point.
static HRESULT STDMETHODCALLTYPE drop(IDropTarget *me, IDataObject *d, DWORD keys, POINTL at, DWORD *effect) {
    (void)me;
    note(keys, at, *effect);
    POINT p = { at.x, at.y };
    if (helper) IDropTargetHelper_Drop(helper, d, &p, *effect & answer);
    // Told that it was a move, some apps delete the originals. Grew moves them itself.
    *effect = *effect & answer & DROPEFFECT_COPY;
    leave();
    facts[PHASE] = DROPPED;
    // Windows' questions about the files would otherwise open behind the other app.
    SetForegroundWindow(window);
    return S_OK;
}

static IDropTargetVtbl calls = { query, add_ref, release, enter, over, away, drop };
static IDropTarget target = { &calls };

static BOOL CALLBACK find_window(HWND h, LPARAM out) {
    if (!IsWindowVisible(h)) return TRUE;
    *(HWND *)out = h;
    return FALSE;
}

// Lets files be dropped on this thread's window. Returns 0 while there is none yet.
int32_t grew_drop_open(void) {
    if (window) return 1;
    HWND h = NULL;
    EnumThreadWindows(GetCurrentThreadId(), find_window, (LPARAM)&h);
    if (!h || FAILED(OleInitialize(NULL))) return 0;
    if (FAILED(CoCreateInstance(&CLSID_DragDropHelper, NULL, CLSCTX_INPROC_SERVER, &IID_IDropTargetHelper, (void **)&helper))) helper = NULL;
    window = h;
    window_thread = GetCurrentThreadId();
    if (SUCCEEDED(RegisterDragDrop(h, &target))) return 1;
    window = NULL;
    if (helper) IDropTargetHelper_Release(helper);
    helper = NULL;
    OleUninitialize();
    return 0;
}

// Tells what is over the window and where. A drop is told once.
// Returns whether a drag that started here is still going on.
int32_t grew_drop_look(int32_t *out) {
    memcpy(out, facts, sizeof facts);
    if (facts[PHASE] == DROPPED) facts[PHASE] = AWAY;
    return InterlockedCompareExchange(&dragging, 0, 0) != 0;
}

// The paths of what is or was last over the window. Returns how many units they take, and fills `out`
// when they fit.
uint32_t grew_drop_files(uint16_t *out, uint32_t room) {
    uint32_t n = files ? (uint32_t)facts[UNITS] : 0;
    if (n > 0 && n <= room) memcpy(out, files, n * sizeof(WCHAR));
    return n;
}

// What dropping would do at the point last told: 1 copies, 2 moves, 0 nothing. `name` is the folder's.
void grew_drop_answer(int32_t effect, const uint16_t *name) {
    answer = (DWORD)effect & (DROPEFFECT_COPY | DROPEFFECT_MOVE);
    size_t n = wcsnlen((const WCHAR *)name, MAX_PATH - 1);
    memcpy(into, name, n * sizeof(WCHAR));
    into[n] = 0;
}

// The folder looked up last. Finding each file from the drive's root takes a second per 1000 files.
struct parent { WCHAR *path; PIDLIST_ABSOLUTE id; IShellFolder *folder; };

static void drop_parent(struct parent *in) {
    if (in->folder) IShellFolder_Release(in->folder);
    if (in->id) ILFree(in->id);
    free(in->path);
    memset(in, 0, sizeof *in);
}

// Windows' own name for a file, or NULL when it is gone.
static PIDLIST_ABSOLUTE id_of(const WCHAR *path, struct parent *in) {
    const WCHAR *name = wcsrchr(path, L'\\');
    size_t n = name ? (size_t)(name - path) + 1 : 0;  // With the \, because `C:` alone means another folder.
    if (n == 0 || !name[1]) return ILCreateFromPathW(path);
    if (!in->path || wcsncmp(in->path, path, n) != 0 || in->path[n]) {
        drop_parent(in);
        in->path = calloc(n + 1, sizeof(WCHAR));
        if (!in->path) return NULL;
        memcpy(in->path, path, n * sizeof(WCHAR));
        in->id = ILCreateFromPathW(in->path);
        if (!in->id || FAILED(SHBindToObject(NULL, in->id, NULL, &IID_IShellFolder, (void **)&in->folder))) in->folder = NULL;
    }
    PIDLIST_RELATIVE child = NULL;
    if (!in->folder || FAILED(IShellFolder_ParseDisplayName(in->folder, NULL, NULL, (WCHAR *)name + 1, NULL, &child, NULL))) return NULL;
    PIDLIST_ABSOLUTE whole = ILCombine(in->id, child);
    ILFree((PIDLIST_ABSOLUTE)child);
    return whole;
}

// The files as Windows Explorer would drag them. They may come from different folders.
static IDataObject *pack(const struct load *l) {
    struct parent in = {0};
    size_t n = 0, i = 0;
    for (const WCHAR *p = l->paths; *p; p += wcslen(p) + 1) n++;
    PIDLIST_ABSOLUTE *ids = calloc(n ? n : 1, sizeof *ids);
    IShellItemArray *all = NULL;
    IDataObject *out = NULL;
    BOOL ok = ids != NULL && n > 0;
    for (const WCHAR *p = l->paths; ok && *p; p += wcslen(p) + 1) ok = (ids[i++] = id_of(p, &in)) != NULL;
    drop_parent(&in);
    if (ok && SUCCEEDED(SHCreateShellItemArrayFromIDLists((UINT)n, (PCIDLIST_ABSOLUTE_ARRAY)ids, &all))) {
        if (FAILED(IShellItemArray_BindToHandler(all, NULL, &BHID_DataObject, &IID_IDataObject, (void **)&out))) out = NULL;
        IShellItemArray_Release(all);
    }
    for (i = 0; ids && i < n; i++) if (ids[i]) ILFree(ids[i]);
    free(ids);
    return out;
}

static DWORD WINAPI drag(void *arg) {
    struct load *l = arg;
    if (SUCCEEDED(OleInitialize(NULL))) {
        IDataObject *d = pack(l);
        if (d) {
            // Other apps copy unless the user holds Shift: a move there is out of Grew's hands.
            DWORD copy = DROPEFFECT_COPY, done = 0;
            set_data(d, CFSTR_PREFERREDDROPEFFECT, &copy, sizeof copy);
            // The mouse button went down in the window's thread. Sharing its input lets this one see it.
            AttachThreadInput(GetCurrentThreadId(), window_thread, TRUE);
            SHDoDragDrop(NULL, d, NULL, l->effects, &done);
            AttachThreadInput(GetCurrentThreadId(), window_thread, FALSE);
            IDataObject_Release(d);
        }
        OleUninitialize();
    }
    free(l);
    InterlockedExchange(&dragging, 0);
    PostMessageW(window, WM_NULL, 0, 0);
    return 0;
}

// Starts dragging files, while the left mouse button is down. `list` holds paths that end with a NUL
// each. Returns 0 when it couldn't start.
int32_t grew_drag_start(const uint16_t *list, uint32_t units, int32_t may_move) {
    if (!window || units == 0 || InterlockedCompareExchange(&dragging, 1, 0) != 0) return 0;
    struct load *l = calloc(1, sizeof *l + ((size_t)units + 1) * sizeof(WCHAR));
    HANDLE t = NULL;
    if (l) {
        l->effects = DROPEFFECT_COPY | (may_move ? DROPEFFECT_MOVE : 0);
        l->units = units;
        memcpy(l->paths, list, units * sizeof(WCHAR));
        t = CreateThread(NULL, 0, drag, l, CREATE_SUSPENDED, &drag_thread);
    }
    if (!t) {
        free(l);
        InterlockedExchange(&dragging, 0);
        return 0;
    }
    // From here on the mouse belongs to the drag, so the window never sees the button go up. Let go for
    // it, away from everything, or it would go on thinking a line is pressed.
    if (GetCapture() == window) ReleaseCapture();
    PostMessageW(window, WM_LBUTTONUP, 0, MAKELPARAM(-1, -1));
    PostMessageW(window, WM_MOUSELEAVE, 0, 0);
    ResumeThread(t);
    CloseHandle(t);
    return 1;
}

// Escape is typed into the window, not into the drag.
void grew_drag_stop(void) {
    if (InterlockedCompareExchange(&dragging, 0, 0) != 0) PostThreadMessageW(drag_thread, WM_KEYDOWN, VK_ESCAPE, 1);
}

// Before the window closes.
void grew_drop_close(void) {
    if (!window) return;
    if (IsWindow(window)) RevokeDragDrop(window);
    leave();
    window = NULL;
}
