// struct Emitter's members: assignments, operator calls, arithmetic, comparison and call
// expressions: the declarations, part of the struct's body, included in it in Codegen/Emitter.hpp;
// the definitions in Operators.cpp (codegen.cpp split, stage 2, 2026-11-05, moved without a
// change).
    static bool isAssignment(P op);

    static P baseOp(P op);

    // Whether evaluating e may write what another operand of its expression reads: it calls (a
    // function, a class's operator or constructor), assigns, steps (++, --), or news, deletes or
    // throws. (A lambda's body runs when it is called, not here.)
    bool mayWrite(Expr* e);

    // Whether e designates a place no other operand's evaluation can move: a variable (a reference
    // one is bound once), `this`, or a data member of one of those reached by `.` or `this->`, an
    // element of an array among them at a constant index, or one's typed union's alternative
    // (`target[a] = a.type(input)`: built in place, as before).
    bool fixedPlace(Expr* e);
    bool fixedName(Expr* e);

    // Whether assignment b's operator function (chosen, else the one its node records) binds its right operand to a
    // reference without a conversion, which reads it in the function: a class's value, an array or a function (which
    // decay, reading nothing), or a reference parameter of the operand's own type or deduced from it
    // (`operator=(T&& value)`). A parameter by value, or a reference bound to a converted temporary, reads it where the
    // arguments are made.
    bool bindsRightOperand(BinaryExpr* b, FunctionDecl* chosen);

    // The type of the parameter that assignment b's operator function makes of the right operand: an object by value, one that a
    // conversion or a list gives, a reference's temporary. It is made with that operand, before the left one is evaluated
    // ([expr.ass] 1). Null where the parameter refers to the operand itself or takes its value (EvaluatedOperand), and where the
    // node records no function.
    const Ty* madeParameter(BinaryExpr* b);

    // design.md 24 (decisions are made once): with KPP_VERIFY_DECISIONS=1 in the environment, what
    // codegen chooses for an operator is compared with what the checker recorded on its node (call,
    // callee, calleeMember), and a difference is an error naming both. A node the checker left
    // Undecided or Rewritten is not compared. This is the cross-check before codegen reads the
    // recorded choice instead of choosing again.
    static bool verifyDecisions();
    static const char* operatorCallName(OperatorCall c);
    template<class E>
    void verifyOperatorCall(const E* e, OperatorCall call, FunctionDecl* f = nullptr, bool member = false)
    {
      if (!verifyDecisions() || e->call == OperatorCall::Undecided || e->call == OperatorCall::Rewritten)
        return;
      if (e->call == call && (call != OperatorCall::Function || (e->callee == f && e->calleeMember == member)))
        return;
      auto describe = [&](OperatorCall c, FunctionDecl* g, bool m)
      {
        if (c != OperatorCall::Function || !g)
          return std::string(operatorCallName(c));
        return (m ? "the member " : "the free ") + writtenName(g) + " (" + locationOf(g, g->file) + ")";
      };
      std::string where = currentFunctionName.empty() ? std::string() : " (in " + currentFunctionName + ")";
      error(const_cast<E*>(e), "decision check: codegen calls " + describe(call, f, member) + ", the checker chose " +
                                   describe(e->call, e->callee, e->calleeMember) + where);
    }

    // A range-for's begin and end as codegen chose them (members when members) against the checker's.
    void verifyRangeFunctions(RangeForStmt* f, bool members, FunctionDecl* begin, FunctionDecl* end, const Ty* range);

    // Whether name is the last part of member function f's name: `size`, `operator+=`, `operator bool`.
    bool memberNamed(FunctionDecl* f, const std::string& name);

    // Finds the best member with the given name (searching bases, nearest class wins) for the
    // argument types and the object's constness. Returns the class type it was found in.
    FunctionDecl* findMemberFunction(const Ty* classTy, const std::string& name, const std::vector<const Ty*>& argTypes, const Ty* objectTy, Node* at, const Ty** foundIn, bool templates = false);

    FunctionDecl* findOperator(const Ty* classTy, const std::string& name, size_t argCount, Node* at, const Ty** foundIn);

    // Calls an operator member on an object. The result of a reference-returning operator is
    // the referenced address (ty keeps the reference). sret: where a class result is built (the
    // variable `Chunk c = maker(5)` initialises), or empty for a temporary.
    // An object's value with the const the checker gave its expression (`this->byChunk` in a
    // const member function is const even where the field's own type is not), so that an
    // operator chosen on it is the one a const object calls (`T* operator[](int) const`).
    Value withCheckedConst(Value v, Expr* e);

    // Whether e names a const object: as the checker types it, or as its path makes it (a data
    // member of a const object is const unless mutable: `this->byChunk` in a const member
    // function, `p->field` with p a pointer to const).
    bool constObject(Expr* e, int depth = 0);

    Value operatorCall(Value object, const std::string& name, Span<Expr*> args, Node* at, bool required, const std::string& sret = "");

    // An expression naming a place code generation already has, for the length of this object.
    struct PlaceName
    {
      PlaceName(Emitter& emitter, const std::string& at, const Ty* t, uint32_t token);
      PlaceName(const PlaceName&) = delete;
      ~PlaceName();

      Emitter& e;
      VariableDecl variable{};
      NameExpr name{};
    };

    // An operand evaluated before the expression it is in, here where this object is made:
    // standIn stands for it there, as the place it designates, evaluating nothing again.
    struct EvaluatedOperand
    {
      // readValue: a scalar lvalue's value is read here too, into a place of its own that standIn names (the parameter it
      // initializes reads it, not a reference bound to it).
      EvaluatedOperand(Emitter& e, Expr* rhs, Node* at, bool readValue = false);

      PlaceName place;
      NamedCastExpr rvalueCast{};
      Expr* standIn = nullptr;

    private:
      static std::string placeOf(Emitter& e, Expr* rhs, Node* at, bool readValue);
      // Its type: a text's is its array, an lvalue, as any argument presents it.
      static const Ty* typeOf(Emitter& e, Expr* rhs);
      static bool isText(Emitter& e, Expr* rhs);
    };

    // The operator function the checker chose for e (design.md 24), when codegen calls the recorded
    // choice: a function, in a body whose nodes its own walk typed (choicesRecorded). Null: codegen
    // chooses itself (the built-in operator, a rewritten comparison, an undecided node).
    template<class E>
    FunctionDecl* recordedOperator(const E* e) const
    {
      return choicesRecorded && e->call == OperatorCall::Function ? e->callee : nullptr;
    }

    // Whether the checker chose the built-in operator for e, on what an object of a class converts to, in such a body: no
    // operator function takes the operands (one for lvalues given an rvalue, one that is not const given a const object).
    template<class E>
    bool recordedBuiltin(const E* e) const
    {
      return choicesRecorded && !verifyDecisions() && e->call == OperatorCall::Builtin;
    }

    // The free operator*(const G&) that `*g` calls: the one the checker chose, or for a node it left undecided (a
    // range-for's element, which no walk typed) the one found here. Null for a class's own operator*, its conversion to a
    // pointer and the built-in one.
    FunctionDecl* freeDereference(UnaryExpr* u);
    // The operator* or operator& that `*kind` or `&kind` of an enumeration's value calls, a free one or a kpp enum's own.
    FunctionDecl* enumerationOperator(UnaryExpr* u);

    // The class that declares member f, objectTy's own class or one of its bases (as instantiated for
    // objectTy): where a member the checker chose is called. Null when none does. The arguments' types and the object choose
    // between two bases that are instances of one class template (GlobalScope::memberInstance).
    const Ty* declaringClass(const Ty* objectTy, FunctionDecl* f, Node* at, const std::vector<const Ty*>& argTypes = {}, const Ty* object = nullptr);

    // Calls member operator f, declared in foundIn (the object's class or a base), on object.
    Value memberCall(Value object, FunctionDecl* f, const Ty* foundIn, Span<Expr*> args, Node* at, const std::string& sret = "");

    // An operator of SSE vectors, lane by lane as clang's GCC vectors (interop/sse_vector_operators_lane_by_lane): a float
    // vector's + - * / of two of its type, or of it and a scalar given to every lane (vectorLaneOf), and an integer vector's
    // & | ^ of two of its type; the result is of the vector's type. Anything else is an error: an integer vector's other
    // operators (integerVectorNotBuilt), a float vector's % & | ^ << >>, two vector types. Until 2026-11-30 the usual
    // arithmetic conversions made `v * 2.0f` a float, lane 0 times 2, given to every lane where a vector was wanted (2 2 2 2
    // for 2 4 6 8, a silent wrong answer), and two float vectors' + was an `add <4 x float>`, which clang refused.
    Value vectorArithmetic(P op, Value l, Value r, Node* at);
    // A scalar operand of a float vector's operator as a lane: converted to the lane's type where every value of its type is
    // one (a float to a double lane, an integer of no more bits than the lane's mantissa), any other only as a constant the
    // lane holds exactly (given, the operand's expression, folded); else an error, as clang's "implicit conversion would
    // cause truncation" (interop/sse_vector_and_a_scalar_it_would_truncate_is_error).
    Value vectorLaneOf(Value scalar, Expr* given, const Ty* vector, Node* at);
    // The value lane in every lane of vector (an insertelement and a shufflevector, as clang splats one).
    Value splatLane(Value lane, const Ty* vector, Node* at);
    // The error for an integer vector's operator other than & | ^ of two of its type and ~: kpp's __m128i and __m256i have
    // lanes of int32 (their brace lists', design.md "Smaller rules of C++"), clang's of int64, so `i + j`, `i << 1` or `i & 1`
    // would work on other lanes than clang's, and MSVC has no operators on them (interop/sse_integer_vector_arithmetic_is_error).
    [[noreturn]] void integerVectorNotBuilt(const std::string& spelling, const Ty* vector, const Ty* scalar, Node* at);

    Value arithmetic(P op, Value l, Value r, Node* at);

    Value compare(P op, Value l, Value r, Node* at);

    void emitBranch(const std::string& target);

    void startBlock(const std::string& name);

    // What follows is a function's body, its parameters stored: with --sanitize address a block of its own. LLVM's pass takes
    // each store of a parameter among those the entry block starts with for the parameter's own and moves it to the function's
    // start (findStoresToUninstrumentedArgAllocas), ahead of what the body gave the same slot before: clang's code stores a
    // parameter it loaded from its slot, kpp's the parameter itself.
    void startBody();

    // Call expression. sret: where to construct a class result (empty: a temporary).
    Value callValue(CallExpr* c, const std::string& sret);

    // A call through a function pointer, with the same calling convention as a declared kpp
    // function: the object first for a member function (thisArg), the caller's result slot for a
    // class result, classes by pointer (a copy the callee owns), references as addresses.
    Value callIndirect(const std::string& fnText, const Ty* ft, const std::string& thisArg, Span<Expr*> callArgs, const std::string& sret, Node* c);

    // va_start, va_end and va_copy on a C va_list (a char* on x64 Windows): the LLVM intrinsics.
    // They are not declared anywhere; a function defined with `...` uses them like C does.
    std::optional<Value> vaBuiltin(NameExpr* n, CallExpr* c);

