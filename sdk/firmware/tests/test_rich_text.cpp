// Rich-text parser/layout and the CoPots touch conversation screen: Markdown
// blocks, tables, charts, inline styling and the scrollable bubble transcript.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "check.hpp"
#include "hg/rich_text.hpp"
#include "hg/ui.hpp"

namespace {

struct FakeDisplay : hg::Display {
  hg::DisplayInfo d;
  std::vector<uint16_t> fb;
  explicit FakeDisplay(int w = 240, int h = 320) : fb(static_cast<size_t>(w * h)) {
    d.width = static_cast<uint16_t>(w);
    d.height = static_cast<uint16_t>(h);
    d.emissive = true;
  }
  hg::DisplayInfo info() const override { return d; }
  uint16_t* framebuffer() override { return fb.data(); }
  void flush(uint16_t, uint16_t) override {}
};

void dump_ppm(const FakeDisplay& display, const char* path) {
  FILE* f = std::fopen(path, "wb");
  if (!f) return;
  std::fprintf(f, "P6\n%d %d\n255\n", display.d.width, display.d.height);
  for (uint16_t px : display.fb) {
    // fb is stored native RGB565 as the Canvas writes it (swap_bytes false).
    const unsigned r = (px >> 11) & 0x1F, g = (px >> 5) & 0x3F, b = px & 0x1F;
    const unsigned char rgb[3] = {static_cast<unsigned char>((r * 255) / 31),
                                  static_cast<unsigned char>((g * 255) / 63),
                                  static_cast<unsigned char>((b * 255) / 31)};
    std::fwrite(rgb, 1, 3, f);
  }
  std::fclose(f);
}

}  // namespace

TEST("rich: markdown blocks and inline styles") {
  const char* md =
      "# Title\n"
      "Plain **bold** and *italic* with `code` and [link](https://x).\n"
      "- one\n"
      "- two\n"
      "1. first\n"
      "> quoted\n"
      "---\n"
      "```\nint x = 1;\n```\n"
      "| A | B |\n| --- | --- |\n| 1 | 2 |\n";
  const auto blocks = hg::rich::parse_markdown(md);
  bool heading = false, list = false, numbered = false, quote = false, rule = false, code = false, table = false;
  bool bold = false, italic = false, inline_code = false;
  for (const auto& b : blocks) {
    switch (b.kind) {
      case hg::rich::Block::Kind::Heading: heading = true; break;
      case hg::rich::Block::Kind::ListItem:
        list = true;
        if (b.marker == "1.") numbered = true;
        break;
      case hg::rich::Block::Kind::Quote: quote = true; break;
      case hg::rich::Block::Kind::Rule: rule = true; break;
      case hg::rich::Block::Kind::Code: code = true; break;
      case hg::rich::Block::Kind::Table: table = b.head.size() == 2 && b.rows.size() == 1; break;
      case hg::rich::Block::Kind::Paragraph:
        for (const auto& r : b.runs) {
          if (r.bold) bold = true;
          if (r.italic) italic = true;
          if (r.code) inline_code = true;
        }
        break;
      default: break;
    }
  }
  CHECK(heading);
  CHECK(list);
  CHECK(numbered);
  CHECK(quote);
  CHECK(rule);
  CHECK(code);
  CHECK(table);
  CHECK(bold);
  CHECK(italic);
  CHECK(inline_code);
}

TEST("rich: table and chart layout fit width and have height") {
  const char* md =
      "| Column one | Column two |\n| --- | --- |\n| long cell that wraps across lines | 42 |\n";
  auto blocks = hg::rich::parse_markdown(md);
  const auto doc = hg::rich::layout(blocks, 180, 1);
  CHECK(doc.height > 20);
  bool table = false;
  for (const auto& e : doc.elements) {
    if (e.type == hg::rich::Element::Type::TableGrid) {
      table = true;
      CHECK_EQ(e.cols, 2);
      CHECK(e.col_w.size() == 2);
      int sum = 0;
      for (int w : e.col_w) sum += w;
      CHECK_EQ(sum, 180);
    }
  }
  CHECK(table);

  auto chart = hg::rich::parse_markdown(
      "```chart\n{\"chart\":\"bar\",\"title\":\"Sales\",\"labels\":[\"jan\",\"feb\",\"mar\"],"
      "\"values\":[10,20,15],\"unit\":\"pcs\"}\n```\n");
  CHECK_EQ(chart.size(), size_t(1));
  CHECK(chart[0].kind == hg::rich::Block::Kind::Chart);
  CHECK_EQ(chart[0].values.size(), size_t(3));
  CHECK_EQ(chart[0].labels.size(), size_t(3));
  const auto cdoc = hg::rich::layout(chart, 180, 1);
  CHECK(cdoc.height > 40);
  bool drew_chart = false;
  for (const auto& e : cdoc.elements)
    if (e.type == hg::rich::Element::Type::Chart) drew_chart = true;
  CHECK(drew_chart);
}

TEST("rich: image placeholder") {
  hg::rich::Block b;
  b.kind = hg::rich::Block::Kind::Image;
  b.alt = "sales chart";
  const auto doc = hg::rich::layout({b}, 180, 1);
  CHECK(doc.height >= 40);
  CHECK(doc.elements.size() == 1);
  CHECK(doc.elements[0].type == hg::rich::Element::Type::Image);
}

TEST("ui: conversation transcript layout, scroll and timer") {
  FakeDisplay display;
  hg::Ui ui(display);
  hg::UiModel m;
  m.screen = hg::Screen::Responding;
  m.conversation = true;
  m.hero = true;
  m.potsy = false;
  m.hint = "Tap";
  m.battery = 80;
  m.turn_active = true;
  m.turn_started_ms = 1000;
  m.now_ms = 5000;
  hg::ChatLine u;
  u.role = hg::ChatRole::User;
  u.text = "Hello, show me the table please";
  m.chat.push_back(u);
  hg::ChatLine t;
  t.role = hg::ChatRole::Tools;
  t.tools = {2, 2, 3};
  m.chat.push_back(t);
  hg::ChatLine a;
  a.role = hg::ChatRole::Assistant;
  a.text =
      "## Result\n"
      "Here is **bold** and a table:\n"
      "| A | B |\n| --- | --- |\n| 1 | 2 |\n";
  m.chat.push_back(a);
  for (int i = 0; i < 6; ++i) {
    hg::ChatLine more;
    more.role = hg::ChatRole::User;
    more.text = "More message " + std::to_string(i);
    m.chat.push_back(more);
  }
  ui.render(m);
  const int max_scroll = ui.chat_max_scroll(m);
  CHECK(max_scroll > 0);
  CHECK(ui.chat_view_bottom() > ui.chat_view_top());

  // Changing scroll repaints a different slice of the history.
  m.chat_scroll = 0;
  ui.render(m);
  if (const char* prefix = std::getenv("HG_CHAT_DUMP")) {
    const std::string p = std::string(prefix) + "_top.ppm";
    dump_ppm(display, p.c_str());
  }
  m.chat_scroll = max_scroll;
  ui.render(m);
  if (const char* prefix = std::getenv("HG_CHAT_DUMP")) {
    const std::string p = std::string(prefix) + "_bottom.ppm";
    dump_ppm(display, p.c_str());
  }
  m.chat_scroll = -1;
  m.turn_active = false;
  ui.render(m);
}
