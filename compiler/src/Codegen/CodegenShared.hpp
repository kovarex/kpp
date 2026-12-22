// What codegen's emitters share (Shared) and the records they keep (StructInfo, Vtable, Request,
// ...). Included by Codegen/Emitter.hpp, in namespace codegen (a file of its own since 2026-11-05,
// moved without a change).
#pragma once
#include "codegen.hpp"
#include "ModulePieces.hpp"
#include "NameHash.hpp"
#include "Ast/AstWalk.hpp"
#include "consteval.hpp"
#include "source.hpp"
#include "Restore.hpp"
#include "LineStarts.hpp"
#include "AppendText.hpp"
#include <map>
#include <memory>
#include <set>
#include <unordered_set>
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <functional>
#include <iterator>
#include <mutex>
#include <condition_variable>
#if defined(_M_X64) || defined(__x86_64__)
#include <immintrin.h>
#endif
#include <numeric>
#include <optional>
#include <queue>
#include <shared_mutex>
#include <thread>
#include <unordered_map>
#include <utility>
#ifdef _WIN32
#include <windows.h>
#endif

namespace codegen
{
  // A stub's definition (--stub-missing): the function `name`, aborting with message when called
  // (CodegenSession.inl).
  std::string stubText(const std::string& name, const std::string& ret, const std::string& params, const std::string& message);

  // One slot of a vtable: the function it calls (the final overrider), the class that function is
  // a member of, and the base fields from the vtable's class down to that class's subobject, where
  // `this` has to point (a thunk moves it there from the subobject whose vtable pointer was used).
  // A key has several slots in a table where a covariant override's result does not start with the
  // class its callers so far expect: the override takes a slot of its own, the last of its key, and
  // the earlier ones keep their callers, each with the result they expect (design.md section 9).
  // The key and the path are interned (one copy for the process, never freed): every class derived
  // from another holds all of its slots, so they would be copied for each.
  struct VtableSlot
  {
    const std::string* key = nullptr; // name(param types) [const], "~" for the destructor; equal keys are one pointer
    FunctionDecl* function = nullptr; // null: pure virtual, or (key "~") the owner's implicit destructor
    const Ty* owner = nullptr;
    const std::vector<uint32_t>* ownerPath = nullptr;
    bool overridesTest = false; // over a test function, whose call notes its site (Emitter::forgetTestCall)
    const Ty* result = nullptr;       // the class whose pointer or reference this slot's callers expect back: the function's that made the slot, whichever overrides it
  };
  // One vtable pointer in the objects of a class, and the table it points at (design.md section 9).
  struct Vtable
  {
    std::vector<uint32_t> path;       // base fields from the class down to the subobject holding the pointer (empty: offset 0)
    std::vector<VtableSlot> slots;
    std::string name;                 // @"vtable.C" for the primary, @"vtable.C.1" and on for the others
    std::string vptrValue;            // what the pointer holds: the address of the first function's slot
  };
  // The one copy of a slot's key, of its owner's path; safe from any thread.
  const std::string* internSlotKey(const std::string& key);
  const std::vector<uint32_t>* internSlotPath(const std::vector<uint32_t>& path);

  // A bit field's place in its class's layout: its bits of an integer in a storage unit.
  struct BitfieldInfo
  {
    uint32_t shift, width;
    const Ty* unit;      // the integer's type, as it is read and written: the storage unit's, or of the field's own bytes in it
    bool bytes = false;  // the unit is a byte array (SysV's layout off Windows): read and written align 1
    uint32_t offset = 0; // the integer's first byte in the unit (0 but where the unit is longer than an integer: closeUnit)
  };

#include "StructInfo.hpp"
  // The field index of a member, 0 when the layout has no such member.
  inline uint32_t fieldIndexOf(const StructInfo& info, Decl* member)
  {
    auto it = info.fieldIndex.find(member);
    return it == info.fieldIndex.end() ? 0 : it->second;
  }
  // The place of bit-field member d in the layout info, or null when d is no bit field of it.
  inline const BitfieldInfo* bitfieldIn(const StructInfo& info, Decl* d)
  {
    auto it = info.bitfields.find(d);
    return it == info.bitfields.end() ? nullptr : &it->second;
  }
  // A lambda's closure: one struct per lambda, fields for the captures, one function. It does not
  // change once laid out: other emitters copy it without the lock (Shared::finalClosures, closureFor's
  // callers). What is known only later, the function the lambda is written in, is a ClosureWriter.
  struct ClosureInfo
  {
    std::string structName;
    std::vector<Decl*> captured;       // enclosing local per field (null for `this`)
    std::vector<bool> byRef;
    std::vector<Expr*> inits;          // init-captures: the initializer (null for other captures)
    std::vector<const Ty*> fieldTypes; // pointee type for references and `this`
    std::vector<uint32_t> bindings;    // a structured binding's name (captured is its hidden object), UINT32_MAX for any other capture
    std::string functionName;
    bool laidOut = false; // captures and fields known (read where the lambda is written); before that only the struct's name exists
    std::string failure;  // why laying it out failed where it is written, if it did
    bool failureShown = true; // whether its uses report that failure: not where it follows from a checker error (closureFor)
  };
  // The function a lambda is written in, recorded whenever it comes, often after the closure was laid
  // out and read by others: by its closure's writer (makeClosure) or by its call operator's emission on
  // demand. Kept apart from the ClosureInfo and read under the lock: written into the laid-out closure,
  // a copy racing with the write read a string being assigned (kpp crashed, 0xC0000005, in 6 to 8 of
  // 160 builds of 1,000 functions returning lambdas, each called beside it; tests\concurrency.ps1).
  struct ClosureWriter
  {
    const Ty* enclosingClass = nullptr; // what `this` in its body points to
    std::string writtenIn;              // the function it is written in (its call operator's requester in diagnostics)
    std::string writtenInContext;       // and as diagnostics show it (`a lambda in main(), line 12`)
    // The function whose texts the closure's are among (Shared::Definition::owner) where it is not writtenIn: a lambda in a
    // lambda belongs to the function the outer one is written in. Emitted again with a new body, that one makes both anew.
    std::string owner;
    size_t ownerHash = 0; // ownedBy's hash, taken once it is known by an incremental build (rebuildLLVM)
    bool ownerHashed = false;

    const std::string& ownedBy() const { return owner.empty() ? writtenIn : owner; }
  };

  // One step of the chain of instantiations that led to a function, for an error's notes (Emitter::fail):
  // the requester's statement that first asked for it (its file, null if unknown, and the offset of its
  // first token: the line is worked out for an error only), the requester as diagnostics show it, and
  // the requester's own step (null for a function that is no instantiation). Made once per instantiation
  // when its level is collected; shared, never changed. (An offset, not the node: a compile server keeps
  // it across builds that graft bodies, and its files with it, as it keeps Instantiation::f. With it the
  // number of edits its file had then: the note says where the edits since moved it, ParsedFile::offsetNow.)
  struct RequestStep
  {
    ParsedFile* file = nullptr;
    uint32_t offset = 0;
    uint32_t fileEdits = 0;
    std::string by;
    std::shared_ptr<const RequestStep> outer;
  };

  struct Instantiation
  {
    FunctionDecl* f;
    TemplateArgs args;
    const Ty* classTy;
    unsigned module;         // the module of the function that asked for it
    std::string requestedBy; // the name of that function, for diagnostics
    std::string name;        // the LLVM name to define it under (the declaration's), or empty
    unsigned depth;          // instantiations in the chain that asked for it, itself included
    std::string requestedByContext; // requestedBy as diagnostics show it (Emitter::currentContext)
    std::shared_ptr<const RequestStep> chain; // how it was asked for, for an error's notes
    std::string spelled; // its debug name, where f is a definition out of its class whose declaration gave name (Calls.cpp)
    const FunctionDecl* body = nullptr; // the copy of f typed for args that it was emitted from, once it was (null: f itself, or not yet)
  };

#include "SharedText.hpp"

#include "SpinMutex.hpp"
#include "SpinRecursiveMutex.hpp"

#include "NameSet.hpp"

#include "FinalAnswers.hpp"
  // A defined global as its uses name it (Emitter::globalFor): its IR name, and the function that
  // builds a thread_local one per thread (empty for any other global).
  struct GlobalAnswer
  {
    std::string name;
    std::string threadLocalInit;
  };
  // A global's key (the variable, and the class instance of a template's static member), hashed
  // for FinalAnswers' shards, which take the top bits.
  struct GlobalKeyHash
  {
    size_t operator()(const std::pair<Decl*, const Ty*>& k) const
    {
      uint64_t h = uint64_t(uintptr_t(k.first)) * 0x9E3779B97F4A7C15ull ^ uint64_t(uintptr_t(k.second));
      h = (h ^ (h >> 30)) * 0xBF58476D1CE4E5B9ull; // (splitmix64's finalizer)
      h = (h ^ (h >> 27)) * 0x94D049BB133111EBull;
      return size_t(h ^ (h >> 31));
    }
  };

  // A request for an instantiation: by which function (its IR name), and the instantiation depth
  // through it (the requested one included).
  struct Request
  {
    std::string by;
    unsigned depth = 0;
    std::string byContext; // by, as diagnostics show it (Emitter::currentContext)
    ParsedFile* file = nullptr; // the statement that asked (Emitter::requestingStatement): its file and first token's offset
    uint32_t offset = 0;
    uint32_t fileEdits = 0; // (the file's edits then: RequestStep)
    std::shared_ptr<const RequestStep> chain; // by's own (Emitter::currentChain)
  };

  struct Emitter;

  // A debug type's text (Shared::DebugTypeText's text and definition) with what module assembly reads of it, found when it is
  // set (on the emitter's thread that made it): the keys of the debug types it names (`!T`, each once), and where its own
  // metadata ids are and its placeholders (`!T` and `!G`), which renumberDebugIds found again in each module that took it.
  // Read-only to the modules' assembly, which appends it renumbered (appendRenumbered) without reading it through.
  class DebugText
  {
  public:
    DebugText() = default;
    DebugText(std::string text) { this->set(std::move(text)); }
    DebugText& operator=(std::string text)
    {
      this->set(std::move(text));
      return *this;
    }

    const std::string& str() const { return this->text; }
    operator const std::string&() const { return this->text; }
    operator std::string_view() const { return this->text; }
    bool empty() const { return this->text.empty(); }
    size_t size() const { return this->text.size(); }
    void clear() { this->set(std::string()); }
    friend bool operator==(const DebugText& a, const DebugText& b) { return a.text == b.text; }
    friend bool operator==(const DebugText& a, const std::string& b) { return a.text == b; }

    // The keys of the `!T` it names, sorted, each once.
    const std::vector<uint64_t>& typeKeys() const { return this->keys; }

    // The text appended to out, its own ids from base on (renumberDebugIds), the place in out of each `!T` and `!G` added to
    // places in order. Returns how many ids it has (the highest + 1).
    uint32_t appendRenumbered(std::string& out, uint32_t base, std::vector<uint32_t>& places) const
    {
      size_t at = out.size();
      out += this->text;
      for (const auto& [offset, local] : this->ids)
        pieces::writeId(out.data() + at + offset + 1, base + local);
      for (uint32_t offset : this->marks)
        places.push_back(uint32_t(at + offset));
      return this->used;
    }

  private:
    void set(std::string made)
    {
      this->text = std::move(made);
      this->keys.clear();
      this->ids.clear();
      this->marks.clear();
      this->used = 0;
      const char* begin = this->text.data();
      const char* end = begin + this->text.size();
      for (const char* at = (const char*)memchr(begin, '!', this->text.size()); at;
           at = (const char*)memchr(at + 1, '!', size_t(end - at - 1)))
      {
        if (at + 1 < end && (at[1] == 'T' || at[1] == 'G'))
        {
          this->marks.push_back(uint32_t(at - begin));
          if (at[1] == 'T')
            if (std::optional<uint64_t> key = pieces::placeholderAt(begin, this->text.size(), size_t(at - begin), 'T'))
              this->keys.push_back(*key);
        }
        uint32_t local = 0;
        if (!pieces::ownIdAt(at, begin, end, local))
          continue;
        this->ids.push_back({uint32_t(at - begin), local});
        this->used = std::max(this->used, local + 1);
      }
      std::sort(this->keys.begin(), this->keys.end());
      this->keys.erase(std::unique(this->keys.begin(), this->keys.end()), this->keys.end());
    }

    std::string text;
    std::vector<uint64_t> keys;
    std::vector<std::pair<uint32_t, uint32_t>> ids; // (an own id's '!', its number in the text)
    std::vector<uint32_t> marks;
    uint32_t used = 0;
  };

