// CoPots ambient capture (plan §A1): the cube records segments of speech while
// the owner has the mode on, keeps them in a bounded RAM ring, and hands them to
// the phone only under the agreed capability. Off at cold boot and after every
// restart; the indicator is the owner's proof that it is on; PTT and the spoken
// reply always own the audio path.
//
// Nothing here touches I2S, BLE or the screen: the App feeds the frames of the
// same codec input D3 uses, tells it the VAD's decision for each one, and draws
// the indicator from mode(). A host test drives the whole state machine.
#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <vector>

namespace hg::copots {

// What the owner chose. Off is the cold-boot state and the state after a
// restart: ambient recording is never resumed on its own.
enum class AmbientMode : uint8_t {
  Off,
  Listening,
  Paused,  // PTT, the agent's reply, a prompt: the audio path is someone else's
};

// The bounds of the RAM ring. The defaults are the candidate figures from the
// plan; they are replaced by the measurements on the cube before the mode ships
// (docs/copots/ambient.md).
struct AmbientLimits {
  size_t max_bytes = 64 * 1024;    // PCM the ring may hold, whole segments
  uint32_t max_ms = 20000;         // ...and the speech it may hold
  size_t max_segments = 8;
  uint32_t tail_silence_ms = 700;  // silence that closes a segment
  uint32_t min_speech_ms = 250;    // a shorter blip is not speech
  uint32_t max_segment_ms = 8000;  // a longer monologue is cut into segments
};

// One segment of speech, ready for the phone. [id] is unique within the pairing
// generation the recording started in; ids of an earlier pair are never reused
// for a different segment.
struct AmbientSegment {
  uint32_t id = 0;
  uint32_t started_ms = 0;
  uint32_t length_ms = 0;
  std::vector<int16_t> pcm;  // 16 kHz mono

  size_t bytes() const { return pcm.size() * sizeof(int16_t); }
};

class AmbientCapture {
 public:
  explicit AmbientCapture(AmbientLimits limits = AmbientLimits()) : limits_(limits) {}

  AmbientMode mode() const { return mode_; }
  uint32_t generation() const { return generation_; }

  // The owner switched the mode on. A fresh session: a new generation of ids,
  // an empty ring, and silence until the VAD hears speech.
  void enable(uint32_t now_ms);
  // Off, by the owner or by the end of the session: the open segment and
  // everything unprocessed in the ring are dropped (the plan: no hidden archive).
  void disable();
  // PTT, the reply, a prompt or the pairing screen took the audio path.
  void pause();
  void resume(uint32_t now_ms);

  // One frame of the codec input. True when the ambient recorder took it.
  bool feed(const int16_t* pcm, size_t samples, uint32_t now_ms);
  // The VAD's decision for the frame just fed (the App's own vad.cpp decides;
  // this only applies the segmentation rules).
  void on_speech(bool speech, uint32_t now_ms);
  // Close whatever is open because the audio path is leaving (pause/disable).
  void close_open(uint32_t now_ms);

  // The ring: oldest segment first.
  size_t pending() const { return ring_.size(); }
  const AmbientSegment* front() const { return ring_.empty() ? nullptr : &ring_.front(); }
  // The phone confirmed the segment: it leaves the ring and is marked delivered.
  void pop();

  // True when this generation already handed [id] to the phone: a repeated
  // delivery of the same segment is refused (the plan: dedup by id).
  bool delivered(uint32_t id) const;

  // The ring dropped speech to stay inside its bounds. The indicator shows it
  // and the next status to the phone carries the count.
  bool lost() const { return lost_; }
  uint32_t dropped() const { return dropped_; }
  size_t bytes() const;

  // A new pair: ids restart, and nothing recorded under the old pair is
  // reachable any more.
  void new_generation();

 private:
  void begin_segment(uint32_t now_ms);
  void finish_segment(uint32_t now_ms);
  void enqueue(AmbientSegment&& segment);
  void drop_front();

  AmbientLimits limits_;
  AmbientMode mode_ = AmbientMode::Off;
  uint32_t generation_ = 0;
  uint32_t next_id_ = 1;

  // The segment being recorded.
  bool open_ = false;
  bool speech_ = false;
  AmbientSegment seg_;
  uint32_t last_speech_ms_ = 0;
  uint32_t opened_ms_ = 0;

  // The bounded ring of finished segments, oldest first.
  std::deque<AmbientSegment> ring_;
  size_t ring_bytes_ = 0;
  uint32_t ring_ms_ = 0;
  bool lost_ = false;
  uint32_t dropped_ = 0;

  // The ids handed to the phone in this generation (dedup), newest last.
  std::vector<uint32_t> handed_;
};

}  // namespace hg::copots
