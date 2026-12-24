// SPDX-FileCopyrightText: 2025 Contributors to TPDE <https://tpde.org>
//
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
#pragma once

#include <ranges>

#include <llvm/ADT/DenseMap.h>
#include <llvm/ADT/STLExtras.h>
#include <llvm/ADT/SmallVector.h>
#include "Kir/Kir.hpp"
#include <llvm/Support/raw_ostream.h>

#include "base.hpp"
#include "tpde/RegisterFile.hpp"
#include "tpde/ValLocalIdx.hpp"
#include "tpde/base.hpp"
#include "tpde/util/SmallVector.hpp"
#include "tpde/util/misc.hpp"

namespace tpde_kir {

// kpp: an instruction's value number is kir::Instruction::number, a block's
// kir::BasicBlock::number (tpde-llvm keeps them in bytes of LLVM's objects).
inline u32 &val_idx_for_inst(kir::Instruction *inst) { return inst->number; }

inline u32 val_idx_for_inst(const kir::Instruction *inst) {
  return inst->number;
}

// the basic types we handle, the actual compiler can figure out the parts
enum class LLVMBasicValType : u8 {
  invalid,
  none,
  i1, ///< Pseudo-type for i1, not used for values, only as vector element type.
  i8,
  i16,
  i32,
  i64,
  ptr,
  i128,
  f32,
  f64,
  f128,
  f80, ///< x86_fp80

  v8i8,
  v16i8,
  v4i16,
  v8i16,
  v2i32,
  v4i32,
  v2i64,
  v2f32,
  v4f32,
  v2f64,

  // i1 vectors are special. We always represent them in their bit-compact form.
  v8i1,  ///< <N x i1> for 0 < N <= 8; stored like an i8
  v16i1, ///< <N x i1> for 8 < N <= 16; stored like an i16
  v32i1, ///< <N x i1> for 16 < N <= 32; stored like an i32
  v64i1, ///< <N x i1> for 32 < N <= 64; stored like an i64

  complex, ///< Complex escape type

  max
};

/// Decompose vector type into element count and element type.
static constexpr std::pair<unsigned, LLVMBasicValType>
    basic_ty_vector_info(LLVMBasicValType bvt) {
  switch (bvt) {
    using enum LLVMBasicValType;
  case v8i8: return {8, i8};
  case v16i8: return {16, i8};
  case v4i16: return {4, i16};
  case v8i16: return {8, i16};
  case v2i32: return {2, i32};
  case v4i32: return {4, i32};
  case v2i64: return {2, i64};
  case v2f32: return {2, f32};
  case v4f32: return {4, f32};
  case v2f64: return {2, f64};
  case v8i1: return {8, i1};
  case v16i1: return {16, i1};
  case v32i1: return {32, i1};
  case v64i1: return {64, i1};
  default: TPDE_UNREACHABLE("cannot get vector element count of scalar type");
  }
}

union LLVMComplexPart {
  static constexpr u16 MaxLength = UINT16_MAX;

  struct {
    /// Type of the part.
    LLVMBasicValType type;
    /// In-memory size in bytes, e.g. 3 for i24.
    u8 size;
    /// Padding after the part for the in-memory layout.
    u8 pad_after : 7;
    /// Whether the part begins a new LLVM value. This is not the case for,
    /// e.g., the second part of i128.
    u8 ends_value : 1;
    /// Nesting depth increase before the part.
    u8 nest_inc : 4;
    /// Nesting depth decrease after the part.
    u8 nest_dec : 4;
  } part;

  struct {
    /// Number of parts following.
    u16 num_parts;

    /// Indicates that our type layout is incompatible with LLVM's layout.
    /// Example: we scalarize <1 x i8>, but LLVM-AArch64 widens to <8 x i8>.
    bool incompatible_layout : 1;

    /// At least one part has an invalid type.
    bool invalid : 1;
  } desc;

