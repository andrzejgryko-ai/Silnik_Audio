// Minimalny parser JSON (tylko do opisu grafu miksera przekazywanego z Pythona). Bez zależności.
#pragma once

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace mydaw {

struct JVal
{
    enum class T { Null, Bool, Num, Str, Arr, Obj };
    T t = T::Null;
    bool b = false;
    double n = 0.0;
    std::string s;
    std::vector<JVal> a;
    std::map<std::string, JVal> o;

    bool isNull() const { return t == T::Null; }
    bool isArr() const { return t == T::Arr; }
    bool isObj() const { return t == T::Obj; }

    const JVal& operator[] (const std::string& key) const
    {
        static const JVal none;
        if (t != T::Obj) return none;
        auto it = o.find (key);
        return it == o.end() ? none : it->second;
    }
    const JVal& at (size_t i) const
    {
        static const JVal none;
        return (t == T::Arr && i < a.size()) ? a[i] : none;
    }
    size_t size() const { return t == T::Arr ? a.size() : (t == T::Obj ? o.size() : 0); }

    double num (double def = 0.0) const
    {
        if (t == T::Num) return n;
        if (t == T::Bool) return b ? 1.0 : 0.0;
        return def;
    }
    int64_t i64 (int64_t def = 0) const { return t == T::Num ? (int64_t) std::llround (n) : (t == T::Bool ? (b ? 1 : 0) : def); }
    bool boolean (bool def = false) const
    {
        if (t == T::Bool) return b;
        if (t == T::Num) return n != 0.0;
        return def;
    }
    std::string str (const std::string& def = {}) const { return t == T::Str ? s : def; }
};

class JsonParser
{
public:
    static JVal parse (const std::string& text)
    {
        JsonParser p (text);
        p.ws();
        JVal v = p.value();
        p.ws();
        if (p.i != p.src.size()) p.fail ("nadmiarowe znaki po końcu JSON");
        return v;
    }

private:
    explicit JsonParser (const std::string& t) : src (t) {}
    const std::string& src;
    size_t i = 0;

    [[noreturn]] void fail (const char* what) const
    {
        throw std::runtime_error (std::string ("JSON: ") + what + " (pozycja " + std::to_string (i) + ")");
    }
    void ws()
    {
        while (i < src.size() && (src[i] == ' ' || src[i] == '\n' || src[i] == '\r' || src[i] == '\t')) ++i;
    }
    char peek() const { return i < src.size() ? src[i] : '\0'; }
    bool match (const char* lit)
    {
        size_t k = 0;
        while (lit[k]) { if (i + k >= src.size() || src[i + k] != lit[k]) return false; ++k; }
        i += k;
        return true;
    }

    JVal value()
    {
        char c = peek();
        if (c == '{') return object();
        if (c == '[') return array();
        if (c == '"') { JVal v; v.t = JVal::T::Str; v.s = string(); return v; }
        if (match ("true")) { JVal v; v.t = JVal::T::Bool; v.b = true; return v; }
        if (match ("false")) { JVal v; v.t = JVal::T::Bool; v.b = false; return v; }
        if (match ("null")) return JVal();
        if (match ("NaN")) { JVal v; v.t = JVal::T::Num; v.n = 0.0; return v; }
        if (match ("Infinity")) { JVal v; v.t = JVal::T::Num; v.n = 1e300; return v; }
        if (c == '-' && i + 1 < src.size() && src[i + 1] == 'I') { i++; match ("Infinity"); JVal v; v.t = JVal::T::Num; v.n = -1e300; return v; }
        if (c == '-' || (c >= '0' && c <= '9')) return number();
        fail ("nieoczekiwany znak");
    }

    JVal number()
    {
        const char* start = src.c_str() + i;
        char* end = nullptr;
        double d = std::strtod (start, &end);
        if (end == start) fail ("zła liczba");
        i += (size_t) (end - start);
        JVal v;
        v.t = JVal::T::Num;
        v.n = d;
        return v;
    }

    static void putUtf8 (std::string& out, uint32_t cp)
    {
        if (cp < 0x80) out += (char) cp;
        else if (cp < 0x800) { out += (char) (0xC0 | (cp >> 6)); out += (char) (0x80 | (cp & 0x3F)); }
        else if (cp < 0x10000) { out += (char) (0xE0 | (cp >> 12)); out += (char) (0x80 | ((cp >> 6) & 0x3F)); out += (char) (0x80 | (cp & 0x3F)); }
        else { out += (char) (0xF0 | (cp >> 18)); out += (char) (0x80 | ((cp >> 12) & 0x3F)); out += (char) (0x80 | ((cp >> 6) & 0x3F)); out += (char) (0x80 | (cp & 0x3F)); }
    }

    uint32_t hex4()
    {
        if (i + 4 > src.size()) fail ("ucięte \\u");
        uint32_t v = 0;
        for (int k = 0; k < 4; ++k)
        {
            char h = src[i++];
            v <<= 4;
            if (h >= '0' && h <= '9') v |= (uint32_t) (h - '0');
            else if (h >= 'a' && h <= 'f') v |= (uint32_t) (h - 'a' + 10);
            else if (h >= 'A' && h <= 'F') v |= (uint32_t) (h - 'A' + 10);
            else fail ("zły znak w \\u");
        }
        return v;
    }

    std::string string()
    {
        ++i; // "
        std::string out;
        while (true)
        {
            if (i >= src.size()) fail ("niezamknięty napis");
            char c = src[i++];
            if (c == '"') break;
            if (c != '\\') { out += c; continue; }
            if (i >= src.size()) fail ("ucięty napis");
            char e = src[i++];
            switch (e)
            {
                case '"': out += '"'; break;
                case '\\': out += '\\'; break;
                case '/': out += '/'; break;
                case 'b': out += '\b'; break;
                case 'f': out += '\f'; break;
                case 'n': out += '\n'; break;
                case 'r': out += '\r'; break;
                case 't': out += '\t'; break;
                case 'u':
                {
                    uint32_t cp = hex4();
                    if (cp >= 0xD800 && cp < 0xDC00 && i + 1 < src.size() && src[i] == '\\' && src[i + 1] == 'u')
                    {
                        i += 2;
                        uint32_t lo = hex4();
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                    }
                    putUtf8 (out, cp);
                    break;
                }
                default: fail ("zła sekwencja \\");
            }
        }
        return out;
    }

    JVal array()
    {
        ++i;
        JVal v;
        v.t = JVal::T::Arr;
        ws();
        if (peek() == ']') { ++i; return v; }
        while (true)
        {
            ws();
            v.a.push_back (value());
            ws();
            char c = peek();
            if (c == ',') { ++i; continue; }
            if (c == ']') { ++i; break; }
            fail ("oczekiwano , lub ]");
        }
        return v;
    }

    JVal object()
    {
        ++i;
        JVal v;
        v.t = JVal::T::Obj;
        ws();
        if (peek() == '}') { ++i; return v; }
        while (true)
        {
            ws();
            if (peek() != '"') fail ("oczekiwano klucza");
            std::string k = string();
            ws();
            if (peek() != ':') fail ("oczekiwano :");
            ++i;
            ws();
            v.o[k] = value();
            ws();
            char c = peek();
            if (c == ',') { ++i; continue; }
            if (c == '}') { ++i; break; }
            fail ("oczekiwano , lub }");
        }
        return v;
    }
};

} // namespace mydaw
