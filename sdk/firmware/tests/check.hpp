// Tiny self-registering test harness (no external dependencies).
#pragma once

#include <cstdio>
#include <cstdlib>
#include <functional>
#include <string>
#include <type_traits>
#include <vector>

namespace check {

struct Case {
  const char* name;
  std::function<void()> fn;
};

inline std::vector<Case>& registry() {
  static std::vector<Case> cases;
  return cases;
}

inline int& failures() {
  static int n = 0;
  return n;
}

struct Register {
  Register(const char* name, std::function<void()> fn) { registry().push_back({name, std::move(fn)}); }
};

inline void fail(const char* file, int line, const std::string& what) {
  ++failures();
  std::printf("  FAIL %s:%d: %s\n", file, line, what.c_str());
}

// Renders a value for the CHECK_EQ diagnostic. Strings print as themselves;
// anything else that can go through std::to_string does; the rest stays opaque,
// which is enough to tell "wrong value" from "wrong type".
inline std::string show(const std::string& v) { return "\"" + v + "\""; }
inline std::string show(const char* v) { return v ? std::string("\"") + v + "\"" : "(null)"; }
inline std::string show(bool v) { return v ? "true" : "false"; }
inline std::string show(char v) { return std::string(1, v); }
template <typename T>
inline std::string show(const T& v) {
  if constexpr (std::is_arithmetic_v<T> || std::is_enum_v<T>) {
    return std::to_string(static_cast<long long>(v));
  } else {
    return "(value)";
  }
}

inline void fail_eq(const char* file, int line, const std::string& what, const std::string& a,
                    const std::string& b) {
  ++failures();
  std::printf("  FAIL %s:%d: %s  (left=%s right=%s)\n", file, line, what.c_str(), a.c_str(), b.c_str());
}

inline int run_all() {
  // CHECK_FILTER narrows the run to cases whose name contains it: with a few
  // hundred cases a full pass is slow to iterate on.
  const char* filter = std::getenv("CHECK_FILTER");
  int failed_cases = 0;
  int ran = 0;
  for (auto& c : registry()) {
    if (filter && *filter && std::string(c.name).find(filter) == std::string::npos) continue;
    ++ran;
    int before = failures();
    c.fn();
    bool ok = failures() == before;
    if (!ok) ++failed_cases;
    std::printf("%s %s\n", ok ? "[ ok ]" : "[FAIL]", c.name);
  }
  std::printf("\n%d cases, %d failed\n", ran, failed_cases);
  return failed_cases ? 1 : 0;
}

}  // namespace check

#define CHECK_CAT2(a, b) a##b
#define CHECK_CAT(a, b) CHECK_CAT2(a, b)
#define TEST(name)                                                              \
  static void CHECK_CAT(test_fn_, __LINE__)();                                  \
  static check::Register CHECK_CAT(test_reg_, __LINE__)(name, CHECK_CAT(test_fn_, __LINE__)); \
  static void CHECK_CAT(test_fn_, __LINE__)()

#define CHECK(cond)                                    \
  do {                                                 \
    if (!(cond)) check::fail(__FILE__, __LINE__, #cond); \
  } while (0)

#define CHECK_EQ(a, b)                                                                   \
  do {                                                                                   \
    auto _va = (a);                                                                      \
    auto _vb = (b);                                                                      \
    if (!(_va == _vb))                                                                   \
      check::fail_eq(__FILE__, __LINE__, std::string(#a " == " #b), check::show(_va),    \
                     check::show(_vb));                                                  \
  } while (0)
