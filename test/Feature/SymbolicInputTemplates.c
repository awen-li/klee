// RUN: %clang %s -emit-llvm %O0opt -c -o %t.bc
// RUN: echo '{"schema":"klee-input-templates:v1","objects":[{"name":"input","bytes_hex":"410a42","symbolic_ranges":[[0,1],[2,3]],"minimum":65,"maximum":66}]}' > %t.json
// RUN: rm -rf %t.native %t.cfg
// RUN: %klee --output-dir=%t.native --symbolic-input-templates=%t.json %t.bc 2> %t.native.log
// RUN: %klee --output-dir=%t.cfg --symbolic-input-templates=%t.json --cfg-paths %t.bc 2> %t.cfg.log
// RUN: FileCheck --check-prefix=SUMMARY %s < %t.native.log
// RUN: FileCheck --check-prefix=SUMMARY %s < %t.cfg.log
// RUN: FileCheck --check-prefix=BINDING %s < %t.cfg/input-template-applications.jsonl
// SUMMARY-NOT: KLEE: ERROR
// SUMMARY: completed paths = 4
// SUMMARY-NOT: KLEE: ERROR
// BINDING: "bytes_hex":"410a42"
// BINDING-SAME: "maximum":66
// BINDING-SAME: "minimum":65
// BINDING-SAME: "schema":"klee-input-template-applied:v1"
#include "klee/klee.h"

int main(void) {
  unsigned char input[3];
  volatile int result = 0;
  klee_make_symbolic(input, sizeof(input), "input");
  klee_assert(input[1] == '\n');
  klee_assert(input[0] >= 'A' && input[0] <= 'B');
  klee_assert(input[2] >= 'A' && input[2] <= 'B');
  if (input[0] == 'A') ++result;
  if (input[2] == 'A') ++result;
  return result;
}
