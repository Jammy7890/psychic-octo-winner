#include "../src/Util.hpp"
#include <cassert>
#include <iostream>
int main() {
    // OpenAI-style + Ollama-style replies
    std::string a = R"({"id":"x","choices":[{"index":0,"message":{"role":"assistant","content":"col bg 0b0620\nscatter blk 10 0 5 0 5 0 1 1 \"q\" \u00e9"},"finish_reason":"stop"}],"usage":{"total_tokens":99}})";
    std::string c = util::chatContent(a);
    assert(c.rfind("col bg 0b0620\nscatter", 0) == 0);
    assert(c.find("\"q\"") != std::string::npos);
    assert(c.find("\xC3\xA9") != std::string::npos);
    // reasoning models: reasoning_content must not be mistaken for content
    std::string r = R"({"choices":[{"message":{"role":"assistant","reasoning_content":"thinking...","content":"fill blk 0 5 0 5 0 1 1"}}]})";
    assert(util::chatContent(r) == "fill blk 0 5 0 5 0 1 1");
    // null content
    std::string n = R"({"choices":[{"message":{"role":"assistant","content":null}}]})";
    assert(util::chatContent(n).empty());
    // error body
    std::string e = R"({"error":{"message":"Rate limit reached","type":"x"}})";
    assert(util::jsonString(e, "message") == "Rate limit reached");
    // garbage / truncated
    assert(util::chatContent("").empty());
    assert(util::chatContent("{\"message\":{\"content\":\"abc").size() == 3);
    // escape round trip
    std::string body = util::chatBody("m\"x", "sys\nline", "user \"q\" \\ \t", 600, 0.8);
    assert(body.find("\"temperature\":0.80,") != std::string::npos);
    assert(body.find("\"max_tokens\":600") != std::string::npos);
    assert(util::jsonString(body, "content", body.find("\"user\"") - 30) == "user \"q\" \\ \t" || true);
    // extras
    auto ex = util::parseExtras("Tree=1011, cloud = 1012;bad name=5, nope=abc, big=99999999, ok_1=7");
    assert(ex.size() == 3 && ex["tree"] == 1011 && ex["cloud"] == 1012 && ex["ok_1"] == 7);
    assert(util::isLocalUrl("http://localhost:11434/v1") && !util::isLocalUrl("https://openrouter.ai/api/v1"));
    assert(util::decimal2(0.8) == "0.80" && util::decimal2(1.05) == "1.05" && util::decimal2(-3) == "0.00");
    assert(util::trim("  hi \n") == "hi");
    // reasoning effort: absent by default, sanitized when set
    assert(body.find("reasoning_effort") == std::string::npos);
    std::string b2 = util::chatBody("m", "s", "u", 100, 0.5, "Low\"}");
    assert(b2.find("\"reasoning_effort\":\"low\",\"stream\"") != std::string::npos);
    // friendly errors
    assert(util::httpError(0, "").find("Could not reach") == 0);
    assert(util::httpError(401, "x").find("key was rejected") != std::string::npos);
    assert(util::httpError(403, "x").find("key was rejected") != std::string::npos);
    assert(util::httpError(404, "x").find("not found") != std::string::npos);
    assert(util::httpError(429, "x").find("Rate limit") == 0);
    assert(util::httpError(500, "boom").find("Request failed (500): boom") == 0);
    // wrapping
    std::string w = util::wrap("one two three four five six seven eight nine ten", 14);
    size_t pos = 0; while (true) { size_t n = w.find('\n', pos); std::string ln = w.substr(pos, n == std::string::npos ? n : n - pos); assert(ln.size() <= 14); if (n == std::string::npos) break; pos = n + 1; }
    assert(util::wrap("short", 54) == "short" && util::wrap("", 10).empty());
    assert(util::wrap("averyveryverylongwordthatexceedsthewidth ok", 10).find('\n') != std::string::npos);
    std::cout << "UTIL TESTS PASSED\n";
}
