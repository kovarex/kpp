// SPDX-FileCopyrightText: 2025 Contributors to TPDE <https://tpde.org>
//
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
#pragma once

#include "tpde/AssemblerCoff.hpp"
#include "tpde/AssemblerElf.hpp"
#include "tpde/AssignmentPartRef.hpp"
#include "tpde/CompilerBase.hpp"
#include "tpde/FunctionWriter.hpp"
#include "tpde/base.hpp"
#include "tpde/x64/FunctionWriterX64.hpp"

#include <bit>

// Helper macros for assembling in the compiler
#if defined(ASM) || defined(ASMF) || defined(ASMNC) || defined(ASME)
  #error Got definition for ASM macros from somewhere else. Maybe you included compilers for multiple architectures?
#endif

// Use helper, parameters might call ASM themselves => evaluate text_cur_ptr
// after the arguments.
#define ASM_FULL(compiler, reserve, op, ...)                                   \
  ((compiler)->asm_helper(fe64_##op).encode(reserve, __VA_ARGS__))

#define ASM(op, ...) ASM_FULL(this, 16, op, 0 __VA_OPT__(, ) __VA_ARGS__)
#define ASMC(compiler, op, ...)                                                \
  ASM_FULL(compiler, 16, op, 0 __VA_OPT__(, ) __VA_ARGS__)
#define ASMF(op, flag, ...)                                                    \
  ASM_FULL(this, 16, op, flag __VA_OPT__(, ) __VA_ARGS__)
#define ASMNCF(op, flag, ...)                                                  \
  ASM_FULL(this, 0, op, flag __VA_OPT__(, ) __VA_ARGS__)
#define ASMNC(op, ...) ASM_FULL(this, 0, op, 0 __VA_OPT__(, ) __VA_ARGS__)

namespace tpde::x64 {

struct AsmReg : Reg {
  enum REG : u8 {
    AX = 0,
    CX,
    DX,
    BX,
    SP,
    BP,
    SI,
    DI,
    R8,
    R9,
    R10,
    R11,
    R12,
    R13,
    R14,
    R15,

    XMM0 = 32,
    XMM1,
    XMM2,
    XMM3,
    XMM4,
    XMM5,
    XMM6,
    XMM7,
    XMM8,
    XMM9,
    XMM10,
    XMM11,
    XMM12,
    XMM13,
    XMM14,
    XMM15,
    // TODO(ts): optional support for AVX registers with compiler flag
  };

  constexpr explicit AsmReg() : Reg((u8)0xFF) {}

  constexpr AsmReg(const REG id) : Reg((u8)id) {}

  constexpr AsmReg(const Reg base) : Reg(base) {}

  constexpr explicit AsmReg(const u64 id) : Reg(id) {
    assert(id <= R15 || (id >= XMM0 && id <= XMM15));
  }

  constexpr operator FeRegGP() const {
    assert(reg_id <= R15);
    return FeRegGP{reg_id};
  }

  operator FeRegGPLH() const {
    assert(reg_id <= R15);
    return FeRegGP{reg_id};
  }

  constexpr operator FeRegXMM() const {
    assert(reg_id >= XMM0 && reg_id <= XMM15);
    return FeRegXMM{static_cast<u8>(reg_id & 0x1F)};
  }
};

constexpr static u64
    create_bitmask(const std::initializer_list<AsmReg::REG> regs) {
  u64 set = 0;
  for (const auto reg : regs) {
    set |= 1ull << reg;
  }
  return set;
}

template <size_t N>
constexpr static u64 create_bitmask(const std::array<AsmReg, N> regs) {
  u64 set = 0;
  for (const auto reg : regs) {
    set |= 1ull << reg.id();
  }
  return set;
}

/// x86-64 System V calling convention.
class CCAssignerSysV : public CCAssigner {
public:
  static constexpr CCInfo Info{
      .allocatable_regs =
          0xFFFF'0000'FFFF & ~create_bitmask({AsmReg::BP, AsmReg::SP}),
      .callee_saved_regs = create_bitmask({
          AsmReg::BX,
          AsmReg::R12,
          AsmReg::R13,
          AsmReg::R14,
          AsmReg::R15,
      }),
      .arg_regs = create_bitmask({
          AsmReg::DI,
          AsmReg::SI,
          AsmReg::DX,
          AsmReg::CX,
          AsmReg::R8,
          AsmReg::R9,
          AsmReg::XMM0,
          AsmReg::XMM1,
          AsmReg::XMM2,
          AsmReg::XMM3,
          AsmReg::XMM4,
          AsmReg::XMM5,
          AsmReg::XMM6,
          AsmReg::XMM7,
      }),
      .red_zone_size = 128,
  };

private:
  u32 gp_cnt = 0, xmm_cnt = 0, stack = 0;
  // The next N assignments must go to the stack.
  unsigned must_assign_stack = 0;
  u32 ret_gp_cnt = 0, ret_xmm_cnt = 0;

public:
  CCAssignerSysV(bool vararg = false) : CCAssigner(Info) {
    this->vararg = vararg;
  }

  void reset() override {
    error = false;
    gp_cnt = xmm_cnt = stack = 0;
    must_assign_stack = 0;
    ret_gp_cnt = ret_xmm_cnt = 0;
  }

  void assign_arg(CCAssignment &arg) override {
    if (arg.byval) {
      stack = util::align_up(stack, arg.align < 8 ? 8 : arg.align);
      arg.stack_off = stack;
      stack += util::align_up(arg.size, 8);
      return;
    }

    if (arg.bank == RegBank{0}) {
      static constexpr std::array<AsmReg, 6> gp_arg_regs{
          AsmReg::DI,
          AsmReg::SI,
          AsmReg::DX,
          AsmReg::CX,
          AsmReg::R8,
          AsmReg::R9,
      };
      if (!must_assign_stack && gp_cnt + arg.consecutive < gp_arg_regs.size()) {
        arg.reg = gp_arg_regs[gp_cnt];
        gp_cnt += 1;
      } else {
        // Next N arguments must also be assigned to the stack
        // Increment by one, the value is immediately decremented below.
        must_assign_stack = arg.consecutive + 1;
        stack = util::align_up(stack, arg.align < 8 ? 8 : arg.align);
        arg.stack_off = stack;
        stack += 8;
      }
    } else if (arg.bank == RegBank{1}) {
      if (!must_assign_stack && xmm_cnt < 8) {
        arg.reg = Reg{AsmReg::XMM0 + xmm_cnt};
        xmm_cnt += 1;
      } else {
        // Next N arguments must also be assigned to the stack
        // Increment by one, the value is immediately decremented below.
        must_assign_stack = arg.consecutive + 1;
        u32 size = util::align_up(arg.size, 8);
        stack = util::align_up(stack, size);
        arg.stack_off = stack;
        stack += size;
      }
    } else {
      // Argument without valid register bank, pass on stack.
      stack = util::align_up(stack, arg.align < 8 ? 8 : arg.align);
      arg.stack_off = stack;
      stack += util::align_up(arg.size, 8);
    }

    if (must_assign_stack > 0) {
      must_assign_stack -= 1;
    }
  }

  u32 get_stack_size() override { return stack; }

  void assign_ret(CCAssignment &arg) override {
    assert(!arg.byval && !arg.sret);
    if (arg.bank == RegBank{0}) {
      if (ret_gp_cnt + arg.consecutive < 2) {
        arg.reg = Reg{ret_gp_cnt == 0 ? AsmReg::AX : AsmReg::DX};
        ret_gp_cnt += 1;
      } else {
        error = true;
      }
    } else if (arg.bank == RegBank{1}) {
      if (ret_xmm_cnt + arg.consecutive < 2) {
        arg.reg = Reg{ret_xmm_cnt == 0 ? AsmReg::XMM0 : AsmReg::XMM1};
        ret_xmm_cnt += 1;
      } else {
        error = true;
      }
    } else {
      error = true;
    }
  }
};

/// kpp: x86-64 Windows' calling convention (Win64), as LLVM 19's
/// CC_X86_Win64_C: an argument per position, the first four in rcx, rdx, r8
/// and r9 or in xmm0 to xmm3 by their bank, the others in 8-byte stack slots
/// after the 32 bytes of shadow space every call reserves (the parts of an
/// i128 one position each, split between registers and the stack too); a
/// vararg call's floating-point argument in the first four is in the integer
/// register of its position as well (vararg_shadow); values returned as
/// SysV's. What the convention passes by a pointer to a copy (byval, x86_fp80,
/// fp128, vectors) is an error, which leaves the function to LLVM. xmm6 to
/// xmm15 are callee-saved on Windows: none is allocated, so none is saved.
class CCAssignerWin64 : public CCAssigner {
public:
  static constexpr CCInfo Info{
      .allocatable_regs =
          0x003F'0000'FFFF & ~create_bitmask({AsmReg::BP, AsmReg::SP}),
      .callee_saved_regs = create_bitmask({
          AsmReg::BX,
          AsmReg::SI,
          AsmReg::DI,
          AsmReg::R12,
          AsmReg::R13,
          AsmReg::R14,
          AsmReg::R15,
      }),
      .arg_regs = create_bitmask({
          AsmReg::CX,
          AsmReg::DX,
          AsmReg::R8,
          AsmReg::R9,
          AsmReg::XMM0,
          AsmReg::XMM1,
          AsmReg::XMM2,
          AsmReg::XMM3,
      }),
      .red_zone_size = 0,
  };

  /// The shadow space a call reserves below its stack arguments.
  static constexpr u32 SHADOW_SPACE = 32;

private:
  u32 positions = 0;
  u32 ret_gp_cnt = 0, ret_xmm_cnt = 0;
  Reg shadow_xmm = Reg::make_invalid(), shadow_gp = Reg::make_invalid();

public:
  CCAssignerWin64(bool vararg = false) : CCAssigner(Info) {
    this->vararg = vararg;
  }

  void reset() override {
    error = false;
    positions = 0;
    ret_gp_cnt = ret_xmm_cnt = 0;
    shadow_xmm = shadow_gp = Reg::make_invalid();
  }

  void assign_arg(CCAssignment &arg) override {
    static constexpr std::array<AsmReg, 4> gp_arg_regs{
        AsmReg::CX, AsmReg::DX, AsmReg::R8, AsmReg::R9};
    bool fits = !arg.byval && arg.size <= 8 &&
                (arg.bank == RegBank{0} || arg.bank == RegBank{1});
    if (!fits) {
      // (a slot of the argument's size, so that the call's code stays valid
      // until the function is given up)
      error = true;
      arg.stack_off = stack_size_for(positions);
      positions += 1;
      return;
    }
    if (positions < gp_arg_regs.size()) {
      if (arg.bank == RegBank{0}) {
        arg.reg = gp_arg_regs[positions];
      } else {
        arg.reg = Reg{AsmReg::XMM0 + positions};
        if (vararg) {
          shadow_xmm = arg.reg;
          shadow_gp = gp_arg_regs[positions];
        }
      }
    } else {
      arg.stack_off = stack_size_for(positions);
    }
    positions += 1;
  }

  /// The bytes a call needs below its stack pointer: the shadow space and the
  /// arguments past the fourth.
  u32 get_stack_size() override { return stack_size_for(positions); }

  /// The positions the arguments so far take: those of a vararg function's
  /// fixed arguments, after which va_start finds the others.
  u32 get_positions() const { return positions; }

  /// The last argument's xmm register and the integer register a vararg call
  /// also passes it in, once (invalid where there is none).
  std::pair<Reg, Reg> take_vararg_shadow() {
    std::pair<Reg, Reg> res{shadow_xmm, shadow_gp};
    shadow_xmm = shadow_gp = Reg::make_invalid();
    return res;
  }

  void assign_ret(CCAssignment &arg) override {
    assert(!arg.byval && !arg.sret);
    if (arg.bank == RegBank{0}) {
      if (ret_gp_cnt + arg.consecutive < 2) {
        arg.reg = Reg{ret_gp_cnt == 0 ? AsmReg::AX : AsmReg::DX};
        ret_gp_cnt += 1;
      } else {
        error = true;
      }
    } else if (arg.bank == RegBank{1} && arg.size <= 8) {
      if (ret_xmm_cnt + arg.consecutive < 2) {
        arg.reg = Reg{ret_xmm_cnt == 0 ? AsmReg::XMM0 : AsmReg::XMM1};
        ret_xmm_cnt += 1;
      } else {
        error = true;
      }
    } else {
      error = true;
    }
  }

private:
  static u32 stack_size_for(u32 positions) {
    return SHADOW_SPACE + 8 * (positions > 4 ? positions - 4 : 0);
  }
};

/// kpp: whether a function's or a call's convention is Win64's.
inline bool is_win64(const CCInfo &info) {
  return &info == &CCAssignerWin64::Info;
}

struct PlatformConfig : CompilerConfigDefault {
  using Assembler = tpde::elf::AssemblerElfX64;
  using AsmReg = tpde::x64::AsmReg;
  using DefaultCCAssigner = CCAssignerSysV;
  using FunctionWriter = FunctionWriterX64;

  static constexpr RegBank GP_BANK{0};
  static constexpr RegBank FP_BANK{1};
  static constexpr bool FRAME_INDEXING_NEGATIVE = true;
  static constexpr u32 PLATFORM_POINTER_SIZE = 8;
  static constexpr u32 NUM_BANKS = 2;
};

/// Compiler mixin for targeting x86-64.
template <IRAdaptor Adaptor,
          typename Derived,
          template <typename, typename, typename> typename BaseTy =
              CompilerBase,
          typename Config = PlatformConfig>
struct CompilerX64 : BaseTy<Adaptor, Derived, Config> {
  using Base = BaseTy<Adaptor, Derived, Config>;

  using IRValueRef = typename Base::IRValueRef;
  using IRBlockRef = typename Base::IRBlockRef;
  using IRFuncRef = typename Base::IRFuncRef;

  using RawScratchReg = typename Base::RawScratchReg;
  using ScratchReg = typename Base::ScratchReg;
  using ValuePartRef = typename Base::ValuePartRef;
  using ValuePart = typename Base::ValuePart;
  using GenericValuePart = typename Base::GenericValuePart;

  using RegisterFile = typename Base::RegisterFile;

  using CallArg = typename Base::CallArg;

  using Base::derived;


  // TODO(ts): make this dependent on the number of callee-saved regs of the
  // current function or if there is a call in the function?
  static constexpr u32 NUM_FIXED_ASSIGNMENTS[PlatformConfig::NUM_BANKS] = {5,
                                                                           6};

  static constexpr u32 MaxStaticAllocaSize = 0x10000000;

  enum CPU_FEATURES : u32 {
    CPU_BASELINE = 0, // x86-64-v1
    CPU_CMPXCHG16B = (1 << 0),
    CPU_POPCNT = (1 << 1),
    CPU_SSE3 = (1 << 2),
    CPU_SSSE3 = (1 << 3),
    CPU_SSE4_1 = (1 << 4),
    CPU_SSE4_2 = (1 << 5),
    CPU_AVX = (1 << 6),
    CPU_AVX2 = (1 << 7),
    CPU_BMI1 = (1 << 8),
    CPU_BMI2 = (1 << 9),
    CPU_F16C = (1 << 10),
    CPU_FMA = (1 << 11),
    CPU_LZCNT = (1 << 12),
    CPU_MOVBE = (1 << 13),
    CPU_AVX512F = (1 << 14),
    CPU_AVX512BW = (1 << 15),
    CPU_AVX512CD = (1 << 16),
    CPU_AVX512DQ = (1 << 17),
    CPU_AVX512VL = (1 << 18),

    CPU_V2 = CPU_BASELINE | CPU_CMPXCHG16B | CPU_POPCNT | CPU_SSE3 | CPU_SSSE3 |
        CPU_SSE4_1 | CPU_SSE4_2,
    CPU_V3 = CPU_V2 | CPU_AVX | CPU_AVX2 | CPU_BMI1 | CPU_BMI2 | CPU_F16C |
        CPU_FMA | CPU_LZCNT | CPU_MOVBE,
    CPU_V4 = CPU_V3 | CPU_AVX512F | CPU_AVX512BW | CPU_AVX512CD | CPU_AVX512DQ |
        CPU_AVX512VL,
  };

  CPU_FEATURES cpu_feats = CPU_BASELINE;

  // When handling function arguments, we need to prevent argument registers
  // from being handed out as fixed registers
  //
  // Additionally, for now we prevent AX,DX,CX to be fixed to not run into
  // issues with instructions that need them as implicit arguments
  // also AX and DX can never be fixed if exception handling is used
  // since they are clobbered there
  u64 fixed_assignment_nonallocatable_mask =
      create_bitmask({AsmReg::AX, AsmReg::DX, AsmReg::CX});
  u32 func_start_off = 0u, func_prologue_alloc = 0u;
  /// For vararg functions only: number of scalar and xmm registers used.
  // TODO: this information should be obtained from the CCAssigner.
  u32 scalar_arg_count = 0xFFFF'FFFF, vec_arg_count = 0xFFFF'FFFF;
  u32 reg_save_frame_off = 0;
  u32 var_arg_stack_off = 0;
  util::SmallVector<u32, 8> func_ret_offs = {};
  /// For functions without dynamic allocas, the largest size used for arguments
  /// passed on the stack to callees. This size is added to the stack pointer
  /// subtraction/addition in prologue/epilogue to avoid stack pointer
  /// adjustments at call sites.
  u32 max_callee_stack_arg_size;

  /// Whether flags must be preserved when materializing constants etc.
  bool preserve_flags;

  /// Symbol for __tls_get_addr.
  SymRef sym_tls_get_addr;

  /// kpp: Win64: the function's stack probe, which touches each page of a
  /// frame of rax bytes below the stack pointer and moves nothing:
  /// MSVC's __chkstk, MinGW-w64's ___chkstk_ms (its compiler sets the name).
  const char *chkstk_name = "__chkstk";
  SymRef sym_chkstk;
  /// kpp: Win64: where the function's sret pointer is kept (rbp-relative; 0:
  /// none), which the function returns in rax.
  i32 win64_sret_off = 0;

  /// kpp: whether the objects written are COFF (Windows'), whose unwinding
  /// reads each function's .pdata and .xdata, not .eh_frame.
  static constexpr bool writes_coff =
      std::is_base_of_v<coff::AssemblerCoff, typename Config::Assembler>;

  /// kpp: COFF: the prologue finish_func wrote, `push rbp`, a push of each
  /// callee-saved register, `push rax` where their count is odd, `lea rbp,
  /// [rsp + frame_offset]` (`mov rbp, rsp` where it is 0) and the allocation:
  /// each step's end as an offset from the function's start, which its unwind
  /// codes name (win64_unwind_info).
  struct PrologueLayout {
    u8 push_rbp_end = 0;
    u8 num_pushes = 0;    ///< callee-saved registers pushed after rbp
    u8 push_regs[8] = {}; ///< (AsmReg ids, in the order pushed)
    u8 push_ends[8] = {};
    u8 pad_end = 0;       ///< push rax (8 bytes), 0: none
    u8 frame_offset = 0;  ///< rbp - rsp where rbp is set: a multiple of 16
    u8 set_rbp_end = 0;
    u32 alloc = 0;        ///< bytes rsp is lowered by after that (0: none)
    u8 alloc_end = 0;
    u8 size = 0;          ///< the prologue's bytes
  };

  /// kpp: COFF: the UNWIND_INFO of a prologue (no handler): rbp the frame
  /// register, so the unwinder takes rsp from it, wherever the body moved rsp
  /// (a dynamic alloca, a call's arguments after one), and pops the pushes
  /// from there.
  static void win64_unwind_info(const PrologueLayout &layout,
                                util::SmallVector<u8, 64> &out);

  /// \name kpp: COFF: the scope table of `__C_specific_handler`
  /// A function with a personality gets the handler in its UNWIND_INFO and,
  /// as its language data, a table of scope entries: a range of code (the
  /// calls of its invokes) and what the handler does for an exception raised
  /// in a call there, a filter to call and the catch's code to continue at
  /// (__except), or a funclet to call (__finally). The IR's layer gives each
  /// invoke its chain of actions (coff_add_chain), the innermost first, and
  /// sets coff_invoke_chain around the invoke's call; the calls are recorded
  /// as the body emits them, so that finish_func makes a range of each
  /// invoke's call (a range spans several invokes of one chain where no
  /// other call is between them) and writes the entries in code order.
  /// @{

  /// An action of a chain: a filter (a function: its symbol) and the label of
  /// the code an exception it accepts continues at (an __except entry); or,
  /// with no filter, the label of a cleanup funclet the handler calls while
  /// unwinding (a __finally entry: the funclet is its HandlerAddress, its
  /// JumpTarget 0).
  struct CoffScopeAction {
    SymRef filter;
    Label target;
  };
  util::SmallVector<CoffScopeAction, 16> coff_actions;
  /// Chains of actions: (first action, count), by chain number - 1.
  util::SmallVector<std::pair<u32, u32>, 8> coff_chains;

  /// A call the body made, or a boundary no range may cross or start at (a
  /// catch's target).
  struct CoffCall {
    u32 call_off; ///< where its call instruction starts (section offset)
    u32 ret_off;  ///< its return address (call_off for a boundary)
    u32 chain;    ///< 0: a call no invoke made; else its chain's number
    u32 tag;      ///< the IR layer's number of the invoke (0: none)
  };
  static constexpr u32 COFF_BOUNDARY = ~0u;
  util::SmallVector<CoffCall, 32> coff_calls;

  /// Set by the IR layer while it compiles an invoke's call: the invoke's
  /// chain number (0: no invoke) and its tag; a call made then is the
  /// invoke's: a nop goes before it where it would start at the previous
  /// call's return address or at a boundary (the range would hold them), and
  /// one after it, so that the byte at its return address is a nop of its
  /// own (never an epilogue's or a catch's first instruction; the range ends
  /// after it).
  u32 coff_invoke_chain = 0, coff_invoke_tag = 0;
  /// The calls made while coff_invoke_chain was set.
  u32 coff_invoke_calls = 0;

  /// An entry of the last function's scope table, as written: its range and
  /// its action (offsets are the section's, after the prologue's bytes are
  /// removed).
  struct CoffScopeEntry {
    u32 begin, end;
    SymRef filter;
    u32 target_off;
  };
  util::SmallVector<CoffScopeEntry, 32> coff_entries;

  /// Adds a chain of actions; returns its number.
  u32 coff_add_chain(std::span<const CoffScopeAction> actions) {
    coff_chains.emplace_back(coff_actions.size(), actions.size());
    coff_actions.append(actions.begin(), actions.end());
    return coff_chains.size();
  }

  /// Notes a call's instruction about to be written; returns its offset.
  u32 coff_before_call();
  /// Notes the call that started at call_off, just written.
  void coff_after_call(u32 call_off);
  /// Notes a boundary at the current offset (a catch's target).
  void coff_boundary() {
    u32 off = this->text_writer.offset();
    coff_calls.push_back(CoffCall{off, off, COFF_BOUNDARY, 0});
  }
  /// The scope table of the function's calls (finish_func): coff_entries,
  /// and its bytes and relocations for AssemblerCoff::add_unwind_info.
  void coff_scope_table(
      u32 skew,
      util::SmallVector<u8, 64> &data,
      util::SmallVector<coff::AssemblerCoff::HandlerDataReloc, 64> &relocs);
  /// @}

  /// \name kpp: COFF: cleanup funclets
  /// A cleanup (a cleanuppad's blocks) is a funclet: a function of its own
  /// that `__C_specific_handler` calls while an exception unwinds the frame,
  /// as `funclet(abnormal, establisher)`, laid out after the parent's code
  /// (Analyzer's funclet_region_begin). Its prologue `push rbp; sub rsp, N;
  /// lea rbp, [rdx + frame_offset]` makes rbp the parent's (the establisher is
  /// rbp - frame_offset, the parent's UNWIND_INFO's frame register less its
  /// offset), so that it reads the parent's values from their slots; N, the
  /// shadow space and the calls' stack arguments (16-aligned: rsp is 16-aligned
  /// after the push), is patched in finish_func; its cleanupret is `add rsp, N;
  /// pop rbp; ret`. The parent's epilogue goes before the first funclet, in a
  /// form that the frame's size, which funclets' slots grow, does not change:
  /// `lea rsp, [rbp - 8 x saved]; pop...; pop rbp; ret` (funclets save no
  /// callee-saved register: CompilerBase's begin_funclet). Each funclet gets
  /// its own RUNTIME_FUNCTION, without a handler; the parent's ends before
  /// the first funclet.
  /// @{

  /// The funclets' starts (section offsets), in layout order.
  util::SmallVector<u32, 8> coff_funclet_starts;
  /// Where each funclet's `sub rsp, N` and each cleanupret's `add rsp, N`
  /// hold N (an imm32 each).
  util::SmallVector<u32, 8> coff_funclet_size_offs;
  /// Where the parent's code ends (the first funclet's start; 0: no funclet).
  u32 coff_parent_end = 0;
  /// The parent's frame_offset (PrologueLayout's), which a funclet's prologue
  /// adds to the establisher.
  u32 coff_frame_offset = 0;

  /// A funclet's code begins (CompilerBase's begin_funclet): the first writes
  /// the parent's epilogue.
  void funclet_begin(u32 funclet);
  /// The prologue of the current funclet, its first code.
  void coff_funclet_prologue();
  /// A cleanupret: the current funclet's epilogue.
  void coff_funclet_epilogue();
  /// The parent's epilogue, which the body's returns jump to (finish_func's
  /// where the function has no funclet).
  void coff_parent_epilogue();
  /// @}

  /// Helper class for building call sequences.
  class CallBuilder : public Base::template CallBuilderBase<CallBuilder> {
    u32 stack_adjust_off = 0;

    void set_stack_used();

  public:
    /// Constructor.
    CallBuilder(Derived &compiler, CCAssigner &assigner)
        : Base::template CallBuilderBase<CallBuilder>(compiler, assigner) {}

    using Base::template CallBuilderBase<CallBuilder>::add_arg;
    /// kpp: an argument part, and Win64's copy of a vararg call's
    /// floating-point argument in its integer register.
    void add_arg(ValuePart &&vp, CCAssignment cca);

    void add_arg_byval(ValuePart &vp, CCAssignment &cca);
    void add_arg_stack(ValuePart &vp, CCAssignment &cca);
    void call_impl(std::variant<SymRef, ValuePart> &&target);
    void reset_stack();
  };

  // for now, always generate an object
  explicit CompilerX64(Adaptor *adaptor,
                       const CPU_FEATURES cpu_features = CPU_BASELINE)
      : Base{adaptor}, cpu_feats(cpu_features) {
    static_assert(std::is_base_of_v<CompilerX64, Derived>);
  }

  template <typename... Args>
  auto asm_helper(unsigned (*enc_fn)(u8 *, int, Args...)) {
    struct Helper {
      CompilerX64 *compiler;
      decltype(enc_fn) fn;
      void encode(unsigned reserve, int flags, Args... args) {
        if (reserve) {
          compiler->text_writer.ensure_space(reserve);
        }
        unsigned n = fn(compiler->text_writer.cur_ptr(), flags, args...);
        assert(n != 0);
        compiler->text_writer.cur_ptr() += n;
      }
    };
    return Helper{this, enc_fn};
  }

  void start_func(u32 func_idx);

  /// Begin prologue, prepare for assigning arguments.
  void prologue_begin(CCAssigner *cc_assigner);
  /// Assign argument part. Returns the stack offset if the value should be
  /// initialized as stack variable.
  std::optional<i32> prologue_assign_arg_part(ValuePart &&vp, CCAssignment cca);
  /// Finish prologue.
  void prologue_end(CCAssigner *cc_assigner);

  void finish_func(u32 func_idx);

  void reset();

  // helpers

  void gen_func_epilog();

  void set_preserve_flags(bool preserve) { preserve_flags = preserve; }
  bool may_clobber_flags() { return !preserve_flags; }

  void spill_reg(const AsmReg reg, const i32 frame_off, const u32 size);

  void load_from_stack(AsmReg dst,
                       i32 frame_off,
                       u32 size,
                       bool sign_extend = false);

  void load_address_of_stack_var(AsmReg dst, AssignmentPartRef ap);

  void mov(AsmReg dst, AsmReg src, u32 size);

  GenericValuePart val_spill_slot(AssignmentPartRef ap) {
    assert(ap.stack_valid() && !ap.variable_ref());
    return typename GenericValuePart::Expr(AsmReg::BP, ap.frame_off());
  }

  AsmReg gval_expr_as_reg(typename GenericValuePart::Expr &expr);

  /// Dynamic alloca of a fixed-size region.
  void alloca_fixed(u64 size, u32 align, ValuePart &res);

  /// Dynamic alloca of a dynamically-sized region (elem_size * count bytes).
  /// count must have a size of 64 bit.
  void alloca_dynamic(u64 elem_size,
                      ValuePart &&count,
                      u32 align,
                      ValuePart &res);

  /// Materialize constant into a register.
  void
      materialize_constant(const u64 *data, RegBank bank, u32 size, AsmReg dst);

  AsmReg select_fixed_assignment_reg(AssignmentPartRef, IRValueRef);

  /// Jump conditions.
  enum class Jump {
    jo = 0, ///< Jump if overflow (OF=1).
    jno,    ///< Jump if not overflow (OF=0).
    jb,     ///< Jump if below/if carry (CF=1).
    jae,    ///< Jump if above or equal/if not carry (CF=0).
    je,     ///< Jump if equal/if zero (ZF=1).
    jne,    ///< Jump if not equal/if not zero (ZF=0).
    jbe,    ///< Jump if below or equal (CF=1 or ZF=1).
    ja,     ///< Jump if above (CF=0 and ZF=0).
    js,     ///< Jump if sign (SF=1).
    jns,    ///< Jump if not sign (SF=0).
    jp,     ///< Jump if parity even (PF=1).
    jnp,    ///< Jump if parity odd (PF=0).
    jl,     ///< Jump if less (SF!=OF).
    jge,    ///< Jump if greater or equal (SF=OF).
    jle,    ///< Jump if less or equal (ZF=1 or SF!=OF).
    jg,     ///< Jump if greater (ZF=0 and SF=OF).
    jmp,    ///< Unconditional jump
  };

  Jump invert_jump(Jump jmp);
  Jump swap_jump(Jump jmp);

  FeCond jump_to_cond(Jump jmp);

  /// Generate jump instruction to target label.
  void generate_raw_jump(Jump jmp, Label target);

  /// Set dst to 1 if cc is true, otherwise set it to zero. If zext is false,
  /// only the lowest 8 bit are set. Flags are not clobbered.
  void generate_raw_set(Jump cc, AsmReg dst, bool zext = true);
  /// Set all bits of dst to 1 if cc is true, otherwise set it to zero
  void generate_raw_mask(Jump cc, AsmReg dst);
  /// Move src into dst if cc is true, otherwise do nothing
  void generate_raw_cmov(Jump cc, AsmReg dst, AsmReg src, bool is_64);

  /// Integer extension. src is not modified, might clobber flags.
  void generate_raw_intext(AsmReg dst, AsmReg src, bool sign, u32 from, u32 to);

  /// Bitfield insert. Needs a temporary register, src is not modified.
  void generate_raw_bfi(AsmReg dst, AsmReg src, u32 lsb, u32 width);
  /// Bitfield insert in zero. src is not modified, but src and dst must be
  /// different.
  void generate_raw_bfiz(AsmReg dst, AsmReg src, u32 lsb, u32 width);

  /// Generate a function call
  ///
  /// This will get the arguments into the correct registers according to the
  /// calling convention, clear non-callee-saved registers from the register
  /// file (make sure you do not have any fixed assignments left over) and
  /// fill the result registers (the u8 in the ScratchReg pair indicates the
  /// register bank)
  ///
  /// Targets can be a symbol (call to PLT with relocation), or an indirect
  /// call to a ValuePart. Result is an optional reference.
  void generate_call(std::variant<SymRef, ValuePart> &&target,
                     std::span<CallArg> arguments,
                     typename Base::ValueRef *result,
                     bool variable_args = false);

private:
  /// @internal Emit compare of cmp_reg with case_value.
  void switch_emit_cmp(AsmReg cmp_reg,
                       AsmReg tmp_reg,
                       u64 case_value,
                       bool width_is_32);

public:
  /// @internal Jump if cmp_reg equals case_value.
  void switch_emit_cmpeq(Label case_label,
                         AsmReg cmp_reg,
                         AsmReg tmp_reg,
                         u64 case_value,
                         bool width_is_32);
  /// @internal Emit bounds check and create jump table.
  FunctionWriterBase::JumpTable *switch_create_jump_table(Label default_label,
                                                          AsmReg cmp_reg,
                                                          AsmReg tmp_reg,
                                                          u64 low_bound,
                                                          u64 high_bound,
                                                          bool width_is_32);
  /// @internal Jump if cmp_reg is greater than case_value.
  void switch_emit_binary_step(Label case_label,
                               Label gt_label,
                               AsmReg cmp_reg,
                               AsmReg tmp_reg,
                               u64 case_value,
                               bool width_is_32);

  /// Generate code sequence to load address of sym into a register. This will
  /// generate a function call for dynamic TLS access models.
  ScratchReg tls_get_addr(SymRef sym, TLSModel model);

  /// kpp: Win64: the stack probe's call, rax holding the bytes to probe (the
  /// probe keeps every other register but r10 and r11, and the flags).
  void call_chkstk();

  bool has_cpu_feats(CPU_FEATURES feats) const {
    return ((cpu_feats & feats) == feats);
  }
};

template <IRAdaptor Adaptor,
          typename Derived,
          template <typename, typename, typename> class BaseTy,
          typename Config>
void CompilerX64<Adaptor, Derived, BaseTy, Config>::start_func(
    const u32 /*func_idx*/) {
  this->preserve_flags = false;
}

template <IRAdaptor Adaptor,
          typename Derived,
          template <typename, typename, typename> typename BaseTy,
          typename Config>
void CompilerX64<Adaptor, Derived, BaseTy, Config>::prologue_begin(
    CCAssigner *) {
  func_ret_offs.clear();
  func_start_off = this->text_writer.offset();
  scalar_arg_count = vec_arg_count = 0xFFFF'FFFF;
  win64_sret_off = 0; // kpp
  if constexpr (writes_coff) { // kpp
    coff_actions.clear();
    coff_chains.clear();
    coff_calls.clear();
    coff_entries.clear();
    coff_invoke_chain = coff_invoke_tag = coff_invoke_calls = 0;
    coff_funclet_starts.clear();
    coff_funclet_size_offs.clear();
    coff_parent_end = coff_frame_offset = 0;
  }
  const bool win64 = is_win64(*this->cc_info);

  auto csr = this->cc_info->callee_saved_regs;
  assert(!(csr & ~this->register_file.bank_regs(Config::GP_BANK)) &&
         "non-gp callee-saved registers not implemented");

  u32 csr_logp = std::popcount((csr >> AsmReg::AX) & 0xff);
  u32 csr_higp = std::popcount((csr >> AsmReg::R8) & 0xff);
  // R8 and higher need a REX prefix
  u32 reg_save_size = 1 * csr_logp + 2 * csr_higp;
  this->stack.frame_size = 8 * (csr_logp + csr_higp);
  max_callee_stack_arg_size = 0;

  // 11 bytes for push rbp/mov rbp, rsp/sub rsp (kpp: Win64's stack probe in
  // place of the sub, mov eax, imm32; call chkstk; sub rsp, rax: 6 more;
  // COFF's push rax and lea rbp, [rsp + disp8] in place of the mov: 3 more)
  func_prologue_alloc =
      reg_save_size + 11 + (win64 ? 6 : 0) + (writes_coff ? 3 : 0);
  this->text_writer.ensure_space(func_prologue_alloc);
  this->text_writer.cur_ptr() += func_prologue_alloc;

  // TODO(ts): support larger stack alignments?

  if (this->adaptor->cur_is_vararg() && win64) {
    // kpp: Win64: the four registers' arguments in their shadow space, above
    // the return address, where the stack's arguments follow them: va_start's
    // list is a pointer into it.
    this->stack.frame_used = true;
    ASM(MOV64mr, FE_MEM(FE_BP, 0, FE_NOREG, 16), FE_CX);
    ASM(MOV64mr, FE_MEM(FE_BP, 0, FE_NOREG, 24), FE_DX);
    ASM(MOV64mr, FE_MEM(FE_BP, 0, FE_NOREG, 32), FE_R8);
    ASM(MOV64mr, FE_MEM(FE_BP, 0, FE_NOREG, 40), FE_R9);
  } else if (this->adaptor->cur_is_vararg()) {
    this->stack.frame_used = true;
    this->stack.frame_size += 6 * 8 + 8 * 16;
    reg_save_frame_off = this->stack.frame_size;
    auto mem = FE_MEM(FE_BP, 0, FE_NOREG, -(i32)reg_save_frame_off);
    ASM(MOV64mr, mem, FE_DI);
    mem.off += 8;
    ASM(MOV64mr, mem, FE_SI);
    mem.off += 8;
    ASM(MOV64mr, mem, FE_DX);
    mem.off += 8;
    ASM(MOV64mr, mem, FE_CX);
    mem.off += 8;
    ASM(MOV64mr, mem, FE_R8);
    mem.off += 8;
    ASM(MOV64mr, mem, FE_R9);
    auto skip_fp = this->text_writer.label_create();
    ASM(TEST8rr, FE_AX, FE_AX);
    generate_raw_jump(Jump::je, skip_fp);
    mem.off += 8;
    ASM(SSE_MOVDQUmr, mem, FE_XMM0);
    mem.off += 16;
    ASM(SSE_MOVDQUmr, mem, FE_XMM1);
    mem.off += 16;
    ASM(SSE_MOVDQUmr, mem, FE_XMM2);
    mem.off += 16;
    ASM(SSE_MOVDQUmr, mem, FE_XMM3);
    mem.off += 16;
    ASM(SSE_MOVDQUmr, mem, FE_XMM4);
    mem.off += 16;
    ASM(SSE_MOVDQUmr, mem, FE_XMM5);
    mem.off += 16;
    ASM(SSE_MOVDQUmr, mem, FE_XMM6);
    mem.off += 16;
    ASM(SSE_MOVDQUmr, mem, FE_XMM7);
    this->label_place(skip_fp);
  }
}

template <IRAdaptor Adaptor,
          typename Derived,
          template <typename, typename, typename> typename BaseTy,
          typename Config>
std::optional<i32>
    CompilerX64<Adaptor, Derived, BaseTy, Config>::prologue_assign_arg_part(
        ValuePart &&vp, CCAssignment cca) {
  if (cca.sret && is_win64(*this->cc_info)) {
    // kpp: Win64 returns the sret pointer in rax: kept where the epilogue
    // reads it (gen_func_epilog).
    if (cca.reg.valid()) {
      win64_sret_off = this->allocate_stack_slot(8);
      ASM(MOV64mr, FE_MEM(FE_BP, 0, FE_NOREG, win64_sret_off), AsmReg{cca.reg});
    } else {
      this->stack.frame_used = true;
      win64_sret_off = 0x10 + cca.stack_off;
    }
  }
  if (cca.reg.valid()) [[likely]] {
    vp.set_value_reg(this, cca.reg);
    // Mark register as allocatable as soon as it is assigned. If the argument
    // is unused, the register will be freed immediately and can be used for
    // later stack arguments.
    this->register_file.allocatable |= u64{1} << cca.reg.id();
    return {};
  }

  if (vp.is_owned()) {
    // No need to handle unused arguments.
    return {};
  }

  this->stack.frame_used = true;
  i32 frame_off = 0x10 + cca.stack_off;
  if (cca.byval) {
    return frame_off; // Return byval frame_off.
  } else if (vp.assignment().assignment()->part_count == 1 &&
             !vp.assignment().register_valid()) {
    // For single-part values, the in-memory layout is equal to our
    // layout in the spill slot. Reuse argument area as spill slot.
    // However, don't do this for fixed assignments (indicated by
    // register_valid()).
    // TODO: consider doing this for two-part values when possible.
    vp.assignment().set_stack_valid();
    vp.assignment().assignment()->frame_off = frame_off;
  } else {
    AsmReg dst = vp.alloc_reg(this);
    this->load_from_stack(dst, frame_off, cca.size);
  }
  return {};
}

template <IRAdaptor Adaptor,
          typename Derived,
          template <typename, typename, typename> typename BaseTy,
          typename Config>
void CompilerX64<Adaptor, Derived, BaseTy, Config>::prologue_end(
    CCAssigner *cc_assigner) {
  if (this->adaptor->cur_is_vararg() && is_win64(*this->cc_info)) {
    // kpp: the first argument past the fixed ones, in the shadow space or
    // after it: 8 bytes per position from rbp+16.
    auto *win64 = static_cast<CCAssignerWin64 *>(cc_assigner);
    this->var_arg_stack_off = 0x10 + 8 * win64->get_positions();
  } else if (this->adaptor->cur_is_vararg()) [[unlikely]] {
    // TODO: get this from CCAssigner?
    auto arg_regs = this->register_file.allocatable & this->cc_info->arg_regs;
    u64 gp_regs = arg_regs & this->register_file.bank_regs(Config::GP_BANK);
    u64 xmm_regs = arg_regs & this->register_file.bank_regs(Config::FP_BANK);
    this->scalar_arg_count = std::popcount(gp_regs);
    this->vec_arg_count = std::popcount(xmm_regs);
    this->var_arg_stack_off = 0x10 + cc_assigner->get_stack_size();
  }
}

template <IRAdaptor Adaptor,
          typename Derived,
          template <typename, typename, typename> typename BaseTy,
          typename Config>
void CompilerX64<Adaptor, Derived, BaseTy, Config>::finish_func(u32 func_idx) {
  auto csr = this->cc_info->callee_saved_regs;
  u64 saved_regs = this->register_file.clobbered & csr;

  bool needs_stack_frame = this->stack.frame_used ||
                           this->stack.generated_call ||
                           this->stack.has_dynamic_alloca || saved_regs != 0;

  u32 prologue_size = 0;
  u32 num_saved_regs = 0;
  u32 rsp_adjustment = 0;
  u32 eh_prologue_adjust = 0;
  const bool win64 = is_win64(*this->cc_info); // kpp
  PrologueLayout layout;                       // kpp
  u32 chkstk_call_off = 0;                     // kpp: (0: no probe)

  // NB: code alignment factor 1, data alignment factor -8.
  // (kpp: COFF: .eh_frame is not written, and its personality's pointer, a
  // global of its own, would be: the handler goes to .xdata)
  if constexpr (writes_coff) {
    this->text_writer.eh_begin_fde(SymRef());
  } else {
    this->text_writer.eh_begin_fde(this->get_personality_sym());
  }

  if constexpr (writes_coff) {
    if (needs_stack_frame) {
      // kpp: COFF: Windows' unwinder, once rbp is set, takes rsp from it and
      // then undoes the steps before, so every push comes before it: push rbp,
      // the callee-saved registers, push rax where they leave rsp 8 bytes off
      // 16, then rbp at what rsp was after push rbp (where the body's frame
      // offsets count from), then the allocation. (The stack holds what it
      // holds after the ELF prologue below.)
      auto *prologue_ptr = this->text_writer.begin_ptr() + func_start_off;
      auto *write_ptr = prologue_ptr;
      write_ptr += fe64_PUSHr(write_ptr, 0, FE_BP);
      layout.push_rbp_end = write_ptr - prologue_ptr;
      for (auto reg : util::BitSetIterator{saved_regs}) {
        assert(reg <= AsmReg::R15);
        write_ptr +=
            fe64_PUSHr(write_ptr, 0, AsmReg{static_cast<AsmReg::REG>(reg)});
        layout.push_regs[num_saved_regs] = reg;
        layout.push_ends[num_saved_regs] = write_ptr - prologue_ptr;
        ++num_saved_regs;
      }
      layout.num_pushes = num_saved_regs;
      assert(
          (!this->stack.has_dynamic_alloca || max_callee_stack_arg_size == 0) &&
          "stack with dynamic alloca must adjust stack pointer at call sites");
      u32 final_frame_size = util::align_up(
          this->stack.frame_size + max_callee_stack_arg_size, 16);
      rsp_adjustment = final_frame_size - num_saved_regs * 8;
      u32 pad = num_saved_regs % 2 ? 8 : 0;
      assert(rsp_adjustment >= pad);
      if (pad != 0) {
        write_ptr += fe64_PUSHr(write_ptr, 0, FE_AX);
        layout.pad_end = write_ptr - prologue_ptr;
      }
      layout.frame_offset = num_saved_regs * 8 + pad;
      // (the funclets' prologues add it: the parent's registers are those it
      // had when the funclets began, CompilerBase's rule (c))
      assert(coff_parent_end == 0 || layout.frame_offset == coff_frame_offset);
      if (layout.frame_offset == 0) {
        write_ptr += fe64_MOV64rr(write_ptr, 0, FE_BP, FE_SP);
      } else {
        auto at = FE_MEM(FE_SP, 0, FE_NOREG, layout.frame_offset);
        write_ptr += fe64_LEA64rm(write_ptr, 0, FE_BP, at);
      }
      layout.set_rbp_end = write_ptr - prologue_ptr;
      bool needs_rsp_adjustment = pad != 0 || this->stack.generated_call ||
                                  this->stack.has_dynamic_alloca ||
                                  rsp_adjustment > this->cc_info->red_zone_size;
      if (!needs_rsp_adjustment) {
        rsp_adjustment = 0;
      }
      u32 alloc = rsp_adjustment - pad;
      if (win64 && alloc >= 4096) {
        // Win64: a frame of a page or more is probed first, page by page (the
        // guard page below the stack grows it), as LLVM does.
        write_ptr += fe64_MOV32ri(write_ptr, 0, FE_AX, alloc);
        chkstk_call_off = write_ptr - prologue_ptr;
        write_ptr += fe64_CALL(write_ptr, 0, write_ptr + 5);
        write_ptr += fe64_SUB64rr(write_ptr, 0, FE_SP, FE_AX);
      } else if (alloc != 0) {
        write_ptr += fe64_SUB64ri(write_ptr, 0, FE_SP, alloc);
      }
      layout.alloc = alloc;
      layout.alloc_end = write_ptr - prologue_ptr;
      prologue_size = write_ptr - prologue_ptr;
      layout.size = prologue_size;
      assert(prologue_size <= func_prologue_alloc);
    }
  } else if (needs_stack_frame) {
    if (!func_ret_offs.empty()) {
      this->text_writer.eh_write_inst(dwarf::DW_CFA_remember_state);
    }
    // push rbp
    this->text_writer.eh_write_inst(dwarf::DW_CFA_advance_loc, 1);
    this->text_writer.eh_write_inst(dwarf::DW_CFA_def_cfa_offset, 16);
    this->text_writer.eh_write_inst(
        dwarf::DW_CFA_offset, dwarf::x64::DW_reg_rbp, 2);
    // mov rbp, rsp
    this->text_writer.eh_write_inst(dwarf::DW_CFA_advance_loc, 3);
    this->text_writer.eh_write_inst(dwarf::DW_CFA_def_cfa_register,
                                    dwarf::x64::DW_reg_rbp);

    // Patched below
    auto fde_prologue_adv_off = this->text_writer.eh_writer.size();
    if (saved_regs != 0) {
      this->text_writer.eh_write_inst(dwarf::DW_CFA_advance_loc, 0);
    }

    auto *write_ptr = this->text_writer.begin_ptr() + func_start_off;
    write_ptr += fe64_PUSHr(write_ptr, 0, FE_BP);
    write_ptr += fe64_MOV64rr(write_ptr, 0, FE_BP, FE_SP);
    for (auto reg : util::BitSetIterator{saved_regs}) {
      assert(reg <= AsmReg::R15);
      write_ptr +=
          fe64_PUSHr(write_ptr, 0, AsmReg{static_cast<AsmReg::REG>(reg)});
      ++num_saved_regs;

      // DWARF register ordering is subtly different from the encoding:
      // x86 is:   ax, cx, dx, bx, sp, bp, si, di, r8, ...
      // DWARF is: ax, dx, cx, bx, si, di, bp, sp, r8, ...
      static const u8 gpreg_to_dwarf[] = {
          dwarf::x64::DW_reg_rax,
          dwarf::x64::DW_reg_rcx,
          dwarf::x64::DW_reg_rdx,
          dwarf::x64::DW_reg_rbx,
          dwarf::x64::DW_reg_rsp,
          dwarf::x64::DW_reg_rbp,
          dwarf::x64::DW_reg_rsi,
          dwarf::x64::DW_reg_rdi,
          dwarf::x64::DW_reg_r8,
          dwarf::x64::DW_reg_r9,
          dwarf::x64::DW_reg_r10,
          dwarf::x64::DW_reg_r11,
          dwarf::x64::DW_reg_r12,
          dwarf::x64::DW_reg_r13,
          dwarf::x64::DW_reg_r14,
          dwarf::x64::DW_reg_r15,
      };
      u8 dwarf_reg = gpreg_to_dwarf[reg];
      auto cfa_off = num_saved_regs + 2;
      this->text_writer.eh_write_inst(dwarf::DW_CFA_offset, dwarf_reg, cfa_off);
    }

    assert(
        (!this->stack.has_dynamic_alloca || max_callee_stack_arg_size == 0) &&
        "stack with dynamic alloca must adjust stack pointer at call sites");
    // The frame_size contains the reserved frame size so we need to subtract
    // the stack space we used for the saved registers
    u32 final_frame_size =
        util::align_up(this->stack.frame_size + max_callee_stack_arg_size, 16);
    rsp_adjustment = final_frame_size - num_saved_regs * 8;
    bool needs_rsp_adjustment = this->stack.generated_call ||
                                this->stack.has_dynamic_alloca ||
                                rsp_adjustment > this->cc_info->red_zone_size;

    if (needs_rsp_adjustment) {
      write_ptr += fe64_SUB64ri(write_ptr, 0, FE_SP, rsp_adjustment);
    } else {
      rsp_adjustment = 0;
    }

    prologue_size =
        write_ptr - (this->text_writer.begin_ptr() + func_start_off);
    assert(prologue_size <= func_prologue_alloc);
    if (saved_regs != 0) {
      assert(prologue_size < 0x44 && "cannot encode too large prologue in CFI");
      this->text_writer.eh_writer.data()[fde_prologue_adv_off] =
          dwarf::DW_CFA_advance_loc | (prologue_size - 4);
    } else {
      // Some part of the prologue is moved to the advance_loc to the epilogue.
      eh_prologue_adjust = prologue_size - 4;
    }
  }

  if (!func_ret_offs.empty()) {
    u8 *text_data = this->text_writer.begin_ptr();
    if (func_ret_offs.back() == this->text_writer.offset() - 5) {
      this->text_writer.cur_ptr() -= 5;
      func_ret_offs.pop_back();
    }
    for (auto ret_off : func_ret_offs) {
      fe64_JMP(text_data + ret_off, FE_JMPL, this->text_writer.cur_ptr());
    }
    derived()->debug_epilogue(this->text_writer.offset()); // kpp

    // Epilogue mirrors prologue (POP has the same size, ADD/LEA/MOV is not
    // larger than SUB), but RET is 2B shorter than MOV RSP,RBP. However,
    // prologue_size might be zero; for simplicity, over-allocate a few bytes.
    this->text_writer.ensure_space(prologue_size + 1);
    if (needs_stack_frame) {
      if (this->stack.has_dynamic_alloca) {
        if (num_saved_regs == 0) {
          ASMNC(MOV64rr, FE_SP, FE_BP);
        } else {
          i32 reg_save_size = num_saved_regs * 8;
          ASMNC(LEA64rm, FE_SP, FE_MEM(FE_BP, 0, FE_NOREG, -reg_save_size));
        }
      } else if (rsp_adjustment != 0) {
        ASMNC(ADD64ri, FE_SP, rsp_adjustment);
      }
      // TODO: if the calling convention doesn't guarantee a red zone, we must
      // emit a CFA_restore for every single pop instruction.
      // (kpp: Windows' unwinding reads .pdata and .xdata, which describe the
      // prologue alone, and finds an epilogue by its code: COFF writes no
      // .eh_frame)
      assert((writes_coff ||
              this->cc_info->red_zone_size >= num_saved_regs * 8) &&
             "unwind info incorrect for calling conv without red zone");
      for (auto reg : util::BitSetIterator<true>{saved_regs}) {
        ASMNC(POPr, AsmReg(reg));
      }
      ASMNC(POPr, FE_BP);

      if constexpr (!writes_coff) {
        u32 body_start = func_start_off + func_prologue_alloc;
        this->text_writer.eh_advance(this->text_writer.offset() - body_start +
                                     eh_prologue_adjust);
        this->text_writer.eh_write_inst(dwarf::DW_CFA_restore_state);
      }
    }
    ASMNC(RET);
  }

  // Do sym_def at the very end; we shorten the function here again, so only at
  // this point we know the actual size of the function.
  // TODO(ts): honor cur_needs_unwind_info
  this->text_writer.remove_prologue_bytes(func_start_off + prologue_size,
                                          func_prologue_alloc - prologue_size);
  if (chkstk_call_off != 0) { // kpp
    if (!sym_chkstk.valid()) [[unlikely]] {
      sym_chkstk = this->assembler.sym_add_undef(chkstk_name,
                                                 Assembler::SymBinding::GLOBAL);
    }
    this->text_writer.reloc_prologue(sym_chkstk,
                                     Config::Assembler::R_X64_CALL,
                                     func_start_off + chkstk_call_off + 1,
                                     -4);
  }
  auto func_size = this->text_writer.offset() - func_start_off;
  auto func_sym = this->func_syms[func_idx];
  auto func_sec = this->text_writer.get_sec_ref();
  this->assembler.sym_def(func_sym, func_sec, func_start_off, func_size);
  this->text_writer.eh_end_fde();
  this->text_writer.except_encode_func();
  if (needs_stack_frame) { // kpp: (rbp's push counts as a saved register)
    derived()->debug_frame(DebugFrame{
        .prologue_size = prologue_size,
        .has_frame = true,
        .frame_size = 8 + num_saved_regs * 8 + rsp_adjustment,
        .saved_size = 8 + num_saved_regs * 8,
        .dynamic_alloca = this->stack.has_dynamic_alloca});
  } else {
    derived()->debug_frame(DebugFrame{});
  }
  derived()->debug_function_done(func_idx, func_sec, func_start_off, func_size,
                                 func_prologue_alloc - prologue_size); // kpp
  if constexpr (writes_coff) {
    // kpp: a function without a frame (a leaf that moves no rsp) needs none:
    // the unwinder takes its return address from rsp.
    const u32 skew = func_prologue_alloc - prologue_size;
    util::SmallVector<u8, 64> table;
    util::SmallVector<coff::AssemblerCoff::HandlerDataReloc, 64> table_relocs;
    coff_scope_table(skew, table, table_relocs);
    // (the parent's code: the whole function where there is no funclet)
    u32 parent_end = func_start_off + func_size;
    if (coff_parent_end != 0) {
      parent_end = coff_parent_end -= skew;
    }
    if (needs_stack_frame) {
      util::SmallVector<u8, 64> unwind_info;
      win64_unwind_info(layout, unwind_info);
      if (coff_entries.empty()) {
        this->assembler.add_unwind_info(
            func_sec, func_start_off, parent_end, unwind_info);
      } else {
        // (the handler is called both to find a filter that takes an
        // exception and while unwinding, to call the __finally funclets, as
        // LLVM's `.seh_handler __C_specific_handler, @unwind, @except`)
        unwind_info[0] |= (coff::UNW_FLAG_EHANDLER | coff::UNW_FLAG_UHANDLER)
                          << 3;
        this->assembler.add_unwind_info(func_sec,
                                        func_start_off,
                                        parent_end,
                                        unwind_info,
                                        derived()->cur_personality_func(),
                                        table,
                                        table_relocs);
      }
    } else {
      // (an invoke is a call, which makes a frame)
      assert(coff_entries.empty());
    }
    if (coff_parent_end != 0) {
      assert(needs_stack_frame && func_ret_offs.empty());
      // (each funclet's frame: its calls' shadow space and stack arguments,
      // the function's largest, 16-aligned as rsp is after its push rbp)
      u32 alloc =
          util::align_up(std::max(max_callee_stack_arg_size, u32(32)), 16);
      u8 *text_data = this->text_writer.begin_ptr();
      for (u32 &off : coff_funclet_size_offs) {
        off -= skew;
        std::memcpy(text_data + off, &alloc, sizeof(u32));
      }
      for (u32 &start : coff_funclet_starts) {
        start -= skew;
      }
      // (UNWIND_INFO of `push rbp` (1 byte) and `sub rsp, imm32` (7 more),
      // which `lea rbp, [rdx + disp8]` (4 more) follows: no frame register,
      // rbp the parent's only to the funclet's code)
      util::SmallVector<u8, 64> info;
      info.push_back(coff::UNWIND_INFO_VERSION | coff::UNW_FLAG_NHANDLER << 3);
      info.push_back(12);
      if (alloc <= 128) {
        info.push_back(2);
        info.push_back(0);
        info.push_back(8);
        info.push_back(u8(coff::UWOP_ALLOC_SMALL | (alloc / 8 - 1) << 4));
      } else {
        assert(alloc <= 512 * 1024 - 8);
        info.push_back(3);
        info.push_back(0);
        info.push_back(8);
        info.push_back(u8(coff::UWOP_ALLOC_LARGE));
        info.push_back(u8(alloc / 8));
        info.push_back(u8(alloc / 8 >> 8));
      }
      info.push_back(1);
      info.push_back(u8(coff::UWOP_PUSH_NONVOL | AsmReg::BP << 4));
      while (info.size() % 4 != 0) {
        info.push_back(0); // (the slots are an even count)
      }
      for (u32 i = 0; i < coff_funclet_starts.size(); ++i) {
        u32 end = i + 1 < coff_funclet_starts.size()
                      ? coff_funclet_starts[i + 1]
                      : func_start_off + func_size;
        this->assembler.add_unwind_info(
            func_sec, coff_funclet_starts[i], end, info);
      }
    }
  }
}

template <IRAdaptor Adaptor,
          typename Derived,
          template <typename, typename, typename> typename BaseTy,
          typename Config>
u32 CompilerX64<Adaptor, Derived, BaseTy, Config>::coff_before_call() {
  // kpp
  this->text_writer.ensure_space(16);
  if (coff_invoke_chain != 0) {
    // (an invoke's range starts at its call: not at the return address of
    // the call before it, nor at a catch's target)
    if (!coff_calls.empty() &&
        coff_calls.back().ret_off == this->text_writer.offset()) {
      *this->text_writer.cur_ptr()++ = 0x90;
    }
  }
  return this->text_writer.offset();
}

template <IRAdaptor Adaptor,
          typename Derived,
          template <typename, typename, typename> typename BaseTy,
          typename Config>
void CompilerX64<Adaptor, Derived, BaseTy, Config>::coff_after_call(
    u32 call_off) {
  // kpp
  u32 ret_off = this->text_writer.offset();
  coff_calls.push_back(
      CoffCall{call_off, ret_off, coff_invoke_chain, coff_invoke_tag});
  if (coff_invoke_chain != 0) {
    ++coff_invoke_calls;
    this->text_writer.ensure_space(1);
    *this->text_writer.cur_ptr()++ = 0x90;
  }
}

template <IRAdaptor Adaptor,
          typename Derived,
          template <typename, typename, typename> typename BaseTy,
          typename Config>
void CompilerX64<Adaptor, Derived, BaseTy, Config>::funclet_begin(
    u32 funclet) {
  // kpp
  if constexpr (writes_coff) {
    if (funclet == 1) {
      coff_parent_epilogue();
      coff_parent_end = this->text_writer.offset();
      // (the prologue finish_func writes: rule (c) keeps the registers it
      // saves those the parent clobbered)
      u32 saved = std::popcount(this->register_file.clobbered &
                                this->cc_info->callee_saved_regs);
      coff_frame_offset = util::align_up(saved * 8, 16);
    }
    assert(funclet == coff_funclet_starts.size() + 1);
    coff_funclet_starts.push_back(this->text_writer.offset());
  } else {
    TPDE_FATAL("funclets are COFF's");
  }
}

template <IRAdaptor Adaptor,
          typename Derived,
          template <typename, typename, typename> typename BaseTy,
          typename Config>
void CompilerX64<Adaptor, Derived, BaseTy, Config>::coff_funclet_prologue() {
  // kpp: `push rbp; sub rsp, imm32; lea rbp, [rdx + disp8]`, its size and N
  // fixed (finish_func's UNWIND_INFO and patch)
  assert(coff_frame_offset < 128);
  const u8 prologue[] = {
      0x55,                   // push rbp
      0x48, 0x81, 0xEC, 0, 0, 0, 0, // sub rsp, imm32
      0x48, 0x8D, 0x6A, u8(coff_frame_offset), // lea rbp, [rdx + disp8]
  };
  static_assert(sizeof(prologue) == 12);
  this->text_writer.ensure_space(sizeof(prologue));
  coff_funclet_size_offs.push_back(this->text_writer.offset() + 4);
  std::memcpy(this->text_writer.cur_ptr(), prologue, sizeof(prologue));
  this->text_writer.cur_ptr() += sizeof(prologue);
}

template <IRAdaptor Adaptor,
          typename Derived,
          template <typename, typename, typename> typename BaseTy,
          typename Config>
void CompilerX64<Adaptor, Derived, BaseTy, Config>::coff_funclet_epilogue() {
  // kpp: `add rsp, imm32; pop rbp; ret` (N patched by finish_func)
  const u8 epilogue[] = {
      0x48, 0x81, 0xC4, 0, 0, 0, 0, // add rsp, imm32
      0x5D,                         // pop rbp
      0xC3,                         // ret
  };
  this->text_writer.ensure_space(sizeof(epilogue));
  coff_funclet_size_offs.push_back(this->text_writer.offset() + 3);
  std::memcpy(this->text_writer.cur_ptr(), epilogue, sizeof(epilogue));
  this->text_writer.cur_ptr() += sizeof(epilogue);
}

template <IRAdaptor Adaptor,
          typename Derived,
          template <typename, typename, typename> typename BaseTy,
          typename Config>
void CompilerX64<Adaptor, Derived, BaseTy, Config>::coff_parent_epilogue() {
  // kpp: the body's returns jump here (the last one, just before, falls
  // through); rsp from rbp, as the frame's size is not known yet: `lea rsp,
  // [rbp - 8 x saved]` (rbp's disp8 0 where none is saved: Windows' unwinder
  // knows an epilogue by `add rsp` or `lea rsp`, not by `mov rsp, rbp`).
  if (func_ret_offs.empty()) {
    return;
  }
  u8 *text_data = this->text_writer.begin_ptr();
  if (func_ret_offs.back() == this->text_writer.offset() - 5) {
    this->text_writer.cur_ptr() -= 5;
    func_ret_offs.pop_back();
  }
  for (auto ret_off : func_ret_offs) {
    fe64_JMP(text_data + ret_off, FE_JMPL, this->text_writer.cur_ptr());
  }
  func_ret_offs.clear();
  derived()->debug_epilogue(this->text_writer.offset());
  auto saved = this->register_file.clobbered & this->cc_info->callee_saved_regs;
  this->text_writer.ensure_space(32);
  i32 reg_save_size = std::popcount(saved) * 8;
  ASMNC(LEA64rm, FE_SP, FE_MEM(FE_BP, 0, FE_NOREG, -reg_save_size));
  for (auto reg : util::BitSetIterator<true>{saved}) {
    ASMNC(POPr, AsmReg(reg));
  }
  ASMNC(POPr, FE_BP);
  ASMNC(RET);
}

template <IRAdaptor Adaptor,
          typename Derived,
          template <typename, typename, typename> typename BaseTy,
          typename Config>
void CompilerX64<Adaptor, Derived, BaseTy, Config>::coff_scope_table(
    u32 skew,
    util::SmallVector<u8, 64> &data,
    util::SmallVector<coff::AssemblerCoff::HandlerDataReloc, 64> &relocs) {
  // kpp: the offsets of the body move down by skew, the prologue's bytes
  // finish_func removed (labels follow it by themselves).
  for (CoffCall &call : coff_calls) {
    call.call_off -= skew;
    call.ret_off -= skew;
  }
  coff_entries.clear();
  data.clear();
  relocs.clear();
  // (a range per invoke's call, from its instruction to just past its return
  // address, the nop after it; extended over the next call while that is
  // an invoke of the same chain)
  struct Range {
    u32 begin, end, chain;
  };
  util::SmallVector<Range, 16> ranges;
  u32 prev_chain = 0;
  for (const CoffCall &call : coff_calls) {
    if (call.chain == 0 || call.chain == COFF_BOUNDARY) {
      prev_chain = 0;
      continue;
    }
    if (prev_chain == call.chain) {
      ranges.back().end = call.ret_off + 1;
    } else {
      ranges.push_back(Range{call.call_off, call.ret_off + 1, call.chain});
    }
    prev_chain = call.chain;
  }
  for (const Range &range : ranges) {
    auto [first, count] = coff_chains[range.chain - 1];
    for (u32 i = first; i < first + count; ++i) {
      const CoffScopeAction &action = coff_actions[i];
      coff_entries.push_back(
          CoffScopeEntry{range.begin,
                         range.end,
                         action.filter,
                         this->text_writer.label_offset(action.target)});
    }
  }
  if (coff_entries.empty()) {
    return;
  }
  // (C_SCOPE_TABLE: a count, then each entry's BeginAddress, EndAddress,
  // HandlerAddress (the filter) and JumpTarget (the catch), image-relative;
  // a __finally entry's HandlerAddress the funclet, its JumpTarget 0)
  SymRef text = this->assembler.section_symbol(this->text_writer.get_sec_ref());
  auto put = [&data](u32 value) {
    for (u32 i = 0; i < 4; ++i) {
      data.push_back(u8(value >> (8 * i)));
    }
  };
  put(coff_entries.size());
  for (const CoffScopeEntry &entry : coff_entries) {
    u32 at = data.size();
    put(0);
    put(0);
    put(0);
    put(0);
    relocs.push_back({at, text, i32(entry.begin)});
    relocs.push_back({at + 4, text, i32(entry.end)});
    if (entry.filter.valid()) {
      relocs.push_back({at + 8, entry.filter, 0});
      relocs.push_back({at + 12, text, i32(entry.target_off)});
    } else {
      relocs.push_back({at + 8, text, i32(entry.target_off)});
    }
  }
}

template <IRAdaptor Adaptor,
          typename Derived,
          template <typename, typename, typename> typename BaseTy,
          typename Config>
void CompilerX64<Adaptor, Derived, BaseTy, Config>::win64_unwind_info(
    const PrologueLayout &layout, util::SmallVector<u8, 64> &out) {
  // kpp: the codes undo the prologue's steps, its last first.
  util::SmallVector<u16, 24> codes;
  auto code = [&codes](u8 end, u8 op, u8 info) {
    codes.push_back(u16(end | op << 8 | info << 12));
  };
  if (layout.alloc != 0) {
    assert(layout.alloc % 8 == 0);
    if (layout.alloc <= 128) {
      code(layout.alloc_end, coff::UWOP_ALLOC_SMALL, layout.alloc / 8 - 1);
    } else if (layout.alloc <= 512 * 1024 - 8) {
      code(layout.alloc_end, coff::UWOP_ALLOC_LARGE, 0);
      codes.push_back(u16(layout.alloc / 8));
    } else {
      code(layout.alloc_end, coff::UWOP_ALLOC_LARGE, 1);
      codes.push_back(u16(layout.alloc));
      codes.push_back(u16(layout.alloc >> 16));
    }
  }
  code(layout.set_rbp_end, coff::UWOP_SET_FPREG, 0);
  if (layout.pad_end != 0) {
    code(layout.pad_end, coff::UWOP_ALLOC_SMALL, 0);
  }
  for (u32 i = layout.num_pushes; i-- > 0;) {
    code(layout.push_ends[i], coff::UWOP_PUSH_NONVOL, layout.push_regs[i]);
  }
  code(layout.push_rbp_end, coff::UWOP_PUSH_NONVOL, AsmReg::BP);

  assert(layout.frame_offset % 16 == 0 && layout.frame_offset <= 240);
  u32 count = codes.size();
  if (count % 2 != 0) {
    codes.push_back(0); // (the slots are an even count, the last not counted)
  }
  out.clear();
  out.push_back(coff::UNWIND_INFO_VERSION | coff::UNW_FLAG_NHANDLER << 3);
  out.push_back(layout.size);
  out.push_back(u8(count));
  out.push_back(u8(AsmReg::BP | (layout.frame_offset / 16) << 4));
  for (u16 slot : codes) {
    out.push_back(u8(slot));
    out.push_back(u8(slot >> 8));
  }
}

template <IRAdaptor Adaptor,
          typename Derived,
          template <typename, typename, typename> typename BaseTy,
          typename Config>
void CompilerX64<Adaptor, Derived, BaseTy, Config>::reset() {
  func_ret_offs.clear();
  sym_tls_get_addr = {};
  sym_chkstk = {}; // kpp
  Base::reset();
}

template <IRAdaptor Adaptor,
          typename Derived,
          template <typename, typename, typename> typename BaseTy,
          typename Config>
void CompilerX64<Adaptor, Derived, BaseTy, Config>::gen_func_epilog() {
  if (win64_sret_off != 0) {
    // kpp: Win64: the sret pointer returned in rax (a function with one
    // returns void).
    ASM(MOV64rm, FE_AX, FE_MEM(FE_BP, 0, FE_NOREG, win64_sret_off));
  }
  // Patched at the end, just reserve the space here.
  func_ret_offs.push_back(this->text_writer.offset());
  this->text_writer.ensure_space(5); // JMP is 5 bytes
  this->text_writer.cur_ptr() += 5;
}

template <IRAdaptor Adaptor,
          typename Derived,
          template <typename, typename, typename> typename BaseTy,
          typename Config>
void CompilerX64<Adaptor, Derived, BaseTy, Config>::spill_reg(
    const AsmReg reg, const i32 frame_off, const u32 size) {
  assert(this->stack.frame_used);
  this->text_writer.ensure_space(16);
  assert(frame_off < 0);
  const auto mem = FE_MEM(FE_BP, 0, FE_NOREG, frame_off);
  if (reg.id() <= AsmReg::R15) {
    switch (size) {
    case 1: ASMNC(MOV8mr, mem, reg); break;
    case 2: ASMNC(MOV16mr, mem, reg); break;
    case 4: ASMNC(MOV32mr, mem, reg); break;
    case 8: ASMNC(MOV64mr, mem, reg); break;
    default: TPDE_UNREACHABLE("invalid spill size");
    }
    return;
  }

  switch (size) {
  case 4: ASMNC(SSE_MOVD_X2Gmr, mem, reg); break;
  case 8: ASMNC(SSE_MOVQ_X2Gmr, mem, reg); break;
  case 16: ASMNC(SSE_MOVAPDmr, mem, reg); break;
  default: TPDE_UNREACHABLE("invalid spill size");
  }
}

template <IRAdaptor Adaptor,
          typename Derived,
          template <typename, typename, typename> typename BaseTy,
          typename Config>
void CompilerX64<Adaptor, Derived, BaseTy, Config>::load_from_stack(
    const AsmReg dst,
    const i32 frame_off,
    const u32 size,
    const bool sign_extend) {
  assert(this->stack.frame_used);
  this->text_writer.ensure_space(16);
  const auto mem = FE_MEM(FE_BP, 0, FE_NOREG, frame_off);

  if (dst.id() <= AsmReg::R15) {
    if (!sign_extend) {
      switch (size) {
      case 1: ASMNC(MOVZXr32m8, dst, mem); break;
      case 2: ASMNC(MOVZXr32m16, dst, mem); break;
      case 4: ASMNC(MOV32rm, dst, mem); break;
      case 8: ASMNC(MOV64rm, dst, mem); break;
      default: TPDE_UNREACHABLE("invalid spill size");
      }
    } else {
      switch (size) {
      case 1: ASMNC(MOVSXr64m8, dst, mem); break;
      case 2: ASMNC(MOVSXr64m16, dst, mem); break;
      case 4: ASMNC(MOVSXr64m32, dst, mem); break;
      case 8: ASMNC(MOV64rm, dst, mem); break;
      default: TPDE_UNREACHABLE("invalid spill size");
      }
    }
    return;
  }

  assert(!sign_extend);

  switch (size) {
  case 4: ASMNC(SSE_MOVD_G2Xrm, dst, mem); break;
  case 8: ASMNC(SSE_MOVQ_G2Xrm, dst, mem); break;
  case 16: ASMNC(SSE_MOVAPDrm, dst, mem); break;
  default: TPDE_UNREACHABLE("invalid spill size");
  }
}

template <IRAdaptor Adaptor,
          typename Derived,
          template <typename, typename, typename> typename BaseTy,
          typename Config>
void CompilerX64<Adaptor, Derived, BaseTy, Config>::load_address_of_stack_var(
    const AsmReg dst, const AssignmentPartRef ap) {
  assert(this->stack.frame_used);
  ASM(LEA64rm, dst, FE_MEM(FE_BP, 0, FE_NOREG, ap.variable_stack_off()));
}

template <IRAdaptor Adaptor,
          typename Derived,
          template <typename, typename, typename> typename BaseTy,
          typename Config>
void CompilerX64<Adaptor, Derived, BaseTy, Config>::mov(const AsmReg dst,
                                                        const AsmReg src,
                                                        const u32 size) {
  this->text_writer.ensure_space(16);
  assert(dst.valid());
  assert(src.valid());
  if (dst.id() <= AsmReg::R15 && src.id() <= AsmReg::R15) {
    if (size > 4) {
      ASMNC(MOV64rr, dst, src);
    } else {
      ASMNC(MOV32rr, dst, src);
    }
  } else if (dst.id() >= AsmReg::XMM0 && src.id() >= AsmReg::XMM0) {
    if (size <= 16) {
      if (dst.id() > AsmReg::XMM15 || src.id() > AsmReg::XMM15) {
        assert(has_cpu_feats(CPU_AVX512F));
        ASMNC(VMOVAPD128rr, dst, src);
      } else {
        ASMNC(SSE_MOVAPDrr, dst, src);
      }
    } else if (size <= 32) {
      assert(has_cpu_feats(CPU_AVX));
      assert((dst.id() <= AsmReg::XMM15 && src.id() <= AsmReg::XMM15) ||
             has_cpu_feats(CPU_AVX512F));
      ASMNC(VMOVAPD256rr, dst, src);
    } else {
      assert(size <= 64);
      assert(has_cpu_feats(CPU_AVX512F));
      ASMNC(VMOVAPD512rr, dst, src);
    }
  } else if (dst.id() <= AsmReg::R15) {
    // gp<-xmm
    assert(src.id() >= AsmReg::XMM0);
    assert(size <= 8);
    if (src.id() > AsmReg::XMM15) {
      assert(has_cpu_feats(CPU_AVX512F));
      if (size <= 4) {
        ASMNC(VMOVD_X2Grr, dst, src);
      } else {
        ASMNC(VMOVQ_X2Grr, dst, src);
      }
    } else {
      if (size <= 4) {
        ASMNC(SSE_MOVD_X2Grr, dst, src);
      } else {
        ASMNC(SSE_MOVQ_X2Grr, dst, src);
      }
    }
  } else {
    // xmm<-gp
    assert(src.id() <= AsmReg::R15);
    assert(dst.id() >= AsmReg::XMM0);
    assert(size <= 8);
    if (dst.id() > AsmReg::XMM15) {
      assert(has_cpu_feats(CPU_AVX512F));
      if (size <= 4) {
        ASMNC(VMOVD_G2Xrr, dst, src);
      } else {
        ASMNC(VMOVQ_G2Xrr, dst, src);
      }
    } else {
      if (size <= 4) {
        ASMNC(SSE_MOVD_G2Xrr, dst, src);
      } else {
        ASMNC(SSE_MOVQ_G2Xrr, dst, src);
      }
    }
  }
}

template <IRAdaptor Adaptor,
          typename Derived,
          template <typename, typename, typename> typename BaseTy,
          typename Config>
AsmReg CompilerX64<Adaptor, Derived, BaseTy, Config>::gval_expr_as_reg(
    typename GenericValuePart::Expr &expr) {
  if (expr.has_base() && !expr.has_index() && expr.disp == 0) {
    return expr.base_reg();
  }

  ScratchReg scratch{derived()};
  bool disp32 = i32(expr.disp) == expr.disp;
  AsmReg base = expr.has_base() ? expr.base_reg() : AsmReg::make_invalid();
  AsmReg idx = expr.has_index() ? expr.index_reg() : AsmReg::make_invalid();
  if (std::holds_alternative<RawScratchReg>(expr.base)) {
    scratch = std::move(std::get<RawScratchReg>(expr.base));
  } else if (std::holds_alternative<RawScratchReg>(expr.index)) {
    scratch = std::move(std::get<RawScratchReg>(expr.index));
  } else {
    (void)scratch.alloc_gp();
  }
  auto dst = scratch.cur_reg();
  if (idx.valid()) {
    if ((expr.scale & (expr.scale - 1)) == 0 && expr.scale < 16) {
      u8 sc = expr.scale;
      if (base.valid() && disp32) {
        ASM(LEA64rm, dst, FE_MEM(base, sc, idx, i32(expr.disp)));
        expr.disp = 0;
      } else if (base.valid()) {
        ASM(LEA64rm, dst, FE_MEM(base, sc, idx, 0));
      } else if (disp32) {
        ASM(LEA64rm, dst, FE_MEM(FE_NOREG, sc, idx, i32(expr.disp)));
      } else {
        ASM(LEA64rm, dst, FE_MEM(FE_NOREG, sc, idx, 0));
      }
    } else {
      assert(may_clobber_flags());
      u64 scale = expr.scale;
      if (base == idx) {
        base = AsmReg::make_invalid();
        scale += 1;
      }

      ScratchReg idx_scratch{derived()};
      // We need a register to compute the scaled index.
      AsmReg idx_tmp = dst;
      if (dst == base && std::holds_alternative<RawScratchReg>(expr.index)) {
        // We can't use dst, it'd clobber base, so use the other
        // register we currently own.
        idx_tmp = std::get<RawScratchReg>(expr.index).cur_reg();
      } else if (dst == base) {
        idx_tmp = idx_scratch.alloc_gp();
      }

      if ((scale & (scale - 1)) == 0) {
        if (idx_tmp != idx) {
          ASM(MOV64rr, idx_tmp, idx);
        }
        ASM(SHL64ri, idx_tmp, util::cnt_tz(scale));
      } else {
        if (i32(scale) == i64(scale)) {
          ASM(IMUL64rri, idx_tmp, idx, scale);
        } else {
          ScratchReg scratch2{derived()};
          auto tmp2 = scratch2.alloc_gp();
          ASM(MOV64ri, tmp2, scale);
          if (idx_tmp != idx) {
            ASM(MOV64rr, idx_tmp, idx);
          }
          ASM(IMUL64rr, idx_tmp, tmp2);
        }
      }
      if (base.valid()) {
        if (disp32 || (idx_tmp != dst && base != dst)) {
          ASM(LEA64rm, dst, FE_MEM(base, 1, idx_tmp, i32(expr.disp)));
          expr.disp = 0;
        } else if (dst == base) {
          ASM(ADD64rr, dst, idx_tmp);
        } else {
          ASM(ADD64rr, dst, base);
        }
      }
    }
  } else if (base.valid()) {
    if (expr.disp && disp32) {
      ASM(LEA64rm, dst, FE_MEM(base, 0, FE_NOREG, i32(expr.disp)));
      expr.disp = 0;
    } else if (dst != base) {
      ASM(MOV64rr, dst, base);
    }
  }
  if (expr.disp) {
    ScratchReg scratch2{derived()};
    auto tmp2 = scratch2.alloc_gp();
    ASM(MOV64ri, tmp2, expr.disp);
    if (may_clobber_flags()) {
      ASM(ADD64rr, dst, tmp2);
    } else {
      ASM(LEA64rm, dst, FE_MEM(dst, 1, tmp2, 0));
    }
  }

  expr.reset(this);
  expr = typename GenericValuePart::Expr(std::move(scratch));
  return dst;
}

template <IRAdaptor Adaptor,
          typename Derived,
          template <typename, typename, typename> typename BaseTy,
          typename Config>
void CompilerX64<Adaptor, Derived, BaseTy, Config>::alloca_fixed(
    u64 size, u32 align, ValuePart &res) {
  assert(this->stack.has_dynamic_alloca &&
         "function marked as not having dynamic allocas can't have alloca");
  assert(align != 0 && (align & (align - 1)) == 0 && "invalid alignment");
  assert(may_clobber_flags());
  size = tpde::util::align_up(size, 16);
  if (size >= 4096 && is_win64(*this->cc_info)) {
    // kpp: Win64: a page or more is probed first (call_chkstk).
    assert(size < 0x8000'0000);
    if (this->register_file.is_used(Reg{AsmReg::AX})) {
      this->evict_reg(Reg{AsmReg::AX});
    }
    this->register_file.mark_clobbered(Reg{AsmReg::AX});
    ASM(MOV32ri, FE_AX, size);
    call_chkstk();
    ASM(SUB64rr, FE_SP, FE_AX);
  } else if (size > 0) {
    assert(size < 0x8000'0000);
    ASM(SUB64ri, FE_SP, size);
  }
  if (align > 16) {
    assert(align < u32{1} << 31 && "alignment >= 2**31 not implemented");
    ASM(AND64ri, FE_SP, ~(align - 1));
  }
  ASM(MOV64rr, res.alloc_reg(this), FE_SP);
}

template <IRAdaptor Adaptor,
          typename Derived,
          template <typename, typename, typename> typename BaseTy,
          typename Config>
void CompilerX64<Adaptor, Derived, BaseTy, Config>::alloca_dynamic(
    u64 elem_size, ValuePart &&count, u32 align, ValuePart &res) {
  assert(this->stack.has_dynamic_alloca &&
         "function marked as not having dynamic allocas can't have alloca");
  assert(align != 0 && (align & (align - 1)) == 0 && "invalid alignment");
  assert(may_clobber_flags());
  AsmReg size_reg = count.has_reg() ? count.cur_reg() : count.load_to_reg(this);
  AsmReg res_reg = res.alloc_try_reuse(this, count);

  if (elem_size == 0) {
    ASM(XOR32rr, res_reg, res_reg);
  } else if ((elem_size & (elem_size - 1)) == 0) {
    // elem_size is power of two
    const auto shift = util::cnt_tz(elem_size);
    if (shift > 0 && shift < 4) {
      ASM(LEA64rm, res_reg, FE_MEM(FE_NOREG, u8(1 << shift), size_reg, 0));
    } else {
      if (size_reg != res_reg) {
        ASM(MOV64rr, res_reg, size_reg);
      }
      if (elem_size != 1) {
        ASM(SHL64ri, res_reg, shift);
      }
    }
  } else {
    if (elem_size <= 0x7FFF'FFFF) [[likely]] {
      ASM(IMUL64rri, res_reg, size_reg, elem_size);
    } else {
      ScratchReg scratch{this};
      auto tmp = scratch.alloc_gp();
      ASM(MOV64ri, tmp, elem_size);
      if (size_reg != res_reg) {
        ASM(MOV64rr, res_reg, size_reg);
      }
      ASM(IMUL64rr, res_reg, tmp);
    }
  }

  if (is_win64(*this->cc_info)) {
    // kpp: Win64: the size, rounded up to 16, in rax, its pages probed first
    // (call_chkstk), as LLVM does.
    ASM(ADD64ri, res_reg, 15);
    ASM(AND64ri, res_reg, -16);
    count.reset(this);
    if (res_reg.id() != AsmReg::AX) {
      if (this->register_file.is_used(Reg{AsmReg::AX})) {
        this->evict_reg(Reg{AsmReg::AX});
      }
      this->register_file.mark_clobbered(Reg{AsmReg::AX});
      ASM(MOV64rr, FE_AX, res_reg);
    }
    call_chkstk();
    ASM(SUB64rr, FE_SP, FE_AX);
  } else {
    ASM(SUB64rr, FE_SP, res_reg);
  }

  align = align > 16 ? align : 16;
  if (align > 16 || elem_size & (align - 1)) {
    assert(align < u32{1} << 31 && "alignment >= 2**31 not implemented");
    ASM(AND64ri, FE_SP, ~(align - 1));
  }

  ASM(MOV64rr, res_reg, FE_SP);
}

template <IRAdaptor Adaptor,
          typename Derived,
          template <typename, typename, typename> typename BaseTy,
          typename Config>
void CompilerX64<Adaptor, Derived, BaseTy, Config>::materialize_constant(
    const u64 *data, const RegBank bank, const u32 size, AsmReg dst) {
  const auto const_u64 = data[0];
  if (bank == Config::GP_BANK) {
    assert(size <= 8);
    if (const_u64 == 0) {
      if (may_clobber_flags()) {
        ASM(XOR32rr, dst, dst);
      } else {
        ASM(MOV32ri, dst, 0);
      }
      return;
    }

    if (size <= 4 || u32(const_u64) == const_u64) {
      ASM(MOV32ri, dst, const_u64);
    } else {
      ASM(MOV64ri, dst, const_u64);
    }
    return;
  }

  assert(bank == Config::FP_BANK);
  const auto high_u64 = size <= 8 ? 0 : data[1];
  if (const_u64 == 0 && (size <= 8 || (high_u64 == 0 && size <= 16))) {
    if (has_cpu_feats(CPU_AVX)) {
      ASM(VPXOR128rrr, dst, dst, dst);
    } else {
      ASM(SSE_PXORrr, dst, dst);
    }
    return;
  }
  const u64 ones = -u64{1};
  if (const_u64 == ones && (size <= 8 || (high_u64 == ones && size <= 16))) {
    if (has_cpu_feats(CPU_AVX)) {
      ASM(VPCMPEQB128rrr, dst, dst, dst);
    } else {
      ASM(SSE_PCMPEQBrr, dst, dst);
    }
    return;
  }

  if (size <= 8) {
    // We must not evict registers here (might be used within branching code),
    // so only use free registers and load from memory otherwise.
    AsmReg tmp =
        this->register_file.find_first_free_excluding(Config::GP_BANK, 0);
    if (tmp.valid()) {
      this->register_file.mark_clobbered(tmp);
      materialize_constant(data, Config::GP_BANK, size, tmp);
      if (size <= 4) {
        if (has_cpu_feats(CPU_AVX)) {
          ASM(VMOVD_G2Xrr, dst, tmp);
        } else {
          ASM(SSE_MOVD_G2Xrr, dst, tmp);
        }
      } else {
        if (has_cpu_feats(CPU_AVX)) {
          ASM(VMOVQ_G2Xrr, dst, tmp);
        } else {
          ASM(SSE_MOVQ_G2Xrr, dst, tmp);
        }
      }
      return;
    }
  }

  // TODO: round to next power of two but at least 4 byte
  // We store constants in 8-byte units.
  auto alloc_size = util::align_up(size, 8);
  std::span<const u8> raw_data{reinterpret_cast<const u8 *>(data), alloc_size};
  // TODO: deduplicate/pool constants?
  auto rodata = this->assembler.get_default_section(SectionKind::ReadOnly);
  auto sym = this->assembler.sym_def_data(
      rodata, "", raw_data, alloc_size, Assembler::SymBinding::LOCAL);
  if (size <= 4) {
    if (has_cpu_feats(CPU_AVX)) {
      ASM(VMOVSSrm, dst, FE_MEM(FE_IP, 0, FE_NOREG, -1));
    } else {
      ASM(SSE_MOVSSrm, dst, FE_MEM(FE_IP, 0, FE_NOREG, -1));
    }
  } else if (size <= 8) {
    if (has_cpu_feats(CPU_AVX)) {
      ASM(VMOVSDrm, dst, FE_MEM(FE_IP, 0, FE_NOREG, -1));
    } else {
      ASM(SSE_MOVSDrm, dst, FE_MEM(FE_IP, 0, FE_NOREG, -1));
    }
  } else if (size <= 16) {
    if (has_cpu_feats(CPU_AVX)) {
      ASM(VMOVAPS128rm, dst, FE_MEM(FE_IP, 0, FE_NOREG, -1));
    } else {
      ASM(SSE_MOVAPSrm, dst, FE_MEM(FE_IP, 0, FE_NOREG, -1));
    }
  } else {
    // TODO: implement for AVX/AVX-512.
    TPDE_FATAL("unable to materialize constant");
  }

  this->reloc_text(sym, Config::Assembler::R_X64_PC32, this->text_writer.offset() - 4, -4); // kpp: the assembler's
}

template <IRAdaptor Adaptor,
          typename Derived,
          template <typename, typename, typename> typename BaseTy,
          typename Config>
AsmReg
    CompilerX64<Adaptor, Derived, BaseTy, Config>::select_fixed_assignment_reg(
        AssignmentPartRef ap, IRValueRef) {
  RegBank bank = ap.bank();
  assert(bank.id() <= Config::NUM_BANKS);
  auto reg_mask = this->register_file.bank_regs(bank);
  reg_mask &= ~fixed_assignment_nonallocatable_mask;

  const auto find_possible_regs = [this,
                                   reg_mask](const u64 preferred_regs) -> u64 {
    // try to first get an unused reg, otherwise an unfixed reg
    u64 free_regs = this->register_file.allocatable & ~this->register_file.used;
    return free_regs & preferred_regs & reg_mask;
  };

  u64 possible_regs;
  auto csr = this->cc_info->callee_saved_regs;
  if (!this->stack.is_leaf_function) {
    // we can only allocated fixed assignments from the callee-saved regs
    possible_regs = find_possible_regs(csr);
  } else {
    // try allocating any non-callee saved register first, except the result
    // registers
    possible_regs = find_possible_regs(~csr);
    if (possible_regs == 0) {
      // otherwise fallback to callee-saved regs
      possible_regs = find_possible_regs(csr);
    }
  }

  if (possible_regs == 0) {
    return AsmReg::make_invalid();
  }

  // try to first get an unused reg, otherwise an unfixed reg
  if ((possible_regs & ~this->register_file.used) != 0) {
    return AsmReg{util::cnt_tz(possible_regs & ~this->register_file.used)};
  }

  for (const auto reg_id : util::BitSetIterator<>{possible_regs}) {
    const auto reg = AsmReg{reg_id};

    if (this->register_file.is_fixed(reg)) {
      continue;
    }

    const auto local_idx = this->register_file.reg_local_idx(reg);
    const auto part = this->register_file.reg_part(reg);

    if (local_idx == Base::INVALID_VAL_LOCAL_IDX) {
      continue;
    }
    auto *assignment = this->val_assignment(local_idx);
    auto ap = AssignmentPartRef{assignment, part};
    if (ap.modified()) {
      continue;
    }

    return reg;
  }

  return AsmReg::make_invalid();
}

template <IRAdaptor Adaptor,
          typename Derived,
          template <typename, typename, typename> typename BaseTy,
          typename Config>
typename CompilerX64<Adaptor, Derived, BaseTy, Config>::Jump
    CompilerX64<Adaptor, Derived, BaseTy, Config>::invert_jump(Jump jmp) {
  switch (jmp) {
  case Jump::ja: return Jump::jbe;
  case Jump::jae: return Jump::jb;
  case Jump::jb: return Jump::jae;
  case Jump::jbe: return Jump::ja;
  case Jump::je: return Jump::jne;
  case Jump::jg: return Jump::jle;
  case Jump::jge: return Jump::jl;
  case Jump::jl: return Jump::jge;
  case Jump::jle: return Jump::jg;
  case Jump::jne: return Jump::je;
  case Jump::jno: return Jump::jo;
  case Jump::jo: return Jump::jno;
  case Jump::js: return Jump::jns;
  case Jump::jns: return Jump::js;
  case Jump::jp: return Jump::jnp;
  case Jump::jnp: return Jump::jp;
  default: TPDE_UNREACHABLE("invalid jump kind for invert_jump");
  }
}

template <IRAdaptor Adaptor,
          typename Derived,
          template <typename, typename, typename> class BaseTy,
          typename Config>
typename CompilerX64<Adaptor, Derived, BaseTy, Config>::Jump
    CompilerX64<Adaptor, Derived, BaseTy, Config>::swap_jump(Jump jmp) {
  switch (jmp) {
  case Jump::ja: return Jump::jb;
  case Jump::jae: return Jump::jbe;
  case Jump::jb: return Jump::ja;
  case Jump::jbe: return Jump::jae;
  case Jump::je: return Jump::je;
  case Jump::jne: return Jump::jne;
  case Jump::jg: return Jump::jl;
  case Jump::jge: return Jump::jle;
  case Jump::jl: return Jump::jg;
  case Jump::jle: return Jump::jge;
  default: TPDE_UNREACHABLE("invalid jump kind for swap_jump");
  }
}

template <IRAdaptor Adaptor,
          typename Derived,
          template <typename, typename, typename> class BaseTy,
          typename Config>
FeCond CompilerX64<Adaptor, Derived, BaseTy, Config>::jump_to_cond(Jump jmp) {
  // LLVM won't transform the switch into a shift.
  FeCond res = FeCond(u32(jmp) << 16);
  switch (jmp) {
  case Jump::ja: assert(res == FE_CC_A && "FeCond value mismatch?"); break;
  case Jump::jae: assert(res == FE_CC_AE && "FeCond value mismatch?"); break;
  case Jump::jb: assert(res == FE_CC_B && "FeCond value mismatch?"); break;
  case Jump::jbe: assert(res == FE_CC_BE && "FeCond value mismatch?"); break;
  case Jump::je: assert(res == FE_CC_E && "FeCond value mismatch?"); break;
  case Jump::jg: assert(res == FE_CC_G && "FeCond value mismatch?"); break;
  case Jump::jge: assert(res == FE_CC_GE && "FeCond value mismatch?"); break;
  case Jump::jl: assert(res == FE_CC_L && "FeCond value mismatch?"); break;
  case Jump::jle: assert(res == FE_CC_LE && "FeCond value mismatch?"); break;
  case Jump::jne: assert(res == FE_CC_NE && "FeCond value mismatch?"); break;
  case Jump::jno: assert(res == FE_CC_NO && "FeCond value mismatch?"); break;
  case Jump::jo: assert(res == FE_CC_O && "FeCond value mismatch?"); break;
  case Jump::js: assert(res == FE_CC_S && "FeCond value mismatch?"); break;
  case Jump::jns: assert(res == FE_CC_NS && "FeCond value mismatch?"); break;
  case Jump::jp: assert(res == FE_CC_P && "FeCond value mismatch?"); break;
  case Jump::jnp: assert(res == FE_CC_NP && "FeCond value mismatch?"); break;
  default: TPDE_UNREACHABLE("invalid conditional jump");
  }
  return res;
}

template <IRAdaptor Adaptor,
          typename Derived,
          template <typename, typename, typename> typename BaseTy,
          typename Config>
void CompilerX64<Adaptor, Derived, BaseTy, Config>::generate_raw_jump(
    Jump jmp, Label target_label) {
  this->text_writer.ensure_space(6); // For safe ptr arithmetic on code buffer.
  bool pending = this->text_writer.label_is_pending(target_label);
  void *target = this->text_writer.cur_ptr();
  if (!pending) {
    target = this->text_writer.begin_ptr() +
             this->text_writer.label_offset(target_label);
  }

  if (jmp == Jump::jmp) {
    ASMNCF(JMP, pending ? FE_JMPL : 0, target);
  } else {
    ASMNCF(Jcc, (pending ? FE_JMPL : 0) | jump_to_cond(jmp), target);
  }

  if (pending) {
    this->text_writer.label_ref(target_label,
                                this->text_writer.offset() - 4,
                                LabelFixupKind::X64_JMP_OR_MEM_DISP);
  }
}

template <IRAdaptor Adaptor,
          typename Derived,
          template <typename, typename, typename> class BaseTy,
          typename Config>
void CompilerX64<Adaptor, Derived, BaseTy, Config>::generate_raw_set(
    Jump cc, AsmReg dst, bool zext) {
  if (zext) {
    ASM(MOV32ri, dst, 0);
  }
  ASMF(SETcc8r, jump_to_cond(cc), dst);
}

template <IRAdaptor Adaptor,
          typename Derived,
          template <typename, typename, typename> class BaseTy,
          typename Config>
void CompilerX64<Adaptor, Derived, BaseTy, Config>::generate_raw_mask(
    Jump cc, AsmReg dst) {
  // TODO: use sbb dst,dst/adc dest,-1 for carry flag
  generate_raw_set(cc, dst);
  ASM(NEG64r, dst);
}
template <IRAdaptor Adaptor,
          typename Derived,
          template <typename, typename, typename> class BaseTy,
          typename Config>
void CompilerX64<Adaptor, Derived, BaseTy, Config>::generate_raw_cmov(
    Jump cc, AsmReg dst, AsmReg src, bool is_64) {
  if (is_64) {
    ASMF(CMOVcc64rr, jump_to_cond(cc), dst, src);
  } else {
    ASMF(CMOVcc32rr, jump_to_cond(cc), dst, src);
  }
}

template <IRAdaptor Adaptor,
          typename Derived,
          template <typename, typename, typename> class BaseTy,
          typename Config>
void CompilerX64<Adaptor, Derived, BaseTy, Config>::generate_raw_intext(
    AsmReg dst, AsmReg src, bool sign, u32 from, u32 to) {
  assert(from < to && to <= 64);
  assert(may_clobber_flags());
  if (!sign) {
    switch (from) {
    case 8: ASM(MOVZXr32r8, dst, src); break;
    case 16: ASM(MOVZXr32r16, dst, src); break;
    case 32: ASM(MOV32rr, dst, src); break;
    default:
      if (from < 32) {
        if (dst != src) {
          ASM(MOV32rr, dst, src);
        }
        ASM(AND32ri, dst, (uint32_t{1} << from) - 1);
      } else if (dst != src) {
        ASM(MOV64ri, dst, (uint64_t{1} << from) - 1);
        ASM(AND64rr, dst, src);
      } else {
        ASM(SHL64ri, dst, 64 - from);
        ASM(SHR64ri, dst, 64 - from);
      }
    }
  } else if (to <= 32) {
    switch (from) {
    case 8: ASM(MOVSXr32r8, dst, src); break;
    case 16: ASM(MOVSXr32r16, dst, src); break;
    default:
      if (dst != src) {
        ASM(MOV32rr, dst, src);
      }
      if (from == 1) {
        ASM(AND32ri, dst, 1);
        ASM(NEG32r, dst);
      } else {
        ASM(SHL32ri, dst, 32 - from);
        ASM(SAR32ri, dst, 32 - from);
      }
    }
  } else {
    switch (from) {
    case 8: ASM(MOVSXr64r8, dst, src); break;
    case 16: ASM(MOVSXr64r16, dst, src); break;
    case 32: ASM(MOVSXr64r32, dst, src); break;
    default:
      if (dst != src) {
        if (from < 32) {
          ASM(MOV32rr, dst, src);
        } else {
          ASM(MOV64rr, dst, src);
        }
      }
      if (from == 1) {
        ASM(AND32ri, dst, 1);
        ASM(NEG64r, dst);
      } else {
        ASM(SHL64ri, dst, 64 - from);
        ASM(SAR64ri, dst, 64 - from);
      }
    }
  }
}

template <IRAdaptor Adaptor,
          typename Derived,
          template <typename, typename, typename> class BaseTy,
          typename Config>
void CompilerX64<Adaptor, Derived, BaseTy, Config>::generate_raw_bfi(
    AsmReg dst, AsmReg src, u32 lsb, u32 width) {
  assert(lsb < 64 && width < 64 && lsb + width <= 64 && width != 0);
  assert(may_clobber_flags());
  ScratchReg tmp1{this};
  AsmReg tmp1_reg = tmp1.alloc_gp();
  // First, clear relevant bits in dst.
  if (width == 1) {
    ASM(BTR64ri, dst, lsb);
  } else if (lsb + width <= 31) {
    ASM(AND64ri, dst, ~(((u64{1} << width) - 1) << lsb));
  } else {
    ASM(MOV64ri, tmp1_reg, ~(((u64{1} << width) - 1) << lsb));
    ASM(AND64rr, dst, tmp1_reg);
  }
  // Second, clear irrelevant bits in src; result is in tmp1_reg.
  if (width == 8) {
    ASM(MOVZXr32r8, tmp1_reg, src);
  } else if (width == 16) {
    ASM(MOVZXr32r16, tmp1_reg, src);
  } else if (width <= 32) {
    ASM(MOV32rr, tmp1_reg, src);
    if (width < 32) {
      ASM(AND32ri, tmp1_reg, (u32{1} << width) - 1);
    }
  } else {
    ASM(MOV64ri, tmp1_reg, (u64{1} << width) - 1);
    ASM(AND64rr, tmp1_reg, src);
  }
  // Third, merge. Bits are disjoint, so addition is possible.
  if (lsb >= 1 && lsb <= 3) {
    ASM(LEA64rm, dst, FE_MEM(dst, u8(1 << lsb), tmp1_reg, 0));
  } else {
    if (lsb > 0 && lsb + width <= 32) {
      ASM(SHL32ri, tmp1_reg, lsb);
    } else if (lsb > 0) {
      ASM(SHL64ri, tmp1_reg, lsb);
    }
    ASM(OR64rr, dst, tmp1_reg);
  }
}

template <IRAdaptor Adaptor,
          typename Derived,
          template <typename, typename, typename> class BaseTy,
          typename Config>
void CompilerX64<Adaptor, Derived, BaseTy, Config>::generate_raw_bfiz(
    AsmReg dst, AsmReg src, u32 lsb, u32 width) {
  assert(lsb < 64 && width < 64 && lsb + width <= 64 && width != 0);
  assert(dst != src);
  assert(may_clobber_flags());
  // Clear irrelevant bits in src and move to dst.
  if (width == 8) {
    ASM(MOVZXr32r8, dst, src);
  } else if (width == 16) {
    ASM(MOVZXr32r16, dst, src);
  } else if (width <= 32) {
    ASM(MOV32rr, dst, src);
    if (width < 32) {
      ASM(AND32ri, dst, (u32{1} << width) - 1);
    }
  } else {
    ASM(MOV64ri, dst, (u64{1} << width) - 1);
    ASM(AND64rr, dst, src);
  }
  // Shift into place.
  if (lsb > 0 && lsb + width <= 32) {
    ASM(SHL32ri, dst, lsb);
  } else if (lsb > 0) {
    ASM(SHL64ri, dst, lsb);
  }
}

template <IRAdaptor Adaptor,
          typename Derived,
          template <typename, typename, typename> class BaseTy,
          typename Config>
void CompilerX64<Adaptor, Derived, BaseTy, Config>::CallBuilder::add_arg(
    ValuePart &&vp, CCAssignment cca) {
  Base::template CallBuilderBase<CallBuilder>::add_arg(std::move(vp), cca);
  if (!this->assigner.is_vararg() ||
      !is_win64(this->assigner.get_ccinfo())) {
    return;
  }
  // kpp: Win64: a vararg call's floating-point argument in the first four
  // positions is in the integer register of its position too, as the callee
  // may read it from either (LLVM's LowerCall).
  auto [xmm, gp] =
      static_cast<CCAssignerWin64 &>(this->assigner).take_vararg_shadow();
  if (!xmm.valid()) {
    return;
  }
  auto &compiler = this->compiler;
  if (compiler.register_file.is_used(gp)) {
    compiler.evict_reg(gp);
  }
  ASMC(&compiler, SSE_MOVQ_X2Grr, AsmReg{gp}, AsmReg{xmm});
  compiler.register_file.mark_clobbered(gp);
  compiler.register_file.allocatable &= ~(u64{1} << gp.id());
  this->arg_regs |= u64{1} << gp.id();
}

template <IRAdaptor Adaptor,
          typename Derived,
          template <typename, typename, typename> class BaseTy,
          typename Config>
void CompilerX64<Adaptor, Derived, BaseTy, Config>::call_chkstk() {
  if (!sym_chkstk.valid()) [[unlikely]] {
    sym_chkstk =
        this->assembler.sym_add_undef(chkstk_name, Assembler::SymBinding::GLOBAL);
  }
  this->text_writer.ensure_space(16);
  u32 call_off = 0;
  if constexpr (writes_coff) { // kpp
    call_off = coff_before_call();
  }
  ASMNC(CALL, this->text_writer.cur_ptr() + 5);
  this->reloc_text(sym_chkstk,
                   Config::Assembler::R_X64_CALL,
                   this->text_writer.offset() - 4,
                   -4);
  if constexpr (writes_coff) { // kpp
    coff_after_call(call_off);
  }
}

template <IRAdaptor Adaptor,
          typename Derived,
          template <typename, typename, typename> class BaseTy,
          typename Config>
void CompilerX64<Adaptor, Derived, BaseTy, Config>::CallBuilder::
    set_stack_used() {
  if (this->compiler.stack.has_dynamic_alloca && stack_adjust_off == 0) {
    stack_adjust_off = this->compiler.text_writer.offset();
    // Always use 32-bit immediate
    ASMC(&this->compiler, SUB64ri, FE_SP, 0x100);
    assert(this->compiler.text_writer.offset() == stack_adjust_off + 7);
  }
}

template <IRAdaptor Adaptor,
          typename Derived,
          template <typename, typename, typename> class BaseTy,
          typename Config>
void CompilerX64<Adaptor, Derived, BaseTy, Config>::CallBuilder::add_arg_byval(
    ValuePart &vp, CCAssignment &cca) {
  AsmReg ptr = vp.load_to_reg(&this->compiler);
  ScratchReg scratch{&this->compiler};
  AsmReg tmp = scratch.alloc_gp();

  auto size = cca.size;
  set_stack_used();
  i32 off = 0;
  i32 soff = cca.stack_off;
  while (size >= 8) {
    ASMC(&this->compiler, MOV64rm, tmp, FE_MEM(ptr, 0, FE_NOREG, off));
    ASMC(&this->compiler, MOV64mr, FE_MEM(FE_SP, 0, FE_NOREG, soff + off), tmp);
    off += 8;
    size -= 8;
  }
  if (size >= 4) {
    ASMC(&this->compiler, MOV32rm, tmp, FE_MEM(ptr, 0, FE_NOREG, off));
    ASMC(&this->compiler, MOV32mr, FE_MEM(FE_SP, 0, FE_NOREG, soff + off), tmp);
    off += 4;
    size -= 4;
  }
  if (size >= 2) {
    ASMC(&this->compiler, MOVZXr32m16, tmp, FE_MEM(ptr, 0, FE_NOREG, off));
    ASMC(&this->compiler, MOV16mr, FE_MEM(FE_SP, 0, FE_NOREG, soff + off), tmp);
    off += 2;
    size -= 2;
  }
  if (size >= 1) {
    ASMC(&this->compiler, MOVZXr32m8, tmp, FE_MEM(ptr, 0, FE_NOREG, off));
    ASMC(&this->compiler, MOV8mr, FE_MEM(FE_SP, 0, FE_NOREG, soff + off), tmp);
  }
}

template <IRAdaptor Adaptor,
          typename Derived,
          template <typename, typename, typename> class BaseTy,
          typename Config>
void CompilerX64<Adaptor, Derived, BaseTy, Config>::CallBuilder::add_arg_stack(
    ValuePart &vp, CCAssignment &cca) {
  set_stack_used();

  auto reg = vp.has_reg() ? vp.cur_reg() : vp.load_to_reg(&this->compiler);
  FeMem mem_op = FE_MEM(FE_SP, 0, FE_NOREG, i32(cca.stack_off));
  if (this->compiler.register_file.reg_bank(reg) == Config::GP_BANK) {
    switch (cca.size) {
    case 1: ASMC(&this->compiler, MOV8mr, mem_op, reg); break;
    case 2: ASMC(&this->compiler, MOV16mr, mem_op, reg); break;
    case 4: ASMC(&this->compiler, MOV32mr, mem_op, reg); break;
    case 8: ASMC(&this->compiler, MOV64mr, mem_op, reg); break;
    default: TPDE_UNREACHABLE("invalid GP reg size");
    }
  } else {
    assert(this->compiler.register_file.reg_bank(reg) == Config::FP_BANK);
    switch (cca.size) {
    case 4: ASMC(&this->compiler, SSE_MOVSSmr, mem_op, reg); break;
    case 8: ASMC(&this->compiler, SSE_MOVSDmr, mem_op, reg); break;
    case 16: ASMC(&this->compiler, SSE_MOVDQAmr, mem_op, reg); break;
    default: TPDE_UNREACHABLE("invalid SSE reg size");
    }
  }
}

template <IRAdaptor Adaptor,
          typename Derived,
          template <typename, typename, typename> class BaseTy,
          typename Config>
void CompilerX64<Adaptor, Derived, BaseTy, Config>::CallBuilder::call_impl(
    std::variant<SymRef, ValuePart> &&target) {
  const bool win64 = is_win64(this->assigner.get_ccinfo()); // kpp
  if (win64 && this->compiler.stack.has_dynamic_alloca) {
    // kpp: Win64: every call has its shadow space below the stack pointer.
    set_stack_used();
  }
  if (this->assigner.is_vararg() && !win64) {
    if (this->compiler.register_file.is_used(Reg{AsmReg::AX})) {
      this->compiler.evict_reg(Reg{AsmReg::AX});
    }
    Reg next_xmm = this->compiler.register_file.find_first_free_excluding(
        Config::FP_BANK, 0);
    unsigned xmm_cnt = 8;
    if (next_xmm.valid() && next_xmm.id() - AsmReg::XMM0 < 8) {
      xmm_cnt = next_xmm.id() - AsmReg::XMM0;
    }
    if (xmm_cnt != 0) {
      ASMC(&this->compiler, MOV32ri, FE_AX, xmm_cnt);
    } else {
      ASMC(&this->compiler, XOR32rr, FE_AX, FE_AX);
    }
  }

  u32 sub = 0;
  if (stack_adjust_off != 0) {
    auto *inst_ptr = this->compiler.text_writer.begin_ptr() + stack_adjust_off;
    sub = util::align_up(this->assigner.get_stack_size(), 0x10);
    memcpy(inst_ptr + 3, &sub, sizeof(u32));
  } else {
    auto &max_stack_size = this->compiler.max_callee_stack_arg_size;
    max_stack_size = std::max(max_stack_size, this->assigner.get_stack_size());
  }

  // kpp: COFF: where the call starts (coff_before_call), just before its
  // instruction.
  u32 coff_call_off = 0;
  if (auto *sym = std::get_if<SymRef>(&target)) {
    this->compiler.text_writer.ensure_space(16);
    if constexpr (writes_coff) {
      coff_call_off = this->compiler.coff_before_call();
    }
    // Call offset should be zero for compatibility with GNU ld before 2.37 and
    // other consumers that don't properly handle rela relocations.
    ASMC(&this->compiler, CALL, this->compiler.text_writer.cur_ptr() + 5);
    this->compiler.reloc_text(*sym,
                              Config::Assembler::R_X64_CALL, // kpp: the assembler's
                              this->compiler.text_writer.offset() - 4,
                              -4);
  } else {
    ValuePart &tvp = std::get<ValuePart>(target);
    // kpp: a variable reference (COFF's callee reached through the pointer
    // that holds it, a dllimport's `__imp_`) has no stack slot of its own: its
    // address is loaded below, as reload_into_specific_fixed loads it.
    if (tvp.has_assignment() && !tvp.assignment().variable_ref() &&
        !tvp.assignment().register_valid()) {
      assert(tvp.assignment().stack_valid());
      auto off = tvp.assignment().frame_off();
      if constexpr (writes_coff) {
        coff_call_off = this->compiler.coff_before_call();
      }
      ASMC(&this->compiler, CALLm, FE_MEM(FE_BP, 0, FE_NOREG, off));
    } else if (tvp.can_salvage()) {
      AsmReg reg = tvp.salvage(&this->compiler);
      if constexpr (writes_coff) {
        coff_call_off = this->compiler.coff_before_call();
      }
      ASMC(&this->compiler, CALLr, reg);
    } else {
      assert(!this->compiler.register_file.is_used(Reg{AsmReg::R10}));
      AsmReg reg = tvp.reload_into_specific_fixed(&this->compiler, AsmReg::R10);
      if constexpr (writes_coff) {
        coff_call_off = this->compiler.coff_before_call();
      }
      ASMC(&this->compiler, CALLr, reg);
    }
    tvp.reset(&this->compiler);
  }
  if constexpr (writes_coff) {
    this->compiler.coff_after_call(coff_call_off);
  }

  if (stack_adjust_off != 0) {
    ASMC(&this->compiler, ADD64ri, FE_SP, sub);
  }
}

template <IRAdaptor Adaptor,
          typename Derived,
          template <typename, typename, typename> typename BaseTy,
          typename Config>
void CompilerX64<Adaptor, Derived, BaseTy, Config>::generate_call(
    std::variant<SymRef, ValuePart> &&target,
    std::span<CallArg> arguments,
    typename Base::ValueRef *result,
    const bool variable_args) {
  // kpp: a helper call (a library function's: memcpy, fmod, ...) has the
  // convention of the function it is in.
  CCAssignerSysV sysv{variable_args};
  CCAssignerWin64 win64{variable_args};
  CCAssigner &assigner = is_win64(*this->cc_info)
                             ? static_cast<CCAssigner &>(win64)
                             : static_cast<CCAssigner &>(sysv);
  CallBuilder cb{*derived(), assigner};
  for (auto &arg : arguments) {
    cb.add_arg(std::move(arg));
  }
  cb.call(std::move(target));
  if (result) {
    cb.add_ret(*result);
  }
}

template <IRAdaptor Adaptor,
          typename Derived,
          template <typename, typename, typename> typename BaseTy,
          typename Config>
void CompilerX64<Adaptor, Derived, BaseTy, Config>::switch_emit_cmp(
    const AsmReg cmp_reg,
    const AsmReg tmp_reg,
    const u64 case_value,
    const bool width_is_32) {
  if (width_is_32) {
    ASM(CMP32ri, cmp_reg, case_value);
  } else {
    if (i64(i32(case_value)) == i64(case_value)) {
      ASM(CMP64ri, cmp_reg, case_value);
    } else {
      this->materialize_constant(&case_value, Config::GP_BANK, 8, tmp_reg);
      ASM(CMP64rr, cmp_reg, tmp_reg);
    }
  }
}

template <IRAdaptor Adaptor,
          typename Derived,
          template <typename, typename, typename> typename BaseTy,
          typename Config>
void CompilerX64<Adaptor, Derived, BaseTy, Config>::switch_emit_cmpeq(
    const Label case_label,
    const AsmReg cmp_reg,
    const AsmReg tmp_reg,
    const u64 case_value,
    const bool width_is_32) {
  switch_emit_cmp(cmp_reg, tmp_reg, case_value, width_is_32);
  generate_raw_jump(Jump::je, case_label);
}

template <IRAdaptor Adaptor,
          typename Derived,
          template <typename, typename, typename> typename BaseTy,
          typename Config>
FunctionWriterBase::JumpTable *
    CompilerX64<Adaptor, Derived, BaseTy, Config>::switch_create_jump_table(
        Label default_label,
        AsmReg cmp_reg,
        AsmReg tmp_reg,
        u64 low_bound,
        u64 high_bound,
        bool width_is_32) {
  // NB: we must not evict any registers here.
  bool needs_ext = width_is_32;
  if (low_bound > 0) {
    if (width_is_32) {
      needs_ext = false;
      ASM(SUB32ri, cmp_reg, i32(low_bound));
    } else if (i32(low_bound) == i64(low_bound)) {
      ASM(SUB64ri, cmp_reg, low_bound);
    } else {
      this->materialize_constant(&low_bound, Config::GP_BANK, 8, tmp_reg);
      ASM(SUB64rr, cmp_reg, tmp_reg);
    }
  }
  switch_emit_cmp(cmp_reg, tmp_reg, high_bound - low_bound, width_is_32);
  generate_raw_jump(Jump::ja, default_label);

  if (needs_ext) {
    // zero-extend cmp_reg since we use the full width
    ASM(MOV32rr, cmp_reg, cmp_reg);
  }

  u64 range = high_bound - low_bound + 1;
  return &this->text_writer.create_jump_table(range, cmp_reg, tmp_reg);
}

template <IRAdaptor Adaptor,
          typename Derived,
          template <typename, typename, typename> typename BaseTy,
          typename Config>
void CompilerX64<Adaptor, Derived, BaseTy, Config>::switch_emit_binary_step(
    const Label case_label,
    const Label gt_label,
    const AsmReg cmp_reg,
    const AsmReg tmp_reg,
    const u64 case_value,
    const bool width_is_32) {
  switch_emit_cmpeq(case_label, cmp_reg, tmp_reg, case_value, width_is_32);
  generate_raw_jump(Jump::ja, gt_label);
}

template <IRAdaptor Adaptor,
          typename Derived,
          template <typename, typename, typename> typename BaseTy,
          typename Config>
CompilerX64<Adaptor, Derived, BaseTy, Config>::ScratchReg
    CompilerX64<Adaptor, Derived, BaseTy, Config>::tls_get_addr(
        SymRef sym, TLSModel model) {
  switch (model) {
  default: // TODO: implement optimized access for non-gd-model
  case TLSModel::GlobalDynamic: {
    // Generate function call to __tls_get_addr; on x86-64, this takes a single
    // parameter in rdi.
    assert(!this->stack.is_leaf_function);
    assert(may_clobber_flags());
    this->stack.generated_call = true;
    auto csr = CCAssignerSysV::Info.callee_saved_regs;
    for (auto reg : util::BitSetIterator<>{this->register_file.used & ~csr}) {
      this->evict_reg(Reg{reg});
    }
    ScratchReg arg{this};
    AsmReg arg_reg = arg.alloc_specific(AsmReg::DI);

    // Call sequence with extra prefixes for linker relaxation. Code sequence
    // taken from "ELF Handling For Thread-Local Storage".
    this->text_writer.ensure_space(0x10);
    *this->text_writer.cur_ptr()++ = 0x66;
    ASMNC(LEA64rm, arg_reg, FE_MEM(FE_IP, 0, FE_NOREG, 0));
    this->reloc_text(
        sym, elf::R_X86_64_TLSGD, this->text_writer.offset() - 4, -4);
    *this->text_writer.cur_ptr()++ = 0x66;
    *this->text_writer.cur_ptr()++ = 0x66;
    *this->text_writer.cur_ptr()++ = 0x48;
    // Call offset should be zero for compatibility with GNU ld before 2.37 and
    // other consumers that don't properly handle rela relocations.
    ASMNC(CALL, this->text_writer.cur_ptr() + 5);
    if (!this->sym_tls_get_addr.valid()) [[unlikely]] {
      this->sym_tls_get_addr = this->assembler.sym_add_undef(
          "__tls_get_addr", Assembler::SymBinding::GLOBAL);
    }
    this->reloc_text(this->sym_tls_get_addr,
                     elf::R_X86_64_PLT32,
                     this->text_writer.offset() - 4,
                     -4);
    arg.reset();

    ScratchReg res{this};
    res.alloc_specific(AsmReg::AX);
    return res;
  }
  }
}

} // namespace tpde::x64
