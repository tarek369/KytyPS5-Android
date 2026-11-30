#include "graphics/shader/recompiler/ir/passes/GuardedSelectFold.h"

#include "graphics/shader/recompiler/ir/ShaderIR.h"

#include <algorithm>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace Libs::Graphics::ShaderRecompiler::IR {
namespace {

constexpr size_t kWalkBudget = 4096; // values visited per candidate
constexpr size_t kMaxLoops   = 64;   // loop membership is a 64-bit mask

bool IsExecMerge(const Inst& inst) {
	return inst.GetOpcode() == ValueOpcode::SelectU32 &&
	       inst.Flags<SelectOrigin>() == SelectOrigin::ExecMerge;
}

bool IsSelectOp(ValueOpcode op) {
	return op == ValueOpcode::SelectU32 || op == ValueOpcode::SelectF32 || op == ValueOpcode::SelectU1;
}

// Operations whose every result lane depends on the same lane of their operands only.
bool IsLaneWise(ValueOpcode op) {
	switch (op) {
		case ValueOpcode::Identity:
		case ValueOpcode::BitCastU16F16:
		case ValueOpcode::BitCastF16U16:
		case ValueOpcode::BitCastU32F32:
		case ValueOpcode::BitCastF32U32:
		case ValueOpcode::BitCastU64F64:
		case ValueOpcode::BitCastF64U64:
		case ValueOpcode::ConvertU16U32:
		case ValueOpcode::ConvertU32U16:
		case ValueOpcode::ConvertU8U32:
		case ValueOpcode::ConvertU32U8:
		case ValueOpcode::ConvertF32F16:
		case ValueOpcode::ConvertF16F32:
		case ValueOpcode::ConvertS32F32:
		case ValueOpcode::ConvertU32F32:
		case ValueOpcode::ConvertF32S32:
		case ValueOpcode::ConvertF64S32:
		case ValueOpcode::ConvertF32F64:
		case ValueOpcode::ConvertF64F32:
		case ValueOpcode::ConvertF32U32:
		case ValueOpcode::ConvertF64U32:
		case ValueOpcode::CompositeConstructU64:
		case ValueOpcode::CompositeConstructU32x2:
		case ValueOpcode::CompositeConstructU32x3:
		case ValueOpcode::CompositeConstructF32x2:
		case ValueOpcode::CompositeConstructU32x4:
		case ValueOpcode::CompositeExtractU64:
		case ValueOpcode::CompositeExtractU32x2:
		case ValueOpcode::CompositeExtractU32x3:
		case ValueOpcode::CompositeExtractU32x4:
		case ValueOpcode::PackHalf2x16:
		case ValueOpcode::PackSnorm2x16:
		case ValueOpcode::PackUnorm2x16:
		case ValueOpcode::PackFloat2x16Rtz:
		case ValueOpcode::FPAbs32:
		case ValueOpcode::FPNeg32:
		case ValueOpcode::FPSaturate32:
		case ValueOpcode::BitFieldInsert:
		case ValueOpcode::BitFieldUExtract:
		case ValueOpcode::BitFieldSExtract:
		case ValueOpcode::IAdd32:
		case ValueOpcode::IAdd64:
		case ValueOpcode::IAddCarry32:
		case ValueOpcode::ISub32:
		case ValueOpcode::ISub64:
		case ValueOpcode::IMul32:
		case ValueOpcode::IMul64:
		case ValueOpcode::UDiv32:
		case ValueOpcode::SMulHi:
		case ValueOpcode::UMulHi:
		case ValueOpcode::IAbs32:
		case ValueOpcode::ShiftLeftLogical32:
		case ValueOpcode::ShiftLeftLogical64:
		case ValueOpcode::ShiftRightLogical32:
		case ValueOpcode::ShiftRightLogical64:
		case ValueOpcode::ShiftRightArithmetic32:
		case ValueOpcode::ShiftRightArithmetic64:
		case ValueOpcode::BitwiseAnd32:
		case ValueOpcode::BitwiseAnd64:
		case ValueOpcode::BitwiseOr32:
		case ValueOpcode::BitwiseXor32:
		case ValueOpcode::BitwiseNot32:
		case ValueOpcode::BitReverse32:
		case ValueOpcode::BitCount32:
		case ValueOpcode::BitCount64:
		case ValueOpcode::FindUMsb32:
		case ValueOpcode::FindUMsb64:
		case ValueOpcode::FindILsb32:
		case ValueOpcode::SMin32:
		case ValueOpcode::UMin32:
		case ValueOpcode::SMax32:
		case ValueOpcode::UMax32:
		case ValueOpcode::SMinTri32:
		case ValueOpcode::UMinTri32:
		case ValueOpcode::SMaxTri32:
		case ValueOpcode::UMaxTri32:
		case ValueOpcode::SMedTri32:
		case ValueOpcode::UMedTri32:
		case ValueOpcode::SLessThan32:
		case ValueOpcode::SLessThan64:
		case ValueOpcode::SLessThanEqual64:
		case ValueOpcode::ULessThanEqual64:
		case ValueOpcode::UGreaterThanEqual64:
		case ValueOpcode::ULessThan32:
		case ValueOpcode::ULessThan64:
		case ValueOpcode::IEqual32:
		case ValueOpcode::IEqual64:
		case ValueOpcode::SLessThanEqual32:
		case ValueOpcode::ULessThanEqual32:
		case ValueOpcode::SGreaterThan32:
		case ValueOpcode::UGreaterThan32:
		case ValueOpcode::UGreaterThan64:
		case ValueOpcode::INotEqual32:
		case ValueOpcode::INotEqual64:
		case ValueOpcode::SGreaterThanEqual32:
		case ValueOpcode::UGreaterThanEqual32:
		case ValueOpcode::LogicalOr:
		case ValueOpcode::LogicalAnd:
		case ValueOpcode::LogicalXor:
		case ValueOpcode::LogicalNot:
		case ValueOpcode::FPOrdEqual32:
		case ValueOpcode::FPOrdEqual64:
		case ValueOpcode::FPOrdLessThanEqual64:
		case ValueOpcode::FPOrdGreaterThanEqual64:
		case ValueOpcode::FPOrdNotEqual64:
		case ValueOpcode::FPOrdLessThan64:
		case ValueOpcode::FPOrdGreaterThan64:
		case ValueOpcode::FPUnordEqual64:
		case ValueOpcode::FPUnordNotEqual64:
		case ValueOpcode::FPUnordLessThan64:
		case ValueOpcode::FPUnordGreaterThan64:
		case ValueOpcode::FPUnordLessThanEqual64:
		case ValueOpcode::FPUnordGreaterThanEqual64:
		case ValueOpcode::FPUnordEqual32:
		case ValueOpcode::FPOrdNotEqual32:
		case ValueOpcode::FPUnordNotEqual32:
		case ValueOpcode::FPOrdLessThan32:
		case ValueOpcode::FPUnordLessThan32:
		case ValueOpcode::FPOrdGreaterThan32:
		case ValueOpcode::FPUnordGreaterThan32:
		case ValueOpcode::FPOrdLessThanEqual32:
		case ValueOpcode::FPUnordLessThanEqual32:
		case ValueOpcode::FPOrdGreaterThanEqual32:
		case ValueOpcode::FPUnordGreaterThanEqual32:
		case ValueOpcode::FPIsNan32:
		case ValueOpcode::FPIsNan64:
		case ValueOpcode::FPCmpClass32:
		case ValueOpcode::FPCmpClass16:
		case ValueOpcode::FPAdd32:
		case ValueOpcode::FPSub32:
		case ValueOpcode::FPFma32:
		case ValueOpcode::FPMad32:
		case ValueOpcode::FPMul32:
		case ValueOpcode::FPAdd16:
		case ValueOpcode::FPSub16:
		case ValueOpcode::FPMul16:
		case ValueOpcode::FPAdd64:
		case ValueOpcode::FPMul64:
		case ValueOpcode::FPFma64:
		case ValueOpcode::FPRecip64:
		case ValueOpcode::FPMin32:
		case ValueOpcode::FPMax32:
		case ValueOpcode::FPMin64:
		case ValueOpcode::FPMax64:
		case ValueOpcode::FPMinTri32:
		case ValueOpcode::FPMaxTri32:
		case ValueOpcode::FPMedTri32:
		case ValueOpcode::FPRecip32:
		case ValueOpcode::FPRecipIFlag32:
		case ValueOpcode::FPRecipSqrt32:
		case ValueOpcode::FPSqrt:
		case ValueOpcode::FPSin:
		case ValueOpcode::FPCos:
		case ValueOpcode::FPExp2:
		case ValueOpcode::FPLog2:
		case ValueOpcode::FPLdexp:
		case ValueOpcode::FPRoundEven32:
		case ValueOpcode::FPFloor32:
		case ValueOpcode::FPCeil32:
		case ValueOpcode::FPTrunc32:
		case ValueOpcode::FPFloor64:
		case ValueOpcode::FPCeil64:
		case ValueOpcode::FPTrunc64:
		case ValueOpcode::FPFract32:
		case ValueOpcode::FPFract64: return true;
		default: return false;
	}
}

// Descriptor-bound buffer and storage-image operations: their lane operands matter only to the
// lanes their EXEC operand (the last, U1) enables. Shared-memory and raw device-address accesses
// are left out on purpose: an address that skipped lanes never held would be dereferenced.
bool IsMaskedResourceOp(ValueOpcode op) {
	if (op == ValueOpcode::ImageSampleRaw || op == ValueOpcode::ImageGatherRaw ||
	    op == ValueOpcode::ImageQueryLod) {
		return false;
	}
	const auto buffer = BufferAccessOf(op);
	if (buffer != BufferAccess::None) return true;
	return ImageOpcodeInfoOf(op).access != ImageAccess::None;
}

class Folder {
public:
	explicit Folder(Program& program): m_program(program) {}

