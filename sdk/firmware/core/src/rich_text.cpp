#include "hg/rich_text.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "hg/font.hpp"

namespace hg::rich {
namespace {

constexpr uint16_t kText = rgb565(232, 238, 242);
constexpr uint16_t kDim = rgb565(132, 146, 160);
constexpr uint16_t kAccent = rgb565(242, 179, 61);
constexpr uint16_t kBlue = rgb565(90, 169, 242);
constexpr uint16_t kGreen = rgb565(61, 214, 140);
constexpr uint16_t kRule = rgb565(52, 62, 76);
constexpr uint16_t kCodeBg = rgb565(16, 22, 31);

int cols_for(int width_px, int scale) {
  const int cell = font::kCellWidth * (scale < 1 ? 1 : scale);
  return std::max(1, width_px / cell);
}

std::string trim(std::string_view s) {
  size_t a = 0, b = s.size();
  while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
  while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
  return std::string(s.substr(a, b - a));
}

void append_span(std::vector<Inline>& out, std::string_view text, bool bold, bool italic, bool code) {
  if (text.empty()) return;
  if (!out.empty() && out.back().bold == bold && out.back().italic == italic && out.back().code == code) {
    out.back().text.append(text);
    return;
  }
  Inline s;
  s.text.assign(text);
  s.bold = bold;
  s.italic = italic;
  s.code = code;
  out.push_back(std::move(s));
}

// Inline Markdown: **bold**, *italic*, `code`, [label](url) and \escapes.
std::vector<Inline> parse_inline(std::string_view s) {
  std::vector<Inline> out;
  bool bold = false, italic = false, code = false;
  std::string buf;
  auto flush = [&] {
    append_span(out, buf, bold, italic, code);
    buf.clear();
  };
  auto find_unescaped = [&](std::string_view needle, size_t from) -> size_t {
    for (size_t i = from; i + needle.size() <= s.size(); ++i) {
      if (s.compare(i, needle.size(), needle) != 0) continue;
      size_t bs = 0;
      for (size_t j = i; j > 0 && s[j - 1] == '\\'; --j) ++bs;
      if ((bs & 1) == 0) return i;
    }
    return std::string_view::npos;
  };
  size_t i = 0;
  while (i < s.size()) {
    const char ch = s[i];
    if (ch == '\\' && i + 1 < s.size()) {
      buf.push_back(s[i + 1]);
      i += 2;
      continue;
    }
    if (!code && ch == '`') {
      flush();
      code = true;
      ++i;
      continue;
    }
    if (code) {
      if (ch == '`') {
        flush();
        code = false;
      } else {
        buf.push_back(ch);
      }
      ++i;
      continue;
    }
    if (s.compare(i, 2, "**") == 0) {
      flush();
      bold = !bold;
      i += 2;
      continue;
    }
    if (ch == '*') {
      flush();
      italic = !italic;
      ++i;
      continue;
    }
    if (ch == '[') {
      const size_t close = s.find(']', i + 1);
      if (close != std::string_view::npos && close + 1 < s.size() && s[close + 1] == '(') {
        const size_t paren = s.find(')', close + 2);
        if (paren != std::string_view::npos) {
          flush();
          std::string label(s.substr(i + 1, close - i - 1));
          // For the glass cube the URL is noise: show the label, underlined via code chip style.
          append_span(out, label, bold, italic, false);
          i = paren + 1;
          continue;
        }
      }
    }
    buf.push_back(ch);
    ++i;
  }
  flush();
  // Drop accidental empty spans.
  out.erase(std::remove_if(out.begin(), out.end(), [](const Inline& x) { return x.text.empty(); }), out.end());
  (void)find_unescaped;
  return out;
}

// Split styled runs into words and spaces, wrap at `cols` display columns.
std::vector<std::vector<Inline>> wrap_runs(const std::vector<Inline>& runs, int cols) {
  struct Atom {
    std::string text;
    bool bold, italic, code;
    bool space;
  };
  std::vector<Atom> atoms;
  for (const Inline& r : runs) {
    std::string word;
    for (size_t i = 0; i < r.text.size();) {
      const char c = r.text[i];
      if (c == ' ' || c == '\t' || c == '\n') {
        if (!word.empty()) {
          atoms.push_back({word, r.bold, r.italic, r.code, false});
          word.clear();
        }
        if (c == ' ') atoms.push_back({" ", r.bold, r.italic, r.code, true});
        ++i;
      } else {
        // Copy one UTF-8 code point.
        const size_t start = i;
        ++i;
        while (i < r.text.size() && (static_cast<unsigned char>(r.text[i]) & 0xC0) == 0x80) ++i;
        word.append(r.text, start, i - start);
      }
    }
    if (!word.empty()) atoms.push_back({word, r.bold, r.italic, r.code, false});
  }
  cols = std::max(1, cols);
  std::vector<std::vector<Inline>> lines;
  std::vector<Inline> line;
  int used = 0;
  auto flush = [&] {
    lines.push_back(line);
    line.clear();
    used = 0;
  };
  for (const Atom& a : atoms) {
    if (a.space) {
      if (used == 0 || used >= cols) continue;
      append_span(line, " ", a.bold, a.italic, a.code);
      ++used;
      continue;
    }
    const int w = static_cast<int>(font::length(a.text));
    if (used > 0 && used + w > cols) {
      flush();
      // A leading space of a wrapped line is not drawn.
    }
    // A word wider than the line is cut by display columns, never mid-code-point.
    std::string rest = a.text;
    while (static_cast<int>(font::length(rest)) > cols) {
      const size_t cut = font::prefix(rest, static_cast<size_t>(cols));
      append_span(line, std::string_view(rest).substr(0, cut), a.bold, a.italic, a.code);
      used = cols;
      flush();
      rest.erase(0, cut);
    }
    if (!rest.empty()) {
      if (used > 0 && used + static_cast<int>(font::length(rest)) > cols) flush();
      append_span(line, rest, a.bold, a.italic, a.code);
      used += static_cast<int>(font::length(rest));
    }
  }
  if (!line.empty() || lines.empty()) flush();
  // Trim trailing spaces per line.
  for (auto& l : lines) {
    while (!l.empty() && !l.back().text.empty()) {
      const char c = l.back().text.back();
      if (c == ' ') l.back().text.pop_back();
      if (!l.back().text.empty()) break;
      l.pop_back();
    }
  }
  return lines;
}

// A simple parse of numbers/labels for a fenced ```chart block. Accepts the
// compact form:  chart: bar|line "title" | "label": value, ...
std::vector<Block> parse_chart_block(const std::vector<std::string>& lines, const std::string& info) {
  Block b;
  b.kind = Block::Kind::Chart;
  // A JSON-ish object produced by the app or hand-written for tests.
  std::string all;
  for (const auto& l : lines) {
    all += l;
    all.push_back('\n');
  }
  auto str_value = [&](const char* key) -> std::string {
    const std::string pat = std::string("\"") + key + "\"";
    size_t p = all.find(pat);
    if (p == std::string::npos) return {};
    p = all.find(':', p + pat.size());
    if (p == std::string::npos) return {};
    ++p;
    while (p < all.size() && (all[p] == ' ' || all[p] == '\t')) ++p;
    if (p < all.size() && all[p] == '"') {
      ++p;
      std::string r;
      while (p < all.size() && all[p] != '"') {
        if (all[p] == '\\' && p + 1 < all.size()) ++p;
        r.push_back(all[p++]);
      }
      return r;
    }
    size_t e = p;
    while (e < all.size() && all[e] != ',' && all[e] != '}' && all[e] != '\n') ++e;
    return trim(std::string_view(all).substr(p, e - p));
  };
  auto arr_strings = [&](const char* key) -> std::vector<std::string> {
    std::vector<std::string> r;
    const std::string pat = std::string("\"") + key + "\"";
    size_t p = all.find(pat);
    if (p == std::string::npos) return r;
    p = all.find('[', p);
    if (p == std::string::npos) return r;
    size_t e = all.find(']', p);
    if (e == std::string::npos) e = all.size();
    std::string_view s = std::string_view(all).substr(p + 1, e - p - 1);
    size_t i = 0;
    while (i < s.size()) {
      while (i < s.size() && (s[i] == ' ' || s[i] == ',' || s[i] == '\n')) ++i;
      if (i >= s.size()) break;
      if (s[i] == '"') {
        ++i;
        std::string v;
        while (i < s.size() && s[i] != '"') {
          if (s[i] == '\\' && i + 1 < s.size()) ++i;
          v.push_back(s[i++]);
        }
        if (i < s.size()) ++i;
        r.push_back(std::move(v));
      } else {
        size_t j = i;
        while (j < s.size() && s[j] != ',' && s[j] != ' ' && s[j] != '\n') ++j;
        r.push_back(trim(s.substr(i, j - i)));
        i = j;
      }
    }
    return r;
  };
  auto arr_floats = [&](const char* key) -> std::vector<float> {
    std::vector<float> r;
    for (const auto& t : arr_strings(key)) {
      if (!t.empty()) r.push_back(std::strtof(t.c_str(), nullptr));
    }
    return r;
  };
  b.chart_line = str_value("chart") == "line" || info.find("line") != std::string::npos;
  b.title = str_value("title");
  b.unit = str_value("unit");
  b.labels = arr_strings("labels");
  b.values = arr_floats("values");
  if (b.values.empty()) {
    // Fallback: `label: value` lines.
    for (size_t i = 1; i < lines.size() && info.find("chart") != std::string::npos; ++i) {
      const size_t c = lines[i].find(':');
      if (c == std::string::npos) continue;
      const std::string v = trim(std::string_view(lines[i]).substr(c + 1));
      if (v.empty()) continue;
      b.labels.push_back(trim(std::string_view(lines[i]).substr(0, c)));
      b.values.push_back(std::strtof(v.c_str(), nullptr));
    }
  }
  if (b.values.empty()) {
    b.kind = Block::Kind::Code;
    b.lines = lines;
  }
  return {std::move(b)};
}

bool is_rule(std::string_view s) {
  int dashes = 0;
  for (char c : s) {
    if (c == '-') ++dashes;
    else if (c != ' ' && c != '\t' && c != '\r') return false;
  }
  return dashes >= 3;
}

bool is_table_sep(std::string_view s) {
  bool dash = false;
  for (char c : s) {
    if (c == '-') dash = true;
    else if (c != '|' && c != ':' && c != ' ' && c != '\t' && c != '\r') return false;
  }
  return dash && s.find('|') != std::string_view::npos;
}

std::vector<std::string> split_row(std::string_view s) {
  std::vector<std::string> cells;
  size_t a = 0;
  if (!s.empty() && s.front() == '|') a = 1;
  size_t b = s.size();
  if (b > a && s[b - 1] == '|') --b;
  std::string cur;
  for (size_t i = a; i < b; ++i) {
    if (s[i] == '|' && (i == 0 || s[i - 1] != '\\')) {
      cells.push_back(trim(cur));
      cur.clear();
    } else {
      cur.push_back(s[i]);
    }
  }
  cells.push_back(trim(cur));
  return cells;
}

std::vector<Block> parse_blocks(std::string_view text) {
  std::vector<std::string> raw;
  size_t i = 0;
  while (i <= text.size()) {
    size_t nl = text.find('\n', i);
    if (nl == std::string_view::npos) nl = text.size();
    std::string line(text.substr(i, nl - i));
    if (!line.empty() && line.back() == '\r') line.pop_back();
    raw.push_back(std::move(line));
    if (nl == text.size()) break;
    i = nl + 1;
  }
  std::vector<Block> out;
  for (size_t k = 0; k < raw.size();) {
    std::string_view line = raw[k];
    const std::string t = trim(line);
    if (t.empty()) {
      ++k;
      continue;
    }
    // Fenced code / chart.
    if (t.rfind("```", 0) == 0) {
      const std::string info = trim(std::string_view(t).substr(3));
      std::vector<std::string> body;
      ++k;
      while (k < raw.size() && trim(raw[k]).rfind("```", 0) != 0) {
        body.push_back(raw[k]);
        ++k;
      }
      if (k < raw.size()) ++k;
      if (info.find("chart") != std::string::npos) {
        auto c = parse_chart_block(body, info);
        out.push_back(std::move(c[0]));
      } else {
        Block b;
        b.kind = Block::Kind::Code;
        b.lines = std::move(body);
        out.push_back(std::move(b));
      }
      continue;
    }
    if (is_rule(t)) {
      Block b;
      b.kind = Block::Kind::Rule;
      out.push_back(std::move(b));
      ++k;
      continue;
    }
    // Pipe table: header row followed by a separator row.
    if (!t.empty() && t.front() == '|' && k + 1 < raw.size() && is_table_sep(raw[k + 1])) {
      Block b;
      b.kind = Block::Kind::Table;
      b.head = split_row(t);
      k += 2;
      while (k < raw.size()) {
        const std::string tt = trim(raw[k]);
        if (tt.empty() || tt.front() != '|') break;
        b.rows.push_back(split_row(tt));
        ++k;
      }
      out.push_back(std::move(b));
      continue;
    }
    // Headings.
    int level = 0;
    while (level < 3 && level < static_cast<int>(t.size()) && t[static_cast<size_t>(level)] == '#') ++level;
    if (level >= 1 && level < static_cast<int>(t.size()) && t[static_cast<size_t>(level)] == ' ') {
      Block b;
      b.kind = Block::Kind::Heading;
      b.level = level;
      const std::string_view rest = std::string_view(t).substr(static_cast<size_t>(level + 1));
      b.runs = parse_inline(rest);
      out.push_back(std::move(b));
      ++k;
      continue;
    }
    // Block quote / lists (single-line items; continuation lines become paragraphs).
    if (t.rfind("> ", 0) == 0 || t.rfind(">", 0) == 0) {
      Block b;
      b.kind = Block::Kind::Quote;
      std::string_view rest = std::string_view(t).substr(1);
      if (!rest.empty() && rest.front() == ' ') rest.remove_prefix(1);
      b.runs = parse_inline(rest);
      out.push_back(std::move(b));
      ++k;
      continue;
    }
    if ((t.rfind("- ", 0) == 0) || (t.rfind("* ", 0) == 0) || (t.rfind("+ ", 0) == 0)) {
      Block b;
      b.kind = Block::Kind::ListItem;
      b.marker = "-";
      b.level = 0;
      b.runs = parse_inline(std::string_view(t).substr(2));
      out.push_back(std::move(b));
      ++k;
      continue;
    }
    // Numbered list: digits then ". ".
    {
      size_t d = 0;
      while (d < t.size() && t[d] >= '0' && t[d] <= '9') ++d;
      if (d > 0 && d + 1 < t.size() && t[d] == '.' && t[d + 1] == ' ') {
        Block b;
        b.kind = Block::Kind::ListItem;
        b.marker = t.substr(0, d) + ".";
        b.level = 0;
        b.runs = parse_inline(std::string_view(t).substr(d + 2));
        out.push_back(std::move(b));
        ++k;
        continue;
      }
    }
    Block b;
    b.kind = Block::Kind::Paragraph;
    b.runs = parse_inline(t);
    out.push_back(std::move(b));
    ++k;
  }
  return out;
}

void draw_text_spans(Canvas& c, int x, int y, const std::vector<Inline>& spans, int scale, uint16_t fg,
                     uint16_t dim, uint16_t panel) {
  int pen = x;
  const int lh = Canvas::line_height(scale);
  for (const Inline& sp : spans) {
    if (sp.text.empty()) continue;
    const int w = Canvas::text_width(sp.text, scale);
    if (sp.code) {
      c.fill_rect(pen - 1, y - 1, w + 2, lh - 1, kCodeBg);
    }
    uint16_t col = sp.code ? kAccent : (sp.bold ? fg : fg);
    if (sp.italic) col = (col == fg) ? rgb565(214, 225, 235) : col;
    if (!sp.italic) {
      c.text(pen, y, sp.text, scale, col);
      if (sp.bold) c.text(pen + 1, y, sp.text, scale, col);
    } else {
      // Italic: draw each glyph with a 1px-per-row skew using the bitmap font.
      int gx = pen;
      size_t i = 0;
      while (i < sp.text.size()) {
        const size_t start = i;
        const char32_t cp = font::next(sp.text, i);
        const int cols = font::columns(cp);
        const char* g = font::glyph(cp);
        if (g && cols == 1) {
          for (int row = 0; row < font::kGlyphHeight; ++row) {
            const int skew = (row * scale) / 4;
            for (int col = 0; col < font::kGlyphWidth; ++col) {
              if (g[row * font::kGlyphWidth + col] == '#')
                c.fill_rect(gx + col * scale + skew + (y % 1), y + row * scale, scale, scale, col);
            }
          }
          if (sp.bold) {
            for (int row = 0; row < font::kGlyphHeight; ++row) {
              const int skew = (row * scale) / 4 + 1;
              for (int col = 0; col < font::kGlyphWidth; ++col) {
                if (g[row * font::kGlyphWidth + col] == '#')
                  c.fill_rect(gx + col * scale + skew, y + row * scale, scale, scale, col);
              }
            }
          }
          gx += font::kCellWidth * scale;
        } else {
          // CJK/wide glyph: fall back to the normal renderer for this code point.
          const std::string one = sp.text.substr(start, i - start);
          gx = c.text(gx, y, one, scale, col);
        }
      }
    }
    pen += w;
  }
  (void)dim;
  (void)panel;
}

}  // namespace

std::vector<Block> parse_markdown(std::string_view text) { return parse_blocks(text); }

Doc layout(const std::vector<Block>& blocks, int width, int scale) {
  Doc doc;
  const int s = std::max(1, scale);
  const int lh = Canvas::line_height(s);
  const int small_lh = Canvas::line_height(1);
  const int gap = 3 * s;
  int y = 0;
  auto add_gap = [&](int g) {
    if (doc.elements.empty() || g <= 0) return;
    Element e;
    e.type = Element::Type::Gap;
    e.y = y;
    e.h = g;
    y += g;
    doc.elements.push_back(std::move(e));
  };

  for (const Block& b : blocks) {
    switch (b.kind) {
      case Block::Kind::Paragraph:
      case Block::Kind::ListItem:
      case Block::Kind::Quote:
      case Block::Kind::Heading: {
        int ts = s;
        bool bold = false, quote = false, bullet = false;
        int indent = 0;
        uint16_t colour = kText;
        std::string marker;
        int cols = cols_for(width, ts);
        if (b.kind == Block::Kind::Heading) {
          ts = b.level == 1 ? std::min(2, s + 1) : s;
          if (b.level == 1) ts = 2;
          bold = true;
          colour = kAccent;
          cols = cols_for(width, ts);
        } else if (b.kind == Block::Kind::Quote) {
          quote = true;
          indent = 4 * s;
          colour = kDim;
          cols = cols_for(width - indent, ts);
        } else if (b.kind == Block::Kind::ListItem) {
          bullet = true;
          marker = b.marker;
          indent = (b.marker == "-" ? 3 : 4) * font::kCellWidth * s;
          cols = cols_for(width - indent, ts);
        }
        auto lines = wrap_runs(b.runs, cols);
        if (!doc.elements.empty()) add_gap(b.kind == Block::Kind::Heading ? gap + 1 : 1);
        for (size_t li = 0; li < lines.size(); ++li) {
          Element e;
          e.type = Element::Type::Text;
          e.y = y;
          e.h = lh;
          e.indent = indent;
          e.spans = lines[li];
          e.scale = ts;
          e.bold = bold;
          e.quote = quote;
          e.bullet = bullet && li == 0;
          e.colour = colour;
          e.code_bg = false;
          if (e.bullet) {
            std::string mk = marker == "-" ? "\xB7" : marker;  // middle dot for bullet
            // Use ASCII '-' when the font folds the bullet differently.
            e.alt = marker == "-" ? "-" : marker;
          }
          y += lh;
          doc.elements.push_back(std::move(e));
        }
        break;
      }
      case Block::Kind::Code: {
        add_gap(gap);
        const int code_cols = cols_for(width - 4 * s, s);
        for (const std::string& raw : b.lines) {
          std::string_view rest = raw;
          if (rest.empty()) {
            Element e;
            e.type = Element::Type::CodeLine;
            e.y = y;
            e.h = lh + 1;
            e.code_bg = true;
            e.scale = s;
            y += e.h;
            doc.elements.push_back(std::move(e));
            continue;
          }
          while (!rest.empty()) {
            const size_t cut = font::length(rest) > static_cast<size_t>(code_cols)
                                   ? font::prefix(rest, static_cast<size_t>(code_cols))
                                   : rest.size();
            Element e;
            e.type = Element::Type::CodeLine;
            e.y = y;
            e.h = lh + 1;
            e.code_bg = true;
            e.scale = s;
            e.colour = kGreen;
            Inline in;
            in.text = std::string(rest.substr(0, cut));
            e.spans.push_back(std::move(in));
            y += e.h;
            doc.elements.push_back(std::move(e));
            rest.remove_prefix(cut);
          }
        }
        break;
      }
      case Block::Kind::Rule: {
        add_gap(gap);
        Element e;
        e.type = Element::Type::Rule;
        e.y = y;
        e.h = 5 * s;
        y += e.h;
        doc.elements.push_back(std::move(e));
        break;
      }
      case Block::Kind::Table: {
        add_gap(gap);
        const int ncols = std::max<int>(1, [&] {
          int n = static_cast<int>(b.head.size());
          for (const auto& r : b.rows) n = std::max(n, static_cast<int>(r.size()));
          return n;
        }());
        Element e;
        e.type = Element::Type::TableGrid;
        e.cols = ncols;
        e.scale = s;
        e.y = y;
        e.col_w.resize(static_cast<size_t>(ncols));
        int base = width / ncols, rem = width % ncols;
        for (int i = 0; i < ncols; ++i) e.col_w[static_cast<size_t>(i)] = base + (i == ncols - 1 ? rem : 0);
        const int pad = 1 * s;
        const int rows_total = 1 + static_cast<int>(b.rows.size());
        e.cells.resize(static_cast<size_t>(rows_total) * static_cast<size_t>(ncols));
        e.row_h.resize(static_cast<size_t>(rows_total));
        for (int r = 0; r < rows_total; ++r) {
          int max_lines = 1;
          for (int ci = 0; ci < ncols; ++ci) {
            const std::string cell =
                r == 0 ? (ci < static_cast<int>(b.head.size()) ? b.head[static_cast<size_t>(ci)] : std::string())
                       : (ci < static_cast<int>(b.rows[static_cast<size_t>(r - 1)].size())
                              ? b.rows[static_cast<size_t>(r - 1)][static_cast<size_t>(ci)]
                              : std::string());
            const int inner = std::max(1, e.col_w[static_cast<size_t>(ci)] - 2 * pad);
            auto lines = wrap_runs(parse_inline(cell), cols_for(inner, s));
            max_lines = std::max(max_lines, static_cast<int>(lines.size()));
            e.cells[static_cast<size_t>(r * ncols + ci)].lines = std::move(lines);
          }
          e.row_h[static_cast<size_t>(r)] = max_lines * lh + 2 * pad;
        }
        int total_h = 0;
        for (int h : e.row_h) total_h += h;
        e.h = total_h;
        y += e.h;
        doc.elements.push_back(std::move(e));
        break;
      }
      case Block::Kind::Chart: {
        add_gap(gap);
        Element e;
        e.type = Element::Type::Chart;
        e.scale = s;
        e.y = y;
        e.chart_line = b.chart_line;
        e.title = b.title;
        e.unit = b.unit;
        e.labels = b.labels;
        e.values = b.values;
        e.h = (b.title.empty() ? 0 : lh + 2) + 54 + small_lh + 3;
        y += e.h;
        doc.elements.push_back(std::move(e));
        break;
      }
      case Block::Kind::Image: {
        add_gap(gap);
        Element e;
        e.type = Element::Type::Image;
        e.scale = s;
        e.y = y;
        e.image_w = b.image_w;
        e.image_h = b.image_h;
        e.pixels = b.pixels;
        e.alt = b.alt;
        if (b.pixels && b.image_w > 0 && b.image_h > 0) {
          const int dw = std::min({width, b.image_w, 200});
          e.h = std::max(1, std::min(200, b.image_h * dw / b.image_w));
        } else {
          e.h = 44 * 1;
        }
        y += e.h;
        doc.elements.push_back(std::move(e));
        break;
      }
    }
  }
  doc.height = y;
  return doc;
}

void draw(Canvas& c, const Doc& doc, int x0, int y0, int width, int height, int clip_y0, int clip_y1, int scale,
          uint16_t fg, uint16_t dim, uint16_t accent, uint16_t panel) {
  const int s = std::max(1, scale);
  const int lh = Canvas::line_height(s);
  const int small_lh = Canvas::line_height(1);
  (void)height;
  for (const Element& e : doc.elements) {
    const int ey = y0 + e.y;
    if (ey + e.h <= clip_y0 || ey >= clip_y1) continue;
    switch (e.type) {
      case Element::Type::Gap:
        break;
      case Element::Type::Text: {
        if (e.quote) c.fill_rect(x0, ey, 2 * s, e.h, accent);
        if (e.bullet) {
          const int bx = x0 + (e.alt.size() > 1 ? 0 : 2 * s);
          c.text(bx, ey, e.alt, s, e.colour ? e.colour : fg);
        }
        const uint16_t col = e.colour ? e.colour : fg;
        draw_text_spans(c, x0 + e.indent, ey, e.spans, e.scale, col, dim, panel);
        break;
      }
      case Element::Type::CodeLine: {
        c.fill_rect(x0, ey, width, e.h, kCodeBg);
        if (!e.spans.empty()) draw_text_spans(c, x0 + 2 * s, ey, e.spans, s, e.colour ? e.colour : kGreen, dim, kCodeBg);
        break;
      }
      case Element::Type::Rule:
        c.fill_rect(x0, ey + e.h / 2, width, 1, kRule);
        break;
      case Element::Type::TableGrid: {
        int ry = ey;
        for (size_t r = 0; r < e.row_h.size(); ++r) {
          int cx = x0;
          for (int ci = 0; ci < e.cols; ++ci) {
            const int cw = e.col_w[static_cast<size_t>(ci)];
            const bool head = r == 0;
            if (head) c.fill_rect(cx, ry, cw, e.row_h[r], rgb565(30, 42, 58));
            c.rect(cx, ry, cw, e.row_h[r], kRule);
            const Element::Cell& cell = e.cells[r * static_cast<size_t>(e.cols) + static_cast<size_t>(ci)];
            int ty = ry + 1;
            for (const auto& line : cell.lines) {
              draw_text_spans(c, cx + 1, ty, line, e.scale, head ? accent : fg, dim, panel);
              ty += lh;
            }
            cx += cw;
          }
          ry += e.row_h[r];
        }
        break;
      }
      case Element::Type::Chart: {
        int ty = ey;
        if (!e.title.empty()) {
          c.text(x0, ty, e.title.substr(0, static_cast<size_t>(std::max(1, width / (font::kCellWidth * s)))), s, fg);
          ty += lh + 2;
        }
        const int plot_h = 54;
        const int plot_x = x0 + 2, plot_w = std::max(1, width - 4);
        const int plot_y = ty;
        c.rect(plot_x, plot_y, plot_w, plot_h, kRule);
        if (!e.values.empty()) {
          float vmax = 0.001f, vmin = 0;
          for (float v : e.values) {
            vmax = std::max(vmax, v);
            vmin = std::min(vmin, v);
          }
          const int n = static_cast<int>(e.values.size());
          if (e.chart_line) {
            int px = 0, py = 0;
            for (int i = 0; i < n; ++i) {
              const float t = n > 1 ? static_cast<float>(i) / static_cast<float>(n - 1) : 0.5f;
              const int x = plot_x + 2 + static_cast<int>(t * (plot_w - 4));
              const int y = plot_y + plot_h - 3 - static_cast<int>((e.values[static_cast<size_t>(i)] - vmin) / (vmax - vmin) * (plot_h - 8));
              if (i > 0) {
                const int steps = std::max(std::abs(x - px), std::abs(y - py));
                for (int k = 0; k <= steps; ++k) {
                  const int lx = steps ? px + (x - px) * k / steps : x;
                  const int ly = steps ? py + (y - py) * k / steps : y;
                  c.fill_rect(lx, ly, 2, 2, accent);
                }
              }
              c.fill_rect(x - 1, y - 1, 3, 3, kBlue);
              px = x;
              py = y;
            }
          } else {
            const int gap = 2;
            const int bw = std::max(2, (plot_w - 4 - gap * (n - 1)) / n);
            for (int i = 0; i < n; ++i) {
              const int x = plot_x + 2 + i * (bw + gap);
              const int bh = std::max(1, static_cast<int>((e.values[static_cast<size_t>(i)] - vmin) / (vmax - vmin) * (plot_h - 6)));
              c.fill_rect(x, plot_y + plot_h - 2 - bh, bw, bh, accent);
            }
          }
        }
        ty += plot_h + 2;
        // Labels: as many as fit, at the left/right/middle of the plot.
        if (!e.labels.empty()) {
          const int n = static_cast<int>(e.labels.size());
          const int max_chars = std::max(1, (plot_w / std::max(1, std::min(n, 4))) / (font::kCellWidth));
          for (int i = 0; i < n && i < 4; ++i) {
            const size_t idx = n <= 4 ? static_cast<size_t>(i) : static_cast<size_t>(i * (n - 1) / 3);
            if (idx >= e.labels.size()) continue;
            const int lx = plot_x + (n <= 1 ? 0 : plot_w * i / std::min(n, 4));
            std::string lab = e.labels[idx].substr(0, static_cast<size_t>(std::max(1, max_chars - 1)));
            c.text(lx, ty, lab, 1, dim);
          }
        }
        break;
      }
      case Element::Type::Image: {
        if (e.pixels && e.image_w > 0 && e.image_h > 0) {
          const int dw = std::min(width, e.image_w);
          const int dh = std::min(e.h, e.image_h * dw / e.image_w);
          // Nearest-neighbour fit, clipped to the visible band via Canvas rows.
          for (int row = 0; row < dh; ++row) {
            const int sy = row * e.image_h / dh;
            for (int col = 0; col < dw; ++col) {
              const int sx = col * e.image_w / dw;
              c.pixel(x0 + col, ey + row, e.pixels[sy * e.image_w + sx]);
            }
          }
        } else {
          c.fill_round_rect(x0, ey, width, std::min(e.h, 40), 3 * s, rgb565(20, 28, 40));
          c.rect(x0, ey, width, std::min(e.h, 40), kRule);
          const std::string label = e.alt.empty() ? std::string("[image]") : e.alt;
          auto lines = wrap_text(label, cols_for(width - 8, 1));
          int ty = ey + 4;
          for (size_t i = 0; i < lines.size() && i < 3; ++i) {
            c.text(x0 + 4, ty, lines[i], 1, dim);
            ty += small_lh;
          }
        }
        break;
      }
    }
  }
  (void)fg;
  (void)accent;
  (void)panel;
}

}  // namespace hg::rich
