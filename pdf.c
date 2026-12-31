// Draws a page of a PDF with Windows' own reader, so Grew needs none. Only the helper of preview.c
// runs this. The functions are looked up by name, because the window shouldn't load what they are in.
#define COBJMACROS
#include "preview.h"
#include <asyncinfo.h>
#include <roapi.h>
#include <winstring.h>
#include <windows.data.pdf.h>

typedef __x_ABI_CWindows_CData_CPdf_CIPdfDocumentStatics Pdf;
typedef __x_ABI_CWindows_CData_CPdf_CIPdfDocument Document;
typedef __x_ABI_CWindows_CData_CPdf_CIPdfPage Page;
typedef __x_ABI_CWindows_CData_CPdf_CIPdfPageRenderOptions Options;
typedef __x_ABI_CWindows_CStorage_CStreams_CIRandomAccessStream Stream;
typedef __x_ABI_CWindows_CFoundation_CIAsyncAction Action;
typedef __FIAsyncOperation_1_Windows__CData__CPdf__CPdfDocument Loading;

static const IID PDF_ID = { 0x433A0B5F, 0xC007, 0x4788, { 0x90, 0xF2, 0x08, 0x14, 0x3D, 0x92, 0x25, 0x99 } };
static const IID OPTIONS_ID = { 0x3C98056F, 0xB7CF, 0x4C29, { 0x9A, 0x04, 0x52, 0xD9, 0x02, 0x67, 0xF4, 0x25 } };
static const IID STREAM_ID = { 0x905A0FE1, 0xBC53, 0x11DF, { 0x8C, 0x49, 0x00, 0x1E, 0x4F, 0xC6, 0x86, 0xDA } };
static const IID ASYNC_ID = { 0x00000036, 0x0000, 0x0000, { 0xC0, 0, 0, 0, 0, 0, 0, 0x46 } };

static HRESULT (WINAPI *get_factory)(HSTRING, REFIID, void **);
static HRESULT (WINAPI *activate)(HSTRING, IInspectable **);
static HRESULT (WINAPI *reference)(PCWSTR, UINT32, HSTRING_HEADER *, HSTRING *);
static HRESULT (WINAPI *stream_on_file)(PCWSTR, DWORD, REFIID, void **);
static HRESULT (WINAPI *stream_over)(IUnknown *, REFIID, void **);

static BOOL find_functions(void) {
    HMODULE base = LoadLibraryExW(L"combase.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32), core = LoadLibraryExW(L"shcore.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!base || !core) return FALSE;
    get_factory = (void *)GetProcAddress(base, "RoGetActivationFactory");
    activate = (void *)GetProcAddress(base, "RoActivateInstance");
    reference = (void *)GetProcAddress(base, "WindowsCreateStringReference");
    stream_on_file = (void *)GetProcAddress(core, "CreateRandomAccessStreamOnFile");
    stream_over = (void *)GetProcAddress(core, "CreateStreamOverRandomAccessStream");
    return get_factory && activate && reference && stream_on_file && stream_over;
}

static HRESULT new_thing(const WCHAR *name, REFIID id, void **out) {
    HSTRING_HEADER room;
    HSTRING text = NULL;
    IInspectable *made = NULL;
    HRESULT hr = reference(name, (UINT32)wcslen(name), &room, &text);
    if (SUCCEEDED(hr)) hr = activate(text, &made);
    if (SUCCEEDED(hr)) hr = IInspectable_QueryInterface(made, id, out);
    if (made) IInspectable_Release(made);
    return hr;
}

// Waits until something Windows does in the background is ready. The window gives up on us when it takes too long.
static HRESULT finish(IUnknown *going) {
    IAsyncInfo *info = NULL;
    AsyncStatus status = Started;
    HRESULT hr = IUnknown_QueryInterface(going, &ASYNC_ID, (void **)&info), failed = E_FAIL;
    if (FAILED(hr)) return hr;
    while (SUCCEEDED(hr = IAsyncInfo_get_Status(info, &status)) && status == Started) {
        MSG m;
        while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
        MsgWaitForMultipleObjects(0, NULL, FALSE, 2, QS_ALLINPUT);
    }
    if (SUCCEEDED(hr) && status != Completed) {
        IAsyncInfo_get_ErrorCode(info, &failed);
        hr = FAILED(failed) ? failed : E_FAIL;
    }
    IAsyncInfo_Release(info);
    return hr;
}

