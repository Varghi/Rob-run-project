#pragma once
#include <cstddef>
#include <string>

template <size_t N>
struct XorStr {
    char data[N];
    constexpr XorStr(const char (&s)[N]) : data{} {
        for (size_t i = 0; i < N; ++i) {
            data[i] = static_cast<char>(s[i] ^ static_cast<char>(0x5A + i * 7));
        }
    }
    std::string str() const {
        std::string out(N - 1, '\0');
        for (size_t i = 0; i < N - 1; ++i) {
            out[i] = static_cast<char>(data[i] ^ static_cast<char>(0x5A + i * 7));
        }
        return out;
    }
};

#define XS(s) (XorStr(s).str().c_str())
