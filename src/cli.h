#pragma once
#include <cstdint>
#include <optional>
#include <string>

#include "codec.h"
#include "line_reader.h"
#include "line_writer.h"

namespace tf {

enum class Verb { Mkdir, Create, Count, Read, Stat, Append, Insert, Replace, Delete, Help, Version };

struct Options {
    Verb verb = Verb::Help;
    std::wstring path;                  // -f / mkdir 的位置参数
    std::wstring from;                  // --from
    std::optional<std::string> text;    // -t，已转 UTF-8
    bool has_line = false;
    int64_t line = 0;                   // -n，可为负
    int64_t count = 1;                  // -m
    Encoding enc = Encoding::Utf8;
    EolPolicy eol = EolPolicy::Keep;
    BomPolicy bom = BomPolicy::Keep;
    bool parents = false;
    bool dry_run = false;
    bool quiet = false;
    bool verbose = false;
    bool strict = false;
    uint64_t flush_every = 0;
    size_t max_line = 64ull * 1024 * 1024;
    uint32_t lock_timeout_ms = 0;
    bool backup = false;
    std::wstring backup_suffix = L".bak";
};

// 失败抛 TfError(ExitCode::Usage)。
Options ParseArgs(int argc, wchar_t** argv);
void PrintUsage();
void PrintVersion();

}  // namespace tf
