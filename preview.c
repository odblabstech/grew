// Makes previews. Reading a file someone else made can go wrong and takes memory, so a hidden copy of this
// program does it and hands over plain pixels or text. The window stays small, and a broken file can only
// end the copy. It closes when it had nothing to do for a while, and always together with the window.
//
// Only reads. A file that is still online is left there, because reading it would download it.
#define COBJMACROS
#include "preview.h"
#include <shlobj.h>
#include <shlwapi.h>
#include <shobjidl.h>
#include <propsys.h>
#include <stdlib.h>
#include <string.h>

enum { MAGIC = 0x57455247, HEAD = 65536, LONGEST = 32768, MOST_SIDE = 4096 };
// The helper goes after this long without work. A file gets the second time at most, or the third when
// the user has already gone on to another one. All in milliseconds.
enum { IDLE = 15000, GIVE_UP = 10000, GIVE_UP_EARLY = 1000 };
static const SIZE_T MOST_MEMORY = (SIZE_T)1536 << 20;

// ---- In the helper: from a file to pixels or text

static const PROPERTYKEY DURATION = { { 0x64440490, 0x4C8B, 0x11D1, { 0x8B, 0x70, 0x08, 0x00, 0x36, 0xB1, 0x1A, 0x03 } }, 3 };
static const PROPERTYKEY FRAME_WIDTH = { { 0x64440491, 0x4C8B, 0x11D1, { 0x8B, 0x70, 0x08, 0x00, 0x36, 0xB1, 0x1A, 0x03 } }, 3 };
static const PROPERTYKEY FRAME_HEIGHT = { { 0x64440491, 0x4C8B, 0x11D1, { 0x8B, 0x70, 0x08, 0x00, 0x36, 0xB1, 0x1A, 0x03 } }, 4 };

BOOL grew_fit_picture(IWICImagingFactory *wic, IWICBitmapSource *from, int turned, uint32_t most_w, uint32_t most_h, Preview *p, BYTE **out) {
    // How a camera held it, by the numbers of the EXIF standard.
    static const WICBitmapTransformOptions turns[] = {
        0, 0, WICBitmapTransformFlipHorizontal, WICBitmapTransformRotate180, WICBitmapTransformFlipVertical,
        WICBitmapTransformRotate270 | WICBitmapTransformFlipHorizontal, WICBitmapTransformRotate90,
        WICBitmapTransformRotate90 | WICBitmapTransformFlipHorizontal, WICBitmapTransformRotate270,
    };
    UINT w = 0, h = 0;
    if (FAILED(IWICBitmapSource_GetSize(from, &w, &h)) || w == 0 || h == 0) return FALSE;
    if (turned < 1 || turned > 8) turned = 1;
    BOOL on_side = turned >= 5;
    uint32_t room_w = on_side ? most_h : most_w, room_h = on_side ? most_w : most_h;
    UINT to_w = w, to_h = h;
    if (to_w > room_w) { to_h = (UINT)max(1, (uint64_t)h * room_w / w); to_w = room_w; }
    if (to_h > room_h) { to_w = (UINT)max(1, (uint64_t)w * room_h / h); to_h = room_h; }
    IWICBitmapScaler *scaler = NULL;
    IWICBitmap *reduced = NULL;
    IWICBitmapFlipRotator *turner = NULL;
    IWICFormatConverter *plain = NULL;
    BYTE *pixels = NULL;
    HRESULT hr = IWICImagingFactory_CreateBitmapScaler(wic, &scaler);
    if (SUCCEEDED(hr)) hr = IWICBitmapScaler_Initialize(scaler, from, to_w, to_h, WICBitmapInterpolationModeFant);
    // Kept in memory before turning, which reads the columns out of order.
    if (SUCCEEDED(hr)) hr = IWICImagingFactory_CreateBitmapFromSource(wic, (IWICBitmapSource *)scaler, WICBitmapCacheOnLoad, &reduced);
    if (SUCCEEDED(hr)) hr = IWICImagingFactory_CreateBitmapFlipRotator(wic, &turner);
    if (SUCCEEDED(hr)) hr = IWICBitmapFlipRotator_Initialize(turner, (IWICBitmapSource *)reduced, turns[turned]);
    if (SUCCEEDED(hr)) hr = IWICImagingFactory_CreateFormatConverter(wic, &plain);
    if (SUCCEEDED(hr)) hr = IWICFormatConverter_Initialize(plain, (IWICBitmapSource *)turner, &GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, NULL, 0, WICBitmapPaletteTypeCustom);
    if (SUCCEEDED(hr)) {
        p->w = on_side ? to_h : to_w;
        p->h = on_side ? to_w : to_h;
        p->full_w = on_side ? h : w;
        p->full_h = on_side ? w : h;
        p->bytes = p->w * p->h * 4;
        pixels = malloc(p->bytes);
        hr = pixels ? IWICFormatConverter_CopyPixels(plain, NULL, p->w * 4, p->bytes, pixels) : E_OUTOFMEMORY;
    }
    if (plain) IWICFormatConverter_Release(plain);
    if (turner) IWICBitmapFlipRotator_Release(turner);
    if (reduced) IWICBitmap_Release(reduced);
    if (scaler) IWICBitmapScaler_Release(scaler);
    if (FAILED(hr)) { free(pixels); return FALSE; }
    *out = pixels;
    return TRUE;
}

