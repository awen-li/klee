//===-- CFGPathPlanner.cpp ------------------------------------------------===//
// This file is distributed under the University of Illinois Open Source
// License. See LICENSE.TXT for details.
//===----------------------------------------------------------------------===//
#include "CFGPathPlanner.h"
#include "ExecutionState.h"
#include "klee/Module/KModule.h"
#include "klee/Module/KInstruction.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/GlobalAlias.h"
#include "llvm/IR/Instructions.h"
#include <deque>
#include <limits>
#include <queue>
#include <algorithm>
#include <set>

using namespace llvm;
using namespace klee;

namespace {
struct Frame {
  const Instruction *continuation;
  std::map<const Value *, const Value *> arguments;
};
struct Cursor {
  const Instruction *pc;
  std::vector<Frame> stack;
  std::vector<CFGPathDecision> decisions;
  std::set<unsigned> instructions;
  uint64_t steps = 0;
  uint64_t priority = 0;
  uint64_t order = 0;
  bool priorFailure = false;
  std::set<std::pair<const Instruction *, const BasicBlock *>> edges{};
  unsigned uncoveredEdges = 0;
  std::vector<CFGPathDecision> requiredPrefix{};
  bool feedbackContinuation = false;
};
// Resolve direct calls and constant function arguments passed through wrappers.
// Loads, phi/select values and symbolic call targets stay explicitly unresolved.
const Value *resolve(const Value *value, const Cursor &cursor) {
  std::set<const Value *> seen;
  while (seen.insert(value).second) {
    auto stripped = value->stripPointerCasts();
    if (stripped != value) { value = stripped; continue; }
    if (auto *alias = dyn_cast<GlobalAlias>(value)) {
      value = alias->getAliasee(); continue;
    }
    auto it = cursor.stack.back().arguments.find(value);
    if (it == cursor.stack.back().arguments.end()) return value;
    value = it->second;
  }
  return value;
}
void enumerateCFG(Cursor initial, unsigned nodeLimit, unsigned batchLimit,
               std::vector<CFGPathCandidate> &candidates,
               std::map<std::string, uint64_t> &limitations,
               const std::map<const Instruction *, unsigned> &ids,
               unsigned &totalExpanded, std::function<const char *()> resourceLimit) {
  unsigned expanded = 0;
  const unsigned begin = candidates.size();
  std::deque<Cursor> queue;
  queue.push_back(std::move(initial));
  auto save = [&](const Cursor &cursor, const Instruction *terminal) {
    CFGPathCandidate candidate{cursor.decisions, terminal, {}, {}};
    candidate.instructions.assign(cursor.instructions.begin(), cursor.instructions.end());
    std::set<std::pair<const Instruction *, const BasicBlock *>> edges;
    for (const auto &decision : cursor.decisions)
      edges.emplace(decision.instruction, decision.instruction->getSuccessor(decision.successor));
    candidate.edges.assign(edges.begin(), edges.end());
    candidates.push_back(std::move(candidate));
  };
  while (!queue.empty() && expanded < nodeLimit && candidates.size()-begin < batchLimit) {
    if (const char *reason = resourceLimit()) { ++limitations[reason]; break; }
    auto cursor = std::move(queue.front());
    queue.pop_front();
    while (cursor.pc && expanded < nodeLimit && candidates.size()-begin < batchLimit) {
      ++expanded;
      const Instruction *instruction = cursor.pc;
      // A root-return prefix stops before executing its return instruction.
      if (!(isa<ReturnInst>(instruction) && cursor.stack.size() == 1))
        cursor.instructions.insert(ids.at(instruction));
      if (auto *call = dyn_cast<CallBase>(instruction)) {
        if (!isa<CallInst>(call)) { ++limitations["unsupported_invoke_or_callbr"]; break; }
        auto *function = dyn_cast<Function>(resolve(call->getCalledOperand(), cursor));
        if (!function) { ++limitations["unresolved_indirect_call"]; break; }
        if (function->isDeclaration() || function->isIntrinsic()) {
          if (call->doesNotReturn()) { ++limitations["external_noreturn"]; break; }
          cursor.pc = instruction->getNextNode(); continue;
        }
        Frame frame{instruction->getNextNode(), {}};
        for (const auto &argument : function->args())
          if (argument.getArgNo() < call->arg_size())
            frame.arguments[&argument] = resolve(call->getArgOperand(argument.getArgNo()), cursor);
        cursor.stack.push_back(std::move(frame));
        cursor.pc = &function->getEntryBlock().front();
        continue;
      }
      if (isa<ReturnInst>(instruction)) {
        auto next = cursor.stack.back().continuation;
        cursor.stack.pop_back();
        if (cursor.stack.empty()) {
          save(cursor, instruction); break;
        }
        cursor.pc = next; continue;
      }
      if (!instruction->isTerminator()) {
        cursor.pc = instruction->getNextNode(); continue;
      }
      if (auto *branch = dyn_cast<BranchInst>(instruction)) {
        if (branch->isUnconditional()) {
          cursor.pc = &branch->getSuccessor(0)->front(); continue;
        }
      } else if (!isa<SwitchInst>(instruction)) {
        ++limitations["unsupported_terminator"]; break;
      }

      // Enumerate distinct successor blocks for switches. Their runtime guard
      // is the disjunction of all case values leading to that block.
      std::set<const BasicBlock *> destinations;
      for (unsigned successor = 0; successor < instruction->getNumSuccessors(); ++successor)
        destinations.insert(instruction->getSuccessor(successor));
      const auto count = isa<SwitchInst>(instruction) ? destinations.size() : instruction->getNumSuccessors();
      if (count > batchLimit) { ++limitations["branch_fanout_exceeds_batch"]; break; }
      // Never admit just part of a switch's successors. The existing parent
      // prefix remains a frontier and can be expanded in a later batch.
      if (count > batchLimit-(candidates.size()-begin)) {
        ++limitations["batch_candidates"]; break;
      }
      std::set<const BasicBlock *> seen;
      for (unsigned successor = 0; successor < instruction->getNumSuccessors(); ++successor) {
        const auto *target = instruction->getSuccessor(successor);
        if (isa<SwitchInst>(instruction) && !seen.insert(target).second) continue;
        auto next = cursor;
        next.decisions.push_back({instruction, successor});
        next.pc = &target->front();
        save(next, nullptr);
        queue.push_back(std::move(next));
      }
      break;
    }
  }
  if (expanded >= nodeLimit) ++limitations["planning_nodes"];
  if (candidates.size()-begin >= batchLimit && !queue.empty()) ++limitations["batch_candidates"];
  totalExpanded += expanded;
}

} // namespace

