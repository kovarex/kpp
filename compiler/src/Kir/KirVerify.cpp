// kir's check of a module's functions before TPDE compiles them (verify): what LLVM's verifier checks of their blocks
// and values and the reader does not (KirReader.cpp checks names, operand types and terminators), and what TPDE's code
// rests on:
// - each value's definition dominates its uses: the instruction that uses it, or, for a phi, the end of the block the
//   phi takes it from; an invoke's result is defined on the edge to its normal destination alone. Uses in blocks the
//   entry does not reach are not checked, as LLVM's verifier does not check them: TPDE compiles no such block;
// - a block's phis come first, and a phi takes one value for each branch to its block (the same one for each of
//   several branches from one block);
// - the entry block is no branch's target;
// - a landingpad is its block's first instruction after the phis, in a function with a personality, and only invokes'
//   unwind edges reach its block; each invoke unwinds to such a block, or (Windows' funclets) to a catchswitch's or a
//   cleanuppad's, which are their blocks' first after the phis too, as a catchpad is;
// - a switch names each value once.
// A text that breaks one of them is a mistake of kpp's code generation, which LLVM's verifier rejects where LLVM reads
// the module: without the check TPDE would compile it to wrong code, silently.
#include "Kir.hpp"

#include <llvm/ADT/SmallString.h>

#include <algorithm>

namespace kir
{
  namespace
  {
    constexpr uint32_t none = ~0u;

    // Whether two operands are the same value: the same object, or constants that LLVM, which keeps one object of each
    // constant, would make one (kir keeps one of each small integer only).
    bool sameValue(const Value* a, const Value* b)
    {
      if (a == b)
        return true;
      if (a->kind != b->kind || a->type != b->type || a->subclassData != b->subclassData || a->flags != b->flags)
        return false;
      switch (a->kind)
      {
        case Value::ConstantIntVal: return static_cast<const ConstantInt*>(a)->value == static_cast<const ConstantInt*>(b)->value;
        case Value::ConstantFPVal: return static_cast<const ConstantFP*>(a)->value.bitwiseIsEqual(static_cast<const ConstantFP*>(b)->value);
        case Value::UndefValueVal:
        case Value::PoisonValueVal:
        case Value::ConstantPointerNullVal:
        case Value::ConstantAggregateZeroVal:
        case Value::ConstantTokenNoneVal:
        case Value::ConstantTargetNoneVal: return true;
        case Value::ConstantDataArrayVal:
        case Value::ConstantDataVectorVal:
          return static_cast<const ConstantDataSequential*>(a)->data == static_cast<const ConstantDataSequential*>(b)->data;
        case Value::ConstantExprVal:
        {
          const auto* x = static_cast<const ConstantExpr*>(a);
          const auto* y = static_cast<const ConstantExpr*>(b);
          if (x->sourceElementType != y->sourceElementType || x->inBounds != y->inBounds || x->predicate != y->predicate)
            return false;
          [[fallthrough]];
        }
        case Value::ConstantArrayVal:
        case Value::ConstantStructVal:
        case Value::ConstantVectorVal:
        {
          const auto* x = static_cast<const ConstantWithOperands*>(a);
          const auto* y = static_cast<const ConstantWithOperands*>(b);
          if (x->operandCount != y->operandCount)
            return false;
          for (unsigned i = 0; i < x->operandCount; ++i)
            if (!sameValue(x->operandList[i], y->operandList[i]))
              return false;
          return true;
        }
        default: return false;
      }
    }

    // One function's check at a time; its arrays keep their memory from one function to the next.
    struct Checker
    {
      const Function* function = nullptr;
      BasicBlock* const* blocks = nullptr;
      std::string error;
      // Per block, by its number: its predecessors (preds[predStart[b]] up to preds[predStart[b + 1]], one for each branch
      // to it), its place in reverse postorder (none where the entry does not reach it), its immediate dominator, and the
      // times a depth-first walk of the dominator tree enters and leaves it.
      std::vector<uint32_t> predStart, preds, cursor, order, rpo, idom, childStart, children, enter, leave;
      // (a phi's check: the branches from each block not yet matched, and the value it takes from each block)
      std::vector<uint32_t> count;
      std::vector<const Value*> taken;
      std::vector<std::pair<uint32_t, uint32_t>> stack;
      std::vector<const llvm::APInt*> cases;

      bool reachable(uint32_t block) const { return rpo[block] != none; }
      uint32_t predCount(uint32_t block) const { return predStart[block + 1] - predStart[block]; }

      // DominatorTree::dominates of two blocks: every block dominates one the entry does not reach, which dominates none.
      bool dominates(uint32_t a, uint32_t b) const
      {
        if (a == b || !reachable(b))
          return true;
        if (!reachable(a))
          return false;
        return enter[a] <= enter[b] && leave[b] <= leave[a];
      }