static int how_turned(IWICBitmapFrameDecode *frame) {
    IWICMetadataQueryReader *facts = NULL;
    int turned = 1;
    if (FAILED(IWICBitmapFrameDecode_GetMetadataQueryReader(frame, &facts))) return turned;
    const WCHAR *where[] = { L"/app1/ifd/{ushort=274}", L"/ifd/{ushort=274}" };  // In a JPEG and in a TIFF.
    for (int i = 0; i < 2; i++) {
        PROPVARIANT v;
        PropVariantInit(&v);
        if (SUCCEEDED(IWICMetadataQueryReader_GetMetadataByName(facts, where[i], &v)) && v.vt == VT_UI2) turned = v.uiVal;
        PropVariantClear(&v);
    }
    IWICMetadataQueryReader_Release(facts);
    return turned;
}

static BOOL read_picture(IWICImagingFactory *wic, HANDLE file, const Preview *box, Preview *p, BYTE **out) {
    IWICBitmapDecoder *decoder = NULL;
    IWICBitmapFrameDecode *best = NULL;
    LARGE_INTEGER start = {0};
    SetFilePointerEx(file, start, NULL, FILE_BEGIN);
    if (FAILED(IWICImagingFactory_CreateDecoderFromFileHandle(wic, (ULONG_PTR)file, NULL, WICDecodeMetadataCacheOnDemand, &decoder))) return FALSE;
    // An icon file holds the same picture in several sizes; anything else starts with its first.
    GUID format = {0};
    IWICBitmapDecoder_GetContainerFormat(decoder, &format);
    UINT count = 0, widest = 0;
    IWICBitmapDecoder_GetFrameCount(decoder, &count);
    if (!IsEqualGUID(&format, &GUID_ContainerFormatIco) && count > 1) count = 1;
    for (UINT i = 0; i < count; i++) {
        IWICBitmapFrameDecode *frame = NULL;
        UINT w = 0, h = 0;
        if (FAILED(IWICBitmapDecoder_GetFrame(decoder, i, &frame))) continue;
        IWICBitmapFrameDecode_GetSize(frame, &w, &h);
        if (w > widest) {
            if (best) IWICBitmapFrameDecode_Release(best);
            best = frame;
            widest = w;
        } else IWICBitmapFrameDecode_Release(frame);
    }
    BOOL ok = best && grew_fit_picture(wic, (IWICBitmapSource *)best, how_turned(best), box->w, box->h, p, out);
    if (best) IWICBitmapFrameDecode_Release(best);
    IWICBitmapDecoder_Release(decoder);
    return ok;
}

