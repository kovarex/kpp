// cppinput: a member function of a local class is converted as any other: a printf format written as pieces
// (Unreal Engine's FInitStorageVisitor, a class in a lambda in FPersistentStorageManager::Initialize, around
// UE_LOGF's ssprintf; the game's MainLoop, `class : public ProgressObserver` around Logging::log(LogLevel::Info,
// "Saving progress: %f%%", progress * 100.0f), which printed `Saving progress: %f%%50`), `override` added and a
// member used bare written `this->`. The converter walked no local class's member functions
struct Observer
{
  virtual ~Observer() {}
  virtual int update(double progress) = 0;
};

int report(Observer& observer) { return observer.update(0.5); }

int main()
{
  auto run = []()
  {
    struct : public Observer
    {
      virtual int update(double progress) override
      {
        auto text = ssprintf("Saving progress: %.1f%%", progress * 100.0);
        return text == "Saving progress: 50.0%" ? 0 : 1;
      }
    } observer;
    return report(observer);
  };
  class Counted : public Observer
  {
  public:
    int calls = 0;

    virtual int update(double progress)
    {
      ++calls;
      return ssprintf("%d of %d", int(progress * 4), 4) == "2 of 4" ? 0 : 1;
    }
  };
  Counted counted;
  int failed = run() + report(counted);
  return failed + (counted.calls == 1 ? 0 : 1);
}
