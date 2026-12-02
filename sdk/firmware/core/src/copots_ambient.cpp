// CoPots ambient capture implementation (hg/copots_ambient.hpp).
#include "hg/copots_ambient.hpp"

#include <algorithm>

namespace hg::copots {

namespace {
// The id history the dedup keeps: a phone retransmitting a segment asks about
// the last handful of ids, never about an old session's.
constexpr size_t kHandedCap = 32;
}  // namespace

void AmbientCapture::enable(uint32_t now_ms) {
  // A new session under the same pair still gets a new generation: ids of the
  // previous session are never reused for another segment.
  new_generation();
  mode_ = AmbientMode::Listening;
  opened_ms_ = now_ms;
  last_speech_ms_ = now_ms;
  lost_ = false;
  dropped_ = 0;
}

void AmbientCapture::disable() {
  close_open(0);
  ring_.clear();
  ring_bytes_ = 0;
  ring_ms_ = 0;
  handed_.clear();
  speech_ = false;
  lost_ = false;
  dropped_ = 0;
  mode_ = AmbientMode::Off;
}

void AmbientCapture::pause() {
  if (mode_ != AmbientMode::Listening) return;
  close_open(last_speech_ms_);
  mode_ = AmbientMode::Paused;
}

void AmbientCapture::resume(uint32_t now_ms) {
  if (mode_ != AmbientMode::Paused) return;
  mode_ = AmbientMode::Listening;
  opened_ms_ = now_ms;
  last_speech_ms_ = now_ms;
  speech_ = false;
}

bool AmbientCapture::feed(const int16_t* pcm, size_t samples, uint32_t now_ms) {
  if (mode_ != AmbientMode::Listening || !pcm || samples == 0) return false;
  if (!speech_) return true;  // the frame is the recorder's, there is just no segment for it
  if (!open_) begin_segment(now_ms);
  seg_.pcm.insert(seg_.pcm.end(), pcm, pcm + samples);
  const uint32_t length_ms = static_cast<uint32_t>(seg_.pcm.size() * 1000 / 16000);
  seg_.length_ms = length_ms;
  if (length_ms >= limits_.max_segment_ms) {
    // A monologue longer than one segment is cut here; the next speech frame
    // opens the next one.
    finish_segment(now_ms);
    speech_ = false;
  }
  return true;
}

void AmbientCapture::on_speech(bool speech, uint32_t now_ms) {
  if (mode_ != AmbientMode::Listening) return;
  if (speech) {
    speech_ = true;
    last_speech_ms_ = now_ms;
    return;
  }
  // Silence: the frames stop feeding the segment at once, and it closes once
  // the tail has run out.
  speech_ = false;
  if (!open_) return;
  if (now_ms - last_speech_ms_ >= limits_.tail_silence_ms) finish_segment(now_ms);
}

void AmbientCapture::close_open(uint32_t now_ms) {
  (void)now_ms;
  if (open_) finish_segment(last_speech_ms_);
  speech_ = false;
}

void AmbientCapture::begin_segment(uint32_t now_ms) {
  seg_ = AmbientSegment();
  seg_.id = next_id_++;
  seg_.started_ms = now_ms;
  opened_ms_ = now_ms;
  open_ = true;
}

void AmbientCapture::finish_segment(uint32_t now_ms) {
  (void)now_ms;
  if (!open_) return;
  open_ = false;
  const uint32_t length_ms = static_cast<uint32_t>(seg_.pcm.size() * 1000 / 16000);
  seg_.length_ms = length_ms;
  // A blip is not speech: it leaves no segment, and no id is spent on it.
  if (length_ms < limits_.min_speech_ms || seg_.pcm.empty()) {
    seg_ = AmbientSegment();
    return;
  }
  AmbientSegment done;
  done.id = seg_.id;
  done.started_ms = seg_.started_ms;
  done.length_ms = seg_.length_ms;
  done.pcm = std::move(seg_.pcm);
  seg_ = AmbientSegment();
  enqueue(std::move(done));
}

void AmbientCapture::enqueue(AmbientSegment&& segment) {
  // Bounds first: bytes, speech time, segment count. The oldest goes, and the
  // loss is recorded rather than hidden.
  while (!ring_.empty() &&
         (ring_bytes_ + segment.bytes() > limits_.max_bytes || ring_ms_ + segment.length_ms > limits_.max_ms ||
          ring_.size() + 1 > limits_.max_segments)) {
    drop_front();
  }
  // A single segment bigger than the whole ring cannot be kept at all.
  if (segment.bytes() > limits_.max_bytes || segment.length_ms > limits_.max_ms) {
    lost_ = true;
    ++dropped_;
    return;
  }
  ring_bytes_ += segment.bytes();
  ring_ms_ += segment.length_ms;
  ring_.push_back(std::move(segment));
}

void AmbientCapture::drop_front() {
  if (ring_.empty()) return;
  ring_bytes_ -= ring_.front().bytes();
  ring_ms_ -= ring_.front().length_ms;
  ring_.pop_front();
  lost_ = true;
  ++dropped_;
}

void AmbientCapture::pop() {
  if (ring_.empty()) return;
  handed_.push_back(ring_.front().id);
  if (handed_.size() > kHandedCap) handed_.erase(handed_.begin());
  ring_bytes_ -= ring_.front().bytes();
  ring_ms_ -= ring_.front().length_ms;
  ring_.pop_front();
}

bool AmbientCapture::delivered(uint32_t id) const {
  return std::find(handed_.begin(), handed_.end(), id) != handed_.end();
}

size_t AmbientCapture::bytes() const {
  size_t total = ring_bytes_;
  if (open_) total += seg_.pcm.size() * sizeof(int16_t);
  return total;
}

void AmbientCapture::new_generation() {
  ++generation_;
  next_id_ = 1;
  handed_.clear();
  open_ = false;
  seg_ = AmbientSegment();
  ring_.clear();
  ring_bytes_ = 0;
  ring_ms_ = 0;
  lost_ = false;
  dropped_ = 0;
}

}  // namespace hg::copots
