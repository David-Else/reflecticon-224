// MIDI from the host to a machine that runs at its own rate behind a rate bridge (Info::midi_input).
// Both ends are on the audio thread: Machine::midi() pushes each event, stamped with the internal
// sample it falls on (RateBridgeT::internal_time), and the machine's render pops the events that
// fall before the end of the samples it is about to make (RateBridgeT::rendered() + count). So an
// event is heard with the input audio it came with, whatever the block sizes. Fixed capacity:
// never allocates.
//
//   void midi(const uint8_t* b, int n, int offset) override { midi_.push(bridge_.internal_time(offset), b, n); }
//   ... in render(x, l, r, count):
//   const double t0 = double(bridge_.rendered());
//   midi_.pop_before(t0 + count, [&](double t, const uint8_t* b, int n) {
//       const int at = std::clamp(int(std::lround(t - t0)), 0, count);   // takes effect before sample `at`
//       ...                                                                // of this call (count: after its last)
//   });
#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

namespace kit {

template <size_t Events = 1024, size_t Bytes = 16384>
class MidiQueueT {
public:
    // Queue one event's `n` bytes at internal sample `time` (events come in time order). Returns
    // false, and the event is dropped (dropped() counts it), when the queue is full.
    bool push(double time, const uint8_t* bytes, int n) {
        if (n <= 0) return true;
        if (count_ == Events || used_ + size_t(n) > Bytes) {
            dropped_++;
            return false;
        }
        Event& e = ev_[(head_ + count_) % Events];
        e.time = time;
        e.start = (byte_head_ + used_) % Bytes;
        e.len = size_t(n);
        for (size_t i = 0; i < e.len; i++) bytes_[(e.start + i) % Bytes] = bytes[i];
        used_ += e.len;
        count_++;
        return true;
    }
    // Every queued event with time < end, oldest first: f(time, bytes, n). An event whose bytes wrap
    // round the ring comes as two calls with the same time. An event whose time has already passed
    // (time < the render's first sample) comes too: the caller plays it at once.
    template <class F>
    void pop_before(double end, F&& f) {
        while (count_ && ev_[head_].time < end) {
            const Event e = ev_[head_];
            const size_t first = std::min(e.len, Bytes - e.start);
            f(e.time, bytes_.data() + e.start, int(first));
            if (first < e.len) f(e.time, bytes_.data(), int(e.len - first));
            byte_head_ = (e.start + e.len) % Bytes;
            used_ -= e.len;
            head_ = (head_ + 1) % Events;
            count_--;
        }
    }
    void clear() { head_ = count_ = byte_head_ = used_ = 0; }
    size_t size() const { return count_; }
    uint64_t dropped() const { return dropped_; }

private:
    struct Event {
        double time = 0;
        size_t start = 0, len = 0;
    };
    std::array<Event, Events> ev_{};
    std::array<uint8_t, Bytes> bytes_{};
    size_t head_ = 0, count_ = 0, byte_head_ = 0, used_ = 0;
    uint64_t dropped_ = 0;
};

using MidiQueue = MidiQueueT<>;

}  // namespace kit
