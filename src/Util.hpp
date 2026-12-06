// Util.hpp - small std-only helpers (JSON string handling, settings parsing).
// No Geode includes, so they are unit-testable outside the game.
#pragma once

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <unordered_map>
#include <vector>

namespace util {

inline std::string jsonEscape(const std::string& s) {
    std::string o;
    o.reserve(s.size() + 16);
    for (unsigned char c : s) {
        switch (c) {
            case '"':  o += "\\\""; break;
            case '\\': o += "\\\\"; break;
            case '\n': o += "\\n"; break;
            case '\r': o += "\\r"; break;
            case '\t': o += "\\t"; break;
            default:
                if (c < 0x20) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", c); o += b; }
                else o += (char)c;
        }
    }
    return o;
}

// Finds  "key" : "value"  at/after `from`; returns the decoded string ("" if absent or null).
inline std::string jsonString(const std::string& s, const std::string& key, size_t from = 0) {
    const std::string needle = "\"" + key + "\"";
    size_t p = s.find(needle, from);
    while (p != std::string::npos) {
        size_t q = p + needle.size();
        while (q < s.size() && std::isspace((unsigned char)s[q])) ++q;
        if (q < s.size() && s[q] == ':') {
            ++q;
            while (q < s.size() && std::isspace((unsigned char)s[q])) ++q;
            if (q >= s.size() || s[q] != '"') return "";
            std::string out;
            for (++q; q < s.size(); ++q) {
                char c = s[q];
                if (c == '"') return out;
                if (c != '\\' || q + 1 >= s.size()) { out += c; continue; }
                char e = s[++q];
                switch (e) {
                    case 'n': out += '\n'; break;
                    case 't': out += '\t'; break;
                    case 'r': break;
                    case 'u': {
                        if (q + 4 >= s.size()) break;
                        unsigned long cp = std::strtoul(s.substr(q + 1, 4).c_str(), nullptr, 16);
                        q += 4;
                        if (cp < 0x80) out += (char)cp;
                        else if (cp < 0x800) { out += (char)(0xC0 | (cp >> 6)); out += (char)(0x80 | (cp & 0x3F)); }
                        else { out += (char)(0xE0 | (cp >> 12)); out += (char)(0x80 | ((cp >> 6) & 0x3F)); out += (char)(0x80 | (cp & 0x3F)); }
                        break;
                    }
                    default: out += e;
                }
            }
            return out; // unterminated string: return what we have
        }
        p = s.find(needle, p + 1);
    }
    return "";
}

// First integer value of  "key": 123  at/after `from` (-1 if absent).
inline long long jsonInt(const std::string& s, const std::string& key, size_t from = 0) {
    const std::string needle = "\"" + key + "\"";
    size_t p = s.find(needle, from);
    while (p != std::string::npos) {
        size_t q = p + needle.size();
        while (q < s.size() && std::isspace((unsigned char)s[q])) ++q;
        if (q < s.size() && s[q] == ':') {
            ++q;
            while (q < s.size() && std::isspace((unsigned char)s[q])) ++q;
            if (q < s.size() && std::isdigit((unsigned char)s[q])) {
                long long v = 0;
                while (q < s.size() && std::isdigit((unsigned char)s[q]) && v < 1000000000000LL) v = v * 10 + (s[q++] - '0');
                return v;
            }
        }
        p = s.find(needle, p + 1);
    }
    return -1;
}

// "https://api.example.com/v1/x" -> "api.example.com"
inline std::string hostOf(const std::string& url) {
    size_t a = url.find("://");
    a = (a == std::string::npos) ? 0 : a + 3;
    size_t b = url.find('/', a);
    return url.substr(a, b == std::string::npos ? std::string::npos : b - a);
}

// OpenAI-style reply: {"choices":[{"message":{"role":"assistant","content":"..."}}]}
inline std::string chatContent(const std::string& body) {
    size_t m = body.find("\"message\"");
    return jsonString(body, "content", m == std::string::npos ? 0 : m);
}

// "tree=1011, cloud=1012" -> {tree:1011, cloud:1012}; names are lowercase a-z0-9_
inline std::unordered_map<std::string, int> parseExtras(const std::string& s) {
    std::unordered_map<std::string, int> out;
    std::string item;
    auto flush = [&]() {
        size_t eq = item.find('=');
        if (eq != std::string::npos && eq > 0) {
            std::string name = item.substr(0, eq), num = item.substr(eq + 1);
            // trim ends only: "bad name" (inner space) must stay invalid
            auto trimEnds = [](std::string& t) {
                size_t a = 0, b = t.size();
                while (a < b && std::isspace((unsigned char)t[a])) ++a;
                while (b > a && std::isspace((unsigned char)t[b - 1])) --b;
                t = t.substr(a, b - a);
            };
            trimEnds(name); trimEnds(num);
            for (auto& ch : name) ch = (char)std::tolower((unsigned char)ch);
            bool nameOk = !name.empty() && name.size() <= 16;
            for (char c : name) if (!(std::isalnum((unsigned char)c) || c == '_')) nameOk = false;
            bool numOk = !num.empty() && num.size() <= 5;
            for (char c : num) if (!std::isdigit((unsigned char)c)) numOk = false;
            if (nameOk && numOk) {
                int id = std::atoi(num.c_str());
                if (id >= 1 && id <= 20000) out[name] = id;
            }
        }
        item.clear();
    };
    for (char c : s) { if (c == ',' || c == ';' || c == '\n') flush(); else item += c; }
    flush();
    return out;
}

inline bool isLocalUrl(const std::string& u) {
    return u.find("localhost") != std::string::npos || u.find("127.0.0.1") != std::string::npos ||
           u.find("[::1]") != std::string::npos;
}

// 0.8 -> "0.80" without depending on the C locale
inline std::string decimal2(double v) {
    if (v < 0) v = 0;
    long long x = (long long)(v * 100.0 + 0.5);
    std::string f = std::to_string(x % 100);
    if (f.size() < 2) f = "0" + f;
    return std::to_string(x / 100) + "." + f;
}

inline std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace((unsigned char)s[a])) ++a;
    while (b > a && std::isspace((unsigned char)s[b - 1])) --b;
    return s.substr(a, b - a);
}

