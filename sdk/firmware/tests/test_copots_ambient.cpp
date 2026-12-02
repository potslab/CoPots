// A1 host tests (docs/superpowers/plans/2026-11-27-copots-ambient.md): the
// ambient state machine, the bounded ring and the id rules, driven the way the
// App drives them — one 40 ms frame of the D3 codec input at a time.
#include <cstdint>
#include <vector>

#include "check.hpp"
#include "hg/copots_ambient.hpp"

using hg::copots::AmbientCapture;
using hg::copots::AmbientLimits;
using hg::copots::AmbientMode;

namespace {

constexpr size_t kFrameSamples = 640;  // 40 ms at 16 kHz

// [ms] of frames: the VAD decision is fed with every frame, as the App does.
void run(AmbientCapture& cap, uint32_t& now, uint32_t ms, bool speech) {
  std::vector<int16_t> frame(kFrameSamples, speech ? int16_t(1200) : int16_t(0));
  for (uint32_t t = 0; t < ms; t += 40) {
    cap.on_speech(speech, now);
    CHECK(cap.feed(frame.data(), frame.size(), now));
    now += 40;
  }
}

}  // namespace

TEST("ambient: cold boot is off, and nothing is recorded until the owner turns it on") {
  AmbientCapture cap;
  uint32_t now = 1000;
  CHECK(cap.mode() == AmbientMode::Off);
  CHECK_EQ(cap.pending(), size_t(0));
  std::vector<int16_t> frame(kFrameSamples, 1200);
  CHECK(!cap.feed(frame.data(), frame.size(), now));  // no session, no frames
  CHECK_EQ(cap.pending(), size_t(0));
}

TEST("ambient: an on session in silence stays quiet, and speech becomes one segment") {
  AmbientCapture cap;
  uint32_t now = 1000;
  cap.enable(now);
  CHECK(cap.mode() == AmbientMode::Listening);
  run(cap, now, 3000, false);
  CHECK_EQ(cap.pending(), size_t(0));

  run(cap, now, 1000, true);   // a second of speech
  run(cap, now, 1000, false);  // and the tail
  CHECK_EQ(cap.pending(), size_t(1));
  const auto* seg = cap.front();
  CHECK(seg != nullptr);
  if (seg) {
    CHECK_EQ(seg->id, uint32_t(1));
    CHECK_EQ(seg->length_ms, uint32_t(1000));
    CHECK_EQ(seg->started_ms, uint32_t(4000));  // the first speech frame of the session
    CHECK_EQ(seg->pcm.size(), size_t(16000));   // 1 s at 16 kHz
  }
}

TEST("ambient: a blip shorter than the minimum is not speech") {
  AmbientCapture cap;
  uint32_t now = 1000;
  cap.enable(now);
  run(cap, now, 200, true);
  run(cap, now, 1000, false);
  CHECK_EQ(cap.pending(), size_t(0));
}

TEST("ambient: PTT pauses the recorder and keeps what was already recorded") {
  AmbientCapture cap;
  uint32_t now = 1000;
  cap.enable(now);
  run(cap, now, 1000, true);
  cap.pause();  // the owner pressed PTT: the audio path is not the recorder's
  CHECK(cap.mode() == AmbientMode::Paused);
  CHECK_EQ(cap.pending(), size_t(1));  // the finished segment is still there
  std::vector<int16_t> frame(kFrameSamples, 1200);
  CHECK(!cap.feed(frame.data(), frame.size(), now));  // and no frame is taken
  cap.resume(now);
  CHECK(cap.mode() == AmbientMode::Listening);
  run(cap, now, 1000, true);
  run(cap, now, 1000, false);
  CHECK_EQ(cap.pending(), size_t(2));
}

TEST("ambient: turning it off drops the open segment and the whole ring") {
  AmbientCapture cap;
  uint32_t now = 1000;
  cap.enable(now);
  run(cap, now, 1000, true);
  run(cap, now, 1000, false);
  CHECK_EQ(cap.pending(), size_t(1));
  cap.disable();
  CHECK(cap.mode() == AmbientMode::Off);
  CHECK_EQ(cap.pending(), size_t(0));
  CHECK_EQ(cap.bytes(), size_t(0));
}

TEST("ambient: the ring stays inside its bounds and records the loss") {
  AmbientLimits limits;
  limits.max_bytes = 40'000;  // 2.5 s of 16 kHz PCM
  limits.max_ms = 10'000;
  limits.max_segments = 2;
  AmbientCapture cap(limits);
  uint32_t now = 1000;
  cap.enable(now);
  for (int i = 0; i < 4; ++i) {
    run(cap, now, 1000, true);
    run(cap, now, 1000, false);
  }
  CHECK(cap.pending() <= limits.max_segments);
  CHECK(cap.bytes() <= limits.max_bytes);
  CHECK(cap.lost());
  CHECK(cap.dropped() >= 1);
}

TEST("ambient: a new pair restarts the ids and hides the old segments") {
  AmbientCapture cap;
  uint32_t now = 1000;
  cap.enable(now);
  run(cap, now, 1000, true);
  run(cap, now, 1000, false);
  CHECK_EQ(cap.pending(), size_t(1));
  const uint32_t generation = cap.generation();
  cap.pop();
  CHECK(cap.delivered(1));

  cap.new_generation();
  CHECK(cap.generation() != generation);
  CHECK_EQ(cap.pending(), size_t(0));
  CHECK(!cap.delivered(1));  // an id of the old pair means nothing now

  run(cap, now, 1000, true);
  run(cap, now, 1000, false);
  CHECK_EQ(cap.pending(), size_t(1));
  const auto* seg = cap.front();
  CHECK(seg != nullptr);
  if (seg) CHECK_EQ(seg->id, uint32_t(1));  // ids restart with the pair
}

TEST("ambient: a delivered segment leaves the ring and is remembered as handed") {
  AmbientCapture cap;
  uint32_t now = 1000;
  cap.enable(now);
  run(cap, now, 1000, true);
  run(cap, now, 1000, false);
  const uint32_t id = cap.front() ? cap.front()->id : 0;
  CHECK(id != 0);
  CHECK(!cap.delivered(id));
  cap.pop();
  CHECK_EQ(cap.pending(), size_t(0));
  CHECK(cap.delivered(id));
  cap.pop();  // a second pop on an empty ring changes nothing
  CHECK_EQ(cap.pending(), size_t(0));
}

TEST("ambient: a long monologue is cut into segments, none longer than the limit") {
  AmbientLimits limits;
  limits.max_segment_ms = 2000;
  limits.max_bytes = 1 << 20;
  limits.max_ms = 60'000;
  AmbientCapture cap(limits);
  uint32_t now = 1000;
  cap.enable(now);
  run(cap, now, 5000, true);  // five seconds without a pause
  run(cap, now, 1000, false);
  CHECK(cap.pending() >= 2);
  for (size_t i = 0; i < cap.pending(); ++i) {
    const auto* seg = cap.front();
    CHECK(seg != nullptr);
    if (seg) CHECK(seg->length_ms <= limits.max_segment_ms);
    cap.pop();
  }
}