  // The names that a text uses, each once, in the order they come: where each stands in it (offset, length), and the low half of its
  // hash (NameHash), by which a search for a few names among all that the program's definitions use, 4.5 million in the game, passes
  // over the others without reading a text (NameFilter). In one block, the hashes first.
  class NameList
  {
  public:
    struct Name
    {
      uint32_t at, length;
    };
    class Iterator
    {
    public:
      using iterator_category = std::input_iterator_tag;
      using value_type = Name;
      using difference_type = std::ptrdiff_t;
      using pointer = void;
      using reference = Name;
      Iterator() = default;
      explicit Iterator(const uint32_t* place) : place(place) {}
      Name operator*() const { return {this->place[0], this->place[1]}; }
      Iterator& operator++() { return this->place += 2, *this; }
      Iterator operator++(int) { return Iterator(std::exchange(this->place, this->place + 2)); }
      bool operator==(const Iterator&) const = default;

    private:
      const uint32_t* place = nullptr;
    };

    NameList() = default;
    NameList(const std::vector<Name>& names, const std::vector<uint32_t>& hashes)
      : block(names.empty() ? nullptr : std::make_unique_for_overwrite<uint32_t[]>(names.size() * 3)), count(uint32_t(names.size()))
    {
      std::copy(hashes.begin(), hashes.end(), this->block.get());
      for (size_t i = 0; i < names.size(); ++i)
      {
        this->places()[i * 2] = names[i].at;
        this->places()[i * 2 + 1] = names[i].length;
      }
    }

    size_t size() const { return this->count; }
    Iterator begin() const { return Iterator(this->places()); }
    Iterator end() const { return Iterator(this->places() + size_t(this->count) * 2); }
    // Calls found(offset, length) for each name that may be one of wanted's.
    template<typename Wanted, typename F>
    void eachLike(const Wanted& wanted, F&& found) const
    {
      const uint32_t* const hashes = this->block.get();
      for (size_t i = 0; i < this->count; ++i)
        if (wanted.mayHold(hashes[i]))
          found(this->places()[i * 2], this->places()[i * 2 + 1]);
    }
    void moveTo(size_t i, uint32_t at) { this->places()[i * 2] = at; } // (the text is another one now, which has the same names)

  private:
    uint32_t* places() const { return this->block.get() + this->count; }

    std::unique_ptr<uint32_t[]> block;
    uint32_t count = 0;
  };

  // Of a few names looked for, a bit for each one's hash: mayHold says no of nearly every other name.
  class NameFilter
  {
  public:
    explicit NameFilter(size_t names) // (so many at most)
    {
      size_t bits = 4096;
      while (bits < names * 16)
        bits *= 2;
      this->words.resize(bits / 64);
      this->mask = uint32_t(bits - 1);
    }
    void add(std::string_view name)
    {
      const uint32_t bit = uint32_t(NameHash::hash(name.data(), name.size())) & this->mask;
      this->words[bit / 64] |= uint64_t(1) << (bit % 64);
    }
    bool mayHold(uint32_t hash) const { return hash &= this->mask, (this->words[hash / 64] >> (hash % 64) & 1) != 0; }

  private:
    std::vector<uint64_t> words;
    uint32_t mask = 0;
  };

  // What the emitters of one program share, under `mutex` (recursive: laying out a class lays out
  // the classes of its fields): class layouts, closures, globals, the instantiations asked for,
  // and the output. Everything else an emitter has is its own (the function it is emitting, and
  // caches of what only depends on the program).
  struct Shared
  {
    // The startup functions of the globals built at startup, each with where its global is
    // defined (ctorsText runs them in that order).
    // Its declaration (at) is where it is: a global's, that of a function the parser wrote to run at startup (ATTR_Startup: a
    // test's registration), none for a function with GCC's constructor attribute (member: before its file's globals, in the
    // order of the definitions), the explicit instantiation (ExplicitInstantiationDecl) that asks for an instance's static data
    // member, then in the order of the members' definitions (member, no other's). By their tokens as they are: a compile
    // server's build moves those of an edited file's kept declarations, and adds and removes the registrations of the tests
    // added and removed (Emitter::ctorsText).
    struct Startup
    {
      const ParsedFile* file; // (null: before every file's)
      const Decl* at;
      const Decl* member;
      std::string function;
      // The static members of class templates' instances that its initializer names (Emitter::noteStartupRead), whose
      // startup functions run before it (ctorsText).
      std::vector<std::string> after;

      uint32_t filePlace() const { return this->file ? this->file->index : 0; } // (as the files are ordered now)
      uint32_t place() const { return this->at ? this->at->token : 0; }
      uint32_t memberPlace() const { return this->member ? this->member->token : 0; }
    };
    // What a global's startup function does: builds it and registers its destruction; builds it alone
    // (one built before everything else, whose destruction is registered in its place: ExitOnly); or
    // registers it alone (one of constant data).
    enum class GlobalBuild { BuildAndExit, BuildOnly, ExitOnly };
    // How each global's constructor (`kpp.init.<name>`) was emitted (Emitter::emitGlobalConstructor's
    // arguments), by its name, and the names by the global: a server's build emits one again when
    // its initializer read an edited function (rebuildLLVM's changedGlobals).
    struct GlobalInit
    {
      VariableDecl* v;
      std::string name;
      const Ty* t;
      Expr* init;
      Node* at;
      bool perThread;
      VariableDecl* definition;
      std::optional<Startup> startupAt;
      GlobalBuild build;
      const Ty* classTy = nullptr; // (a class template's static member: the instance it is one of)
      // (a variable template's object, v what defines it: the arguments that its type and its initializer have)
      std::vector<std::pair<Decl*, const Ty*>> args;
    };
    // Folding's keys (foldInstances): 128 bits of a hash.
    struct FoldKey
    {
      uint64_t a = 0, b = 0;
      bool operator==(const FoldKey&) const = default;
    };
    // A definition in a module (a function's, a helper's in its home module) with the names its text
    // uses, found once on the thread that emitted it: module assembly reads these instead of scanning
    // the module's text again (and they are what an incremental build will keep per function).
    struct alignas(64) Definition
    {
      // What an incremental build's passes over every definition ask of it (rebuildLLVM), each taken once and kept: its owner's
      // hash (a set of owners tests it before the name), whether it is its own owner, the function an instance is emitted from as
      // written (GlobalScope::definitionOf, while the index is the one it was taken in: GlobalScope::indexVersion), whether its
      // own function is declared in a function's body, and whether its instance is made of what a function's body declares (a
      // lambda's closure, a local class or enumeration: localScopes). Taking them for each of the
      // game's 263,467 definitions at every edit was most of a language server's check of a body edit (kovarex, 2026-11-18: 0.3 s).
      struct Asked
      {
        size_t ownerHash = 0;
        const FunctionDecl* written = nullptr;
        const FunctionDecl* function = nullptr; // (emitted's, taken with isInstance)
        uint32_t writtenAt = 0; // GlobalScope::indexVersion() + 1 when written was taken, 0 before
        bool ownerHashed = false;
        bool hasLambda : 1 = false; // its instance is made of a lambda's closure
        signed char ownsItself : 2 = -1, inFunction : 2 = -1; // -1: not taken yet
        signed char madeOfLocals : 2 = -1;
        signed char isInstance : 2 = -1; // emitted for arguments or a class, or a member of a class declared in a function
      };
      // First what those passes read of every definition, in one line of the processor's cache: the game has 263,467 definitions of 320
      // bytes, and most passes of a small edit look into a few of them only. (Until 2026-12-30 it stood all over them: each pass read
      // three lines and more of each.)
      // The bits of two lists below, inlined and layouts (listBits): a pass looks at a list where its bits meet those of what it looks
      // for. (A layout spelled otherwise than its class, const or a reference to it: all of them.)
      uint64_t inlinedBits = 0, layoutBits = 0;
      // How it was emitted: set with inlined or positions, and for every instance's own definition (an edit of its
      // template's body, as written, emits it again).
      std::unique_ptr<Instantiation> emitted;
      mutable Asked asked;
      bool counted = false; // one of the build's functions (result.functions): not a catch filter, nor a global's constructor
      bool outline = false; // text is its outline (outlineText), not its IR

      std::string name;  // the IR name it defines (empty for a helper placed in its home module)
      std::string owner; // the function whose emission added it: itself, or the function a lambda is written in
      KeptText text; // (shared with the module pieces that hold it: ModulePieces.hpp)
      NameList names; // the `@names` in the text, as moduleText scans them
      std::vector<std::pair<uint32_t, uint32_t>> types; // the `%struct...`/`%closure...` it names
      // The definitions (as written: an instance's template's) of the trivial callees whose bodies
      // this function's emission holds, its lambdas' included (Emitter::noteInlined), and the constants
      // whose values its folds read: an edit of one of those bodies or initializers changes this
      // text, and rebuildLLVM emits it again as `emitted` says. And the copies of template instances' code that its emission
      // used (Emitter::useCopy): what is wrong in one counts while a definition holds it.
      std::vector<const void*> inlined;
      // The source positions its code holds (Emitter::lineColumnOf: an assert's line and column, a check's, a switch's or a
      // typed union's stop, a test call's, a caller location's), its lambdas' and its inlined callees' included, each by its
      // file and line, sorted: an edit that moves one emits it again (rebuildLLVM's movedPositions), in every build. A
      // global's constructor has its own.
      std::vector<std::pair<const ParsedFile*, uint32_t>> positions;
      // The class types whose layouts (or answers computed from them: size, destruction, bitwise
      // copy) its emission and its lambdas' used (Emitter::noteLayout), sorted: a changed layout
      // emits it again (rebuildLLVM's changedLayouts).
      std::vector<const Ty*> layouts;
      // A lambda's call operator its first caller emitted (Emitter::emitCallOperatorOnDemand): its
      // closure and call types, to emit it again on its own once its writer's edit dropped it.
      const Ty* closure = nullptr;
      const Ty* callType = nullptr;
      mutable std::vector<const Decl*> localScopes; // the functions whose bodies declare what its instance is made of, sorted (taken with madeOfLocals)
      // Folding (foldInstances, Codegen/FoldInstances.cpp): what its text is made of, taken by the first fold after it was
      // emitted, and a candidate's part in the folds while it stays (FoldState holds it too, by which the next fold finds the
      // definitions that came and went: one emitted again has a new one).
      struct FoldShape;
      mutable std::shared_ptr<FoldShape> fold;
    };
    static Definition definitionOf(std::string text);
    // The bits of a list of declarations or types, one of the 64 for each: two lists that have one in common have its bit.
    static uint64_t listBit(const void* entry) { return uint64_t(1) << (uint64_t(uintptr_t(entry)) * 0x9E3779B97F4A7C15ull >> 58); }
    template<typename List>
    static uint64_t listBits(const List& list)
    {
      uint64_t bits = 0;
      for (const auto* entry : list)
        bits |= listBit(entry);
      return bits;
    }
    // A kept session that assembles nothing (Shared::definitionTexts false) keeps of a definition's text only what its later
    // builds read: its define line, which finds a destructor helper's definition and main's; a hash of the whole text, so that
    // two outlines are equal only where the texts are; with --debug-info the lines naming a member function's declaration, by
    // which a class's debug definition lists the functions with code; and each name and type it names, names and types pointing
    // into the outline. A check of the game kept 1.4 GB of IR it never assembled.
    static void outlineText(Definition& d, bool debugDeclarations);
    bool programOwned(std::string_view owner) const { return programFunctions.holds(owner); }
    unsigned outputModules() const { return splitPieces ? 2 * moduleCount + unsigned(editFiles.size()) : moduleCount; }
    // Step 4's P2: per module, its program piece as handed to the stream at the barrier (PieceStream),
    // by its size and hash, for the end's check that it is the end's text.
    struct StreamedPiece
    {
      bool handed = false;
      uint64_t hash = 0;
      size_t size = 0;
    };
    // A debug build's linkonce_odr globals of the shared declarations (constants, string literals,
    // static data), each defined in one module, its home (a hash of its name), and declared
    // `external` in the other modules that name it (prepareModuleTexts, moduleText). Every module
    // defined every one before: 1.57 million definitions of the game's 64,779, a quarter of its IR,
    // compiled 128 times and thrown away by the linker 127 times.
    struct HomedGlobal
    {
      unsigned home;
      std::string declaration; // `@name = external [thread_local] global|constant TYPE[, align N]`
    };
    // The module emission puts item x in (x: a file's index, a name's hash): one of the modules after
    // the importable ones.
    unsigned emissionModule(size_t x) const { return importableModules + unsigned(x % (moduleCount - importableModules)); }
    // The module of what its first use emits, an instance or a lambda's function: by the hash of its name in a release build,
    // of its homeKey in a debug build.
    unsigned homeModule(std::string_view name) const { return emissionModule(std::hash<std::string_view>()(importableModules ? name : homeKey(name))); }
    // What a debug build homes the function of an IR name by (`@"std::Vector<Item*>::push_back(Item*&&)"`): the function that
    // writes a lambda, where the name has a lambda's (its own function's, or an argument's, the closure an instance is made
    // for); the class, of a member of a class template's instance; else the name. What calls one another is so in one module
    // more often, and is then no name the linker looks up there.
    static std::string_view homeKey(std::string_view name);
    // The module that defines a function: where it was placed, else where it was emitted; null if none.
    const unsigned* moduleDefining(const std::string& name) const
    {
      if (auto it = placedIn.find(name); it != placedIn.end())
        return &it->second;
      auto it = definedIn.find(name);
      return it == definedIn.end() ? nullptr : &it->second;
    }
    // A module declaration a function's emission adds every time it runs (a static local and its
    // guard, a static InitializerList's array), not once at a first use: it belongs to that function
    // (owner), and an incremental build replaces it with the function. Joins the module's
    // declarations when they are finished.
    struct OwnedEntry
    {
      std::string owner;
      std::string text;
      mutable size_t ownerHash = 0; // its owner's hash, taken once (Definition::Asked)
      mutable bool ownerHashed = false;
    };
    struct TypeLine
    {
      std::string_view line;      // `%struct.<hash> = type {...}`, in the finished `decls`
      std::vector<uint32_t> uses; // the type lines it names
    };
    // --debug-info's types, each made once per build by its key (Emitter::debugType: its IR spelling's
    // hash): its metadata text, numbered from 0 as a function's, naming other types by placeholders
    // (`!T` and a key's 16 hex digits) that module assembly resolves (appendDebugTypes). A compile
    // server's build (rebuildLLVM, a generation of its own) makes a type's text again when it first
    // names the type, an edited enum's enumerators then the new ones; the definitions it kept name the
    // types their own build made.
    // A class's text is its declaration (DIFlagFwdDecl, by its identifier); its definition, made once
    // the emission is done (Emitter::homeDebugClasses), is in its home's text alone (debugHomes).
    // A member function's (Emitter::debugMethod: the declaration its definition names) has code while a
    // definition of the program names it: its class's definition lists those alone.
    struct DebugTypeText
    {
      DebugText text;
      uint32_t generation = 0;
      const Ty* type = nullptr;       // a class's, as its build named it
      DebugText definition;           // a class's members, bases and vtable pointer
      uint32_t definitionGeneration = UINT32_MAX; // (that: none made yet, or it went with the class's layout: rebuildModules)
      bool hasCode = false;           // a member function's: a definition names it (rebuildModules takes it back with the definition)
      uint64_t textHash = 0, definitionHash = 0; // (theirs while takenTextsHashed: hashTakenTexts, PieceTrace)
    };

