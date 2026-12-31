// RUN: %clang %s -emit-llvm %O0opt -c -o %t.bc
// RUN: rm -rf %t.cfg
// RUN: %klee --output-dir=%t.cfg --cfg-paths %t.bc 2> %t.log
// RUN: FileCheck --check-prefix=PLAN %s < %t.cfg/cfg-path-plan.json
// RUN: FileCheck --check-prefix=SELECT %s < %t.cfg/cfg-path-selections.jsonl
// RUN: FileCheck --check-prefix=RESULT %s < %t.cfg/cfg-path-results.jsonl
// RUN: FileCheck --check-prefix=ROUTES %s < %t.cfg/cfg-path-candidates.jsonl
// RUN: FileCheck --check-prefix=SUMMARY %s < %t.log
// PLAN: "coverage_prediction_is_execution_evidence": false
// PLAN: "scheduling": "sequential_complete_routes"
// PLAN: "selection": "coverage_gain"
// SELECT: "iteration":0
// SELECT-SAME: "observed_cfg_edges":0
// SELECT-SAME: "predicted_new_cfg_edges":3
// SELECT: "iteration":1
// SELECT-SAME: "observed_cfg_edges":3
// SELECT-SAME: "predicted_new_cfg_edges":3
// RESULT-NOT: "outcome":"selection_limit"
// RESULT: "outcome":"feasible"
// RESULT-SAME: "route_completed":true
// RESULT-NOT: "outcome":"selection_limit"
// ROUTES-NOT: "kind":"branch_prefix"
// ROUTES: "kind":"entry_return"
// ROUTES-NOT: "kind":"branch_prefix"
// SUMMARY: completed paths = 8
// SUMMARY: partially completed paths = 0
#include "klee/klee.h"

int main(void) {
  unsigned char x;
  volatile int n = 0;
  klee_make_symbolic(&x, sizeof x, "x");
  if (x & 1) n++;
  if (x & 2) n++;
  if (x & 4) n++;
  return n;
}
