# Complete CFG route batches

`--cfg-paths` enables an experimental symbolic-execution strategy. The default
`--cfg-selection=coverage` follows this cycle:

1. Construct complete, call/return-balanced routes from the selected function's
   entry to a return. Feasibility is unknown. A persistent structural search
   uses estimated complete-route cost discounted by distinct branch outcomes
   not yet observed, including optimistic distance-to-return; planning work and native time
   and memory limits bound construction. Unfinished prefixes are never admitted
   as selected routes.
2. Select up to 100 routes, prioritizing repairs after reached prefixes, then
   greedy marginal branch coverage within each repair-depth group. Each choice
   accounts for both actual coverage and the union of routes already selected
   for this batch. This approximates maximum coverage over the available pool;
   it does not guarantee a global optimum over all feasible paths.
3. Execute the routes in that fixed order. Each resumes the longest saved exact native prefix state, or the actually
   reached entry state, retaining arguments, constraints, memory and call stack. Check the specified branch outcomes with KLEE's native solver.
   Finish all memory-resolution/runtime forks of that route before starting
   another. There is no intermediate-prefix success or mid-route re-ranking.
4. Record complete feasible routes, conditional infeasibility, solver unknowns,
   native errors, and resource-limited routes separately. At a selected-function
   return, allow the real return and caller execution to continue. Native program
   exits are therefore observable separately from selected-function completion.
5. After the batch finishes, use actual coverage and retained feasibility
   evidence for the next batch. Selected routes are permanently removed from
   their entry-context pool. The structural frontier survives between batches.

The CFG has contextual annotations, not globally deleted edges. A rejected
native guard is reusable only with exactly the same native constraint expressions,
array identities, guard, and entry activation. An identical edge or a similar
printed formula is insufficient. New routes sharing an apparently rejected edge
may still need execution to establish the same conditions. Exact failed-query
reuse avoids solving those conditions again; it does not claim that every route
through that CFG edge is infeasible. Solver unknowns never create rejection
labels. Ordinary native solver caching is preserved.

## Input assumptions and infeasibility

An infeasible result is conditional on the reached entry state, the selected
branch history, and the declared workload. It is not a proof that the route or
edge is impossible for every program input. Fixed arguments, file lengths,
runtime assumptions, and earlier decisions can all exclude structural routes.
For example, a route that exits a copying loop immediately is incompatible with
a call whose copy count is positive, regardless of the input byte values.

Representative input examples can guide workload selection: command options,
file organization, data structure, and input sizes. Declare separately which
parts remain fixed and which are symbolic. Fixing all input bytes is concrete
execution; making them symbolic explores the declared variations. Deriving a
size from a real example still bounds that workload and does not remove the
need for input-size assumptions. All compared implementations must receive the
same workload. The CFG strategy does not require a prior concrete execution
trace. The optional `--symbolic-input-templates=FILE` binding describes the
example bytes, symbolic ranges and allowed byte interval for each named input
object. KLEE constrains these objects at `klee_make_symbolic`, before they are
used, and records `input-template-applications.jsonl`. Unselected byte positions
remain equal to the example; selected positions may vary within the interval.
Array sizes must match exactly and the example must satisfy its declared domain.
The binding is independent of path search and also works with ordinary KLEE.
It cannot be combined with replay/seeding. Without it, ordinary input behavior
is unchanged. Byte templates do not enforce arbitrary language grammars.

Native queries preserve the actual constraints. Attributing a rejection to a
particular input restriction requires examining those constraints and the
relevant operations; the outcome label alone does not establish the cause.
Changing workloads must not reinterpret historical rejection evidence.

## Boundaries and limitations

`--cfg-entry-function=NAME` selects a defined prepared function. Startup still
runs symbolically: no invented entry state and no concrete replay. Without this
option, planning begins at the normal execution entry. The complete-route
endpoint is the selected function's return, with the appropriate call-stack
depth; a recursive callee's return is not mistaken for that endpoint.

The default 100,000 IR planning visits per batch are controlled by the existing
`--cfg-max-nodes` option. The requested 100-route batch size is not a total
attempt cap. No extra loop, recursion, attempt, or context settings are introduced.
Native time/memory/solver policies remain authoritative. An infinite structural
route space need not be exhausted, and the algorithm does not establish safety.
Unsupported indirect calls, exceptional control flow, nonreturning external calls,
and absence of a modeled return are recorded as planning limitations. Structural
loop traversal is not a proof of termination or feasibility.