  LLVMComplexPart()
      : desc{.num_parts = 0, .incompatible_layout = false, .invalid = false} {}

  LLVMComplexPart(LLVMBasicValType type, u8 size, bool ends_value = true)
      : part{.type = type,
             .size = size,
             .pad_after = 0,
             .ends_value = ends_value,
             .nest_inc = 0,
             .nest_dec = 0} {}
};

static_assert(sizeof(LLVMComplexPart) == 4);

struct KirAdaptor {
  using IRValueRef = const kir::Value *;
  using IRInstRef = const kir::Instruction *;
  using IRBlockRef = u32;
  using IRFuncRef = kir::Function *;

  static constexpr IRValueRef INVALID_VALUE_REF = nullptr;
  static constexpr IRBlockRef INVALID_BLOCK_REF = static_cast<IRBlockRef>(~0u);
  static constexpr IRFuncRef INVALID_FUNC_REF =
      nullptr; // NOLINT(*-misplaced-const)

  /// Threshold when PHI node operands are sorted. This allows O(log n) access
  /// to the incoming value for a given block, as opposed to O(n). This
  /// threshold is quite large, given that sorting llvm::Use-s is expensive.
  static constexpr unsigned PHINodeSortThreshold = 1024;

  kir::Module *mod = nullptr;

  struct ValInfo {
    LLVMBasicValType type;
    bool fused;
    u32 complex_part_tys_idx;
  };

  struct BlockAux {
    u32 aux1;
    u32 aux2;
    /// kpp: the block's first instruction that is not a phi (null: none).
    kir::Instruction *phi_end;
  };

  struct BlockInfo {
    kir::BasicBlock *block;
    BlockAux aux;
  };

  /// Value info. Values are numbered in the following order:
  /// - 0..<arg_idx_end: Arguments
  /// - arg_idx_end..: Instructions
  tpde::util::SmallVector<ValInfo, 128> values;
  /// Globals by value index: the module's global variables, then its
  /// aliases, then its functions (kpp: a global's index is computed from its
  /// place in the module's list of its kind, global_idx, not looked up).
  llvm::SmallVector<const kir::GlobalValue *, 0> global_list;
  u32 alias_base = 0, function_base = 0;
  tpde::util::SmallVector<LLVMComplexPart, 32> complex_part_types;
  /// Map from complex type to the lowered type.
  llvm::DenseMap<const kir::Type *, std::pair<LLVMBasicValType, u32>>
      complex_type_map;

  // helpers for faster lookup
  tpde::util::SmallVector<const kir::AllocaInst *, 16>
      initial_stack_slot_indices;

  kir::Function *cur_func = nullptr;
  bool func_unsupported = false;
  bool func_has_dynamic_alloca = false;
  /// kpp: whether the compiler writes COFF (Windows'): an invoke is no
  /// dynamic alloca there (handle_inst_in_block).
  bool coff = false;

  tpde::util::SmallVector<BlockInfo, 128> blocks;
  tpde::util::SmallVector<u32, 256> block_succ_indices;
  tpde::util::SmallVector<std::pair<u32, u32>, 128> block_succ_ranges;

  /// kpp: Windows' funclets (SEH's, __C_specific_handler's: cleanups alone are
  /// funclets, a catchpad's block is the parent's code). A funclet is a
  /// cleanuppad's block and every block its normal edges reach (br, switch);
  /// each other block, a catchswitch's and a catchpad's too, is the parent's.
  /// funclet_count is the current function's funclets, block_funclets each
  /// block's: 0 the parent, n the n-th cleanuppad in block order (filled for a
  /// function with a cleanuppad alone; empty otherwise).
  u32 funclet_count = 0;
  tpde::util::SmallVector<u32, 128> block_funclets;
  /// kpp: why switch_func left the current function to LLVM where its
  /// exception handling is what TPDE does not take (null: it did not).
  const char *funclet_refusal = nullptr;

