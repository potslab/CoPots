// Rich text for the CoPots chat transcript: a small Markdown subset parsed into
// blocks and laid out in a fixed-width column. Pure functions of the input, so
// the banded renderer can call them once per framebuffer window and get the
// same pixels each time (like every other Ui draw).
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "hg/canvas.hpp"

namespace hg::rich {

struct Inline {
  std::string text;
  bool bold = false;
  bool italic = false;
  bool code = false;
};

struct Block {
  enum class Kind : uint8_t {
    Paragraph,  // inline runs, wrapped
    Heading,    // level 1..3
    ListItem,   // bullet or numbered
    Quote,      // accent bar on the left
    Code,       // fenced code block, one line per item
    Rule,       // horizontal line
    Table,      // head + rows
    Chart,      // bar/line chart, vector drawn
    Image,      // RGB565 bitmap, or a placeholder with alt text
  };
  Kind kind = Kind::Paragraph;
  // Paragraph / Heading / ListItem / Quote:
  std::vector<Inline> runs;
  int level = 1;          // heading level or list indent
  std::string marker;     // list marker ("-", "1.")
  // Code:
  std::vector<std::string> lines;
  // Table:
  std::vector<std::string> head;
  std::vector<std::vector<std::string>> rows;
  // Chart:
  bool chart_line = false;
  std::string title, unit;
  std::vector<std::string> labels;
  std::vector<float> values;
  // Image:
  int image_w = 0, image_h = 0;
  const uint16_t* pixels = nullptr;  // native RGB565, image_w * image_h; null => placeholder
  std::string alt;
};

// Parse the Markdown subset the cube can display: headings (#..###), fenced
// code, bullet/numbered lists, block quotes, rules, pipe tables, paragraphs and
// inline **bold**, *italic*, `code`, [text](url).
std::vector<Block> parse_markdown(std::string_view text);

// A block ready to draw: wrapped lines and colours resolved for a width.
struct Element {
  enum class Type : uint8_t { Text, CodeLine, Rule, TableGrid, Chart, Image, Gap };
  Type type = Type::Text;
  int y = 0, h = 0;
  int indent = 0;
  // Text:
  std::vector<Inline> spans;
  int scale = 1;
  bool bold = false;
  bool quote = false;
  bool bullet = false;
  bool code_bg = false;
  bool dim = false;
  uint16_t colour = 0;
  // Table:
  int cols = 0;
  std::vector<int> col_w;
  struct Cell {
    std::vector<std::vector<Inline>> lines;  // each line is styled runs
  };
  std::vector<Cell> cells;  // row-major, cols per row
  std::vector<int> row_h;
  // Chart / Image:
  bool chart_line = false;
  std::string title, unit;
  std::vector<std::string> labels;
  std::vector<float> values;
  int image_w = 0, image_h = 0;
  const uint16_t* pixels = nullptr;
  std::string alt;
};

struct Doc {
  std::vector<Element> elements;
  int height = 0;
};

// Lay out blocks into a column `width` pixels wide at the UI text scale `scale`
// (1 on the 240x320 board). Vertical rhythm uses the same line height as the Ui.
Doc layout(const std::vector<Block>& blocks, int width, int scale);

// Draw the laid-out document into a rectangle of height `height`: only the part
// inside [clip_y0, clip_y1) is drawn. `x0, y0` is the top-left corner; the
// caller has already painted the bubble. `panel` is the bubble fill, used for
// the code chip background.
void draw(Canvas& c, const Doc& doc, int x0, int y0, int width, int height, int clip_y0, int clip_y1, int scale,
          uint16_t fg, uint16_t dim, uint16_t accent, uint16_t panel);

// The height of a block list (convenience for the chat layout).
inline int measure(const std::vector<Block>& blocks, int width, int scale) {
  return layout(blocks, width, scale).height;
}

}  // namespace hg::rich