// The picture Windows Explorer would show: a video's frame, an album's cover, or an app's icon.
static BOOL ask_shell(IWICImagingFactory *wic, IShellItem *item, SIIGBF how, uint32_t w, uint32_t h, Preview *p, BYTE **out) {
    IShellItemImageFactory *factory = NULL;
    HBITMAP picture = NULL;
    SIZE room = { (LONG)w, (LONG)h };
    if (FAILED(IShellItem_QueryInterface(item, &IID_IShellItemImageFactory, (void **)&factory))) return FALSE;
    HRESULT hr = IShellItemImageFactory_GetImage(factory, room, how, &picture);
    IShellItemImageFactory_Release(factory);
    BITMAP b;
    if (FAILED(hr) || !picture) return FALSE;
    BYTE *pixels = NULL;
    if (GetObjectW(picture, sizeof b, &b) && b.bmWidth > 0 && b.bmHeight > 0 && b.bmWidth <= MOST_SIDE && b.bmHeight <= MOST_SIDE) {
        p->w = (uint32_t)b.bmWidth;
        p->h = (uint32_t)b.bmHeight;
        p->bytes = p->w * p->h * 4;
        BITMAPINFO info = { .bmiHeader = { .biSize = sizeof(BITMAPINFOHEADER), .biWidth = b.bmWidth, .biHeight = -b.bmHeight, .biPlanes = 1, .biBitCount = 32 } };
        pixels = malloc(p->bytes);
        HDC dc = GetDC(NULL);
        if (pixels && !GetDIBits(dc, picture, 0, p->h, pixels, &info, DIB_RGB_COLORS)) { free(pixels); pixels = NULL; }
        ReleaseDC(NULL, dc);
    }
    DeleteObject(picture);
    if (!pixels) return FALSE;
    BOOL clear = TRUE;
    for (uint32_t i = 3; i < p->bytes; i += 4) clear = clear && pixels[i] == 0;
    for (uint32_t i = 0; i < p->bytes; i += 4) {
        BYTE *c = pixels + i, blue = c[0], a = c[3];
        c[0] = c[2];
        c[2] = blue;
        // Without any opacity the picture just doesn't say; otherwise the colours were already dimmed by it.
        if (clear) c[3] = 255;
        else if (a > 0 && a < 255) for (int k = 0; k < 3; k++) c[k] = (BYTE)min(255, c[k] * 255 / a);
    }
    if (p->w <= w && p->h <= h) {
        *out = pixels;
        return TRUE;
    }
    // Windows sees the size asked for as a hint.
    IWICBitmap *whole = NULL;
    BOOL ok = SUCCEEDED(IWICImagingFactory_CreateBitmapFromMemory(wic, p->w, p->h, &GUID_WICPixelFormat32bppRGBA, p->w * 4, p->bytes, pixels, &whole))
        && grew_fit_picture(wic, (IWICBitmapSource *)whole, 1, w, h, p, out);
    if (whole) IWICBitmap_Release(whole);
    free(pixels);
    p->full_w = p->full_h = 0;
    return ok;
}

static uint64_t number_of(IPropertyStore *facts, const PROPERTYKEY *key) {
    PROPVARIANT v;
    PropVariantInit(&v);
    uint64_t n = 0;
    if (SUCCEEDED(IPropertyStore_GetValue(facts, key, &v))) n = v.vt == VT_UI8 ? v.uhVal.QuadPart : v.vt == VT_UI4 ? v.ulVal : 0;
    PropVariantClear(&v);
    return n;
}

