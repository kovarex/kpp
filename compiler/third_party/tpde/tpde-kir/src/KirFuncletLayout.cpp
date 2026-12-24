// SPDX-FileCopyrightText: 2025 Contributors to TPDE <https://tpde.org>
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

// kpp: KirCompiler::check_funclet_layout, a test of Windows' funclet regions
// (KirAdaptor::analyze_funclets) and of their layout (tpde::Analyzer's
// layout_funclets) on a module's functions, before TPDE compiles any.

#include "tpde-kir/KirCompiler.hpp"

#include <string>
#include <utility>

#include "KirAdaptor.hpp"
#include "Kir/Kir.hpp"
#include "tpde/Analyzer.hpp"

namespace tpde_kir {

namespace {

bool has_windows_pad(const kir::Function &function) {
  for (const kir::BasicBlock &block : function) {
    const kir::Instruction *pad = block.getFirstNonPHI();
    if (pad && (pad->getOpcode() == kir::Instruction::CatchSwitch ||
                pad->getOpcode() == kir::Instruction::CatchPad ||
                pad->getOpcode() == kir::Instruction::CleanupPad)) {
      return true;
    }
  }
  return false;
}

/// The first rule the analyzed function breaks (null: none).
const char *broken_rule(const KirAdaptor &adaptor,
                        const tpde::Analyzer<KirAdaptor> &analyzer) {
  using BlockIndex = tpde::Analyzer<KirAdaptor>::BlockIndex;
  const u32 block_count = analyzer.block_layout.size();
  const u32 region = static_cast<u32>(analyzer.funclet_region_begin);
  if (analyzer.block_layout[0] != KirAdaptor::cur_entry_block()) {
    return "the entry block not first";
  }
  if (analyzer.funclets_in_layout == 0) {
    // (no cleanuppad that an invoke reaches: no funclet to lay out)
    return region == block_count ? nullptr : "a funclet region without funclets";
  }
  if (region >= block_count) {
    return "no funclet after the parent's blocks";
  }

  // The parent's blocks, then each funclet's together, numbered in order.
  for (u32 i = 0; i < block_count; ++i) {
    const u32 block = analyzer.block_layout[i];
    if (adaptor.block_info(block) != i) {
      return "a block's index is not its place in the layout";
    }
    const u32 funclet = analyzer.block_funclet(BlockIndex(i));
    if ((funclet == 0) != (i < region) ||
        (funclet == 0) != (adaptor.block_funclet(block) == 0)) {
      return "a funclet's block among the parent's, or the reverse";
    }
    if (i > region && funclet != analyzer.block_funclet(BlockIndex(i - 1)) &&
        funclet != analyzer.block_funclet(BlockIndex(i - 1)) + 1) {
      return "a funclet's blocks apart";
    }
    if (i > region && funclet == analyzer.block_funclet(BlockIndex(i - 1)) &&
        adaptor.block_funclet(block) !=
            adaptor.block_funclet(analyzer.block_layout[i - 1])) {
      return "two funclets as one";
    }
    // (a block is inside its loop's range and each enclosing loop's)
    for (u32 loop = analyzer.block_loop_idx(BlockIndex(i));;
         loop = analyzer.loops[loop].parent) {
      if (static_cast<u32>(analyzer.loops[loop].begin) > i ||
          static_cast<u32>(analyzer.loops[loop].end) <= i) {
        return "a block outside its loop";
      }
      if (loop == 0) {
        break;
      }
    }
    if (i >= region && analyzer.block_loop_idx(BlockIndex(i)) != 0) {
      return "a funclet's block in a loop";
    }
  }
  if (analyzer.block_funclet(BlockIndex(block_count - 1)) !=
      analyzer.funclets_in_layout) {
    return "a funclet missing in the layout";
  }
  for (u32 loop = 1; loop < analyzer.loops.size(); ++loop) {
    if (static_cast<u32>(analyzer.loops[loop].end) > region) {
      return "a loop that reaches into the funclets";
    }
  }

  // Each value live from its definition to each of its uses (a phi's operand
  // is used at its incoming block's end), and a funclet's values inside it.
  auto block_of = [&](const kir::Value *value) -> u32 {
    if (auto *inst = llvm::dyn_cast<kir::Instruction>(value)) {
      return adaptor.block_info(inst->parent->number);
    }
    return 0; // (an argument)
  };
  auto live_at = [&](const kir::Value *value, u32 use) {
    if (adaptor.val_ignore_in_liveness_analysis(value)) {
      return true;
    }
    const auto &liveness = analyzer.liveness_info(adaptor.val_local_idx(value));
    const u32 def = block_of(value);
    // (a phi no instruction uses ends before its block)
    return static_cast<u32>(liveness.first) <= def &&
           static_cast<u32>(liveness.first) <= use &&
           static_cast<u32>(liveness.last) >= use;
  };
  for (u32 i = 0; i < block_count; ++i) {
    const kir::BasicBlock *block = adaptor.blocks[analyzer.block_layout[i]].block;
    for (const kir::Instruction *inst = block->first; inst; inst = inst->next) {
      if (auto *phi = llvm::dyn_cast<kir::PHINode>(inst)) {
        for (u32 slot = 0; slot < phi->getNumIncomingValues(); ++slot) {
          const kir::BasicBlock *from = phi->getIncomingBlock(slot);
          if (adaptor.block_info2(from->number) == 0) {
            continue; // (unreachable: no place in the layout)
          }
          const u32 use = adaptor.block_info(from->number);
          if (!live_at(phi->getIncomingValue(slot), use) || !live_at(phi, use)) {
            return "a value not live at a use";
          }
        }
        continue;
      }
      for (u32 n = 0; n < inst->operandCount; ++n) {
        if (!live_at(inst->operandList[n], i)) {
          return "a value not live at a use";
        }
      }
      if (auto *call = llvm::dyn_cast<kir::CallBase>(inst);
          call && !live_at(call->callee, i)) {
        return "a value not live at a use";
      }
      if (i >= region && !adaptor.inst_results(inst).empty()) {
        // (a funclet's value: its liveness inside its funclet's blocks)
        const auto &liveness = analyzer.liveness_info(adaptor.val_local_idx(inst));
        const u32 funclet = analyzer.block_funclet(BlockIndex(i));
        if (analyzer.block_funclet(liveness.first) != funclet ||
            analyzer.block_funclet(liveness.last) != funclet) {
          return "a funclet's value live outside it";
        }
      }
    }
  }
  return nullptr;
}

} // namespace

KirCompiler::FuncletLayoutCheck
    KirCompiler::check_funclet_layout(kir::Module &mod) {
  FuncletLayoutCheck check;
  KirAdaptor adaptor;
  adaptor.switch_module(mod);
  tpde::Analyzer<KirAdaptor> analyzer(&adaptor);
  for (kir::Function *function : adaptor.funcs()) {
    if (function->isDeclarationForLinker() || !function->hasPersonalityFn() ||
        !has_windows_pad(*function)) {
      continue;
    }
    if (!adaptor.switch_func(function)) {
      if (adaptor.funclet_refusal) {
        check.refused.emplace_back(std::string(function->getName()),
                                   adaptor.funclet_refusal);
      }
      continue;
    }
    if (adaptor.cur_funclet_count() == 0) {
      continue; // (catches alone)
    }
    analyzer.switch_func(function);
    check.functions += analyzer.funclets_in_layout != 0;
    check.funclets += analyzer.funclets_in_layout;
    if (const char *rule = broken_rule(adaptor, analyzer)) {
      check.broken.emplace_back(std::string(function->getName()), rule);
    }
  }
  return check;
}

} // namespace tpde_kir
