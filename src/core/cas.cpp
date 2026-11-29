// Organic Synthesis Planner - CAS Registry Number validation implementation.
// SPDX-License-Identifier: Apache-2.0
//
// Pure C++20, no dependencies, fully offline.
#include "core/osp/cas.hpp"

#include <cctype>
#include <string>

namespace osp {
namespace {

// Characters accepted as separators inside a CAS number: ASCII hyphen plus a
// few common Unicode dashes users paste from documents, plus space/tab/_.
bool is_cas_separator(char32_t cp) noexcept {
    switch (cp) {
        case U'-':         // hyphen-minus
        case 0x2010u:      // hyphen
        case 0x2011u:      // non-breaking hyphen
        case 0x2012u:      // figure dash
        case 0x2013u:      // en dash
        case 0x2014u:      // em dash
        case 0x2015u:      // horizontal bar
        case U'_':         // underscore
        case U' ':         // space
        case U'\t':        // tab
            return true;
        default:
            return false;
    }
}

// Minimal UTF-8 decoder: yields code points, mapping invalid bytes to
// U+FFFD. Enough to recognise multi-byte dashes without a library.
class Utf8Reader {
public:
    explicit Utf8Reader(std::string_view s) : s_(s) {}

    // Returns false at end of input.
    bool next(char32_t& out) {
        while (i_ < s_.size()) {
            const unsigned char b0 = static_cast<unsigned char>(s_[i_]);
            if (b0 < 0x80) { out = b0; ++i_; return true; }
            std::size_t need = 0;
            char32_t base = 0;
            if ((b0 & 0xE0u) == 0xC0u)      { need = 1; base = b0 & 0x1Fu; }
            else if ((b0 & 0xF0u) == 0xE0u) { need = 2; base = b0 & 0x0Fu; }
            else if ((b0 & 0xF8u) == 0xF0u) { need = 3; base = b0 & 0x07u; }
            else { out = static_cast<char32_t>(b0); ++i_; return true; }  // invalid lead byte: pass the raw byte through so callers report it as a non-digit
            if (i_ + need >= s_.size()) {
                out = 0xFFFDu; i_ = s_.size(); return true;
            }
            char32_t cp = base;
            bool bad = false;
            for (std::size_t k = 1; k <= need; ++k) {
                const unsigned char bk = static_cast<unsigned char>(s_[i_ + k]);
                if ((bk & 0xC0u) != 0x80u) { bad = true; break; }
                cp = (cp << 6) | (bk & 0x3Fu);
            }
            i_ += need + 1;
            out = bad ? 0xFFFDu : cp;
            return true;
        }
        return false;
    }

private:
    std::string_view s_;
    std::size_t i_{0};
};

// Case-insensitive starts_with over ASCII.
bool iequals_prefix(std::string_view s, std::string_view prefix) noexcept {
    if (s.size() < prefix.size()) return false;
    for (std::size_t i = 0; i < prefix.size(); ++i) {
        const char a = static_cast<char>(
            std::tolower(static_cast<unsigned char>(s[i])));
        const char b = static_cast<char>(
            std::tolower(static_cast<unsigned char>(prefix[i])));
        if (a != b) return false;
    }
    return true;
}

// Strips an optional leading CAS label ("CAS", "CASRN", "CAS No.", "CAS #",
// "CAS:", "RN:") and any following whitespace/punctuation glue.
std::string_view strip_cas_label(std::string_view s) noexcept {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front())))
        s.remove_prefix(1);

    static constexpr std::string_view labels[] = {
        "casrn", "cas no.", "cas no", "cas #", "cas:", "cas-", "cas",
        "rn:", "rn ",
    };
    bool changed = true;
    while (changed) {
        changed = false;
        for (std::string_view lab : labels) {
            if (iequals_prefix(s, lab)) {
                s.remove_prefix(lab.size());
                changed = true;
                break;
            }
        }
        while (!s.empty() &&
               (std::isspace(static_cast<unsigned char>(s.front())) ||
                s.front() == '.' || s.front() == '#')) {
            s.remove_prefix(1);
            changed = true;
        }
    }
    return s;
}

}  // namespace

std::string normalize_cas_input(std::string_view raw) {
    std::string_view body = strip_cas_label(raw);
    std::string digits;
    Utf8Reader rd(body);
    char32_t cp{};
    while (rd.next(cp)) {
        if (cp >= U'0' && cp <= U'9') {
            digits.push_back(
                static_cast<char>('0' + static_cast<int>(cp - U'0')));
        }
        // separators are dropped; any other character is dropped from the
        // normalized candidate (parse_cas_number reports it as NonDigit).
    }
    return digits;
}

