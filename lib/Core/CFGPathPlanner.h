//===-- CFGPathPlanner.h ----------------------------------------*- C++ -*-===//
// This file is distributed under the University of Illinois Open Source
// License. See LICENSE.TXT for details.
//===----------------------------------------------------------------------===//
#ifndef KLEE_CFG_PATH_PLANNER_H
#define KLEE_CFG_PATH_PLANNER_H

#include "llvm/Support/JSON.h"
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <vector>

namespace llvm { class Instruction; class Function; class BasicBlock; }
namespace klee {
class KModule;
class ExecutionState;
struct CFGRouteSearch;

/// Structural candidates, never evidence of feasibility. Decisions include
/// concrete as well as symbolic branches and are tied to the prepared module.
struct CFGPathDecision {
  const llvm::Instruction *instruction;
  unsigned successor;
};
struct CFGPathCandidate {
  std::vector<CFGPathDecision> decisions;
  const llvm::Instruction *terminal = nullptr;
  std::vector<unsigned> instructions;
  std::vector<std::pair<const llvm::Instruction *, const llvm::BasicBlock *>> edges;
  bool priorFailure = false;
  bool feedbackContinuation = false;
  unsigned feedbackDepth = 0;
};
struct CFGPathLimits {
  unsigned nodes;
  bool coverage;
};

/// Call/return-balanced structural planning. Coverage mode admits complete
/// entry-to-return routes in greedy branch-coverage batches. Legacy breadth-first
/// mode retains its prefix semantics. No SMT or concrete replay occurs here.
class CFGPathPlanner {
public:
  std::vector<CFGPathCandidate> candidates;
  std::map<std::string, uint64_t> limitsReached;
  unsigned expanded = 0;
  static constexpr unsigned BatchCandidates = 100;
  CFGPathPlanner(KModule &module, llvm::Function &entry, CFGPathLimits limits,
                 std::function<const char *()> resourceLimit);
  ~CFGPathPlanner();
  unsigned selectBatch(unsigned activation,
      const std::set<std::pair<const llvm::Instruction *, const llvm::BasicBlock *>> &covered,
      std::function<const char *()> resourceLimit);
  bool routesExhausted(unsigned activation) const;
  void noteInfeasible(unsigned activation, unsigned candidate, unsigned position, unsigned proof);
  int64_t rejectedPrefix(unsigned activation, unsigned candidate) const;
  llvm::json::Object report(unsigned begin = 0) const;
private:
  CFGPathLimits limits;
  std::map<const llvm::Instruction *, unsigned> ids;
  const llvm::Instruction *routeEntry = nullptr;
  std::map<const llvm::Instruction *, unsigned> returnDistance;
  std::set<std::pair<const llvm::Instruction *, const llvm::BasicBlock *>> reachableEdges;
  bool knownCoverageClosure = true;
  std::map<unsigned, std::unique_ptr<CFGRouteSearch>> searches;
};
}
#endif