// A persistent structural search per actually reached entry context. Only
// complete, call/return-balanced routes enter the candidate pool. The queue is
// retained across batches: resource/work limits never turn prefixes into paths.
struct klee::CFGRouteSearch {
  struct Later {
    bool operator()(const Cursor &a, const Cursor &b) const {
      if (a.feedbackContinuation != b.feedbackContinuation) return !a.feedbackContinuation;
      if (a.feedbackContinuation && a.requiredPrefix.size() != b.requiredPrefix.size())
        return a.requiredPrefix.size() < b.requiredPrefix.size();
      if (a.priorFailure != b.priorFailure) return a.priorFailure;
      // Discount the first traversal of each currently uncovered branch
      // outcome. All other IR steps retain unit cost. Unlike a pure novelty
      // score or ratio, this cannot make an arbitrarily long detour cheaper
      // than returning through already-covered code. No tuning weight is used.
      const auto aCost = a.priority - a.uncoveredEdges;
      const auto bCost = b.priority - b.uncoveredEdges;
      if (aCost != bCost) return aCost > bCost;
      if (a.uncoveredEdges != b.uncoveredEdges) return a.uncoveredEdges < b.uncoveredEdges;
      return std::tie(a.priority, a.order) > std::tie(b.priority, b.order);
    }
  };
  // pop_heap permits moving the cursor instead of copying its full branch,
  // call and instruction histories through priority_queue's const top().
  std::vector<Cursor> pending;
  void push(Cursor cursor) {
    pending.push_back(std::move(cursor));
    std::push_heap(pending.begin(), pending.end(), Later{});
  }
  Cursor pop() {
    std::pop_heap(pending.begin(), pending.end(), Later{});
    auto cursor = std::move(pending.back());
    pending.pop_back();
    return cursor;
  }
  std::vector<CFGPathCandidate> pool;
  std::deque<std::vector<CFGPathDecision>> repairs;
  std::set<std::vector<std::pair<const Instruction *, unsigned>>> emittedRoutes;
  struct PrefixNode {
    std::map<std::pair<const Instruction *, unsigned>, size_t> next;
    int64_t proof = -1;
  };
  // An activation-local trie: a membership query follows the route once,
  // rather than comparing it with every failed prefix. Nodes have stable
  // indices, avoiding recursive destruction of long branch histories.
  std::vector<PrefixNode> failedPrefixes{1};
  void noteFailure(const std::vector<CFGPathDecision> &decisions, unsigned position, unsigned proof) {
    size_t node = 0;
    for (unsigned i = 0; i <= position; ++i) {
      if (failedPrefixes[node].proof >= 0) return;
      auto key = std::make_pair(decisions.at(i).instruction, decisions.at(i).successor);
      auto found = failedPrefixes[node].next.find(key);
      if (found != failedPrefixes[node].next.end()) node = found->second;
      else {
        const auto next = failedPrefixes.size();
        failedPrefixes[node].next.emplace(key, next);
        failedPrefixes.emplace_back();
        node = next;
      }
    }
    failedPrefixes[node].proof = proof;
  }
  int64_t failureProof(const std::vector<CFGPathDecision> &decisions) const {
    size_t node = 0;
    for (const auto &decision : decisions) {
      if (failedPrefixes[node].proof >= 0) return failedPrefixes[node].proof;
      auto found = failedPrefixes[node].next.find({decision.instruction, decision.successor});
      if (found == failedPrefixes[node].next.end()) return -1;
      node = found->second;
    }
    return failedPrefixes[node].proof;
  }
  uint64_t order = 0;
};