    explicit Shared(CodegenResult& result) : result(result) {}
    // The per-module parts, for n modules.
    void setModules(unsigned n)
    {
      moduleCount = std::max(1u, n);
      bodies.resize(moduleCount);
      moduleDecls.resize(moduleCount);
      vtablesIn.resize(moduleCount);
      tableUsers.resize(moduleCount);
      for (LiteralShard& s : literals)
        s.modules.resize(moduleCount);
      definitions.resize(moduleCount);
      ownedEntries.resize(moduleCount);
      keptModuleEntries.resize(moduleCount);
      placedHere.resize(moduleCount);
      placedDecls.resize(moduleCount);
      movedOut.resize(moduleCount);
      latePieces.resize(moduleCount);
    }

    SpinRecursiveMutex mutex;
    CodegenResult& result;
    unsigned moduleCount = 1;
    bool debug = true; // config::debug: asserts are compiled in
    SharedText decls;  // struct types, globals, string constants, declares
    SharedText body;   // function definitions (single module), or unused when split
    SharedText shared; // definitions every module carries (linkonce_odr): enum str(), the assert handler
    std::vector<SharedText> bodies;                         // per module
    std::vector<SharedText> moduleDecls;                    // per module: its string constants and vtables
    std::vector<Startup> startups;
    NameKeySet startupFunctions; // the functions startups names (a server's build emits one again)
    // --coverage (design.md 28): each function with probes, by its array's name, with how many it has
    // and its region map's constant (Emitter::coverFinish); module 0's kpp_coverage_table lists them
    // (Emitter::coverageTableText).
    struct CoverageEntry
    {
      size_t count = 0;
      std::string map;
    };
    std::map<std::string, CoverageEntry> coverageEntries;
    NameKeyMap<GlobalInit> globalInits;
    std::unordered_map<const Decl*, std::vector<std::string>> globalInitsOf;
    // A global defined with no constructor (constant data, globalForOnce), by its IR name: the declaration
    // its use named, its class (a template's instance, else null), the bodies its evaluation ran (as
    // written: noteInlined's) and the constants it read, and the types whose layouts it measured (sizeof,
    // alignof, a member's offset: the evaluator's hooks, foldHooks). A server's build checks it again when one
    // of them changed (rebuildModules: keptConstantGlobal), as no walk records that it read a constructor or a layout.
    struct ConstantGlobal
    {
      VariableDecl* v = nullptr;
      const Ty* classTy = nullptr;
      std::vector<const void*> ran;
      std::vector<const Ty*> layouts;
      const Expr* init = nullptr; // the initializer evaluated: its declaration has another once an edit gave it one
      bool onDemand = false;      // the program's, which a build from scratch defines only where code names it (considerStartupGlobal)
    };
    NameKeyMap<ConstantGlobal> constantGlobals;
    // The program's globals that functions build and that a build from scratch defines only where code names them (considerStartupGlobal):
    // `constexpr auto TWICE = [](i32 x) { return x * 2; };`, a thread_local. By their names, as those above.
    NameKeyMap<VariableDecl*> builtOnDemand;
    // The variable templates' values the code took (ConstHooks::variable: a fold, an object's data), by the definition each
    // was taken from and its arguments (the key: it, then each parameter and its argument), with the value taken. An edit can
    // change one with no walk of the code holding it reading anything it read (code that names `isSmall<Holder>` is walked
    // for its type, which is the same), so a server's build looks each one up again where the resolver keeps it
    // (rebuildModules): what holds one that changed is emitted again (the definitions note the variable template as an
    // initializer they read, Shared::Definition::inlined), and an object of one made again (variableObjects).
    struct VariableValue
    {
      VariableDecl* source = nullptr;
      std::vector<std::pair<Decl*, const Ty*>> args;
      ConstValue value;
    };
    std::map<std::vector<const void*>, VariableValue> variableValues;
    // The built-in traits' values the code took (ConstHooks::trait: a fold of `std::isNothrowDefaultConstructible<After>`, an
    // `if constexpr` on one, and the traits computing one asks), by the trait's name and its arguments, with the value taken
    // and the declarations of the classes and enumerations its arguments name (sources). As a variable template's value, an
    // edit can change one with no walk of the code holding it reading anything it read (code naming the trait is walked for
    // its type, bool), so a server's build looks each one up again where the resolver keeps it (rebuildModules): what holds
    // one that changed is emitted again (the definitions note its sources as initializers they read,
    // Shared::Definition::inlined). A trait of no class or enumeration (`isSame<i32, u8>`) is none: no edit changes it.
    struct TraitValue
    {
      std::vector<const Decl*> sources;
      bool value = false;
    };
    std::map<std::pair<std::string, std::vector<const Ty*>>, TraitValue> traitValues;
    // The names qualifiednameof wrote (`Label` for Limited<7>, the instance's one alias: GlobalScope::aliasNameOf), by the type
    // named, with the text and the declarations of the instances in it whose aliases it looked up (sources). An edit can give one
    // of those another alias, or none, with no walk of the code holding the name reading anything (a constant's edit makes `using
    // Label = Limited<MAXIMUM>;` name another instance), so a server's build names each one again (rebuildModules): what holds
    // one written otherwise now is emitted again (the definitions note its sources as initializers they read,
    // Shared::Definition::inlined). A type with no instance in it (`Entity*`) is none: no alias names it.
    struct NameWritten
    {
      std::vector<const Decl*> sources;
      std::string text;
    };
    std::unordered_map<const Ty*, NameWritten> namesWritten;
    // A variable template's object for some arguments (Emitter::variableTemplateObject: `@"isSmall<Holder>"`, defined in the
    // shared declarations by its first use), by its IR name: the variable template as it was named, the value's key in
    // variableValues (empty: its fold took none), the type its definition gives it and the one its value is converted to (null:
    // zero, built at startup or by each thread, globalInits), the types its name holds (its arguments, the class it is a member
    // of: made for a lambda's closure, it goes with that, globalsGone), and its definition's text around the value. A server's
    // build makes its definition again with the value asked again, and puts it in the kept one's place where it changed
    // (rebuildModules, constantLines).
    struct VariableObject
    {
      VariableDecl* v = nullptr;
      VariableDecl* source = nullptr; // (what defines it: v, or a specialization)
      std::vector<const void*> key;
      const Ty* type = nullptr;
      const Ty* valueType = nullptr;
      std::vector<const Ty*> named;
      std::string before, after;
    };
    std::map<std::string, VariableObject, std::less<>> variableObjects;
    // Those that the texts of an edit's build name as another variable template's or specialization's, or of another type
    // (Emitter::variableInstanceGlobal: `template<typename T> requires (Shown<T>) i64 WIDTH<T> = 80;` once an edit has made Item
    // Shown, where `i32 WIDTH = 4;` was the one).
    std::vector<std::string> objectsOfOthers;
    // The enumerators of class templates' instances whose written values a text holds that is written once for the program (an
    // enumeration's str(), isValid() and enumeratorName(), its debug type), and what evaluating them ran and read.
    std::unordered_set<const void*> enumeratorsHeld;
    std::mutex variableValuesMutex; // (the six: emitters take them on every thread)
    NameKeyMap<std::string> threadLocalInits; // a thread_local global built per thread -> the function building it
    std::vector<NameKeySet> vtablesIn; // per module: the vtables it already has
    // Per module: each of those vtables and descriptors -> the functions whose emission asked the module for it, by the hashes of
    // their names (Emitter::noteTableUser). A build from scratch gives a module the tables its texts store and no other; a compile
    // server's rebuild takes a dropped text's asking back, and a table that no text of the module asks for any more goes from
    // the module's declarations (rebuildModules, dropUnusedTables).
    std::vector<NameKeyMap<std::vector<uint64_t>>> tableUsers;
    // vtablesIn's and tableUsers' locks, a module's by its number (Emitter::tablesLock), not the shared lock: under one, only
    // that module's tables and its declarations' text (whose own lock is taken under it), so it is taken last.
    std::mutex tablesMutexes[64];
    std::unordered_map<ParsedFile*, unsigned> fileModule;   // file -> module
    NameKeyMap<unsigned> definedIn;    // function name -> module
    NameKeyMap<std::string> declareLines; // function name -> its declare line
    // The program's own definitions of C functions that code generation calls for itself (`malloc` and `free` for new and delete),
    // those that were declared for such a call before the definition was emitted (leaveOutDefined).
    std::vector<std::string> declaredFirst;
    NameKeyMap<const Ty*> irTypeNames; // irTypeName(): a struct type's IR name -> its type
    SpinMutex irTypeNamesMutex;                              // (irTypeNames' own: taken without the shared lock)
    // String literals (constantName): each name's contents, one name per contents for the whole
    // program; the names the shared declarations define, and those each module defines itself. In
    // shards by the name, a lock each (the emitters queued on one lock for them all).
    struct LiteralShard
    {
      SpinMutex mutex;
      NameKeyMap<std::string> contents;
      NameKeySet shared;
      std::vector<NameKeySet> modules;
    };
    LiteralShard literals[64];
    LiteralShard& literalShard(const std::string& name) { return literals[(NameHash()(name) >> 58) % std::size(literals)]; }
    const LiteralShard& literalShard(const std::string& name) const { return literals[(NameHash()(name) >> 58) % std::size(literals)]; }
    // The layouts, published whole (vtables included) by the emitter that built one first: each
    // builds a layout without the shared lock, as its own copy (Emitter::structFor), and the first
    // copy published is the class's. Under structsMutex, held only to look up and publish.
    std::unordered_map<const Ty*, StructInfo> structs;
    std::unordered_map<const Ty*, StructInfo*> structsByType; // any spelling of a class type (const, a reference, a declaration) -> its layout
    SpinMutex structsMutex;
    SpinMutex descriptorsMutex; // a published layout's typeInfoName and descriptorText (descriptorFor makes them on demand)
    std::unordered_map<Decl*, std::string> globals;
    // A static local that code its function's emission does not write names too (Emitter::staticLocal):
    // its definition by name, which every module naming it has a copy of; a build of one module
    // defines it once.
    NameKeyMap<std::string> sharedStatics;
    NameKeySet sharedStaticsDefined;
    // The globals whose definition failed: what their uses report, and whether they report it (not what follows from a checker error).
    std::map<std::pair<Decl*, const Ty*>, std::pair<std::string, bool>> failedGlobals;
    // Those, and the globals whose definition had an error and stands: the variable, the instance of a class template whose static
    // member it is, or null, and its name, empty for one that failed before it had one and for one whose definition the program's own
    // list of startup globals asked for (Emitter::emitStartupGlobal). They go with the build whose errors they are, so that a compile
    // server's session is kept: the next build makes them again as a build from scratch does, by their first use or by the list.
    struct ErroredGlobal
    {
      VariableDecl* v;
      const Ty* classTy;
      std::string name;

