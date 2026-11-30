// Host tests for ir/passes/GuardedSelectFold.h (KYTY_GUARDED_SELECTS). They build small typed IR
// programs by hand and check which EXEC-merge selects the pass keeps.
#include "graphics/shader/recompiler/ir/ShaderIR.h"
#include "graphics/shader/recompiler/ir/passes/GuardedSelectFold.h"

#include <cstdio>
#include <cstdlib>
#include <memory>

namespace {

using namespace Libs::Graphics::ShaderRecompiler::IR;

int g_failures = 0;

void Check(bool condition, const char* test, const char* what) {
	if (!condition) {
		std::fprintf(stderr, "FAIL %s: %s\n", test, what);
		g_failures++;
	}
}

struct Fixture {
	Program program;

	explicit Fixture(uint32_t block_count = 1) {
		program.stage = Libs::Graphics::ShaderType::Compute;
		for (uint32_t i = 0; i < block_count; i++) {
			program.block_storage.push_back(std::make_unique<Block>());
			program.blocks.push_back(program.block_storage.back().get());
			program.blocks.back()->id = i;
		}
	}

	Inst& Emit(ValueOpcode op, std::initializer_list<Value> args = {}, uint64_t flags = 0,
	           uint32_t block = 0) {
		return program.blocks[block]->AppendNewInst(op, args, flags);
	}
	Value V(Inst& inst) { return Value(&inst); }

	Inst& Undef32(uint32_t block = 0) { return Emit(ValueOpcode::UndefU32, {}, 0, block); }
	Inst& Undef1(uint32_t block = 0) { return Emit(ValueOpcode::UndefU1, {}, 0, block); }

	// Select(p, written, previous) marked as an EXEC merge.
	Inst& Merge(Value p, Value written, Value previous, uint32_t block = 0) {
		return Emit(ValueOpcode::SelectU32, {p, written, previous},
		            static_cast<uint64_t>(SelectOrigin::ExecMerge), block);
	}

	Inst& Buffer(uint32_t block = 0) {
		return Emit(ValueOpcode::GetBufferResource,
		            {Value(0u), Value(0u), Value(0u), Value(0u)}, 0, block);
	}
	// A masked buffer store of `data` under `exec`.
	Inst& Store(Value data, Value exec, uint32_t block = 0) {
		auto& buffer = Buffer(block);
		return Emit(ValueOpcode::StoreBufferU32,
		            {V(buffer), Value(0u), Value(0u), Value(0u), data, exec}, 0, block);
	}