      // DominatorTree::dominates of the edge from `start` to `end` and block `use`.
      bool edgeDominates(uint32_t start, uint32_t end, uint32_t use) const
      {
        if (!dominates(end, use))
          return false;
        if (predCount(end) == 1)
          return true;
        bool fromStart = false;
        for (uint32_t k = predStart[end]; k < predStart[end + 1]; ++k)
        {
          uint32_t pred = preds[k];
          if (pred == start)
          {
            if (fromStart) // (two edges from start: neither dominates anything)
              return false;
            fromStart = true;
            continue;
          }
          if (!dominates(end, pred))
            return false;
        }
        return true;
      }

      // Whether value's definition dominates its use by `user`, an instruction other than a phi, of a block the entry
      // reaches.
      bool definedFor(const Value* value, const Instruction* user) const
      {
        if (value->kind != Value::InstructionVal)
          return true; // (an argument, a constant)
        const auto* definition = static_cast<const Instruction*>(value);
        uint32_t defined = definition->parent->number, use = user->parent->number;
        if (!reachable(defined))
          return false;
        if (definition->getOpcode() == Instruction::Invoke)
          return edgeDominates(defined, static_cast<const InvokeInst*>(definition)->normalDest->number, use);
        if (defined != use)
          return dominates(defined, use);
        return definition->number < user->number;
      }

      // Whether value's definition dominates the end of block `from` (one the entry reaches), whose branch to the block
      // of `phi` the phi takes it on.
      bool definedAtEnd(const Value* value, const PHINode* phi, uint32_t from) const
      {
        if (value->kind != Value::InstructionVal)
          return true;
        const auto* definition = static_cast<const Instruction*>(value);
        uint32_t defined = definition->parent->number;
        if (!reachable(defined))
          return false;
        if (definition->getOpcode() == Instruction::Invoke)
        {
          uint32_t normal = static_cast<const InvokeInst*>(definition)->normalDest->number;
          if (phi->parent->number == normal && from == defined)
            return true;
          return edgeDominates(defined, normal, from);
        }
        return dominates(defined, from);
      }

      // An instruction as its text writes it: its first line.
      std::string text(const Instruction* instruction) const
      {
        std::string_view body = function->body;
        size_t from = std::min<size_t>(instruction->at, body.size());
        size_t to = body.find('\n', from);
        std::string_view line = body.substr(from, (to == std::string_view::npos ? body.size() : to) - from);
        while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
          line.remove_suffix(1);
        return "`" + std::string(line) + "`";
      }

      std::string name(uint32_t block) const
      {
        std::string_view label = blocks[block]->label;
        return label.empty() ? "block " + std::to_string(block) : "%" + std::string(label);
      }

      bool fail(std::string message)
      {
        error = "@" + std::string(function->name) + ": " + message;
        return false;
      }

      // The blocks in reverse postorder from the entry, then each one's immediate dominator (Cooper, Harvey and Kennedy's
      // iteration over reverse postorder), then the dominator tree's enter and leave times.
      void dominators()
      {
        const unsigned n = function->blockCount;
        rpo.assign(n, none);
        order.clear();
        stack.clear();
        rpo[0] = 0; // (rpo marks a block seen until its place is known)
        stack.push_back({0, 0});
        while (!stack.empty())
        {
          uint32_t block = stack.back().first, next = stack.back().second;
          const Instruction* terminator = blocks[block]->last;
          if (next < terminator->getNumSuccessors())
          {
            stack.back().second++;
            uint32_t successor = terminator->getSuccessor(next)->number;
            if (rpo[successor] == none)
            {
              rpo[successor] = 0;
              stack.push_back({successor, 0});
            }
            continue;
          }
          order.push_back(block);
          stack.pop_back();
        }
        std::reverse(order.begin(), order.end());
        for (uint32_t i = 0; i < order.size(); ++i)
          rpo[order[i]] = i;
        idom.assign(n, none);
        idom[0] = 0;
        for (bool changed = true; changed;)
        {
          changed = false;
          for (uint32_t i = 1; i < order.size(); ++i)
          {
            uint32_t block = order[i], chosen = none;
            for (uint32_t k = predStart[block]; k < predStart[block + 1]; ++k)
            {
              uint32_t pred = preds[k];
              if (idom[pred] == none) // (unreachable, or not yet given one)
                continue;
              if (chosen == none)
              {
                chosen = pred;
                continue;
              }
              uint32_t a = pred;
              while (a != chosen)
              {
                while (rpo[a] > rpo[chosen])
                  a = idom[a];
                while (rpo[chosen] > rpo[a])
                  chosen = idom[chosen];
              }
            }
            if (idom[block] != chosen)
            {
              idom[block] = chosen;
              changed = true;
            }
          }
        }
        childStart.assign(n + 1, 0);
        for (uint32_t i = 1; i < order.size(); ++i)
          childStart[idom[order[i]] + 1]++;
        for (uint32_t b = 0; b < n; ++b)
          childStart[b + 1] += childStart[b];
        children.resize(childStart[n]);
        cursor.assign(childStart.begin(), childStart.end() - 1);
        for (uint32_t i = 1; i < order.size(); ++i)
          children[cursor[idom[order[i]]]++] = order[i];
        enter.assign(n, 0);
        leave.assign(n, 0);
        uint32_t time = 0;
        enter[0] = time++;
        stack.push_back({0, childStart[0]});
        while (!stack.empty())
        {
          uint32_t block = stack.back().first, next = stack.back().second;
          if (next < childStart[block + 1])
          {
            stack.back().second++;
            uint32_t child = children[next];
            enter[child] = time++;
            stack.push_back({child, childStart[child]});
            continue;
          }
          leave[block] = time++;
          stack.pop_back();
        }
      }

