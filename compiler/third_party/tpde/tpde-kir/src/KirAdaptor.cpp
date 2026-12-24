// SPDX-FileCopyrightText: 2025 Contributors to TPDE <https://tpde.org>
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#include "KirAdaptor.hpp"

#include "Kir/Kir.hpp"
#include <llvm/ADT/STLExtras.h>
#include <llvm/Support/Casting.h>

#include <algorithm>
#include <string>
#include <utility>

#include "base.hpp"
#include "tpde/base.hpp"
#include "tpde/util/misc.hpp"

namespace tpde_kir {

std::string KirAdaptor::value_text(const kir::Value *value) {
  if (auto *gv = llvm::dyn_cast<kir::GlobalValue>(value)) {
    return "@" + std::string(gv->getName());
  }
  if (auto *inst = llvm::dyn_cast<kir::Instruction>(value)) {
    return std::string(inst->getOpcodeName()) + " #" +
           std::to_string(inst->number);
  }
  if (auto *arg = llvm::dyn_cast<kir::Argument>(value)) {
    return "argument " + std::to_string(arg->getArgNo());
  }
  if (auto *expr = llvm::dyn_cast<kir::ConstantExpr>(value)) {
    std::string text = std::string(kir::Instruction::opcodeName(expr->getOpcode())) + " (";
    for (unsigned i = 0; i < expr->getNumOperands(); ++i) {
      text += (i ? ", " : "") + value_text(expr->getOperand(i));
    }
    return text + ")";
  }
  if (auto *ci = llvm::dyn_cast<kir::ConstantInt>(value)) {
    return value->getType()->text() + " " + std::to_string(ci->getSExtValue());
  }
  if (llvm::isa<kir::ConstantPointerNull>(value)) {
    return "null";
  }
  return "a constant (" + value->getType()->text() + ")";
}

static void sort_phi_entries(kir::PHINode *phi) {
  unsigned count = phi->getNumIncomingValues();
  auto blocks = phi->block_begin();
  auto values = phi->op_begin();
  auto swap = [blocks, values](unsigned a, unsigned b) {
    std::swap(values[a], values[b]);
    std::swap(blocks[a], blocks[b]);
  };

  // Simple heap sort
  unsigned start = count / 2;
  unsigned end = count;
  while (end > 1) {
    if (start) {
      --start;
    } else {
      --end;
      swap(0, end);
    }
    unsigned root = start;
    while (2 * root + 1 < end) {
      unsigned child = 2 * root + 1;
      if (child + 1 < end && blocks[child] < blocks[child + 1]) {
        child = child + 1;
      }
      if (blocks[root] < blocks[child]) {
        swap(root, child);
        root = child;
      } else {
        break;
      }
    }
  }

  assert(std::is_sorted(blocks, blocks + count));
}

static bool value_might_need_fixup(const kir::Value *v) {
  // Actually, just ConstantAggregate and ConstantExpr. But adding the whole
  // range typically avoid an extra branch and makes the remaining branch much
  // more predictable. See llvm/include/llvm/IR/Value.def.
  return v->getValueID() >= kir::Value::ConstantExprVal &&
         v->getValueID() <= kir::Value::ConstantVectorVal;
}

/// kpp: a use of value by user, counted as LLVM's use list would have it
/// (kir counts the uses of instructions and arguments and keeps the first
/// user, what TPDE reads of a value with one use).
static void note_use(kir::Value *value, const kir::Instruction *user) {
  if (!llvm::isa<kir::Instruction, kir::Argument>(value)) {
    return;
  }
  if (value->uses++ == 0) {
    value->firstUser = user;
  }
}

std::pair<kir::Value *, kir::Instruction *>
    KirAdaptor::fixup_constant(kir::Constant *cst,
                               kir::Instruction *ins_before) {
  kir::BasicBlock *block = ins_before->parent;
  if (auto *cexpr = llvm::dyn_cast<kir::ConstantExpr>(cst)) [[unlikely]] {
    // clang creates these and we don't want to handle them so
    // we split them up into their own values
    kir::Instruction *expr_inst = cexpr->getAsInstruction(*cur_func);
    if (!expr_inst) {
      TPDE_LOG_ERR("unsupported constant expression");
      func_unsupported = true;
      return {nullptr, nullptr};
    }
    block->insertBefore(expr_inst, ins_before);
    return {expr_inst, expr_inst};
  }

  if (llvm::isa<kir::ConstantVector>(cst)) [[unlikely]] {
    // kpp: a function with vectors goes to LLVM (src/backend.cpp's
    // beyondTpde), so kir's compiler never sees a vector constant to split.
    TPDE_LOG_ERR("vector constant with globals or expressions unsupported");
    func_unsupported = true;
    return {nullptr, nullptr};
  }

  if (auto *agg = llvm::dyn_cast<kir::ConstantAggregate>(cst)) [[unlikely]] {
    kir::Instruction *ins_begin = nullptr;
    llvm::SmallVector<std::pair<unsigned, kir::Value *>> repls;
    bool has_base_values = false;
    for (auto it : llvm::enumerate(agg->operands())) {
      auto *cst = llvm::cast<kir::Constant>(it.value());
      if (auto [repl, inst] = fixup_constant(cst, ins_before); repl) {
        repls.emplace_back(it.index(), repl);
        if (!ins_begin) {
          ins_begin = inst;
        }
      } else if (!llvm::isa<kir::UndefValue, kir::PoisonValue>(cst)) {
        has_base_values = true;
      }
    }
    if (!repls.empty()) {
      kir::Value *repl;
      if (has_base_values) {
        llvm::SmallVector<kir::Constant *> base;
        base.reserve(agg->getNumOperands());
        for (kir::Constant *el : agg->operands()) {
          base.push_back(el);
        }
        for (const auto &[idx, el] : repls) {
          base[idx] = mod->poison(el->getType());
        }
        repl = mod->aggregate(agg->getType(), base);
      } else {
        repl = mod->poison(agg->getType());
      }
      for (const auto &[idx, el] : repls) {
        auto *insert = mod->arena.make<kir::InsertValueInst>(agg->getType(),
                                                             nullptr);
        insert->operandCount = 2;
        insert->operandList = mod->arena.array<kir::Value *>(2);
        insert->operandList[0] = repl;
        insert->operandList[1] = el;
        insert->indexCount = 1;
        insert->indexList = mod->arena.array<unsigned>(1);
        insert->indexList[0] = idx;
        block->insertBefore(insert, ins_before);
        note_use(repl, insert);
        note_use(el, insert);
        repl = insert;
      }
      return {repl, ins_begin};
    }
  }

  return {nullptr, nullptr};
}

kir::Instruction *KirAdaptor::handle_inst_in_block(kir::Instruction *inst) {
  kir::Instruction *restart_from = nullptr;

  // TODO: remove this hack, see compile_invoke.
  // (kpp: COFF's compile_invoke_coff needs none: there, the unwinder continues
  // at a catch with the call's rsp, which must be the body's)
  if (!coff && llvm::isa<kir::InvokeInst>(inst)) {
    func_has_dynamic_alloca = true;
  }

  // Check operands for constants; PHI nodes are handled by predecessors.
  if (!llvm::isa<kir::PHINode>(inst)) {
    auto fixup = [&](kir::Value *&operand) {
      if (!value_might_need_fixup(operand)) {
        // kpp: a thread-local global is reached through
        // llvm.threadlocal.address alone (tpde-llvm rewrites other uses; kir
        // has no use lists of globals, and kpp writes none).
        if (auto *gv = llvm::dyn_cast<kir::GlobalValue>(operand);
            gv && gv->isThreadLocal()) [[unlikely]] {
          auto *call = llvm::dyn_cast<kir::CallBase>(inst);
          if (!call ||
              call->getIntrinsicID() != kir::Intrinsic::threadlocal_address) {
            TPDE_LOG_ERR("thread-local global used without "
                         "llvm.threadlocal.address: {}",
                         std::string_view(gv->getName()));
            func_unsupported = true;
          }
        }
        return;
      }

      auto *cst = llvm::cast<kir::Constant>(operand);
      auto [repl, ins_begin] = fixup_constant(cst, inst);
      if (repl) [[unlikely]] {
        operand = repl;
        note_use(repl, inst);
        if (!restart_from) {
          restart_from = ins_begin;
        }
      }
    };
    for (u32 i = 0; i < inst->operandCount; ++i) {
      fixup(inst->operandList[i]);
    }
    if (auto *call = llvm::dyn_cast<kir::CallBase>(inst)) {
      fixup(call->callee);
    }
  }

  auto fused = false;
  if (const auto *alloca = llvm::dyn_cast<kir::AllocaInst>(inst)) {
    if (is_static_alloca(alloca)) {
      initial_stack_slot_indices.push_back(alloca);
      // fuse static alloca's in the initial block so we dont try
      // to dynamically allocate them
      fused = true;
    } else {
      func_has_dynamic_alloca = true;
    }
  }

  if (restart_from) {
    return restart_from;
  }

  auto val_idx = values.size();
  val_idx_for_inst(inst) = val_idx;

  auto [ty, complex_part_idx] = lower_type(inst->getType());
  values.push_back(ValInfo{
      .type = ty, .fused = fused, .complex_part_tys_idx = complex_part_idx});
  return nullptr;
}

bool KirAdaptor::switch_func(const IRFuncRef function) {
  cur_func = function;
  func_unsupported = false;

  TPDE_LOG_DBG("Compiling func: {}",
               static_cast<std::string_view>(function->getName()));

  blocks.clear();
  block_succ_indices.clear();
  block_succ_ranges.clear();
  initial_stack_slot_indices.clear();
  func_has_dynamic_alloca = false;
  values.clear();
  funclet_count = 0;
  block_funclets.clear();
  funclet_refusal = nullptr;
  bool windows_pads = false;

  const size_t arg_count = function->arg_size();
  for (size_t i = 0; i < arg_count; ++i) {
    kir::Argument *arg = function->getArg(i);
    const auto [ty, complex_part_idx] = lower_type(arg->getType());
    values.push_back(ValInfo{
        .type = ty, .fused = false, .complex_part_tys_idx = complex_part_idx});

    // Check that all parameter types are layout-compatible to LLVM.
    check_type_compatibility(arg->getType(), ty, complex_part_idx);
  }

  // Check that the return type is layout-compatible to LLVM.
  check_type_compatibility(function->getReturnType());

  // kpp: kir's blocks are numbered in the order they occur in the function.
  blocks.reserve(function->getMaxBlockNumber());

  for (kir::BasicBlock &block : *function) {
    kir::Instruction *it = block.first;
    // In the first pass, fixup all constants in phis. This might insert
    // instructions into all predecessors.
    kir::Instruction *last_phi = nullptr;
    while (it && llvm::isa<kir::PHINode>(it)) {
      kir::PHINode &phi = llvm::cast<kir::PHINode>(*it);
      auto blocks = phi.block_begin();
      auto values = phi.op_begin();
      unsigned num_incoming = phi.getNumIncomingValues();
      for (unsigned i = 0; i < num_incoming; ++i) {
        kir::Value *val = values[i];
        kir::BasicBlock *block = blocks[i];
        if (value_might_need_fixup(val)) {
          kir::Instruction *ins_before = block->getTerminator();
          if (block->first != ins_before) {
            auto *prev_inst = ins_before->getPrevNode();
            if (prev_inst && llvm::isa<kir::CmpInst>(prev_inst)) {
              // make sure fusing can still happen
              ins_before = prev_inst;
            }
          }

          auto *cst = llvm::cast<kir::Constant>(val);
          if (auto [repl, _] = fixup_constant(cst, ins_before); repl) {
            // This replaces *all* values for multi-edges.
            for (unsigned j = 0; j < num_incoming; ++j) {
              if (blocks[j] == block) {
                values[j] = repl;
                note_use(repl, &phi);
              }
            }
          }
        }
      }

      if (num_incoming >= PHINodeSortThreshold) [[unlikely]] {
        sort_phi_entries(&phi);
      }

      last_phi = it;
      it = it->next;
    }

    // kpp: a catchswitch, catchpad or cleanuppad follows the phis.
    if (it && (it->getOpcode() == kir::Instruction::CatchSwitch ||
               it->getOpcode() == kir::Instruction::CatchPad ||
               it->getOpcode() == kir::Instruction::CleanupPad)) {
      windows_pads = true;
    }

    // Here, store the last phi (if any). We cannot store the next
    // instruction, as another block's phi node might cause instructions to be
    // inserted immediately after the last phi node.
    assert(block.getNumber() == blocks.size());
    blocks.push_back(BlockInfo{.block = &block, .aux = BlockAux{.phi_end = last_phi}});
  }

  for (BlockInfo &info : blocks) {
    kir::BasicBlock *block = info.block;
    for (kir::Instruction *it = block->first; it;) {
      auto *restart_from = handle_inst_in_block(it);
      if (restart_from) {
        it = restart_from;
      } else {
        it = it->next;
      }
    }

    // phi_end must point to the instruction *after* the last phi (so that
    // first..phi_end describes all phis). We need these hacks, as we might
    // insert instructions immediately after the phi node.
    if (!info.aux.phi_end) {
      info.aux.phi_end = block->first;
    } else {
      info.aux.phi_end = info.aux.phi_end->next;
    }

    const u32 start_idx = block_succ_indices.size();
    for (unsigned i = 0, n = block->successorCount(); i < n; ++i) {
      block_succ_indices.push_back(block_lookup_idx(block->successor(i)));
    }
    block_succ_ranges.push_back(
        std::make_pair(start_idx, block_succ_indices.size()));
  }

  if (windows_pads && !analyze_funclets()) {
    TPDE_LOG_ERR("exception handling TPDE does not take: {}", funclet_refusal);
    func_unsupported = true;
  }
  return !func_unsupported;
}

bool KirAdaptor::analyze_funclets() {
  auto refuse = [this](const char *why) {
    funclet_refusal = why;
    funclet_count = 0;
    block_funclets.clear();
    return false;
  };

  // (under another personality a catch is a funclet too, its pads mean
  // something else, and the scope table is another's)
  auto *personality = llvm::dyn_cast<kir::Function>(cur_func->getPersonalityFn());
  if (!personality || personality->getName() != "__C_specific_handler") {
    return refuse("a personality other than __C_specific_handler");
  }

  const u32 block_count = blocks.size();
  block_funclets.resize(block_count, 0);
  // (each funclet's entry, its cleanuppad's block, by funclet - 1)
  tpde::util::SmallVector<u32, 16> entries;
  for (u32 b = 0; b < block_count; ++b) {
    kir::BasicBlock *block = blocks[b].block;
    kir::Instruction *pad = blocks[b].aux.phi_end;
    if (!pad) {
      continue;
    }
    switch (pad->getOpcode()) {
    case kir::Instruction::LandingPad: return refuse("a landingpad");
    case kir::Instruction::CatchSwitch:
    case kir::Instruction::CatchPad:
    case kir::Instruction::CleanupPad: {
      // (a pad's block is entered by the unwinder: no edge gives its phis a
      // value TPDE could move there)
      if (pad != block->first) {
        return refuse("phis in a pad's block");
      }
      auto *within = pad->getOpcode() == kir::Instruction::CatchPad
                         ? nullptr
                         : pad->getOperand(0);
      // (a catchswitch or a cleanuppad inside a cleanup: catches and cleanups
      // of a funclet's own calls, which only an invoke in a funclet reaches)
      if (within && !llvm::isa<kir::ConstantTokenNone>(within) &&
          !(llvm::isa<kir::Instruction>(within) &&
            llvm::cast<kir::Instruction>(within)->getOpcode() ==
                kir::Instruction::CatchPad)) {
        return refuse("a pad inside a cleanup");
      }
      if (pad->getOpcode() == kir::Instruction::CatchPad) {
        // (SEH's catchpad names its filter function, which the scope table
        // names; kpp writes no catch-all `i32 1`)
        auto *catchpad = llvm::cast<kir::FuncletPadInst>(pad);
        if (catchpad->arg_size() != 1 ||
            !llvm::isa<kir::Function>(catchpad->getArgOperand(0))) {
          return refuse("a catchpad whose filter is no function");
        }
      }
      if (pad->getOpcode() == kir::Instruction::CleanupPad) {
        block_funclets[b] = ++funclet_count;
        entries.push_back(b);
      }
      break;
    }
    default: break;
    }
  }

  // Each funclet's blocks: its entry and what its normal edges reach (an edge
  // to a pad's block is an unwind edge: a cleanupret's, the unwinder's).
  tpde::util::SmallVector<u32, 32> stack;
  for (u32 f = 1; f <= funclet_count; ++f) {
    stack.push_back(entries[f - 1]);
    while (!stack.empty()) {
      const u32 b = stack.back();
      stack.pop_back();
      for (u32 succ : block_succs(b)) {
        if (blocks[succ].block->isEHPad()) {
          continue;
        }
        if (block_funclets[succ] == 0) {
          block_funclets[succ] = f;
          stack.push_back(succ);
        } else if (block_funclets[succ] != f) {
          return refuse("a block in two funclets");
        }
      }
    }
  }

  // (state per block for the search of a cycle: 1 on the path, 2 done)
  tpde::util::SmallVector<u8, 128> state;
  state.resize(block_count, 0);
  struct Visit {
    u32 block, next;
  };
  tpde::util::SmallVector<Visit, 32> path;
  for (u32 b = 0; b < block_count; ++b) {
    const u32 funclet = block_funclets[b];
    if (funclet == 0) {
      // the parent's code enters no funclet but by an unwind edge
      for (u32 succ : block_succs(b)) {
        if (block_funclets[succ] != 0 && !blocks[succ].block->isEHPad()) {
          return refuse("a funclet's block reached from the parent's code");
        }
      }
    } else if (b == entries[funclet - 1]) {
      // (a loop in a funclet: its blocks would be no loop of the layout's,
      // whose funclet blocks are in the root loop)
      path.push_back(Visit{b, 0});
      state[b] = 1;
      while (!path.empty()) {
        Visit &visit = path.back();
        auto succs = block_succs(visit.block);
        if (succs.begin() + visit.next == succs.end()) {
          state[visit.block] = 2;
          path.pop_back();
          continue;
        }
        const u32 succ = succs.begin()[visit.next++];
        if (block_funclets[succ] != funclet || blocks[succ].block->isEHPad()) {
          continue;
        }
        if (state[succ] == 1) {
          return refuse("a funclet with a loop");
        }
        if (state[succ] == 0) {
          state[succ] = 1;
          path.push_back(Visit{succ, 0});
        }
      }
    }

    for (kir::Instruction *inst = blocks[b].block->first; inst;
         inst = inst->next) {
      if (auto *alloca = llvm::dyn_cast<kir::AllocaInst>(inst)) {
        // (the unwinder gives a funclet or a catch target the frame's rsp,
        // not the one a dynamic alloca moved; TPDE allocates an over-aligned
        // alloca dynamically)
        if (!is_static_alloca(alloca) || alloca->getAlign().value() > 16) {
          return refuse("a dynamic or over-aligned alloca");
        }
      }
      if (funclet != 0) {
        switch (inst->getOpcode()) {
        case kir::Instruction::Invoke: return refuse("an invoke in a funclet");
        case kir::Instruction::Ret:
        case kir::Instruction::Resume:
        case kir::Instruction::CatchRet:
          return refuse("a funclet left by a return");
        default: break;
        }
        // (a funclet allocates no callee-saved register; an inline
        // assembly's registers are its own)
        if (auto *call = llvm::dyn_cast<kir::CallBase>(inst);
            call && llvm::isa<kir::InlineAsm>(call->getCalledOperand())) {
          return refuse("inline assembly in a funclet");
        }
      }
      // A funclet's values are its own: it returns to the unwinder, which
      // goes on in the parent's code or in another funclet. (A phi's operand
      // is used in its incoming block, which is the phi's funclet: a block
      // is in one.)
      for (u32 i = 0; i < inst->operandCount; ++i) {
        auto *def = llvm::dyn_cast<kir::Instruction>(inst->operandList[i]);
        if (def && block_funclets[def->parent->number] != 0 &&
            block_funclets[def->parent->number] != funclet &&
            !is_token_inst(def)) {
          return refuse("a funclet's value used outside it");
        }
      }
      if (auto *call = llvm::dyn_cast<kir::CallBase>(inst)) {
        auto *def = llvm::dyn_cast<kir::Instruction>(call->callee);
        if (def && block_funclets[def->parent->number] != 0 &&
            block_funclets[def->parent->number] != funclet) {
          return refuse("a funclet's value used outside it");
        }
      }
    }
  }
  return true;
}

bool KirAdaptor::switch_module(kir::Module &mod) {
  if (this->mod) {
    reset();
  }
  this->mod = &mod;

  // kpp: thread-local globals are checked where they are used (in
  // handle_inst_in_block and global initializers): kir has no use lists.
  global_list.reserve(mod.globalVariables.size() + mod.aliases.size() +
                      mod.functions.size());
  for (kir::GlobalVariable *gv : mod.globalVariables) {
    assert(gv->index == global_list.size());
    global_list.push_back(gv);
  }
  alias_base = global_list.size();
  for (kir::GlobalAlias *ga : mod.aliases) {
    assert(alias_base + ga->index == global_list.size());
    global_list.push_back(ga);
  }
  function_base = global_list.size();
  for (kir::Function *fn : mod.functions) {
    assert(function_base + fn->index == global_list.size());
    global_list.push_back(fn);
  }
  return true;
}

void KirAdaptor::reset() {
  mod = nullptr;
  values.clear();
  global_list.clear();
  alias_base = function_base = 0;
  complex_part_types.clear();
  complex_type_map.clear();
  initial_stack_slot_indices.clear();
  cur_func = nullptr;
  blocks.clear();
  block_succ_indices.clear();
  block_succ_ranges.clear();
}

void KirAdaptor::report_incompatible_type(kir::Type *type) {
  std::string type_name = type->text();
  TPDE_LOG_ERR("type with incompatible layout at function/call: {}", type_name);
  func_unsupported = true;
}

void KirAdaptor::report_unsupported_type(kir::Type *type) {
  std::string type_name = type->text();
  TPDE_LOG_ERR("unsupported type: {}", type_name);
  func_unsupported = true;
}

static std::tuple<LLVMBasicValType, u32, bool>
    lower_vector_type(const kir::FixedVectorType *type) {
  auto *el_ty = type->getElementType();
  auto num_elts = type->getNumElements();

  // LLVM vectors have two different representations, the in-memory/bitcast
  // representation and the in-register representation. For types that are not
  // directly legal, these are not equivalent.
  //
  // The in-memory type is always dense, i.e. <N x iM> is like an i(N*M),
  // and only unspecified when N*M is not a multiple of 8.
  //
  // The in-register type, which is also used for passing parameters, is
  // legalized as follows (see TargetLoweringBase::getTypeConversion):
  // - Target-specific legalization rules are applied.
  //   - E.g., AArch64: widen v1i16 => v4i16 instead of scalarizing
  //     (see AArch64TargetLowering::getPreferredVectorAction)
  // - If single element, scalarize.
  // - Widen number of elements to next power of two.
  // - For integer types: increase width until legal type is found.
  //   - E.g., AArch64: v2i16 => v2i32 (ISA supports 2s) (final result)
  //   - E.g., x86-64: v2i16 unchanged (ISA supports neither v2i32, v2i64)
  // - Widen number of elements in powers of two until legal type is found.
  //   - E.g., x86-64: v2i16 => v8i16 (final result)
  // - If type still not legal, split in half and repeat.
  //
  // This also handles illegal types. E.g., v3i99 would first get widened to
  // v4i99, then (as no i99 is legal anywhere) split into v2i99, which is
  // legalized recursively; this gets split into v1i99; this gets scalarized
  // into i99; this gets promoted into i128 (next power of two); this gets
  // expanded into two i64 (as i128 is not legal for any register class).
  //
  //
  // To avoid the difficulties of legalizing all kinds of vector types, we
  // only support types that are directly legal or can be legalized by
  // just widening (e.g., v2f32 => v4f32) on x86-64 *and* AArch64 for now.
  //
  // Therefore, we support:
  // - Integer elements: v8i8/v16i8, v4i16/v8i16, v2i32/v4i32, v2i64
  //   (no widened vectors: x86-64 would widen, but AArch64 would promote)
  // - Floating-point elements: v2f32, v4f32, v2f64
  //   (single-element vectors would be scalarized; v3f32 would need 12b load)
  // Other vector types are scalarized.
  //
  // We can only handle types where the compact bitwise representation is the
  // same as the array representation. Otherwise, load/store would need to
  // decompress/compress vectors.
  switch (el_ty->getTypeID()) {
  case kir::Type::IntegerTyID: {
    unsigned el_width = el_ty->getIntegerBitWidth();
    if (el_width & (el_width - 1)) {
      return {LLVMBasicValType::invalid, 0, false};
    }
    if (el_width == 1) {
      if (num_elts > 64) {
        return {LLVMBasicValType::invalid, 0, false};
      }
      constexpr unsigned base = unsigned(LLVMBasicValType::v8i1);
      static_assert(base + 1 == unsigned(LLVMBasicValType::v16i1));
      static_assert(base + 2 == unsigned(LLVMBasicValType::v32i1));
      static_assert(base + 3 == unsigned(LLVMBasicValType::v64i1));

      unsigned off = 31 - tpde::util::cnt_lz((num_elts - 1) >> 2 | 1);
      return {static_cast<LLVMBasicValType>(base + off), 1, false};
    }
    switch (tpde::util::cnt_tz(el_width) - 3) {
    case 0:
      if (num_elts % 16 == 0) {
        return {LLVMBasicValType::v16i8, num_elts / 16, num_elts != 16};
      } else if (num_elts % 8 == 0) {
        return {LLVMBasicValType::v8i8, num_elts / 8, num_elts != 8};
      }
      return {LLVMBasicValType::i8, num_elts, true};
    case 1:
      if (num_elts % 8 == 0) {
        return {LLVMBasicValType::v8i16, num_elts / 8, num_elts != 8};
      } else if (num_elts % 4 == 0) {
        return {LLVMBasicValType::v4i16, num_elts / 4, num_elts != 4};
      }
      return {LLVMBasicValType::i16, num_elts, true};
    case 2:
      if (num_elts % 4 == 0) {
        return {LLVMBasicValType::v4i32, num_elts / 4, num_elts != 4};
      } else if (num_elts % 2 == 0) {
        return {LLVMBasicValType::v2i32, num_elts / 2, num_elts != 2};
      }
      return {LLVMBasicValType::i32, num_elts, true};
    case 3:
      if (num_elts % 2 == 0) {
        return {LLVMBasicValType::v2i64, num_elts / 2, num_elts != 2};
      }
      return {LLVMBasicValType::i64, num_elts, true};
    default:
      // iN with N<8 or N>64.
      return {LLVMBasicValType::invalid, 0, false};
    }
  }
  case kir::Type::FloatTyID:
    if (num_elts % 4 == 0) {
      return {LLVMBasicValType::v4f32, num_elts / 4, num_elts != 4};
    } else if (num_elts % 2 == 0) {
      return {LLVMBasicValType::v2f32, num_elts / 2, num_elts != 2};
    }
    return {LLVMBasicValType::f32, num_elts, true};
  case kir::Type::DoubleTyID:
    if (num_elts % 2 == 0) {
      return {LLVMBasicValType::v2f64, num_elts / 2, num_elts != 2};
    }
    return {LLVMBasicValType::f64, num_elts, true};
  case kir::Type::PointerTyID:
    if (el_ty->getPointerAddressSpace() == 0) {
      if (num_elts % 2 == 0) {
        return {LLVMBasicValType::v2i64, num_elts / 2, num_elts != 2};
      }
      return {LLVMBasicValType::i64, num_elts, true};
    }
    return {LLVMBasicValType::invalid, 0, false};
  default: return {LLVMBasicValType::invalid, 0, false};
  }
}

LLVMBasicValType KirAdaptor::lower_simple_type(const kir::Type *type) {
  constexpr size_t LutBeginInt = kir::Type::TargetExtTyID + 1;
  static constexpr auto type_lut = []() {
    std::array<LLVMBasicValType, LutBeginInt + 129> tys{};
    tys.fill(LLVMBasicValType::invalid);
    tys[kir::Type::FloatTyID] = LLVMBasicValType::f32;
    tys[kir::Type::DoubleTyID] = LLVMBasicValType::f64;
    tys[kir::Type::FP128TyID] = LLVMBasicValType::f128;
    tys[kir::Type::VoidTyID] = LLVMBasicValType::none;
    tys[kir::Type::TokenTyID] = LLVMBasicValType::none; // kpp: no value
    // TODO: check address space
    tys[kir::Type::PointerTyID] = LLVMBasicValType::ptr;

    // Integer types
    for (unsigned i = 1; i <= 128; ++i) {
      tys[LutBeginInt + i] = i <= 8    ? LLVMBasicValType::i8
                             : i <= 16 ? LLVMBasicValType::i16
                             : i <= 32 ? LLVMBasicValType::i32
                             : i <= 64 ? LLVMBasicValType::i64
                                       : LLVMBasicValType::i128;
    }
    return tys;
  }();

  unsigned id = type->getTypeID();
  if (id == kir::Type::IntegerTyID) {
    if (unsigned width = type->getIntegerBitWidth(); width <= 128) {
      id = LutBeginInt + width;
    }
  }
  return type_lut[id];
}

std::pair<unsigned, unsigned>
    KirAdaptor::complex_types_append(kir::Type *type, size_t desc_idx) {
  auto ty = lower_simple_type(type);
  unsigned num;
  if (ty != LLVMBasicValType::invalid) {
    num = basic_ty_part_count(ty);
  } else if (auto fvt = llvm::dyn_cast<kir::FixedVectorType>(type)) {
    bool incompatible = false;
    std::tie(ty, num, incompatible) = lower_vector_type(fvt);
    if (fvt->getElementType()->isIntegerTy(1)) {
      // TODO: deduplicate logic with check_type_compatibility
      incompatible = true;
    }
    complex_part_types[desc_idx].desc.incompatible_layout |= incompatible;
  } else if (type->isX86_FP80Ty()) [[unlikely]] {
    ty = LLVMBasicValType::f80;
    num = 1;
    // Mark x86_fp80 inside structs as incompatible for now. This is difficult
    // to handle: for returns, it would need special handling, and for
    // parameters, a part of the argument would need to be passed byval.
    complex_part_types[desc_idx].desc.incompatible_layout |= true;
  }

  if (ty != LLVMBasicValType::invalid) {
    unsigned size = basic_ty_part_size(ty);
    unsigned align = size * basic_ty_part_count(ty); // essentially just i128.
    assert(num > 0);
    if (num > LLVMComplexPart::MaxLength) {
      complex_part_types[desc_idx].desc.invalid = true;
    }
    // TODO: support types with different part types/sizes?
    for (unsigned i = 0; i < num; i++) {
      complex_part_types.emplace_back(ty, size, i == num - 1);
    }
    return std::make_pair(num * size, align);
  }

  size_t start = complex_part_types.size();
  switch (type->getTypeID()) {
  case kir::Type::ArrayTyID: {
    auto [sz, algn] =
        complex_types_append(type->getArrayElementType(), desc_idx);
    size_t len = complex_part_types.size() - start;

    unsigned nelem = type->getArrayNumElements();
    u32 part_count = nelem * len;
    if (part_count == 0) {
      return std::make_pair(0, algn);
    }

    complex_part_types.resize(start + part_count);
    for (unsigned i = 1; i < nelem; i++) {
      std::memcpy(&complex_part_types[start + i * len],
                  &complex_part_types[start],
                  len * sizeof(LLVMComplexPart));
    }
    if (part_count > LLVMComplexPart::MaxLength) {
      complex_part_types[desc_idx].desc.invalid = true;
    }
    complex_part_types[start].part.nest_inc++;
    complex_part_types[start + part_count - 1].part.nest_dec++;
    return std::make_pair(nelem * sz, algn);
  }
  case kir::Type::StructTyID: {
    unsigned size = 0;
    unsigned align = 1;
    bool packed = llvm::cast<kir::StructType>(type)->isPacked();
    for (auto *el : llvm::cast<kir::StructType>(type)->elements()) {
      unsigned prev = complex_part_types.size() - 1;
      auto [el_size, el_align] = complex_types_append(el, desc_idx);
      assert(el_size % el_align == 0 && "size must be multiple of alignment");
      if (packed) {
        el_align = 1;
      }

      unsigned old_size = size;
      size = tpde::util::align_up(size, el_align);
      if (size != old_size) {
        complex_part_types[prev].part.pad_after += size - old_size;
      }
      size += el_size;
      align = std::max(align, el_align);
    }

    size_t end = complex_part_types.size() - 1;
    unsigned old_size = size;
    size = tpde::util::align_up(size, align);
    if (size > 0) {
      if (end - start + 1 > LLVMComplexPart::MaxLength) {
        complex_part_types[desc_idx].desc.invalid = true;
      }
      complex_part_types[start].part.nest_inc++;
      complex_part_types[end].part.nest_dec++;
      complex_part_types[end].part.pad_after += size - old_size;
    }
    return std::make_pair(size, align);
  }
  default:
    complex_part_types[desc_idx].desc.invalid = true;
    return std::make_pair(0, 1);
  }
}

[[gnu::noinline]] std::pair<LLVMBasicValType, unsigned long>
    KirAdaptor::lower_complex_type(kir::Type *type) {
  auto [it, inserted] = complex_type_map.try_emplace(type);
  if (inserted) {
    // Vector types are rather uncommon and non-trivial to handle, so handle
    // them here and cache the result. Not all vectors are actually complex.
    if (auto fvt = llvm::dyn_cast<kir::FixedVectorType>(type)) {
      auto [ty, num, scalarized] = lower_vector_type(fvt);
      if (ty != LLVMBasicValType::invalid && !scalarized) {
        assert(num == 1 && "multi-part vector with compatible layout?");
        it->second = std::make_pair(ty, num);
        return it->second;
      }
    } else if (type->isX86_FP80Ty()) [[unlikely]] {
      it->second = {LLVMBasicValType::f80, 1};
      return it->second;
    }

    unsigned start = complex_part_types.size();
    complex_part_types.push_back(LLVMComplexPart{}); // Complex part desc
    // TODO: store size/alignment?
    complex_types_append(type, start);
    unsigned len = complex_part_types.size() - (start + 1);
    complex_part_types[start].desc.num_parts = len;

    if (complex_part_types[start].desc.invalid) [[unlikely]] {
      report_unsupported_type(type);
      // Never store unsupported types in complex_type_map. The map lives
      // throughout the entire module, but func_unsupported (set by
      // report_unsupported_type) is reset for every function.
      complex_type_map.erase(it);
      return std::make_pair(LLVMBasicValType::invalid, ~0u);
    }

    assert(len <= LLVMComplexPart::MaxLength && "type exceeds part limit?");
    it->second = std::make_pair(LLVMBasicValType::complex, start);
  }

  return it->second;
}

std::pair<unsigned, unsigned>
    KirAdaptor::complex_part_for_index(IRValueRef value,
                                        llvm::ArrayRef<unsigned> search) {
  ValueParts parts = val_parts(value);
  assert(parts.bvt == LLVMBasicValType::complex && parts.complex);
  unsigned part_count = parts.count();

  assert(search.size() > 0);

  unsigned depth = 0;
  tpde::util::SmallVector<unsigned, 16> indices;
  unsigned first_part = -1u;
  for (unsigned i = 0; i < part_count; i++) {
    indices.resize(indices.size() + parts.complex[i + 1].part.nest_inc);
    while (first_part == -1u && indices[depth] == search[depth]) {
      if (depth + 1 < search.size()) {
        depth++;
      } else {
        first_part = i;
      }
    }

    indices.resize(indices.size() - parts.complex[i + 1].part.nest_dec);
    if (parts.complex[i + 1].part.ends_value && !indices.empty()) {
      indices.back()++;
    }

    if (first_part != -1u &&
        (indices.size() <= depth || indices[depth] > search[depth])) {
      return std::make_pair(first_part, i);
    }
  }

  assert(0 && "out-of-range part index?");
  return std::make_pair(0, 0);
}

} // end namespace tpde_kir