static void read_media_facts(const WCHAR *path, Preview *p) {
    PERCEIVED kind = PERCEIVED_TYPE_UNSPECIFIED;
    PERCEIVEDFLAG flag = 0;
    if (FAILED(AssocGetPerceivedType(PathFindExtensionW(path), &kind, &flag, NULL)) || (kind != PERCEIVED_TYPE_AUDIO && kind != PERCEIVED_TYPE_VIDEO)) return;
    IPropertyStore *facts = NULL;
    if (FAILED(SHGetPropertyStoreFromParsingName(path, NULL, GPS_DEFAULT, &IID_IPropertyStore, (void **)&facts))) return;
    p->seconds = (uint32_t)(number_of(facts, &DURATION) / 10000000);
    p->full_w = (uint32_t)number_of(facts, &FRAME_WIDTH);
    p->full_h = (uint32_t)number_of(facts, &FRAME_HEIGHT);
    IPropertyStore_Release(facts);
}

// Shortcuts and the like can name a picture on another computer; asking for it would tell that computer who
// is looking.
static BOOL points_elsewhere(const WCHAR *path) {
    static const WCHAR *all[] = { L".lnk", L".url", L".website", L".scf", L".library-ms", L".search-ms", L".searchconnector-ms", L".theme", L".themepack", L".settingcontent-ms", L".appref-ms" };
    const WCHAR *end = PathFindExtensionW(path);
    for (size_t i = 0; i < sizeof all / sizeof *all; i++) if (_wcsicmp(end, all[i]) == 0) return TRUE;
    return FALSE;
}

// How much is left without a letter that was cut in two at the end.
static DWORD without_half_letter(const BYTE *text, DWORD n) {
    for (DWORD back = 1; back <= 4 && back <= n; back++) {
        BYTE b = text[n - back];
        if (b < 0x80) break;
        if (b >= 0xC0) return (b >= 0xF0 ? 4u : b >= 0xE0 ? 3u : 2u) > back ? n - back : n;
    }
    return n;
}

// Turns the start of a file into UTF-8, or says it isn't text.
static BOOL read_text(const BYTE *head, DWORD n, BOOL more, Preview *p, BYTE **out) {
    UINT page = CP_UTF8;
    WCHAR *wide = NULL;
    int units = 0;
    if (n >= 5 && memcmp(head, "{\\rtf", 5) == 0) return FALSE;
    if (n >= 2 && ((head[0] == 0xFF && head[1] == 0xFE) || (head[0] == 0xFE && head[1] == 0xFF))) {
        units = (int)(n / 2) - 1;
        if (!(wide = malloc((size_t)units * 2 + 2))) return FALSE;
        for (int i = 0; i < units; i++) {
            BYTE a = head[2 + i * 2], b = head[3 + i * 2];
            wide[i] = head[0] == 0xFF ? (WCHAR)(a | b << 8) : (WCHAR)(b | a << 8);
            if (wide[i] == 0) { free(wide); return FALSE; }
        }
        if (more && units > 0 && IS_HIGH_SURROGATE(wide[units - 1])) units--;
    } else {
        if (n >= 3 && head[0] == 0xEF && head[1] == 0xBB && head[2] == 0xBF) { head += 3; n -= 3; }
        DWORD odd = 0;
        for (DWORD i = 0; i < n; i++) {
            if (head[i] == 0) return FALSE;
            odd += (head[i] < 32 && head[i] != '\t' && head[i] != '\n' && head[i] != '\r' && head[i] != '\f' && head[i] != 27) || head[i] == 127;
        }
        if (odd > n / 200) return FALSE;
        DWORD whole = more ? without_half_letter(head, n) : n;
        if (n > 0) {
            units = MultiByteToWideChar(page, MB_ERR_INVALID_CHARS, (const char *)head, (int)whole, NULL, 0);
            if (units == 0) {
                page = CP_ACP;
                whole = n;
                units = MultiByteToWideChar(page, 0, (const char *)head, (int)whole, NULL, 0);
                // The old way of writing has few letters above 127; a file full of them is something else.
                DWORD high = 0;
                for (DWORD i = 0; i < n; i++) high += head[i] >= 128;
                if (high > n / 4) return FALSE;
            }
            if (!(wide = malloc((size_t)units * 2 + 2))) return FALSE;
            MultiByteToWideChar(page, 0, (const char *)head, (int)whole, wide, units);
        }
    }
    int bytes = units ? WideCharToMultiByte(CP_UTF8, 0, wide, units, NULL, 0, NULL, NULL) : 0;
    BYTE *text = malloc((size_t)bytes + 1);
    if (text && bytes) WideCharToMultiByte(CP_UTF8, 0, wide, units, (char *)text, bytes, NULL, NULL);
    free(wide);
    if (!text) return FALSE;
    p->kind = TEXT_START;
    p->more = more;
    p->bytes = (uint32_t)bytes;
    *out = text;
    return TRUE;
}

