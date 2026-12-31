# CoPots touch conversation UI (240×320)

The conversation layout is opt-in through `UiModel::conversation` (set by App on
CoPots touch boards for Ready/Listening/Thinking/Responding). Every other board
keeps the classic hero/caption screen.

## Model (ui.hpp / rich_text.hpp)

- `m.chat` — oldest..newest `ChatLine`: `role` User/Assistant/Tools, `text`
  (Markdown or plain), `tools` (work kinds 0 generic, 1 think, 2 web, 3 calendar,
  4 contacts/mail, 5 docs, 6 media, 7 code, 8 memory), optional `rich` blocks,
  `streaming`.
- `m.chat_scroll` — pixel offset from the top of the transcript; `-1` pins to the
  newest line. `Ui::chat_max_scroll(m)` returns the clamp; `chat_view_top()` and
  `chat_view_bottom()` are the transcript's panel rows; `chat_compact_hero_h()` is
  the strip reserved for the small Potsy.
- `m.turn_active` / `m.turn_started_ms` — request timer: elapsed `mm:ss` in the
  animated circular badge under the battery icon; `m.now_ms` drives the comet arc.
- Rich blocks: `Paragraph`, `Heading`, `ListItem`, `Quote`, `Code`, `Rule`,
  `Table`, `Chart` (bar/line), `Image` (RGB565 or placeholder with alt). Markdown
  parsing covers `#`..`###`, `**bold**`, `*italic*`, `` `code` ``, fenced code,
  lists, quotes, `---`, pipe tables, links; a ```chart JSON fence produces a
  vector bar/line chart (`chart`, `title`, `labels`, `values`, `unit`).

## Rendering

- Top bar (battery left, clock right) and bottom hint bar are unchanged.
- Compact hero: Potsy (or the deterministic mascot in tests) is drawn at ~96 px
  (drawn 4/5) centred just under the top bar; the transcript starts below it and
  uses every row down to the bottom bar.
- User bubbles are right-aligned blue; assistant bubbles are left-aligned dark
  panels with the rich renderer; consecutive `Tools` lines merge into one row of
  22×22 icon chips (no arguments or results).
- History is vertically scrollable; out-of-view bubbles are skipped and the rich
  renderer clips to the transcript viewport.
- The request timer badge sits under the top-left battery (`r=17`, `r=34` px
  diameter at 240×320) with a rotating 9-dot comet arc and `mm:ss`.
