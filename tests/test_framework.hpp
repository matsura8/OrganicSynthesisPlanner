// Minimal assertion harness - no external test dependency.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstdio>
#include <exception>
#include <functional>
#include <string>
#include <vector>

namespace testfw {

struct Case {
    std::string name;
    std::function<void()> body;
};

inline std::vector<Case>& registry() {
    static std::vector<Case> r;
    return r;
}

struct Registrar {
    Registrar(std::string name, std::function<void()> body) {
        registry().push_back({std::move(name), std::move(body)});
    }
};

struct Failure : std::exception {
    std::string msg;
    explicit Failure(std::string m) : msg(std::move(m)) {}
    const char* what() const noexcept override { return msg.c_str(); }
};

inline int run_all() {
    int failed = 0;
    for (auto& c : registry()) {
        try {
            c.body();
            std::printf("[ PASS ] %s\n", c.name.c_str());
        } catch (const std::exception& e) {
            ++failed;
            std::printf("[ FAIL ] %s\n         %s\n", c.name.c_str(), e.what());
        }
    }
    std::printf("%zu checks, %d failed\n", registry().size(), failed);
    return failed == 0 ? 0 : 1;
}

}  // namespace testfw

#define TEST_CASE(name)                                                      \
    static void name();                                                      \
    static ::testfw::Registrar reg_##name(#name, name);                      \
    static void name()

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond))                                                         \
            throw ::testfw::Failure(std::string(__FILE__ ":") +             \
                                    std::to_string(__LINE__) +               \
                                    " CHECK(" #cond ") failed");            \
    } while (0)

#define CHECK_EQ(a, b)                                                       \
    do {                                                                     \
        if (!((a) == (b)))                                                   \
            throw ::testfw::Failure(std::string(__FILE__ ":") +             \
                                    std::to_string(__LINE__) +               \
                                    " CHECK_EQ(" #a ", " #b ") failed");    \
    } while (0)
