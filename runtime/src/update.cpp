#include "update.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <utility>
#include <vector>

namespace update {

const char* const kLatestPage = "https://github.com/SomeComputerGuy/paintsplash/releases/latest";
const char* const kLatest = "https://api.github.com/repos/SomeComputerGuy/paintsplash/releases/latest";
const char* const kAll = "https://api.github.com/repos/SomeComputerGuy/paintsplash/releases?per_page=20";

namespace {

struct Value {
    enum Kind { Null, True, False, Number, Text, List, Object } kind = Null;
    std::string text;
    std::vector<std::pair<std::string, Value>> all;

    const Value& operator[](const char* key) const {
        static const Value none;
        for (const auto& [k, v] : all)
            if (kind == Object && k == key) return v;
        return none;
    }
};

class Json {
public:
    explicit Json(const std::string& s) : p_(s.data()), end_(p_ + s.size()) {}

    bool read(Value& v) {
        if (!value(v, 0)) return false;
        blank();
        return p_ == end_;
    }

private:
    const char *p_, *end_;

    void blank() {
        while (p_ < end_ && (*p_ == ' ' || *p_ == '\n' || *p_ == '\r' || *p_ == '\t')) p_++;
    }

    bool take(char c) {
        blank();
        if (p_ == end_ || *p_ != c) return false;
        p_++;
        return true;
    }

    bool word(const char* w) {
        const std::string s = w;
        if ((size_t)(end_ - p_) < s.size() || std::string(p_, s.size()) != s) return false;
        p_ += s.size();
        return true;
    }

    bool hex(unsigned& u) {
        if (end_ - p_ < 4) return false;
        u = 0;
        for (int i = 0; i < 4; i++, p_++) {
            if (!isxdigit((unsigned char)*p_)) return false;
            u = u * 16 + (unsigned)(isdigit((unsigned char)*p_) ? *p_ - '0' : tolower(*p_) - 'a' + 10);
        }
        return true;
    }

    static void utf8(std::string& s, unsigned u) {
        if (u < 0x80) {
            s += (char)u;
            return;
        }
        const int more = u < 0x800 ? 1 : u < 0x10000 ? 2 : 3;
        static const unsigned first[] = {0, 0xC0, 0xE0, 0xF0};
        s += (char)(first[more] | u >> 6 * more);
        for (int i = more - 1; i >= 0; i--) s += (char)(0x80 | (u >> 6 * i & 0x3F));
    }

    bool string(std::string& s) {
        if (!take('"')) return false;
        while (p_ < end_ && *p_ != '"') {
            if (*p_ != '\\') {
                s += *p_++;
                continue;
            }
            if (++p_ == end_) return false;
            const char c = *p_++;
            static const std::string from = "\"\\/bfnrt", to = "\"\\/\b\f\n\r\t";
            const size_t at = from.find(c);
            if (at != std::string::npos) {
                s += to[at];
                continue;
            }
            unsigned u, low;
            if (c != 'u' || !hex(u)) return false;
            if (u >= 0xD800 && u < 0xDC00) {
                if (!word("\\u") || !hex(low) || low < 0xDC00 || low > 0xDFFF) return false;
                u = 0x10000 + ((u - 0xD800) << 10) + (low - 0xDC00);
            }
            utf8(s, u);
        }
        return p_ < end_ && *p_++ == '"';
    }