      bool operator<(const ErroredGlobal& other) const { return std::tie(v, classTy, name) < std::tie(other.v, other.classTy, other.name); }
    };
    std::set<ErroredGlobal> erroredGlobals;
    // Globals an emitter is defining (Emitter::claimGlobal), by the emitter: another emitter that needs one waits for that
    // definition (or failure) alone, not for the shared lock, which no definition holds. What each waiting emitter waits for,
    // so that a wait that would close a cycle (two globals whose initializers name each other, defined by two emitters) is
    // not made.
    std::mutex claimsMutex;
    std::condition_variable claimsChanged;
    std::map<std::pair<Decl*, const Ty*>, const void*> evaluating;
    std::unordered_map<const void*, std::pair<Decl*, const Ty*>> claimWaits;
    // Each file's line starts, made by the first emitter that asks (Emitter::linesOf) for every emitter: each emitter's own
    // scanned each file it emitted code from once more (the game's debug code comes from 4,086 files, 46.6 MB and 1.14 M
    // lines), and kept them, on every thread.
    std::mutex lineStartsMutex;
    std::unordered_map<const ParsedFile*, std::unique_ptr<LineStarts>> lineStarts;
    // The static members an explicit instantiation names (`template struct Registry<int>;`), by IR name: where their startup
    // functions run, the explicit instantiation's place, whichever function or global defines them first (globalForOnce).
    NameKeyMap<Startup> instanceStartupPlaces;
    // The globals built at startup (level 0's first items), while a build from scratch emits its levels: a global's value that
    // names one has its initializer evaluated before the global's lock (Emitter::preEvaluateNamed). Read only meanwhile.
    std::unordered_set<std::pair<Decl*, const Ty*>, GlobalKeyHash> startupKeys;
    std::atomic<size_t> failuresRemembered{0}; // shared functions marked emitted though they failed (no session kept)
    std::atomic<size_t> failedLayouts{0};      // failed layouts and closures, whose uses fail with them: they go with the build (forgetFailures)
    bool dyncastEmitted = false;                        // the @kpp.dyncast helper is in `decls`
    NameKeyMap<std::string> instanceGlobals; // static members of class template instantiations, by name
    // Each of those by its name: the member and the instance (--debug-info: an edit that moves the member's line makes its
    // DIGlobalVariable again, rebuildLLVM, as it does a global's).
    NameKeyMap<std::pair<VariableDecl*, const Ty*>> instanceGlobalMembers;
    // A compile server's: the globals that the text of the shared declarations still defines and nothing else here knows any
    // more: a static member of a class template's instance or a variable template's object, made for a type that is no more (an
    // old lambda's closure) or that no text names, and a variable of the program that an edit took out or gave another
    // initializer, or a constant of it that no text names. A use makes one anew: its new definition takes the old one's place in
    // the text, or the old one goes from it once no text is found to name it (rebuildModules).
    std::set<std::string> globalsGone;
    // Those, and the strings that such a constant or an edited enumeration's function named, that an edit's dropped texts named
    // and no text emitted since does: whether another text does is asked by the first build without errors that writes its
    // modules.
    std::set<std::string> globalsUnchecked;
    // What was made for a lambda that is still in the program, its call operator, its thunk, the instances of templates made for its closure,
    // and went with the function that had asked for it first: whether a text that stays names one that nothing made again is asked
    // by the first build without errors that writes its modules.
    std::set<std::string> lambdaCodeUnchecked;
    // The names of the types that are no more (`%closure.X`, `%struct.X`) whose lines that text still has: the line of another
    // type of the name takes the old one's place.
    std::set<std::string, std::less<>> typeLinesGone;
    NameSet declaredNames;                               // IR names with a declare/define line
    std::atomic<size_t> functions{0};                    // functions defined (result.functions once done)
    std::unordered_map<const Ty*, ClosureInfo> closures; // keyed by the lambda type (one per enclosing instantiation)
    std::unordered_map<const Ty*, ClosureWriter> closureWriters; // by the (unqualified) lambda type
    std::unordered_set<const Ty*> closuresEmitted;       // lambdas whose call operator is emitted (or being emitted)
    // The lambdas whose call operators no function's emission makes, by the (unqualified) lambda type. One written outside any function,
    // whose operator a constant made (Emitter::emitOwnCallOperator): the arguments of the template instance that made the closure. And one
    // that code calls and whose closure no code makes (unmade: Emitter::emitUnmadeCallOperator, which asks for its place anew). rebuildLLVM
    // emits one again on its own when a layout it used, a body it inlined or a position it holds changed.
    struct OwnOperator
    {
      std::vector<std::pair<Decl*, const Ty*>> instance;
      bool unmade = false;
    };
    std::unordered_map<const Ty*, OwnOperator> ownCallOperators;
    NameKeyMap<const Ty*> lambdaInstances; // call operators of generic lambdas and thunks of lambdas emitted so far, by IR name: whose closure
    // A lambda's function-pointer thunk (Emitter::lambdaThunk), by its IR name -> the (unqualified) closure whose call operator it
    // calls. Its own owner, made once by the first use that converts the closure, it goes with an old closure's operator, or
    // once no text reaches it (rebuildLLVM: the thunks of old closures; unreachedOnDemand).
    NameKeyMap<const Ty*> thunkClosures;
    // The call operators of lambdas written in a template's instance whose function a constant holds, by IR name: the instance
    // that emits each (Emitter::useClosureMaker), which a text that names the operator uses (unreachedOnDemand).
    NameKeyMap<std::string> constantOperators;
    NameSet requested;                                   // instantiated names queued or emitted
    FinalAnswers<const Ty*, StructInfo*> finalLayouts;   // complete (or failed) layouts, by any spelling of the class type
    FinalAnswers<const Ty*, std::pair<uint64_t, uint64_t>> finalSizes; // classSizeAndAlign
    FinalAnswers<const Ty*, bool> finalDestruction;      // needsDestruction of a class
    FinalAnswers<const Ty*, ClosureInfo*> finalClosures; // laid-out closures (closureFor)
    // Globals defined for good (globalFor; never dropped, as `globals` keeps their names).
    FinalAnswers<std::pair<Decl*, const Ty*>, GlobalAnswer, GlobalKeyHash> finalGlobals;
    bool mallocDeclared = false;
    std::atomic<bool> usesAssert{false};                 // some assert was emitted: the module needs kpp_assert_failed
    std::atomic<bool> usesProgramExit{false};            // an object of static storage is destroyed at the program's end: kpp_atexit
    std::atomic<bool> usesThreadExit{false};             // a thread_local is destroyed at its thread's exit: kpp_thread_atexit
    std::atomic<bool> usesExceptions{false};             // the program needs the exception runtime
    std::atomic<bool> usesNoexceptFilter{false};         // Windows: a noexcept function's catchpad names kpp.eh.filter.noexcept
    NameKeyMap<bool> emittedShared; // typeinfo and destructor thunks emitted
    // The thunks of pointers to virtual member functions, which read a slot of the object's vtable (`@"pmf.Both.Both::more()"`,
    // made once for the program: Emitter::memberFunctionThunk), each with the class whose table gave the slot: a compile
    // server's rebuild that lays that class out again drops the thunk, its slot may have moved, and the code emitted again
    // writes it anew (rebuildModules). Under the shared lock. So is the function that destroys an array of static storage
    // (`@"kpp.dtor.Item[2]"`, Emitter::destructorThunk), which has its elements' class's offsets in it.
    NameKeyMap<const Ty*> layoutThunks;
    // The functions written for each enumeration (str(), isValid(), enumeratorName(), the enum-name intrinsic's `kpp.enumName.E`), by
    // its type: a compile server's rebuild that takes the enumeration out takes them out with it. Under the shared lock.
    std::unordered_map<const Ty*, std::set<std::string>> enumFunctions;
    std::string exceptionTypeinfo;                       // typeinfo of the library's Exception, once seen
    std::string exceptionMessageOffset = "0"; // where the message is in an Exception, after its vtable pointer
    uint64_t exceptionMessageMark = 0;                   // the byte of Exception's message (a String) that says heap or small
    std::vector<std::vector<Definition>> definitions;    // per module, sorted by text at the end (as SharedText sorts)
    // False in the kept session of a check (CodegenOptions::assemble false) of a debug build: it never assembles a module, so
    // each definition keeps its outline alone (outlineText); a build that would assemble declines it (rebuildModules).
    bool definitionTexts = true;
    // Folding (kovarex, 2026-12-07: "Fold identical instances of the same template in debug builds?", "Yes, fold them"): a debug
    // build of several modules, and a release build, compile once each set of instances whose code and lines are the same (the
    // same template's, whose types have the same layouts and whose callees are folded alike), the one its key's order keeps;
    // the others are left out of their modules (moduleText), which declare them where their texts name them, and the kept
    // one's text defines each as an alias of it (`@other = alias i8, ptr @kept`): its object has every name, and the link
    // nothing more to do. One whose address a text takes is never left out, as C++ gives each function an address of its own.
    // In the debugger an instance left out shows as the one kept: its name and types, the same lines. A release build's
    // ThinLTO optimizes the code once, and inlines it where an alias is called as where the one kept is (it imports an alias as
    // a copy of what it aliases); its definitions are placed once folded (Emitter::placeShortDefinitions).
    bool foldInstances = false;
    NameKeySet folded;                               // the instances left out, by IR name
    NameKeyMap<std::vector<std::string>> foldedInto; // each instance kept, by IR name: those left out that are its aliases
    // What the last fold found, kept by a compile server's session for the next (Codegen/FoldInstances.cpp): each candidate's
    // key, callees and callers, the sets of each key, how many texts take each name's address. A build after an edit reads the
    // texts made since alone, keys again only the definitions made since and the candidates that call them, and folds again
    // the sets they leave or join.
    struct FoldState;
    std::shared_ptr<FoldState> foldState;
    // Streaming's barrier (docs/compile-speed.md, "Codegen"): a debug build's module is cut into a
    // program piece, which can be assembled once level 0 is emitted, and an instance piece with the
    // rest (splitPieces). A program piece declares the functions its definitions name that are defined only later
    // (instances, destructor helpers, lambdas' call operators emitted on demand, the entry point)
    // from requestDeclarations: each one's declaration as its signature gives it when it is first
    // asked for, never as a call site spells it (taking a function's address names no type).
    // barrierDefined and barrierCounts are level 0's barrier, for the check at the end that every
    // such name has a declaration and that it is its definition's (checkRequestDeclarations).
    NameKeyMap<std::string> requestDeclarations; // under definitionsMutex
    NameKeySet barrierDefined; // every name a text defines at the barrier (only with checkBarrier)
    std::vector<size_t> barrierCounts; // per module: its definitions at level 0's barrier
    bool barrierTaken = false;
    bool rebuilding = false; // an edit's build is under way (rebuildModules)
    std::vector<const Ty*> laidOutNow; // in one with --debug-info: the classes laid out since it began, under structsMutex
    // In one: a lambda's closure that found its name another type's of the same lambda (Emitter::irTypeName), one it had before the
    // edit, whose code should have gone: codegen in full. Under irTypeNamesMutex.
    std::string closureOfOther;
    // KPP_CHECK_BARRIER (set by run_tests and spec until program pieces are assembled): the check at
    // the end that every name level 0 uses and only a later text defines has a barrier declaration,
    // and that it is its definition's (B's review: test-only until the pieces rely on it).
    bool checkBarrier = getenv("KPP_CHECK_BARRIER") != nullptr;
    // How the build hands its modules over (CodegenOptions::form; with KPP_CHECK_REBUILD, Both where it would be Pieces).
    ModuleForm form = ModuleForm::Text;
    // The pieces: a debug build of several modules (the builds that home their globals) has each
    // module's text in two, the output's modules being the program pieces (0..M-1), then the instance
    // pieces (M..2M-1). A module's program piece holds what the functions the program writes (level
    // 0, by IR name in programFunctions) own (Definition::owner, OwnedEntry::owner): their
    // definitions, their lambdas' call operators, their catch filters, their static locals. It is
    // assembled from texts that do not change once written (programPieceText), so it is one text at
    // level 0's barrier, at the end and in a server's build. The instance piece holds the rest
    // (moduleText's instancePiece) and declares what the program piece defines.
    bool splitPieces = false;
    // The functions that the program writes, each with its file (rebuildLLVM: less the removed, with the added). In shards by
    // the names' hashes, each filled by one thread: at the barrier every emitter waits for them.
    struct ProgramFunctions
    {
      static constexpr size_t shardCount = 32;
      std::array<NameKeyMap<const ParsedFile*>, shardCount> shards;