// A small picture for among the icons. Windows is asked first: it keeps the ones it made before, so a folder
// full of photos shows much sooner. Text gets none, and only apps their own icon.
static BOOL make_small(IWICImagingFactory *wic, HANDLE file, const WCHAR *path, BOOL pdf, const Preview *box, Preview *p, BYTE **out) {
    IShellItem *item = NULL;
    BOOL done = FALSE;
    if (wcslen(path) < MAX_PATH && !points_elsewhere(path) && SUCCEEDED(SHCreateItemFromParsingName(path, NULL, &IID_IShellItem, (void **)&item))) {
        if (_wcsicmp(PathFindExtensionW(path), L".exe") == 0) done = ask_shell(wic, item, SIIGBF_ICONONLY, box->h * 3 / 5, box->h * 3 / 5, p, out);
        else done = ask_shell(wic, item, SIIGBF_THUMBNAILONLY, box->w, box->h, p, out);
        IShellItem_Release(item);
    }
    if (!done) done = pdf ? grew_pdf_page(wic, path, 0, box->w, box->h, p, out) : read_picture(wic, file, box, p, out);
    if (done) p->kind = PICTURE;
    return done;
}

// `box` says how large it may be, and what it is for. The caller frees `out`.
static void make(const WCHAR *path, const Preview *box, Preview *p, BYTE **out) {
    *p = (Preview){ .magic = MAGIC };
    *out = NULL;
    size_t n = wcslen(path);
    WCHAR *whole = malloc((n + 5) * sizeof(WCHAR));
    if (!whole) return;
    memcpy(whole, L"\\\\?\\", 4 * sizeof(WCHAR));
    memcpy(whole + 4, path, (n + 1) * sizeof(WCHAR));
    DWORD about = GetFileAttributesW(whole);
    if (about != INVALID_FILE_ATTRIBUTES && (about & (FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS | FILE_ATTRIBUTE_RECALL_ON_OPEN))) {
        p->kind = ONLINE_ONLY;
        free(whole);
        return;
    }
    // Others may still rename or delete it meanwhile.
    HANDLE file = CreateFileW(whole, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    free(whole);
    if (file == INVALID_HANDLE_VALUE || GetFileType(file) != FILE_TYPE_DISK) {
        if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
        p->kind = CANT_OPEN;
        return;
    }
    static BYTE head[HEAD];
    DWORD got = 0;
    LARGE_INTEGER size = {0};
    GetFileSizeEx(file, &size);
    if (!ReadFile(file, head, HEAD, &got, NULL)) {
        CloseHandle(file);
        p->kind = CANT_OPEN;
        return;
    }
    IWICImagingFactory *wic = NULL;
    BOOL done = FALSE, pdf = got >= 5 && memcmp(head, "%PDF-", 5) == 0;
    if (box->kind == FOR_ICONS) {
        if (SUCCEEDED(CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory, (void **)&wic))) {
            make_small(wic, file, path, pdf, box, p, out);
            IWICImagingFactory_Release(wic);
        }
        CloseHandle(file);
        return;
    }
    if (!pdf) done = read_text(head, got, size.QuadPart > got, p, out);
    if (!done && SUCCEEDED(CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory, (void **)&wic))) {
        done = pdf ? grew_pdf_page(wic, path, box->pages, box->w, box->h, p, out) : read_picture(wic, file, box, p, out);
        if (done) p->kind = PICTURE;
    }
    CloseHandle(file);
    // Windows' own way doesn't take longer paths.
    IShellItem *item = NULL;
    if (!done && wic && n < MAX_PATH && !points_elsewhere(path) && SUCCEEDED(SHCreateItemFromParsingName(path, NULL, &IID_IShellItem, (void **)&item))) {
        if (ask_shell(wic, item, SIIGBF_THUMBNAILONLY, box->w, box->h, p, out)) p->kind = PICTURE;
        // Windows has none larger than 256.
        else if (ask_shell(wic, item, SIIGBF_ICONONLY, min(box->w / 3, 256), min(box->w / 3, 256), p, out)) p->kind = ICON;
        IShellItem_Release(item);
        read_media_facts(path, p);
    }
    if (wic) IWICImagingFactory_Release(wic);
}

