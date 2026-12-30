#pragma once
// parallelFor(count, threads, body): body(i) for every i in [0, count), on up to `threads` threads, the calling one among them.
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <new>
#include <system_error>
#include <thread>
#include <vector>

// The threads of parallelFor's loops, kept from one loop to the next while a scope is open: a compile server's build after an edit
// (Driver/Compile.cpp). Such a build has a dozen loops and more, most of them shorter than the start of a thread. Until 2026-12-30
// each started its own: 350 threads for an edit of one function's body in a program of 4,600 files, 900 for a data member added to a class.
// One loop has them at a time. Another beside it, and a loop inside a loop, start threads of their own.
struct LoopThreads
{
  struct Scope
  {
    explicit Scope(LoopThreads& of) : threads(of) { threads.scopes.fetch_add(1, std::memory_order_acq_rel); }
    ~Scope() { threads.close(); }
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;

  private:
    LoopThreads& threads;
  };

  // Whether a loop has the threads now, up to `most` of them, until its release(). wake(number) then runs loopWork(loopArgument, number)
  // on one.
  bool take(size_t most, void (*loopWork)(void*, size_t), void* loopArgument)
  {
    if (taken.exchange(true, std::memory_order_acquire))
      return false;
    bool open = scopes.load(std::memory_order_acquire) != 0;
    try
    {
      while (open && kept.size() < most)
        kept.push_back(std::make_unique<Kept>());
    }
    catch (const std::bad_alloc&)
    {
      open = false;
    }
    if (!open)
    {
      giveBack();
      return false;
    }
    work = loopWork;
    argument = loopArgument;
    return true;
  }

  // (each number in [1, most] once in a loop)
  void wake(size_t number)
  {
    Kept& k = *kept[number - 1];
    running.fetch_add(1, std::memory_order_relaxed);
    k.loops.fetch_add(1, std::memory_order_release);
    if (k.thread.joinable())
      return k.loops.notify_one();
    try
    {
      k.thread = std::thread([this, &k, number] { run(k, number); });
    }
    catch (const std::system_error&) // (no thread to be had: the others do the loop's work)
    {
      k.loops.fetch_sub(1, std::memory_order_relaxed);
      running.fetch_sub(1, std::memory_order_relaxed);
    }
  }

  // Waits for those woken.
  void release()
  {
    for (size_t left; (left = running.load(std::memory_order_acquire)) != 0;)
      running.wait(left, std::memory_order_relaxed);
    giveBack();
  }

private:
  struct Kept
  {
    std::atomic<uint32_t> loops{0}; // one more for each loop that it is woken for, and for its end
    std::thread thread;
  };

  void run(Kept& k, size_t number)
  {
    for (uint32_t done = 0;; ++done)
    {
      while (k.loops.load(std::memory_order_acquire) == done)
        k.loops.wait(done, std::memory_order_relaxed);
      if (ending)
        return;
      work(argument, number);
      if (running.fetch_sub(1, std::memory_order_acq_rel) == 1)
        running.notify_one();
    }
  }

  void giveBack()
  {
    taken.store(false, std::memory_order_release);
    taken.notify_one();
  }

  // The last scope's end: the threads end.
  void close()
  {
    if (scopes.fetch_sub(1, std::memory_order_acq_rel) != 1)
      return;
    while (taken.exchange(true, std::memory_order_acquire)) // (a loop of another thread has them)
      taken.wait(true, std::memory_order_relaxed);
    ending = true;
    for (const std::unique_ptr<Kept>& k : kept)
      if (k->thread.joinable())
      {
        k->loops.fetch_add(1, std::memory_order_release);
        k->loops.notify_one();
      }
    for (const std::unique_ptr<Kept>& k : kept)
      if (k->thread.joinable())
        k->thread.join();
    kept.clear();
    ending = false;
    giveBack();
  }

  std::vector<std::unique_ptr<Kept>> kept; // number k + 1 at k; the loop that has them adds to it
  void (*work)(void*, size_t) = nullptr;
  void* argument = nullptr;
  bool ending = false;
  std::atomic<size_t> running{0};
  std::atomic<unsigned> scopes{0};
  std::atomic<bool> taken{false};
};

// (never destroyed: a process that exits beside waiting threads must not wait for them)
inline LoopThreads& loopThreads = *new LoopThreads;

// A thread that has taken an item gets two others to work while there are items left, and each of them two more: the caller is at
// work once it has woken two, and a short loop is done before many are awake. (Starting 31 threads takes 1 to 2 ms, and a build
// after an edit has a dozen loops, most of them shorter than that.)
template<typename F>
void parallelFor(size_t count, unsigned threads, F&& body)
{
  std::atomic<size_t> next{0};
  bool kept = false; // (the threads are loopThreads')
  auto work = [&](const auto& self, size_t number) -> void
  {
    size_t i = next.fetch_add(1, std::memory_order_relaxed);
    std::thread started[2];
    for (size_t k = 0; k < 2; ++k)
      if (const size_t other = 2 * number + 1 + k; other < threads && next.load(std::memory_order_relaxed) < count)
      {
        if (kept)
          loopThreads.wake(other);
        else
          started[k] = std::thread([&self, other] { self(self, other); });
      }
    for (; i < count; i = next.fetch_add(1, std::memory_order_relaxed))
      body(i);
    for (std::thread& thread : started)
      if (thread.joinable())
        thread.join();
  };
  using Work = decltype(work);
  auto run = [](void* w, size_t number) { (*static_cast<Work*>(w))(*static_cast<Work*>(w), number); };
  kept = threads > 1 && count > 1 && loopThreads.take(threads - 1, run, &work);
  struct Release // (whatever the caller's part does: the others use the loop's)
  {
    bool of;
    ~Release()
    {
      if (this->of)
        loopThreads.release();
    }
  } release{kept};
  work(work, 0);
}
