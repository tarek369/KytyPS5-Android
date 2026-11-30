#pragma once

#include <cstdint>

namespace Libs::Graphics::ShaderRecompiler::IR {

struct Program;

// KYTY_GUARDED_SELECTS: EXEC-merge selects whose skipped lanes are never looked at.
//
// Every exec-masked VGPR write lowers to Select(P, written, previous) (an ExecMerge). A run of
// dependent writes under one mask therefore turns into
//     r1 = Select(P, f(r0), r0);  r2 = Select(P, g(r1), r1);  r3 = Select(P, h(r2), r2) ...
// which ir3 compiles to an ALU op, a `sel`, the next ALU op, ... with a full dependent-ALU
// delay between each pair. Only the lanes outside P can tell the selects apart from the bare
// results, and those lanes keep their old register value only for the benefit of whoever reads the
// register later.
//
// Pass 1 collapses chains: Select(Q, x, Select(P, y, z)) -> Select(Q, x, z) when P implies Q (the
// inner write is masked by a narrower or equal predicate, so lanes it skipped are skipped by the
// outer one too). Same results in every lane.
//
// Pass 2 drops Select(P, written, previous) -> written when no use can observe a lane outside P.
// The value is followed through per-lane operations (conversions, arithmetic, compares, other
// selects, phis) and the walk stops at a use that cannot see lanes outside P:
//   * the `written` operand of an ExecMerge whose predicate implies P (outside P that select takes
//     its own previous value);
//   * an operand of LogicalAnd with a conjunct that implies P, or the taken operand of a Select
//     whose condition implies P;
//   * the data or address operand of a memory / image operation whose EXEC operand implies P.
// Anything else (cross-lane reads, ballots, branch conditions, an EXEC operand, a loop-carried
// phi when P lives inside the loop, image sampling that may take derivatives) keeps the select.
// A walk longer than a fixed budget keeps it too.
struct GuardedSelectStats {
	uint32_t chained    = 0; // selects whose previous operand skipped a same-or-narrower write
	uint32_t candidates = 0; // ExecMerge selects examined
	uint32_t removed    = 0; // selects replaced by their written value
	uint32_t observed   = 0; // kept: some use may see a skipped lane
	uint32_t over_budget = 0; // kept: the walk hit its budget
};

GuardedSelectStats FoldGuardedSelects(Program& program);

} // namespace Libs::Graphics::ShaderRecompiler::IR
