# CoPots touch conversation UI (240×320)

The conversation layout is opt-in through `UiModel::conversation` (set by App on
CoPots touch boards for Ready/Listening/Thinking/Responding). Every other board
keeps the classic hero/caption screen.

## Model (ui.hpp / rich_text.hpp)

- `m.chat` — oldest..newest `ChatLine`: `role` User/Assistant/Tools, `text`
  (Markdown or plain), `tools` (work kinds 0 generic, 1 think, 2 web, 3 calendar,
  4 contacts/mail, 5 docs, 6 media, 7 code, 8 memory), `tool_names`/`tool_details`/
  `tool_open` (per chip, expanded on tap), `tokens`/`elapsed_ms` (shown under each
  assistant bubble), optional `rich` blocks, `streaming`.
- `m.mic_bars[16]` (0..100) + `m.mic_bars_live` — live 16-band equalizer while the
  user speaks (Goertzel over the last 512 mic samples; falls back to a gentle
  animation when no real signal is available).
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
- Compact hero: Potsy (or the deterministic mascot in tests) is drawn ~62 px tall
  at the very top, speech bubble top 5 px below the top toolbar; the transcript
  starts right under his feet (chat top = hero band + 8 px, 2 px gap) and runs to
  the bottom hint bar.
- While Listening the animated background is hidden (dark canvas), Potsy gets the
  upper part with the listening lean/nod, and the lower part shows the 16-band
  equalizer; the recording timer no longer overlaps the bars.
- User bubbles are right-aligned blue with a 9*s right margin to clear the
  scrollbar strip; assistant bubbles are left-aligned dark panels with the rich
  renderer and a metadata footer (`N ток. · X.X с`); consecutive `Tools` lines
  merge into one row of 22×22 icon chips; tapping a chip expands a panel under
  the row with the tool name and details without starting a dialog.
- History is vertically scrollable; out-of-view bubbles are skipped and the rich
  renderer clips to the transcript viewport. A styled scrollbar occupies the
  right gutter; touching/dragging it scrolls without triggering taps or talk.
- The request timer badge sits under the top-left battery (`r=17`, `r=34` px
  diameter at 240×320) with a rotating 9-dot comet arc and `mm:ss`.