	GuardedSelectStats Run() {
		if (!Number()) return m_stats;
		ChainSelects();
		RemoveGuarded();
		return m_stats;
	}

private:
	bool Number() {
		for (size_t b = 0; b < m_program.blocks.size(); b++) m_block_index[m_program.blocks[b]] = static_cast<uint32_t>(b);
		std::vector<std::pair<uint32_t, uint32_t>> loops;
		for (auto* block: m_program.blocks) {
			const auto& term = block->terminator;
			if (term.loop_header && term.merge_block != nullptr) {
				loops.emplace_back(m_block_index[block], m_block_index[term.merge_block]);
				m_headers.insert(block);
			}
		}
		if (loops.size() > kMaxLoops) return false;
		for (size_t b = 0; b < m_program.blocks.size(); b++) {
			uint64_t mask = 0;
			for (size_t i = 0; i < loops.size(); i++) {
				if (b >= loops[i].first && b < loops[i].second) mask |= uint64_t {1} << i;
			}
			m_loop_mask[m_program.blocks[b]] = mask;
		}
		return true;
	}

	uint64_t LoopMask(const Inst* inst) const {
		const auto it = m_loop_mask.find(inst->Parent());
		return it != m_loop_mask.end() ? it->second : ~uint64_t {0};
	}

