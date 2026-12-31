// RUN: %clang %s -emit-llvm %O0opt -c -o %t.bc
// RUN: rm -rf %t.cfg %t.baseline
// RUN: %klee --output-dir=%t.cfg --cfg-paths --cfg-selection=breadth-first --cfg-entry-function=target %t.bc 2> %t.log
// RUN: FileCheck --check-prefix=PLAN %s < %t.cfg/cfg-path-plan.json
// RUN: FileCheck --check-prefix=CONTEXT %s < %t.cfg/cfg-path-activations.jsonl
// RUN: FileCheck --check-prefix=INFEASIBLE %s < %t.cfg/cfg-path-results.jsonl
// RUN: FileCheck --check-prefix=FEASIBLE %s < %t.cfg/cfg-path-results.jsonl
// RUN: test -z "$(find %t.cfg -name '*.err')"
// RUN: %klee --output-dir=%t.baseline --search=dfs %t.bc 2> %t.baseline.log
// RUN: FileCheck --check-prefix=BASELINE %s < %t.baseline.log
// RUN: test ! -e %t.baseline/cfg-path-plan.json
// PLAN: "entry_function": "target"
// PLAN: "entry_state": "symbolically_reached"
// CONTEXT: "activation":0
// CONTEXT-SAME: "constraint_count":1
// CONTEXT-SAME: "entry_function":"target"
// CONTEXT-SAME: "status":"selected"
// INFEASIBLE: "outcome":"infeasible"
// FEASIBLE: "outcome":"feasible"
// BASELINE: completed paths = 1
// BASELINE: partially completed paths = 0
#include "klee/klee.h"

static int initialized;

__attribute__((noinline)) int target(int x) {
  if (initialized != 7 || x < 0)
    klee_report_error(__FILE__, __LINE__, "entry state lost", "assert.err");
  return x == 3;
}

int main(void) {
  int x;
  initialized = 7;
  klee_make_symbolic(&x, sizeof x, "x");
  klee_assume(x >= 0);
  return target(x);
}