      static size_t shardOf(std::string_view name) { return NameHash::hash(name.data(), name.size()) % shardCount; }
      bool holds(std::string_view name) const { return this->shards[shardOf(name)].count(name) != 0; }
      // (null where it holds none of this name)
      const ParsedFile* fileOf(std::string_view name) const
      {
        const NameKeyMap<const ParsedFile*>& shard = this->shards[shardOf(name)];
        auto it = shard.find(name);
        return it == shard.end() ? nullptr : it->second;
      }
      void erase(const std::string& name) { this->shards[shardOf(name)].erase(name); }
    };
    ProgramFunctions programFunctions;
    // Edit pieces (CodegenOptions::editPieces): output module 2M + e is the program piece of editFiles[e]'s program
    // functions, which their module's program piece leaves out (programPieceText's edit); their definitions stay in their
    // module's texts. editModulesNow: the modules a file of which got a piece since the last rebuildLLVM (addEditPieces), which
    // it assembles again. A null file is one that left the program (fileModulesNow): its piece, empty, is module 0's, until
    // another file takes its place.
    std::vector<const ParsedFile*> editFiles;
    std::unordered_map<const ParsedFile*, unsigned> editPieceOfFile;
    std::vector<unsigned> editModulesNow;
    // The edit piece a program function's definitions go in (its owner's file's), or -1: its module's program piece.
    int editPieceOf(const std::string& owner) const
    {
      if (editFiles.empty())
        return -1;
      auto piece = editPieceOfFile.find(programFunctions.fileOf(owner));
      return piece == editPieceOfFile.end() ? -1 : int(piece->second);
    }
    unsigned editModule(unsigned e) const
    {
      auto it = fileModule.find(const_cast<ParsedFile*>(editFiles[e]));
      return it == fileModule.end() ? 0 : it->second;
    }
    std::vector<size_t> barrierOwned; // per module: its owned entries at level 0's barrier
    // KPP_CHECK_BARRIER: each module's program piece as level 0's barrier assembles it, compared with
    // the one the end assembles; and whether the barrier's is not the whole piece (late): a definition
    // or owned entry of a program function came after the barrier (a lambda's call operator a caller of
    // a later level emitted; none in the game), or a type it names had no line yet (a closure a program
    // function holds, laid out by the lambda's writer at a later level: FusionGeneratorPrototype::
    // addToDescription's, in 3 of the game's 128 modules).
    std::vector<std::string> barrierPieces;
    std::vector<char> latePieces;
    std::vector<StreamedPiece> streamedPieces;
    // A release build's modules [0, importableModules) hold the short definitions emitted in the
    // others (Emitter::placeShortDefinitions); 0 in a debug build, whose modules are as emitted.
    unsigned importableModules = 0;
    bool homeGlobals = false;
    NameViewKeyMap<HomedGlobal> homedGlobals; // by `@name`, a view into decls
    NameViewKeyMap<unsigned> homedComdats;     // `$name` -> its global's home
    std::vector<std::vector<std::string_view>> homeNames;            // per module: the names its homed globals' initializers use
    std::vector<std::string_view> namedByShared;                     // the names the shared lines every module keeps use
    // The shared declarations as homedDeclsFor takes them, made with homedGlobals (prepareModuleTexts) so that a module's
    // pass is over these and not over the text's lines (the game's 27 MB, most of it its homed tables, walked line by line
    // for each module): each line in order, with what a module's choice of it depends on, the lines every module copies as
    // they are joined into one unit where they follow one another. A unit's text is a view into decls without its last
    // line's end; homeNameGlobals and namedBySharedGlobals are homeNames' and namedByShared's homed globals (their
    // places among homedGlobals' entries, each found once a build), homeNameDeclared and namedBySharedDeclared their
    // functions and external variables that decls declares (their places among declUnitNames' entries).
    struct DeclUnit
    {
      enum class Kind : uint8_t
      {
        Copy,    // (lines every module copies)
        Type,    // a type definition: left out (the module's own are written apart)
        Declare, // a function's or an external variable's declaration: copied where it is named (which: its place among declUnitNames') and not defined (Emitter::declarationLeftOut)
        Comdat,  // a homed global's comdat: copied where it is defined (which: its home)
        Global   // a homed global: defined in its home, declared where named (which: its place among homedGlobals')
      };
      std::string_view text;
      Kind kind = Kind::Copy;
      uint32_t which = 0;
    };
    std::vector<DeclUnit> declUnits;
    size_t declUnitsCopied = 0; // the bytes of the Copy units with their lines' ends
    NameViewKeyMap<uint32_t> declUnitNames; // by `@name`, a view into decls: its place
    std::vector<std::vector<uint32_t>> homeNameGlobals, homeNameDeclared;
    std::vector<uint32_t> namedBySharedGlobals, namedBySharedDeclared;
    // Module assembly's names as numbers (Emitter::modulePieces), made by prepareAssembly once the texts, the fold and the
    // placement are final and before the modules are assembled, read-only while they are. A name's number is its place among
    // definedIn's entries (a function by its IR name, with its sigil), past them its place among `extra`'s (a placed one
    // definedIn lacks); per number what a module asks of the name (Facts), asked beforehand for a build that assembles every
    // module, and by the module itself where few are (a server's build after an edit). A module marks the numbers in an array
    // of its own, where each name went through std::string sets and maps by its text, several times a module, nearly all of
    // them the same names in every module (the game's debug build: 771,270 names asked about in its 128 instance pieces,
    // 469,426 of them once a module). Also, the same for every module: the names shared.text uses (sharedUses, in order, as
    // irNamesIn finds them: the reach of an instance piece's own declarations and the declares read them all),
    // namedByShared's with their numbers, and the functions the shared declarations name (sharedReferences; per module those
    // of the homed globals it defines, homeReferences).
    struct HeadNames
    {
      static constexpr uint32_t none = UINT32_MAX;
      static constexpr uint32_t unknown = UINT32_MAX - 1; // (a homed global's place not asked yet)
      enum : uint8_t
      {
        SharedDeclared = 1,
        Folded = 2
      };
      struct Use
      {
        std::string_view name; // (with its sigil, a view into shared.text)
        uint32_t number = none, homed = none;
        bool foldedAddress = false; // (its address taken, not called, and folding left it out: an error)
      };

      struct Facts
      {
        uint32_t module = 0, homed = none;       // where it is defined (moduleDefining); its place among homedGlobals' entries
        const std::string* declareLine = nullptr; // (declareLines' text, or null; not in ask's)
        uint8_t flags = 0;                        // whether the shared declarations declare it, whether folding left it out
      };

      bool made = false;
      size_t defined = 0; // (definedIn's entries when made)
      NameViewKeyMap<uint32_t> extra;
      std::vector<Facts> facts; // (per number, or empty: each asked as it comes)
      std::vector<Use> sharedUses;
      std::vector<std::pair<std::string_view, uint32_t>> namedByShared;
      std::vector<uint32_t> sharedReferences;
      std::vector<std::vector<uint32_t>> homeReferences;

