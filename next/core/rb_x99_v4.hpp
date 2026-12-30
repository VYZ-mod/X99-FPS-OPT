#ifndef RB_X99_V4_HPP
#define RB_X99_V4_HPP
#include <string>
#include <algorithm>
#include <cctype>
#include <cwctype>

namespace rbx99v4 {
constexpr int kMinActivePhysicalCores = 10;
constexpr int kMaxActivePhysicalCores = 22;
inline bool supportedActiveCoreCount(int count) { return count >= kMinActivePhysicalCores && count <= kMaxActivePhysicalCores; }
inline std::string decodeAsciiPrefix(const unsigned char* bytes, size_t len) {
    std::string out;
    out.reserve(len);
    for (size_t i = 0; i < len; ++i) out.push_back(static_cast<char>(bytes[i]));
    return out;
}
inline std::wstring decodeWidePrefix(const unsigned char* bytes, size_t len) {
    std::wstring out;
    out.reserve(len);
    for (size_t i = 0; i < len; ++i) out.push_back(static_cast<wchar_t>(bytes[i]));
    return out;
}
/* Accept any E5-26xx/E5-46xx v4 Broadwell-EP SKU (including E5-2680 v4,
   E5-2697A v4, etc.) and Broadwell-E Core i7-68xx/69xx SKUs (e.g. i7-6950X).
   Leading spaces in CPUID brand strings are trimmed safely. */
inline bool supportedSku(const std::string& brand) {
    std::string s = brand;
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c){ return (char)std::tolower(c); });
    const auto first = s.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return false;
    s = s.substr(first);
    static const unsigned char kE5Bytes[] = {0x69, 0x6e, 0x74, 0x65, 0x6c, 0x28, 0x72, 0x29, 0x20, 0x78, 0x65, 0x6f, 0x6e, 0x28, 0x72, 0x29, 0x20, 0x63, 0x70, 0x75, 0x20, 0x65, 0x35, 0x2d};
    const std::string prefix = decodeAsciiPrefix(kE5Bytes, sizeof(kE5Bytes));
    if (s.find(prefix) == 0) {
        size_t p = prefix.size();
        if (p + 4 > s.size()) return false;
        if (s.compare(p, 2, "26") != 0 && s.compare(p, 2, "46") != 0) return false;
        for (size_t i = 0; i < 4; i++) if (s[p + i] < '0' || s[p + i] > '9') return false;
        p += 4;
        if (p < s.size() && s[p] >= 'a' && s[p] <= 'z') ++p;
        return s.compare(p, 3, " v4") == 0;
    }
    static const unsigned char kI7Bytes[] = {0x69, 0x6e, 0x74, 0x65, 0x6c, 0x28, 0x72, 0x29, 0x20, 0x63, 0x6f, 0x72, 0x65, 0x28, 0x74, 0x6d, 0x29, 0x20, 0x69, 0x37, 0x2d};
    const std::string i7Prefix = decodeAsciiPrefix(kI7Bytes, sizeof(kI7Bytes));
    if (s.find(i7Prefix) == 0) {
        size_t p = i7Prefix.size();
        if (p + 4 > s.size()) return false;
        if (s.compare(p, 2, "68") != 0 && s.compare(p, 2, "69") != 0) return false;
        for (size_t i = 0; i < 4; i++) if (s[p + i] < '0' || s[p + i] > '9') return false;
        p += 4;
        if (p < s.size() && s[p] >= 'a' && s[p] <= 'z') ++p;
        return p == s.size() || s[p] == ' ';
    }
    return false;
}
inline bool supportedSku(const std::wstring& brand) {
    std::wstring s = brand;
    std::transform(s.begin(), s.end(), s.begin(), [](wchar_t c){ return (wchar_t)towlower(c); });
    const auto first = s.find_first_not_of(L" \t\r\n");
    if (first == std::wstring::npos) return false;
    s = s.substr(first);
    static const unsigned char kE5Bytes[] = {0x69, 0x6e, 0x74, 0x65, 0x6c, 0x28, 0x72, 0x29, 0x20, 0x78, 0x65, 0x6f, 0x6e, 0x28, 0x72, 0x29, 0x20, 0x63, 0x70, 0x75, 0x20, 0x65, 0x35, 0x2d};
    const std::wstring prefix = decodeWidePrefix(kE5Bytes, sizeof(kE5Bytes));
    if (s.find(prefix) == 0) {
        size_t p = prefix.size();
        if (p + 4 > s.size()) return false;
        if (s.compare(p, 2, L"26") != 0 && s.compare(p, 2, L"46") != 0) return false;
        for (size_t i = 0; i < 4; i++) if (s[p + i] < L'0' || s[p + i] > L'9') return false;
        p += 4;
        if (p < s.size() && s[p] >= L'a' && s[p] <= L'z') ++p;
        return s.compare(p, 3, L" v4") == 0;
    }
    static const unsigned char kI7Bytes[] = {0x69, 0x6e, 0x74, 0x65, 0x6c, 0x28, 0x72, 0x29, 0x20, 0x63, 0x6f, 0x72, 0x65, 0x28, 0x74, 0x6d, 0x29, 0x20, 0x69, 0x37, 0x2d};
    const std::wstring i7Prefix = decodeWidePrefix(kI7Bytes, sizeof(kI7Bytes));
    if (s.find(i7Prefix) == 0) {
        size_t p = i7Prefix.size();
        if (p + 4 > s.size()) return false;
        if (s.compare(p, 2, L"68") != 0 && s.compare(p, 2, L"69") != 0) return false;
        for (size_t i = 0; i < 4; i++) if (s[p + i] < L'0' || s[p + i] > L'9') return false;
        p += 4;
        if (p < s.size() && s[p] >= L'a' && s[p] <= L'z') ++p;
        return p == s.size() || s[p] == L' ';
    }
    return false;
}
}
#endif