  KirAdaptor() = default;

  /// A global's value index (tpde-llvm's global_lookup).
  u32 global_idx(const kir::GlobalValue *gv) const {
    switch (gv->getValueID()) {
    case kir::Value::GlobalVariableVal: return gv->index;
    case kir::Value::GlobalAliasVal: return alias_base + gv->index;
    default: return function_base + gv->index;
    }
  }

  static constexpr bool TPDE_PROVIDES_HIGHEST_VAL_IDX = true;
  static constexpr bool TPDE_LIVENESS_VISIT_ARGS = true;

  [[nodiscard]] u32 func_count() const { return mod->getFunctionList().size(); }

  [[nodiscard]] auto funcs() const {
    return mod->functions | std::views::filter([](kir::Function *fn) {
             return !fn->isIntrinsic();
           });
  }

  [[nodiscard]] auto funcs_to_compile() const { return funcs(); }

  [[nodiscard]] static std::string_view func_link_name(const IRFuncRef func) {
    return func->getName();
  }

  [[nodiscard]] static bool func_extern(const IRFuncRef func) {
    return func->isDeclarationForLinker();
  }

  [[nodiscard]] static bool func_only_local(const IRFuncRef func) {
    if (!func->hasName() && !func->hasLocalLinkage()) [[unlikely]] {
      TPDE_LOG_WARN("unnamed functions converted to internal linkage");
      return true;
    }
    return func->hasLocalLinkage();
  }

  [[nodiscard]] static bool func_has_weak_linkage(const IRFuncRef func) {
    return func->isWeakForLinker();
  }

  [[nodiscard]] bool cur_needs_unwind_info() const {
    return cur_func->needsUnwindTableEntry();
  }

  [[nodiscard]] bool cur_is_vararg() const { return cur_func->isVarArg(); }

  [[nodiscard]] u32 cur_highest_val_idx() const {
    return values.size() + global_list.size();
  }

  [[nodiscard]] auto cur_args() const {
    return std::span<kir::Argument>(cur_func->args, cur_func->argCount) |
           std::views::transform([](kir::Argument &arg) { return &arg; });
  }

  [[nodiscard]] const auto &cur_static_allocas() const {
    return initial_stack_slot_indices;
  }

  [[nodiscard]] bool cur_has_dynamic_alloca() const {
    return func_has_dynamic_alloca;
  }

  [[nodiscard]] static IRBlockRef cur_entry_block() { return 0; }

  /// kpp: the current function's funclets (Analyzer's layout puts their blocks
  /// after the parent's, each funclet's together).
  [[nodiscard]] u32 cur_funclet_count() const { return funclet_count; }

  /// kpp: the funclet a block is in (0: the parent's code).
  [[nodiscard]] u32 block_funclet(const IRBlockRef block) const {
    return funclet_count ? block_funclets[block] : 0;
  }

  auto cur_blocks() const { return std::views::iota(size_t{0}, blocks.size()); }

  [[nodiscard]] IRBlockRef
      block_lookup_idx(const kir::BasicBlock *block) const {
    return block->number;
  }

  [[nodiscard]] auto block_succs(const IRBlockRef block) const {
    struct BlockRange {
      const IRBlockRef *block_start, *block_end;

      [[nodiscard]] const IRBlockRef *begin() const { return block_start; }

      [[nodiscard]] const IRBlockRef *end() const { return block_end; }
    };

    auto &[start, end] = block_succ_ranges[block];
    return BlockRange{block_succ_indices.data() + start,
                      block_succ_indices.data() + end};
  }

  /// kpp: a block's instructions from one to another (null: the end).
  struct InstIter {
    const kir::Instruction *at;
    const kir::Instruction *operator*() const { return at; }
    InstIter &operator++() {
      at = at->next;
      return *this;
    }
    bool operator==(const InstIter &other) const { return at == other.at; }
    bool operator!=(const InstIter &other) const { return at != other.at; }
  };