      size_t count() const { return this->defined + this->extra.size(); }
      bool madeFor(const Shared& sh) const { return this->made && this->defined == sh.definedIn.size(); }
      uint32_t numberOf(const Shared& sh, std::string_view name) const
      {
        if (auto it = sh.definedIn.find(name); it != sh.definedIn.end())
          return uint32_t(it - sh.definedIn.begin());
        if (!this->extra.empty())
          if (auto it = this->extra.find(name); it != this->extra.end())
            return it->second;
        return none;
      }
      std::string_view nameOf(const Shared& sh, uint32_t n) const
      {
        return n < this->defined ? std::string_view(sh.definedIn.begin()[n].first) : this->extra.begin()[n - this->defined].first;
      }
      uint32_t homedOf(const Shared& sh, std::string_view name) const
      {
        if (!sh.homeGlobals)
          return none;
        auto it = sh.homedGlobals.find(name);
        return it == sh.homedGlobals.end() ? none : uint32_t(it - sh.homedGlobals.begin());
      }
      Facts of(const Shared& sh, uint32_t n) const { return this->facts.empty() ? this->ask(sh, n) : this->facts[n]; }
      Facts ask(const Shared& sh, uint32_t n) const
      {
        std::string_view name = this->nameOf(sh, n);
        auto placed = sh.placedIn.find(name); // (an extra one is always placed)
        return {placed != sh.placedIn.end() ? placed->second : sh.definedIn.begin()[n].second, this->homedOf(sh, name), nullptr,
                uint8_t((sh.sharedDeclared.count(name) ? SharedDeclared : 0) | (sh.folded.count(name) ? Folded : 0))};
      }
      const std::string* declareLineOf(const Shared& sh, uint32_t n) const
      {
        if (!this->facts.empty())
          return this->facts[n].declareLine;
        auto line = sh.declareLines.find(this->nameOf(sh, n));
        return line != sh.declareLines.end() ? &line->second : nullptr;
      }
    };
    HeadNames headNames;
    // A release build's (ThinLTO's) shared units: each line of the shared declarations that defines or declares a global or a
    // function, or is a global's comdat, and each unit of the shared definitions (a function, a global, a comdat), with the
    // names it uses (prepareModuleTexts).
    // A module carries those its own texts reach, not all of them (moduleText): every module carried every one before, and
    // the game's two tint tables (8.7 MB of IR each, Tile::waterEffectTints and pollutedWaterEffectTints) were in all 64 of
    // its modules, 1,098 of its 2,462 MB of release IR (copies in all 1,253 MB), which clang parsed to throw away.
    bool reachShared = false;
    std::vector<std::vector<std::string_view>> reachUnitNames;                     // per unit: the names it uses, without the sigil
    std::unordered_map<const char*, uint32_t> reachUnitAt;                          // a unit's first character -> its index
    NameViewKeyMap<std::vector<uint32_t>> reachUnitsDefining;                     // a name without the sigil -> the units defining it
    std::vector<std::string_view> reachRoots; // the names the shared lines every module carries use (LLVM's own globals, those of a section by name)
    std::vector<std::vector<const Definition*>> placedHere; // per module: the definitions placed in it
    std::vector<std::string> placedDecls;                    // per module: what they name from where they were emitted
    NameKeyMap<unsigned> placedIn;      // a placed definition's name -> its module
    std::unordered_set<const Definition*> placedAway;        // the definitions placed in another module than their own
    std::vector<std::vector<std::string_view>> movedOut;     // per module: its declarations' lines placed in another (static locals)
    // Held to add a definition (definitions, definedIn, declareLines: only added to while functions
    // are emitted, read once they all are), and to name a constant (constantName).
    SpinMutex definitionsMutex;
    std::vector<std::vector<OwnedEntry>> ownedEntries;   // per module
    std::vector<std::vector<std::string>> keptModuleEntries; // KPP_CHECK_REBUILD: the module declarations, before they were finished
    NameKeySet sharedDeclared;      // functions with a declare line in `decls`, found once
    std::set<std::string> sharedReferences;              // program functions `decls` names (sorted: the same declares in every run); none where globals are homed (homeNames, namedByShared)
    std::vector<TypeLine> typeLines;                     // the type definitions, in `decls` order (prepareModuleTexts)
    NameViewKeyMap<uint32_t> typeIndex; // a type's name -> its line
    std::map<std::string, FunctionDecl*> undefinedUses;  // kpp functions used whose definition was not found (only declared)
    std::map<std::string, const Ty*> closureCalls;       // call operators of (non-generic) lambdas called, by name -> the lambda's type
    bool stubMissing = false;                            // --stub-missing: what is left out becomes stubs that abort (generateLLVM)
    bool despiteErrors = false;                          // --keep-going: the IR assembled despite errors
    Target target;                                       // the platform the IR is for (--target)
    // A session kept across errors (generate): the program functions whose emission raised them, by
    // IR name (emitted again by every later build), the instances too (with how each was emitted: an
    // error typed into a template's body, kovarex 2026-11-20), and the modules not assembled since they changed.
    NameKeyMap<FunctionDecl*> erroring;
    NameKeyMap<Instantiation> erroringInstances;
    NameKeySet layoutErrors; // those of both whose error was a layout or a closure that could not be made: it goes when that one can be
    std::vector<bool> unassembled;
    // A debug build in pieces (splitPieces), the server's: per output piece (outputText's numbering), the hash of what its last
    // assembly took its text from (rebuildModules' pieceInputsOf; 0 before its first, as after a build in full), so that a piece
    // whose inputs are the ones it had keeps its text and its object, unassembled; per module, whether a build that assembled
    // nothing changed it, the next one that assembles taking its pieces by their inputs (unassembled: each of them).
    std::vector<uint64_t> pieceInputs;
    std::vector<bool> unassembledInputs;
    // How the modules' texts, as last written, declare each function that a build which wrote no module (it had errors) has taken out
    // or made again since: the next one that writes modules makes those anew that name a function declared otherwise now
    // (rebuildModules, functionsRetyped).
    NameKeyMap<std::string> declaredInTexts;
    // KPP_CHECK_PIECES: per output piece, its text's hash when last assembled (each piece kept is assembled too, and compared).
    std::vector<uint64_t> pieceTexts;
    // What each piece took by name or key, as its last assembly found them, from texts that change apart from what its inputs
    // hash (pieceInputsOf, pieceSharedInputs): the type lines it holds (each one's place in typeLines: a class's layout), the
    // debug types (a class's members, an enum's enumerators) and globals' debug texts it holds (by key; a type with whether the
    // piece is its home), the declare lines of the functions it declares (by name), each with its text's hash (0: none there).
    // A build assembles a piece again when one of them is another text now (pieceTraceStands), and only that piece: the game's
    // Inserter given a data member, the 16 of its 33 debug pieces that hold neither its type line nor its debug type keep their
    // texts, where every piece was assembled again (2026-12-14).
    struct TakenDebugType
    {
      uint64_t key = 0, hash = 0;
      bool homed = false; // (appendDebugTypes' defined: the piece's module is the class's home, its definition taken)
    };
    struct PieceTrace
    {
      bool complete = false; // (false: none recorded, or a type named that has no line)
      bool requests = false; // (its declarations taken from requestDeclarations too: a program piece's)
      std::vector<std::pair<uint32_t, uint64_t>> types;
      std::vector<TakenDebugType> debugTypes;
      std::vector<std::pair<uint64_t, uint64_t>> debugGlobals;
      std::vector<std::pair<std::string, uint64_t>> declarations;
    };
    std::vector<PieceTrace> pieceTraces;  // (per output piece)
    // Whether the hashes of the texts a trace can hold are made for this assembly (hashTakenTexts: typeLines' in typeLineHashes,
    // the debug types' beside their texts), as a build that assembles every module has them; else each is taken as it is asked.
    bool takenTextsHashed = false;
    std::vector<uint64_t> typeLineHashes;
    // A build with errors, or a check, dropped texts that named functions made on demand, and did not ask which of those no
    // text reaches now (the functions that failed have no text; a check writes no module): the first build without errors
    // that writes its modules asks (rebuildModules, unreachedOnDemand).
    bool onDemandUnchecked = false;
    // (with it: the polymorphic class instances whose layout those texts used, asked about then too)
    std::vector<const Ty*> layoutsUnchecked;
    // (and the shared helpers those texts named: the functions written once for the program and homed in one module, Shared::
    // emittedShared's, that a build from scratch writes only for a text that names one: rebuildModules)
    NameKeySet helpersUnchecked;
    bool inlineTrivial = true;                          // trivial callees emitted in their callers (--no-inline: false)
    bool sanitizeUndefined = false;                      // --sanitize undefined: Emitter::undefinedCheck
    bool sanitizeOverflow = false;                       // --sanitize overflow: signed overflow, Emitter::undefinedCheck
    bool sanitizeThread = false;                         // --sanitize thread: vtable pointers' loads and stores tagged (vptrAccess)
    bool sanitizeAddress = false;                        // --sanitize address: the startup functions run from one (Emitter::ctorsText)
    bool coverage = false;                               // --coverage: probes in the program's own functions (Emitter::coverBegin)
    std::string generatedSources;                        // CodegenOptions::generatedSources
    bool debugInfo = false;                              // --debug-info: line tables for the debugger (Emitter::debugLines)
    bool fullDebugInfo = false;                          // --debug-info unoptimized: variables and types too (Emitter::debugVariable)
    // An unoptimized build for Windows with no importable modules, --debug-info or not: the lines in its code are constants
    // (Emitter::lineOperand) that a compile server's patch of a kept object rewrites (driver::patchLineTables).
    bool patchableLines = false;
    // Those types, in shards by key, each under a lock of its own: under the shared lock, which every
    // emitter's other work takes too, 32 emitters asking for types and member functions at once spun or
    // slept on it in 60% of homeDebugClasses' samples in the game's debug build. Each shard also has the
    // keys of the classes as a generation takes their entries (Emitter::debugType), in the order they
    // come, which homeDebugClasses takes level by level (it scanned every entry once a level: about 0.1 s
    // apiece, every core but one idle). Read without the locks once the emission and homeDebugClasses
    // are done (findDebugType: appendDebugTypes).
    struct DebugTypeShard
    {
      SpinMutex mutex;
      std::unordered_map<uint64_t, DebugTypeText> types;
      std::vector<uint64_t> classesNamed;
      std::unordered_map<uint64_t, const Ty*> arrays; // (of classes, whose size changes with their layouts: rebuildModules)
      // The member functions that a compile server's build describes otherwise than the build before, and the types that those
      // descriptions named and name no more (Emitter::debugMethod): rebuildModules assembles again the modules that hold one.
      std::vector<uint64_t> methodsChanged, typesUnnamed;
    };
    static constexpr size_t debugTypeShardCount = 64;
    DebugTypeShard debugTypeShards[debugTypeShardCount];
    DebugTypeShard& debugTypeShard(uint64_t key) { return debugTypeShards[(key * 0x9E3779B97F4A7C15ull) >> 58]; }
    const DebugTypeText* findDebugType(uint64_t key) const
    {
      const DebugTypeShard& shard = debugTypeShards[(key * 0x9E3779B97F4A7C15ull) >> 58];
      auto it = shard.types.find(key);
      return it == shard.types.end() ? nullptr : &it->second;
    }
    // The classes that have a definition (homeDebugClasses alone changes one), kept with the entries
    // across a compile server's builds.
    std::unordered_set<uint64_t> debugClassesDefined;
    // Those of them that debugHomes lacks, and those it has that have none now.
    std::unordered_set<uint64_t> debugHomesChanged;
    // Whether the class of key has a definition from now on. False: nothing changed.
    bool defineDebugClass(uint64_t key, bool defined)
    {
      if (defined ? !debugClassesDefined.insert(key).second : !debugClassesDefined.erase(key))
        return false;
      if (!debugHomesChanged.insert(key).second)
        debugHomesChanged.erase(key);
      return true;
    }
    // The types that a class's definition named before a compile server's build made it again and names no more (homeDebugClasses, a
    // data member taken out): rebuildModules asks whether anything names them still.
    std::vector<uint64_t> debugTypesUnnamed;
    // The classes as written whose member functions an edit put in, took out or gave another access or declared type (describeAgain):
    // the next rebuildModules defines them again, with those functions' declarations.
    std::unordered_set<const Decl*> classesDescribedAgain;
    // The classes whose definitions hold a static constant's value read from another constant
    // (Emitter::staticConstant), by that constant: an edit of it defines them again (rebuildModules).
    std::mutex debugConstantReadersMutex;
    std::unordered_map<const Decl*, std::unordered_set<const Ty*>> debugConstantReaders;
    // --debug-info's globals (Emitter::debugGlobal), by their IR names' hash: the metadata of each,
    // which the module whose text defines it gets (appendDebugTypes).
    std::unordered_map<uint64_t, std::string> debugGlobals;
    // The globals whose metadata a compile server's build made otherwise than it was (Emitter::debugGlobal), or that it dropped, each
    // with the one it had: their home modules are assembled again (rebuildModules), whose texts name the metadata by key alone.
    std::vector<std::pair<std::string, std::string>> debugGlobalsRemade;
    uint32_t debugGeneration = 0;
    // The marks of the function templates that the emitters name instances of (Emitter::signatureMark), by the template: one for all
    // of them, as telling it compares the template with every other one of its name.
    struct SignatureMark
    {
      uint32_t of = UINT32_MAX; // the debugGeneration it is of: an edit may add another template of the name
      std::string text;         // `#8c5e1f03`, or nothing
    };
    struct SignatureMarkShard
    {
      std::shared_mutex mutex;
      std::unordered_map<const FunctionDecl*, SignatureMark> marks;
    };
    SignatureMarkShard signatureMarkShards[16];
    // The arguments of each class specialization as the names of its functions and static members have them (Emitter::specialisationArgs).
    std::shared_mutex specialisationsMutex;
    std::unordered_map<const ClassDecl*, std::string> specialisations;
    std::vector<std::vector<uint64_t>> debugHomes; // per module, the classes it defines (their keys, in order)
    std::shared_ptr<const std::vector<DebugClass>> debugClasses; // those classes with their names (CodegenResult's), made with debugHomes
    std::atomic<bool> debugClassRetyped{false}; // a class's name leads to another type than when debugClasses was made
    std::vector<DebugClass> debugValueClasses;     // CodegenResult::debugValueClasses (Emitter::findDebugValueClasses)
    std::pair<uint64_t, uint64_t> debugValueClassesAt{0, 0}; // GlobalScope::indexVersion() + 1 and layoutsChanged when they were found
    std::atomic<uint64_t> layoutsChanged{0}; // one more for each class layout that structs gets or loses
    void takeOutLayout(const Ty* key)
    {
      this->structs.erase(key);
      ++this->layoutsChanged;
    }
    // Work after the emission on every emitter of the build at once, each on a thread of its own
    // (the caller's thread runs the first): homeDebugClasses' levels. Set by the session that made
    // the emitters, which outlive the build with this state; unset, the caller does the work alone.
    std::function<void(const std::function<void(Emitter&)>& work)> onEmitters;
    // --debug-info: the program's main and wmain (their IR names), each with its DIFile and line, where
    // the entry that calls it is in the debug information (Emitter::emitEntry).
    NameKeyMap<std::pair<std::string, size_t>> entryDebug;
    // The functions an instance's code names through a template argument's value (`template<auto m>` given `&Obj::b`, a
    // function pointer's or a member function pointer's parameter read in its body: Emitter::rvalueOf), under the shared lock.
    // An instance is named by its arguments' spelling (`pair<&Obj::a, &Obj::b>`), which the function taken out and added again
    // keeps, its signature edited: a rebuild that takes one out generates the program in full (rebuildModules).
    std::unordered_set<const Decl*> functionArguments;
    // --debug-info: the generated destructors (`@kpp.dtor.X`) the debug information names, each with its class, whose
    // line its text holds: a compile server gives one its class's new line (Emitter::generatedDestructorDebug).
    NameKeyMap<const Ty*> describedDestructors;
    NameKeyMap<std::string> stubMessages; // a stubbed function -> "qualified name at file:line"
  };

  // A metadata id as the IR text writes it: ten digits, zeros before (`%010u`), at to[0..9].
  inline void writeDebugId(char* to, uint32_t id) { pieces::writeId(to, id); }

  // --debug-info: a definition's own metadata ids (Emitter::debugId: `!` and ten digits, after a
  // space or at a line's start) become base + its own id, in place (pieces::renumber). Returns how many it used. With
  // marks, the place (offset + its place in text) of every `!T` and `!G` it passes is added to marks,
  // in order: what appendDebugTypes would otherwise find again by a scan of the whole text.
  inline uint32_t renumberDebugIds(char* text, size_t size, uint32_t base, std::vector<uint32_t>* marks = nullptr, size_t offset = 0)
  {
    return pieces::renumber(text, size, base, marks, offset);
  }