CFGPathPlanner::~CFGPathPlanner() = default;

bool CFGPathPlanner::routesExhausted(unsigned activation) const {
  auto it = searches.find(activation);
  return it != searches.end() && it->second->pending.empty() && it->second->pool.empty() && it->second->repairs.empty();
}

void CFGPathPlanner::noteInfeasible(unsigned activation, unsigned candidate, unsigned position, unsigned proof) {
  auto it = searches.find(activation);
  if (it == searches.end()) return;
  const auto &decisions = candidates.at(candidate).decisions;
  it->second->noteFailure(decisions, position, proof);
  // Repair the failed suffix of a complete route using its actually reached
  // prefix. Alternative successors still require native feasibility checking.
  std::set<const BasicBlock *> seen;
  auto *branch = decisions.at(position).instruction;
  for (unsigned k = 0; k < branch->getNumSuccessors(); ++k) {
    if (branch->getSuccessor(k) == branch->getSuccessor(decisions[position].successor) ||
        !seen.insert(branch->getSuccessor(k)).second) continue;
    std::vector<CFGPathDecision> prefix(decisions.begin(), decisions.begin()+position);
    prefix.push_back({branch, k});
    if (it->second->failureProof(prefix) < 0) it->second->repairs.push_back(std::move(prefix));
  }
}

int64_t CFGPathPlanner::rejectedPrefix(unsigned activation, unsigned candidate) const {
  auto it = searches.find(activation);
  return it == searches.end() ? -1 : it->second->failureProof(candidates.at(candidate).decisions);
}