  struct InstList {
    const kir::Instruction *first, *last;
    InstIter begin() const { return InstIter{first}; }
    InstIter end() const { return InstIter{last}; }
  };

  [[nodiscard]] InstList block_insts(const IRBlockRef block) const {
    return InstList{blocks[block].aux.phi_end, nullptr};
  }

  [[nodiscard]] InstList block_phis(const IRBlockRef block) const {
    return InstList{blocks[block].block->first, blocks[block].aux.phi_end};
  }

  [[nodiscard]] u32 block_info(const IRBlockRef block) const {
    return blocks[block].aux.aux1;
  }

  void block_set_info(const IRBlockRef block, const u32 aux) {
    blocks[block].aux.aux1 = aux;
  }

  [[nodiscard]] u32 block_info2(const IRBlockRef block) const {
    return blocks[block].aux.aux2;
  }

  void block_set_info2(const IRBlockRef block, const u32 aux) {
    blocks[block].aux.aux2 = aux;
  }

  // kpp: what TPDE's messages name, as kir has it (no local names).
  [[nodiscard]] std::string block_fmt_ref(const IRBlockRef block) const {
    return "%" + std::string(blocks[block].block->label);
  }

  [[nodiscard]] std::string value_fmt_ref(const IRValueRef value) const {
    return value_text(value);
  }

  [[nodiscard]] std::string inst_fmt_ref(const IRInstRef inst) const {
    return value_text(inst);
  }

  /// A value as kpp's messages name it: a global's name, an instruction's
  /// opcode and number, an argument's number.
  static std::string value_text(const kir::Value *value);


  tpde::ValLocalIdx val_local_idx(const IRValueRef v) const {
    // Globals are handled together with constants; so only instructions and
    // arguments have local indices.
    if (auto *arg = llvm::dyn_cast<kir::Argument>(v)) [[unlikely]] {
      return tpde::ValLocalIdx(arg_lookup_idx(arg));
    }
    return tpde::ValLocalIdx(inst_lookup_idx(llvm::cast<kir::Instruction>(v)));
  }

  /// kpp: an instruction's operands as LLVM's would list them for liveness:
  /// its operand list, and a call's callee (kir keeps it apart); blocks are
  /// not values in kir, and liveness skips them in LLVM's list.
  struct OperandIter {
    const kir::Instruction *inst;
    u32 idx;
    const kir::Value *operator*() const {
      return idx < inst->operandCount
                 ? inst->operandList[idx]
                 : static_cast<const kir::CallBase *>(inst)->callee;
    }
    OperandIter &operator++() {
      ++idx;
      return *this;
    }
    bool operator!=(const OperandIter &other) const { return idx != other.idx; }
  };

  struct OperandList {
    const kir::Instruction *inst;
    u32 count;
    OperandIter begin() const { return OperandIter{inst, 0}; }
    OperandIter end() const { return OperandIter{inst, count}; }
  };

  [[nodiscard]] static OperandList inst_operands(const IRInstRef inst) {
    return OperandList{inst,
                       inst->operandCount +
                           (llvm::isa<kir::CallBase>(inst) ? 1u : 0u)};
  }

  /// kpp: a token (a catchswitch's, catchpad's or cleanuppad's) is no value
  /// to TPDE: it has no parts and no assignment, and liveness skips it.
  static bool is_token_inst(const kir::Instruction *inst) {
    const unsigned opcode = inst->getOpcode();
    return opcode == kir::Instruction::CatchSwitch ||
           opcode == kir::Instruction::CatchPad ||
           opcode == kir::Instruction::CleanupPad;
  }

  [[nodiscard]] auto inst_results(const IRInstRef inst) const {
    bool is_void = inst->getType()->isVoidTy() || is_token_inst(inst);
    return std::views::single(inst) | std::views::drop(is_void ? 1 : 0);
  }