int cas_check_digit(std::string_view digits_without_check) {
    // Canonical CAS rule (CAS/ACS, mirrored by Wikipedia's worked example
    // for water 7732-18-5): weight the rightmost body digit by 1, the next
    // by 2, and so on leftwards; the check digit is sum % 10.
    // Worked examples pinned by the tests against real registry numbers:
    //   "6417"   -> 5   (7*1 + 1*2 + 4*3 + 6*4 = 45,  45 % 10 = 5)  64-17-5
    //   "773218" -> 5   (8*1 + 1*2 + 2*3 + 3*4 + 7*5 + 7*6 = 105,
    //                    105 % 10 = 5)                              7732-18-5
    //   "5000"   -> 0   (0*1 + 0*2 + 0*3 + 5*4 = 20,  20 % 10 = 0)  50-00-0
    //   "6756"   -> 1   (6*1 + 5*2 + 7*3 + 6*4 = 61,  61 % 10 = 1)  67-56-1
    //   "12345678" -> 0 (8*1 + 7*2 + 6*3 + 5*4 + 4*5 + 3*6 + 2*7 +
    //                    1*8 = 120, 120 % 10 = 0)                   123456-78-0
    // Returns -1 for empty input or non-digits (input cannot be a CAS body).
    if (digits_without_check.empty()) return -1;
    int sum = 0;
    int weight = 1;
    for (auto it = digits_without_check.rbegin();
         it != digits_without_check.rend(); ++it, ++weight) {
        const char ch = *it;
        if (ch < '0' || ch > '9') return -1;
        sum += (ch - '0') * weight;
    }
    return sum % 10;
}

std::optional<CasNumber> make_cas_number(std::string_view digits_all) {
    // Total digits including the check digit: 3..10 (search key up to 7
    // digits, per CAS/ACS, then the 2-digit segment, then the check digit).
    if (digits_all.size() < 3 || digits_all.size() > 10) return std::nullopt;
    for (char ch : digits_all)
        if (ch < '0' || ch > '9') return std::nullopt;

    const std::string_view body = digits_all.substr(0, digits_all.size() - 1);
    const int expected = cas_check_digit(body);
    if (expected < 0) return std::nullopt;
    const int actual = digits_all.back() - '0';
    if (expected != actual) return std::nullopt;

    // Segment layout: the two digits immediately before the check digit form
    // segment 2; everything earlier is segment 1 (the search key, at most 7
    // digits). For 3- and 4-digit totals segment 2 is a single digit.
    const std::size_t n = digits_all.size();
    const std::size_t seg2_len = n >= 5 ? 2 : 1;
    const std::size_t seg1_len = n - 1 - seg2_len;  // excludes check digit
    if (seg1_len > 7) return std::nullopt;

    const std::string seg1(digits_all.substr(0, seg1_len));
    const std::string seg2(digits_all.substr(seg1_len, seg2_len));
    const std::string check(1, digits_all.back());

    return CasNumber(seg1 + "-" + seg2 + "-" + check, std::string(digits_all),
                     actual);
}

CasParseResult parse_cas_number(std::string_view raw) {
    CasParseResult res;

    // Report a non-digit (after label/separator tolerance) distinctly rather
    // than lumping it in with length errors.
    std::string_view body = strip_cas_label(raw);
    {
        Utf8Reader rd(body);
        char32_t cp{};
        while (rd.next(cp)) {
            const bool digit = cp >= U'0' && cp <= U'9';
            if (!digit && !is_cas_separator(cp)) {
                res.reason = CasRejectReason::NonDigit;
                return res;
            }
        }
    }

    res.normalized = normalize_cas_input(raw);
    if (res.normalized.empty()) {
        res.reason = CasRejectReason::Empty;
        return res;
    }
    if (res.normalized.size() < 3) {
        res.reason = CasRejectReason::TooFewDigits;
        return res;
    }
    if (res.normalized.size() > 10) {
        res.reason = CasRejectReason::TooManyDigits;
        return res;
    }

    const std::size_t n = res.normalized.size();
    const std::size_t seg2_len = n >= 5 ? 2 : 1;
    const std::size_t seg1_len = n - 1 - seg2_len;
    if (seg1_len > 7) {
        res.reason = CasRejectReason::BadSegmentLengths;
        return res;
    }

    // View into res.normalized itself: std::string::substr would return a
    // temporary and leave the view dangling.
    const std::string_view body_digits =
        std::string_view(res.normalized).substr(0, res.normalized.size() - 1);
    const int expected = cas_check_digit(body_digits);
    const int actual = res.normalized.back() - '0';
    if (expected < 0 || expected != actual) {
        res.reason = CasRejectReason::BadCheckDigit;
        return res;
    }

    res.number = make_cas_number(res.normalized);
    if (!res.number) {
        res.reason = CasRejectReason::BadCheckDigit;
        return res;
    }
    res.reason = CasRejectReason::None;
    return res;
}

bool is_valid_cas_number(std::string_view raw) {
    return parse_cas_number(raw).ok();
}

}  // namespace osp
