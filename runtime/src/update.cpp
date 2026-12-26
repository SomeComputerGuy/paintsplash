#include "update.h"

#include <llvm/Support/JSON.h>

#include <algorithm>
#include <cctype>
#include <utility>

namespace update {

const char* const kLatestPage = "https://github.com/SomeComputerGuy/paintsplash/releases/latest";
const char* const kLatest = "https://api.github.com/repos/SomeComputerGuy/paintsplash/releases/latest";
const char* const kAll = "https://api.github.com/repos/SomeComputerGuy/paintsplash/releases?per_page=20";

namespace {

using llvm::json::Array, llvm::json::Object;

std::string word(const Object& o, const char* key) { return o.getString(key).value_or("").str(); }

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

bool file_of(const Object& r, const Package& package, Release& out) {
    const std::string name = package.name + "-" + word(r, "tag_name") + package.ending;
    const Array* files = r.getArray("assets");
    for (size_t i = 0; files && i < files->size(); i++) {
        const Object* f = (*files)[i].getAsObject();
        if (!f || word(*f, "name") != name || word(*f, "state") != "uploaded") continue;
        const std::string digest = word(*f, "digest");
        out.url = word(*f, "browser_download_url");
        out.size = (uint64_t)f->getInteger("size").value_or(0);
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
    llvm::Expected<llvm::json::Value> answer = llvm::json::parse(json);
    if (!answer) return llvm::consumeError(answer.takeError()), Found::Unreadable;
    Array one, *all = answer->getAsArray();
    if (Object* o = answer->getAsObject()) one.push_back(std::move(*o)), all = &one;
    if (!all) return Found::Unreadable;
    std::string without;
    release = Release();
    for (const llvm::json::Value& v : *all) {
        const Object* r = v.getAsObject();
        if (!r || r->getBoolean("draft") != false || !r->getBoolean("prerelease") || (!pre && *r->getBoolean("prerelease"))) continue;
        const std::string version = without_v(word(*r, "tag_name")), notes = word(*r, "body");
        if (!newer(version, own)) continue;
        Release candidate;
        if (!file_of(*r, package, candidate)) {
            if (without.empty() || newer(version, without)) without = version;
            continue;
        }
        if (!release.version.empty() && !newer(version, release.version)) continue;
        candidate.version = version;
        candidate.prepares = notes.find("<!-- " + package.name + " code " + package.code + " -->") == std::string::npos;
        candidate.notes = plain(news(notes));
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
