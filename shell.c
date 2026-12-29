// Hands things over to Windows' own windows: Explorer, Properties and Open with. In C because Windows
// takes lists of item ids here, which Blood can't make yet.
#define COBJMACROS
#include <windows.h>
#include <shlobj.h>
#include <shellapi.h>
#include <stdint.h>
#include <stdlib.h>
#include <wchar.h>

// Opens the folder something is in, with that picked.
int32_t grew_show_in_explorer(const uint16_t *path) {
    HRESULT com = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    PIDLIST_ABSOLUTE id = ILCreateFromPathW((const WCHAR *)path);
    HRESULT hr = id ? SHOpenFolderAndSelectItems(id, 0, NULL, 0) : E_FAIL;
    if (id) ILFree(id);
    if (SUCCEEDED(com)) CoUninitialize();
    return SUCCEEDED(hr);
}

// Shows Windows' Properties window, which stays open by itself.
int32_t grew_show_properties(const uint16_t *path) {
    SHELLEXECUTEINFOW e = { .cbSize = sizeof e, .fMask = SEE_MASK_INVOKEIDLIST | SEE_MASK_FLAG_NO_UI, .lpVerb = L"properties", .lpFile = (const WCHAR *)path, .nShow = SW_SHOWNORMAL };
    HRESULT com = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    BOOL ok = ShellExecuteExW(&e);
    if (SUCCEEDED(com)) CoUninitialize();
    return ok;
}

static DWORD WINAPI ask_program(void *path) {
    OPENASINFO info = { .pcszFile = path, .oaifInFlags = OAIF_ALLOW_REGISTRATION | OAIF_EXEC };
    HRESULT com = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    SHOpenWithDialog(NULL, &info);
    if (SUCCEEDED(com)) CoUninitialize();
    free(path);
    return 0;
}

// Lets the user choose the program that opens a file. On a thread of its own, because it waits for the answer.
int32_t grew_open_with(const uint16_t *path) {
    WCHAR *own = _wcsdup((const WCHAR *)path);
    HANDLE t = own ? CreateThread(NULL, 0, ask_program, own, 0, NULL) : NULL;
    if (t) CloseHandle(t); else free(own);
    return t != NULL;
}