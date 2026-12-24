// SPDX-FileCopyrightText: 2025 Contributors to TPDE <https://tpde.org>
//
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

// kpp: compiled twice: as itself, the compiler writing ELF, and in
// KirCompilerX64Coff.cpp, which sets TPDE_KIR_COFF, the one writing COFF
// (Windows'), each in a namespace of its own.
#ifndef TPDE_KIR_COFF
  #define TPDE_KIR_COFF 0
#endif

#include "Kir/Kir.hpp"
#include <llvm/IR/InlineAsm.h>

#include "KirAdaptor.hpp"
#include "KirCompilerBase.hpp"
#include "encode_template_x64.hpp"
#include "tpde/AssemblerCoff.hpp"
#include "tpde/ELF.hpp"
#include "tpde/base.hpp"
#include "tpde/util/misc.hpp"
#include "tpde/x64/CompilerX64.hpp"
#include "tpde/x64/FunctionWriterX64.hpp"

namespace tpde_kir::x64 {
#if TPDE_KIR_COFF
namespace as_coff { // kpp
#else
namespace as_elf {
#endif

struct CompilerConfig : tpde::x64::PlatformConfig {
  static constexpr bool DEFAULT_VAR_REF_HANDLING = false;
#if TPDE_KIR_COFF
  using Assembler = tpde::coff::AssemblerCoffX64; // kpp
#endif
};

struct KirCompilerX64 : tpde::x64::CompilerX64<KirAdaptor,
                                                KirCompilerX64,
                                                KirCompilerBase,
                                                CompilerConfig>,
                         tpde_encodegen::EncodeCompiler<KirAdaptor,
                                                        KirCompilerX64,
                                                        KirCompilerBase,
                                                        CompilerConfig> {
  using Base = tpde::x64::CompilerX64<KirAdaptor,
                                      KirCompilerX64,
                                      KirCompilerBase,
                                      CompilerConfig>;

  using ScratchReg = typename Base::ScratchReg;
  using ValuePartRef = typename Base::ValuePartRef;
  using ValuePart = typename Base::ValuePart;
  using ValueRef = typename Base::ValueRef;
  using GenericValuePart = typename Base::GenericValuePart;

  using AsmReg = typename Base::AsmReg;

  std::unique_ptr<KirAdaptor> adaptor;

  std::variant<std::monostate,
               tpde::x64::CCAssignerSysV,
               tpde::x64::CCAssignerWin64>
      cc_assigners;

  static constexpr std::array<AsmReg, 2> LANDING_PAD_RES_REGS = {AsmReg::AX,
                                                                 AsmReg::DX};

  explicit KirCompilerX64(std::unique_ptr<KirAdaptor> &&adaptor)
      : Base{adaptor.get()}, adaptor(std::move(adaptor)) {
    static_assert(tpde::Compiler<KirCompilerX64, CompilerConfig>);
  }

  void reset() {
    // TODO: move to KirCompilerBase
    Base::reset();
    EncodeCompiler::reset();
  }

  bool arg_allow_split_reg_stack_passing(IRValueRef value) const {
    // All types except i128 can be split across registers/stack.
    return !value->getType()->isIntegerTy(128);
  }

  void prologue_assign_arg(tpde::CCAssigner *cc_assigner,
                           u32 arg_idx,
                           IRValueRef arg) {
    if (arg->getType()->isX86_FP80Ty()) [[unlikely]] {
      fp80_assign_arg(cc_assigner, arg);
    } else {
      Base::prologue_assign_arg(cc_assigner, arg_idx, arg);
    }
  }

  void load_address_of_var_reference(AsmReg dst, tpde::AssignmentPartRef ap);

  /// kpp: dst = the pointer at src (KirCompilerBase::debug_store_address).
  void debug_load_pointer(AsmReg dst, AsmReg src) {
    ASM(MOV64rm, dst, FE_MEM(src, 0, FE_NOREG, 0));
  }

  tpde::CCAssigner *get_ccassigner(kir::CallingConv::ID cc,
                                   kir::FunctionType *ft);

  /// kpp: COFF: MinGW-w64's main calls __main first (its constructors), as
  /// LLVM's does.
  void prologue_end(tpde::CCAssigner *cc_assigner);

  bool compile_cond_br(const kir::Instruction *, const ValInfo &, u64);
  bool compile_inline_asm(const kir::CallBase *);
  bool compile_icmp(const kir::Instruction *, const ValInfo &, u64);
  void compile_i32_cmp_zero(AsmReg reg, kir::CmpInst::Predicate p);

  GenericValuePart::Expr create_addr_for_alloca(tpde::AssignmentPartRef ap);

  void create_helper_call(std::span<IRValueRef> args,
                          ValueRef *result,
                          SymRef sym);

  bool handle_intrin(const kir::IntrinsicInst *);

  // x86_fp80 support.

  /// Get memory operand for spill slot of a value, which must have an
  /// assignment. If write is false, the value is spilled; otherwise, if write
  /// is true, the value is marked as spilled (stack valid).
  FeMem spill_slot_op(ValuePart &val, bool write = false) {
    if (write) {
      allocate_spill_slot(val.assignment());
      val.assignment().set_stack_valid();
    } else {
      spill(val.assignment());
    }
    return FE_MEM(FE_BP, 0, FE_NOREG, val.assignment().frame_off());
  }

  void fp80_assign_arg(tpde::CCAssigner *, IRValueRef arg);
  void fp80_push(ValuePart &&value);
  void fp80_pop(ValuePart &val) { ASM(FSTPm80, spill_slot_op(val, true)); }
  void fp80_load(GenericValuePart &&addr, ValuePart &&res) {
    // TODO: use encodeable_with? need to move that to CompilerX64.
    ASM(FLDm80, FE_MEM(gval_as_reg(addr), 0, FE_NOREG, 0));
    addr.reset(this);
    fp80_pop(res);
  }
  void fp80_store(GenericValuePart &&addr, ValuePart &&val) {
    fp80_push(std::move(val));
    // TODO: use encodeable_with? need to move that to CompilerX64.
    ASM(FSTPm80, FE_MEM(gval_as_reg(addr), 0, FE_NOREG, 0));
    addr.reset(this);
  }
  void fp80_ext_float(ValuePart &&src, ValuePart &&dst) {
    ASM(FLDm32, spill_slot_op(src, false));
    fp80_pop(dst);
  }
  void fp80_ext_double(ValuePart &&src, ValuePart &&dst) {
    ASM(FLDm64, spill_slot_op(src, false));
    fp80_pop(dst);
  }
  void fp80_trunc_float(ValuePart &&src, ValuePart &&dst) {
    fp80_push(std::move(src));
    ASM(FSTPm32, spill_slot_op(dst, true));
  }
  void fp80_trunc_double(ValuePart &&src, ValuePart &&dst) {
    fp80_push(std::move(src));
    ASM(FSTPm64, spill_slot_op(dst, true));
  }
  void fp80_from_int(bool sign, bool is64, ValuePart &&, ValuePart &&);
  void fp80_to_int(bool sign, bool is64, ValuePart &&, ValuePart &&);
  void fp80_add(ValuePart &&lhs, ValuePart &&rhs, ValuePart &&res) {
    fp80_push(std::move(rhs));
    fp80_push(std::move(lhs));
    ASM(FADDPrr, FE_ST(1), FE_ST(0));
    fp80_pop(res);
  }
  void fp80_sub(ValuePart &&lhs, ValuePart &&rhs, ValuePart &&res) {
    fp80_push(std::move(rhs));
    fp80_push(std::move(lhs));
    ASM(FSUBRPrr, FE_ST(1), FE_ST(0));
    fp80_pop(res);
  }
  void fp80_mul(ValuePart &&lhs, ValuePart &&rhs, ValuePart &&res) {
    fp80_push(std::move(rhs));
    fp80_push(std::move(lhs));
    ASM(FMULPrr, FE_ST(1), FE_ST(0));
    fp80_pop(res);
  }
  void fp80_div(ValuePart &&lhs, ValuePart &&rhs, ValuePart &&res) {
    fp80_push(std::move(rhs));
    fp80_push(std::move(lhs));
    ASM(FDIVRPrr, FE_ST(1), FE_ST(0));
    fp80_pop(res);
  }
  void fp80_neg(ValuePart &&val, ValuePart &&res) {
    fp80_push(std::move(val));
    ASM(FCHS);
    fp80_pop(res);
  }
  void fp80_muladd(ValuePart &&a,
                   ValuePart &&b,
                   ValuePart &&c,
                   ValuePart &&res) {
    fp80_push(std::move(c));
    fp80_push(std::move(b));
    fp80_push(std::move(a));
    ASM(FMULPrr, FE_ST(1), FE_ST(0));
    ASM(FADDPrr, FE_ST(1), FE_ST(0));
    fp80_pop(res);
  }
  void fp80_abs(ValuePart &&a, ValuePart &&res) {
    fp80_push(std::move(a));
    ASM(FABS);
    fp80_pop(res);
  }
  void fp80_cmp(kir::CmpInst::Predicate pred,
                ValuePart &&lhs,
                ValuePart &&rhs,
                ValuePart &&res);
};

void KirCompilerX64::load_address_of_var_reference(
    AsmReg dst, tpde::AssignmentPartRef ap) {
  auto *global = this->adaptor->global_list[ap.variable_ref_data()];
  const auto sym = global_sym(global);
  assert(sym.valid());
  if (global->isThreadLocal()) {
    // LLVM historically allowed TLS globals to be used as pointers and
    // generate TLS access calls when the pointer is used. This caused
    // problems with coroutines, leading to the addition of the intrinsic
    // llvm.threadlocal.address in 2022; deprecation of the original behavior
    // was considered. Clang now only generates the intrinsic, and other
    // front-ends should do that, too.
    //
    // Here, generating a function call would be highly problematic. This
    // method gets called when allocating/locking ValuePartRefs; it is quite
    // likely that some registers are already fixed at this point. Doing a
    // regular function call would require to spill/move all these values,
    // adding fragile code for a somewhat-deprecated feature. Therefore, we
    // only support access to thread-local variables through the intrinsic.
    TPDE_FATAL("thread-local variable access without intrinsic");
  }
#if TPDE_KIR_COFF // kpp
  // COFF: where code cannot reach the global itself (a dllimport, an
  // extern_weak, MinGW's declared variable), its address is read from the
  // pointer that holds it (coff_indirect_sym).
  if (SymRef indirect = coff_indirect_sym(global); indirect.valid()) {
    ASM(MOV64rm, dst, FE_MEM(FE_IP, 0, FE_NOREG, -1));
    reloc_text(indirect, CompilerConfig::Assembler::R_X64_PC32, text_writer.offset() - 4, -4);
  } else {
    ASM(LEA64rm, dst, FE_MEM(FE_IP, 0, FE_NOREG, -1));
    reloc_text(sym, CompilerConfig::Assembler::R_X64_PC32, text_writer.offset() - 4, -4);
  }
#else
  if (!use_local_access(global)) {
    // mov the ptr from the GOT (kpp: the linker makes it a lea, without a GOT
    // entry, where the symbol is in the file it links)
    ASM(MOV64rm, dst, FE_MEM(FE_IP, 0, FE_NOREG, -1));
    reloc_text(sym, tpde::elf::R_X86_64_REX_GOTPCRELX, text_writer.offset() - 4, -4);
  } else {
    // emit lea with relocation
    ASM(LEA64rm, dst, FE_MEM(FE_IP, 0, FE_NOREG, -1));
    reloc_text(sym, CompilerConfig::Assembler::R_X64_PC32, text_writer.offset() - 4, -4);
  }
#endif
}

tpde::CCAssigner *KirCompilerX64::get_ccassigner(kir::CallingConv::ID cc,
                                                  kir::FunctionType *ft) {
  bool var_arg = ft ? ft->isVarArg() : false;
#if TPDE_KIR_COFF
  // kpp: Windows: the C convention (and fastcc) is Win64's; SysV's is not
  // taken (a SysV callee may change xmm6 to xmm15, which a Win64 function
  // keeps for its caller and saves none of).
  switch (cc) {
  case kir::CallingConv::C:
  case kir::CallingConv::Fast:
  case kir::CallingConv::Win64:
    cc_assigners = tpde::x64::CCAssignerWin64(var_arg);
    return &std::get<tpde::x64::CCAssignerWin64>(cc_assigners);
  default: return nullptr;
  }
#endif
  switch (cc) {
  case kir::CallingConv::C:
  case kir::CallingConv::Fast:
  case kir::CallingConv::X86_64_SysV:
    // On x86-64, fastcc behaves like the C calling convention, which is
    // x86_64_sysvcc.
    cc_assigners = tpde::x64::CCAssignerSysV(var_arg);
    return &std::get<tpde::x64::CCAssignerSysV>(cc_assigners);
  default: return nullptr;
  }
}

void KirCompilerX64::prologue_end(tpde::CCAssigner *cc_assigner) {
  Base::prologue_end(cc_assigner);
#if TPDE_KIR_COFF
  const kir::Function *f = this->adaptor->cur_func;
  if (this->assembler.mingw && f->hasExternalLinkage() &&
      f->getName() == "main") {
    // (X86DAGToDAGISel::emitSpecialCodeForMain: the call before the body)
    SymRef sym = this->assembler.sym_add_undef(
        "__main", tpde::Assembler::SymBinding::GLOBAL);
    generate_call(sym, {}, nullptr);
  }
#endif
}

bool KirCompilerX64::compile_cond_br(const kir::Instruction *inst,
                                      const ValInfo &,
                                      u64) {
  const auto *br = llvm::cast<kir::BranchInst>(inst);
  const auto true_block = adaptor->block_lookup_idx(br->getSuccessor(0));
  const auto false_block = adaptor->block_lookup_idx(br->getSuccessor(1));

  {
    auto [_, cond_ref] = this->val_ref_single(br->getCondition());
    const auto cond_reg = cond_ref.load_to_reg();
    ASM(TEST8ri, cond_reg, 1);
  }

  generate_cond_branch(Jump::jne, true_block, false_block);

  return true;
}

bool KirCompilerX64::compile_inline_asm(const kir::CallBase *call) {
  auto inline_asm = llvm::cast<kir::InlineAsm>(call->getCalledOperand());
  if (inline_asm->getAsmString() == "movq\011%rbx, %rsi\012\011"
                                    "cpuid\012\011"
                                    "xchgq\011%rbx, %rsi\012\011" &&
      (inline_asm->getConstraintString() ==
           "={ax},={si},={cx},={dx},{ax},~{dirflag},~{fpsr},~{flags}" ||
       inline_asm->getConstraintString() ==
           "={ax},={si},={cx},={dx},{ax},{cx},~{dirflag},~{fpsr},~{flags}")) {
    // SPEC hack.
    ValueRef res = this->result_ref(call);
    ValuePartRef ax = res.part(0);
    ValuePartRef si = res.part(1);
    ValuePartRef cx = res.part(2);
    ValuePartRef dx = res.part(3);
    ax.alloc_specific(AsmReg::AX);
    si.alloc_specific(AsmReg::SI);
    cx.alloc_specific(AsmReg::CX);
    dx.alloc_specific(AsmReg::DX);
    {
      auto [src, src_part] = this->val_ref_single(call->getArgOperand(0));
      src_part.reload_into_specific_fixed(AsmReg::AX, 4);
    }
    if (call->arg_size() >= 2) {
      auto [src, src_part] = this->val_ref_single(call->getArgOperand(1));
      src_part.reload_into_specific_fixed(AsmReg::CX, 4);
    }
    ASM(MOV64rr, FE_SI, FE_BX);
    ASM(CPUID);
    ASM(XCHG64rr, FE_SI, FE_BX);
    return true;
  }
  if (inline_asm->getAsmString() == ".byte 0x0f, 0x01, 0xd0" &&
      inline_asm->getConstraintString() ==
          "={ax},={dx},{cx},~{dirflag},~{fpsr},~{flags}") {
    // SPEC hack.
    auto [src, src_part] = this->val_ref_single(call->getArgOperand(0));
    src_part.load_to_specific(AsmReg::CX);
    ValueRef res = this->result_ref(call);
    ValuePartRef ax = res.part(0);
    ValuePartRef dx = res.part(1);
    ax.alloc_specific(AsmReg::AX);
    dx.alloc_specific(AsmReg::DX);
    ASM(XGETBV);
    return true;
  }
  if (inline_asm->getAsmString() == "" &&
      inline_asm->getConstraintString() == "r,~{memory}" &&
      call->getArgOperand(0)->getType()->isPointerTy()) {
    // Rust black_box.
    this->val_ref(call->getArgOperand(0)).part(0).load_to_reg();
    return true;
  }

  if (inline_asm->isAlignStack() || !call->getType()->isVoidTy() ||
      call->arg_size() != 0) {
    return false;
  }

  // (kpp: LLVM's parser of a constraint string, which kir keeps as text)
  auto constraints =
      llvm::InlineAsm::ParseConstraints(inline_asm->getConstraintString());
  for (const llvm::InlineAsm::ConstraintInfo &ci : constraints) {
    if (ci.Type != llvm::InlineAsm::isClobber) {
      continue;
    }
    for (const auto &code : ci.Codes) {
      if (code != "{memory}" && code != "{dirflag}" && code != "{fpsr}" &&
          code != "{flags}") {
        return false;
      }
    }
  }

  if (inline_asm->getAsmString().empty()) {
    return true;
  } else if (inline_asm->getAsmString() == "int3") {
    // SPEC hack.
    ASM(INT3);
    return true;
  } else if (inline_asm->getAsmString() == "nop") {
    // kpp: as LLVM writes it.
    this->text_writer.ensure_space(1);
    *this->text_writer.cur_ptr()++ = 0x90;
    return true;
  } else if (inline_asm->getAsmString() == "pause") {
    // kpp: a spin loop's hint (std::atomic waits, the stdlib's spin locks):
    // F3 90, which fadec's tables do not name.
    this->text_writer.ensure_space(2);
    *this->text_writer.cur_ptr()++ = 0xf3;
    *this->text_writer.cur_ptr()++ = 0x90;
    return true;
  }

  // TODO: handle inline assembly that actually does something
  return false;
}

bool KirCompilerX64::compile_icmp(const kir::Instruction *inst,
                                   const ValInfo &val_info,
                                   u64) {
  const auto *cmp = llvm::cast<kir::ICmpInst>(inst);
  auto *cmp_ty = cmp->getOperand(0)->getType();
  if (cmp_ty->isVectorTy()) {
    return KirCompilerBase::compile_icmp_vector(inst, val_info, 0);
  }
  assert(cmp_ty->isIntegerTy() || cmp_ty->isPointerTy());
  u32 int_width = 64;
  if (cmp_ty->isIntegerTy()) {
    int_width = cmp_ty->getIntegerBitWidth();
  }

  Jump jump;
  bool is_signed = false;
  switch (cmp->getPredicate()) {
    using enum kir::CmpInst::Predicate;
  case ICMP_EQ: jump = Jump::je; break;
  case ICMP_NE: jump = Jump::jne; break;
  case ICMP_UGT: jump = Jump::ja; break;
  case ICMP_UGE: jump = Jump::jae; break;
  case ICMP_ULT: jump = Jump::jb; break;
  case ICMP_ULE: jump = Jump::jbe; break;
  case ICMP_SGT:
    jump = Jump::jg;
    is_signed = true;
    break;
  case ICMP_SGE:
    jump = Jump::jge;
    is_signed = true;
    break;
  case ICMP_SLT:
    jump = Jump::jl;
    is_signed = true;
    break;
  case ICMP_SLE:
    jump = Jump::jle;
    is_signed = true;
    break;
  default: TPDE_UNREACHABLE("invalid icmp predicate");
  }

  const kir::BranchInst *fuse_br = nullptr;
  const kir::Instruction *fuse_ext = nullptr;

  bool single_use = cmp->hasNUses(1);
  const kir::Instruction *next = cmp->getNextNode();
  if (
      auto *br = llvm::dyn_cast<kir::BranchInst>(next);
      br && br->isConditional() && br->getCondition() == cmp
  ) {
    fuse_br = br;
  } else if (single_use && cmp->getSingleUser() == next) {
    if (llvm::isa<kir::ZExtInst, kir::SExtInst>(next) &&
        next->getType()->getIntegerBitWidth() <= 64) {
      fuse_ext = next;
    }
  }

  auto lhs = this->val_ref(cmp->getOperand(0));
  auto rhs = this->val_ref(cmp->getOperand(1));

  if (int_width > 64) {
    assert(int_width <= 128);
    // for 128 bit compares, we need to swap the operands sometimes
    if ((jump == Jump::ja) || (jump == Jump::jbe) || (jump == Jump::jle) ||
        (jump == Jump::jg)) {
      std::swap(lhs, rhs);
      jump = swap_jump(jump);
    }

    auto rhs_lo = rhs.part(0);
    auto rhs_hi = rhs.part(1);
    auto lhs_hi = lhs.part(1);
    if (int_width < 128) {
      lhs_hi = std::move(lhs_hi).into_extended(is_signed, int_width - 64, 64);
      rhs_hi = std::move(rhs_hi).into_extended(is_signed, int_width - 64, 64);
    }
    lhs_hi = std::move(lhs_hi).into_temporary();
    auto rhs_reg_lo = rhs_lo.load_to_reg();
    auto rhs_reg_hi = rhs_hi.cur_reg_or_load();

    // Compare the ints using carried subtraction
    if ((jump == Jump::je) || (jump == Jump::jne)) {
      // for eq,neq do something a bit quicker
      auto lhs_lo = lhs.part(0).into_temporary();
      ASM(XOR64rr, lhs_lo.cur_reg(), rhs_reg_lo);
      ASM(XOR64rr, lhs_hi.cur_reg(), rhs_reg_hi);
      ASM(OR64rr, lhs_lo.cur_reg(), lhs_hi.cur_reg());
    } else {
      auto lhs_lo = lhs.part(0);
      auto lhs_reg_lo = lhs_lo.load_to_reg();
      ASM(CMP64rr, lhs_reg_lo, rhs_reg_lo);
      ASM(SBB64rr, lhs_hi.cur_reg(), rhs_reg_hi);
    }
  } else {
    ValuePartRef lhs_op = lhs.part(0);
    ValuePartRef rhs_op = rhs.part(0);

    if (lhs_op.is_const() && !rhs_op.is_const()) {
      std::swap(lhs_op, rhs_op);
      jump = swap_jump(jump);
    }

    if (int_width < 8 || (int_width & (int_width - 1))) {
      // We could handle comparisons of integers <32 bit against zero with
      // TESTri. They occur very rarely and are not worth the effort.
      unsigned ext_bits = tpde::util::align_up(int_width, 32);
      lhs_op = std::move(lhs_op).into_extended(is_signed, int_width, ext_bits);
      rhs_op = std::move(rhs_op).into_extended(is_signed, int_width, ext_bits);
      int_width = ext_bits;
    }

    // We can do comparisons against small immediates more efficiently.
    i64 rhs_val = rhs_op.is_const() ? rhs_op.const_data()[0] : 0;
    if (rhs_op.is_const() && (int_width <= 32 || i32(rhs_val) == rhs_val)) {
      // Comparison of 8/16/32/64-bit can use CMPmi. Only do so if the value
      // doesn't reside in a register.
      if (lhs_op.has_assignment()) {
        tpde::AssignmentPartRef ap = lhs_op.assignment();
        if (!ap.register_valid() && ap.stack_valid()) {
          FeMem mem = FE_MEM(FE_BP, 0, FE_NOREG, ap.frame_off());
          switch (int_width) {
          case 8: ASM(CMP8mi, mem, i8(rhs_val)); goto done_compare;
          case 16: ASM(CMP16mi, mem, i16(rhs_val)); goto done_compare;
          case 32: ASM(CMP32mi, mem, i32(rhs_val)); goto done_compare;
          case 64: ASM(CMP64mi, mem, rhs_val); goto done_compare;
          default: TPDE_UNREACHABLE("impossible int bit width");
          }
        }
      }

      auto lhs_reg = lhs_op.has_reg() ? lhs_op.cur_reg() : lhs_op.load_to_reg();
      if (rhs_val == 0) {
        // Comparison of register with zero is TESTrr/TESTri.
        switch (int_width) {
        case 8: ASM(TEST8rr, lhs_reg, lhs_reg); break;
        case 16: ASM(TEST16rr, lhs_reg, lhs_reg); break;
        case 32: ASM(TEST32rr, lhs_reg, lhs_reg); break;
        case 64: ASM(TEST64rr, lhs_reg, lhs_reg); break;
        default: TPDE_UNREACHABLE("impossible int bit width");
        }
      } else {
        // Comparison of 8/16/32/64-bit is CMPri.
        switch (int_width) {
        case 8: ASM(CMP8ri, lhs_reg, i8(rhs_val)); break;
        case 16: ASM(CMP16ri, lhs_reg, i16(rhs_val)); break;
        case 32: ASM(CMP32ri, lhs_reg, i32(rhs_val)); break;
        case 64: ASM(CMP64ri, lhs_reg, rhs_val); break;
        default: TPDE_UNREACHABLE("impossible int bit width");
        }
      }
    } else {
      auto lhs_reg = lhs_op.has_reg() ? lhs_op.cur_reg() : lhs_op.load_to_reg();
      auto rhs_reg = rhs_op.has_reg() ? rhs_op.cur_reg() : rhs_op.load_to_reg();
      switch (int_width) {
      case 8: ASM(CMP8rr, lhs_reg, rhs_reg); break;
      case 16: ASM(CMP16rr, lhs_reg, rhs_reg); break;
      case 32: ASM(CMP32rr, lhs_reg, rhs_reg); break;
      case 64: ASM(CMP64rr, lhs_reg, rhs_reg); break;
      default: TPDE_UNREACHABLE("impossible int bit width");
      }
    }

  done_compare:;
  }

  // No need for set_preserve_flags; we don't call helpers that could
  // potentially clobber them.

  // ref-count, otherwise phi assignment will think that value is still used
  lhs.reset();
  rhs.reset();

  if (fuse_br) {
    if (!single_use) {
      (void)result_ref(cmp); // ref-count for branch
      generate_raw_set(
          jump, result_ref(cmp).part(0).alloc_reg(), /*zext=*/false);
    }
    auto true_block = adaptor->block_lookup_idx(fuse_br->getSuccessor(0));
    auto false_block = adaptor->block_lookup_idx(fuse_br->getSuccessor(1));
    generate_cond_branch(jump, true_block, false_block);
    this->adaptor->inst_set_fused(fuse_br, true);
  } else if (fuse_ext) {
    auto [_, res_ref] = result_ref_single(fuse_ext);
    if (llvm::isa<kir::ZExtInst>(fuse_ext)) {
      generate_raw_set(jump, res_ref.alloc_reg(), /*zext=*/true);
    } else {
      generate_raw_mask(jump, res_ref.alloc_reg());
    }
    this->adaptor->inst_set_fused(fuse_ext, true);
  } else {
    auto [_, res_ref] = result_ref_single(cmp);
    generate_raw_set(jump, res_ref.alloc_reg(), /*zext=*/false);
  }

  return true;
}

void KirCompilerX64::compile_i32_cmp_zero(AsmReg reg,
                                           kir::CmpInst::Predicate pred) {
  ASM(TEST64rr, reg, reg);
  switch (pred) {
  case kir::CmpInst::ICMP_EQ: ASM(SETZ8r, reg); break;
  case kir::CmpInst::ICMP_NE: ASM(SETNZ8r, reg); break;
  case kir::CmpInst::ICMP_SGT: ASM(SETG8r, reg); break;
  case kir::CmpInst::ICMP_SGE: ASM(SETGE8r, reg); break;
  case kir::CmpInst::ICMP_SLT: ASM(SETL8r, reg); break;
  case kir::CmpInst::ICMP_SLE: ASM(SETLE8r, reg); break;
  case kir::CmpInst::ICMP_UGT: ASM(SETA8r, reg); break;
  case kir::CmpInst::ICMP_UGE: ASM(SETNC8r, reg); break;
  case kir::CmpInst::ICMP_ULT: ASM(SETC8r, reg); break;
  case kir::CmpInst::ICMP_ULE: ASM(SETBE8r, reg); break;
  default: TPDE_UNREACHABLE("invalid icmp_zero predicate");
  }
  ASM(MOVZXr32r8, reg, reg);
}

KirCompilerX64::GenericValuePart::Expr
    KirCompilerX64::create_addr_for_alloca(tpde::AssignmentPartRef ap) {
  return GenericValuePart::Expr{AsmReg::BP, ap.variable_stack_off()};
}

void KirCompilerX64::create_helper_call(std::span<IRValueRef> args,
                                         ValueRef *result,
                                         SymRef sym) {
  tpde::util::SmallVector<CallArg, 8> arg_vec{};
  for (auto arg : args) {
    arg_vec.push_back(CallArg{arg});
  }

  generate_call(sym, arg_vec, result);

  // kpp: Win64's library functions take a value wider than 8 bytes (i128,
  // fp128) by pointer and return i128 in xmm0, unlike a function the IR
  // calls: the function goes to LLVM.
  if (tpde::x64::is_win64(*this->cc_info)) {
    bool wide = result && (result->assignment()->part_count > 1 ||
                           result->part(0).part_size() > 8);
    for (auto arg : args) {
      auto parts = this->val_parts(arg);
      wide |= parts.count() > 1 || parts.size_bytes(0) > 8;
    }
    if (wide) {
      this->adaptor->func_unsupported = true;
    }
  }
}

bool KirCompilerX64::handle_intrin(const kir::IntrinsicInst *inst) {
  const auto intrin_id = inst->getIntrinsicID();
  switch (intrin_id) {
  case kir::Intrinsic::vastart: {
    if (tpde::x64::is_win64(*this->cc_info)) {
      // kpp: Win64: the list is a pointer to the first argument past the
      // fixed ones (prologue_begin put the registers' in the shadow space).
      auto [_, list_ref] = this->val_ref_single(inst->getOperand(0));
      ScratchReg scratch{this};
      auto list_reg = list_ref.load_to_reg();
      auto tmp_reg = scratch.alloc_gp();
      ASM(LEA64rm, tmp_reg, FE_MEM(FE_BP, 0, FE_NOREG, (i32)var_arg_stack_off));
      ASM(MOV64mr, FE_MEM(list_reg, 0, FE_NOREG, 0), tmp_reg);
      return true;
    }
    auto [_, list_ref] = this->val_ref_single(inst->getOperand(0));
    ScratchReg scratch1{this};
    auto list_reg = list_ref.load_to_reg();
    auto tmp_reg = scratch1.alloc_gp();

    u64 combined_off = (((static_cast<u64>(vec_arg_count) * 16) + 48) << 32) |
                       (static_cast<u64>(scalar_arg_count) * 8);
    ASM(MOV64ri, tmp_reg, combined_off);
    ASM(MOV64mr, FE_MEM(list_reg, 0, FE_NOREG, 0), tmp_reg);

    assert(-static_cast<i32>(reg_save_frame_off) < 0);
    ASM(LEA64rm, tmp_reg, FE_MEM(FE_BP, 0, FE_NOREG, -(i32)reg_save_frame_off));
    ASM(MOV64mr, FE_MEM(list_reg, 0, FE_NOREG, 16), tmp_reg);

    ASM(LEA64rm, tmp_reg, FE_MEM(FE_BP, 0, FE_NOREG, (i32)var_arg_stack_off));
    ASM(MOV64mr, FE_MEM(list_reg, 0, FE_NOREG, 8), tmp_reg);
    return true;
  }
  case kir::Intrinsic::vacopy: {
    auto [dst_vr, dst_ref] = this->val_ref_single(inst->getOperand(0));
    auto [src_vr, src_ref] = this->val_ref_single(inst->getOperand(1));
    if (tpde::x64::is_win64(*this->cc_info)) {
      // kpp: Win64's list is one pointer.
      ScratchReg scratch{this};
      const auto src_reg = src_ref.load_to_reg();
      const auto dst_reg = dst_ref.load_to_reg();
      const auto tmp_reg = scratch.alloc_gp();
      ASM(MOV64rm, tmp_reg, FE_MEM(src_reg, 0, FE_NOREG, 0));
      ASM(MOV64mr, FE_MEM(dst_reg, 0, FE_NOREG, 0), tmp_reg);
      return true;
    }

    ScratchReg scratch{this};
    const auto src_reg = src_ref.load_to_reg();
    const auto dst_reg = dst_ref.load_to_reg();

    const auto tmp_reg = scratch.alloc(CompilerConfig::FP_BANK);
    ASM(SSE_MOVDQUrm, tmp_reg, FE_MEM(src_reg, 0, FE_NOREG, 0));
    ASM(SSE_MOVDQUmr, FE_MEM(dst_reg, 0, FE_NOREG, 0), tmp_reg);

    ASM(SSE_MOVQrm, tmp_reg, FE_MEM(src_reg, 0, FE_NOREG, 16));
    ASM(SSE_MOVQmr, FE_MEM(dst_reg, 0, FE_NOREG, 16), tmp_reg);
    return true;
  }
  case kir::Intrinsic::stacksave: {
    ValuePartRef res{this, CompilerConfig::GP_BANK};
    ASM(MOV64rr, res.alloc_reg(), FE_SP);
    this->result_ref(inst).part(0).set_value(std::move(res));
    return true;
  }
  case kir::Intrinsic::stackrestore: {
    auto [val_vr, val_ref] = this->val_ref_single(inst->getOperand(0));
    auto val_reg = val_ref.load_to_reg();
    ASM(MOV64rr, FE_SP, val_reg);
    return true;
  }
  case kir::Intrinsic::x86_addcarry_64: {
    auto cin = this->val_ref(inst->getOperand(0));
    auto lhs = this->val_ref(inst->getOperand(1));
    auto rhs = this->val_ref(inst->getOperand(2));
    auto res = this->result_ref(inst);
    this->encode_addcarry64(
        cin.part(0), lhs.part(0), rhs.part(0), res.part(0), res.part(1));
    return true;
  }
  case kir::Intrinsic::x86_subborrow_64: {
    auto cin = this->val_ref(inst->getOperand(0));
    auto lhs = this->val_ref(inst->getOperand(1));
    auto rhs = this->val_ref(inst->getOperand(2));
    auto res = this->result_ref(inst);
    this->encode_subborrow64(
        cin.part(0), lhs.part(0), rhs.part(0), res.part(0), res.part(1));
    return true;
  }
  case kir::Intrinsic::x86_sse42_crc32_64_64: {
    auto [rhs_vr, rhs_ref] = this->val_ref_single(inst->getOperand(1));
    auto res = this->val_ref(inst->getOperand(0)).part(0).into_temporary();
    ASM(CRC32_64rr, res.cur_reg(), rhs_ref.load_to_reg());
    this->result_ref(inst).part(0).set_value(std::move(res));
    return true;
  }
  case kir::Intrinsic::returnaddress: {
    ValuePartRef res{this, CompilerConfig::GP_BANK};
    res.alloc_reg();
    auto op = llvm::cast<kir::ConstantInt>(inst->getOperand(0));
    if (op->isZero()) {
      ASM(MOV64rm, res.cur_reg(), FE_MEM(FE_BP, 0, FE_NOREG, 8));
    } else {
      ASM(XOR32rr, res.cur_reg(), res.cur_reg());
    }
    this->result_ref(inst).part(0).set_value(std::move(res));
    return true;
  }
  case kir::Intrinsic::frameaddress: {
    ValuePartRef res{this, CompilerConfig::GP_BANK};
    res.alloc_reg();
    auto op = llvm::cast<kir::ConstantInt>(inst->getOperand(0));
    if (op->isZero()) {
      ASM(MOV64rr, res.cur_reg(), FE_BP);
    } else {
      ASM(XOR32rr, res.cur_reg(), res.cur_reg());
    }
    this->result_ref(inst).part(0).set_value(std::move(res));
    return true;
  }
  case kir::Intrinsic::x86_sse2_pause: ASM(PAUSE); return true;
  default: return false;
  }
}

void KirCompilerX64::fp80_assign_arg(tpde::CCAssigner *cc_assigner,
                                      IRValueRef arg) {
  auto [vr, vpr] = result_ref_single(arg);
  assert(vr.assignment()->part_count == 1);
  tpde::CCAssignment cca{.align = 16, .bank = tpde::RegBank(-2), .size = 16};
  cc_assigner->assign_arg(cca);
  prologue_assign_arg_part(std::move(vpr), cca);
}

void KirCompilerX64::fp80_push(ValuePart &&value) {
  if (value.has_assignment()) {
    spill(value.assignment());
    ASM(FLDm80, FE_MEM(FE_BP, 0, FE_NOREG, value.assignment().frame_off()));
  } else {
    assert(value.is_const());
    std::span<const u64> data = value.const_data();
    assert(data.size() == 2);
    if (data[0] == 0 && data[1] == 0) {
      ASM(FLDZ);
    } else if (data[0] == 0x8000'0000'0000'0000 && data[1] == 0x3fff) {
      ASM(FLD1);
    } else {
      std::span<const u8> raw{reinterpret_cast<const u8 *>(data.data()), 10};
      // TODO: deduplicate/pool constants?
      tpde::SecRef rodata =
          this->assembler.get_default_section(tpde::SectionKind::ReadOnly);
      tpde::SymRef sym = this->assembler.sym_def_data(
          rodata, "", raw, 16, tpde::Assembler::SymBinding::LOCAL);
      ASM(FLDm80, FE_MEM(FE_IP, 0, FE_NOREG, -1));
      this->reloc_text(
          sym, CompilerConfig::Assembler::R_X64_PC32, this->text_writer.offset() - 4, -4);
    }
  }
  value.reset(this);
}

void KirCompilerX64::fp80_cmp(kir::CmpInst::Predicate pred,
                               ValuePart &&lhs,
                               ValuePart &&rhs,
                               ValuePart &&res) {
  using enum kir::CmpInst::Predicate;
  bool swap = false;
  switch (pred) {
  case FCMP_OLT: swap = true, pred = FCMP_OGT; break;
  case FCMP_UGE: swap = true, pred = FCMP_ULE; break;
  case FCMP_OLE: swap = true, pred = FCMP_OGE; break;
  case FCMP_UGT: swap = true, pred = FCMP_ULT; break;
  default: break;
  }

  fp80_push(std::move(swap ? lhs : rhs));
  fp80_push(std::move(swap ? rhs : lhs));
  ASM(FUCOMIPrr, FE_ST(0), FE_ST(1));
  ASM(FSTPr, FE_ST(0));
  AsmReg dst = res.alloc_reg(this);
  ScratchReg tmp{this};
  switch (pred) {
  case kir::CmpInst::FCMP_OEQ:
    ASM(SETNP8r, tmp.alloc_gp());
    ASM(SETZ8r, dst);
    ASM(AND8rr, dst, tmp.cur_reg());
    break;
  case kir::CmpInst::FCMP_UNE:
    ASM(SETP8r, tmp.alloc_gp());
    ASM(SETNZ8r, dst);
    ASM(OR8rr, dst, tmp.cur_reg());
    break;
  case kir::CmpInst::FCMP_OGT: ASM(SETA8r, dst); break;
  case kir::CmpInst::FCMP_ULE: ASM(SETBE8r, dst); break;
  case kir::CmpInst::FCMP_OGE: ASM(SETNC8r, dst); break;
  case kir::CmpInst::FCMP_ULT: ASM(SETC8r, dst); break;
  case kir::CmpInst::FCMP_ORD: ASM(SETNP8r, dst); break;
  case kir::CmpInst::FCMP_UNO: ASM(SETP8r, dst); break;
  case kir::CmpInst::FCMP_ONE: ASM(SETNZ8r, dst); break;
  case kir::CmpInst::FCMP_UEQ: ASM(SETZ8r, dst); break;
  default: TPDE_UNREACHABLE("unexpected fcmp predicate");
  }
}

void KirCompilerX64::fp80_from_int(bool sign,
                                    bool is64,
                                    ValuePart &&src,
                                    ValuePart &&dst) {
  FeMem dst_stack_slot = spill_slot_op(dst, true);
  FeMem src_stack_slot;
  if (!sign && !is64) {
    ValuePart tmp = std::move(src).into_extended(this, false, 32, 64);
    src.reset(this);
    src = std::move(tmp);
  }
  if (src.has_assignment()) {
    src_stack_slot = spill_slot_op(src, false);
  } else {
    // Temporarily reuse the spill slot of dst.
    if (sign && !is64) {
      ASM(MOV32mr, dst_stack_slot, src.cur_reg());
    } else {
      ASM(MOV64mr, dst_stack_slot, src.cur_reg());
    }
    src_stack_slot = dst_stack_slot;
  }
  if (sign && !is64) {
    ASM(FILDm32, src_stack_slot);
  } else {
    ASM(FILDm64, src_stack_slot);
  }
  if (!sign && is64) {
    // Add 2**64 if the value is negative.
    src = std::move(src).into_temporary(this);
    ASM(SHR64ri, src.cur_reg(), 63);
    ScratchReg tmp{this};
    AsmReg tmp_reg = tmp.alloc_gp();
    ASM(LEA64rm, tmp_reg, FE_MEM(FE_IP, 0, FE_NOREG, -1));
    // Pair of float: first float is zero, second float is 2**64.
    static constexpr u64 num = 0x5f80'0000'0000'0000;
    std::span<const u8> raw{reinterpret_cast<const u8 *>(&num), 8};
    // TODO: deduplicate/pool constants?
    tpde::SecRef rodata =
        this->assembler.get_default_section(tpde::SectionKind::ReadOnly);
    tpde::SymRef sym = this->assembler.sym_def_data(
        rodata, "", raw, 8, tpde::Assembler::SymBinding::LOCAL);
    this->reloc_text(
        sym, CompilerConfig::Assembler::R_X64_PC32, this->text_writer.offset() - 4, -4);
    ASM(FADDm32, FE_MEM(tmp_reg, 4, src.cur_reg(), 0));
  }
  fp80_pop(dst);
}

void KirCompilerX64::fp80_to_int(bool sign,
                                  bool is64,
                                  ValuePart &&src,
                                  ValuePart &&dst) {
  fp80_push(std::move(src));
  if (!sign && is64) {
    ASM(FLDm32, FE_MEM(FE_IP, 0, FE_NOREG, -1));
    static constexpr u32 num = 0x5f00'0000; // Float 2**63.
    std::span<const u8> raw{reinterpret_cast<const u8 *>(&num), 4};
    // TODO: deduplicate/pool constants?
    tpde::SecRef rodata =
        this->assembler.get_default_section(tpde::SectionKind::ReadOnly);
    tpde::SymRef sym = this->assembler.sym_def_data(
        rodata, "", raw, 4, tpde::Assembler::SymBinding::LOCAL);
    this->reloc_text(
        sym, CompilerConfig::Assembler::R_X64_PC32, this->text_writer.offset() - 4, -4);
    AsmReg dst_reg = dst.alloc_reg(this);
    ASM(XOR32rr, dst_reg, dst_reg);
    ASM(FUCOMIr, FE_ST(1));
    ASM(SETBE8r, dst_reg);
    ASM(FLDZ);
    ASM(FCMOVBEr, FE_ST(1));
    ASM(FSTPr, FE_ST(1));
    ASM(FSUBPrr, FE_ST(1), FE_ST(0));
  }
  i32 stcw_slot = allocate_stack_slot(4);
  {
    ASM(FSTCWm, FE_MEM(FE_BP, 0, FE_NOREG, stcw_slot));
    ScratchReg tmp{this};
    ASM(MOVZXr32m16, tmp.alloc_gp(), FE_MEM(FE_BP, 0, FE_NOREG, stcw_slot));
    ASM(OR32ri, tmp.cur_reg(), 0xc00);
    ASM(MOV16mr, FE_MEM(FE_BP, 0, FE_NOREG, stcw_slot + 2), tmp.cur_reg());
    ASM(FLDCWm, FE_MEM(FE_BP, 0, FE_NOREG, stcw_slot + 2));
  }
  if (sign) {
    if (!is64) {
      ASM(FISTPm32, spill_slot_op(dst, true));
    } else {
      ASM(FISTPm64, spill_slot_op(dst, true));
    }
  } else {
    i32 tmp_slot = allocate_stack_slot(8);
    ASM(FISTPm64, FE_MEM(FE_BP, 0, FE_NOREG, tmp_slot));
    if (!is64) {
      ASM(MOV32rm, dst.alloc_reg(this), FE_MEM(FE_BP, 0, FE_NOREG, tmp_slot));
    } else {
      ASM(SHL64ri, dst.cur_reg(), 63);
      ASM(XOR64rm, dst.cur_reg(), FE_MEM(FE_BP, 0, FE_NOREG, tmp_slot));
    }
    free_stack_slot(tmp_slot, 8);
  }
  ASM(FLDCWm, FE_MEM(FE_BP, 0, FE_NOREG, stcw_slot));
  free_stack_slot(stcw_slot, 2);
}

#if TPDE_KIR_COFF
} // namespace as_coff

std::unique_ptr<KirCompiler> create_compiler_coff(bool mingw) {
  // (kir's modules for Windows have x86-64's data layout too, kir::DataLayout)
  auto adaptor = std::make_unique<KirAdaptor>();
  adaptor->coff = true;
  auto compiler = std::make_unique<as_coff::KirCompilerX64>(std::move(adaptor));
  compiler->assembler.mingw = mingw;
  compiler->chkstk_name = mingw ? "___chkstk_ms" : "__chkstk";
  compiler->assembler.time_stamp = !mingw; // (as LLVM's objects for link.exe /INCREMENTAL, kpp's backend.cpp)
  return compiler;
}
#else
} // namespace as_elf

std::unique_ptr<KirCompiler> create_compiler() {
  // (kpp: kir's modules have x86-64 Linux's data layout, kir::DataLayout)
  auto adaptor = std::make_unique<KirAdaptor>();
  return std::make_unique<as_elf::KirCompilerX64>(std::move(adaptor));
}
#endif

} // namespace tpde_kir::x64