    bool value(Value& v, int depth) {
        blank();
        if (p_ == end_ || depth > 32) return false;
        const char c = *p_;
        if (c == '"') {
            v.kind = Value::Text;
            return string(v.text);
        }
        if (c == '{' || c == '[') {
            const char close = c == '{' ? '}' : ']';
            v.kind = c == '{' ? Value::Object : Value::List;
            p_++;
            if (take(close)) return true;
            do {
                v.all.emplace_back();
                if (c == '{' && (!string(v.all.back().first) || !take(':'))) return false;
                if (!value(v.all.back().second, depth + 1)) return false;
            } while (take(','));
            return take(close);
        }
        if (c == 't') return v.kind = Value::True, word("true");
        if (c == 'f') return v.kind = Value::False, word("false");
        if (c == 'n') return word("null");
        v.kind = Value::Number;
        while (p_ < end_ && (isdigit((unsigned char)*p_) || std::string("+-.eE").find(*p_) != std::string::npos)) v.text += *p_++;
        return !v.text.empty();
    }
};

bool number(const std::string& s, size_t& at, unsigned long& n) {
    const size_t from = at;
    n = 0;
    while (at < s.size() && isdigit((unsigned char)s[at]) && at - from < 9) n = n * 10 + (unsigned long)(s[at++] - '0');
    return at > from && (at == s.size() || !isdigit((unsigned char)s[at]));
}

struct Version {
    unsigned long n[3] = {};
    std::string pre;
    bool ok = false;

    explicit Version(const std::string& s) {
        size_t at = 0;
        for (int i = 0; i < 3; i++) {
            if (i && (at >= s.size() || s[at++] != '.')) return;
            if (!number(s, at, n[i])) return;
        }
        if (at < s.size()) {
            if (s[at++] != '-' || at == s.size()) return;
            pre = s.substr(at);
            for (char c : pre)
                if (!isalnum((unsigned char)c) && c != '.' && c != '-') return;
        }
        ok = true;
    }
};

int compare_pre(const std::string& a, const std::string& b) {
    if (a.empty() || b.empty()) return (int)a.empty() - (int)b.empty();
    size_t i = 0, j = 0;
    while (i < a.size() && j < b.size()) {
        unsigned long x, y;
        if (isdigit((unsigned char)a[i]) && isdigit((unsigned char)b[j]) && number(a, i, x) && number(b, j, y)) {
            if (x != y) return x < y ? -1 : 1;
        } else if (a[i] != b[j]) return a[i] < b[j] ? -1 : 1;
        else i++, j++;
    }
    return (int)(i < a.size()) - (int)(j < b.size());
}

std::string without_v(const std::string& tag) { return !tag.empty() && tag[0] == 'v' ? tag.substr(1) : ""; }

Prepares prepares(const std::string& notes, const Package& package) {
    const std::string mark = "<!-- " + package.name + " code ";
    const size_t at = notes.find(mark);
    if (at == std::string::npos) return Prepares::Unknown;
    const size_t from = at + mark.size(), to = notes.find(" -->", from);
    if (to == std::string::npos) return Prepares::Unknown;
    return notes.substr(from, to - from) == package.code ? Prepares::No : Prepares::Whole;
}

std::string news(const std::string& notes) {
    for (size_t at = 0; at < notes.size();) {
        const size_t end = std::min(notes.find('\n', at), notes.size()), word = notes.find_first_not_of("#* ", at);
        if (word < end && (notes[at] == '#' || !notes.compare(at, 2, "**"))) {
            std::string head = notes.substr(word, end - word);
            for (char& c : head) c = (char)tolower((unsigned char)c);
            for (const std::string w : {"new", "what's new", "what\xE2\x80\x99s new", "added", "changed", "changes", "improved", "fixed", "fixes"})
                if (head.starts_with(w) && !isalpha((unsigned char)head[w.size()])) return notes.substr(at);
        }
        at = end + 1;
    }
    return notes;
}

std::string plain(const std::string& notes) {
    std::string s;
    for (size_t at = 0; at < notes.size();) {
        const size_t open = notes.find("<!--", at), close = open == std::string::npos ? open : notes.find("-->", open);
        s += notes.substr(at, open == std::string::npos ? open : open - at);
        at = close == std::string::npos ? notes.size() : close + 3;
    }
    std::string out;
    bool start = true;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '\r' || (s[i] == '*' && i + 1 < s.size() && s[i + 1] == '*') || (s[i] == '*' && i && s[i - 1] == '*') || s[i] == '`') continue;
        if (start && s[i] == '#') {
            while (i < s.size() && (s[i] == '#' || s[i] == ' ')) i++;
            if (i == s.size()) break;
        }
        start = s[i] == '\n';
        out += s[i];
    }
    while (!out.empty() && isspace((unsigned char)out.back())) out.pop_back();
    return out;
}