unsigned CFGPathPlanner::selectBatch(unsigned activation,
    const std::set<std::pair<const Instruction *, const BasicBlock *>> &covered,
    std::function<const char *()> resourceLimit) {
  auto &owned = searches[activation];
  if (!owned) {
    owned = std::make_unique<CFGRouteSearch>();
    owned->push(Cursor{routeEntry, {{nullptr, {}}}, {}, {}});
  }
  auto &search = *owned;
  const unsigned begin = candidates.size();
  if (knownCoverageClosure && !reachableEdges.empty() && std::all_of(
      reachableEdges.begin(), reachableEdges.end(), [&](const auto &edge) { return covered.count(edge); })) {
    // All structural branch outcomes in this entry's supported call closure
    // have actual coverage. More loop iterations cannot add branch coverage.
    search.pending.clear(); search.pool.clear(); search.repairs.clear();
    return begin;
  }
  auto uncovered = [&](const Cursor &cursor) {
    unsigned gain = 0;
    for (const auto &edge : cursor.edges) gain += !covered.count(edge);
    return gain;
  };
  // Feedback changes priority, not reachability. Hints only accumulate and
  // actual coverage only grows, so a pending key can only worsen. Refresh it
  // lazily when popped; a changed key is reinserted before any IR expansion.
  // This preserves the priority policy without rebuilding the entire queue.
  search.pool.erase(std::remove_if(search.pool.begin(), search.pool.end(), [&](const auto &candidate) {
    return search.failureProof(candidate.decisions) >= 0;
  }), search.pool.end());
  auto enqueue = [&](Cursor cursor) {
    if (search.failureProof(cursor.decisions) >= 0) return;
    // An optimistic return distance ignores callee cost, but includes the
    // actual return continuations. It is structural guidance, not feasibility.
    auto distance = returnDistance.find(cursor.pc);
    if (distance == returnDistance.end()) { ++limitsReached["no_structural_return"]; return; }
    cursor.priority = cursor.steps + distance->second;
    for (const auto &frame : cursor.stack) if (frame.continuation) {
      auto d = returnDistance.find(frame.continuation);
      if (d == returnDistance.end()) { ++limitsReached["no_structural_return"]; return; }
      cursor.priority += d->second;
    }
    cursor.order = search.order++;
    cursor.uncoveredEdges = uncovered(cursor);
    search.push(std::move(cursor));
  };
  while (!search.repairs.empty()) {
    Cursor cursor{routeEntry, {{nullptr, {}}}, {}, {}};
    cursor.requiredPrefix = std::move(search.repairs.front());
    cursor.feedbackContinuation = true;
    search.repairs.pop_front();
    enqueue(std::move(cursor));
  }
  unsigned work = 0;
  while (!search.pending.empty() && work < limits.nodes) {
    if (const char *reason = resourceLimit()) { ++limitsReached[reason]; break; }
    auto cursor = search.pop();
    if (search.failureProof(cursor.decisions) >= 0) continue;
    const auto gain = uncovered(cursor);
    if (gain != cursor.uncoveredEdges) {
      cursor.uncoveredEdges = gain;
      search.push(std::move(cursor));
      continue;
    }
    bool suspended = false;
    while (cursor.pc && work < limits.nodes) {
      if (const char *reason = resourceLimit()) { ++limitsReached[reason]; suspended = true; break; }
      ++work; ++cursor.steps;
      const Instruction *instruction = cursor.pc;
      cursor.instructions.insert(ids.at(instruction));
      if (auto *call = dyn_cast<CallBase>(instruction)) {
        if (!isa<CallInst>(call)) { ++limitsReached["unsupported_invoke_or_callbr"]; break; }
        auto *function = dyn_cast<Function>(resolve(call->getCalledOperand(), cursor));
        if (!function) { ++limitsReached["unresolved_indirect_call"]; break; }
        if (function->isDeclaration() || function->isIntrinsic()) {
          if (call->doesNotReturn()) { ++limitsReached["external_noreturn"]; break; }
          cursor.pc = instruction->getNextNode(); continue;
        }
        Frame frame{instruction->getNextNode(), {}};
        for (const auto &argument : function->args())
          if (argument.getArgNo() < call->arg_size())
            frame.arguments[&argument] = resolve(call->getArgOperand(argument.getArgNo()), cursor);
        cursor.stack.push_back(std::move(frame));
        cursor.pc = &function->getEntryBlock().front();
        enqueue(std::move(cursor)); cursor.pc = nullptr; break;
      }
      if (isa<ReturnInst>(instruction)) {
        auto next = cursor.stack.back().continuation;
        cursor.stack.pop_back();
        if (cursor.stack.empty()) {
          std::vector<std::pair<const Instruction *, unsigned>> signature;
          for (const auto &d : cursor.decisions) signature.emplace_back(d.instruction, d.successor);
          if (search.emittedRoutes.count(signature)) { cursor.pc = nullptr; break; }
          CFGPathCandidate candidate{cursor.decisions, instruction, {}, {}};
          candidate.feedbackContinuation = cursor.feedbackContinuation;
          candidate.feedbackDepth = cursor.requiredPrefix.size();
          candidate.instructions.assign(cursor.instructions.begin(), cursor.instructions.end());
          std::set<std::pair<const Instruction *, const BasicBlock *>> edges;
          for (const auto &decision : cursor.decisions)
            edges.emplace(decision.instruction, decision.instruction->getSuccessor(decision.successor));
          candidate.edges.assign(edges.begin(), edges.end());
          search.pool.push_back(std::move(candidate));
          cursor.pc = nullptr; break;
        }
        cursor.pc = next; continue;
      }
      if (!instruction->isTerminator()) { cursor.pc = instruction->getNextNode(); continue; }
      if (auto *branch = dyn_cast<BranchInst>(instruction)) {
        if (branch->isUnconditional()) {
          cursor.pc = &branch->getSuccessor(0)->front(); continue;
        }
      } else if (!isa<SwitchInst>(instruction)) { ++limitsReached["unsupported_terminator"]; break; }
      std::set<const BasicBlock *> seen;
      for (unsigned successor = 0; successor < instruction->getNumSuccessors(); ++successor) {
        if (cursor.decisions.size() < cursor.requiredPrefix.size()) {
          const auto &required = cursor.requiredPrefix[cursor.decisions.size()];
          if (required.instruction != instruction || required.successor != successor) continue;
        }
        const auto *target = instruction->getSuccessor(successor);
        if (isa<SwitchInst>(instruction) && !seen.insert(target).second) continue;
        auto next = cursor;
        next.decisions.push_back({instruction, successor});
        next.edges.emplace(instruction, target);
        next.pc = &target->front();
        enqueue(std::move(next));
      }
      cursor.pc = nullptr; break;
    }
    if (cursor.pc && (work >= limits.nodes || suspended)) enqueue(std::move(cursor));
    if (suspended) break;
  }
  expanded += work;
  if (work >= limits.nodes && !search.pending.empty()) ++limitsReached["planning_nodes"];
  // Prefer repairs after the deepest reached prefix, then greedy marginal
  // branch coverage within each repair-depth group. Each selected route is
  // removed permanently. The union includes earlier choices
  // in this batch, not merely coverage observed before the batch started.
  auto unionEdges = covered;
  while (!search.pool.empty() && candidates.size()-begin < BatchCandidates) {
    if (const char *reason = resourceLimit()) { ++limitsReached[reason]; break; }
    size_t best = 0; unsigned bestGain = 0;
    for (size_t i = 0; i < search.pool.size(); ++i) {
      if (const char *reason = resourceLimit()) { ++limitsReached[reason]; return begin; }
      unsigned gain = 0;
      for (const auto &edge : search.pool[i].edges) gain += !unionEdges.count(edge);
      if (i == 0 || std::make_tuple(search.pool[i].feedbackDepth, gain,
            -static_cast<long>(search.pool[i].decisions.size())) >
          std::make_tuple(search.pool[best].feedbackDepth, bestGain,
            -static_cast<long>(search.pool[best].decisions.size()))) {
        best = i; bestGain = gain;
      }
    }
    auto candidate = std::move(search.pool[best]);
    std::vector<std::pair<const Instruction *, unsigned>> signature;
    for (const auto &d : candidate.decisions) signature.emplace_back(d.instruction, d.successor);
    if (!search.emittedRoutes.insert(std::move(signature)).second) {
      search.pool.erase(search.pool.begin()+best); continue;
    }
    unionEdges.insert(candidate.edges.begin(), candidate.edges.end());
    candidates.push_back(std::move(candidate));
    search.pool.erase(search.pool.begin()+best);
  }
  return begin;
}

