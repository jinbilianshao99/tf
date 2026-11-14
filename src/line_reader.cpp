#include "line_reader.h"

#include <cstring>
#include <vector>

#include "errors.h"

namespace tf {
namespace {
constexpr size_t kReadChunk = 64 * 1024;
constexpr size_t kMaxRawAllowed = 512ull * 1024 * 1024;  // 硬上界，防失控分配
}  // namespace

struct LineStream::Impl {
    std::unique_ptr<ByteSource> src;
    Encoding enc;
    size_t max_line;

    std::vector<char> buf;   // 读取缓冲
    size_t buf_lo = 0;       // 未消费起点
    size_t buf_hi = 0;       // 有效末尾
    bool eof = false;

    std::vector<char> acc;   // 当前行累积（跨缓冲拼接）
    std::string decoded;     // 解码结果，供 LineView 指向

    uint64_t lineno = 0;
    uint64_t bytes_read = 0;
    bool bom_checked = false;
    bool has_bom = false;
    Eol dominant = Eol::None;
    bool dominant_set = false;

    // 保证 buf 至少还有 1 字节可读；返回 false 表示无更多数据
    bool fill() {
        if (buf_lo < buf_hi) return true;
        if (eof) return false;
        if (buf.size() < kReadChunk) buf.resize(kReadChunk);
        const size_t got = src->read(buf.data(), buf.size());
        bytes_read += got;
        buf_lo = 0;
        buf_hi = got;
        if (got == 0) {
            eof = true;
            return false;
        }
        return true;
    }

    void checkBom() {
        if (bom_checked) return;
        bom_checked = true;
        // 只在文件真正开始时判定
        if (!fill()) return;
        if (buf_hi - buf_lo >= kUtf8BomLen &&
            std::memcmp(buf.data() + buf_lo, kUtf8Bom, kUtf8BomLen) == 0) {
            has_bom = true;
            buf_lo += kUtf8BomLen;
        } else if (buf_hi - buf_lo < kUtf8BomLen) {
            // 数据不足以判定，且已 EOF：不可能有 BOM
            return;
        } else {
            return;
        }
    }
};

LineStream::LineStream(std::unique_ptr<ByteSource> src, Encoding enc, size_t max_line)
    : p_(new Impl()) {
    p_->src = std::move(src);
    p_->enc = enc;
    p_->max_line = max_line;
}

LineStream::~LineStream() = default;

bool LineStream::next(LineView& out) {
    Impl& s = *p_;
    s.checkBom();

    s.acc.clear();
    bool saw_lf = false;

    for (;;) {
        if (!s.fill()) break;
        const char* base = s.buf.data() + s.buf_lo;
        const size_t avail = s.buf_hi - s.buf_lo;
        const void* hit = std::memchr(base, '\n', avail);
        if (hit != nullptr) {
            const size_t upto = static_cast<size_t>(static_cast<const char*>(hit) - base);
            s.acc.insert(s.acc.end(), base, base + upto);
            s.buf_lo += upto + 1;
            saw_lf = true;
            break;
        }
        s.acc.insert(s.acc.end(), base, base + avail);
        s.buf_lo = s.buf_hi;
        if (s.acc.size() > s.max_line) {
            throw TfError(ExitCode::Encoding,
                          "line " + std::to_string(s.lineno + 1) + " exceeds --max-line (" +
                              std::to_string(s.max_line) + " bytes)");
        }
    }

    if (!saw_lf && s.acc.empty()) {
        // 无数据：EOF
        return false;
    }

    if (s.acc.size() > s.max_line) {
        throw TfError(ExitCode::Encoding,
                      "line " + std::to_string(s.lineno + 1) + " exceeds --max-line (" +
                          std::to_string(s.max_line) + " bytes)");
    }
    if (s.acc.size() > kMaxRawAllowed) {
        throw TfError(ExitCode::Encoding, "line too large");
    }

    Eol eol = Eol::None;
    std::string_view raw;
    if (saw_lf) {
        if (!s.acc.empty() && s.acc.back() == '\r') {
            s.acc.pop_back();
            eol = Eol::CrLf;
        } else {
            eol = Eol::Lf;
        }
        if (!s.dominant_set) {
            s.dominant = eol;
            s.dominant_set = true;
        }
    }
    raw = std::string_view(s.acc.data(), s.acc.size());

    size_t bad = 0;
    if (!DecodeToUtf8(raw, s.enc, s.decoded, bad)) {
        throw TfError(ExitCode::Encoding,
                      "invalid " + std::string(s.enc == Encoding::Utf8 ? "UTF-8" : "GBK") +
                          " byte sequence at line " + std::to_string(s.lineno + 1) +
                          ", byte offset " + std::to_string(bad));
    }

    ++s.lineno;
    out.utf8 = std::string_view(s.decoded.data(), s.decoded.size());
    out.eol = eol;
    out.lineno = s.lineno;
    return true;
}

bool LineStream::hasBom() const { return p_->has_bom; }

Eol LineStream::dominantEol() const {
    return p_->dominant_set ? p_->dominant : Eol::CrLf;
}

uint64_t LineStream::bytesRead() const { return p_->bytes_read; }

uint64_t LineStream::linesRead() const { return p_->lineno; }

}  // namespace tf
