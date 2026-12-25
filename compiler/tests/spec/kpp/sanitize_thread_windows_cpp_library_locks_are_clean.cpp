// A library whose locks and threads are the C++ standard library's.
#include <condition_variable>
#include <mutex>
#include <shared_mutex>
#include <thread>
#include <vector>

static std::mutex plain;
static std::shared_mutex readersWriter;
static std::mutex doneLock;
static std::condition_variable doneChanged;
static bool done;
static std::vector<std::thread> threads;

extern "C"
{
void lockIt() { plain.lock(); }
void unlockIt() { plain.unlock(); }
void lockShared() { readersWriter.lock_shared(); }
void unlockShared() { readersWriter.unlock_shared(); }
void lockWriting() { readersWriter.lock(); }
void unlockWriting() { readersWriter.unlock(); }

void signalDone()
{
  std::lock_guard<std::mutex> guard(doneLock);
  done = true;
  doneChanged.notify_one();
}

void awaitDone()
{
  std::unique_lock<std::mutex> guard(doneLock);
  doneChanged.wait(guard, [] { return done; });
}

void startWork(void (*function)()) { threads.emplace_back(function); }

void joinWork()
{
  for (std::thread& thread : threads)
    thread.join();
  threads.clear();
}
}