  [[nodiscard]] bool
      val_ignore_in_liveness_analysis(const IRValueRef value) const {
    if (auto *inst = llvm::dyn_cast<kir::Instruction>(value)) {
      return is_token_inst(inst); // kpp
    }
    return !llvm::isa<kir::Argument>(value);
  }

  bool val_is_phi(IRValueRef value) const {
    return llvm::isa<kir::PHINode>(value);
  }

  [[nodiscard]] auto val_as_phi(const IRValueRef value) const {
    struct PHIRef {
      const kir::PHINode *phi;
      const KirAdaptor *self;

      [[nodiscard]] u32 incoming_count() const {
        return phi->getNumIncomingValues();
      }

      [[nodiscard]] IRValueRef incoming_val_for_slot(const u32 slot) const {
        return phi->getIncomingValue(slot);
      }

      [[nodiscard]] IRBlockRef incoming_block_for_slot(const u32 slot) const {
        return self->block_lookup_idx(phi->getIncomingBlock(slot));
      }

      [[nodiscard]] IRValueRef
          incoming_val_for_block(const IRBlockRef block) const {
        kir::BasicBlock *bb = self->blocks[block].block;
        u32 idx;
        if (incoming_count() < PHINodeSortThreshold) [[likely]] {
          idx = phi->getBasicBlockIndex(bb); // linear search
        } else {
          idx = std::lower_bound(phi->block_begin(), phi->block_end(), bb) -
                phi->block_begin();
          // NB: indices might differ, a PHI node might have the same incoming
          // pair multiple times for multi-edges.
          assert(phi->getIncomingValue(idx) ==
                 phi->getIncomingValueForBlock(bb));
        }
        return phi->getIncomingValue(idx);
      }
    };

    return PHIRef{
        .phi = llvm::cast<kir::PHINode>(value),
        .self = this,
    };
  }

private:
  static bool is_static_alloca(const kir::AllocaInst *alloca) {
    // Larger allocas need dynamic stack alignment. In future, we might
    // realign the stack at the beginning, but for now, treat them like
    // dynamic allocas.
    // TODO: properly support over-aligned static allocas.
    return alloca->isStaticAlloca();
  }

public:
  [[nodiscard]] u32 val_alloca_size(const IRValueRef value) const {
    const auto *alloca = llvm::cast<kir::AllocaInst>(value);
    assert(alloca->isStaticAlloca());
    const u64 size = *alloca->getAllocationSize(mod->getDataLayout());
    assert(size <= std::numeric_limits<u32>::max());
    return size;
  }

  [[nodiscard]] u32 val_alloca_align(const IRValueRef value) const {
    const auto *alloca = llvm::cast<kir::AllocaInst>(value);
    assert(alloca->isStaticAlloca());
    return alloca->getAlign().value();
  }

  bool cur_arg_is_byval(const u32 idx) const {
    return cur_func->hasParamAttribute(idx, kir::Attribute::AttrKind::ByVal);
  }

  u32 cur_arg_byval_align(const u32 idx) const {
    if (auto param_align = cur_func->getParamStackAlign(idx)) {
      return param_align->value();
    }
    if (auto param_align = cur_func->getParamAlign(idx)) {
      return param_align->value();
    }
    return mod->getDataLayout()
        .getABITypeAlign(cur_func->getParamByValType(idx))
        .value();
  }

  u32 cur_arg_byval_size(const u32 idx) const {
    return mod->getDataLayout().getTypeAllocSize(
        cur_func->getParamByValType(idx));
  }

  bool cur_arg_is_sret(const u32 idx) const {
    return cur_func->hasParamAttribute(idx,
                                       kir::Attribute::AttrKind::StructRet);
  }

  static void start_compile() {}

