#pragma once
#include <windows.h>
#include <stdint.h>
#include <wincodec.h>

// What a preview is. The same numbers are in `preview.blood`.
enum { NO_PREVIEW = 0, PICTURE = 1, TEXT_START = 2, ICON = 3, ONLINE_ONLY = 4, CANT_OPEN = 5 };
// In a question, `kind` says what for: the panel, or a small picture among the icons. `pages` is then the page of a
// PDF, from 0.
enum { FOR_PANEL = 0, FOR_ICONS = 1 };

typedef struct {
    uint32_t magic, kind;
    // The picture's size here, in pixels, and how large it really is.
    uint32_t w, h, full_w, full_h;
    // How long it plays, how many pages it has, and whether there is more text than this.
    uint32_t seconds, pages, more;
    // Four bytes for each pixel (red, green, blue, opacity), or text in UTF-8.
    uint32_t bytes;
} Preview;

// Fits a picture in `most_w` by `most_h` pixels and turns it the way it was taken. The caller frees `out`.
BOOL grew_fit_picture(IWICImagingFactory *wic, IWICBitmapSource *from, int turned, uint32_t most_w, uint32_t most_h, Preview *p, BYTE **out);
// A page of a PDF, from 0, or its last one.
BOOL grew_pdf_page(IWICImagingFactory *wic, const WCHAR *path, uint32_t at, uint32_t most_w, uint32_t most_h, Preview *p, BYTE **out);
