#include "json.h"
#include <windows.h>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

// ---------------------------------------------------------------------------
// Strings
// ---------------------------------------------------------------------------
std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n > 0 ? n : 0, '\0');
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), &s[0], n, nullptr, nullptr);
    return s;
}

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n > 0 ? n : 0, L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n);
    return w;
}

// Length of the valid UTF-8 sequence starting at p (2..4), or 0 if it isn't one.
static int Utf8SeqLen(const unsigned char* p, size_t left) {
    unsigned char c = p[0];
    auto cont = [&](size_t i) { return i < left && (p[i] & 0xC0) == 0x80; };
    if (c >= 0xC2 && c <= 0xDF) return cont(1) ? 2 : 0;
    if (c == 0xE0) return left > 2 && p[1] >= 0xA0 && p[1] <= 0xBF && cont(2) ? 3 : 0;
    if ((c >= 0xE1 && c <= 0xEC) || c == 0xEE || c == 0xEF) return cont(1) && cont(2) ? 3 : 0;
    if (c == 0xED) return left > 2 && p[1] >= 0x80 && p[1] <= 0x9F && cont(2) ? 3 : 0;   // no surrogates
    if (c == 0xF0) return left > 3 && p[1] >= 0x90 && p[1] <= 0xBF && cont(2) && cont(3) ? 4 : 0;
    if (c >= 0xF1 && c <= 0xF3) return cont(1) && cont(2) && cont(3) ? 4 : 0;
    if (c == 0xF4) return left > 3 && p[1] >= 0x80 && p[1] <= 0x8F && cont(2) && cont(3) ? 4 : 0;
    return 0;
}

std::string JsonEscape(const std::string& in) {
    std::string o;
    o.reserve(in.size() + 2);
    o += '"';
    const unsigned char* p = (const unsigned char*)in.data();
    size_t n = in.size();
    for (size_t i = 0; i < n;) {
        unsigned char c = p[i];
        if (c < 0x80) {
            switch (c) {
            case '"': o += "\\\""; break;
            case '\\': o += "\\\\"; break;
            case '\b': o += "\\b"; break;
            case '\f': o += "\\f"; break;
            case '\n': o += "\\n"; break;
            case '\r': o += "\\r"; break;
            case '\t': o += "\\t"; break;
            default:
                if (c < 0x20 || c == 0x7F) { char b[8]; snprintf(b, sizeof(b), "\\u%04x", c); o += b; }
                else o += (char)c;
            }
            ++i;
            continue;
        }
        int len = Utf8SeqLen(p + i, n - i);
        if (len) { o.append((const char*)p + i, len); i += len; continue; }
        // Not UTF-8: take the byte as Latin-1 (U+0080..U+00FF) and encode that.
        o += (char)(0xC0 | (c >> 6));
        o += (char)(0x80 | (c & 0x3F));
        ++i;
    }
    o += '"';
    return o;
}

// ---------------------------------------------------------------------------
// Writer
// ---------------------------------------------------------------------------
void JsonWriter::Sep(const char* key) {
    if (!first_.empty()) {
        if (!first_.back()) s_ += ',';
        first_.back() = false;
    }
    if (key) { s_ += JsonEscape(key); s_ += ':'; }
}
JsonWriter& JsonWriter::Begin(const char* key) { Sep(key); s_ += '{'; first_.push_back(true); return *this; }
JsonWriter& JsonWriter::End() { s_ += '}'; if (!first_.empty()) first_.pop_back(); return *this; }
JsonWriter& JsonWriter::BeginArr(const char* key) { Sep(key); s_ += '['; first_.push_back(true); return *this; }
JsonWriter& JsonWriter::EndArr() { s_ += ']'; if (!first_.empty()) first_.pop_back(); return *this; }
JsonWriter& JsonWriter::Str(const char* key, const std::string& v) { Sep(key); s_ += JsonEscape(v); return *this; }
JsonWriter& JsonWriter::Num(const char* key, double v) {
    Sep(key);
    if (!std::isfinite(v)) v = 0;
    char b[32];
    snprintf(b, sizeof(b), "%.6g", v);
    s_ += b;
    return *this;
}
JsonWriter& JsonWriter::Int(const char* key, long long v) { Sep(key); s_ += std::to_string(v); return *this; }
JsonWriter& JsonWriter::Bool(const char* key, bool v) { Sep(key); s_ += v ? "true" : "false"; return *this; }