static BOOL read_all(HANDLE from, void *to, uint32_t n) {
    for (DWORD got; n > 0; to = (BYTE *)to + got, n -= got) if (!ReadFile(from, to, n, &got, NULL) || got == 0) return FALSE;
    return TRUE;
}

static BOOL write_all(HANDLE to, const void *from, uint32_t n) {
    for (DWORD put; n > 0; from = (const BYTE *)from + put, n -= put) if (!WriteFile(to, from, n, &put, NULL)) return FALSE;
    return TRUE;
}

// The helper's whole life. A question is a `Preview` with the room there is and the path behind it.
int32_t grew_preview_serve(void) {
    HANDLE in = GetStdHandle(STD_INPUT_HANDLE), out = GetStdHandle(STD_OUTPUT_HANDLE);
    static WCHAR path[LONGEST];
    // A broken file must not make Windows show a message.
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    if (FAILED(CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE))) return 0;
    for (Preview ask, p; read_all(in, &ask, sizeof ask);) {
        if (ask.magic != MAGIC || ask.bytes >= sizeof path || ask.bytes % 2 || !read_all(in, path, ask.bytes)) break;
        path[ask.bytes / 2] = 0;
        BYTE *data = NULL;
        make(path, &ask, &p, &data);
        if (!data) p.bytes = 0;
        BOOL ok = write_all(out, &p, sizeof p) && write_all(out, data, p.bytes);
        free(data);
        if (!ok) break;
    }
    CoUninitialize();
    return 1;
}

// ---- In the window: asking the helper

static SRWLOCK lock = SRWLOCK_INIT;
static HANDLE wake, job;
static HANDLE helper, to_helper, from_helper;
static WCHAR *wanted;
static uint32_t wanted_w, wanted_h, wanted_for, wanted_no, working_no, done_no;
static ULONGLONG began;
static Preview done;
static BYTE *done_data;

static BOOL start_helper(void) {
    static WCHAR me[LONGEST], line[] = L"grew --preview";
    SECURITY_ATTRIBUTES shared = { sizeof shared, NULL, TRUE };
    HANDLE ends[2] = {0}, ask = NULL, answer = NULL;
    STARTUPINFOEXW start = { .StartupInfo = { .cb = sizeof start, .dwFlags = STARTF_USESTDHANDLES } };
    PROCESS_INFORMATION made = {0};
    SIZE_T room = 0;
    BOOL ok = GetModuleFileNameW(NULL, me, LONGEST) && CreatePipe(&ends[0], &ask, &shared, 0) && CreatePipe(&answer, &ends[1], &shared, 1 << 20);
    if (ok) {
        SetHandleInformation(ask, HANDLE_FLAG_INHERIT, 0);
        SetHandleInformation(answer, HANDLE_FLAG_INHERIT, 0);
        // It gets these two ends and nothing else, and can't outlive the job, which ends with the window.
        InitializeProcThreadAttributeList(NULL, 2, 0, &room);
        start.lpAttributeList = calloc(1, room);
        ok = start.lpAttributeList && InitializeProcThreadAttributeList(start.lpAttributeList, 2, 0, &room);
        if (ok) {
            start.StartupInfo.hStdInput = ends[0];
            start.StartupInfo.hStdOutput = ends[1];
            ok = UpdateProcThreadAttribute(start.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, ends, sizeof ends, NULL, NULL)
                && UpdateProcThreadAttribute(start.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST, &job, sizeof job, NULL, NULL)
                && CreateProcessW(me, line, NULL, NULL, TRUE, EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW, NULL, NULL, &start.StartupInfo, &made);
            DeleteProcThreadAttributeList(start.lpAttributeList);
        }
        free(start.lpAttributeList);
    }
    if (ends[0]) CloseHandle(ends[0]);
    if (ends[1]) CloseHandle(ends[1]);
    if (made.hThread) CloseHandle(made.hThread);
    if (!ok) {
        if (ask) CloseHandle(ask);
        if (answer) CloseHandle(answer);
        return FALSE;
    }
    to_helper = ask;
    from_helper = answer;
    AcquireSRWLockExclusive(&lock);
    helper = made.hProcess;
    ReleaseSRWLockExclusive(&lock);
    return TRUE;
}

