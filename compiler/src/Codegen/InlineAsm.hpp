// struct Emitter's members: GCC's asm statement: the declarations, part of the struct's body, included in it in
// Codegen/Emitter.hpp; the definitions in InlineAsm.cpp (2026-12-01).
    // GCC's asm statement (AsmStmt: `asm volatile("cpuid" : "=a"(a) : "a"(0))`), built as clang 19 builds it: one
    // call of LLVM's inline asm with clang's template, constraints and clobbers, its register outputs stored after it;
    // checked as clang checks it. What clang takes and this does not build yet is "codegen does not support ... yet".
    void asmStatement(AsmStmt* s);