CFGPathPlanner::CFGPathPlanner(KModule &module, Function &entry,
                               CFGPathLimits limits,
                               std::function<const char *()> resourceLimit) : limits(limits) {
  for (const auto &function : module.functions)
    for (unsigned n = 0; n < function->numInstructions; ++n)
      ids.emplace(function->instructions[n]->inst, function->instructions[n]->info->id);
  routeEntry = &entry.getEntryBlock().front();
  if (limits.coverage) {
    std::set<const Instruction *> visited;
    std::vector<const Instruction *> todo{routeEntry};
    while (!todo.empty()) {
      const auto *i = todo.back(); todo.pop_back();
      if (!visited.insert(i).second) continue;
      if (const auto *call = dyn_cast<CallBase>(i)) {
        const auto *callee = dyn_cast<Function>(call->getCalledOperand()->stripPointerCasts());
        if (!callee) knownCoverageClosure = false;
        else if (!callee->isDeclaration() && !callee->isIntrinsic()) todo.push_back(&callee->getEntryBlock().front());
      }
      if (i->isTerminator()) {
        for (unsigned k = 0; k < i->getNumSuccessors(); ++k) {
          todo.push_back(&i->getSuccessor(k)->front());
          if (isa<SwitchInst>(i) || (isa<BranchInst>(i) && cast<BranchInst>(i)->isConditional()))
            reachableEdges.emplace(i, i->getSuccessor(k));
        }
      } else if (i->getNextNode()) todo.push_back(i->getNextNode());
    }
    // Unit-weight reverse instruction graph, with calls provisionally treated
    // as returning. Actual planning below expands defined callees explicitly.
    std::map<const Instruction *, std::vector<const Instruction *>> predecessors;
    std::deque<const Instruction *> queue;
    for (const auto &function : module.functions)
      for (unsigned n = 0; n < function->numInstructions; ++n) {
        const auto *i = function->instructions[n]->inst;
        if (isa<ReturnInst>(i)) { returnDistance[i] = 0; queue.push_back(i); }
        if (i->isTerminator()) {
          for (unsigned k = 0; k < i->getNumSuccessors(); ++k)
            predecessors[&i->getSuccessor(k)->front()].push_back(i);
        } else if (i->getNextNode()) predecessors[i->getNextNode()].push_back(i);
      }
    while (!queue.empty()) {
      auto *i = queue.front(); queue.pop_front();
      for (auto *previous : predecessors[i]) if (!returnDistance.count(previous)) {
        returnDistance[previous] = returnDistance[i]+1; queue.push_back(previous);
      }
    }
    return;
  }
  enumerateCFG({&entry.getEntryBlock().front(), {{nullptr, {}}}, {}, {}},
    limits.nodes, limits.coverage ? BatchCandidates : std::numeric_limits<unsigned>::max(),
    candidates, limitsReached, ids, expanded, resourceLimit);
}