bool file_of(const Value& r, const Package& package, Release& out) {
    const std::string name = package.name + "-" + r["tag_name"].text + package.ending;
    for (const auto& [_, f] : r["assets"].all) {
        if (f["name"].text != name || f["state"].text != "uploaded") continue;
        const std::string digest = f["digest"].text;
        out.url = f["browser_download_url"].text;
        out.size = strtoull(f["size"].text.c_str(), nullptr, 10);
        if (digest.size() != 71 || digest.compare(0, 7, "sha256:") || !allowed(out.url) || !out.size || out.size > kMost) return false;
        out.sha256 = digest.substr(7);
        return std::all_of(out.sha256.begin(), out.sha256.end(), [](unsigned char c) { return isdigit(c) || (c >= 'a' && c <= 'f'); });
    }
    return false;
}

}

bool allowed(const std::string& url) {
    const std::string https = "https://", files = ".githubusercontent.com";
    if (url.compare(0, https.size(), https)) return false;
    const std::string host = url.substr(https.size(), url.find_first_of("/?#", https.size()) - https.size());
    if (host == "github.com" || host == "api.github.com") return true;
    if (host.size() <= files.size() || host.compare(host.size() - files.size(), files.size(), files)) return false;
    return std::all_of(host.begin(), host.end(), [](unsigned char c) { return isalnum(c) || c == '-' || c == '.'; });
}

std::string tag_of(const std::string& page) {
    const std::string at = std::string(kLatestPage).substr(0, std::string(kLatestPage).size() - 6) + "tag/";
    if (page.compare(0, at.size(), at)) return "";
    const std::string version = without_v(page.substr(at.size()));
    return Version(version).ok ? version : "";
}

bool newer(const std::string& version, const std::string& than) {
    const Version a(version), b(than);
    if (!a.ok || !b.ok) return false;
    for (int i = 0; i < 3; i++)
        if (a.n[i] != b.n[i]) return a.n[i] > b.n[i];
    return compare_pre(a.pre, b.pre) > 0;
}

Found find(const std::string& json, const std::string& own, const Package& package, bool pre, Release& release) {
    Value all;
    if (!Json(json).read(all) || (all.kind != Value::List && all.kind != Value::Object)) return Found::Unreadable;
    if (all.kind == Value::Object) {
        Value one = std::move(all);
        all = Value();
        all.kind = Value::List;
        all.all.emplace_back("", std::move(one));
    }
    std::string without;
    release = Release();
    for (const auto& [_, r] : all.all) {
        const std::string version = without_v(r["tag_name"].text);
        if (r["draft"].kind != Value::False || r["prerelease"].kind == Value::Null || (!pre && r["prerelease"].kind != Value::False)) continue;
        if (!newer(version, own)) continue;
        Release candidate;
        if (!file_of(r, package, candidate)) {
            if (without.empty() || newer(version, without)) without = version;
            continue;
        }
        if (!release.version.empty() && !newer(version, release.version)) continue;
        candidate.version = version;
        candidate.prepares = prepares(r["body"].text, package);
        candidate.notes = plain(news(r["body"].text));
        release = candidate;
    }
    if (!release.version.empty()) return Found::Newer;
    release.version = without;
    return without.empty() ? Found::Nothing : Found::NoFile;
}

int64_t again_at(int64_t now, int64_t retry_after, int64_t remaining, int64_t reset) {
    const int64_t at = retry_after > 0 ? now + retry_after : remaining == 0 ? reset : 0;
    return std::clamp(at, now + 60, now + 3600);
}

}
