#ifndef CCX_MORTAR_ORDER_AUTO_H
#define CCX_MORTAR_ORDER_AUTO_H
#include <string>
#include <string_view>

// Launcher-only inspection. No input expansion, rewriting or numeric changes.
namespace ccx_mortar_auto {
inline bool eligible(bool gpu, std::wstring_view enabled, std::wstring_view order) {
    // Keep the bridge's case-sensitive order validation. An invalid explicit
    // value must not silently become a valid automatic choice.
    return gpu && enabled == L"1" && (order.empty() || order == L"default");
}
class Scanner {
    bool contact_ = false, continuation_ = false, card_mortar_ = false;
    bool found_ = false, include_ = false;
    void finish_card() {
        if (contact_ && card_mortar_) found_ = true;
        contact_ = continuation_ = card_mortar_ = false;
    }
    void parameters(std::string_view text, size_t begin) {
        for (size_t pos = begin; pos < text.size();) {
            size_t end = text.find(',', pos);
            if (end == std::string_view::npos) end = text.size();
            auto token = text.substr(pos, end - pos);
            // A duplicate TYPE follows the same last-parameter-wins rule as
            // contactpairs.f. MORTAR-prefixed unknown values do not match.
            if (token.substr(0, 5) == "TYPE=") card_mortar_ = token == "TYPE=MORTAR";
            pos = end + 1;
        }
        continuation_ = !text.empty() && text.back() == ',';
        if (!continuation_) finish_card();
    }
public:
    void line(std::string_view raw) {
        size_t first = raw.find_first_not_of(" \t\r\n");
        if (first == std::string_view::npos) return;
        // Skip ordinary node/element/data records without allocating a copy.
        if (raw[first] != '*' && !continuation_) return;
        std::string text;
        text.reserve(raw.size() - first);
        for (size_t i = first; i < raw.size(); ++i) {
            unsigned char c = static_cast<unsigned char>(raw[i]);
            if (c == '\r' || c == '\n') break;
            if (c == ' ' || c == '\t') continue;
            text.push_back(c >= 'a' && c <= 'z' ? char(c - 'a' + 'A') : char(c));
        }
        if (text.empty() || text.compare(0, 2, "**") == 0) return;
        if (text[0] == '*') {
            finish_card();
            auto comma = text.find(',');
            auto keyword = std::string_view(text).substr(0, comma);
            if (keyword == "*INCLUDE") include_ = true;
            if (keyword != "*CONTACTPAIR") return;
            contact_ = true;
            if (comma == std::string::npos) { finish_card(); return; }
            parameters(text, comma + 1);
        } else if (contact_ && continuation_) {
            parameters(text, 0);
        }
    }
    void finish() { finish_card(); }
    bool has_mortar() const { return found_; }
    bool has_include() const { return include_; }
};
}
#endif