  // --debug-info with variables: the key of a placeholder at text[at] (pieces::placeholderAt), or nothing.
  inline std::optional<uint64_t> debugTypeKeyAt(std::string_view text, size_t at, char letter = 'T')
  {
    return pieces::placeholderAt(text, at, letter);
  }

  // What a module text reserves past the texts it is assembled from: room for what its debug information appends after
  // the definitions (appendDebugTypes' types and globals, debugModuleTailFor's tail). Until 2026-11-30 they found none,
  // and the whole text was copied to a block twice its size, every page of it touched again: each of the 32 pieces of
  // the game's debug build. A quarter of the text with variables (the game's pieces take 1.8 to 11%, kpp-factorio
  // e0392b17); a text that takes more grows as before.
  inline size_t debugMetadataRoom(const Shared& sh, size_t size)
  {
    return (sh.debugInfo ? 4096 : 0) + (sh.fullDebugInfo ? size / 4 : 0);
  }

  // --debug-info with variables: the types a module's definitions (out from `from` on) name by
  // placeholder (Emitter::debugType), with the types those name, and the classes homed here (their
  // definitions: homed, Shared::debugHomes; every other class its declaration), each once: appended
  // to out with ids from nextDebugId on, in their keys' order (the text does not depend on the order
  // of emission), and every placeholder in out from `from` on replaced in place by its type's id,
  // padded with blanks to the placeholder's width. Before them the globals the module's text defines
  // (a definition's `!dbg` placeholder, `!G` and a key, anywhere in out: Emitter::debugGlobal), each
  // one's metadata once. Returns the ids of the list of the classes defined here, the compile unit's
  // retainedTypes (LLVM's CodeView writer emits a type only when something in its module names it,
  // and a class's home may not), and of the list of those globals, its globals (0: none), for
  // debugModuleTailFor. marks: the places of the `!T` and `!G` in out from `from` on, in order, as
  // the renumbering of the definitions noted them (renumberDebugIds), so that only the text before
  // `from` is scanned; without them all of it is (the whole text scanned four times was the larger
  // part of this function's 8% of a debug --check of the game: A's profile, 2026-11-09).
  struct DebugLists
  {
    uint32_t retained = 0, globals = 0;
  };
  // The hash a piece's trace keeps of a text it took (Shared::PieceTrace): never 0, which is none.
  inline uint64_t takenTextHash(std::string_view text)
  {
    uint64_t h = NameHash::hash(text.data(), text.size());
    return h ? h : 1;
  }
  inline uint64_t takenTypeLineHash(const Shared& sh, size_t t)
  {
    return sh.takenTextsHashed ? sh.typeLineHashes[t] : takenTextHash(sh.typeLines[t].line);
  }
  // Of the text appendDebugTypes takes for a debug type: its definition where the piece is its home and it has one, its text
  // otherwise, 0 for none.
  inline uint64_t takenDebugTypeHash(const Shared& sh, const Shared::DebugTypeText* type, bool homed)
  {
    if (!type)
      return 0;
    uint64_t h;
    if (homed && !type->definition.empty())
      h = (sh.takenTextsHashed ? type->definitionHash : takenTextHash(type->definition)) * 0x9E3779B97F4A7C15ull + 1;
    else
      h = sh.takenTextsHashed ? type->textHash : takenTextHash(type->text);
    return h ? h : 1;
  }
  inline uint64_t takenDebugGlobalHash(const Shared& sh, uint64_t key)
  {
    auto it = sh.debugGlobals.find(key);
    return it == sh.debugGlobals.end() || it->second.empty() ? 0 : takenTextHash(it->second);
  }
  // Of the declaration a piece takes for a function defined elsewhere: its declare line, or a program piece's its request's
  // (requests: Shared::requestDeclarations), 0 for none.
  inline uint64_t takenDeclarationHash(const Shared& sh, const std::string& name, bool requests)
  {
    if (auto it = sh.declareLines.find(name); it != sh.declareLines.end())
      return takenTextHash(it->second);
    if (requests)
      if (auto it = sh.requestDeclarations.find(name); it != sh.requestDeclarations.end())
        return takenTextHash(it->second);
    return 0;
  }

  // The core of appendDebugTypes, for a module whose definitions are kept apart from its head (ModulePieces): the
  // globals head names (each `!G` in it, written as its id in place) and those globalKeys name (the definitions', in order),
  // then the types typeKeys name (the definitions'), with those their texts and the globals' name, appended to metadata,
  // their own placeholders resolved. types and globals: each placeholder's id (the definitions' are resolved by whoever
  // writes or reads them: ModulePieces::text, kir's reader).
  inline DebugLists debugMetadataFor(const Shared& sh, char* head, size_t headSize, const std::vector<uint64_t>& globalKeys,
                                     const std::vector<uint64_t>& typeKeys, std::string& metadata, uint32_t& nextDebugId,
                                     const std::vector<uint64_t>* homed, Shared::PieceTrace* trace,
                                     std::vector<std::pair<uint64_t, uint32_t>>& types, std::vector<std::pair<uint64_t, uint32_t>>& globals)
  {
    DebugLists lists;
    std::vector<uint32_t> places; // (the `!T` and `!G` of each text appended to metadata, noted as renumberDebugIds numbers it)
    std::vector<uint32_t> headPlaces;
    std::vector<uint64_t> globalOrder; // (every valid `!G` before the metadata, in order)
    std::string_view before(head, headSize);
    for (size_t at = before.find("!G"); at != std::string_view::npos; at = before.find("!G", at + 2))
    {
      headPlaces.push_back(uint32_t(at));
      if (std::optional<uint64_t> key = pieces::placeholderAt(head, headSize, at, 'G'))
        globalOrder.push_back(*key);
    }
    globalOrder.insert(globalOrder.end(), globalKeys.begin(), globalKeys.end());
    auto listOf = [&](const std::vector<uint32_t>& ids) -> uint32_t
    {
      if (ids.empty())
        return 0;
      char line[24];
      snprintf(line, sizeof line, "!%010u = !{", nextDebugId);
      metadata += line;
      for (size_t i = 0; i < ids.size(); ++i)
      {
        char id[16];
        snprintf(id, sizeof id, "!%010u", ids[i]);
        metadata += i ? ", " : " ";
        metadata += id;
      }
      metadata += "}\n";
      return nextDebugId++;
    };
    std::unordered_map<uint64_t, uint32_t> globalIds;
    std::vector<uint32_t> globalList;
    if (trace)
    {
      std::unordered_set<uint64_t> taken;
      for (uint64_t key : globalOrder)
        if (taken.insert(key).second)
          trace->debugGlobals.push_back({key, takenDebugGlobalHash(sh, key)});
    }
    for (uint64_t key : globalOrder)
      if (!globalIds.count(key))
        if (auto it = sh.debugGlobals.find(key); it != sh.debugGlobals.end() && !it->second.empty())
        {
          globalIds[key] = nextDebugId;
          globalList.push_back(nextDebugId);
          size_t start = metadata.size();
          metadata += it->second;
          nextDebugId += renumberDebugIds(metadata.data() + start, it->second.size(), nextDebugId, &places, start);
        }
    for (const auto& [key, id] : globalIds)
      globals.push_back({key, id});
    std::sort(globals.begin(), globals.end());
    for (uint32_t at : headPlaces)
      if (std::optional<uint64_t> key = pieces::placeholderAt(head, headSize, at, 'G'))
      {
        if (uint32_t id = pieces::idIn(globals, *key))
        {
          writeDebugId(head + at + 1, id);
          memset(head + at + 11, ' ', 7);
        }
        else if (at >= 7 && memcmp(head + at - 7, ", !dbg ", 7) == 0)
          memset(head + at - 7, ' ', 25); // (a global no emitter described: no attachment)
      }
    // The types: each key once, then all of them in the order of their keys (keys, sorted after the closure). Each with its
    // type and the text the module takes of it (its definition where the module is its home), asked once.
    struct Taken
    {
      const Shared::DebugTypeText* type = nullptr;
      const DebugText* text = nullptr;
      bool defined = false;
    };
    FlatMap<uint64_t, Taken> taken;
    std::vector<uint64_t> keys, work;
    auto add = [&](uint64_t key)
    {
      if (taken.try_emplace(key).second)
      {
        keys.push_back(key);
        work.push_back(key);
      }
    };
    // (the definitions', then those of the globals' metadata appended above)
    for (uint64_t key : typeKeys)
      add(key);
    for (uint32_t at : places)
      if (metadata[at + 1] == 'T')
        if (std::optional<uint64_t> key = debugTypeKeyAt(metadata, at))
          add(*key);
    if (homed)
      for (uint64_t key : *homed)
        add(key);
    while (!work.empty())
    {
      uint64_t key = work.back();
      work.pop_back();
      if (const Shared::DebugTypeText* type = sh.findDebugType(key))
      {
        bool defined = homed && std::binary_search(homed->begin(), homed->end(), key);
        const DebugText& text = defined && !type->definition.empty() ? type->definition : type->text;
        taken.find(key)->second = {type, &text, defined};
        for (uint64_t named : text.typeKeys())
          add(named);
      }
    }
    std::sort(keys.begin(), keys.end());
    if (trace)
      for (uint64_t key : keys)
      {
        const Taken& t = taken.find(key)->second;
        bool defined = homed && std::binary_search(homed->begin(), homed->end(), key);
        trace->debugTypes.push_back({key, takenDebugTypeHash(sh, t.type, defined), defined});
      }
    for (uint64_t key : keys)
      if (const Taken& t = taken.find(key)->second; t.type && !t.text->empty())
      {
        types.push_back({key, nextDebugId});
        nextDebugId += t.text->appendRenumbered(metadata, nextDebugId, places);
      }
    for (uint32_t at : places)
      if (metadata[at + 1] == 'T')
        if (std::optional<uint64_t> key = debugTypeKeyAt(metadata, at))
        {
          if (uint32_t id = pieces::idIn(types, *key))
          {
            writeDebugId(&metadata[at + 1], id);
            memset(&metadata[at + 11], ' ', 7);
          }
          else
            memcpy(&metadata[at], "null              ", 18); // (a type no emitter made: none)
        }
    std::vector<uint32_t> retained;
    for (uint64_t key : keys)
      if (uint32_t id = pieces::idIn(types, key); id)
        if (const Taken& t = taken.find(key)->second; t.defined && !t.type->definition.empty())
          retained.push_back(id);
    lists.retained = listOf(retained);
    lists.globals = listOf(globalList);
    return lists;
  }

  inline DebugLists appendDebugTypes(const Shared& sh, std::string& out, size_t from, uint32_t& nextDebugId, const std::vector<uint64_t>* homed = nullptr,
                                     const std::vector<uint32_t>* marks = nullptr, Shared::PieceTrace* trace = nullptr)
  {
    // The places of the `!T` and `!G` in out from `from` on: the definitions' (marks, or a scan).
    std::vector<uint32_t> places;
    if (marks)
      places = *marks;
    else
      for (size_t at = out.find('!', from); at != std::string::npos; at = out.find('!', at + 1))
        if (at + 1 < out.size() && (out[at + 1] == 'T' || out[at + 1] == 'G'))
          places.push_back(uint32_t(at));
    std::vector<uint64_t> globalKeys, typeKeys;
    for (uint32_t at : places)
      if (std::optional<uint64_t> key = debugTypeKeyAt(out, at, out[at + 1]))
        (out[at + 1] == 'G' ? globalKeys : typeKeys).push_back(*key);
    std::string metadata;
    std::vector<std::pair<uint64_t, uint32_t>> types, globals;
    DebugLists lists = debugMetadataFor(sh, out.data(), from, globalKeys, typeKeys, metadata, nextDebugId, homed, trace, types, globals);
    pieces::resolve(out.data(), out.size(), places, types, globals);
    out += metadata;
    return lists;
  }

  // --sanitize thread: a vtable pointer's load or store carries TBAA's "vtable pointer" tag, as clang's C++
  // does, which ThreadSanitizer's pass makes __tsan_vptr_read and __tsan_vptr_update: a constructor's or
  // destructor's store of the pointer the object already has is then no race with another thread's virtual
  // call (only a store that changes it is). Untagged, TSan reported every destructor that ends a thread
  // making virtual calls on its object (the game's routers, 2026-11-14), which C++ never did. The tag's
  // nodes (vptrAccessMetadata, codegen.hpp) are numbered past any module's own (9 digits: renumberDebugIds
  // renumbers 10), and driver::forTarget appends them to every module of a build with --sanitize thread.
  inline std::string vptrAccess(bool sanitizeThread)
  {
    return sanitizeThread ? ", !tbaa !999999990" : "";
  }

