// Says what Grew may change. Everything that changes files asks here, before it starts and again just
// before Windows changes each thing.
//
// A fence is the real path of the only folder where things may change, or `*` for everywhere except what
// belongs to Windows and to programs. `*` can have the path of one more folder to leave alone behind it,
// which the tests use.
#include "guard.h"
#include <shlobj.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

enum { LONGEST = 32768, MOST = 64 };

// Nothing in these changes.
static WCHAR *closed[MOST];
static size_t closed_count;
// These stay where they are under the name they have, and so does every folder above them. What is in them can change.
static WCHAR *kept[MOST];
static size_t kept_count;
static WCHAR windows_drive;
static INIT_ONCE once = INIT_ONCE_STATIC_INIT;

static const WCHAR *plain(const WCHAR *path) { return wcsncmp(path, L"\\\\?\\", 4) == 0 ? path + 4 : path; }

// Where something really is, without `\\?\` and without a backslash at the end. `own` stays with a link
// itself; otherwise every link is followed. The caller frees it.
static WCHAR *resolve(const WCHAR *path, BOOL own) {
    size_t n = wcslen(path);
    WCHAR *whole = malloc((n + 2) * sizeof(WCHAR));
    WCHAR *out = malloc(LONGEST * sizeof(WCHAR));
    DWORD got = 0;
    if (whole && out) {
        memcpy(whole, path, (n + 1) * sizeof(WCHAR));
        // `C:` alone means the current folder on that drive.
        if (n > 0 && whole[n - 1] == L':') { whole[n] = L'\\'; whole[n + 1] = 0; }
        HANDLE h = CreateFileW(whole, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                               FILE_FLAG_BACKUP_SEMANTICS | (own ? FILE_FLAG_OPEN_REPARSE_POINT : 0), NULL);
        if (h != INVALID_HANDLE_VALUE) {
            got = GetFinalPathNameByHandleW(h, out, LONGEST, 0);
            CloseHandle(h);
        }
    }
    free(whole);
    if (got == 0 || got >= LONGEST) {
        free(out);
        return NULL;
    }
    const WCHAR *start = plain(out);
    memmove(out, start, (wcslen(start) + 1) * sizeof(WCHAR));
    size_t len = wcslen(out);
    while (len > 0 && out[len - 1] == L'\\') out[--len] = 0;
    return out;
}

static BOOL same(const WCHAR *a, size_t n, const WCHAR *b, size_t m) {
    return n == m && CompareStringOrdinal(a, (int)n, b, (int)m, TRUE) == CSTR_EQUAL;
}

// Whether `path` is `folder` or in it, whatever the capitals.
static BOOL within(const WCHAR *path, const WCHAR *folder) {
    size_t n = wcslen(path), f = wcslen(folder);
    return f > 0 && n >= f && same(path, f, folder, f) && (path[f] == 0 || path[f] == L'\\');
}

static void add_to(WCHAR **list, size_t *count, const WCHAR *path) {
    if (path && path[0] && *count < MOST) {
        WCHAR *own = _wcsdup(path);
        if (!own) return;
        size_t n = wcslen(own);
        while (n > 0 && own[n - 1] == L'\\') own[--n] = 0;
        list[(*count)++] = own;
    }
}

// Both as Windows names it and where that really is, when it was moved with a link.
static void add_known(WCHAR **list, size_t *count, REFKNOWNFOLDERID id) {
    WCHAR *path = NULL;
    if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_DONT_VERIFY, NULL, &path)) && path) {
        add_to(list, count, path);
        WCHAR *real = resolve(path, FALSE);
        if (real && _wcsicmp(real, path) != 0) add_to(list, count, real);
        free(real);
    }
    CoTaskMemFree(path);
}

static BOOL CALLBACK find_folders(INIT_ONCE *o, void *unused, void **out) {
    (void)o; (void)unused; (void)out;
    WCHAR text[MAX_PATH + 1] = {0};
    // Asked in a second way too, because without this one nothing should go ahead.
    if (GetSystemWindowsDirectoryW(text, MAX_PATH)) {
        add_to(closed, &closed_count, text);
        windows_drive = text[0];
    }
    const KNOWNFOLDERID *shut[] = {
        &FOLDERID_Windows, &FOLDERID_ProgramFiles, &FOLDERID_ProgramFilesX86, &FOLDERID_ProgramFilesX64, &FOLDERID_ProgramData,
    };
    for (size_t i = 0; i < sizeof shut / sizeof *shut; i++) add_known(closed, &closed_count, shut[i]);
    const KNOWNFOLDERID *own[] = {
        &FOLDERID_UserProfiles, &FOLDERID_Profile, &FOLDERID_Public, &FOLDERID_Desktop, &FOLDERID_PublicDesktop, &FOLDERID_Documents,
        &FOLDERID_Downloads, &FOLDERID_Pictures, &FOLDERID_Music, &FOLDERID_Videos, &FOLDERID_RoamingAppData, &FOLDERID_LocalAppData,
        &FOLDERID_LocalAppDataLow, &FOLDERID_SkyDrive, &FOLDERID_StartMenu, &FOLDERID_Programs, &FOLDERID_Startup,
    };
    for (size_t i = 0; i < sizeof own / sizeof *own; i++) add_known(kept, &kept_count, own[i]);
    if (GetTempPathW(MAX_PATH + 1, text)) {
        WCHAR *real = resolve(text, FALSE);
        add_to(kept, &kept_count, real);
        free(real);
    }
    return TRUE;
}

