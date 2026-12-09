// A one-writer seqlock for a plain struct (from the 224's lexparams::Seqlock): the machine's thread
// publishes what it shows (the panel, a copy of the battery RAM) and any other thread copies it. The
// writer never waits; a reader retries while a write is in progress.
//
// The value is kept in relaxed atomic words, not a plain struct copied with memcpy: a reader copies while
// the writer may be writing, and with plain memory that is a data race in the C++ memory model, undefined
// behaviour even though the torn copy is thrown away (ThreadSanitizer reports it). The counter's fences
// order the words (Boehm, "Can seqlocks get along with programming language memory models?", 2012).
//
// The words are allocated once, at construction (a RAM copy can be 128 KB), never on the writer's thread.
#pragma once
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <type_traits>

namespace kit {

template <class T>
class Seqlock {
    static_assert(std::is_trivially_copyable_v<T>, "a seqlock holds a plain struct");
    static constexpr std::size_t kFull = sizeof(T) / 8, kTail = sizeof(T) % 8;
    static constexpr std::size_t kWords = kFull + (kTail ? 1 : 0);

public:
    // T's default value until the first write; serial() 0.
    Seqlock() : words_(new std::atomic<uint64_t>[kWords]) {
        const std::unique_ptr<T> init(new T());
        store(init.get());
    }
    Seqlock(const Seqlock&) = delete;
    Seqlock& operator=(const Seqlock&) = delete;

    // The one writer thread.
    void write(const T& v) { write_bytes(&v); }
    // ... from sizeof(T) bytes of anything (a RAM image straight from the machine's memory).
    void write_bytes(const void* src) {
        const uint32_t s = seq_.load(std::memory_order_relaxed);
        seq_.store(s + 1, std::memory_order_relaxed);   // odd: writing
        std::atomic_thread_fence(std::memory_order_release);
        store(src);
        seq_.store(s + 2, std::memory_order_release);
    }

    // Any thread: a consistent copy, and the serial() of the write that made it.
    uint32_t read(T& out) const { return read_bytes(&out); }
    T read() const {
        T v;
        read(v);
        return v;
    }
    // ... into sizeof(T) bytes of anything.
    uint32_t read_bytes(void* out) const {
        unsigned char* o = static_cast<unsigned char*>(out);
        for (;;) {
            const uint32_t s0 = seq_.load(std::memory_order_acquire);
            if (s0 & 1) continue;
            for (std::size_t i = 0; i < kFull; i++) {
                const uint64_t w = words_[i].load(std::memory_order_relaxed);
                std::memcpy(o + 8 * i, &w, 8);
            }
            if (kTail) {
                const uint64_t w = words_[kFull].load(std::memory_order_relaxed);
                std::memcpy(o + 8 * kFull, &w, kTail);
            }
            std::atomic_thread_fence(std::memory_order_acquire);
            if (seq_.load(std::memory_order_relaxed) == s0) return s0 / 2;
        }
    }

    // The number of writes finished: it moves with each one. Any thread.
    uint32_t serial() const { return seq_.load(std::memory_order_acquire) / 2; }

private:
    void store(const void* src) {
        const unsigned char* s = static_cast<const unsigned char*>(src);
        for (std::size_t i = 0; i < kFull; i++) {
            uint64_t w;
            std::memcpy(&w, s + 8 * i, 8);
            words_[i].store(w, std::memory_order_relaxed);
        }
        if (kTail) {
            uint64_t w = 0;
            std::memcpy(&w, s + 8 * kFull, kTail);
            words_[kFull].store(w, std::memory_order_relaxed);
        }
    }

    std::atomic<uint32_t> seq_{0};
    std::unique_ptr<std::atomic<uint64_t>[]> words_;
};

// A copy of N bytes of a machine's memory (its battery RAM): write_bytes() from the memory, read_bytes() out.
template <std::size_t N>
using SeqlockBytes = Seqlock<std::array<uint8_t, N>>;

}  // namespace kit