static void stop_helper(void) {
    if (!helper) return;
    CloseHandle(to_helper);
    CloseHandle(from_helper);
    // Without its pipes it goes by itself, unless it is stuck.
    if (WaitForSingleObject(helper, 500) != WAIT_OBJECT_0) TerminateProcess(helper, 1);
    AcquireSRWLockExclusive(&lock);
    CloseHandle(helper);
    helper = NULL;
    ReleaseSRWLockExclusive(&lock);
}

// Whether an answer can be true, so a helper gone wrong can't harm the window.
static BOOL sound(const Preview *p) {
    if (p->magic != MAGIC || p->kind > CANT_OPEN) return FALSE;
    if (p->kind == PICTURE || p->kind == ICON) return p->w > 0 && p->h > 0 && p->w <= MOST_SIDE && p->h <= MOST_SIDE && p->bytes == p->w * p->h * 4;
    return p->bytes <= (p->kind == TEXT_START ? HEAD * 4 : 0);
}

static DWORD WINAPI ask_helper(void *unused) {
    (void)unused;
    for (;;) {
        if (WaitForSingleObject(wake, helper ? IDLE : INFINITE) == WAIT_TIMEOUT) {
            stop_helper();
            continue;
        }
        AcquireSRWLockExclusive(&lock);
        WCHAR *path = wanted;
        wanted = NULL;
        Preview ask = { .magic = MAGIC, .kind = wanted_for & 0xFF, .pages = wanted_for >> 8, .w = wanted_w, .h = wanted_h }, p = {0};
        if (path) {
            working_no = wanted_no;
            began = GetTickCount64();
        }
        ReleaseSRWLockExclusive(&lock);
        if (!path) continue;
        ask.bytes = (uint32_t)(wcslen(path) * sizeof(WCHAR));
        BYTE *data = NULL;
        // Something may have ended it since the last question.
        if (helper && WaitForSingleObject(helper, 0) == WAIT_OBJECT_0) stop_helper();
        BOOL ok = (helper || start_helper()) && write_all(to_helper, &ask, sizeof ask) && write_all(to_helper, path, ask.bytes)
            && read_all(from_helper, &p, sizeof p) && sound(&p);
        if (ok && p.bytes) ok = (data = malloc(p.bytes)) != NULL && read_all(from_helper, data, p.bytes);
        free(path);
        if (!ok) {
            stop_helper();
            free(data);
            data = NULL;
            p = (Preview){ .magic = MAGIC };
        }
        AcquireSRWLockExclusive(&lock);
        free(done_data);
        done = p;
        done_data = data;
        done_no = working_no;
        working_no = 0;
        ReleaseSRWLockExclusive(&lock);
    }
}

static BOOL CALLBACK first_window(HWND h, LPARAM out) {
    if (!IsWindowVisible(h)) return TRUE;
    *(HWND *)out = h;
    return FALSE;
}

