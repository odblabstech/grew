#pragma once
#include <windows.h>

// Whether things may be put in this folder, after following every link on the way.
BOOL grew_place_ok(const WCHAR *folder, const WCHAR *fence);
// Whether this may be moved, renamed or deleted. A link counts as itself, not as what it leads to.
BOOL grew_item_ok(const WCHAR *path, const WCHAR *fence);
