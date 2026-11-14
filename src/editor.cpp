#include "editor.h"

#include <windows.h>

#include <memory>
#include <string>

#include "atomic_win.h"
#include "byteio.h"
#include "win_path.h"
#include "errors.h"
#include "fs_win.h"
#include "lock_win.h"
#include "line_reader.h"
#include "line_writer.h"
#include "source.h"

namespace tf {
namespace {

void Out(const std::string& s) {
    HANDLE h = ::GetStdHandle(STD_OUTPUT_HANDLE);
    if (h == nullptr || h == INVALID_HANDLE_VALUE || s.empty()) return;
    DWORD wrote = 0;
    ::WriteFile(h, s.data(), static_cast<DWORD>(s.size()), &wrote, nullptr);
}

// 成功时的结果行：让调用方（模型 / 脚本）能确认「哪个文件、变成什么样」。
// 格式：OK <verb> <path> lines=<n> bytes=<n> [extra]
// 失败时由 TfError 走 stderr，退出码非 0。
void ReportOk(const char* verb, const std::wstring& path, const EditStats& st,
              const std::string& extra = std::string()) {
    std::string line = "OK ";
    line += verb;
    line += " ";
    line += detail::NarrowFromWide(path);
    line += " lines=";
    line += std::to_string(st.lines_out);
    line += " bytes=";
    line += std::to_string(st.bytes_out);
    if (!extra.empty()) {
        line += " ";
        line += extra;
    }
    line += "\n";
    Out(line);
}

[[noreturn]] void ThrowRange(int64_t spec) {
    throw TfError(ExitCode::OutOfRange, "line number out of range: " + std::to_string(spec));
}

// 正行号原样返回；负行号从末尾数；0 非法（返回 0）。
int64_t ResolveLine(int64_t spec, uint64_t total) {
    if (spec > 0) return spec;
    if (spec < 0) {
        const uint64_t from_end = static_cast<uint64_t>(-spec);
        if (from_end > total) return 0;
        return static_cast<int64_t>(total - from_end + 1);
    }
    return 0;
}

uint64_t CountLines(const std::wstring& target, const Options& o) {
    LineStream reader(OpenFileSource(target), o.enc, o.max_line);
    LineView v;
    uint64_t n = 0;
    while (reader.next(v)) n = v.lineno;
    return n;
}

// 探测文件的行尾风格（首个带行尾的行）；空文件或无行尾信息时用 CRLF。
Eol ProbeEol(const std::wstring& target, const Options& o) {
    if (o.eol == EolPolicy::CrLf) return Eol::CrLf;
    if (o.eol == EolPolicy::Lf) return Eol::Lf;
    if (!PathExists(target)) return Eol::CrLf;
    LineStream probe(OpenFileSource(target), o.enc, o.max_line);
    LineView v;
    while (probe.next(v)) {
        if (v.eol != Eol::None) return v.eol;
    }
    return Eol::CrLf;
}

// append 的回滚守卫：append 是就地写 EOF，中途失败（内容源编码错误、磁盘满）
// 会留下半截数据。记录原始长度，异常时截断回去；成功时 release。
class AppendRollback {
public:
    AppendRollback(std::wstring path, uint64_t original_size, bool enabled)
        : path_(std::move(path)), size_(original_size), enabled_(enabled) {}
    ~AppendRollback() {
        if (!enabled_ || released_) return;
        HANDLE h = ::CreateFileW(ToLongPath(path_).c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                                 FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) return;
        LARGE_INTEGER pos;
        pos.QuadPart = static_cast<LONGLONG>(size_);
        if (::SetFilePointerEx(h, pos, nullptr, FILE_BEGIN)) {
            ::SetEndOfFile(h);
        }
        ::CloseHandle(h);
    }
    AppendRollback(const AppendRollback&) = delete;
    AppendRollback& operator=(const AppendRollback&) = delete;
    void release() { released_ = true; }

private:
    std::wstring path_;
    uint64_t size_;
    bool enabled_;
    bool released_ = false;
};

// tmp 文件的 RAII 守卫：任何中途失败（编码错误、-t 含换行、磁盘满）都不得留下残留。
class TempGuard {
public:
    explicit TempGuard(std::wstring path) : path_(std::move(path)) {}
    ~TempGuard() {
        if (!released_ && !path_.empty()) {
            ::DeleteFileW(ToLongPath(path_).c_str());
        }
    }
    TempGuard(const TempGuard&) = delete;
    TempGuard& operator=(const TempGuard&) = delete;
    void release() { released_ = true; }

private:
    std::wstring path_;
    bool released_ = false;
};

// 所有重写类命令共用的骨架：锁 -> 建 tmp -> 流式遍历并按 plan 改写 -> 原子替换。
struct RewritePlan {
    int64_t target = 0;  // 绝对行号，1 起始
    int64_t span = 1;    // 被替换/删除的行数；insert 时只作为插入点
    bool is_insert = false;
};

EditStats RewriteFile(const Options& o, const RewritePlan& plan, ContentSource& content,
                       uint64_t total, bool ends_with_lf) {
    const std::wstring target = AbsolutePath(o.path);
    FileLock lock(target, o.lock_timeout_ms);
    CleanupStaleTemps(target);

    const Eol master = ProbeEol(target, o);
    const std::wstring tmp = TempSiblingPath(target);
    TempGuard tmp_guard(tmp);
    EditStats st;

    // 被替换区间的末行就是文件末行，且原文件末尾没有换行 ->
    // 替换内容的最后一行也必须不带行尾，否则会凭空多出一个换行（T-15）。
    const bool replaced_span_reaches_eof =
        !plan.is_insert && plan.target + plan.span - 1 == static_cast<int64_t>(total);
    const Eol content_last_eol =
        (replaced_span_reaches_eof && !ends_with_lf) ? Eol::None : master;
    // 插入点落在文件末尾之后，且原末行没有换行 -> 先补一个行尾，否则会与末行粘连（T-14 的 insert 等价物）。
    const bool insert_needs_fixup =
        plan.is_insert && plan.target > static_cast<int64_t>(total) && !ends_with_lf && total > 0;

    {
        LineStream reader(OpenFileSource(target), o.enc, o.max_line);
        std::unique_ptr<ByteSink> sink =
            o.dry_run ? std::unique_ptr<ByteSink>(new NullByteSink())
                      : std::unique_ptr<ByteSink>(new FileByteSink(tmp, SinkMode::Truncate));
        LineWriter writer(std::move(sink), o.enc, o.eol, o.bom,
                          [&reader] { return reader.hasBom(); }, o.flush_every);

        bool content_done = false;
        // 保留最后一行不立即写出，以便沿用调用点决定的末尾行尾。
        auto emit_content = [&](Eol last_eol) {
            if (content_done) return;
            content_done = true;
            LineView cv;
            if (!content.next(cv)) return;
            std::string pending(cv.utf8);
            while (content.next(cv)) {
                writer.writeLine(pending, master);
                pending.assign(cv.utf8);
            }
            writer.writeLine(pending, last_eol);
        };

        LineView line;
        while (reader.next(line)) {
            ++st.lines_in;
            const int64_t ln = static_cast<int64_t>(line.lineno);

            if (plan.target == ln) {
                if (plan.is_insert) {
                    emit_content(master);  // 插在本行之前
                } else {
                    emit_content(content_last_eol);  // 用 N 行替换本行（N=0 即删除）
                    continue;                       // 本行不出原样
                }
            } else if (!plan.is_insert && ln > plan.target &&
                       ln <= plan.target + plan.span - 1) {
                continue;  // 删除区间的其余行
            }
            writer.writeLine(line.utf8, line.eol);
        }

        // insert 落在文件末尾之后（-n = count+1，或空文件上的 -n 1）
        if (plan.is_insert && !content_done &&
            plan.target > static_cast<int64_t>(st.lines_in)) {
            if (insert_needs_fixup) writer.writeEol(master);
            emit_content(master);
        }

        writer.finish();
        st.lines_out = writer.linesWritten();
        st.bytes_out = writer.bytesWritten();
    }

    if (o.dry_run) {
        ReportOk("dry-run", target, st, "no changes written");
        return st;
    }

    if (o.backup) BackupFile(target, o.backup_suffix);
    AtomicReplace(target, tmp);
    tmp_guard.release();
    return st;
}

}  // namespace

EditStats RunMkdir(const Options& o) {
    const bool created = MakeDirs(o.path, o.parents);
    EditStats st;
    ReportOk("mkdir", AbsolutePath(o.path), st, created ? "created=1" : "created=0 (already exists)");
    return st;
}

EditStats RunCreate(const Options& o) {
    const bool created = CreateEmptyFile(o.path, o.parents);
    EditStats st;
    ReportOk("create", AbsolutePath(o.path), st, created ? "created=1" : "created=0 (already exists)");
    return st;
}

EditStats RunCount(const Options& o) {
    const std::wstring target = AbsolutePath(o.path);
    const uint64_t n = CountLines(target, o);
    EditStats st;
    st.lines_in = n;
    st.lines_out = n;
    Out(std::to_string(n) + "\n");
    return st;
}

EditStats RunRead(const Options& o) {
    const std::wstring target = AbsolutePath(o.path);
    EditStats st;

    int64_t start = o.has_line ? o.line : 1;
    if (start == 0) ThrowRange(o.line);
    if (start < 0) {
        const uint64_t total = CountLines(target, o);
        start = ResolveLine(o.line, total);
        if (start == 0) ThrowRange(o.line);
    }
    const int64_t end = start + o.count - 1;

    LineStream reader(OpenFileSource(target), o.enc, o.max_line);
    LineWriter writer(OpenStdoutSink(), Encoding::Utf8, EolPolicy::Keep, BomPolicy::Strip,
                      [] { return false; }, 0);
    LineView line;
    bool any = false;
    while (reader.next(line)) {
        ++st.lines_in;
        const int64_t ln = static_cast<int64_t>(line.lineno);
        if (ln < start) continue;
        if (ln > end) break;
        writer.writeLine(line.utf8, line.eol);
        ++st.lines_out;
        any = true;
    }
    writer.finish();
    if (!any && o.strict) ThrowRange(start);
    return st;
}

EditStats RunStat(const Options& o) {
    const std::wstring target = AbsolutePath(o.path);
    const FileProbe fp = ProbeFile(target);
    if (!fp.exists) {
        throw TfError(ExitCode::NotFound, "file does not exist: " + detail::NarrowFromWide(target));
    }
    const uint64_t total = CountLines(target, o);
    // 字节数直接取文件长度（比 lines/bytes 累加更准）
    uint64_t bytes = 0;
    {
        HANDLE h = ::CreateFileW(ToLongPath(target).c_str(), GENERIC_READ,
                                 FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                 OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            LARGE_INTEGER sz;
            sz.QuadPart = 0;
            if (::GetFileSizeEx(h, &sz)) bytes = static_cast<uint64_t>(sz.QuadPart);
            ::CloseHandle(h);
        }
    }
    EditStats st;
    st.lines_out = total;
    st.bytes_out = bytes;
    std::string extra = "bom=";
    extra += fp.starts_with_bom ? "1" : "0";
    extra += " encoding=";
    extra += (o.enc == Encoding::Gbk) ? "gbk" : "utf8";
    extra += " empty=";
    extra += fp.empty ? "1" : "0";
    ReportOk("stat", target, st, extra);
    return st;
}

EditStats RunAppend(const Options& o) {
    const std::wstring target = AbsolutePath(o.path);
    const bool exists = PathExists(target);
    // 写入场景的默认期望：目标不存在就建。
    // （旧行为要求先 create，对脚本/模型多一步往返）。
    // --strict-nofile 保留严格模式；--parents 仍然控制是否建中间层。

    // 定路缩 bug：锁文件写在目标目录里，目录不存在时必须先建目录，
    // 否则 FileLock 会以 ERROR_PATH_NOT_FOUND 失败。
    if (!exists && o.parents) {
        const std::wstring parent = ParentDir(target);
        if (parent != L".") MakeDirs(parent, true);
    }

    FileLock lock(target, o.lock_timeout_ms);
    CleanupStaleTemps(target);

    if (!exists) {
        // 父目录已按 --parents 处理过；这里只管建文件本身。
        CreateEmptyFile(target, true);
    }

    const Eol master = ProbeEol(target, o);
    const FileProbe fp = ProbeFile(target);
    const bool needs_eol_fixup = fp.exists && !fp.empty && !fp.ends_with_lf;
    const bool is_empty = !fp.exists || fp.empty;

    // append 是就地写 EOF，改不了文件头：
    //   - 非空文件 + --bom add  -> BOM 只能落在中段，必须拒绝而不是写坏文件
    //   - 非空文件 + --bom strip -> 无法移除已有 BOM，同样拒绝
    if (!is_empty) {
        if (o.bom == BomPolicy::Add && !fp.starts_with_bom) {
            throw TfError(ExitCode::Usage,
                          "append cannot add a BOM to a non-empty file (it writes at EOF); "
                          "use 'tf replace' or rewrite the file instead");
        }
        if (o.bom == BomPolicy::Strip && fp.starts_with_bom) {
            throw TfError(ExitCode::Usage,
                          "append cannot strip the BOM of a non-empty file (it writes at EOF); "
                          "use 'tf replace' or rewrite the file instead");
        }
    }

    std::unique_ptr<ContentSource> content =
        MakeContentSource(o.text, o.from, o.enc, o.max_line);

    // 原始长度：失败时截断回滚，保证「出错不留半截数据」
    const uint64_t original_size = [&]() -> uint64_t {
        HANDLE h = ::CreateFileW(ToLongPath(target).c_str(), GENERIC_READ,
                                 FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                 OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) return 0;
        LARGE_INTEGER sz;
        sz.QuadPart = 0;
        ::GetFileSizeEx(h, &sz);
        ::CloseHandle(h);
        return static_cast<uint64_t>(sz.QuadPart);
    }();
    AppendRollback rollback(target, original_size, !o.dry_run);

    EditStats st;
    std::unique_ptr<ByteSink> sink =
        o.dry_run ? std::unique_ptr<ByteSink>(new NullByteSink())
                  : std::unique_ptr<ByteSink>(new FileByteSink(target, SinkMode::Append));
    // 非空文件的 BOM（若有）已经在文件头里，追加点绝不能再写一枚；
    // 只有空文件才由 --bom add 产生 BOM。source_has_bom 恒为 false。
    const BomPolicy append_bom = is_empty ? o.bom : BomPolicy::Strip;
    LineWriter writer(std::move(sink), o.enc, o.eol, append_bom, [] { return false; },
                      o.flush_every);

    LineView cv;
    bool first = true;
    while (content->next(cv)) {
        if (first && needs_eol_fixup) {
            // 原末行没有换行，先补一个行尾，否则新行会与它粘连
            writer.writeEol(master);
        }
        writer.writeLine(cv.utf8, master);
        first = false;
    }
    writer.finish();
    rollback.release();
    st.lines_out = writer.linesWritten();
    st.bytes_out = writer.bytesWritten();
    ReportOk("append", target, st);
    return st;
}

EditStats RunInsert(const Options& o) {
    const std::wstring target = AbsolutePath(o.path);
    if (!PathExists(target)) {
        throw TfError(ExitCode::NotFound, "file does not exist: " + detail::NarrowFromWide(target));
    }
    const uint64_t total = CountLines(target, o);
    int64_t resolved = 0;
    if (o.line < 0) {
        resolved = ResolveLine(o.line, total);
        if (resolved == 0) ThrowRange(o.line);
    } else {
        resolved = o.line;
        if (resolved == 0) ThrowRange(o.line);
        if (static_cast<uint64_t>(resolved) > total + 1) ThrowRange(o.line);
    }

    RewritePlan plan;
    plan.target = resolved;
    plan.is_insert = true;
    std::unique_ptr<ContentSource> content =
        MakeContentSource(o.text, o.from, o.enc, o.max_line);
    const FileProbe fp = ProbeFile(target);
    EditStats st = RewriteFile(o, plan, *content, total, fp.ends_with_lf);
    if (!o.dry_run) ReportOk("insert", AbsolutePath(target), st);
    return st;
}

EditStats RunReplace(const Options& o) {
    const std::wstring target = AbsolutePath(o.path);
    if (!PathExists(target)) {
        throw TfError(ExitCode::NotFound, "file does not exist: " + detail::NarrowFromWide(target));
    }
    const uint64_t total = CountLines(target, o);
    const int64_t resolved = ResolveLine(o.line, total);
    if (resolved == 0 || static_cast<uint64_t>(resolved) > total) ThrowRange(o.line);

    RewritePlan plan;
    plan.target = resolved;
    plan.span = 1;
    std::unique_ptr<ContentSource> content =
        MakeContentSource(o.text, o.from, o.enc, o.max_line);
    const FileProbe fp = ProbeFile(target);
    EditStats st = RewriteFile(o, plan, *content, total, fp.ends_with_lf);
    if (!o.dry_run) ReportOk("replace", AbsolutePath(target), st);
    return st;
}

EditStats RunDelete(const Options& o) {
    const std::wstring target = AbsolutePath(o.path);
    if (!PathExists(target)) {
        throw TfError(ExitCode::NotFound, "file does not exist: " + detail::NarrowFromWide(target));
    }
    const uint64_t total = CountLines(target, o);
    const int64_t resolved = ResolveLine(o.line, total);
    if (resolved == 0) ThrowRange(o.line);
    if (static_cast<uint64_t>(resolved) > total) {
        if (o.strict) ThrowRange(o.line);
        return {};
    }

    int64_t span = o.count;
    if (static_cast<uint64_t>(resolved + span - 1) > total) {
        if (o.strict) ThrowRange(o.line);
        span = static_cast<int64_t>(total) - resolved + 1;
    }

    RewritePlan plan;
    plan.target = resolved;
    plan.span = span;
    EmptySource content;
    const FileProbe fp = ProbeFile(target);
    EditStats st = RewriteFile(o, plan, content, total, fp.ends_with_lf);
    if (!o.dry_run) ReportOk("delete", AbsolutePath(target), st);
    return st;
}

EditStats Run(const Options& o) {
    switch (o.verb) {
        case Verb::Mkdir: return RunMkdir(o);
        case Verb::Create: return RunCreate(o);
        case Verb::Count: return RunCount(o);
        case Verb::Read: return RunRead(o);
        case Verb::Stat: return RunStat(o);
        case Verb::Append: return RunAppend(o);
        case Verb::Insert: return RunInsert(o);
        case Verb::Replace: return RunReplace(o);
        case Verb::Delete: return RunDelete(o);
        default: return {};
    }
}

}  // namespace tf