  // --debug-info: what every module's line tables refer to (the definitions' `unit: !0`, `type: !2`).
  // The functions' own ids start after these.
  inline const char* const debugModuleTail = "!llvm.dbg.cu = !{!0}\n"
                                             "!llvm.module.flags = !{!3, !4}\n"
                                             "!0 = distinct !DICompileUnit(language: DW_LANG_C_plus_plus, file: !1, producer: \"kpp\", "
                                             "isOptimized: false, runtimeVersion: 0, emissionKind: LineTablesOnly)\n"
                                             "!1 = !DIFile(filename: \"kpp\", directory: \"\")\n"
                                             "!2 = !DISubroutineType(types: !{})\n"
                                             "!3 = !{i32 2, !\"CodeView\", i32 1}\n"
                                             "!4 = !{i32 2, !\"Debug Info Version\", i32 3}\n";
  // The tail for a target: DWARF instead of CodeView off Windows. The producer (CodeView's S_COMPILE3,
  // DWARF's DW_AT_producer) is kpp with its release version, without the commit and "+dirty": the
  // objects of one version are the same (docs/build.md, "Versions"). An unoptimized build's has
  // variables and types (Shared::fullDebugInfo): FullDebug. Line tables alone in DWARF name every function,
  // as CodeView's do (debugInfoForProfiling: LLVM leaves out the entry of one that inlines nothing, which a
  // debugger then names by its symbol, the kept instance's where its code is folded: design.md 37).
  inline std::string debugModuleTailFor(const Target& target, bool full, DebugLists lists = {})
  {
    std::string tail = debugModuleTail;
    if (full)
    {
      const std::string kind = "emissionKind: LineTablesOnly";
      char types[40] = "", globals[40] = "";
      if (lists.retained)
        snprintf(types, sizeof types, ", retainedTypes: !%010u", lists.retained);
      if (lists.globals)
        snprintf(globals, sizeof globals, ", globals: !%010u", lists.globals);
      tail.replace(tail.find(kind), kind.size(), std::string("emissionKind: FullDebug") + types + globals);
    }
    std::string version = kppVersion();
    version.erase(std::min(version.find('+'), version.size()));
    const std::string producer = "producer: \"kpp\"";
    tail.replace(tail.find(producer), producer.size(), "producer: \"kpp " + version + "\"");
    if (!target.windows())
    {
      const std::string codeView = "!3 = !{i32 2, !\"CodeView\", i32 1}";
      tail.replace(tail.find(codeView), codeView.size(), "!3 = !{i32 7, !\"Dwarf Version\", i32 5}");
      const std::string lineTables = "emissionKind: LineTablesOnly";
      if (size_t at = tail.find(lineTables); at != std::string::npos)
        tail.insert(at + lineTables.size(), ", debugInfoForProfiling: true");
    }
    return tail;
  }
  inline const uint32_t debugFirstId = 16;

  // Module assembly's end, the same for every module (Emitter::modulePieces, programPieces): after its head, its definitions
  // (with --debug-info each one's own metadata ids from its base on, the bases one after another from debugFirstId), the
  // debug globals and types they name (with variables: appendDebugTypes' core, homed and trace as there), the module's tail
  // of metadata (debugModuleTailFor), and its aliases. The module's text is the pieces' (ModulePieces::text): the head,
  // the metadata, the definitions, the aliases.
  inline ModulePieces modulePiecesOf(const Shared& sh, std::string head, std::vector<KeptText> definitions, std::string aliases,
                                     const std::vector<uint64_t>* homed, Shared::PieceTrace* trace)
  {
    ModulePieces made;
    made.numbered = sh.debugInfo;
    made.placeholders = sh.fullDebugInfo;
    uint32_t nextDebugId = debugFirstId;
    std::vector<uint64_t> globalKeys, typeKeys;
    made.definitions.reserve(definitions.size());
    for (KeptText& text : definitions)
    {
      uint32_t base = sh.debugInfo ? nextDebugId : 0;
      if (sh.debugInfo)
        nextDebugId += text.debugIds();
      if (sh.fullDebugInfo)
      {
        typeKeys.insert(typeKeys.end(), text.typeKeys(), text.typeKeys() + text.typeKeyCount());
        globalKeys.insert(globalKeys.end(), text.globalKeys(), text.globalKeys() + text.globalKeyCount());
      }
      made.definitions.push_back({std::move(text), base});
    }
    made.head = std::move(head);
    DebugLists lists;
    if (sh.fullDebugInfo)
      lists = debugMetadataFor(sh, made.head.data(), made.head.size(), globalKeys, typeKeys, made.metadata, nextDebugId, homed, trace, made.types,
                               made.globals);
    if (sh.debugInfo)
      made.metadata += debugModuleTailFor(sh.target, sh.fullDebugInfo, lists);
    made.tail = std::move(aliases);
    return made;
  }

  // --debug-info: metadata before what names it. To LLVM's parser a `!N` it has not read yet is a temporary
  // node and later a replaceAllUsesWith, and every `!dbg` in a function body was one, each function's metadata
  // following its body and the shared metadata ending the module: 3 to 4% of a module's compile. The order of
  // the text does not change the object. A definition is kept as Emitter::debugLines writes it (its body, then
  // its own metadata), so appended with the metadata first; the shared metadata moves when it is known, after
  // the definitions (appendDebugTypes reads what they name).
  inline void appendDefinitionMetadataFirst(std::string& out, std::string_view definition) { pieces::appendMetadataFirst(out, definition); }

  // out's text from metadataAt on, moved to definitionsAt.
  inline void moveMetadataBeforeDefinitions(std::string& out, size_t definitionsAt, size_t metadataAt)
  {
    const std::string metadata = out.substr(metadataAt);
    out.resize(metadataAt);
    out.insert(definitionsAt, metadata);
  }

  // Calls found(offset, length) for each `@name` a text names, as module assembly has always scanned
  // them: every '@', a quoted name to its closing quote, an unquoted one over [A-Za-z0-9-$._]. (Also the '@' that ends a
  // quoted name, MSVC's `@"??_7Shape@@6B@"`: what follows, up to the next quote or the text's end, is no name.)
  template<typename F>
  inline void irNamesIn(std::string_view text, F&& found)
  {
    for (size_t i = text.find('@'); i != std::string_view::npos; i = text.find('@', i + 1))
    {
      size_t end;
      if (i + 1 < text.size() && text[i + 1] == '"')
      {
        end = text.find('"', i + 2);
        end = end == std::string_view::npos ? text.size() : end + 1;
      }
      else
      {
        end = i + 1;
        while (end < text.size() && (isalnum((unsigned char)text[end]) || strchr("-$._", text[end])))
          ++end;
      }
      found(i, end - i);
    }
  }

  // The key of global `name`'s debug metadata (Shared::debugGlobals, its `!G` placeholder): the hash of its
  // IR name without the `@` and the quotes.
  inline uint64_t debugGlobalKey(const std::string& name)
  {
    std::string_view bare = name.rfind("@\"", 0) == 0 ? std::string_view(name).substr(2, name.size() - 3) : std::string_view(name).substr(1);
    uint64_t key = 14695981039346656037ull;
    for (unsigned char c : bare)
      key = (key ^ c) * 1099511628211ull;
    return key;
  }

  inline Shared::Definition Shared::definitionOf(std::string text)
  {
    Definition d;
    d.text = KeptText(std::move(text));
    std::string_view t = d.text;
    struct Hashed
    {
      std::string_view name;
      uint64_t hash;
      bool operator==(const Hashed& other) const { return this->hash == other.hash && this->name == other.name; }
    };
    struct HashOf
    {
      size_t operator()(const Hashed& name) const { return size_t(name.hash); }
    };
    FlatSet<Hashed, HashOf> seen;
    std::vector<NameList::Name> names;
    std::vector<uint32_t> hashes;
    irNamesIn(t, [&](size_t at, size_t length)
    {
      const uint64_t hash = NameHash::hash(t.data() + at, length);
      if (!seen.insert(Hashed{t.substr(at, length), hash}).second)
        return;
      names.push_back({uint32_t(at), uint32_t(length)});
      hashes.push_back(uint32_t(hash));
    });
    d.names = NameList(names, hashes);
    NameViewKeySet types;
    for (size_t i = t.find('%'); i != std::string_view::npos; i = t.find('%', i + 1))
    {
      std::string_view rest = t.substr(i + 1);
      if (!rest.starts_with("struct.") && !rest.starts_with("closure."))
        continue;
      size_t end = i + 1;
      while (end < t.size() && (isalnum((unsigned char)t[end]) || t[end] == '.' || t[end] == '_'))
        ++end;
      if (types.insert(t.substr(i, end - i)).second)
        d.types.push_back({uint32_t(i), uint32_t(end - i)});
      i = end - 1;
    }
    return d;
  }

  inline void Shared::outlineText(Definition& d, bool debugDeclarations)
  {
    if (d.outline)
      return;
    std::string_view t = d.text;
    size_t define = t.starts_with("define ") ? 0 : t.find("\ndefine ");
    size_t headerEnd = define == std::string_view::npos ? 0 : t.find('\n', define + 1);
    headerEnd = headerEnd == std::string_view::npos ? t.size() : headerEnd;
    size_t size = headerEnd + 20;
    for (auto [at, length] : d.names)
      size += length + 1;
    for (auto [at, length] : d.types)
      size += length + 1;
    std::string out;
    out.reserve(size);
    out.append(t.substr(0, headerEnd));
    char hash[24];
    snprintf(hash, sizeof hash, "\n; %016llx\n", (unsigned long long)d.text.hash());
    out += hash;
    if (debugDeclarations)
    {
      static constexpr std::string_view declaration = ", declaration: !T";
      for (size_t at = t.find(declaration); at != std::string_view::npos;)
      {
        size_t from = t.rfind('\n', at);
        from = from == std::string_view::npos ? 0 : from + 1;
        size_t to = t.find('\n', at);
        to = to == std::string_view::npos ? t.size() : to;
        out.append(t.substr(from, to - from)).push_back('\n');
        at = to == t.size() ? std::string_view::npos : t.find(declaration, to);
      }
    }
    auto moved = [&](uint32_t at, uint32_t length)
    {
      const uint32_t now = uint32_t(out.size());
      out.append(t.substr(at, length)).push_back('\n');
      return now;
    };
    size_t name = 0;
    for (auto [at, length] : d.names)
      d.names.moveTo(name++, moved(at, length));
    for (auto& [at, length] : d.types)
      at = moved(at, length);
    d.text = KeptText(std::move(out));
    d.outline = true;
  }

  // Folding (Shared::foldInstances, Codegen/FoldInstances.cpp): takes the shape of each definition that has none, keys the
  // candidates bottom-up through their calls (from Shared::foldState: those that changed since the last fold), and sets
  // Shared::folded and foldedInto. Returns, per module, whether what folding changes in its texts changed since the last fold.
  std::vector<char> foldInstances(Shared& sh, unsigned threads);

  // --debug-info, folding: the name of a kept instance's code, which is its aliases' too (Shared::foldedInto), so that a
  // debugger stopped in it may be in any of them: its qualified name with each template argument list elided, its
  // parameters left out, and the mark `[folded]`, `std::invokeMember<...> [folded]`. A stack then names no instance where
  // it named the kept one's arguments and parameter types for a caller of another (Codegen/DebugInfo.cpp). (In brackets:
  // lldb takes a name's last parenthesized part for its parameters, and shows the arguments in its place.)
  std::string foldedDebugName(std::string_view irName);
  // A kept instance's definition text (Emitter::debugLines's) with its subprogram so named, and as a function of no class
  // with no parameter types (the type without parameters, !2): a member's class and its parameters' types would be the
  // kept instance's. Its variables keep their types, which are its aliases' layouts too. With linkageName (DWARF), that
  // name is its linkage name too: gdb shows a C++ function without one as its name and its parameters' types, the kept
  // instance's (`twice<...> [folded](Beta *)`), and one with a linkage name it cannot demangle as that name alone.
  std::string foldedDebugText(std::string_view text, std::string_view irName, bool linkageName);

  // --debug-info: a generated destructor's metadata at a line, after its definition (Emitter::generatedDestructorDebug),
  // and the text of one at another line, as that writes it there.
  std::string generatedDestructorMetadata(std::string_view name, size_t line, std::string_view file);
  std::string generatedDestructorAtLine(std::string_view text, size_t line);
}
