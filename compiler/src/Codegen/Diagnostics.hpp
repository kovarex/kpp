// struct Emitter's members: errors, failures and their places: the declarations, part of the
// struct's body, included in it in Codegen/Emitter.hpp; the definitions in Diagnostics.cpp
// (codegen.cpp split, stage 2, 2026-11-05, moved without a change).
    // --- diagnostics ---

    // Per file, where its lines start (linesOf): Shared's, which this emitter asked for, and the last one asked (a function's
    // positions are in its own file).
    std::unordered_map<const ParsedFile*, const LineStarts*> lineStarts;
    const ParsedFile* lastLinesFile = nullptr;
    const LineStarts* lastLines = nullptr;
    const LineStarts& linesOf(const ParsedFile* file);
    void forgetLines() // (an edit moved the edited files' lines)
    {
      lineStarts.clear();
      lastLinesFile = nullptr;
      lastLines = nullptr;
    }

    // shown: false for a failure that follows from an error the checker reported (fail): the
    // checker's error is the build's, and the function fails as it would with this one.
    void error(Node* at, const std::string& message, bool shown = true);
    void attributeError(bool shown); // whose the error just noted is, for a compile server's next build
    // What follows an error in an instantiation: a note for each step of the chain that asked for it
    // (currentChain), innermost first, at the line of the requester that asked (`path:line: note: in
    // instantiation of sum<int32>(const Vector<int32>&) requested here`), as C++ compilers give their
    // "required from here"; the first 8 and the last 4 of a longer chain. Each note on a line of its
    // own, every line after the first starting with a newline; empty outside an instantiation.
    std::string instantiationNotes(Node* at);

    // "file:line" of a node in a file ("file:line:column" with --diagnostic-columns when column),
    // "?" when unknown.
    std::string locationOf(Node* at, ParsedFile* file, bool column = false);

    // "file:line" of a node, written into the program itself (what --stub-missing's stub says): the
    // same in every build, whatever form its diagnostics take (--msvc-diagnostics, a compile server's
    // marked places, source.hpp).
    std::string programLocationOf(Node* at, ParsedFile* file);

    // The line a node starts on in its file (from 1), 0 when unknown.
    size_t lineOf(Node* at, ParsedFile* file);
    // The file whose tokens a node's index is into: a declaration's own (a callee's or a member's, which emitting another
    // file's function meets: `*it` of a library view whose operator's type is not known, said at the operator), else the
    // file being emitted, an expression's or a statement's. Until 2026-12-02 an error at another file's declaration was
    // said at whatever line of the emitted file that index fell on.
    ParsedFile* fileOf(Node* at);

    struct Unsupported
    {
    };
    std::string lastFailure; // the message of the last fail(), without its place (a failed layout or global repeats it at every use)
    bool lastFailureShown = true; // and whether it was shown (fail's shown)
    // and whether the failure itself asked to be shown, before what the function it failed in made of that (a checker
    // error in that function hides an unknown type's failure): what a remembered layout keeps, which each use judges
    // anew, as a failed global's or closure's use does, so that its lines do not depend on which function asked first
    bool lastFailureAsked = true;
    // The failure that failAndGoOn judged last, and what came out: each layout that holds one that failed fails too, with its message, at the
    // same node and for the same arguments, and is no new question. (followsUndeclared works out the type of the variable at the
    // node, which for `S<100>::T d;`, whose type names itself without an end, takes 0.1 s, in each of 1,024 layouts.)
    struct JudgedFailure
    {
      const Node* at = nullptr;
      const ParsedFile* file = nullptr;
      const Ty* classTy = nullptr;
      std::vector<std::pair<Decl*, const Ty*>> args;
      std::string message;
      bool shown = false;
    };
    JudgedFailure judged;
    // An error that abandons what is being emitted (the function, layout or global it is in).
    // shown: false when the failure follows from a checker error: a name or a type the checker
    // reported as not declared (followsUndeclared), which the build fails with already.
    [[noreturn]] void fail(Node* at, const std::string& message, bool shown = true);
    // A failure noted as fail's, after which the function is emitted on: what else it holds and names is checked too.
    void failAndGoOn(Node* at, const std::string& message, bool shown = true);
    // The errors recorded so far with the marks that they left (error), for takeErrorsBack: it forgets those recorded since, where
    // what failed is no part of what is being emitted (a member function's description for the debugger, a request's declaration,
    // a constant's value tried anew). Until 2026-12-25 several of these places took the message back and left the marks: the
    // function being emitted, or the last one before, counted as one with an error. A debug build for Windows had such a one in
    // every program that writes with std::println (std::IoStream has its base std::Ios twice, whose one offset the description of
    // its member functions asked for), so that a compile server wrote all code again once a mistake was corrected (spec
    // kpp/server_program_whose_two_errors_go_one_after_the_other_is_built).
    struct ErrorsSoFar
    {
      size_t errors = 0, hidden = 0, erroring = 0, erroringInstances = 0, shownInstances = 0, layoutErrors = 0, erroredGlobals = 0;
      bool unattributed = false;
    };
    ErrorsSoFar errorsSoFar() const
    {
      return {errors.size(), hiddenErrors, erroring.size(), erroringInstances.size(), shownInstances.size(), layoutErrors.size(), erroredGlobals.size(),
              unattributedErrors};
    }
    void takeErrorsBack(const ErrorsSoFar& before);
    // Whether node at is an expression that holds an error the checker reported: one at a token from
    // its first to its last (its subtree's), in the file being emitted. Only an expression (a call,
    // an argument, a conversion): a failure on a declaration (a local array whose length the checker
    // found no constant) is the code generator's own consequence, and stays shown.
    // tokensAfter: tokens past its last that are its own too (a member's name, after the `.`).
    bool holdsCheckerError(Node* at, uint32_t tokensAfter = 0);
    // Whether the text of a lambda's closure t (its captures' initializers, its body) holds an error the checker reported, in
    // the lambda's own file: a failure to lay out the closure follows from it, which function asks for the closure first
    // aside (holdsCheckerError reads the file of the function being emitted).
    bool lambdaHoldsCheckerError(const Ty* t);
    // A construct the code generator cannot translate yet.
    [[noreturn]] void unsupported(Node* at, const std::string& what, bool shown = true) { fail(at, "codegen does not support " + what + " yet", shown); }
    // Another number of arguments than the function called has parameters for: the checker counted otherwise (an expansion it
    // typed as one argument). Never passed on: the function would read the first of too many, and for one that is missing what
    // nobody passed.
    void checkArgumentCount(Node* at, size_t given, size_t taken, bool variadic)
    {
      if (given < taken || (given > taken && !variadic))
        unsupported(at, "a call with " + std::to_string(given) + (given == 1 ? " argument" : " arguments") + " of a function that takes " + std::to_string(taken));
    }
    // Whether t (through references and pointers) is an undeclared type's placeholder class the
    // checker reported where it is written: what fails on it follows from that error.
    bool followsUndeclared(const Ty* t);
    // Whether a failure at node at follows from a type name that the checker reported as not declared: message names a type made of
    // it (`std::Vector<?>`: its placeholder class is printed as `?`), or at is an expression that holds one of such a type.
    bool followsUndeclared(Node* at, const std::string& message);

