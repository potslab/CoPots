// Standalone check of the 5x7 glyph coverage: dumps the characters that used to
// draw as '?' so the fix can be eyeballed instead of trusted.
#include <cstdio>
#include <string>

#include "hg/font.hpp"

namespace {

void dump(const char* label, char32_t cp) {
  const bool ok = hg::font::drawable(cp);
  const char* g = hg::font::glyph(cp);
  std::printf("U+%04X  %-10s drawable=%s  cols=%d\n", static_cast<unsigned>(cp), label, ok ? "yes" : "NO",
              hg::font::columns(cp));
  for (int row = 0; row < 7; ++row) {
    std::printf("        ");
    for (int col = 0; col < 5; ++col) std::putchar(g[row * 5 + col] == '#' ? '#' : '.');
    std::putchar('\n');
  }
  std::putchar('\n');
}

}  // namespace

int main() {
  struct { const char* name; char32_t cp; } cases[] = {
      {"em dash", 0x2014}, {"en dash", 0x2013}, {"ellipsis", 0x2026}, {"arrow", 0x2192},
      {"numero", 0x2116},  {"l-quote", 0x201C}, {"r-quote", 0x201D},  {"low-quote", 0x201E},
      {"apos-l", 0x2018},  {"apos-r", 0x2019},  {"question", 0x003F},
  };
  for (const auto& c : cases) dump(c.name, c.cp);

  // What the device actually prints: a Russian sentence full of typography.
  const std::string sample = "Готово — 3 из 5, № 7 … дальше →";
  std::printf("sample: %s\n", sample.c_str());
  std::printf("undrawable in sample: ");
  bool any = false;
  std::size_t at = 0;
  while (at < sample.size()) {
    const char32_t cp = hg::font::next(sample, at);
    if (cp == '\n' || hg::font::drawable(cp)) continue;
    std::printf("U+%04X ", static_cast<unsigned>(cp));
    any = true;
  }
  std::printf("%s\n", any ? "" : "none");
  return any ? 1 : 0;
}