BOOL grew_pdf_page(IWICImagingFactory *wic, const WCHAR *path, uint32_t at, uint32_t most_w, uint32_t most_h, Preview *p, BYTE **out) {
    if (!get_factory && !find_functions()) return FALSE;
    Pdf *pdf = NULL;
    Stream *file = NULL, *drawn = NULL;
    Loading *loading = NULL;
    Document *document = NULL;
    Page *page = NULL;
    Options *options = NULL;
    Action *drawing = NULL;
    IStream *plain = NULL;
    IWICBitmapDecoder *decoder = NULL;
    IWICBitmapFrameDecode *frame = NULL;
    HSTRING_HEADER room;
    HSTRING name = NULL;
    UINT32 pages = 0;
    struct __x_ABI_CWindows_CFoundation_CSize size = {0};
    const WCHAR *class = L"Windows.Data.Pdf.PdfDocument";
    HRESULT hr = reference(class, (UINT32)wcslen(class), &room, &name);
    if (SUCCEEDED(hr)) hr = get_factory(name, &PDF_ID, (void **)&pdf);
    if (SUCCEEDED(hr)) hr = stream_on_file(path, 0, &STREAM_ID, (void **)&file);
    if (SUCCEEDED(hr)) hr = pdf->lpVtbl->LoadFromStreamAsync(pdf, file, &loading);
    if (SUCCEEDED(hr)) hr = finish((IUnknown *)loading);
    if (SUCCEEDED(hr)) hr = loading->lpVtbl->GetResults(loading, &document);
    if (SUCCEEDED(hr)) hr = document->lpVtbl->get_PageCount(document, &pages);
    if (SUCCEEDED(hr)) hr = document->lpVtbl->GetPage(document, pages ? min(at, pages - 1) : 0, &page);
    if (SUCCEEDED(hr)) hr = page->lpVtbl->get_Size(page, &size);
    if (SUCCEEDED(hr) && !(size.Width > 0 && size.Height > 0)) hr = E_FAIL;
    if (SUCCEEDED(hr)) hr = new_thing(L"Windows.Data.Pdf.PdfPageRenderOptions", &OPTIONS_ID, (void **)&options);
    if (SUCCEEDED(hr)) {
        // Drawn at exactly the size it is shown, so small letters stay sharp.
        double by = min(most_w / (double)size.Width, most_h / (double)size.Height);
        options->lpVtbl->put_DestinationWidth(options, (UINT32)max(1.0, size.Width * by));
        options->lpVtbl->put_DestinationHeight(options, (UINT32)max(1.0, size.Height * by));
        hr = new_thing(L"Windows.Storage.Streams.InMemoryRandomAccessStream", &STREAM_ID, (void **)&drawn);
    }
    if (SUCCEEDED(hr)) hr = page->lpVtbl->RenderWithOptionsToStreamAsync(page, drawn, options, &drawing);
    if (SUCCEEDED(hr)) hr = finish((IUnknown *)drawing);
    if (SUCCEEDED(hr)) hr = stream_over((IUnknown *)drawn, &IID_IStream, (void **)&plain);
    if (SUCCEEDED(hr)) hr = IStream_Seek(plain, (LARGE_INTEGER){0}, STREAM_SEEK_SET, NULL);
    if (SUCCEEDED(hr)) hr = IWICImagingFactory_CreateDecoderFromStream(wic, plain, NULL, WICDecodeMetadataCacheOnDemand, &decoder);
    if (SUCCEEDED(hr)) hr = IWICBitmapDecoder_GetFrame(decoder, 0, &frame);
    BOOL ok = SUCCEEDED(hr) && grew_fit_picture(wic, (IWICBitmapSource *)frame, 1, most_w, most_h, p, out);
    if (ok) {
        p->pages = pages;
        p->full_w = p->full_h = 0;  // The size of a page isn't in pixels.
    }
    IUnknown *all[] = { (IUnknown *)frame, (IUnknown *)decoder, (IUnknown *)plain, (IUnknown *)drawing, (IUnknown *)options, (IUnknown *)page,
        (IUnknown *)document, (IUnknown *)loading, (IUnknown *)drawn, (IUnknown *)file, (IUnknown *)pdf };
    for (size_t i = 0; i < sizeof all / sizeof *all; i++) if (all[i]) IUnknown_Release(all[i]);
    return ok;
}