inline std::string chatBody(const std::string& model, const std::string& system, const std::string& user,
                            int maxTokens, double temperature, const std::string& reasoningEffort = "") {
    std::string effort;
    for (char c : reasoningEffort) if (std::isalnum((unsigned char)c)) effort += (char)std::tolower((unsigned char)c);
    std::string extra = effort.empty() ? "" : ",\"reasoning_effort\":\"" + effort + "\"";
    return "{\"model\":\"" + jsonEscape(model) + "\",\"messages\":[{\"role\":\"system\",\"content\":\"" +
           jsonEscape(system) + "\"},{\"role\":\"user\",\"content\":\"" + jsonEscape(user) +
           "\"}],\"temperature\":" + decimal2(temperature) + ",\"max_tokens\":" + std::to_string(maxTokens) +
           extra + ",\"stream\":false}";
}

// Friendly text for a failed HTTP call.
inline std::string httpError(int code, const std::string& serverMsg) {
    if (code <= 0) return "Could not reach the server. Check the API URL and your internet connection.";
    if (code == 401 || code == 403) return "The API key was rejected. Check the key and API URL in the mod settings.";
    if (code == 404) return "Model or URL not found. Check the Model name and API URL in the mod settings.";
    if (code == 429) return "Rate limit hit. Free tiers allow only a few requests per minute and a daily total. Wait a minute, or use Re-roll (free).";
    return "Request failed (" + std::to_string(code) + "): " + serverMsg.substr(0, 110);
}

// Insert newlines so text fits a label without a wrapping API.
inline std::string wrap(const std::string& s, size_t width) {
    std::string out, line;
    size_t i = 0;
    while (i < s.size()) {
        size_t j = s.find(' ', i);
        std::string word = s.substr(i, j == std::string::npos ? std::string::npos : j - i);
        if (!line.empty() && line.size() + 1 + word.size() > width) { out += line + "\n"; line.clear(); }
        line += (line.empty() ? "" : " ") + word;
        if (j == std::string::npos) break;
        i = j + 1;
    }
    return out + line;
}

// "d_cloud_01_001.png" -> "cloud"; "d_01_001.png" -> "misc". Only decoration frames ("d_" prefix) qualify.
inline bool themeFromFrame(const char* frame, std::string& theme) {
    if (!frame || frame[0] != 'd' || frame[1] != '_') return false;
    theme.clear();
    for (const char* c = frame + 2; *c && *c != '_' && *c != '.' && !std::isdigit((unsigned char)*c); ++c)
        if (std::isalpha((unsigned char)*c)) theme += (char)std::tolower((unsigned char)*c);
    if (theme.size() > 12) theme.resize(12);
    if (theme.empty()) theme = "misc";
    return true;
}

// "gemini-3.8-flash, gemini-3.6-flash ,x" -> ["gemini-3.8-flash","gemini-3.6-flash","x"] (max 4)
inline std::vector<std::string> splitModels(const std::string& s) {
    std::vector<std::string> out;
    std::string cur;
    for (char c : s + ",") {
        if (c == ',' || c == ';' || c == '\n') {
            auto t = trim(cur);
            if (!t.empty() && out.size() < 4) out.push_back(t);
            cur.clear();
        } else cur += c;
    }
    return out;
}

} // namespace util