// What Windows keeps for itself at the top of a drive.
static BOOL of_windows(const WCHAR *real) {
    const WCHAR *name = real + 3;
    size_t n = wcscspn(name, L"\\");
    const WCHAR *all[] = { L"$Recycle.Bin", L"System Volume Information" };
    for (size_t i = 0; i < 2; i++) if (same(name, n, all[i], wcslen(all[i]))) return TRUE;
    if (towupper(real[0]) != towupper(windows_drive)) return FALSE;
    const WCHAR *here[] = { L"Boot", L"EFI", L"Recovery", L"Config.Msi", L"PerfLogs", L"Documents and Settings" };
    for (size_t i = 0; i < sizeof here / sizeof *here; i++) if (same(name, n, here[i], wcslen(here[i]))) return TRUE;
    return name[0] == L'$';
}

static BOOL is_guarded(const WCHAR *real, const WCHAR *fence) {
    InitOnceExecuteOnce(&once, find_folders, NULL, NULL);
    if (closed_count == 0) return TRUE;
    // Only drives with a letter; network folders and others aren't supported.
    if (!iswalpha(real[0]) || real[1] != L':' || (real[2] != 0 && real[2] != L'\\')) return TRUE;
    if (real[2] && of_windows(real)) return TRUE;
    for (size_t i = 0; i < closed_count; i++) if (within(real, closed[i])) return TRUE;
    return within(real, fence + 1);
}

static BOOL is_kept(const WCHAR *path, const WCHAR *fence) {
    const WCHAR *bare = plain(path);
    DWORD a = GetFileAttributesW(path);
    BOOL folder = a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
    // A folder may be given by its short name, such as PROGRA~1. A file can't have others in it, so
    // there the name doesn't matter.
    WCHAR *real = folder ? resolve(path, TRUE) : NULL;
    const WCHAR *at = real ? real : bare;
    size_t n = wcslen(at);
    // A whole drive stays, and so does what Windows has at the top of its own, such as the page file.
    BOOL stay = n <= 3 || is_guarded(at, fence);
    if (!stay && (a & FILE_ATTRIBUTE_SYSTEM) && a != INVALID_FILE_ATTRIBUTES && !wcschr(at + 3, L'\\')) stay = towupper(at[0]) == towupper(windows_drive);
    for (size_t i = 0; !stay && i < kept_count; i++) stay = within(kept[i], at);
    for (size_t i = 0; !stay && i < closed_count; i++) stay = within(closed[i], at);
    if (!stay && fence[1]) stay = within(fence + 1, at);
    free(real);
    return stay;
}

// Without the `*` nothing may change.
int32_t grew_guarded(const uint16_t *real, const uint16_t *fence) { return fence[0] != L'*' || is_guarded(plain((const WCHAR *)real), (const WCHAR *)fence); }

int32_t grew_kept(const uint16_t *path, const uint16_t *fence) { return fence[0] != L'*' || is_kept((const WCHAR *)path, (const WCHAR *)fence); }

BOOL grew_place_ok(const WCHAR *folder, const WCHAR *fence) {
    if (!fence || !fence[0]) return FALSE;
    WCHAR *real = resolve(folder, FALSE);
    if (!real) return FALSE;
    size_t f = wcslen(fence);
    // Both come from Windows in the same spelling, so with one folder capitals must match too.
    BOOL ok = fence[0] == L'*' ? !is_guarded(real, fence) : wcsncmp(real, fence, f) == 0 && (real[f] == 0 || real[f] == L'\\');
    free(real);
    return ok;
}

BOOL grew_item_ok(const WCHAR *path, const WCHAR *fence) {
    const WCHAR *end = wcsrchr(path, L'\\');
    if (!fence || !end || !end[1]) return FALSE;
    size_t n = (size_t)(end - path);
    WCHAR *folder = calloc(n + 1, sizeof(WCHAR));
    if (!folder) return FALSE;
    memcpy(folder, path, n * sizeof(WCHAR));
    BOOL ok = grew_place_ok(folder, fence) && (fence[0] != L'*' || !is_kept(path, fence));
    free(folder);
    return ok;
}
