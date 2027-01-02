#include "clean_log.h"

#include <algorithm>
#include <cstring>
#include <string_view>

namespace desktop::clean_log {
namespace {

using Text = std::string_view;

bool separator(char c) { return c == '/' || c == '\\'; }
bool digit(char c) { return c >= '0' && c <= '9'; }
char lower(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }
bool letter(char c) { return (lower(c) >= 'a' && lower(c) <= 'z') || (unsigned char)c >= 0x80; }
bool word(char c) { return letter(c) || digit(c); }
bool hex(char c) { return digit(c) || (lower(c) >= 'a' && lower(c) <= 'f'); }
bool space(char c) { return c == ' ' || c == '\t' || c == '\r'; }
bool one_of(char c, const char* set) { return c && strchr(set, c); }
char at(Text s, size_t i) { return i < s.size() ? s[i] : '\0'; }

bool starts(Text s, Text with) {
    if (s.size() < with.size()) return false;
    for (size_t i = 0; i < with.size(); i++)
        if (lower(s[i]) != lower(with[i]) && !(separator(s[i]) && separator(with[i]))) return false;
    return true;
}

void put(std::string& line, size_t& from, size_t to, Text instead) {
    line.replace(from, to - from, instead);
    from += instead.size();
}

void folder(std::string& line, Text name, Text instead) {
    for (size_t i = 0; i < line.size();) {
        const Text rest = Text(line).substr(i);
        const char next = at(rest, name.size());
        if (starts(rest, name) && !word(next) && !one_of(next, "-_.")) put(line, i, i + name.size(), instead);
        else if (starts(rest, name) && next == '.' && !word(at(rest, name.size() + 1))) put(line, i, i + name.size(), instead);
        else i++;
    }
}

void links(std::string& line) {
    for (size_t i = 0; (i = line.find("://", i)) != line.npos;) {
        size_t from = i, to = i;
        while (from && word(line[from - 1])) from--;
        while (to < line.size() && !space(line[to]) && !one_of(line[to], "\"')>")) to++;
        put(line, from, to, "<link>");
        i = from;
    }
}

// Spaces belong to a path as long as another separator follows, and to the folder at its end
size_t end_of_path(Text line, size_t i) {
    for (; i < line.size(); i++)
        if (line[i] == '"' || (one_of(line[i], ",:;") && (i + 1 == line.size() || space(line[i + 1])))) break;
    return i;
}

void paths(std::string& line) {
    for (size_t i = 0; i < line.size(); i++) {
        const char c = line[i], before = i ? line[i - 1] : ' ';
        const bool drive = letter(c) && !word(before) && at(line, i + 1) == ':' && separator(at(line, i + 2));
        const bool server = separator(c) && separator(at(line, i + 1)) && word(at(line, i + 2));
        const bool root = separator(c) && !word(before) && !one_of(before, ">)]%._-") && (word(at(line, i + 1)) || one_of(at(line, i + 1), "._-"));
        if (!drive && !server && !root) continue;
        const size_t first = drive ? i + 2 : server ? i + 1 : i, end = end_of_path(line, first);
        size_t last = end;
        while (!separator(line[last - 1])) last--;
        last--;
        if (last == first && !drive && !server && before != '~') {  // "/min", or a folder that every computer has
            i = first;
            continue;
        }
        size_t parent = last;
        while (parent > first && !separator(line[parent - 1])) parent--;
        const Text above = Text(line).substr(parent, last - parent);
        size_t to = last + 1;
        while (to < end && !space(line[to])) to++;
        while (to > last + 1 && one_of(line[to - 1], ")].,'")) to--;
        const Text name = Text(line).substr(last + 1, to - last - 1);
        const size_t dot = name.rfind('.');
        const bool file = dot != name.npos && dot + 1 < name.size() && !starts(above, "home") && !starts(above, "users") && !starts(above, "media");
        const std::string instead = file ? ".../" + std::string(name) : "<folder>";
        size_t from = before == '~' ? i - 1 : i;
        put(line, from, file ? to : end, instead);
        i = from - 1;
    }
}

void mails(std::string& line) {
    for (size_t i = 0; (i = line.find('@', i)) != line.npos; i++) {
        size_t from = i, to = i + 1;
        while (from && (word(line[from - 1]) || one_of(line[from - 1], "._%+-"))) from--;
        while (word(at(line, to)) || one_of(at(line, to), ".-")) to++;
        while (one_of(line[to - 1], ".-")) to--;
        const size_t dot = line.rfind('.', to - 1);
        if (from == i || dot == line.npos || dot < i + 2 || to - dot < 3 || !letter(line[dot + 1])) continue;
        put(line, from, to, "<email>");
        i = from - 1;
    }
}

size_t ip4(Text s) {
    size_t i = 0;
    for (int part = 0; part < 4; part++) {
        if (part && at(s, i++) != '.') return 0;
        int value = 0, digits = 0;
        for (; digit(at(s, i)) && digits < 4; i++, digits++) value = value * 10 + s[i] - '0';
        if (!digits || digits > 3 || value > 255) return 0;
    }
    return word(at(s, i)) || (at(s, i) == '.' && digit(at(s, i + 1))) ? 0 : i;
}

size_t mac(Text s) {
    size_t i = 0;
    for (int part = 0; part < 6; part++, i += 2) {
        if (part && (!one_of(at(s, i), ":-") || s[i++] != s[2])) return 0;
        if (!hex(at(s, i)) || !hex(at(s, i + 1))) return 0;
    }
    return word(at(s, i)) || one_of(at(s, i), ":-") ? 0 : i;
}

size_t ip6(Text s) {
    size_t i = 0, colons = 0, digits = 0;
    for (; hex(at(s, i)) || at(s, i) == ':'; i++) s[i] == ':' ? colons++ : digits++;
    return !digits || word(at(s, i)) || (colons != 7 && (colons < 2 || s.substr(0, i).find("::") == s.npos)) ? 0 : i;
}

void addresses(std::string& line) {
    for (size_t i = 0; i < line.size();) {
        const char before = i ? line[i - 1] : ' ';
        if ((!hex(line[i]) && line[i] != ':') || word(before) || one_of(before, ".:-_")) {
            i++;
            continue;
        }
        const Text rest = Text(line).substr(i);
        if (const size_t n = mac(rest)) put(line, i, i + n, "<mac>");
        else if (const size_t n = ip4(rest)) put(line, i, i + n, "<ip>");
        else if (const size_t n = ip6(rest)) put(line, i, i + n, "<ip>");
        else i++;
    }
}

void names(std::string& line, Text name) {
    for (size_t i = 0; i + name.size() <= line.size();) {
        if (starts(Text(line).substr(i), name) && !(i && word(line[i - 1])) && !word(at(line, i + name.size()))) put(line, i, i + name.size(), "<user>");
        else i++;
    }
}

}  // namespace

std::string clean(const std::string& log, const Personal& personal) {
    auto folders = personal.folders;
    std::erase_if(folders, [](auto& f) {
        while (f.first.size() > 1 && separator(f.first.back())) f.first.pop_back();
        return f.first.size() < 4;
    });
    std::stable_sort(folders.begin(), folders.end(), [](const auto& a, const auto& b) { return a.first.size() > b.first.size(); });
    std::string out;
    out.reserve(log.size());
    for (size_t from = 0; from < log.size();) {
        const size_t end = std::min(log.find('\n', from), log.size());
        std::string line = log.substr(from, end - from);
        from = end + 1;
        if (line.find_first_of("/\\") != line.npos) {
            for (const auto& [name, instead] : folders) folder(line, name, instead);
            links(line);
            paths(line);
        }
        mails(line);
        addresses(line);
        for (const std::string& name : personal.names) names(line, name);
        out += line + '\n';
    }
    return out;
}

}  // namespace desktop::clean_log
