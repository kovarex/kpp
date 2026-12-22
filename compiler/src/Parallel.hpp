#pragma once
// parallelFor(count, threads, body): body(i) for every i in [0, count), on up to `threads` threads, the calling one among them.
#include <atomic>
#include <cstddef>
#include <thread>

// A thread that has taken an item starts two others while there are items left, and each of them two more: the caller is at work
// once it has started two, and a short loop is done before many have started. (Starting 31 threads takes 1 to 2 ms, and a build
// after an edit has a dozen loops, most of them shorter than that.)
template<typename F>
void parallelFor(size_t count, unsigned threads, F&& body)
{
  std::atomic<size_t> next{0};
  auto work = [&](const auto& self, size_t number) -> void
  {
    size_t i = next.fetch_add(1, std::memory_order_relaxed);
    std::thread started[2];
    for (size_t k = 0; k < 2; ++k)
      if (const size_t other = 2 * number + 1 + k; other < threads && next.load(std::memory_order_relaxed) < count)
        started[k] = std::thread([&self, other] { self(self, other); });
    for (; i < count; i = next.fetch_add(1, std::memory_order_relaxed))
      body(i);
    for (std::thread& thread : started)
      if (thread.joinable())
        thread.join();
  };
  work(work, 0);
}
