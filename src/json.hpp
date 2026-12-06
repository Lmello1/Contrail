#pragma once
// Minimal JSON reader: enough for ip-api.com responses.
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

struct JVal {
    enum Type { Null, Bool, Num, Str, Arr, Obj } type = Null;
    bool b = false;
    double n = 0;
    std::string s;
    std::vector<JVal> arr;
    std::vector<std::pair<std::string, JVal>> obj;

    const JVal* get(const std::string& k) const {
        if (type != Obj) return nullptr;
        for (auto& kv : obj) if (kv.first == k) return &kv.second;
        return nullptr;
    }
    std::string str(const std::string& k) const {
        auto v = get(k);
        return v && v->type == Str ? v->s : std::string();
    }
    double num(const std::string& k, double d = 0) const {
        auto v = get(k);
        return v && v->type == Num ? v->n : d;
    }
};

class JParser {
public:
    explicit JParser(const std::string& t) : p_(t.c_str()), e_(t.c_str() + t.size()) {}
    bool parse(JVal& out) {
        ws();
        if (!value(out, 0)) return false;
        ws();
        return p_ == e_;
    }

private:
    const char* p_;
    const char* e_;

    void ws() { while (p_ < e_ && (*p_ == ' ' || *p_ == '\n' || *p_ == '\r' || *p_ == '\t')) ++p_; }
    bool lit(const char* s) {
        size_t n = strlen(s);
        if ((size_t)(e_ - p_) < n || strncmp(p_, s, n) != 0) return false;
        p_ += n;
        return true;
    }
    bool value(JVal& v, int depth) {
        if (depth > 32 || p_ >= e_) return false;
        switch (*p_) {
            case '{': return object(v, depth);
            case '[': return array(v, depth);
            case '"': v.type = JVal::Str; return string(v.s);
            case 't': v.type = JVal::Bool; v.b = true; return lit("true");
            case 'f': v.type = JVal::Bool; return lit("false");
            case 'n': return lit("null");
            default: {
                char* end = nullptr;
                v.n = strtod(p_, &end);
                if (end == p_ || end > e_) return false;
                p_ = end;
                v.type = JVal::Num;
                return true;
            }
        }
    }
    bool object(JVal& v, int depth) {
        v.type = JVal::Obj;
        ++p_;
        ws();
        if (p_ < e_ && *p_ == '}') { ++p_; return true; }
        while (p_ < e_) {
            ws();
            std::string key;
            if (p_ >= e_ || *p_ != '"' || !string(key)) return false;
            ws();
            if (p_ >= e_ || *p_ != ':') return false;
            ++p_;
            ws();
            JVal child;
            if (!value(child, depth + 1)) return false;
            v.obj.emplace_back(std::move(key), std::move(child));
            ws();
            if (p_ < e_ && *p_ == ',') { ++p_; continue; }
            if (p_ < e_ && *p_ == '}') { ++p_; return true; }
            return false;
        }
        return false;
    }
    bool array(JVal& v, int depth) {
        v.type = JVal::Arr;
        ++p_;
        ws();
        if (p_ < e_ && *p_ == ']') { ++p_; return true; }
        while (p_ < e_) {
            ws();
            JVal child;
            if (!value(child, depth + 1)) return false;
            v.arr.push_back(std::move(child));
            ws();
            if (p_ < e_ && *p_ == ',') { ++p_; continue; }
            if (p_ < e_ && *p_ == ']') { ++p_; return true; }
            return false;
        }
        return false;
    }
    static void utf8(std::string& o, unsigned cp) {
        if (cp < 0x80) o += (char)cp;
        else if (cp < 0x800) { o += (char)(0xC0 | (cp >> 6)); o += (char)(0x80 | (cp & 0x3F)); }
        else if (cp < 0x10000) {
            o += (char)(0xE0 | (cp >> 12)); o += (char)(0x80 | ((cp >> 6) & 0x3F)); o += (char)(0x80 | (cp & 0x3F));
        } else {
            o += (char)(0xF0 | (cp >> 18)); o += (char)(0x80 | ((cp >> 12) & 0x3F));
            o += (char)(0x80 | ((cp >> 6) & 0x3F)); o += (char)(0x80 | (cp & 0x3F));
        }
    }
    bool hex4(unsigned& out) {
        if (e_ - p_ < 4) return false;
        out = 0;
        for (int i = 0; i < 4; i++) {
            char c = *p_++;
            out <<= 4;
            if (c >= '0' && c <= '9') out |= c - '0';
            else if (c >= 'a' && c <= 'f') out |= c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') out |= c - 'A' + 10;
            else return false;
        }
        return true;
    }
    bool string(std::string& out) {
        ++p_;  // opening quote
        while (p_ < e_) {
            char c = *p_++;
            if (c == '"') return true;
            if (c != '\\') { out += c; continue; }
            if (p_ >= e_) return false;
            char esc = *p_++;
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
                    if (!hex4(cp)) return false;
                    if (cp >= 0xD800 && cp <= 0xDBFF && e_ - p_ >= 6 && p_[0] == '\\' && p_[1] == 'u') {
                        p_ += 2;
                        unsigned lo;
                        if (!hex4(lo)) return false;
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                    }
                    utf8(out, cp);
                    break;
                }
                default: return false;
            }
        }
        return false;
    }
};