// How many pixels 96 points take on the window's screen.
int32_t grew_preview_dpi(void) {
    HWND h = NULL;
    EnumThreadWindows(GetCurrentThreadId(), first_window, (LPARAM)&h);
    UINT dpi = h ? GetDpiForWindow(h) : 0;
    return dpi ? (int32_t)dpi : 96;
}

// Asks for a preview of a file that fits in this many pixels. Whatever was asked before no longer matters.
// `what_for` is one of the numbers in `preview.h`, plus 256 for each page of a PDF to skip. Returns the question's number, or 0.
uint32_t grew_preview_ask(const uint16_t *path, uint32_t w, uint32_t h, uint32_t what_for) {
    WCHAR *own = _wcsdup((const WCHAR *)path);
    if (!own || wcslen(own) >= LONGEST - 1 || w == 0 || h == 0) { free(own); return 0; }
    if (!wake) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits = { .BasicLimitInformation = { .LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_PROCESS_MEMORY }, .ProcessMemoryLimit = MOST_MEMORY };
        job = CreateJobObjectW(NULL, NULL);
        HANDLE event = CreateEventW(NULL, FALSE, FALSE, NULL);
        if (job && event && SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof limits)) wake = event;
        HANDLE t = wake ? CreateThread(NULL, 0, ask_helper, NULL, 0, NULL) : NULL;
        if (!t) {
            if (event) CloseHandle(event);
            if (job) CloseHandle(job);
            wake = job = NULL;
            free(own);
            return 0;
        }
        CloseHandle(t);
    }
    AcquireSRWLockExclusive(&lock);
    free(wanted);
    wanted = own;
    wanted_w = min(w, MOST_SIDE);
    wanted_h = min(h, MOST_SIDE);
    wanted_for = what_for;
    if (++wanted_no == 0) wanted_no = 1;
    uint32_t no = wanted_no;
    ReleaseSRWLockExclusive(&lock);
    SetEvent(wake);
    return no;
}

// Copies the answer to question `no` into `out`, ten numbers as in `Preview`. 0 while there is none.
int32_t grew_preview_look(uint32_t no, uint32_t *out) {
    AcquireSRWLockExclusive(&lock);
    BOOL ready = no != 0 && done_no == no;
    if (ready) memcpy(out, &done, sizeof done);
    else if (helper && working_no) {
        ULONGLONG spent = GetTickCount64() - began;
        // Ending it also ends the wait for its answer.
        if (spent > GIVE_UP || (working_no != no && spent > GIVE_UP_EARLY)) TerminateProcess(helper, 1);
    }
    ReleaseSRWLockExclusive(&lock);
    return ready;
}

// Hands over the pixels or the text of the last answer, once.
uint32_t grew_preview_take(uint8_t *out, uint32_t room) {
    AcquireSRWLockExclusive(&lock);
    uint32_t n = done_data ? min(room, done.bytes) : 0;
    if (n) memcpy(out, done_data, n);
    free(done_data);
    done_data = NULL;
    ReleaseSRWLockExclusive(&lock);
    return n;
}

// The number of the running helper, or 0. For tests.
uint32_t grew_preview_helper(void) {
    AcquireSRWLockExclusive(&lock);
    uint32_t id = helper ? GetProcessId(helper) : 0;
    ReleaseSRWLockExclusive(&lock);
    return id;
}

// Makes a preview right here, without the helper. For tests.
int32_t grew_preview_now(const uint16_t *path, uint32_t w, uint32_t h, uint32_t what_for, uint32_t *out) {
    HRESULT com = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    Preview box = { .kind = what_for & 0xFF, .pages = what_for >> 8, .w = w, .h = h }, p;
    BYTE *data = NULL;
    make((const WCHAR *)path, &box, &p, &data);
    if (!data) p.bytes = 0;
    BOOL ok = sound(&p);
    AcquireSRWLockExclusive(&lock);
    free(done_data);
    done_data = data;
    done = p;
    ReleaseSRWLockExclusive(&lock);
    memcpy(out, &p, sizeof p);
    if (SUCCEEDED(com)) CoUninitialize();
    return ok;
}