      // A phi's incoming values against its block's predecessors: one for each branch, the same for each of several
      // branches from one block.
      bool phiMatches(const PHINode* phi, uint32_t block)
      {
        if (phi->operandCount != predCount(block))
          return fail("the phi " + text(phi) + " takes " + std::to_string(phi->operandCount) + " values in " + name(block) +
                      ", which " + std::to_string(predCount(block)) + " branches reach");
        for (uint32_t k = predStart[block]; k < predStart[block + 1]; ++k)
          count[preds[k]]++;
        uint32_t wrong = none;
        bool twice = false;
        for (unsigned i = 0; i < phi->operandCount; ++i)
        {
          uint32_t from = phi->incomingBlocks[i]->number;
          if (count[from] == 0)
          {
            wrong = from;
            break;
          }
          count[from]--;
          if (!taken[from])
            taken[from] = phi->operandList[i];
          else if (!sameValue(taken[from], phi->operandList[i]))
          {
            wrong = from;
            twice = true;
            break;
          }
        }
        for (uint32_t k = predStart[block]; k < predStart[block + 1]; ++k)
        {
          count[preds[k]] = 0;
          taken[preds[k]] = nullptr;
        }
        if (wrong == none)
          return true;
        if (twice)
          return fail("the phi " + text(phi) + " takes two values from " + name(wrong));
        if (std::find(preds.begin() + predStart[block], preds.begin() + predStart[block + 1], wrong) == preds.begin() + predStart[block + 1])
          return fail("the phi " + text(phi) + " takes a value from " + name(wrong) + ", which does not branch to " + name(block));
        return fail("the phi " + text(phi) + " takes more values from " + name(wrong) + " than it has branches to " + name(block));
      }

      // A landingpad, its block's first instruction after the phis: its function has a personality, and only invokes'
      // unwind edges reach its block.
      bool padReached(const Instruction* pad, uint32_t block)
      {
        if (!function->personality)
          return fail("the landingpad " + text(pad) + " is in a function without a personality");
        for (uint32_t k = predStart[block]; k < predStart[block + 1]; ++k)
        {
          const Instruction* terminator = blocks[preds[k]]->last;
          const auto* invoke = terminator->getOpcode() == Instruction::Invoke ? static_cast<const InvokeInst*>(terminator) : nullptr;
          if (!invoke || invoke->unwindDest != blocks[block] || invoke->normalDest == blocks[block])
            return fail("the block of the landingpad " + text(pad) + ", " + name(block) + ", is reached from " + name(preds[k]) +
                        " otherwise than by an invoke's unwind edge");
        }
        return true;
      }