json::Object CFGPathPlanner::report(unsigned begin) const {
  json::Array paths;
  for (unsigned n = begin; n < candidates.size(); ++n) {
    json::Array decisions;
    for (const auto &decision : candidates[n].decisions)
      decisions.push_back(json::Object{{"instruction_id", ids.at(decision.instruction)},
        {"function", decision.instruction->getFunction()->getName()},
        {"successor", decision.successor}});
    json::Array instructions, edges;
    for (auto id : candidates[n].instructions) instructions.push_back(id);
    // Sort serialized identities, not allocator-dependent pointer addresses.
    std::set<std::pair<unsigned, unsigned>> orderedEdges;
    for (const auto &edge : candidates[n].edges)
      orderedEdges.emplace(ids.at(edge.first), ids.at(&edge.second->front()));
    for (const auto &edge : orderedEdges)
      edges.push_back(json::Object{{"instruction_id", edge.first},
        {"successor_instruction_id", edge.second}});
    paths.push_back(json::Object{{"id", n}, {"decisions", std::move(decisions)},
      {"prior_failure_hint", candidates[n].priorFailure},
      {"potential_instruction_ids", std::move(instructions)},
      {"potential_cfg_edges", std::move(edges)},
      {"feedback_continuation", candidates[n].feedbackContinuation},
      {"terminal_instruction_id", candidates[n].terminal ? json::Value(ids.at(candidates[n].terminal)) : json::Value(nullptr)},
      {"kind", candidates[n].terminal ? "entry_return" : "branch_prefix"}});
  }
  json::Object exclusions;
  for (const auto &item : limitsReached) exclusions[item.first] = item.second;
  return json::Object{{"schema", "klee-cfg-paths:v1"},
    {"variant", "bounded_cfg_paths"}, {"complete_exploration", false},
    {"selection", limits.coverage ? "coverage_gain" : "breadth_first_branch_prefixes"},
    {"coverage_prediction_is_execution_evidence", false},
    {"candidate_count", candidates.size()}, {"expanded_nodes", expanded},
    {"limits", json::Object{{"nodes", limits.nodes}}},
    {"limitations", std::move(exclusions)}, {"paths", std::move(paths)}};
}