  static void end_compile() {}

private:
  /// Replace constant expressions with instructions. Returns pair of replaced
  /// value and first inserted instruction. kpp: the instructions go before
  /// ins_before, in its block; the caller counts the replacement's uses.
  std::pair<kir::Value *, kir::Instruction *>
      fixup_constant(kir::Constant *cst, kir::Instruction *ins_before);

  /// Handle instruction during switch_func.
  /// retval = restart from instruction, or nullptr to continue
  kir::Instruction *handle_inst_in_block(kir::Instruction *inst);

  /// kpp: the current function's funclets (block_funclets), for a function
  /// with Windows' pads; false (funclet_refusal says why) where they are what
  /// TPDE does not take, checked before its analysis so that nothing is half
  /// compiled.
  bool analyze_funclets();

public:
  bool switch_func(const IRFuncRef function);

  bool switch_module(kir::Module &mod);

  void reset();

  struct ValueParts {
    LLVMBasicValType bvt;
    const LLVMComplexPart *complex;

    u32 count() const {
      if (bvt != LLVMBasicValType::complex) {
        return KirAdaptor::basic_ty_part_count(bvt);
      }
      return complex->desc.num_parts;
    }

    LLVMBasicValType type(u32 n) const {
      return bvt != LLVMBasicValType::complex ? bvt : complex[n + 1].part.type;
    }

    u32 size_bytes(u32 n) const {
      return KirAdaptor::basic_ty_part_size(type(n));
    }

    tpde::RegBank reg_bank(u32 n) const { return basic_ty_part_bank(type(n)); }
  };

  ValueParts val_parts(const IRValueRef value) {
    if (llvm::isa<kir::Constant>(value)) {
      auto [ty, ty_idx] = lower_type(value->getType());
      if (ty == LLVMBasicValType::complex) {
        return ValueParts{ty, &complex_part_types[ty_idx]};
      }
      return ValueParts{ty, nullptr};
    }
    return val_parts(val_local_idx(value));
  }

  ValueParts val_parts(tpde::ValLocalIdx local_idx) {
    return val_parts(values[u32(local_idx)]);
  }

  ValueParts val_parts(const ValInfo &info) const {
    if (info.type == LLVMBasicValType::complex) {
      unsigned ty_idx = info.complex_part_tys_idx;
      return ValueParts{info.type, &complex_part_types[ty_idx]};
    }
    return ValueParts{info.type, nullptr};
  }

  u32 type_part_count(LLVMBasicValType bvt, u32 complex_part_tys_idx) {
    if (bvt != LLVMBasicValType::complex) [[likely]] {
      return basic_ty_part_count(bvt);
    }
    return this->complex_part_types[complex_part_tys_idx].desc.num_parts;
  }

  [[nodiscard]] bool inst_fused(const IRInstRef inst) const {
    return val_info(inst).fused;
  }

  void inst_set_fused(const IRInstRef value, const bool fused) {
    values[inst_lookup_idx(value)].fused = fused;
  }

  const ValInfo &val_info(const kir::Instruction *inst) const {
    return values[inst_lookup_idx(inst)];
  }

  u32 arg_lookup_idx(const kir::Argument *arg) const {
    return arg->getArgNo();
  }

  [[nodiscard]] u32 inst_lookup_idx(const kir::Instruction *inst) const {
    return val_idx_for_inst(inst);
  }

  // internal helpers
  static unsigned basic_ty_part_size(const LLVMBasicValType ty) {
    switch (ty) {
      using enum LLVMBasicValType;
    case i1:
    case i8:
    case v8i1: return 1;
    case i16:
    case v16i1: return 2;
    case i32:
    case v32i1: return 4;
    case i64:
    case v64i1:
    case ptr:
    case i128: return 8;
    case f32: return 4;
    case f64: return 8;
    case f128: return 16;
    case f80: return 16;
    case v8i8: return 8;
    case v16i8: return 16;
    case v4i16: return 8;
    case v8i16: return 16;
    case v2i32: return 8;
    case v4i32: return 16;
    case v2i64: return 16;
    case v2f32: return 8;
    case v4f32: return 16;
    case v2f64: return 16;
    case complex:
    case invalid:
    case none:
    default: TPDE_UNREACHABLE("invalid basic type");
    }
  }

