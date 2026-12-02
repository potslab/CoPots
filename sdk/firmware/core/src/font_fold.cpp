// What a code point becomes when the 5x7 font has no glyph of its own.
//
// The font carries ASCII, Latin-1, Russian Cyrillic and a short typographic
// set (dashes, quotes, an ellipsis, an arrow, №) plus the 12x12 CJK bitmaps.
// Everything else used to draw as a literal '?', which is what the owner saw
// in agent replies: models slip emoji and typographic symbols into a sentence
// no matter what the prompt says, and "Привет ? ?" reads as broken text.
//
// So an unknown code point is folded to a stand-in the font CAN draw (a bullet
// becomes '·', a check mark '+', a minus '-'), or dropped outright when there
// is no honest stand-in (emoji, joiners, variation selectors). Dropped
// characters keep their one column of advance, so nothing around them shifts.
#include <cstdint>

#include "hg/font.hpp"

namespace hg::font {
namespace {

struct Fold {
  char32_t cp;
  char32_t to;  // 0 = draw nothing
};

// Sorted by cp (binary search below). Symbols first, then the letters of
// neighbour languages that share a Latin or Russian shape.
const Fold kFold[] = {
    {0x00A0, ' '},    // no-break space
    {0x00AD, 0},      // soft hyphen: a break hint, not a mark
    {0x0131, 'i'},    // ı dotless i
    {0x0142, 'l'},    // ł
    {0x0152, 'O'},    // Œ
    {0x0153, 'o'},    // œ
    {0x0160, 'S'},    // Š
    {0x0161, 's'},    // š
    {0x0178, 'Y'},    // Ÿ
    {0x017D, 'Z'},    // Ž
    {0x017E, 'z'},    // ž
    {0x0192, 'f'},    // ƒ
    {0x02C6, '^'},    // ˆ
    {0x02DC, '~'},    // ˜
    {0x0402, 0x402},  // Ђ: Serbian letters outside the font borrow their
    {0x0403, 0x413},  // Ѓ   closest Russian shape
    {0x0404, 0x415},  // Є
    {0x0405, 0x405},  // Ѕ
    {0x0406, 0x418},  // І
    {0x0407, 0x418},  // Ї
    {0x0408, 0x408},  // Ј
    {0x0409, 0x41B},  // Љ
    {0x040A, 0x41D},  // Њ
    {0x040B, 0x40B},  // Ћ
    {0x040C, 0x41A},  // Ќ
    {0x040E, 0x423},  // Ў
    {0x040F, 0x414},  // Џ
    {0x0452, 0x442},  // ђ
    {0x0453, 0x433},  // ѓ
    {0x0454, 0x435},  // є
    {0x0455, 0x455},  // ѕ
    {0x0456, 0x456},  // і
    {0x0457, 0x456},  // ї
    {0x0458, 0x458},  // ј
    {0x0459, 0x43B},  // љ
    {0x045A, 0x43D},  // њ
    {0x045B, 0x45B},  // ћ
    {0x045C, 0x43A},  // ќ
    {0x045E, 0x443},  // ў
    {0x045F, 0x446},  // џ
    {0x2000, ' '},    // en quad .. hair space: all of them a plain space
    {0x2001, ' '},
    {0x2002, ' '},
    {0x2003, ' '},
    {0x2004, ' '},
    {0x2005, ' '},
    {0x2006, ' '},
    {0x2007, ' '},
    {0x2008, ' '},
    {0x2009, ' '},
    {0x200A, ' '},
    {0x200B, 0},      // zero-width space and the joiners
    {0x200C, 0},
    {0x200D, 0},
    {0x200E, 0},
    {0x200F, 0},
    {0x2010, '-'},    // hyphen, non-breaking hyphen, figure dash, horizontal bar
    {0x2011, '-'},
    {0x2012, '-'},
    {0x2015, '-'},
    {0x2022, 0x00B7},  // • bullet → ·
    {0x2026, 0x2026},  // … has its own glyph; listed so the table stays honest
    {0x202F, ' '},    // narrow no-break space
    {0x2030, '%'},    // ‰
    {0x2032, '\''},   // ′
    {0x2033, '"'},    // ″
    {0x2039, '<'},    // ‹
    {0x203A, '>'},    // ›
    {0x2044, '/'},    // ⁄
    {0x205F, ' '},    // medium mathematical space
    {0x20AC, 0x00A4},  // € → ¤ (the font has no euro sign)
    {0x2116, 0x2116},  // № has its own glyph
    {0x2122, 'T'},    // ™
    {0x2190, '<'},    // ←
    {0x2191, '^'},    // ↑
    {0x2192, 0x2192},  // → has its own glyph
    {0x2193, 'v'},    // ↓
    {0x2194, '-'},    // ↔
    {0x21D2, '>'},    // ⇒
    {0x2212, '-'},    // − the minus sign, not a hyphen
    {0x2215, '/'},    // ∕
    {0x2216, '\\'},   // ∖
    {0x2217, '*'},    // ∗
    {0x221E, '8'},    // ∞
    {0x2248, '~'},    // ≈
    {0x2260, '!'},    // ≠
    {0x2264, '<'},    // ≤
    {0x2265, '>'},    // ≥
    {0x226A, '<'},    // ≪
    {0x226B, '>'},    // ≫
    {0x2500, '-'},    // box drawing: the horizontal rules a model likes to draw
    {0x2501, '-'},
    {0x2502, '|'},
    {0x2503, '|'},
    {0x2550, '='},
    {0x2551, '|'},
    {0x25AA, 0x00B7},  // ▪
    {0x25AB, 0x00B7},  // ▫
    {0x25CF, 0x00B7},  // ●
    {0x25E6, 0x00B7},  // ◦
    {0x2605, '*'},    // ★
    {0x2606, '*'},    // ☆
    {0x260E, 'T'},    // ☎
    {0x2610, 'o'},    // ☐
    {0x2611, '+'},    // ☑
    {0x2612, 'x'},    // ☒
    {0x263A, ':'},    // ☺
    {0x2661, '*'},    // ♡
    {0x2665, '*'},    // ♥
    {0x2666, '*'},    // ♦
    {0x266A, '#'},    // ♪
    {0x2713, '+'},    // ✓
    {0x2714, '+'},    // ✔
    {0x2717, 'x'},    // ✗
    {0x2718, 'x'},    // ✘
    {0x274C, 'x'},    // ❌
    {0x2764, '*'},    // ❤
    {0x2B50, '*'},    // ⭐
    {0x3000, ' '},    // ideographic space
    {0xFE0F, 0},      // variation selector: emoji presentation, draws nothing
    {0xFEFF, 0},      // BOM
};

// Ranges with no stand-in at all: emoji, pictographs, flags, skin tones and
// the rest of the decorative planes. Dropped, never drawn as '?'.
bool unrenderable(char32_t cp) {
  return (cp >= 0x1F000 && cp <= 0x1FAFF) ||  // emoji, pictographs, transport, symbols
         (cp >= 0x1F1E6 && cp <= 0x1F1FF) ||  // regional indicators (flags)
         (cp >= 0xE0000 && cp <= 0xE007F) ||  // tags
         (cp >= 0xFE00 && cp <= 0xFE0F) ||    // variation selectors
         (cp >= 0x1D100 && cp <= 0x1D1FF) ||  // musical symbols
         (cp >= 0x2190 && cp <= 0x21FF) ||    // arrows (the table kept the ones worth drawing)
         (cp >= 0x2300 && cp <= 0x23FF) ||    // technical: hourglasses, keyboards, alarms
         (cp >= 0x25A0 && cp <= 0x25FF) ||    // geometric shapes
         (cp >= 0x2600 && cp <= 0x27BF) ||    // misc symbols and dingbats
         (cp >= 0x2900 && cp <= 0x297F) ||    // supplementary arrows
         (cp >= 0x2B00 && cp <= 0x2BFF) ||    // more arrows and stars
         (cp >= 0x1D000 && cp <= 0x1D24F);    // musical notation
}

}  // namespace

char32_t fold(char32_t cp) {
  if (drawable(cp)) return cp;
  // Binary search the stand-ins.
  int lo = 0, hi = static_cast<int>(sizeof(kFold) / sizeof(kFold[0])) - 1;
  while (lo <= hi) {
    const int mid = (lo + hi) / 2;
    if (kFold[mid].cp == cp) return kFold[mid].to;
    if (kFold[mid].cp < cp) lo = mid + 1;
    else hi = mid - 1;
  }
  if (unrenderable(cp)) return 0;
  // Anything left (an unsupported letter, a symbol nobody listed) keeps the
  // old behaviour: the font's own '?' is more honest than a blank.
  return '?';
}

}  // namespace hg::font
