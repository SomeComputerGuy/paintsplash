#include "texts.h"

#include <cstdlib>
#include <map>

#include "assets.h"

namespace ui {
namespace {

std::string g_language = "en";
std::map<std::string, std::vector<std::string>> g_texts;

void put(std::string& out, unsigned v) {
    if (v < 0x80) out += (char)v;
    else if (v < 0x800) (out += (char)(0xC0 | v >> 6)) += (char)(0x80 | (v & 63));
    else if (v < 0x10000) ((out += (char)(0xE0 | v >> 12)) += (char)(0x80 | (v >> 6 & 63))) += (char)(0x80 | (v & 63));
    else (((out += (char)(0xF0 | (v >> 18 & 7))) += (char)(0x80 | (v >> 12 & 63))) += (char)(0x80 | (v >> 6 & 63))) += (char)(0x80 | (v & 63));
}

std::string plain(std::string_view s) {
    std::string out;
    size_t next = 0;
    bool quoted = false, space = false;
    for (size_t i = 0; i < s.size(); i++) {
        char c = s[i];
        if (c == '<') {
            const size_t end = s.find('>', i);
            i = end == s.npos ? s.size() : end;
            continue;
        }
        if (c == '"') {
            quoted = !quoted;
            continue;
        }
        if (!quoted && (c == ' ' || c == '\n' || c == '\t')) {
            space = !out.empty();
            continue;
        }
        if (space) out += ' ';
        space = false;
        if (c == '\\' && i + 1 < s.size()) {
            c = s[++i];
            if (c == 'n') out += '\n';
            else if (c == 'u' && i + 4 < s.size()) {
                put(out, (unsigned)strtoul(std::string(s.substr(i + 1, 4)).c_str(), nullptr, 16));
                i += 4;
            } else out += c;
        } else if (c == '&') {
            const size_t end = s.find(';', i);
            const std::string_view name = s.substr(i + 1, end == s.npos ? 0 : end - i - 1);
            const char* as = name == "amp" ? "&" : name == "lt" ? "<" : name == "gt" ? ">" : name == "quot" ? "\"" : name == "apos" ? "'" : nullptr;
            const bool number = name.size() > 1 && name[0] == '#', hex = number && name[1] == 'x';
            if (number) put(out, (unsigned)strtoul(std::string(name.substr(hex ? 2 : 1)).c_str(), nullptr, hex ? 16 : 10));
            else out += as ? as : "&";
            if (number || as) i = end;
        } else out += c;
    }
    return out;
}

void read(const std::string& file) {
    const std::string_view x = asset(file);
    const auto element = [&](std::string_view tag, size_t& at, size_t limit, std::string_view& head, std::string_view& body) {
        for (;;) {
            at = x.find(tag, at);
            if (at >= limit) return false;
            if (const size_t comment = x.rfind("<!--", at); comment != x.npos && x.find("-->", comment) > at) {
                at = x.find("-->", comment);
                continue;
            }
            const size_t open = x.find('>', at);
            const std::string close = "</" + std::string(tag.substr(1, tag.find_first_of(" >") - 1)) + ">";
            const size_t end = x.find(close, open);
            if (open == x.npos || end == x.npos) return false;
            head = x.substr(at, open - at);
            body = x.substr(open + 1, end - open - 1);
            at = end + close.size();
            return true;
        }
    };
    const auto name = [](std::string_view head) {
        const size_t from = head.find("name=\"");
        return from == head.npos ? std::string() : std::string(head.substr(from + 6, head.find('"', from + 6) - from - 6));
    };
    std::string_view head, body;
    for (size_t at = 0; element("<string ", at, x.size(), head, body);) g_texts[name(head)] = {plain(body)};
    for (size_t at = 0; element("<plurals ", at, x.size(), head, body);) {
        std::string_view h, item;
        for (size_t in = (size_t)(body.data() - x.data()), end = in + body.size(); element("<item ", in, end, h, item);) {
            const size_t from = h.find("quantity=\"") + 10;
            g_texts[name(head) + "#" + std::string(h.substr(from, h.find('"', from) - from))] = {plain(item)};
        }
    }
    for (size_t at = 0; element("<string-array ", at, x.size(), head, body);) {
        std::vector<std::string>& list = g_texts[name(head)];
        list.clear();
        std::string_view h, item;
        for (size_t in = (size_t)(body.data() - x.data()), end = in + body.size(); element("<item>", in, end, h, item);) list.push_back(item.starts_with("@string/") ? text(std::string(item.substr(8))) : plain(item));
    }
}

}  // namespace

void use_language(const std::string& language, const std::string& region) {
    g_language = language;
    g_texts.clear();
    std::vector<std::string> folders = {"values"};
    if (language != "en") folders.push_back("values-" + language);
    else if (region == "GB") folders.push_back("values-en-rGB");
    if (language != "en" && region == "US") folders.push_back("values-" + language + "-rUS");
    for (const std::string& f : folders)
        for (const char* file : {"/strings.xml", "/strings_more.xml", "/desktop.xml"}) read(f + file);
}

const std::string& language() { return g_language; }

std::string text(const std::string& name, const std::vector<std::string>& values) {
    const auto it = g_texts.find(name);
    if (it == g_texts.end() || it->second.empty()) return name;
    const std::string& s = it->second[0];
    if (values.empty()) return s;
    std::string out;
    size_t next = 0;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] != '%') {
            out += s[i];
            continue;
        }
        if (i + 1 < s.size() && s[i + 1] == '%') {
            out += '%';
            i++;
            continue;
        }
        size_t end = s.find_first_of("sd", i);
        if (end == s.npos) break;
        const std::string spec = s.substr(i + 1, end - i - 1);
        const size_t dollar = spec.find('$');
        const int pos = dollar == spec.npos ? (int)++next : atoi(spec.c_str());
        const size_t index = pos > 0 ? (size_t)(pos - 1) : values.size();
        std::string v = index < values.size() ? values[index] : "";
        const std::string width = dollar == spec.npos ? spec : spec.substr(dollar + 1);
        if (width.size() == 2 && width[0] == '0')
            while (v.size() < (size_t)(width[1] - '0')) v.insert(0, "0");
        if (width == ",")
            for (int at = (int)v.size() - 3; at > 0; at -= 3) v.insert((size_t)at, g_language == "en" || g_language == "ja" ? "," : g_language == "fr" || g_language == "ru" ? "\u00A0" : ".");
        out += v;
        i = end;
    }
    return out;
}

std::string count_text(const std::string& name, int n, const std::vector<std::string>& values) {
    const char* form = "other";
    if (g_language == "ru") form = n % 10 == 1 && n % 100 != 11 ? "one" : n % 10 >= 2 && n % 10 <= 4 && (n % 100 < 12 || n % 100 > 14) ? "few" : "many";
    else if (g_language != "ja" && (n == 1 || (!n && (g_language == "fr" || g_language == "pt")))) form = "one";
    const std::string key = name + "#" + form;
    return text(g_texts.contains(key) ? key : name + "#other", values.empty() ? std::vector<std::string>{std::to_string(n)} : values);
}

std::vector<std::string> text_list(const std::string& name) {
    const auto it = g_texts.find(name);
    return it == g_texts.end() ? std::vector<std::string>() : it->second;
}

}  // namespace ui