	GuardedSelectStats Fold() { return FoldGuardedSelects(program); }
};

// written -> Select(P, written, old) -> store under P: nothing can see lanes outside P.
void Removal() {
	Fixture f;
	auto&   p = f.Undef1();
	auto&   written = f.Undef32();
	auto&   old = f.Undef32();
	auto&   s = f.Merge(f.V(p), f.V(written), f.V(old));
	auto&   plus = f.Emit(ValueOpcode::IAdd32, {f.V(s), Value(1u)});
	auto&   store = f.Store(f.V(plus), f.V(p));
	const auto stats = f.Fold();
	Check(stats.removed == 1, "Removal", "select not removed");
	Check(store.Arg(4).Resolve().TryInstruction() != nullptr, "Removal", "store lost its data");
	const auto* add = store.Arg(4).Resolve().TryInstruction();
	Check(add->Arg(0).Resolve().TryInstruction() == &written, "Removal",
	      "the add does not read the written value");
}

// Select(Q, x, Select(And(Q, c), y, z)) -> Select(Q, x, z).
void ChainCollapse() {
	Fixture f;
	auto&   q = f.Undef1();
	auto&   c = f.Undef1();
	auto&   narrow = f.Emit(ValueOpcode::LogicalAnd, {f.V(q), f.V(c)});
	auto&   x = f.Undef32();
	auto&   y = f.Undef32();
	auto&   z = f.Undef32();
	auto&   inner = f.Merge(f.V(narrow), f.V(y), f.V(z));
	auto&   outer = f.Merge(f.V(q), f.V(x), f.V(inner));
	f.Emit(ValueOpcode::ReadFirstLane, {f.V(outer), Value(true)}); // keeps `outer`
	const auto stats = f.Fold();
	Check(stats.chained == 1, "ChainCollapse", "chain not collapsed");
	Check(outer.Arg(2).Resolve().TryInstruction() == &z, "ChainCollapse", "previous is not z");
}

// The inner write is wider than the outer one: lanes it wrote but the outer skipped must stay.
void ChainNotCollapsedWhenInnerIsWider() {
	Fixture f;
	auto&   q = f.Undef1();
	auto&   c = f.Undef1();
	auto&   narrow = f.Emit(ValueOpcode::LogicalAnd, {f.V(q), f.V(c)});
	auto&   inner = f.Merge(f.V(q), f.V(f.Undef32()), f.V(f.Undef32()));
	auto&   outer = f.Merge(f.V(narrow), f.V(f.Undef32()), f.V(inner));
	f.Emit(ValueOpcode::ReadFirstLane, {f.V(outer), Value(true)});
	const auto stats = f.Fold();
	Check(stats.chained == 0, "ChainWider", "collapsed although the inner mask is wider");
	Check(outer.Arg(2).Resolve().TryInstruction() == &inner, "ChainWider", "previous changed");
}

// A use that can see lanes outside P keeps the select.
void Blocked(const char* name, auto&& make_use) {
	Fixture f;
	auto&   p = f.Undef1();
	auto&   s = f.Merge(f.V(p), f.V(f.Undef32()), f.V(f.Undef32()));
	make_use(f, p, s);
	const auto stats = f.Fold();
	Check(stats.removed == 0, name, "select removed although a use can observe skipped lanes");
	Check(stats.observed >= 1, name, "not reported as observed");
}

void Blockers() {
	Blocked("BlockCrossLane", [](Fixture& f, Inst& p, Inst& s) {
		f.Emit(ValueOpcode::ReadFirstLane, {f.V(s), f.V(p)});
	});
	Blocked("BlockBranchCondition", [](Fixture& f, Inst&, Inst& s) {
		auto& nz = f.Emit(ValueOpcode::INotEqual32, {f.V(s), Value(0u)});
		f.Emit(ValueOpcode::ConditionRef, {f.V(nz)},
		       static_cast<uint64_t>(Libs::Graphics::ShaderRecompiler::CFG::BranchCondition::ExecNonZero));
	});
	Blocked("BlockExecOperand", [](Fixture& f, Inst& p, Inst& s) {
		auto& nz = f.Emit(ValueOpcode::INotEqual32, {f.V(s), Value(0u)});
		f.Store(Value(0u), f.V(nz));
		(void)p;
	});
	Blocked("BlockUnrelatedExec", [](Fixture& f, Inst&, Inst& s) {
		f.Store(f.V(s), f.V(f.Undef1())); // stored under a mask that does not imply P
	});
	Blocked("BlockLds", [](Fixture& f, Inst& p, Inst& s) {
		f.Emit(ValueOpcode::WriteSharedU32, {Value(0u), f.V(s), f.V(p)});
	});
	Blocked("BlockLdsAddress", [](Fixture& f, Inst& p, Inst& s) {
		f.Emit(ValueOpcode::LoadSharedU32, {f.V(s), f.V(p)});
	});
	Blocked("BlockDeviceAddress", [](Fixture& f, Inst& p, Inst& s) {
		auto& base = f.Emit(ValueOpcode::GetAddressResource, {Value(0u), Value(0u)});
		f.Emit(ValueOpcode::LoadAddressU32, {f.V(base), f.V(s), Value(0u), f.V(p)});
	});
	Blocked("BlockImageSample", [](Fixture& f, Inst& p, Inst& s) {
		auto& image = f.Emit(ValueOpcode::GetImageResource,
		                     {Value(0u), Value(0u), Value(0u), Value(0u), Value(0u), Value(0u),
		                      Value(0u), Value(0u)});
		auto& sampler = f.Emit(ValueOpcode::GetSamplerResource,
		                       {Value(0u), Value(0u), Value(0u), Value(0u)});
		auto& address = f.Emit(ValueOpcode::MakeImageAddress,
		                       {f.V(s), Value(0u), Value(0u), Value(0u), Value(0u), Value(0u),
		                        Value(0u), Value(0u), Value(0u), Value(0u), Value(0u), Value(0u),
		                        Value(0u)});
		f.Emit(ValueOpcode::ImageSampleRaw, {f.V(image), f.V(sampler), f.V(address), f.V(p)});
	});
}

// A select feeding a LogicalAnd whose other conjunct implies P is hidden by it.
void AndGuard() {
	Fixture f;
	auto&   p = f.Undef1();
	auto&   s = f.Merge(f.V(p), f.V(f.Undef32()), f.V(f.Undef32()));
	auto&   nz = f.Emit(ValueOpcode::INotEqual32, {f.V(s), Value(0u)});
	auto&   guarded = f.Emit(ValueOpcode::LogicalAnd, {f.V(p), f.V(nz)});
	f.Store(Value(0u), f.V(guarded));
	const auto stats = f.Fold();
	Check(stats.removed == 1, "AndGuard", "select under And(P, ...) not removed");
}

// Blocks: 0 pre, 1 loop header, 2 body, 3 exit; loop = [1, 3).
struct LoopFixture: Fixture {
	LoopFixture(): Fixture(4) {
		program.blocks[1]->terminator.loop_header = true;
		program.blocks[1]->terminator.merge_block = program.blocks[3];
	}
};

// P defined inside the loop; the select's value returns through the header phi, so the next
// iteration reads the lanes this iteration skipped: the select must stay.
void LoopCarriedPhiKeepsSelect() {
	LoopFixture f;
	auto&       init = f.Undef32(0);
	auto&       phi = f.Emit(ValueOpcode::Phi, {}, 0, 1);
	auto&       p = f.Undef1(2); // a per-iteration mask
	auto&       next = f.Emit(ValueOpcode::IAdd32, {f.V(phi), Value(1u)}, 0, 2);
	auto&       s = f.Merge(f.V(p), f.V(next), f.V(phi), 2);
	phi.AddPhiOperand(f.program.blocks[0], f.V(init));
	phi.AddPhiOperand(f.program.blocks[2], f.V(s));
	f.Store(f.V(phi), f.V(p), 2);
	const auto stats = f.Fold();
	Check(stats.removed == 0, "LoopCarriedPhi", "loop-carried select removed");
	Check(s.GetOpcode() == ValueOpcode::SelectU32, "LoopCarriedPhi", "select was rewritten");
}

// P defined before the loop: it is the same mask in every iteration. The lanes it skips are
// observed only if something after the loop reads them under another mask.
void LoopInvariantMask() {
	for (int variant = 0; variant < 2; variant++) {
		LoopFixture f;
		auto&       p = f.Undef1(0);
		auto&       init = f.Undef32(0);
		auto&       phi = f.Emit(ValueOpcode::Phi, {}, 0, 1);
		auto&       next = f.Emit(ValueOpcode::IAdd32, {f.V(phi), Value(1u)}, 0, 2);
		auto&       s = f.Merge(f.V(p), f.V(next), f.V(phi), 2);
		phi.AddPhiOperand(f.program.blocks[0], f.V(init));
		phi.AddPhiOperand(f.program.blocks[2], f.V(s));
		// variant 0: stored after the loop under P (skipped lanes unobserved); 1: under another mask
		auto& exec = variant == 0 ? p : f.Undef1(3);
		f.Store(f.V(phi), f.V(exec), 3);
		const auto stats = f.Fold();
		if (variant == 0) {
			Check(stats.removed == 1, "LoopInvariantMask/same", "invariant-mask select kept");
		} else {
			Check(stats.removed == 0, "LoopInvariantMask/other",
			      "lanes skipped in iteration N lose their value for a later reader");
		}
	}
}

// A value defined inside the loop must not be judged against a mask evaluated after it.
void LeavingTheLoop() {
	LoopFixture f;
	auto&       p = f.Undef1(2);
	auto&       s = f.Merge(f.V(p), f.V(f.Undef32(2)), f.V(f.Undef32(2)), 2);
	f.Store(f.V(s), f.V(p), 3); // after the loop: p is the last iteration's mask
	const auto stats = f.Fold();
	Check(stats.removed == 0, "LeavingTheLoop", "select removed across the loop exit");
}

} // namespace

int main() {
	Removal();
	ChainCollapse();
	ChainNotCollapsedWhenInnerIsWider();
	Blockers();
	AndGuard();
	LoopCarriedPhiKeepsSelect();
	LoopInvariantMask();
	LeavingTheLoop();
	if (g_failures != 0) {
		std::fprintf(stderr, "GuardedSelectFoldTests: %d failure(s)\n", g_failures);
		return 1;
	}
	std::puts("GuardedSelectFoldTests: ok");
	return 0;
}

#include "graphics/shader/recompiler/ir/Block.cpp"
#include "graphics/shader/recompiler/ir/Program.cpp"
#include "graphics/shader/recompiler/ir/Type.cpp"
#include "graphics/shader/recompiler/ir/Value.cpp"
#include "graphics/shader/recompiler/ir/opcodes/ValueOpcodes.cpp"
#include "graphics/shader/recompiler/ir/passes/GuardedSelectFold.cpp"