// ---------------------------------------------------------------------------
// Parser (flat objects only)
// ---------------------------------------------------------------------------
namespace {
struct Cur {
    const char* p; const char* e;
    void Ws() { while (p < e && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) ++p; }
    bool Eat(char c) { if (p < e && *p == c) { ++p; return true; } return false; }
};

void PutUtf8(std::string& o, unsigned cp) {
    if (cp < 0x80) o += (char)cp;
    else if (cp < 0x800) { o += (char)(0xC0 | (cp >> 6)); o += (char)(0x80 | (cp & 0x3F)); }
    else if (cp < 0x10000) { o += (char)(0xE0 | (cp >> 12)); o += (char)(0x80 | ((cp >> 6) & 0x3F)); o += (char)(0x80 | (cp & 0x3F)); }
    else { o += (char)(0xF0 | (cp >> 18)); o += (char)(0x80 | ((cp >> 12) & 0x3F)); o += (char)(0x80 | ((cp >> 6) & 0x3F)); o += (char)(0x80 | (cp & 0x3F)); }
}

bool Hex4(Cur& c, unsigned& v) {
    if (c.e - c.p < 4) return false;
    v = 0;
    for (int i = 0; i < 4; ++i) {
        char h = *c.p++;
        v <<= 4;
        if (h >= '0' && h <= '9') v |= h - '0';
        else if (h >= 'a' && h <= 'f') v |= h - 'a' + 10;
        else if (h >= 'A' && h <= 'F') v |= h - 'A' + 10;
        else return false;
    }
    return true;
}

bool ParseString(Cur& c, std::string& out) {
    if (!c.Eat('"')) return false;
    out.clear();
    while (c.p < c.e) {
        unsigned char ch = (unsigned char)*c.p++;
        if (ch == '"') return true;
        if (ch < 0x20) return false;
        if (ch != '\\') { out += (char)ch; continue; }
        if (c.p >= c.e) return false;
        char esc = *c.p++;
        switch (esc) {
        case '"': out += '"'; break;
        case '\\': out += '\\'; break;
        case '/': out += '/'; break;
        case 'b': out += '\b'; break;
        case 'f': out += '\f'; break;
        case 'n': out += '\n'; break;
        case 'r': out += '\r'; break;
        case 't': out += '\t'; break;
        case 'u': {
            unsigned cp;
            if (!Hex4(c, cp)) return false;
            if (cp >= 0xD800 && cp <= 0xDBFF) {
                unsigned lo;
                if (!c.Eat('\\') || !c.Eat('u') || !Hex4(c, lo) || lo < 0xDC00 || lo > 0xDFFF) return false;
                cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
            } else if (cp >= 0xDC00 && cp <= 0xDFFF) return false;
            PutUtf8(out, cp);
            break;
        }
        default: return false;
        }
    }
    return false;
}

bool ParseNumber(Cur& c, double& v) {
    const char* s = c.p;
    c.Eat('-');
    auto digit = [&] { return c.p < c.e && *c.p >= '0' && *c.p <= '9'; };
    if (c.Eat('0')) {}
    else if (digit()) { while (digit()) ++c.p; }
    else return false;
    if (c.Eat('.')) { if (!digit()) return false; while (digit()) ++c.p; }
    if (c.p < c.e && (*c.p == 'e' || *c.p == 'E')) {
        ++c.p;
        if (!c.Eat('+')) c.Eat('-');
        if (!digit()) return false;
        while (digit()) ++c.p;
    }
    std::string t(s, c.p);
    v = strtod(t.c_str(), nullptr);
    return std::isfinite(v);
}

bool Lit(Cur& c, const char* w) {
    size_t n = strlen(w);
    if ((size_t)(c.e - c.p) < n || memcmp(c.p, w, n) != 0) return false;
    c.p += n;
    return true;
}
} // namespace

bool ParseFlatObject(const std::string& line, JsonObject& out) {
    out.clear();
    Cur c{ line.data(), line.data() + line.size() };
    if (c.e - c.p >= 3 && (unsigned char)c.p[0] == 0xEF && (unsigned char)c.p[1] == 0xBB && (unsigned char)c.p[2] == 0xBF) c.p += 3;
    c.Ws();
    if (!c.Eat('{')) return false;
    c.Ws();
    if (!c.Eat('}')) {
        for (;;) {
            c.Ws();
            std::string key;
            if (!ParseString(c, key)) return false;
            c.Ws();
            if (!c.Eat(':')) return false;
            c.Ws();
            JsonValue v;
            if (c.p >= c.e) return false;
            if (*c.p == '"') { v.type = JsonValue::Str; if (!ParseString(c, v.s)) return false; }
            else if (Lit(c, "true")) { v.type = JsonValue::Bool; v.b = true; }
            else if (Lit(c, "false")) { v.type = JsonValue::Bool; v.b = false; }
            else if (Lit(c, "null")) { v.type = JsonValue::Null; }
            else { v.type = JsonValue::Num; if (!ParseNumber(c, v.n)) return false; }   // also rejects { and [
            out[key] = v;
            c.Ws();
            if (c.Eat(',')) continue;
            if (c.Eat('}')) break;
            return false;
        }
    }
    c.Ws();
    return c.p == c.e;
}
