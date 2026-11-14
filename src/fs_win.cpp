#include "fs_win.h"

#include <windows.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <system_error>
#include <vector>

#include "errors.h"
#include "win_path.h"

namespace tf {
namespace fs = std::filesystem;

namespace {

// 全部走 Win32 + \\?\ 前缀：std::filesystem 在 MSVC 上不保证 >260 字符可用。
bool AttrExists(const std::wstring& longPath, DWORD& attrs) {
    attrs = ::GetFileAttributesW(longPath.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES;
}

bool IsDirAttr(DWORD attrs) { return (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0; }

}  // namespace

std::wstring AbsolutePath(const std::wstring& path) {
    if (path.empty()) return path;
    // 已绝对化（含 \\?\ 与 UNC）原样返回
    if (path.size() >= 4 && path[0] == L'\\' && path[1] == L'\\' && path[2] == L'?' && path[3] == L'\\') {
        return path;
    }
    if (path.size() >= 2 && path[0] == L'\\' && path[1] == L'\\') return path;

    std::wstring padded = path;
    for (wchar_t& c : padded) {
        if (c == L'/') c = L'\\';
    }
    // GetFullPathNameW 不要求路径存在，且天然处理 .. 与 .
    DWORD need = ::GetFullPathNameW(padded.c_str(), 0, nullptr, nullptr);
    if (need == 0) {
        ThrowWin32(ExitCode::Io, L"cannot resolve path '" + path + L"'", ::GetLastError());
    }
    std::wstring out(need, L'\0');
    const DWORD got = ::GetFullPathNameW(padded.c_str(), need, out.data(), nullptr);
    if (got == 0 || got >= need) {
        ThrowWin32(ExitCode::Io, L"cannot resolve path '" + path + L"'", ::GetLastError());
    }
    out.resize(got);
    return out;
}

std::wstring ParentDir(const std::wstring& path) {
    const std::wstring p = AbsolutePath(path);
    const size_t cut = p.find_last_of(L"\\/");
    if (cut == std::wstring::npos) return L".";
    if (cut == 2 && p.size() >= 3 && p[1] == L':') return p.substr(0, 3);  // "C:\"
    if (cut == 0) return p.substr(0, 1);
    return p.substr(0, cut);
}

std::wstring FileName(const std::wstring& path) {
    const size_t cut = path.find_last_of(L"\\/");
    return (cut == std::wstring::npos) ? path : path.substr(cut + 1);
}

bool PathExists(const std::wstring& path) {
    DWORD attrs = 0;
    return AttrExists(ToLongPath(AbsolutePath(path)), attrs);
}

bool IsDirectory(const std::wstring& path) {
    DWORD attrs = 0;
    return AttrExists(ToLongPath(AbsolutePath(path)), attrs) && IsDirAttr(attrs);
}

bool MakeDirs(const std::wstring& dir, bool parents) {
    const std::wstring abs = AbsolutePath(dir);
    DWORD attrs = 0;
    if (AttrExists(ToLongPath(abs), attrs)) {
        if (!IsDirAttr(attrs)) {
            throw TfError(ExitCode::Io,
                          "path exists but is not a directory: " + detail::NarrowFromWide(abs));
        }
        return false;
    }

    // 从根开始逐段创建，每段都带 \\?\ 前缀，因此不受 MAX_PATH 限制。
    std::vector<std::wstring> segments;
    size_t i = 0;
    if (abs.size() >= 2 && abs[1] == L':') i = 2;  // 跳过 "C:"
    while (i < abs.size() && (abs[i] == L'\\' || abs[i] == L'/')) ++i;
    size_t start = i;
    while (i <= abs.size()) {
        if (i == abs.size() || abs[i] == L'\\' || abs[i] == L'/') {
            if (i > start) {
                segments.push_back(abs.substr(start, i - start));
                start = i + 1;
            } else {
                start = i + 1;
            }
        }
        ++i;
    }

    std::wstring cur = abs.substr(0, abs.size() >= 2 && abs[1] == L':' ? 2 : 0);
    if (abs.size() >= 3 && abs[2] == L'\\') cur += L"\\";
    bool created = false;
    for (const std::wstring& seg : segments) {
        if (!cur.empty() && cur.back() != L'\\') cur += L'\\';
        cur += seg;
        DWORD a = 0;
        if (AttrExists(ToLongPath(cur), a)) {
            if (!IsDirAttr(a)) {
                throw TfError(ExitCode::Io, "not a directory: " + detail::NarrowFromWide(cur));
            }
            continue;
        }
        if (!parents) {
            throw TfError(ExitCode::NotFound, "parent directory does not exist: " +
                                                  detail::NarrowFromWide(cur) +
                                                  " (use --parents to create it)");
        }
        if (!::CreateDirectoryW(ToLongPath(cur).c_str(), nullptr)) {
            const DWORD e = ::GetLastError();
            if (e != ERROR_ALREADY_EXISTS) {
                ThrowWin32(ExitCode::Io, L"cannot create directory '" + cur + L"'", e);
            }
        }
        created = true;
    }

    if (!IsDirectory(abs)) {
        throw TfError(ExitCode::Io, "failed to create directory: " + detail::NarrowFromWide(abs));
    }
    return created;
}

bool CreateEmptyFile(const std::wstring& path, bool parents) {
    const std::wstring abs = AbsolutePath(path);
    DWORD attrs = 0;
    if (AttrExists(ToLongPath(abs), attrs)) {
        if (IsDirAttr(attrs)) {
            throw TfError(ExitCode::Io, "target is a directory: " + detail::NarrowFromWide(abs));
        }
        return false;
    }
    if (parents) {
        MakeDirs(ParentDir(abs), true);
    }
    HANDLE h = ::CreateFileW(ToLongPath(abs).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                             FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        const DWORD e = ::GetLastError();
        if (e == ERROR_FILE_EXISTS || e == ERROR_ALREADY_EXISTS) return false;
        ThrowWin32(ExitCode::Io, L"cannot create file '" + abs + L"'", e);
    }
    ::CloseHandle(h);
    return true;
}

void BackupFile(const std::wstring& path, const std::wstring& suffix) {
    const std::wstring abs = AbsolutePath(path);
    const std::wstring dst = abs + (suffix.empty() ? L".bak" : suffix);
    if (!::CopyFileW(ToLongPath(abs).c_str(), ToLongPath(dst).c_str(), FALSE)) {
        ThrowWin32(ExitCode::Io, L"cannot create backup '" + dst + L"'", ::GetLastError());
    }
}

std::wstring TempSiblingPath(const std::wstring& target) {
    static std::atomic<uint32_t> seq{0};
    const std::wstring dir = ParentDir(target);
    const std::wstring name = FileName(target);
    const uint32_t pid = static_cast<uint32_t>(::GetCurrentProcessId());
    const uint32_t n = seq.fetch_add(1) + 1;
    std::wstring p = dir;
    if (!p.empty() && p.back() != L'\\' && p.back() != L'/') p += L'\\';
    p += L"." + name + L".tf.tmp." + std::to_wstring(pid) + L"." + std::to_wstring(n);
    return p;
}

void CleanupStaleTemps(const std::wstring& target) {
    const std::wstring dir = ParentDir(target);
    const std::wstring prefix = L"." + FileName(target) + L".tf.tmp.";
    const std::wstring pattern = dir + (dir.back() == L'\\' ? L"" : L"\\") + prefix + L"*";

    WIN32_FIND_DATAW fd{};
    HANDLE h = ::FindFirstFileW(ToLongPath(pattern).c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;

    constexpr long long kMaxAgeSec = 24 * 3600;
    const long long now = static_cast<long long>(std::chrono::duration_cast<std::chrono::seconds>(
                                                     std::chrono::system_clock::now().time_since_epoch())
                                                     .count());
    // FILETIME (1601-01-01) -> Unix epoch
    constexpr long long kEpochDiffSec = 11644473600LL;

    do {
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) continue;
        const long long fileSec =
            static_cast<long long>((static_cast<unsigned long long>(fd.ftLastWriteTime.dwHighDateTime)
                                    << 32) |
                                   fd.ftLastWriteTime.dwLowDateTime) /
                10000000LL -
            kEpochDiffSec;
        if (now - fileSec <= kMaxAgeSec) continue;
        const std::wstring full =
            dir + (dir.back() == L'\\' ? L"" : L"\\") + std::wstring(fd.cFileName);
        ::DeleteFileW(ToLongPath(full).c_str());
    } while (::FindNextFileW(h, &fd));
    ::FindClose(h);
}

}  // namespace tf
