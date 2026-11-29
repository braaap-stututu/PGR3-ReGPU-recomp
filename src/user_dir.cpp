// The user folder (saves, settings, caches, DLC): Documents\pgr3, in the Documents folder Windows
// reports (a moved Documents folder isn't %USERPROFILE%\Documents). PGR3_USER_DIR=<dir> keeps
// everything in a folder of the caller's choosing instead (test runs, a copy that travels).
// Portable (a portable.txt beside pgr3.exe, as the release zip has): the user folder beside it,
// <exe folder>\user, so the whole game lives in its own folder (the launcher does the same).
// Adapted from the FM4 ReGPU port (MIT; see NOTICE.md).
#include "user_dir.h"

#include <windows.h>

#include <shlobj.h>

#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")

const std::filesystem::path& DocumentsUserDir()
{
    static const std::filesystem::path dir = [] {
        std::error_code ec;
        if (wchar_t custom[MAX_PATH]; GetEnvironmentVariableW(L"PGR3_USER_DIR", custom, MAX_PATH) - 1u < MAX_PATH - 1u)
            return std::filesystem::absolute(std::filesystem::path(custom), ec);
        if (wchar_t exe[MAX_PATH]; GetModuleFileNameW(nullptr, exe, MAX_PATH) - 1u < MAX_PATH - 1u)
        {
            const std::filesystem::path beside = std::filesystem::path(exe).parent_path();
            if (std::filesystem::exists(beside / "portable.txt", ec))
                return beside / "user";
        }
        std::filesystem::path documents;
        PWSTR known = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &known)) && known)
            documents = known;
        CoTaskMemFree(known);
        return documents.empty() ? std::filesystem::path("user") : documents / "pgr3";
    }();
    return dir;
}