	// Whether `value` is false in every lane where `p` is false. Phis are not followed: a phi's
	// operands may belong to other loop iterations, where `p` meant something else.
	static bool Implies(Value value, const Inst* p, uint32_t depth = 0) {
		value = value.Resolve();
		if (value.IsImmediate()) return value.GetType() == Type::U1 && !value.U1();
		const auto* inst = value.TryInstruction();
		if (inst == nullptr || depth > 16) return false;
		if (inst == p) return true;
		switch (inst->GetOpcode()) {
			case ValueOpcode::LogicalAnd:
				return Implies(inst->Arg(0), p, depth + 1) || Implies(inst->Arg(1), p, depth + 1);
			case ValueOpcode::LogicalOr:
				return Implies(inst->Arg(0), p, depth + 1) && Implies(inst->Arg(1), p, depth + 1);
			case ValueOpcode::SelectU1:
				return Implies(inst->Arg(1), p, depth + 1) && Implies(inst->Arg(2), p, depth + 1);
			default: return false;
		}
	}

	static const Inst* CondInst(const Inst& select) { return select.Arg(0).Resolve().TryInstruction(); }

	// Pass 1: Select(Q, x, Select(P, y, z)) -> Select(Q, x, z) when P implies Q.
	void ChainSelects() {
		for (auto* block: m_program.blocks) {
			for (auto& inst: *block) {
				if (!IsExecMerge(inst)) continue;
				const auto outer = inst.Arg(0).Resolve();
				if (outer.IsImmediate()) continue;
				const auto* q = outer.TryInstruction();
				for (;;) {
					auto* inner = inst.Arg(2).Resolve().TryInstruction();
					if (inner == nullptr || !IsExecMerge(*inner)) break;
					if (!Implies(inner->Arg(0), q)) break;
					inst.SetArg(2, inner->Arg(2));
					m_stats.chained++;
				}
			}
		}
	}

