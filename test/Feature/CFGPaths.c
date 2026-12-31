// RUN: %clang %s -emit-llvm %O0opt -c -o %t.bc
// RUN: rm -rf %t.cfg %t.baseline
// RUN: %klee --output-dir=%t.cfg --cfg-paths --cfg-selection=breadth-first %t.bc 2> %t.log
// RUN: FileCheck --check-prefix=SUMMARY %s < %t.log
// RUN: FileCheck --check-prefix=PLAN %s < %t.cfg/cfg-path-plan.json
// RUN: FileCheck --check-prefix=INFEASIBLE %s < %t.cfg/cfg-path-results.jsonl
// RUN: FileCheck --check-prefix=FEASIBLE %s < %t.cfg/cfg-path-results.jsonl
// RUN: test ! -e %t.cfg/test000001.assert.err
// RUN: %klee --output-dir=%t.baseline %t.bc 2> %t.baseline.log
// RUN: test ! -e %t.baseline/cfg-path-plan.json
// RUN: FileCheck --check-prefix=BASELINE %s < %t.baseline.log
// SUMMARY: KLEE: CFG paths:
// SUMMARY: completed paths = 0
// PLAN: "complete_exploration": false
// INFEASIBLE: "outcome":"infeasible"
// FEASIBLE: "outcome":"feasible"
// BASELINE: completed paths = 2
// BASELINE: partially completed paths = 0
#include "klee/klee.h"

int main(void) {
  int x;
  klee_make_symbolic(&x, sizeof(x), "x");
  if (x > 0) {
    if (x < 0)
      klee_report_error(__FILE__, __LINE__, "infeasible", "assert.err");
    return 1;
  }
  return 0;
}
