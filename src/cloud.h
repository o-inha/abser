#pragma once

#include <windows.h>
#include <string>

namespace abser {
// Values are part of the Win32 file attribute ABI, including on SDKs that
// predate Files On-Demand. UNPINNED alone does not imply missing file data.
inline bool recallRequired(DWORD flags) {
    constexpr DWORD recallOnOpen = 0x40000, recallOnDataAccess = 0x400000;
    return flags != INVALID_FILE_ATTRIBUTES &&
           (flags & (FILE_ATTRIBUTE_OFFLINE | recallOnOpen | recallOnDataAccess)) != 0;
}
inline bool cloudAttributes(DWORD flags, DWORD tag) {
    constexpr DWORD pinned = 0x80000, unpinned = 0x100000;
    return flags != INVALID_FILE_ATTRIBUTES &&
           (recallRequired(flags) || (flags & (pinned | unpinned)) ||
            ((flags & FILE_ATTRIBUTE_REPARSE_POINT) && (tag & 0xffff0fff) == 0x9000001a));
}

inline HMODULE cloudApi() {
    static HMODULE lib = LoadLibraryExW(L"cldapi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    return lib;
}
inline bool isSyncRootPath(const std::wstring& path) {
    using Query = HRESULT(WINAPI*)(LPCWSTR, int, void*, DWORD, DWORD*);
    static auto query =
        cloudApi() ? reinterpret_cast<Query>(GetProcAddress(cloudApi(), "CfGetSyncRootInfoByPath")) : nullptr;
    LARGE_INTEGER fileId{}; // CF_SYNC_ROOT_INFO_BASIC
    return query && SUCCEEDED(query(path.c_str(), 0, &fileId, sizeof(fileId), nullptr));
}
} // namespace abser
