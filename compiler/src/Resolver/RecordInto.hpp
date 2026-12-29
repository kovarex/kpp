#pragma once
// Part of the resolver: GlobalScopeImpl.hpp includes it where it was.

// Records what the enclosed work reads into target, or nothing (null): the reads of a cached
// result's computation belong to that result, not to whoever happened to compute it first.
struct RecordInto
{
  explicit RecordInto(Dependencies* into) : target(into), saved(recordingInto)
  {
    ++depth;
    if (!recordingDependencies)
    {
      target = nullptr; // nothing is recorded, and recordingInto stays null
      return;
    }
    recordingInto = into ? &part : nullptr;
    savedNumber = unitNumber;
    unitNumber = into ? ++unitNumbers : 0;
    lastUse = nullptr;
    if (into && !recentUses)
      recentUses = madeOfThread<RecentUses, 4>();
    savedUnit = recordingUnit;
    recordingUnit = ++unitCounter;
    savedReporting = reportingUnit;
    reportingUnit = into;
  }
  ~RecordInto()
  {
    --depth;
    if (!recordingDependencies)
      return;
    recordingInto = saved;
    unitNumber = savedNumber;
    reportingUnit = savedReporting;
    lastUse = nullptr;
    recordingUnit = ++unitCounter; // the outer unit's remembered uses may have been overwritten
    (void)savedUnit;
    if (target)
      target->add(part);
  }
  RecordInto(const RecordInto&) = delete;

  static inline thread_local uint32_t depth = 0; // how many of them this thread is in, recording or not: whether two reads belong to one result
  Dependencies* target;
  DependencyList* saved;
  DependencyList part;
  uint32_t savedUnit = 0;
  uint64_t savedNumber = 0;
  const void* savedReporting = nullptr;
  RecordInto& operator=(const RecordInto&) = delete;
};

// Records what the enclosed work reads into a list that is no unit's: its errors stay the unit's around it, or no unit's.
struct RecordReads : RecordInto
{
  explicit RecordReads(Dependencies* into) : RecordInto(into)
  {
    if (recordingDependencies)
      reportingUnit = savedReporting;
  }
};
