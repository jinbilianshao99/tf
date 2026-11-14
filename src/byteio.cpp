#include "byteio.h"

#include <windows.h>

#include "errors.h"
#include "win_path.h"

namespace tf {
namespace {

using tf::ToLongPath;

class FileSource final : public ByteSource {
public:
    explicit FileSource(const std::wstring& path) {
        const std::wstring full = ToLongPath(path);
        h_ = ::CreateFileW(full.c_str(), GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
        if (h_ == INVALID_HANDLE_VALUE) {
            const DWORD e = ::GetLastError();
            const ExitCode code = (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND)
                                      ? ExitCode::NotFound
                                      : ExitCode::Io;
            ThrowWin32(code, L"cannot open file '" + path + L"'", e);
        }
    }
    ~FileSource() override {
        if (h_ != INVALID_HANDLE_VALUE) ::CloseHandle(h_);
    }

    size_t read(char* dst, size_t n) override {
        if (h_ == INVALID_HANDLE_VALUE) return 0;
        DWORD got = 0;
        if (!::ReadFile(h_, dst, static_cast<DWORD>(n), &got, nullptr)) {
            const DWORD e = ::GetLastError();
            if (e == ERROR_HANDLE_EOF) return 0;
            ThrowWin32(ExitCode::Io, L"read failed", e);
        }
        return static_cast<size_t>(got);
    }

private:
    HANDLE h_ = INVALID_HANDLE_VALUE;
};

class StdinSource final : public ByteSource {
public:
    size_t read(char* dst, size_t n) override {
        HANDLE h = ::GetStdHandle(STD_INPUT_HANDLE);
        if (h == nullptr || h == INVALID_HANDLE_VALUE) return 0;
        DWORD got = 0;
        if (!::ReadFile(h, dst, static_cast<DWORD>(n), &got, nullptr)) {
            const DWORD e = ::GetLastError();
            if (e == ERROR_BROKEN_PIPE || e == ERROR_HANDLE_EOF) return 0;
            ThrowWin32(ExitCode::Io, L"read from stdin failed", e);
        }
        return static_cast<size_t>(got);
    }
};

class StdoutSink final : public ByteSink {
public:
    void write(const char* p, size_t n) override {
        if (n == 0) return;
        HANDLE h = ::GetStdHandle(STD_OUTPUT_HANDLE);
        if (h == nullptr || h == INVALID_HANDLE_VALUE) {
            ThrowWin32(ExitCode::Io, L"no stdout handle", ::GetLastError());
        }
        size_t off = 0;
        while (off < n) {
            const DWORD chunk = static_cast<DWORD>(n - off > 0x40000000u ? 0x40000000u : n - off);
            DWORD wrote = 0;
            if (!::WriteFile(h, p + off, chunk, &wrote, nullptr) || wrote == 0) {
                ThrowWin32(ExitCode::Io, L"write to stdout failed", ::GetLastError());
            }
            off += wrote;
        }
    }
    // 绝不调用 FlushFileBuffers：stdout 往往是管道，而管道上的 FlushFileBuffers
    // 会阻塞到对端把缓冲区读空为止。调用方若先 WaitForExit 再读 stdout，就会永久死锁。
    // 这里每次写入都用 WriteFile 直达内核，本就没有需要刷出的用户态缓冲。
    void flush() override {}
};

}  // namespace

std::unique_ptr<ByteSink> OpenStdoutSink() { return std::make_unique<StdoutSink>(); }

FileProbe ProbeFile(const std::wstring& path) {
    FileProbe out;
    const std::wstring full = ToLongPath(path);
    HANDLE h = ::CreateFileW(full.c_str(), GENERIC_READ,
                             FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                             OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return out;
    out.exists = true;
    LARGE_INTEGER size;
    size.QuadPart = 0;
    if (!::GetFileSizeEx(h, &size)) {
        ::CloseHandle(h);
        return out;
    }
    out.empty = (size.QuadPart == 0);
    if (!out.empty) {
        // 探测文件头是否为 UTF-8 BOM（append 无法改头，需要据此判定策略可行性）
        unsigned char head[3] = {0, 0, 0};
        DWORD headGot = 0;
        if (::ReadFile(h, head, 3, &headGot, nullptr) && headGot == 3) {
            out.starts_with_bom = (head[0] == 0xEF && head[1] == 0xBB && head[2] == 0xBF);
        }
        LARGE_INTEGER pos;
        pos.QuadPart = -1;
        if (::SetFilePointerEx(h, pos, nullptr, FILE_END)) {
            char last = 0;
            DWORD got = 0;
            if (::ReadFile(h, &last, 1, &got, nullptr) && got == 1) {
                out.ends_with_lf = (static_cast<unsigned char>(last) == 0x0Au);
            }
        }
    }
    ::CloseHandle(h);
    return out;
}

std::unique_ptr<ByteSource> OpenFileSource(const std::wstring& path) {
    return std::make_unique<FileSource>(path);
}

std::unique_ptr<ByteSource> OpenStdinSource() { return std::make_unique<StdinSource>(); }

FileByteSink::FileByteSink(const std::wstring& path, SinkMode mode) : path_(path) {
    const std::wstring full = ToLongPath(path);
    const DWORD disp = (mode == SinkMode::Truncate) ? CREATE_ALWAYS : OPEN_ALWAYS;
    HANDLE h = ::CreateFileW(full.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, disp,
                             FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        ThrowWin32(ExitCode::Io, L"cannot open for write '" + path + L"'", ::GetLastError());
    }
    if (mode == SinkMode::Append) {
        LARGE_INTEGER zero;
        zero.QuadPart = 0;
        if (!::SetFilePointerEx(h, zero, nullptr, FILE_END)) {
            const DWORD e = ::GetLastError();
            ::CloseHandle(h);
            ThrowWin32(ExitCode::Io, L"cannot seek to end of '" + path + L"'", e);
        }
    }
    handle_ = h;
}

FileByteSink::~FileByteSink() {
    if (handle_ != nullptr) {
        ::CloseHandle(static_cast<HANDLE>(handle_));
        handle_ = nullptr;
    }
}

void FileByteSink::write(const char* p, size_t n) {
    if (n == 0) return;
    HANDLE h = static_cast<HANDLE>(handle_);
    size_t off = 0;
    while (off < n) {
        const DWORD chunk = static_cast<DWORD>(n - off > 0x40000000u ? 0x40000000u : n - off);
        DWORD wrote = 0;
        if (!::WriteFile(h, p + off, chunk, &wrote, nullptr) || wrote == 0) {
            ThrowWin32(ExitCode::Io, L"write failed to '" + path_ + L"'", ::GetLastError());
        }
        off += wrote;
    }
}

void FileByteSink::flush() {
    if (handle_ == nullptr) return;
    if (!::FlushFileBuffers(static_cast<HANDLE>(handle_))) {
        ThrowWin32(ExitCode::Io, L"flush failed on '" + path_ + L"'", ::GetLastError());
    }
}

}  // namespace tf