`--cfg-selection=breadth-first` retains the historical independent prefix
prototype. Omitting `--cfg-paths` retains ordinary KLEE search and execution.
These modes must not be pooled as if they used the same path population.

## Evidence version 8

`cfg-path-plan.json` declares the complete-route policy and selected boundary.
`cfg-path-candidates.jsonl` records each complete route, its return instruction,
branch decisions, predicted coverage, originating entry state, and batch.
`cfg-path-batches.jsonl` records batch populations, planning limitations and
whether structural enumeration has exhausted its queue and unselected pool.
`cfg-path-selections.jsonl` records sequential route starts.
`cfg-path-edge-checks.jsonl` preserves actual constraint checks and references to
reused conditional proofs. `cfg-path-results.jsonl` records route outcomes;
feasible requires reaching the declared return with every selected decision
checked. `cfg-path-states.jsonl` preserves native state termination separately.
A common monotonic event sequence permits checking route order and batch barriers.

A saved entry checkpoint is a controller, not an executed path, and contributes
no native completion or partial-path count. Native partial paths still include
infeasible selected routes and resource/error terminations. Function-route
completion, program completion, and full exploration are three different facts.
Predicted coverage never becomes observed coverage: indexed native coverage and
`run.stats` remain authoritative.

Historical evidence versions 1–6 retain their prefix semantics and are not
reinterpreted as complete routes. Version 7 retains its original complete-route,
prioritization-only semantics in the Analyzity reader.

## Build and qualification

Build in an isolated LLVM 18 environment with a matching runtime. Use the existing
native fixture suite to check complete route endpoints, sequential batches,
conditional proof reuse, memory-resolution forks, and unchanged ordinary KLEE.
Keep executable, source patch, prepared module, command, resource limits, and raw
native evidence bound to each diagnostic result. Fixture success alone does not
establish useful coverage on a real program.

Subsequent batches use checkpoint-scoped failed-prefix certificates:
certified continuations are removed from construction and skipped before another
route starts, including within the current batch. Certification requires a saved
exact native prefix state without untracked runtime/memory forks, symbolic
concretization or active merges. Other contexts and uncertified continuations
retain ordinary native feasibility checks. Solver unknowns never certify pruning.

Construction and batch selection both use actual observed branch coverage.
Structural predictions remain speculative until native execution reaches them.
Construction first repairs suffixes after the deepest reached prefix for which
a native guard was refuted. Other candidates use estimated route cost discounted
by distinct uncovered branch outcomes, then shorter estimated cost and discovery
order. Repeated loop edges earn no extra coverage credit. Native feedback can
therefore require additional loop iterations without rewarding repetition itself.
No tunable weight or loop-count bound is used.

Qualified failures are indexed by an activation-local prefix trie. Refuted queued
prefixes are discarded when visited; refuted complete candidates are filtered
from the pool and from the active batch before execution. Coverage priorities
are refreshed lazily. Cursor histories move through the heap rather than being
deep-copied on every removal. Time and memory checks remain active.

Planning memory is sampled immediately and then at the existing native
`--timer-interval` cadence. Allocator accounting can traverse free lists and is
not repeated for every instruction visit or candidate comparison. Time checks
remain active throughout planning. The memory limit remains a sampled limit;
the separately configured process memory bound remains in effect.

Version 8 uses batches of at most 100 complete routes. At a refuted guard,
construction prioritizes a replacement suffix after the deepest reached prefix,
trying other successors through native feasibility checks. This permits required
loop continuations without enumerating every shorter combination first. Complete
routes remain the selected units; a prefix is never reported as a complete route.

Prefix checkpoints preserve the exact observed native execution state, including
concrete external-call results. They do not model other external-environment
outcomes. Memory/runtime forks and symbolic concretization prevent certifying
subsequent prefixes as a single state. Snapshot storage remains subject to native
and outer memory limits and is released before the memory manager is reset.

`cfg-path-exclusions.jsonl` distinguishes `infeasible_prefix` (a native proof ID)
from `coverage_already_observed` (feasible native edge-check IDs). Skipped routes
are not executed paths, not additional solver queries, and not coverage gains.
Planning stops when all branch outcomes of the supported static entry call closure
have actual coverage; otherwise resource limits still apply. Redundant complete
branch combinations are skipped after one complete route in the entry context.
This coverage policy does not establish exhaustive paths or loop termination.
There is no fixed loop-iteration cap. Historical v7 batches retain their original
1,000-route and prioritization-only semantics.