      bool check(const Function& checked)
      {
        function = &checked;
        blocks = checked.blockList;
        const unsigned n = checked.blockCount;
        // Each instruction's place in its block, and each block's predecessors.
        predStart.assign(n + 1, 0);
        for (uint32_t b = 0; b < n; ++b)
        {
          uint32_t place = 0;
          for (Instruction* instruction = blocks[b]->first; instruction; instruction = instruction->next)
            instruction->number = place++;
          const Instruction* terminator = blocks[b]->last;
          for (unsigned i = 0, successors = terminator->getNumSuccessors(); i < successors; ++i)
            predStart[terminator->getSuccessor(i)->number + 1]++;
        }
        for (uint32_t b = 0; b < n; ++b)
          predStart[b + 1] += predStart[b];
        preds.resize(predStart[n]);
        cursor.assign(predStart.begin(), predStart.end() - 1);
        for (uint32_t b = 0; b < n; ++b)
        {
          const Instruction* terminator = blocks[b]->last;
          for (unsigned i = 0, successors = terminator->getNumSuccessors(); i < successors; ++i)
            preds[cursor[terminator->getSuccessor(i)->number]++] = b;
        }
        if (predCount(0))
          return fail("its entry block, " + name(0) + ", is the target of a branch from " + name(preds[predStart[0]]));
        dominators();
        count.assign(n, 0);
        taken.assign(n, nullptr);
        for (uint32_t b = 0; b < n; ++b)
        {
          const bool live = reachable(b);
          const Instruction* instruction = blocks[b]->first;
          for (; instruction->getOpcode() == Instruction::PHI; instruction = instruction->next)
          {
            const auto* phi = static_cast<const PHINode*>(instruction);
            if (!phiMatches(phi, b))
              return false;
            if (!live)
              continue;
            for (unsigned i = 0; i < phi->operandCount; ++i)
            {
              uint32_t from = phi->incomingBlocks[i]->number;
              const Value* value = phi->operandList[i];
              if (reachable(from) && !definedAtEnd(value, phi, from))
                return fail("the phi " + text(phi) + " takes " + text(static_cast<const Instruction*>(value)) + " from " +
                            name(from) + ", whose end its definition does not dominate");
            }
          }
          // (instruction: the block's first after its phis, before or at its terminator)
          const Instruction* first = instruction;
          if (first->getOpcode() == Instruction::LandingPad && !padReached(first, b))
            return false;
          for (; instruction; instruction = instruction->next)
          {
            switch (instruction->getOpcode())
            {
              case Instruction::PHI: return fail("the phi " + text(instruction) + " comes after an instruction of its block that is not a phi");
              case Instruction::LandingPad:
              case Instruction::CatchSwitch:
              case Instruction::CatchPad:
              case Instruction::CleanupPad:
                if (instruction != first)
                  return fail("the " + std::string(instruction->getOpcodeName()) + " " + text(instruction) +
                              " comes after its block's first instruction that is not a phi");
                if (instruction->getOpcode() != Instruction::LandingPad && !checked.hasPersonalityFn())
                  return fail("the " + std::string(instruction->getOpcodeName()) + " " + text(instruction) +
                              " is in a function without a personality");
                break;
              case Instruction::Invoke:
              {
                const BasicBlock* unwind = static_cast<const InvokeInst*>(instruction)->unwindDest;
                unsigned pad = unwind->getFirstNonPHI()->getOpcode();
                if (pad != Instruction::LandingPad && pad != Instruction::CatchSwitch && pad != Instruction::CleanupPad)
                  return fail("the invoke " + text(instruction) + " unwinds to " + name(unwind->number) +
                              ", whose first instruction after its phis is not a landingpad, catchswitch or cleanuppad");
                break;
              }
              case Instruction::Switch:
              {
                const auto* switchInst = static_cast<const SwitchInst*>(instruction);
                cases.clear();
                for (unsigned i = 0; i < switchInst->caseCount; ++i)
                  cases.push_back(&switchInst->caseValues[i]->value);
                std::sort(cases.begin(), cases.end(), [](const llvm::APInt* x, const llvm::APInt* y) { return x->ult(*y); });
                for (size_t i = 1; i < cases.size(); ++i)
                  if (*cases[i] == *cases[i - 1])
                  {
                    llvm::SmallString<40> value;
                    cases[i]->toString(value, 10, true);
                    return fail("the switch " + text(instruction) + " names the value " + std::string(value.str()) + " twice");
                  }
                break;
              }
              default: break;
            }
            if (!live)
              continue;
            for (unsigned i = 0; i < instruction->operandCount; ++i)
            {
              const Value* value = instruction->operandList[i];
              if (!definedFor(value, instruction))
                return fail(text(instruction) + " uses " + text(static_cast<const Instruction*>(value)) +
                            ", whose definition does not dominate it");
            }
            if (instruction->getOpcode() == Instruction::Call || instruction->getOpcode() == Instruction::Invoke)
            {
              const Value* callee = static_cast<const CallBase*>(instruction)->callee;
              if (callee && !definedFor(callee, instruction))
                return fail(text(instruction) + " calls " + text(static_cast<const Instruction*>(callee)) +
                            ", whose definition does not dominate it");
              const Value* funclet = static_cast<const CallBase*>(instruction)->funclet;
              if (funclet && !definedFor(funclet, instruction))
                return fail(text(instruction) + " is in the funclet of " + text(static_cast<const Instruction*>(funclet)) +
                            ", whose definition does not dominate it");
            }
          }
        }
        return true;
      }
    };
  }

  bool verify(Module& module, std::string& error)
  {
    Checker checker;
    for (const Function* function : module.functions)
      if (function->defined && !checker.check(*function))
      {
        error = std::move(checker.error);
        return false;
      }
    return true;
  }
}