  static tpde::RegBank basic_ty_part_bank(const LLVMBasicValType ty) {
    switch (ty) {
      using enum LLVMBasicValType;
    case i1:
    case i8:
    case i16:
    case i32:
    case i64:
    case i128:
    case ptr:
    case v8i1:
    case v16i1:
    case v32i1:
    case v64i1: return tpde::RegBank{0};
    case f32:
    case f64:
    case f128:
    case f80: // Register moves: SSE; otherwise spilled.
    case v8i8:
    case v16i8:
    case v4i16:
    case v8i16:
    case v2i32:
    case v4i32:
    case v2i64:
    case v2f32:
    case v4f32:
    case v2f64: return tpde::RegBank{1};
    case none:
    case invalid:
    case complex:
    default: TPDE_UNREACHABLE("invalid basic type");
    }
  }

private:
  static unsigned basic_ty_part_count(const LLVMBasicValType ty) {
    return ty == LLVMBasicValType::i128 ? 2 : 1;
  }

public:
  void check_type_compatibility(kir::Type *type) {
    const auto [bvt, complex_part_idx] = lower_type(type);
    check_type_compatibility(type, bvt, complex_part_idx);
  }

  void check_type_compatibility(kir::Type *type,
                                LLVMBasicValType bvt,
                                u32 ty_idx) {
    switch (bvt) {
      using enum LLVMBasicValType;
    case complex:
      if (!complex_part_types[ty_idx].desc.incompatible_layout) {
        break;
      }
      [[fallthrough]];
    case v8i1:
    case v16i1:
    case v32i1:
    case v64i1:
      // i1 vectors are incompatible: we use a dense layout in general-purpose
      // registers while LLVM uses a target-specific promoted and possibly
      // widened type in vector registers. Also, we never scalarize i1 vectors,
      // they are always compact (hence, we support at most 64 elements).
      [[fallthrough]];
    case invalid:
      // invalid types are unsupported and hence incompatible
      [[unlikely]];
      report_incompatible_type(type);
      break;
    default: break;
    }
  }

private:
  [[gnu::cold]] void report_incompatible_type(kir::Type *type);

  [[gnu::cold]] void report_unsupported_type(kir::Type *type);

  /// Append basic types of specified type to complex_part_types. desc_idx is
  /// the index in complex_part_types containing the descriptor of the
  /// outermost type. Returns the allocation size in bytes and the alignment.
  std::pair<unsigned, unsigned> complex_types_append(kir::Type *type,
                                                     size_t desc_idx);

  static LLVMBasicValType lower_simple_type(const kir::Type *);

  std::pair<LLVMBasicValType, unsigned long> lower_complex_type(kir::Type *);

public:
  std::pair<LLVMBasicValType, u32> lower_type(kir::Type *type) {
    if (auto ty = lower_simple_type(type); ty != LLVMBasicValType::invalid)
        [[likely]] {
      return std::make_pair(ty, ~0ul);
    }
    auto [ty, num] = lower_complex_type(type);
    return std::make_pair(ty, u32(num));
  }

  std::pair<LLVMBasicValType, u32> lower_type(kir::Value *value) {
    if (!llvm::isa<kir::Instruction, kir::Argument>(value)) {
      return lower_type(value->getType());
    }
    const ValInfo &info = values[u32(val_local_idx(value))];
    return {info.type, info.complex_part_tys_idx};
  }

  /// Map insertvalue/extractvalue indices to parts. Returns (first part,
  /// last part (inclusive)).
  std::pair<unsigned, unsigned>
      complex_part_for_index(IRValueRef val_idx,
                             llvm::ArrayRef<unsigned> search);
};

} // namespace tpde_kir
