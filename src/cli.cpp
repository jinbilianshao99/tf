#include "cli.h"

#include <windows.h>

#include <cwchar>
#include <string_view>

#include "errors.h"

namespace tf {
namespace {

std::string ToUtf8(std::wstring_view w) { return detail::NarrowFromWide(w); }

[[noreturn]] void Usage(const std::string& why) {
    throw TfError(ExitCode::Usage, why + " (run 'tf --help' for usage)");
}

int64_t ParseInt(const std::wstring& s, const char* opt) {
    if (s.empty()) Usage(std::string("missing value for ") + opt);
    wchar_t* end = nullptr;
    const long long v = std::wcstoll(s.c_str(), &end, 10);
    if (end == nullptr || *end != L'\0') {
        Usage(std::string("invalid integer for ") + opt + ": '" + ToUtf8(s) + "'");
    }
    return static_cast<int64_t>(v);
}

uint64_t ParseU64(const std::wstring& s, const char* opt) {
    const int64_t v = ParseInt(s, opt);
    if (v < 0) Usage(std::string(opt) + " must not be negative");
    return static_cast<uint64_t>(v);
}

// 拆分 "--name=value"
bool SplitEq(const std::wstring& a, std::wstring& name, std::wstring& value) {
    const size_t eq = a.find(L'=');
    if (eq == std::wstring::npos) return false;
    name = a.substr(0, eq);
    value = a.substr(eq + 1);
    return true;
}

Verb ParseVerb(const std::wstring& v) {
    if (v == L"mkdir") return Verb::Mkdir;
    if (v == L"create") return Verb::Create;
    if (v == L"count") return Verb::Count;
    if (v == L"stat") return Verb::Stat;
    if (v == L"read") return Verb::Read;
    if (v == L"append") return Verb::Append;
    if (v == L"insert") return Verb::Insert;
    if (v == L"replace") return Verb::Replace;
    if (v == L"delete") return Verb::Delete;
    if (v == L"--help" || v == L"-h" || v == L"help") return Verb::Help;
    if (v == L"--version" || v == L"version") return Verb::Version;
    Usage("unknown command: '" + ToUtf8(v) + "'");
}

}  // namespace

Options ParseArgs(int argc, wchar_t** argv) {
    Options o;
    if (argc <= 1) {
        o.verb = Verb::Help;
        return o;
    }
    int i = 1;
    o.verb = ParseVerb(argv[i++]);
    if (o.verb == Verb::Help || o.verb == Verb::Version) return o;

    bool verb_seen = false;
    for (; i < argc; ++i) {
        std::wstring a = argv[i];
        if (a.empty()) continue;

        std::wstring name = a;
        std::wstring inline_val;
        bool has_inline = false;
        if (a.size() > 2 && a[0] == L'-' && a[1] == L'-') {
            has_inline = SplitEq(a, name, inline_val);
        }

        auto take = [&](const char* opt) -> std::wstring {
            if (has_inline) return inline_val;
            if (i + 1 >= argc) Usage(std::string("missing value for ") + opt);
            return argv[++i];
        };

        if (name == L"-f" || name == L"--file") {
            o.path = take("--file");
        } else if (name == L"--from") {
            o.from = take("--from");
        } else if (name == L"-t" || name == L"--text") {
            o.text = ToUtf8(take("--text"));
        } else if (name == L"-n" || name == L"--line") {
            o.line = ParseInt(take("--line"), "--line");
            o.has_line = true;
        } else if (name == L"-m" || name == L"--count") {
            o.count = ParseInt(take("--count"), "--count");
        } else if (name == L"--encoding") {
            const std::wstring v = take("--encoding");
            if (v == L"utf8" || v == L"utf-8") o.enc = Encoding::Utf8;
            else if (v == L"gbk" || v == L"936") o.enc = Encoding::Gbk;
            else Usage("--encoding must be utf8 or gbk");
        } else if (name == L"--eol") {
            const std::wstring v = take("--eol");
            if (v == L"keep") o.eol = EolPolicy::Keep;
            else if (v == L"crlf") o.eol = EolPolicy::CrLf;
            else if (v == L"lf") o.eol = EolPolicy::Lf;
            else Usage("--eol must be keep, crlf or lf");
        } else if (name == L"--bom") {
            const std::wstring v = take("--bom");
            if (v == L"keep") o.bom = BomPolicy::Keep;
            else if (v == L"add") o.bom = BomPolicy::Add;
            else if (v == L"strip") o.bom = BomPolicy::Strip;
            else Usage("--bom must be keep, add or strip");
        } else if (name == L"--parents" || name == L"-p") {
            o.parents = true;
        } else if (name == L"--dry-run") {
            o.dry_run = true;
        } else if (name == L"-q" || name == L"--quiet") {
            o.quiet = true;
        } else if (name == L"-v" || name == L"--verbose") {
            o.verbose = true;
        } else if (name == L"--strict") {
            o.strict = true;
        } else if (name == L"--flush-every") {
            o.flush_every = ParseU64(take("--flush-every"), "--flush-every");
        } else if (name == L"--max-line") {
            o.max_line = static_cast<size_t>(ParseU64(take("--max-line"), "--max-line"));
            if (o.max_line == 0) Usage("--max-line must be positive");
        } else if (name == L"--lock-timeout") {
            o.lock_timeout_ms = static_cast<uint32_t>(ParseU64(take("--lock-timeout"), "--lock-timeout"));
        } else if (name == L"--backup" || name == L"-b") {
            o.backup = true;
            if (has_inline && !inline_val.empty()) o.backup_suffix = inline_val;
        } else if (name == L"--help" || name == L"-h") {
            o.verb = Verb::Help;
            return o;
        } else if (name[0] == L'-') {
            Usage("unknown option: '" + ToUtf8(name) + "'");
        } else if (!verb_seen && o.path.empty()) {
            o.path = a;  // mkdir 支持位置参数
            verb_seen = true;
        } else {
            Usage("unexpected argument: '" + ToUtf8(a) + "'");
        }
    }

    // 校验
    if (o.path.empty()) Usage("missing target path (-f/--file)");
    if (o.text.has_value() && !o.from.empty()) Usage("--text and --from are mutually exclusive");
    if (o.text.has_value() &&
        (o.text->find('\n') != std::string::npos || o.text->find('\r') != std::string::npos)) {
        Usage("-t/--text cannot contain a line break; use --from <file> or stdin instead");
    }
    if (o.count < 1) Usage("--count must be >= 1");

    switch (o.verb) {
        case Verb::Mkdir:
        case Verb::Create:
            if (o.has_line) Usage("this command does not take --line");
            break;
        case Verb::Count:
        case Verb::Stat:
            break;
        case Verb::Read:
            if (!o.has_line) o.line = 1;
            break;
        case Verb::Append:
            if (o.has_line) Usage("append does not take --line (it writes at EOF)");
            break;
        case Verb::Insert:
        case Verb::Replace:
            if (!o.has_line) Usage("this command requires --line");
            break;
        case Verb::Delete:
            if (!o.has_line) Usage("delete requires --line");
            if (o.text.has_value() || !o.from.empty()) Usage("delete takes no content source");
            break;
        default:
            break;
    }
    return o;
}

void PrintUsage() {
    static const char* kText =
        "tf - Windows line-oriented text file editor\n"
        "\n"
        "USAGE\n"
        "  tf <command> [options] [content-source]\n"
        "\n"
        "COMMANDS\n"
        "  mkdir   <dir>                  create directory (multi-level, idempotent)\n"
        "  create  -f <file>              create empty file (idempotent)\n"
        "  count   -f <file>              print number of lines\n"
        "  stat    -f <file>              print lines/bytes/bom/encoding on one line\n"
        "  read    -f <file> [-n i] [-m k]\n"
        "                                 print lines i..i+k-1 with original EOL\n"
        "  append  -f <file>              append N lines at EOF (O(1), no rewrite)\n"
        "  insert  -f <file> -n i         insert N lines before line i (i=count+1 -> EOF)\n"
        "  replace -f <file> -n i         replace line i with N lines (N=0 -> delete)\n"
        "  delete  -f <file> -n i [-m k]  delete k lines starting at i\n"
        "\n"
        "CONTENT SOURCE (default: stdin)\n"
        "  (none)          read lines from stdin\n"
        "  -t, --text <s>  one line, no embedded newline\n"
        "  --from <path>   read lines from a file ('-' means stdin)\n"
        "\n"
        "OPTIONS\n"
        "  -f, --file <path>        target file\n"
        "  -n, --line <i>           1-based line number; negative counts from EOF (-1 = last)\n"
        "  -m, --count <k>          number of lines to affect (default 1)\n"
        "      --encoding <enc>     utf8 (default) or gbk\n"
        "      --eol <policy>       keep (default), crlf, lf\n"
        "      --bom <policy>       keep (default), add, strip\n"
        "  -p, --parents            create missing parent directories\n"
        "  -b, --backup[=<suffix>]  copy target to <target><suffix> (default .bak) before rewrite\n"
        "      --dry-run            report only, write nothing\n"
        "      --strict             out-of-range --count is an error instead of being clamped\n"
        "      --flush-every <n>    flush to disk every n lines (0 = at end)\n"
        "      --max-line <bytes>   per-line limit (default 64 MiB)\n"
        "      --lock-timeout <ms>  wait for the sidecar lock (0 = fail immediately)\n"
        "  -q, --quiet              suppress non-error output\n"
        "  -v, --verbose            print line/byte statistics\n"
        "  -h, --help               show this help\n"
        "      --version            show version\n"
        "\n"
        "EXIT CODES\n"
        "  0 ok   1 I/O   2 usage   3 not found   4 locked   5 encoding   6 out of range\n"
        "\n"
        "NOTES\n"
        "  Payload never travels through argv. Feed content via stdin or --from\n"
        "  so the 8191-character limit of cmd.exe / PowerShell never applies.\n";
    HANDLE h = ::GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD wrote = 0;
    if (h != nullptr && h != INVALID_HANDLE_VALUE) {
        ::WriteFile(h, kText, static_cast<DWORD>(std::char_traits<char>::length(kText)), &wrote,
                    nullptr);
    }
}

void PrintVersion() {
    static const char* kText = "tf 1.2.0\n";
    HANDLE h = ::GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD wrote = 0;
    if (h != nullptr && h != INVALID_HANDLE_VALUE) {
        ::WriteFile(h, kText, static_cast<DWORD>(std::char_traits<char>::length(kText)), &wrote,
                    nullptr);
    }
}

}  // namespace tf