	// Whether some use of `value` (a U32 written under `p`) can read a lane `p` skipped.
	// `p_loops` is the set of loops that contain p's definition.
	bool Observed(Inst* start, const Inst* p, uint64_t p_loops) {
		std::vector<const Inst*>        stack {start};
		std::unordered_set<const Inst*> seen {start};
		while (!stack.empty()) {
			const Inst* value = stack.back();
			stack.pop_back();
			for (const auto& use: value->Uses()) {
				const Inst* user = use.user;
				if ((p_loops & ~LoopMask(user)) != 0) return true; // left a loop p is defined in
				switch (Classify(*user, use.operand, p)) {
					case Use::Guarded: break;
					case Use::Observed: return true;
					case Use::Transparent:
						if (user->GetOpcode() == ValueOpcode::Phi && p_loops != 0 &&
						    m_headers.contains(user->Parent())) {
							return true; // a loop-carried value reaches the next iteration's p
						}
						if (seen.insert(user).second) {
							if (seen.size() > kWalkBudget) {
								m_over_budget = true;
								return true;
							}
							stack.push_back(user);
						}
						break;
				}
			}
		}
		return false;
	}

	enum class Use { Guarded, Observed, Transparent };

	Use Classify(const Inst& user, size_t operand, const Inst* p) const {
		const auto op = user.GetOpcode();
		if (op == ValueOpcode::Phi) return Use::Transparent;
		if (IsSelectOp(op)) {
			if (operand == 0) return Use::Transparent;
			// An ExecMerge's skipped lanes take its previous operand, so only that one stays
			// transparent; the written operand is hidden by a predicate that implies p.
			if (operand == 1 && Implies(user.Arg(0), p)) return Use::Guarded;
			return Use::Transparent;
		}
		if (op == ValueOpcode::LogicalAnd) {
			return Implies(user.Arg(operand == 0 ? 1 : 0), p) ? Use::Guarded : Use::Transparent;
		}
		if (IsLaneWise(op)) return Use::Transparent;
		if (IsMaskedResourceOp(op) && user.NumArgs() != 0) {
			const size_t last = user.NumArgs() - 1;
			if (ArgTypeOf(op, last) != Type::U1 || operand == last) return Use::Observed;
			return Implies(user.Arg(last), p) ? Use::Guarded : Use::Observed;
		}
		return Use::Observed;
	}

	// Pass 2: Select(P, written, previous) -> written.
	void RemoveGuarded() {
		std::vector<Inst*> candidates;
		for (auto* block: m_program.blocks) {
			for (auto& inst: *block) {
				if (IsExecMerge(inst)) candidates.push_back(&inst);
			}
		}
		for (auto* select: candidates) {
			m_stats.candidates++;
			const auto cond = select->Arg(0).Resolve();
			if (cond.IsImmediate()) continue;
			const auto* p = cond.TryInstruction();
			m_over_budget = false;
			if (Observed(select, p, LoopMask(p))) {
				(m_over_budget ? m_stats.over_budget : m_stats.observed)++;
				continue;
			}
			select->ReplaceUsesWith(select->Arg(1));
			m_stats.removed++;
		}
	}

	Program&                                   m_program;
	GuardedSelectStats                         m_stats;
	std::unordered_map<const Block*, uint32_t> m_block_index;
	std::unordered_map<const Block*, uint64_t> m_loop_mask;
	std::unordered_set<const Block*>           m_headers;
	bool                                       m_over_budget = false;
};

} // namespace

GuardedSelectStats FoldGuardedSelects(Program& program) {
	return Folder(program).Run();
}

} // namespace Libs::Graphics::ShaderRecompiler::IR
