#include "common/assert.h"
#include "common/logging/log.h"
#include "graphics/shader/recompiler/frontend/translate/LiveVertexExec.h"
#include "graphics/shader/recompiler/frontend/translate/Translator.h"
#include "graphics/shader/halfRateTiles.h"
#include "graphics/shader/shader.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cinttypes>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace Libs::Graphics::ShaderRecompiler::Frontend {

static IR::DppMoveFlags DppFlags(const Decoder::Operand& operand) {
	return {
	    .control        = operand.dpp_ctrl,
	    .row_mask       = operand.dpp_row_mask,
	    .bank_mask      = operand.dpp_bank_mask,
	    .fetch_inactive = operand.dpp_fetch_inactive,
	    .bound_control  = operand.dpp_bound_ctrl,
	    .dpp8           = operand.dpp8,
	};
}

const Decoder::Operand& Translator::SourceAt(const Decoder::Instruction& inst, uint32_t index) {
	switch (index) {
		case 0: return inst.src0;
		case 1: return inst.src1;
		case 2: return inst.src2;
		case 3: return inst.src3;
		default: EXIT("decoded source operand index is out of range");
	}
}

Decoder::Operand Translator::DestinationOperand(const Decoder::Instruction& inst) {
	auto destination = inst.dst;
	if (destination.kind != Decoder::OperandKind::Vgpr) {
		return destination;
	}
	for (uint32_t index = 0; index < std::min(inst.src_count, 3u); index++) {
		const auto& source = SourceAt(inst, index);
		if (!source.dpp) {
			continue;
		}
		destination.dpp                = true;
		destination.dpp8               = source.dpp8;
		destination.dpp_ctrl           = source.dpp_ctrl;
		destination.dpp_row_mask       = source.dpp_row_mask;
		destination.dpp_bank_mask      = source.dpp_bank_mask;
		destination.dpp_fetch_inactive = source.dpp_fetch_inactive;
		destination.dpp_bound_ctrl     = source.dpp_bound_ctrl;
		break;
	}
	return destination;
}

Decoder::Operand Translator::OffsetOperand(const Decoder::Operand& operand, uint32_t offset) {
	if (offset == 0) {
		return operand;
	}
	auto result = PlainOperand(operand);
	switch (result.kind) {
		case Decoder::OperandKind::Sgpr:
		case Decoder::OperandKind::Vgpr: result.reg += offset; break;
		case Decoder::OperandKind::VccLo:
			EXIT_IF(offset != 1u);
			result.kind = Decoder::OperandKind::VccHi;
			break;
		case Decoder::OperandKind::ExecLo:
			EXIT_IF(offset != 1u);
			result.kind = Decoder::OperandKind::ExecHi;
			break;
		case Decoder::OperandKind::VccHi:
		case Decoder::OperandKind::ExecHi: EXIT("special-register operand offset is out of range");
		default: return operand;
	}
	return result;
}

Decoder::Operand Translator::ScalarDestinationOperand(const Decoder::Operand& operand,
                                                      uint32_t                offset) {
	uint32_t code = 0;
	switch (operand.kind) {
		case Decoder::OperandKind::Sgpr: code = operand.reg; break;
		case Decoder::OperandKind::VccLo: code = 106u; break;
		case Decoder::OperandKind::VccHi: code = 107u; break;
		default: EXIT("invalid scalar-memory destination");
	}
	code += offset;
	Decoder::Operand result {};
	if (code < 106u) {
		result.kind = Decoder::OperandKind::Sgpr;
		result.reg  = code;
	} else {
		switch (code) {
			case 106u: result.kind = Decoder::OperandKind::VccLo; break;
			case 107u: result.kind = Decoder::OperandKind::VccHi; break;
			default: EXIT("scalar-memory destination crosses an invalid register");
		}
	}
	return result;
}

Decoder::Operand Translator::PlainOperand(const Decoder::Operand& operand) {
	auto result               = operand;
	result.sdwa_sel           = 6;
	result.sdwa_dst_unused    = 2;
	result.omod               = 0;
	result.sdwa_sext          = false;
	result.op_sel             = false;
	result.op_sel_hi          = false;
	result.negate             = false;
	result.negate_hi          = false;
	result.absolute           = false;
	result.clamp              = false;
	result.dpp_ctrl           = 0;
	result.dpp_row_mask       = 0xf;
	result.dpp_bank_mask      = 0xf;
	result.explicit_sdwa_dst  = false;
	result.dpp_fetch_inactive = false;
	result.dpp_bound_ctrl     = false;
	result.dpp                = false;
	result.dpp8               = false;
	return result;
}

std::array<IR::U32, 2> Translator::BallotMask(IR::U1 value) {
	const auto mask = ir.Emit(IR::ValueOpcode::Ballot, {value});
	return {ir.CompositeExtract(mask, 0),
	        program.wave_size == 64u ? ir.CompositeExtract(mask, 1) : IR::U32(IR::Value(0u))};
}

IR::U32 Translator::ReadRawU32(const Decoder::Operand& operand) {
	switch (operand.kind) {
		case Decoder::OperandKind::LiteralConstant:
		case Decoder::OperandKind::IntegerInlineConstant:
		case Decoder::OperandKind::FloatInlineConstant: return IR::U32(IR::Value(operand.value));
		case Decoder::OperandKind::Null:
		case Decoder::OperandKind::SharedBase:
		case Decoder::OperandKind::PrivateBase:
		case Decoder::OperandKind::PopsExitingWaveId: return IR::U32(IR::Value(0u));
		case Decoder::OperandKind::Sgpr:
			return ir.GetScalarReg(static_cast<IR::ScalarReg>(operand.reg));
		case Decoder::OperandKind::Vgpr:
			return ir.GetVectorReg(static_cast<IR::VectorReg>(operand.reg));
		case Decoder::OperandKind::VccLo: return ir.GetVccLo();
		case Decoder::OperandKind::VccHi: return ir.GetVccHi();
		case Decoder::OperandKind::M0: return ir.GetM0();
		case Decoder::OperandKind::ExecLo: return ir.GetExecLo();
		case Decoder::OperandKind::ExecHi: return ir.GetExecHi();
		case Decoder::OperandKind::Scc:
			return ir.Select(ir.GetScc(), IR::U32(IR::Value(1u)), IR::U32(IR::Value(0u)));
		case Decoder::OperandKind::VccZ:
		case Decoder::OperandKind::ExecZ: {
			const bool vcc = operand.kind == Decoder::OperandKind::VccZ;
			auto mask = vcc ? ir.GetVccLo() : ir.GetExecLo();
			if (program.wave_size == 64u) {
				mask = ir.BitwiseOr(mask, vcc ? ir.GetVccHi() : ir.GetExecHi());
			}
			const auto zero = IR::U32(IR::Value(0u));
			return ir.Select(ir.IEqual(mask, zero), IR::U32(IR::Value(1u)), zero);
		}
		default: EXIT("invalid decoded operand used as a raw U32 source");
	}
}

// Scalar operands share one encoded namespace with VCC, M0, and EXEC aliases.
IR::U32 Translator::ReadScalarCode(uint32_t code) {
	if (code < 106u) {
		return ir.GetScalarReg(static_cast<IR::ScalarReg>(code));
	}
	switch (code) {
		case 106u: return ir.GetVccLo();
		case 107u: return ir.GetVccHi();
		case 124u: return ir.GetM0();
		case 126u:
		case 127u: {
			const auto mask = BallotMask(ir.GetExec());
			return mask[code - 126u];
		}
		default: return IR::U32(IR::Value(0u));
	}
}

IR::U32 Translator::ApplyBitSourceModifiers(const Decoder::Operand& operand, IR::U32 value) {
	if (operand.dpp) {
		value =
		    IR::U32(ir.Emit(IR::ValueOpcode::DppMoveU32, {value, ir.GetExec()}, DppFlags(operand)));
	}
	if (operand.sdwa_sel != 6u) {
		uint32_t offset = 0;
		uint32_t width  = 0;
		if (operand.sdwa_sel <= 3u) {
			offset = operand.sdwa_sel * 8u;
			width  = 8u;
		} else if (operand.sdwa_sel == 4u || operand.sdwa_sel == 5u) {
			offset = operand.sdwa_sel == 5u ? 16u : 0u;
			width  = 16u;
		} else {
			EXIT("invalid SDWA source selector");
		}
		const auto opcode = operand.sdwa_sext ? IR::ValueOpcode::BitFieldSExtract
		                                      : IR::ValueOpcode::BitFieldUExtract;
		value             = IR::U32(ir.Emit(opcode, {value, IR::Value(offset), IR::Value(width)}));
	}
	return value;
}

IR::Value Translator::ReadOperand(const Decoder::Operand& operand, IR::Type type) {
	if (type == IR::Type::U16) {
		return ir.Emit(IR::ValueOpcode::ConvertU16U32,
		               {ApplyBitSourceModifiers(operand, ReadRawU32(operand))});
	}
	if (type == IR::Type::F16) {
		const auto bits = IR::U16(ir.Emit(IR::ValueOpcode::ConvertU16U32,
		                                  {ApplyBitSourceModifiers(operand, ReadRawU32(operand))}));
		return ir.Emit(IR::ValueOpcode::BitCastF16U16, {bits});
	}
	if (type == IR::Type::U1) {
		switch (operand.kind) {
			case Decoder::OperandKind::Scc: return ir.GetScc();
			case Decoder::OperandKind::ExecLo:
			case Decoder::OperandKind::ExecHi: return ir.GetExec();
			case Decoder::OperandKind::VccLo:
			case Decoder::OperandKind::VccHi: return ir.GetVcc();
			case Decoder::OperandKind::VccZ: return ir.LogicalNot(ir.GetVcc());
			case Decoder::OperandKind::ExecZ: return ir.LogicalNot(ir.GetExec());
			default: break;
		}
		return ir.INotEqual(ReadRawU32(operand), IR::U32(IR::Value(0u)));
	}
	if (type == IR::Type::U64 || type == IR::Type::F64) {
		auto pair = ReadU32Pair(operand);
		if (type == IR::Type::F64) {
			if (operand.kind == Decoder::OperandKind::LiteralConstant) {
				pair = {IR::U32(IR::Value(0u)), IR::U32(IR::Value(operand.value))};
			}
			if (operand.absolute) {
				pair[1] = ir.BitwiseAnd(pair[1], IR::U32(IR::Value(0x7fffffffu)));
			}
			if (operand.negate) {
				pair[1] = ir.BitwiseXor(pair[1], IR::U32(IR::Value(0x80000000u)));
			}
		}
		const auto bits = ir.ConstructU64(pair[0], pair[1]);
		return type == IR::Type::F64 ? ir.Emit(IR::ValueOpcode::BitCastF64U64, {bits}) : IR::Value(bits);
	}
	auto bits = ApplyBitSourceModifiers(operand, ReadRawU32(operand));
	if (TypesOverlap(type, IR::Type::F32) && !TypesOverlap(type, IR::Type::U32)) {
		auto value = ir.BitCastF32(bits);
		if (operand.absolute) {
			value = IR::F32(ir.Emit(IR::ValueOpcode::FPAbs32, {value}));
		}
		if (operand.negate) {
			value = IR::F32(ir.Emit(IR::ValueOpcode::FPNeg32, {value}));
		}
		return value;
	}
	if (operand.absolute) {
		bits = ir.BitwiseAnd(bits, IR::U32(IR::Value(0x7fffffffu)));
	}
	if (operand.negate) {
		bits = ir.BitwiseXor(bits, IR::U32(IR::Value(0x80000000u)));
	}
	if (!TypesOverlap(type, IR::Type::U32)) {
		EXIT("opcode %u at 0x%08x requested unsupported operand type %s",
		     static_cast<uint32_t>(current_opcode), current_pc, IR::TypeName(type).c_str());
	}
	return bits;
}

void Translator::WriteRawU32(const Decoder::Operand& operand, IR::U32 value) {
	if (operand.kind == Decoder::OperandKind::Null) {
		return;
	}
	if (operand.sdwa_sel != 6u) {
		uint32_t offset = 0;
		uint32_t width  = 0;
		if (operand.sdwa_sel <= 3u) {
			offset = operand.sdwa_sel * 8u;
			width  = 8u;
		} else if (operand.sdwa_sel == 4u || operand.sdwa_sel == 5u) {
			offset = operand.sdwa_sel == 5u ? 16u : 0u;
			width  = 16u;
		} else {
			EXIT("invalid SDWA destination selector");
		}
		switch (operand.sdwa_dst_unused) {
			case 0:
				value =
				    IR::U32(ir.Emit(IR::ValueOpcode::BitFieldInsert,
				                    {IR::Value(0u), value, IR::Value(offset), IR::Value(width)}));
				break;
			case 1: {
				const auto extended = IR::U32(ir.Emit(IR::ValueOpcode::BitFieldSExtract,
				                                      {value, IR::Value(0u), IR::Value(width)}));
				value               = ir.ShiftLeftLogical(extended, IR::U32(IR::Value(offset)));
				break;
			}
			case 2:
				value = IR::U32(ir.Emit(IR::ValueOpcode::BitFieldInsert,
				                        {ReadRawU32(PlainOperand(operand)), value, IR::Value(offset),
				                         IR::Value(width)}));
				break;
			default: EXIT("reserved SDWA DST_U mode");
		}
	}
	switch (operand.kind) {
		case Decoder::OperandKind::Sgpr: {
			const auto reg = static_cast<IR::ScalarReg>(operand.reg);
			ir.SetScalarReg(reg, value);
			program.scalar_writes.push_back({current_pc, reg, value});
			ir.SetScalarMaskTag(reg, IR::U1(IR::Value(false)));
			if (IR::RegIndex(reg) > 0u) {
				ir.SetScalarMaskTag(static_cast<IR::ScalarReg>(IR::RegIndex(reg) - 1u),
				                    IR::U1(IR::Value(false)));
			}
			break;
		}
		case Decoder::OperandKind::Vgpr: {
			const auto reg = static_cast<IR::VectorReg>(operand.reg);
			const auto old = ir.GetVectorReg(reg);
			if (operand.dpp) {
				value = IR::U32(ir.Emit(IR::ValueOpcode::DppUpdateU32, {value, old, ir.GetExec()},
				                        DppFlags(operand)));
			} else {
				value = IR::U32(ir.Emit(IR::ValueOpcode::SelectU32, {ir.GetExec(), value, old},
				                        IR::SelectOrigin::ExecMerge));
			}
			ir.SetVectorReg(reg, value);
			break;
		}
		case Decoder::OperandKind::VccLo:
			ir.SetVccLo(IR::U32(value));
			ir.SetVcc(ThreadBit({value, ir.GetVccHi()}));
			break;
		case Decoder::OperandKind::VccHi:
			ir.SetVccHi(IR::U32(value));
			ir.SetVcc(ThreadBit({ir.GetVccLo(), value}));
			break;
		case Decoder::OperandKind::M0: ir.SetM0(IR::U32(value)); break;
		case Decoder::OperandKind::ExecLo:
			ir.SetExecLo(IR::U32(value));
			ir.SetExec(ThreadBit({value, ir.GetExecHi()}));
			break;
		case Decoder::OperandKind::ExecHi:
			ir.SetExecHi(IR::U32(value));
			ir.SetExec(ThreadBit({ir.GetExecLo(), value}));
			break;
		case Decoder::OperandKind::Scc:
			ir.SetScc(ir.INotEqual(value, IR::U32(IR::Value(0u))));
			break;
		default: EXIT("invalid decoded operand used as a destination");
	}
}

IR::F32 Translator::ApplyF32ResultModifiers(const Decoder::Operand& operand, IR::F32 value) {
	if (operand.omod != 0u) {
		float multiplier = 0.5f;
		switch (operand.omod) {
			case 1u: multiplier = 2.0f; break;
			case 2u: multiplier = 4.0f; break;
			default: break;
		}
		value = IR::F32(ir.Emit(IR::ValueOpcode::FPMul32, {value, IR::Value::F32(multiplier)}));
	}
	if (operand.clamp) {
		value = IR::F32(ir.Emit(IR::ValueOpcode::FPSaturate32, {value}));
	}
	return value;
}

void Translator::WriteOperand(const Decoder::Operand& operand, IR::Value value) {
	if (operand.kind == Decoder::OperandKind::Null) {
		return;
	}
	auto type = value.GetType();
	if (type == IR::Type::F32) {
		value = ApplyF32ResultModifiers(operand, IR::F32(value));
		type  = IR::Type::F32;
	}
	if (type == IR::Type::Opaque) {
		EXIT("opcode %u at 0x%08x produced an untyped value", static_cast<uint32_t>(current_opcode),
		     current_pc);
	}
	if (type == IR::Type::U1) {
		switch (operand.kind) {
			case Decoder::OperandKind::Scc: ir.SetScc(IR::U1(value)); return;
			case Decoder::OperandKind::ExecLo:
			case Decoder::OperandKind::ExecHi: {
				const auto mask = BallotMask(IR::U1(value));
				ir.SetExec(IR::U1(value));
				ir.SetExecLo(mask[0]);
				// In wave32 a lane-mask write touches only the low half; the high half is a free SGPR.
				if (program.wave_size != 32u) {
					ir.SetExecHi(mask[1]);
				}
				return;
			}
			case Decoder::OperandKind::VccLo:
			case Decoder::OperandKind::VccHi: {
				const auto mask = BallotMask(IR::U1(value));
				ir.SetVcc(IR::U1(value));
				ir.SetVccLo(mask[0]);
				if (program.wave_size != 32u) {
					ir.SetVccHi(mask[1]);
				}
				return;
			}
			default:
				WriteRawU32(operand, ir.Select(IR::U1(value), IR::U32(IR::Value(1u)),
				                               IR::U32(IR::Value(0u))));
				return;
		}
	}
	if (type == IR::Type::U16) {
		Write16Bits(operand, IR::U32(ir.Emit(IR::ValueOpcode::ConvertU32U16, {IR::U16(value)})));
		return;
	}
	if (type == IR::Type::F16) {
		const auto bits = IR::U16(ir.Emit(IR::ValueOpcode::BitCastU16F16, {value}));
		Write16Bits(operand, IR::U32(ir.Emit(IR::ValueOpcode::ConvertU32U16, {bits})));
		return;
	}
	if (type == IR::Type::F64) {
		value = ir.Emit(IR::ValueOpcode::BitCastU64F64, {value});
		type  = IR::Type::U64;
	}
	if (type == IR::Type::U64) {
		WriteU32Pair(operand, {ir.CompositeExtract(value, 0), ir.CompositeExtract(value, 1)});
		return;
	}
	if (type == IR::Type::F32) {
		WriteRawU32(operand, ir.BitCastU32(IR::F32(value)));
		return;
	}
	EXIT_IF(type != IR::Type::U32);
	WriteRawU32(operand, IR::U32(value));
}

IR::U32 Translator::PackHalf2x16(IR::F32 low, IR::F32 high) {
	const auto pair = ir.Emit(IR::ValueOpcode::CompositeConstructF32x2, {low, high});
	return IR::U32(ir.Emit(IR::ValueOpcode::PackHalf2x16, {pair}));
}

void Translator::Write16Bits(const Decoder::Operand& operand, IR::U32 value) {
	auto destination = operand;
	// Native GFX10 16-bit results preserve the unselected half. Plain/DPP destinations use the
	// low half; native VOP3 may already select either half. Explicit SDWA retains encoded DST_U.
	if (!destination.explicit_sdwa_dst) {
		if (destination.sdwa_sel == 6u) {
			destination.sdwa_sel = 4u;
		}
		destination.sdwa_dst_unused = 2u;
	}
	destination.omod   = 0u;
	destination.op_sel = false;
	destination.clamp  = false;
	// A field selector keeps only the field's bits; a full-dword SDWA selector zero-extends.
	WriteRawU32(destination, destination.sdwa_sel == 6u
	                             ? ir.BitwiseAnd(value, IR::U32(IR::Value(0xffffu)))
	                             : value);
}

void Translator::WriteF16(const Decoder::Operand& operand, IR::F32 value) {
	value           = ApplyF32ResultModifiers(operand, value);
	const auto half = IR::F16(ir.Emit(IR::ValueOpcode::ConvertF16F32, {value}));
	const auto bits = IR::U32(ir.Emit(IR::ValueOpcode::ConvertU32U16,
	                                  {IR::U16(ir.Emit(IR::ValueOpcode::BitCastU16F16, {half}))}));
	Write16Bits(operand, bits);
}

IR::U32 Translator::ReadU32(const Decoder::Operand& operand) {
	return IR::U32(ReadOperand(operand, IR::Type::U32));
}

std::array<IR::U32, 2> Translator::ReadU32Pair(const Decoder::Operand& operand) {
	if (operand.kind == Decoder::OperandKind::PrivateBase ||
	    operand.kind == Decoder::OperandKind::SharedBase) {
		return {IR::U32(IR::Value(0u)), IR::U32(IR::Value(
		    operand.kind == Decoder::OperandKind::PrivateBase ? Decoder::PrivateApertureHigh
		                                                      : Decoder::SharedApertureHigh))};
	}
	if (operand.kind == Decoder::OperandKind::ExecLo) {
		return {ir.GetExecLo(), ir.GetExecHi()};
	}
	if (operand.kind == Decoder::OperandKind::VccLo) {
		return {ir.GetVccLo(), ir.GetVccHi()};
	}
	if (operand.kind == Decoder::OperandKind::FloatInlineConstant) {
		const auto bits =
		    operand.value == 0x3e22f983u
		        ? 0x3fc45f306dc9c882ull
		        : std::bit_cast<uint64_t>(static_cast<double>(std::bit_cast<float>(operand.value)));
		return {IR::U32(IR::Value(static_cast<uint32_t>(bits))),
		        IR::U32(IR::Value(static_cast<uint32_t>(bits >> 32u)))};
	}
	const auto low = ApplyBitSourceModifiers(operand, ReadRawU32(operand));
	IR::U32    high(IR::Value(0u));
	if (operand.kind == Decoder::OperandKind::Sgpr || operand.kind == Decoder::OperandKind::Vgpr) {
		high = ReadRawU32(OffsetOperand(operand, 1));
	} else if (operand.kind == Decoder::OperandKind::IntegerInlineConstant &&
	           operand.signed_val < 0) {
		high = IR::U32(IR::Value(0xffffffffu));
	}
	return {low, high};
}

IR::U64 Translator::ReadU64(const Decoder::Operand& operand) {
	return IR::U64(ReadOperand(operand, IR::Type::U64));
}

IR::F32 Translator::ReadF16LaneAsF32(const Decoder::Operand& operand, bool high_lane) {
	const auto bits     = Read16LaneBits(operand, high_lane);
	const auto half_u16 = IR::U16(ir.Emit(IR::ValueOpcode::ConvertU16U32, {bits}));
	const auto half     = IR::F16(ir.Emit(IR::ValueOpcode::BitCastF16U16, {half_u16}));
	return IR::F32(ir.Emit(IR::ValueOpcode::ConvertF32F16, {half}));
}

IR::F32 Translator::ReadF16AsF32(const Decoder::Operand& operand) {
	return ReadF16LaneAsF32(operand, false);
}

IR::F32 Translator::ReadMixF32(const Decoder::Operand& operand) {
	if (operand.op_sel_hi) {
		return ReadF16AsF32(operand);
	}
	auto value_operand      = operand;
	value_operand.op_sel    = false;
	value_operand.op_sel_hi = false;
	value_operand.negate_hi = false;
	return IR::F32(ReadOperand(value_operand, IR::Type::F32));
}

IR::U32 Translator::ReadU16LaneAsU32(const Decoder::Operand& operand, bool high_lane,
                                     bool sign_extend) {
	auto value = Read16LaneBits(operand, high_lane);
	if (sign_extend) {
		value = IR::U32(
		    ir.Emit(IR::ValueOpcode::BitFieldSExtract, {value, IR::Value(0u), IR::Value(16u)}));
	}
	return value;
}

IR::U32 Translator::ReadU16AsU32(const Decoder::Operand& operand, bool sign_extend) {
	return ReadU16LaneAsU32(operand, false, sign_extend);
}

IR::U32 Translator::Read16LaneBits(const Decoder::Operand& operand, bool high_lane) {
	auto raw_operand      = operand;
	raw_operand.sdwa_sel  = 6;
	raw_operand.sdwa_sext = false;
	auto bits             = ReadRawU32(operand);
	if (operand.kind == Decoder::OperandKind::FloatInlineConstant) {
		// Inline floats encode the operand's width before SDWA or OP_SEL selects bits.
		const auto value = operand.value;
		bits             = IR::U32(IR::Value(value == 0x3e22f983u
		                                         ? 0x3118u
		                                         : ((value >> 16u) & 0x8000u) |
		                                               ((((value >> 23u) & 0xffu) - 112u) << 10u)));
	}
	bits = ApplyBitSourceModifiers(raw_operand, bits);
	uint32_t offset = (high_lane ? operand.op_sel_hi : operand.op_sel) ? 16u : 0u;
	uint32_t width  = 16u;
	if (operand.sdwa_sel <= 3u) {
		offset = operand.sdwa_sel * 8u;
		width  = 8u;
	} else if (operand.sdwa_sel == 4u || operand.sdwa_sel == 5u) {
		offset = operand.sdwa_sel == 5u ? 16u : 0u;
	}
	const auto extract = width == 8u && operand.sdwa_sext
	                         ? IR::ValueOpcode::BitFieldSExtract
	                         : IR::ValueOpcode::BitFieldUExtract;
	auto value = IR::U32(ir.Emit(extract, {bits, IR::Value(offset), IR::Value(width)}));
	if (width == 8u && operand.sdwa_sext) {
		value = ir.BitwiseAnd(value, IR::U32(IR::Value(0xffffu)));
	}
	if (operand.absolute) {
		value = ir.BitwiseAnd(value, IR::U32(IR::Value(0x7fffu)));
	}
	if (high_lane ? operand.negate_hi : operand.negate) {
		value = ir.BitwiseXor(value, IR::U32(IR::Value(0x8000u)));
	}
	return value;
}

std::array<IR::U32, 2> Translator::ExtractU64(IR::U64 value) {
	return {ir.CompositeExtract(value, 0), ir.CompositeExtract(value, 1)};
}

void Translator::WriteU32Pair(const Decoder::Operand&       operand,
                              const std::array<IR::U32, 2>& value) {
	if (operand.kind == Decoder::OperandKind::Null) {
		return;
	}
	switch (operand.kind) {
		case Decoder::OperandKind::ExecLo:
			ir.SetExec(ThreadBit(value));
			ir.SetExecLo(value[0]);
			ir.SetExecHi(value[1]);
			return;
		case Decoder::OperandKind::VccLo:
			ir.SetVcc(ThreadBit(value));
			ir.SetVccLo(value[0]);
			ir.SetVccHi(value[1]);
			return;
		case Decoder::OperandKind::Sgpr: break;
		default: break;
	}
	WriteRawU32(operand, value[0]);
	WriteRawU32(OffsetOperand(operand, 1), value[1]);
}

IR::U1 Translator::ThreadBit(const std::array<IR::U32, 2>& mask) {
	const auto lane = IR::U32(ir.Emit(IR::ValueOpcode::LaneId));
	const auto word = program.wave_size == 64u
	                      ? ir.Select(ir.ULessThan(lane, IR::U32(IR::Value(32u))), mask[0], mask[1])
	                      : mask[0];
	const auto bit  = ir.BitwiseAnd(lane, IR::U32(IR::Value(31u)));
	return ir.INotEqual(ir.BitwiseAnd(ir.ShiftRightLogical(word, bit), IR::U32(IR::Value(1u))),
	                    IR::U32(IR::Value(0u)));
}

IR::U32 Translator::ConditionBit(const Decoder::Operand& operand) {
	return ir.Select(ReadMask(operand), IR::U32(IR::Value(1u)), IR::U32(IR::Value(0u)));
}

IR::U1 Translator::ReadMask(const Decoder::Operand& operand) {
	if (operand.kind == Decoder::OperandKind::LiteralConstant ||
	    operand.kind == Decoder::OperandKind::IntegerInlineConstant ||
	    operand.kind == Decoder::OperandKind::FloatInlineConstant) {
		return ThreadBit(ReadU32Pair(operand));
	}
	switch (operand.kind) {
		case Decoder::OperandKind::Sgpr: {
			const auto reg = static_cast<IR::ScalarReg>(operand.reg);
			const auto mask = program.wave_size == 64u
			                      ? ReadU32Pair(operand)
			                      : std::array {ReadRawU32(operand), IR::U32(IR::Value(0u))};
			return IR::U1(ir.Emit(
			    IR::ValueOpcode::SelectU1,
			    {ir.GetScalarMaskTag(reg), ir.GetThreadBitScalarReg(reg), ThreadBit(mask)}));
		}
		case Decoder::OperandKind::ExecLo:
		case Decoder::OperandKind::ExecHi: return ir.GetExec();
		case Decoder::OperandKind::VccLo:
		case Decoder::OperandKind::VccHi:
			return program.wave_size == 32u
			           ? ThreadBit({ReadRawU32(operand), IR::U32(IR::Value(0u))})
			           : ir.GetVcc();
		case Decoder::OperandKind::Scc: return ir.GetScc();
		case Decoder::OperandKind::VccZ: return ir.LogicalNot(ir.GetVcc());
		case Decoder::OperandKind::ExecZ: return ir.LogicalNot(ir.GetExec());
		default: return ir.INotEqual(ReadRawU32(operand), IR::U32(IR::Value(0u)));
	}
}

IR::U1 Translator::ReadMaskValid(const Decoder::Operand& operand) {
	if (operand.kind == Decoder::OperandKind::LiteralConstant ||
	    operand.kind == Decoder::OperandKind::IntegerInlineConstant ||
	    operand.kind == Decoder::OperandKind::FloatInlineConstant) {
		const bool zero = operand.value == 0u;
		const bool ones = operand.value == 0xffffffffu &&
		                  operand.kind == Decoder::OperandKind::IntegerInlineConstant &&
		                  operand.signed_val < 0;
		return IR::U1(IR::Value(zero || ones));
	}
	switch (operand.kind) {
		case Decoder::OperandKind::Null:
		case Decoder::OperandKind::PopsExitingWaveId: return IR::U1(IR::Value(true));
		case Decoder::OperandKind::Sgpr:
			return ir.GetScalarMaskTag(static_cast<IR::ScalarReg>(operand.reg));
		case Decoder::OperandKind::ExecLo:
		case Decoder::OperandKind::ExecHi:
		case Decoder::OperandKind::VccLo:
		case Decoder::OperandKind::VccHi:
		case Decoder::OperandKind::VccZ:
		case Decoder::OperandKind::ExecZ:
		case Decoder::OperandKind::Scc: return IR::U1(IR::Value(true));
		default: return IR::U1(IR::Value(false));
	}
}

std::array<IR::U32, 2> Translator::WriteMask(const Decoder::Operand& operand, IR::U1 value,
                                             bool write_64) {
	const auto mask = BallotMask(value);
	switch (operand.kind) {
		case Decoder::OperandKind::Sgpr: {
			const auto reg  = static_cast<IR::ScalarReg>(operand.reg);
			ir.SetThreadBitScalarReg(reg, value);
			ir.SetScalarMaskTag(reg, IR::U1(IR::Value(true)));
			if (IR::RegIndex(reg) > 0u) {
				ir.SetScalarMaskTag(static_cast<IR::ScalarReg>(IR::RegIndex(reg) - 1u),
				                    IR::U1(IR::Value(false)));
			}
			ir.SetScalarReg(reg, mask[0]);
			program.scalar_writes.push_back({current_pc, reg, mask[0]});
			// A wave32 VALU mask destination must not overwrite the neighboring SGPR.
			if ((write_64 || program.wave_size == 64u) &&
			    IR::RegIndex(reg) + 1u < IR::NumScalarRegs) {
				const auto high = static_cast<IR::ScalarReg>(IR::RegIndex(reg) + 1u);
				ir.SetScalarReg(high, mask[1]);
				program.scalar_writes.push_back({current_pc, high, mask[1]});
				ir.SetThreadBitScalarReg(high, IR::U1(IR::Value(false)));
				ir.SetScalarMaskTag(high, IR::U1(IR::Value(false)));
			}
			return mask;
		}
		case Decoder::OperandKind::ExecLo:
		case Decoder::OperandKind::ExecHi: {
			ir.SetExec(value);
			ir.SetExecLo(mask[0]);
			// In wave32 a lane-mask write touches only the low half; exec_hi is a free SGPR.
			if (write_64 || program.wave_size == 64u) {
				ir.SetExecHi(mask[1]);
			}
			return mask;
		}
		case Decoder::OperandKind::VccLo:
		case Decoder::OperandKind::VccHi: {
			if (!write_64 && program.wave_size == 32u) {
				WriteRawU32(operand, mask[0]);
				return mask;
			}
			ir.SetVcc(value);
			ir.SetVccLo(mask[0]);
			if (write_64 || program.wave_size == 64u) {
				ir.SetVccHi(mask[1]);
			}
			return mask;
		}
		case Decoder::OperandKind::Scc: ir.SetScc(value); return mask;
		default:
			WriteRawU32(operand, mask[0]);
			WriteRawU32(OffsetOperand(operand, 1), mask[1]);
			return mask;
	}
}

void Translator::WriteCompareResult(const Decoder::Operand& operand, IR::U1 value) {
	if (operand.kind == Decoder::OperandKind::Scc) {
		WriteOperand(operand, value);
		return;
	}
	// VALU instructions only write lanes enabled by the incoming EXEC mask. This is
	// especially important for V_CMPX: replacing EXEC with the ungated comparison would
	// reactivate lanes disabled by an enclosing divergent region.
	WriteMask(operand, ir.LogicalAnd(ir.GetExec(), value));
}

void Translator::AddBranchCondition(const CFG::Graph& graph, const CFG::BasicBlock& source,
                                    IR::Block& info) {
	const auto native_condition = [&](CFG::BranchCondition kind) -> IR::U1 {
		// A zero kind negates the vote of the nonzero kind that follows it in the enum.
		const bool zero = kind == CFG::BranchCondition::SccZero ||
		                  kind == CFG::BranchCondition::VccZero ||
		                  kind == CFG::BranchCondition::ExecZero;
		if (zero) kind = static_cast<CFG::BranchCondition>(static_cast<int>(kind) + 1);
		IR::U1 condition;
		switch (kind) {
			case CFG::BranchCondition::Always: condition = IR::U1(IR::Value(true)); break;
			case CFG::BranchCondition::SccNonZero: condition = ir.GetScc(); break;
			case CFG::BranchCondition::VccNonZero: condition = ir.GetVcc(); break;
			case CFG::BranchCondition::ExecNonZero: condition = ir.GetExec(); break;
			case CFG::BranchCondition::ScalarInstruction:
				EXIT_IF(instruction_branch_condition.IsEmpty());
				condition = instruction_branch_condition;
				break;
			default: EXIT("block %u has an invalid native branch condition", source.id);
		}
		const auto vote = IR::U1(ir.Emit(IR::ValueOpcode::ConditionRef, {condition}, kind));
		return zero ? ir.LogicalNot(vote) : vote;
	};
	const auto expression = [&](auto&& self, uint32_t index) -> IR::U1 {
		const auto& value = graph.expressions.at(index);
		switch (value.op) {
			case CFG::ConditionExpression::Op::Constant: return IR::U1(IR::Value(value.lhs != 0));
			case CFG::ConditionExpression::Op::Variable: return ir.GetGotoVariable(value.lhs);
			case CFG::ConditionExpression::Op::Native:
				return native_condition(static_cast<CFG::BranchCondition>(value.lhs));
			case CFG::ConditionExpression::Op::Not: return ir.LogicalNot(self(self, value.lhs));
			case CFG::ConditionExpression::Op::Or:
				return ir.LogicalOr(self(self, value.lhs), self(self, value.rhs));
		}
		EXIT("invalid CFG condition expression");
	};
	for (const auto& assignment: source.assignments) {
		ir.SetGotoVariable(assignment.variable, expression(expression, assignment.expression));
	}
	const auto& term = source.terminator;
	if (term.kind == CFG::TerminatorKind::IndirectBranch) {
		if (term.indirect_selector_code != UINT32_MAX) {
			info.indirect_target = ReadScalarCode(term.indirect_selector_code);
		} else if (term.indirect_pc_sgpr != UINT32_MAX) {
			info.indirect_target = ir.GetScalarReg(static_cast<IR::ScalarReg>(term.indirect_pc_sgpr));
		} else {
			EXIT("block %u has no indirect branch selector", source.id);
		}
		ir.Emit(IR::ValueOpcode::ReferenceU32, {info.indirect_target});
		return;
	}
	if (term.kind == CFG::TerminatorKind::ConditionalBranch) {
		const auto condition = term.expression != UINT32_MAX
		                           ? expression(expression, term.expression)
		                           : native_condition(term.condition);
		info.condition = condition;
		ir.Emit(IR::ValueOpcode::Reference, {condition});
	}
}

namespace {

bool IsCodeTableLoad(const CFG::Graph& cfg, uint32_t pc) {
	return std::ranges::find(cfg.code_table_load_pcs, pc) != cfg.code_table_load_pcs.end();
}

const EmbeddedFetchLoad* FindEmbeddedFetchLoad(const EmbeddedFetchPlan* plan, uint32_t pc) {
	if (plan == nullptr) {
		return nullptr;
	}
	const auto found = std::ranges::find(plan->loads, pc, &EmbeddedFetchLoad::pc);
	return found != plan->loads.end() ? &*found : nullptr;
}

int ResolveEmbeddedFetchResource(const ShaderVertexInputInfo& input,
                                 const EmbeddedFetchLoad&     load) {
	if (load.attrib_id >= 0 && load.attrib_id < input.resources_num &&
	    input.resources_dst[load.attrib_id].attr_id == load.attrib_id) {
		return load.attrib_id;
	}
	for (int index = 0; index < input.resources_num; index++) {
		const auto& destination = input.resources_dst[index];
		if (destination.attr_id == load.attrib_id &&
		    load.components <= static_cast<uint32_t>(std::max(destination.registers_num, 1))) {
			return index;
		}
	}
	for (int index = 0; index < input.resources_num; index++) {
		if (input.resources_dst[index].attr_id == load.attrib_id) {
			return index;
		}
	}
	return -1;
}

bool IsBufferDwordLoad(Decoder::Opcode opcode) {
	switch (opcode) {
		case Decoder::Opcode::BUFFER_LOAD_DWORD:
		case Decoder::Opcode::BUFFER_LOAD_DWORDX2:
		case Decoder::Opcode::BUFFER_LOAD_DWORDX3:
		case Decoder::Opcode::BUFFER_LOAD_DWORDX4:
		case Decoder::Opcode::BUFFER_LOAD_FORMAT_X:
		case Decoder::Opcode::BUFFER_LOAD_FORMAT_XY:
		case Decoder::Opcode::BUFFER_LOAD_FORMAT_XYZ:
		case Decoder::Opcode::BUFFER_LOAD_FORMAT_XYZW:
		case Decoder::Opcode::TBUFFER_LOAD_FORMAT_X:
		case Decoder::Opcode::TBUFFER_LOAD_FORMAT_XY:
		case Decoder::Opcode::TBUFFER_LOAD_FORMAT_XYZ:
		case Decoder::Opcode::TBUFFER_LOAD_FORMAT_XYZW: return true;
		default: return false;
	}
}

void IncludeInstructionVectorRegisters(const Decoder::Instruction& inst, uint32_t& vector_limit) {
	const auto include_vector = [&](const Decoder::Operand& operand, uint32_t count = 1u) {
		if (operand.kind == Decoder::OperandKind::Vgpr) {
			vector_limit = std::min(IR::NumVectorRegs, std::max(vector_limit, operand.reg + count));
		}
	};
	const bool memory_family =
	    inst.family == Decoder::Family::MUBUF || inst.family == Decoder::Family::MTBUF ||
	    inst.family == Decoder::Family::FLAT || inst.family == Decoder::Family::DS ||
	    inst.family == Decoder::Family::MIMG;
	include_vector(inst.dst, memory_family ? std::max(inst.data_dwords, 1u) : 1u);
	include_vector(inst.dst2);
	include_vector(inst.src0);
	include_vector(inst.src1);
	include_vector(inst.src2);
	include_vector(inst.src3);
	switch (inst.opcode) {
		case Decoder::Opcode::V_CVT_F64_I32:
		case Decoder::Opcode::V_CVT_F64_F32:
		case Decoder::Opcode::V_CVT_F64_U32: include_vector(inst.dst, 2u); break;
		case Decoder::Opcode::V_FMA_F64: include_vector(inst.src2, 2u); [[fallthrough]];
		case Decoder::Opcode::V_ADD_F64:
		case Decoder::Opcode::V_MIN_F64:
		case Decoder::Opcode::V_MAX_F64:
		case Decoder::Opcode::V_MUL_F64: include_vector(inst.src1, 2u); [[fallthrough]];
		case Decoder::Opcode::V_RCP_F64:
		case Decoder::Opcode::V_TRUNC_F64:
		case Decoder::Opcode::V_CEIL_F64:
		case Decoder::Opcode::V_FLOOR_F64:
		case Decoder::Opcode::V_FRACT_F64: include_vector(inst.dst, 2u); [[fallthrough]];
		case Decoder::Opcode::V_CVT_F32_F64: include_vector(inst.src0, 2u); break;
		case Decoder::Opcode::V_CMP_F_F64:
		case Decoder::Opcode::V_CMP_LT_F64:
		case Decoder::Opcode::V_CMP_EQ_F64:
		case Decoder::Opcode::V_CMP_LE_F64:
		case Decoder::Opcode::V_CMP_GT_F64:
		case Decoder::Opcode::V_CMP_LG_F64:
		case Decoder::Opcode::V_CMP_GE_F64:
		case Decoder::Opcode::V_CMP_O_F64:
		case Decoder::Opcode::V_CMP_U_F64:
		case Decoder::Opcode::V_CMP_NGE_F64:
		case Decoder::Opcode::V_CMP_NLG_F64:
		case Decoder::Opcode::V_CMP_NGT_F64:
		case Decoder::Opcode::V_CMP_NLE_F64:
		case Decoder::Opcode::V_CMP_NEQ_F64:
		case Decoder::Opcode::V_CMP_NLT_F64:
		case Decoder::Opcode::V_CMP_TRU_F64:
		case Decoder::Opcode::V_CMPX_F_F64:
		case Decoder::Opcode::V_CMPX_LT_F64:
		case Decoder::Opcode::V_CMPX_EQ_F64:
		case Decoder::Opcode::V_CMPX_LE_F64:
		case Decoder::Opcode::V_CMPX_GT_F64:
		case Decoder::Opcode::V_CMPX_LG_F64:
		case Decoder::Opcode::V_CMPX_GE_F64:
		case Decoder::Opcode::V_CMPX_O_F64:
		case Decoder::Opcode::V_CMPX_U_F64:
		case Decoder::Opcode::V_CMPX_NGE_F64:
		case Decoder::Opcode::V_CMPX_NLG_F64:
		case Decoder::Opcode::V_CMPX_NGT_F64:
		case Decoder::Opcode::V_CMPX_NLE_F64:
		case Decoder::Opcode::V_CMPX_NEQ_F64:
		case Decoder::Opcode::V_CMPX_NLT_F64:
		case Decoder::Opcode::V_CMPX_TRU_F64:
		case Decoder::Opcode::V_CMP_F_I64:
		case Decoder::Opcode::V_CMP_LT_I64:
		case Decoder::Opcode::V_CMP_EQ_I64:
		case Decoder::Opcode::V_CMP_LE_I64:
		case Decoder::Opcode::V_CMP_GT_I64:
		case Decoder::Opcode::V_CMP_NE_I64:
		case Decoder::Opcode::V_CMP_GE_I64:
		case Decoder::Opcode::V_CMP_T_I64:
		case Decoder::Opcode::V_CMP_F_U64:
		case Decoder::Opcode::V_CMP_LT_U64:
		case Decoder::Opcode::V_CMP_EQ_U64:
		case Decoder::Opcode::V_CMP_LE_U64:
		case Decoder::Opcode::V_CMP_GT_U64:
		case Decoder::Opcode::V_CMP_NE_U64:
		case Decoder::Opcode::V_CMP_GE_U64:
		case Decoder::Opcode::V_CMP_T_U64:
		case Decoder::Opcode::V_CMPX_F_I64:
		case Decoder::Opcode::V_CMPX_LT_I64:
		case Decoder::Opcode::V_CMPX_EQ_I64:
		case Decoder::Opcode::V_CMPX_LE_I64:
		case Decoder::Opcode::V_CMPX_GT_I64:
		case Decoder::Opcode::V_CMPX_NE_I64:
		case Decoder::Opcode::V_CMPX_GE_I64:
		case Decoder::Opcode::V_CMPX_T_I64:
		case Decoder::Opcode::V_CMPX_F_U64:
		case Decoder::Opcode::V_CMPX_LT_U64:
		case Decoder::Opcode::V_CMPX_EQ_U64:
		case Decoder::Opcode::V_CMPX_LE_U64:
		case Decoder::Opcode::V_CMPX_GT_U64:
		case Decoder::Opcode::V_CMPX_NE_U64:
		case Decoder::Opcode::V_CMPX_GE_U64:
		case Decoder::Opcode::V_CMPX_T_U64:
			include_vector(inst.src0, 2u);
			include_vector(inst.src1, 2u);
			break;
		default: break;
	}
	if (inst.family == Decoder::Family::DS) {
		switch (inst.opcode) {
			case Decoder::Opcode::DS_ADD_U64:
			case Decoder::Opcode::DS_OR_B64:
			case Decoder::Opcode::DS_MAX_RTN_U64:
			case Decoder::Opcode::DS_WRITE_B64:
			case Decoder::Opcode::DS_WRITE_B96:
			case Decoder::Opcode::DS_WRITE_B128: include_vector(inst.src1, inst.data_dwords); break;
			case Decoder::Opcode::DS_CMPST_RTN_B64:
				include_vector(inst.src1, 2u);
				include_vector(inst.src2, 2u);
				break;
			case Decoder::Opcode::DS_WRITE2_B32:
			case Decoder::Opcode::DS_WRITE2ST64_B32:
			case Decoder::Opcode::DS_WRITE2_B64:
			case Decoder::Opcode::DS_WRITE2ST64_B64: {
				const auto width = std::max(inst.data_dwords / 2u, 1u);
				include_vector(inst.src1, width);
				include_vector(inst.src2, width);
				break;
			}
			default: break;
		}
	}
	for (uint32_t index = 0; index + 1u < inst.image_address_components &&
	                         index < Decoder::MaxImageNsaAddressComponents;
	     index++) {
		vector_limit =
		    std::min(IR::NumVectorRegs, std::max(vector_limit, inst.image_nsa_addr[index] + 1u));
	}
}

void ValidateTranslateOptions(const TranslateOptions& options) {
	if (options.wave_size != 32u && options.wave_size != 64u) {
		EXIT("shader translation requires wave32 or wave64, got %u", options.wave_size);
	}
	if (options.embedded_fetch != nullptr && options.stage != ShaderType::Vertex &&
	    options.stage != ShaderType::Local) {
		EXIT("embedded fetch requires a vertex or local shader");
	}
	switch (options.stage) {
		case ShaderType::Vertex:
		case ShaderType::Local:
		case ShaderType::TessellationControl:
		case ShaderType::TessellationEvaluation:
		case ShaderType::Mesh:
			if (options.input_info.vertex == nullptr) {
				EXIT("vertex shader translation has no vertex input metadata");
			}
			return;
		case ShaderType::Pixel:
			if (options.input_info.pixel == nullptr) {
				EXIT("pixel shader translation has no pixel input metadata");
			}
			return;
		case ShaderType::Compute:
			if (options.input_info.compute == nullptr) {
				EXIT("compute shader translation has no compute input metadata");
			}
			return;
		default:
			EXIT("shader translation has unsupported stage %u",
			     static_cast<uint32_t>(options.stage));
	}
}

} // namespace

IR::Program TranslateProgram(const Decoder::Program& decoded, const CFG::Graph& cfg,
                             const TranslateOptions& options) {
	ValidateTranslateOptions(options);
	if (cfg.blocks.empty()) {
		EXIT("cannot translate an empty CFG");
	}

	IR::Program result;
	result.stage               = options.stage;
	result.wave_size           = options.wave_size;
	result.shader_hash         = options.shader_hash;
	result.user_data_base      = options.user_data_base;
	result.user_data_count     = options.user_data_count;
	switch (options.stage) {
		case ShaderType::Vertex:
		case ShaderType::Local:
		case ShaderType::TessellationControl:
		case ShaderType::TessellationEvaluation:
			result.scratch_dwords = options.input_info.vertex->scratch_size_dwords;
			break;
		case ShaderType::Mesh:
			result.scratch_dwords = options.input_info.vertex->mesh.scratch_size_dwords;
			break;
		case ShaderType::Pixel:
			result.scratch_dwords = options.input_info.pixel->scratch_size_dwords;
			break;
		case ShaderType::Compute:
			result.scratch_dwords = options.input_info.compute->scratch_size_dwords;
			break;
		default: break; // ValidateTranslateOptions rejects unsupported stages.
	}
	result.dispatcher_fallback = cfg.irreducible || cfg.unsupported;
	result.cfg_failure_kind    = cfg.failure_kind;
	result.fallback_reason     = cfg.unsupported_reason;
	if (options.embedded_fetch != nullptr) {
		result.info.vertex_offset_sgpr   = options.embedded_fetch->vertex_offset_sgpr;
		result.info.instance_offset_sgpr = options.embedded_fetch->instance_offset_sgpr;
	}

	uint32_t vector_limit = 1u;
	for (const auto& cfg_block: cfg.blocks) {
		for (uint32_t index = cfg_block.inst_begin; index < cfg_block.inst_end; index++) {
			if (index >= decoded.instructions.size()) {
				EXIT("CFG block %u references instruction %u outside decoded program of size %zu",
				     cfg_block.id, index, decoded.instructions.size());
			}
			const auto& instruction = decoded.instructions[index];
			if (IsCodeTableLoad(cfg, instruction.pc)) {
				continue;
			}
			IncludeInstructionVectorRegisters(instruction, vector_limit);
		}
	}

	std::optional<HalfRatePlan> half_rate;
	if (options.stage == ShaderType::Compute && options.input_info.compute->half_rate_tiles != 0u) {
		std::string reason;
		const auto  variant = options.input_info.compute->half_rate_tiles;
		const bool  capture = HalfRateTiles::CheckEnabled() && HalfRateTiles::CheckAddress() != 0u;
		half_rate = MakeHalfRatePlan(decoded, variant, options.input_info.compute->lds_size_dwords,
		                             options.input_info.compute->rt_fill_live, capture, &reason);
		LOGF("half-rate tiles: hash=0x%016" PRIx64 " variant=%u fill=%u capture=%d %s%s\n", options.shader_hash,
		     static_cast<unsigned>(variant), static_cast<unsigned>(options.input_info.compute->rt_fill_live),
		     capture ? 1 : 0, half_rate.has_value() ? "applied" : "not applied: ",
		     reason.c_str());
		if (half_rate.has_value() && !half_rate->half && !half_rate->capture) {
			half_rate.reset();
		}
	}
	// Half-rate tiles: the CFG blocks holding the culling replays are split so that passes 1..3 can
	// be skipped (HalfRatePlan::splits). Not with the dispatcher fallback (no structured merges).
	std::array<uint32_t, 2> split_ids {UINT32_MAX, UINT32_MAX};
	if (half_rate.has_value() && half_rate->half) {
		bool ok = !result.dispatcher_fallback;
		for (uint32_t i = 0; i < half_rate->split_count && ok; i++) {
			for (const auto& cfg_block: cfg.blocks) {
				for (uint32_t index = cfg_block.inst_begin; index < cfg_block.inst_end; index++) {
					if (decoded.instructions[index].pc == half_rate->splits[i].pc) split_ids[i] = cfg_block.id;
				}
			}
			ok = split_ids[i] != UINT32_MAX && (i == 0 || split_ids[i] != split_ids[0]);
		}
		if (!ok) {
			LOGF("half-rate tiles: hash=0x%016" PRIx64 " not applied: culling blocks not found, shared, or no structured CFG\n",
			     options.shader_hash);
			half_rate.reset();
			split_ids = {UINT32_MAX, UINT32_MAX};
		}
	}
	// rt_half=2: the re-trace loop needs the lighting body (everything reachable from the CFG block
	// holding kPcListBarrier, up to the s_endpgm block) to be a single-entry region in program order
	// whose only exit is the s_endpgm block, with plain branch terminators.
	uint32_t loop_pre_id = UINT32_MAX;
	uint32_t loop_end_id = UINT32_MAX;
	if (half_rate.has_value() && half_rate->adaptive) {
		std::unordered_map<uint32_t, size_t> order;
		for (size_t i = 0; i < cfg.blocks.size(); i++) {
			order.emplace(cfg.blocks[i].id, i);
			for (uint32_t index = cfg.blocks[i].inst_begin; index < cfg.blocks[i].inst_end; index++) {
				const auto pc = decoded.instructions[index].pc;
				if (pc == HalfRateTiles::kPcListBarrier) loop_pre_id = cfg.blocks[i].id;
				if (pc == HalfRateTiles::kPcEnd) loop_end_id = cfg.blocks[i].id;
			}
		}
		std::string why;
		if (loop_pre_id == UINT32_MAX || loop_end_id == UINT32_MAX || loop_pre_id == loop_end_id ||
		    loop_pre_id == split_ids[0]) {
			why = "loop blocks not found or shared";
		} else {
			const auto& pre = cfg.blocks[order.at(loop_pre_id)];
			const auto  lo  = order.at(loop_pre_id);
			const auto  hi  = order.at(loop_end_id);
			std::vector<uint32_t>        stack(pre.successors.begin(), pre.successors.end());
			std::unordered_set<uint32_t> seen;
			bool                         reaches_end = false;
			while (!stack.empty() && why.empty()) {
				const auto id = stack.back();
				stack.pop_back();
				if (id == loop_end_id) { reaches_end = true; continue; }
				if (id == loop_pre_id) { why = "body branches back to the loop entry"; break; }
				if (!seen.insert(id).second) continue;
				const auto at = order.find(id);
				if (at == order.end() || at->second <= lo || at->second >= hi) { why = "body block outside the program-order range"; break; }
				const auto& b = cfg.blocks[at->second];
				if (b.terminator.kind != CFG::TerminatorKind::Branch &&
				    b.terminator.kind != CFG::TerminatorKind::ConditionalBranch) { why = "body block with a non-branch terminator"; break; }
				stack.insert(stack.end(), b.successors.begin(), b.successors.end());
			}
			if (why.empty() && !reaches_end) why = "body never reaches s_endpgm";
		}
		if (!why.empty()) {
			LOGF("half-rate tiles: hash=0x%016" PRIx64 " adaptive re-trace not applied (%s); plain half-rate\n",
			     options.shader_hash, why.c_str());
			half_rate->adaptive = false;
			loop_pre_id = loop_end_id = UINT32_MAX;
		}
	}
	result.block_storage.reserve(cfg.blocks.size() + 20u);
	result.blocks.reserve(cfg.blocks.size() + 20u);
	const auto max_id = std::ranges::max_element(cfg.blocks, {}, [](const CFG::BasicBlock& block) {
		                    return block.id;
	                    })->id;
	if (max_id == UINT32_MAX) {
		EXIT("cannot allocate a typed entry block id");
	}
	result.block_storage.push_back(std::make_unique<IR::Block>());
	result.blocks.push_back(result.block_storage.back().get());
	auto& entry    = *result.blocks.front();
	entry.id       = max_id + 1u;
	entry.start_pc = entry.end_pc = cfg.blocks.front().start_pc;
	entry.terminator.kind         = CFG::TerminatorKind::Branch;

	std::unordered_map<uint32_t, IR::Block*> blocks_by_id;
	blocks_by_id.reserve(cfg.blocks.size());
	for (const auto& source: cfg.blocks) {
		auto& block = *result.block_storage.emplace_back(std::make_unique<IR::Block>());
		if (!blocks_by_id.emplace(source.id, &block).second) {
			EXIT("CFG contains duplicate block id %u", source.id);
		}
		result.blocks.push_back(&block);
		block.id       = source.id;
		block.start_pc = source.start_pc;
		block.end_pc   = source.end_pc;
	}
	std::array<IR::Block*, 2> split_tails {};
	uint32_t                  next_id = max_id + 2u;
	for (uint32_t i = 0; i < split_ids.size(); i++) {
		if (split_ids[i] == UINT32_MAX) {
			continue;
		}
		auto&       plan_split = half_rate->splits[i];
		auto* const split      = blocks_by_id.at(split_ids[i]);
		// blocks and block_storage stay parallel (ValidateProgram): insert into both after the split.
		auto position = static_cast<size_t>(std::ranges::find(result.blocks, split) - result.blocks.begin()) + 1u;
		for (uint32_t k = 0; k < 6u; k++, position++) {
			auto  owned    = std::make_unique<IR::Block>();
			auto& extra    = *owned;
			extra.id       = next_id++;
			extra.start_pc = plan_split.pc;
			extra.end_pc   = split->end_pc;
			result.block_storage.insert(result.block_storage.begin() + static_cast<std::ptrdiff_t>(position), std::move(owned));
			result.blocks.insert(result.blocks.begin() + static_cast<std::ptrdiff_t>(position), &extra);
			(k % 2u == 0u ? plan_split.pass : plan_split.tail)[k / 2u] = &extra;
		}
		split->end_pc  = plan_split.pc;
		split_tails[i] = plan_split.tail[2];
		// split -> pass1 | tail1, pass_k -> tail_k, tail_k -> pass_k+1 | tail_k+1 (selection merges).
		IR::Block* from = split;
		for (uint32_t k = 0; k < 3u; k++) {
			auto* pass = plan_split.pass[k];
			auto* tail = plan_split.tail[k];
			from->terminator.kind        = CFG::TerminatorKind::ConditionalBranch;
			from->terminator.true_block  = pass;
			from->terminator.false_block = tail;
			from->terminator.merge_block = tail;
			from->AddBranch(pass);
			from->AddBranch(tail);
			pass->terminator.kind       = CFG::TerminatorKind::Branch;
			pass->terminator.true_block = tail;
			pass->AddBranch(tail);
			from = tail;
		}
	}
	const auto insert_block = [&](size_t position, uint32_t pc) {
		auto  owned    = std::make_unique<IR::Block>();
		auto* block    = owned.get();
		block->id       = next_id++;
		block->start_pc = block->end_pc = pc;
		result.block_storage.insert(result.block_storage.begin() + static_cast<std::ptrdiff_t>(position), std::move(owned));
		result.blocks.insert(result.blocks.begin() + static_cast<std::ptrdiff_t>(position), block);
		return block;
	};
	const auto index_of = [&](const IR::Block* block) {
		return static_cast<size_t>(std::ranges::find(result.blocks, block) - result.blocks.begin());
	};
	if (loop_pre_id != UINT32_MAX) {
		std::unordered_set<uint32_t> variables;
		for (const auto& block: cfg.blocks) {
			for (const auto& assignment: block.assignments) variables.insert(assignment.variable);
		}
		for (const auto& expression: cfg.expressions) {
			if (expression.op == CFG::ConditionExpression::Op::Variable) variables.insert(expression.lhs);
		}
		half_rate->goto_variables.assign(variables.begin(), variables.end());
		std::ranges::sort(half_rate->goto_variables);
		auto& loop = half_rate->loop;
		auto* pre  = blocks_by_id.at(loop_pre_id);
		loop.end   = blocks_by_id.at(loop_end_id);
		loop.header     = insert_block(index_of(pre) + 1u, HalfRateTiles::kPcListBarrier);
		loop.body_entry = insert_block(index_of(loop.header) + 1u, HalfRateTiles::kPcListBarrier);
		loop.body_entry->end_pc = pre->end_pc;
		pre->end_pc             = HalfRateTiles::kPcListBarrier;
		auto at = index_of(loop.end);
		for (auto** slot: {&loop.merge, &loop.fill, &loop.fill_merge, &loop.latch, &loop.exit}) {
			*slot = insert_block(at++, HalfRateTiles::kPcEnd);
		}
	}
	const auto terminal_block = [&](uint32_t id) -> IR::Block* {
		for (uint32_t i = 0; i < split_ids.size(); i++) {
			if (id == split_ids[i]) return split_tails[i];
		}
		if (id == loop_pre_id) return half_rate->loop.body_entry;
		return blocks_by_id.at(id);
	};
	const auto target_block = [&](uint32_t id) -> IR::Block* {
		return id == UINT32_MAX ? nullptr : blocks_by_id.at(id);
	};
	entry.terminator.true_block = target_block(cfg.blocks.front().id);
	for (const auto& source: cfg.blocks) {
		auto&       block               = *terminal_block(source.id);
		const auto& term                = source.terminator;
		block.terminator.kind           = term.kind;
		block.terminator.true_block     = target_block(term.true_block);
		block.terminator.false_block    = target_block(term.false_block);
		block.terminator.merge_block    = target_block(term.merge_block);
		block.terminator.continue_block = target_block(term.continue_block);
		block.terminator.loop_header    = term.loop_header;
		block.terminator.indexed        = term.indirect_selector_code != UINT32_MAX;
		const auto& values =
		    block.terminator.indexed ? term.indirect_selector_values : term.indirect_target_pcs;
		const auto& targets =
		    block.terminator.indexed ? term.indirect_selector_targets : term.indirect_targets;
		if (values.size() != targets.size()) {
			EXIT("CFG block %u has inconsistent indirect targets", source.id);
		}
		block.terminator.cases.reserve(values.size());
		for (size_t index = 0; index < values.size(); ++index) {
			block.terminator.cases.push_back({values[index], target_block(targets[index])});
		}
		for (const auto successor: source.successors) {
			const auto target = blocks_by_id.find(successor);
			if (target == blocks_by_id.end()) {
				EXIT("CFG block %u has unknown successor %u", source.id, successor);
			}
			block.AddBranch(target->second);
		}
	}
	if (loop_pre_id != UINT32_MAX) {
		auto& loop = half_rate->loop;
		auto* pre  = blocks_by_id.at(loop_pre_id);
		// Body: reachable from the body entry without passing the s_endpgm block.
		std::vector<IR::Block*>        stack {loop.body_entry};
		std::unordered_set<IR::Block*> body;
		while (!stack.empty()) {
			auto* block = stack.back();
			stack.pop_back();
			if (block == loop.end || !body.insert(block).second) continue;
			for (auto* next: block->ImmSuccessors()) stack.push_back(next);
		}
		for (auto* block: body) {
			auto& term = block->terminator;
			if (std::ranges::find(block->ImmSuccessors(), loop.end) != block->ImmSuccessors().end()) {
				block->ReplaceSuccessor(loop.end, loop.merge);
			}
			for (auto** field: {&term.true_block, &term.false_block, &term.merge_block}) {
				if (*field == loop.end) *field = loop.merge;
			}
		}
		pre->terminator      = {};
		pre->terminator.kind = CFG::TerminatorKind::Branch;
		pre->terminator.true_block = loop.header;
		pre->AddBranch(loop.header);
		auto& header = loop.header->terminator;
		header.kind           = CFG::TerminatorKind::Branch;
		header.true_block     = loop.body_entry;
		header.loop_header    = true;
		header.merge_block    = loop.exit;
		header.continue_block = loop.latch;
		loop.header->AddBranch(loop.body_entry);
		auto& merge = loop.merge->terminator;
		merge.kind        = CFG::TerminatorKind::ConditionalBranch;
		merge.true_block  = loop.fill;
		merge.false_block = loop.fill_merge;
		merge.merge_block = loop.fill_merge;
		loop.merge->AddBranch(loop.fill);
		loop.merge->AddBranch(loop.fill_merge);
		loop.fill->terminator.kind       = CFG::TerminatorKind::Branch;
		loop.fill->terminator.true_block = loop.fill_merge;
		loop.fill->AddBranch(loop.fill_merge);
		loop.fill_merge->terminator.kind       = CFG::TerminatorKind::Branch;
		loop.fill_merge->terminator.true_block = loop.latch;
		loop.fill_merge->AddBranch(loop.latch);
		auto& latch = loop.latch->terminator;
		latch.kind        = CFG::TerminatorKind::ConditionalBranch;
		latch.true_block  = loop.header;
		latch.false_block = loop.exit;
		loop.latch->AddBranch(loop.header);
		loop.latch->AddBranch(loop.exit);
		loop.exit->terminator.kind       = CFG::TerminatorKind::Branch;
		loop.exit->terminator.true_block = loop.end;
		loop.exit->AddBranch(loop.end);
		result.half_rate_loop = true;
		LOGF("half-rate tiles: hash=0x%016" PRIx64 " adaptive re-trace loop around %zu body blocks\n",
		     options.shader_hash, body.size());
	}
	{
		entry.AddBranch(entry.terminator.true_block);
		IR::IREmitter entry_ir(&entry);
		const auto    builtin = [&](IR::StageInputKind kind, uint32_t component = 0u) {
			return IR::U32(
			    entry_ir.Emit(IR::ValueOpcode::GetBuiltin,
			                  {IR::Value(static_cast<uint32_t>(kind)), IR::Value(component)}));
		};
		for (uint32_t index = 0; index < options.user_data_count; index++) {
			const auto reg = static_cast<IR::ScalarReg>(options.user_data_base + index);
			if (IR::RegIndex(reg) >= IR::NumScalarRegs) {
				break;
			}
			const auto value = entry_ir.GetUserData(reg);
			entry_ir.SetScalarReg(reg, value);
			entry_ir.SetScalarMaskTag(reg, IR::U1(IR::Value(false)));
		}
		auto                 initial_exec  = IR::U1(IR::Value(true));
		uint32_t             total_threads = 0;
		const auto*          workgroup = ShaderWorkgroupInput(options.stage, options.input_info);
		if (workgroup != nullptr) {
			total_threads = std::max(workgroup->threads_num[0], 1u) *
			                std::max(workgroup->threads_num[1], 1u) *
			                std::max(workgroup->threads_num[2], 1u);
			if (options.wave_size == 64u && workgroup->host_subgroup_size == 32u &&
			    total_threads % 64u != 0u) {
				initial_exec = entry_ir.ULessThan(builtin(IR::StageInputKind::LocalInvocationIndex),
				                                  IR::U32(IR::Value(total_threads)));
			}
		}
		if (options.stage == ShaderType::Compute &&
		    options.input_info.compute->dispatch_thread_dimensions) {
			for (uint32_t axis = 0; axis < 3u; axis++) {
				const auto extent = IR::U32(entry_ir.Emit(
				    IR::ValueOpcode::GetDispatchThreadExtent, {IR::Value(axis)}));
				initial_exec = entry_ir.LogicalAnd(
				    initial_exec,
				    entry_ir.ULessThan(builtin(IR::StageInputKind::GlobalInvocationId, axis), extent));
			}
		}
		entry_ir.SetExec(initial_exec);
		const auto initial_mask = entry_ir.Emit(IR::ValueOpcode::Ballot, {initial_exec});
		const auto initial_lo = entry_ir.CompositeExtract(initial_mask, 0);
		const auto initial_hi = options.wave_size == 64u ? entry_ir.CompositeExtract(initial_mask, 1)
		                                               : IR::U32(IR::Value(0u));
		entry_ir.SetExecLo(initial_lo);
		entry_ir.SetExecHi(initial_hi);
		if (options.stage == ShaderType::Compute) {
			const auto* cs = options.input_info.compute;
			const auto  thread_ids =
			    cs->thread_ids_num > 0 ? std::min<uint32_t>(cs->thread_ids_num, 3u) : 0u;
			for (uint32_t index = 0; index < thread_ids; index++) {
				entry_ir.SetVectorReg(static_cast<IR::VectorReg>(index),
				                      builtin(IR::StageInputKind::LocalInvocationId, index));
			}
			uint32_t reg_offset = 0;
			for (uint32_t index = 0; index < 3u; index++) {
				if (cs->group_id[index]) {
					entry_ir.SetScalarReg(
					    static_cast<IR::ScalarReg>(cs->workgroup_register + reg_offset++),
					    builtin(IR::StageInputKind::WorkgroupId, index));
				}
			}
			if (cs->tg_size_en) {
				const auto wave_size     = cs->wave_size != 0u ? cs->wave_size : 64u;
				const auto waves = std::min((total_threads + wave_size - 1u) / wave_size, 0x3fu);
				const auto local_index = builtin(IR::StageInputKind::LocalInvocationIndex);
				const auto wave_id     = IR::U32(
				    entry_ir.Emit(IR::ValueOpcode::UDiv32, {local_index, IR::Value(wave_size)}));
				const auto wave_bits = entry_ir.ShiftLeftLogical(wave_id, IR::U32(IR::Value(20u)));
				const auto first_bit =
				    entry_ir.Select(entry_ir.IEqual(wave_id, IR::U32(IR::Value(0u))),
				                    IR::U32(IR::Value(0x80000000u)), IR::U32(IR::Value(0u)));
				entry_ir.SetScalarReg(
				    static_cast<IR::ScalarReg>(cs->workgroup_register + reg_offset),
				    entry_ir.BitwiseOr(entry_ir.BitwiseOr(wave_bits, IR::U32(IR::Value(waves))),
				                       first_bit));
			}
		} else if (options.stage == ShaderType::Mesh) {
			const auto& mesh = options.input_info.vertex->mesh;
			EXIT_NOT_IMPLEMENTED(mesh.primitives_per_group == 0u || mesh.vertices_per_group > 0x1ffu ||
			                     mesh.primitives_per_group > 0x1ffu ||
			                     total_threads > 15u * options.wave_size);
			const auto u32  = [](uint32_t value) { return IR::U32(IR::Value(value)); };
			const auto draw = [&](uint32_t index) {
				return IR::U32(
				    entry_ir.Emit(IR::ValueOpcode::MeshDrawParameter, {IR::Value(index)}));
			};
			// --gpu-indirect: the record supplies the bases the CPU path writes to user SGPRs.
			if (const auto& indirect = options.input_info.vertex->indirect; indirect.enabled) {
				if (indirect.vertex_sgpr >= 0) {
					entry_ir.SetScalarReg(static_cast<IR::ScalarReg>(indirect.vertex_sgpr),
					                      draw(IR::PushData::MeshIndirectBaseVertexDword));
				}
				if (indirect.instance_sgpr >= 0) {
					entry_ir.SetScalarReg(static_cast<IR::ScalarReg>(indirect.instance_sgpr),
					                      draw(IR::PushData::MeshIndirectBaseInstanceDword));
				}
			}
			const auto minimum = [&](IR::U32 lhs, IR::U32 rhs) {
				return IR::U32(entry_ir.Emit(IR::ValueOpcode::UMin32, {lhs, rhs}));
			};
			const auto subtract_saturate = [&](IR::U32 lhs, IR::U32 rhs) {
				return entry_ir.ISub(lhs, minimum(lhs, rhs));
			};
			const auto local = builtin(IR::StageInputKind::LocalInvocationIndex);
			const auto group = builtin(IR::StageInputKind::WorkgroupId, 0);
			const auto primitive_chunk = mesh.fast_launch ? group :
			    entry_ir.IMul(group, u32(mesh.primitives_per_group));
			const auto step  = u32(mesh.InputPrimitiveStep());
			const auto size  = u32(mesh.InputPrimitiveSize());
			const auto chunk = mesh.fast_launch ? group : entry_ir.IMul(primitive_chunk, step);
			const auto vertices = mesh.fast_launch ? u32(mesh.vertices_per_group) :
			    minimum(subtract_saturate(draw(0), chunk), u32(mesh.vertices_per_group));
			const auto primitives = entry_ir.Select(
			    entry_ir.ULessThan(vertices, size), u32(0),
			    entry_ir.IAdd(IR::U32(entry_ir.Emit(IR::ValueOpcode::UDiv32,
			                                       {subtract_saturate(vertices, size), step})),
			                  u32(1)));
			const auto wave = entry_ir.ShiftRightLogical(local, u32(options.wave_size == 32u ? 5u : 6u));
			const auto wave_base = entry_ir.BitwiseAnd(local, u32(~(options.wave_size - 1u)));
			const auto vertex_count =
			    minimum(subtract_saturate(vertices, wave_base), u32(options.wave_size));
			const auto primitive_count =
			    minimum(subtract_saturate(primitives, wave_base), u32(options.wave_size));
			const auto wave_info = entry_ir.BitwiseOr(entry_ir.ShiftLeftLogical(wave, u32(24)),
			                                          u32(((total_threads + options.wave_size - 1u) /
			                                               options.wave_size) << 28u));
			entry_ir.SetScalarReg(
			    static_cast<IR::ScalarReg>(2),
			    entry_ir.BitwiseOr(entry_ir.ShiftLeftLogical(vertices, u32(12)),
			                       entry_ir.ShiftLeftLogical(primitives, u32(22))));
			entry_ir.SetScalarReg(
			    static_cast<IR::ScalarReg>(3),
			    entry_ir.BitwiseOr(wave_info, entry_ir.BitwiseOr(entry_ir.ShiftLeftLogical(
			                                                         primitive_count, u32(8)),
			                                                     vertex_count)));
			if (mesh.fast_launch) {
				// Fast launch broadcasts the subgroup's base vertex and instance to every lane.
				entry_ir.SetVectorReg(static_cast<IR::VectorReg>(5), entry_ir.IAdd(draw(1), group));
				entry_ir.SetVectorReg(
				    static_cast<IR::VectorReg>(6),
				    entry_ir.IAdd(draw(2), builtin(IR::StageInputKind::WorkgroupId, 1)));
			} else {
				// GS adjacency addresses local ES records in LDS. Fans retain the draw's
				// center in every subgroup; strip winding follows the global primitive.
				const auto vertex = entry_ir.IMul(local, step);
				auto       first  = vertex;
				auto       second = u32(0);
				auto       third  = u32(0);
				if (mesh.InputPrimitiveSize() >= 2u) {
					second = entry_ir.IAdd(vertex, u32(1));
				}
				if (mesh.InputPrimitiveSize() == 3u) {
					third = entry_ir.IAdd(vertex, u32(2));
				}
				auto input_vertex = entry_ir.IAdd(chunk, local);
				if (mesh.input_primitive == static_cast<uint32_t>(Prospero::PrimitiveType::kTriFan)) {
					first = u32(0);
					input_vertex = entry_ir.Select(entry_ir.IEqual(local, u32(0)), u32(0), input_vertex);
				} else if (mesh.input_primitive == static_cast<uint32_t>(Prospero::PrimitiveType::kTriStrip)) {
					const auto parity = entry_ir.BitwiseAnd(entry_ir.IAdd(primitive_chunk, local), u32(1));
					first = entry_ir.IAdd(first, parity);
					second = entry_ir.ISub(second, parity);
				}
				entry_ir.SetVectorReg(static_cast<IR::VectorReg>(0),
				                      entry_ir.BitwiseOr(entry_ir.ShiftLeftLogical(first, u32(2)),
				                                         entry_ir.ShiftLeftLogical(second, u32(18))));
				entry_ir.SetVectorReg(static_cast<IR::VectorReg>(1),
				                      entry_ir.ShiftLeftLogical(third, u32(2)));
				const auto index_bytes  = draw(3);
				const auto indexed      = entry_ir.INotEqual(index_bytes, u32(0));
				const auto index_low    = draw(4);
				const auto byte_offset  = entry_ir.IAdd(entry_ir.BitwiseAnd(index_low, u32(3)),
				                                           entry_ir.IMul(input_vertex, index_bytes));
				const auto index_resource = entry_ir.Emit(
				    IR::ValueOpcode::GetAddressResource,
				    {entry_ir.BitwiseAnd(index_low, u32(~3u)), draw(5)});
				const auto memory_index = static_cast<uint32_t>(result.memory_info.size());
				result.memory_info.push_back({.kind = IR::ResourceKind::Global});
				const auto packed_index = entry_ir.Emit(
				    IR::ValueOpcode::LoadAddressU32,
				    {index_resource, entry_ir.BitwiseAnd(byte_offset, u32(~3u)), u32(0),
				     entry_ir.LogicalAnd(indexed, entry_ir.ULessThan(local, vertices))},
				    IR::MemoryFlags {.index = memory_index});
				const auto index = IR::U32(entry_ir.Emit(
				    IR::ValueOpcode::BitFieldUExtract,
				    {packed_index, entry_ir.IMul(entry_ir.BitwiseAnd(byte_offset, u32(3)), u32(8)),
				     entry_ir.IMul(index_bytes, u32(8))}));
				entry_ir.SetVectorReg(static_cast<IR::VectorReg>(5),
				                      entry_ir.IAdd(draw(1), entry_ir.Select(indexed, index, input_vertex)));
				entry_ir.SetVectorReg(
				    static_cast<IR::VectorReg>(8),
				    entry_ir.IAdd(draw(2), builtin(IR::StageInputKind::WorkgroupId, 1)));
			}
		} else if (options.stage == ShaderType::Local) {
			entry_ir.SetScalarReg(static_cast<IR::ScalarReg>(3), IR::U32(IR::Value(64u)));
			entry_ir.SetVectorReg(static_cast<IR::VectorReg>(2),
			                      builtin(IR::StageInputKind::VertexIndex));
			entry_ir.SetVectorReg(static_cast<IR::VectorReg>(3), IR::U32(IR::Value(0u)));
			entry_ir.SetVectorReg(static_cast<IR::VectorReg>(5),
			                      builtin(IR::StageInputKind::InstanceIndex));
		} else if (options.stage == ShaderType::TessellationControl) {
			const auto& tess = options.input_info.vertex->tess;
			entry_ir.SetScalarReg(
			    static_cast<IR::ScalarReg>(2),
			    IR::U32(entry_ir.Emit(IR::ValueOpcode::TessellationBase, {IR::Value(0u)})));
			entry_ir.SetScalarReg(
			    static_cast<IR::ScalarReg>(4),
			    IR::U32(entry_ir.Emit(IR::ValueOpcode::TessellationBase, {IR::Value(1u)})));
			entry_ir.SetScalarReg(static_cast<IR::ScalarReg>(3),
			                      IR::U32(IR::Value(0x81010000u | tess.input_control_points |
			                                        (tess.output_control_points << 8u))));
			entry_ir.SetVectorReg(static_cast<IR::VectorReg>(0),
			                      builtin(IR::StageInputKind::PrimitiveId));
			entry_ir.SetVectorReg(
			    static_cast<IR::VectorReg>(1),
			    entry_ir.ShiftLeftLogical(builtin(IR::StageInputKind::InvocationId),
			                              IR::U32(IR::Value(8u))));
		} else if (options.stage == ShaderType::TessellationEvaluation) {
			entry_ir.SetScalarReg(static_cast<IR::ScalarReg>(3), IR::U32(IR::Value(64u)));
			entry_ir.SetScalarReg(
			    static_cast<IR::ScalarReg>(4),
			    IR::U32(entry_ir.Emit(IR::ValueOpcode::TessellationBase, {IR::Value(0u)})));
			entry_ir.SetVectorReg(static_cast<IR::VectorReg>(5),
			                      builtin(IR::StageInputKind::TessCoord, 0));
			entry_ir.SetVectorReg(static_cast<IR::VectorReg>(6),
			                      builtin(IR::StageInputKind::TessCoord, 1));
			entry_ir.SetVectorReg(static_cast<IR::VectorReg>(7), IR::U32(IR::Value(0u)));
			entry_ir.SetVectorReg(static_cast<IR::VectorReg>(8),
			                      builtin(IR::StageInputKind::PrimitiveId));
		} else if (options.stage == ShaderType::Pixel) {
			const auto* ps = options.input_info.pixel;
			const auto barycentric_pair = [&](uint32_t reg, IR::StageInputKind kind) {
				if (reg != UINT32_MAX) {
					entry_ir.SetVectorReg(static_cast<IR::VectorReg>(reg), builtin(kind, 0));
					entry_ir.SetVectorReg(static_cast<IR::VectorReg>(reg + 1u), builtin(kind, 1));
				}
			};
			barycentric_pair(ps->ps_perspective_center_vgpr, IR::StageInputKind::BaryCoordSmooth);
			barycentric_pair(ps->ps_perspective_sample_vgpr,
			                 IR::StageInputKind::BaryCoordSmoothSample);
			barycentric_pair(ps->ps_perspective_centroid_vgpr,
			                 IR::StageInputKind::BaryCoordSmoothCentroid);
			uint32_t reg = ps->ps_system_input_base;
			if (ps->ps_pos_x) {
				entry_ir.SetVectorReg(static_cast<IR::VectorReg>(reg++),
				                      builtin(IR::StageInputKind::FragCoord, 0));
			}
			if (ps->ps_pos_y) {
				entry_ir.SetVectorReg(static_cast<IR::VectorReg>(reg++),
				                      builtin(IR::StageInputKind::FragCoord, 1));
			}
			if (ps->ps_pos_z) {
				entry_ir.SetVectorReg(static_cast<IR::VectorReg>(reg++),
				                      builtin(IR::StageInputKind::FragCoord, 2));
			}
			if (ps->ps_pos_w) {
				const auto reciprocal_w = entry_ir.BitCastF32(builtin(IR::StageInputKind::FragCoord, 3));
				const auto w = IR::F32(entry_ir.Emit(IR::ValueOpcode::FPRecip32, {reciprocal_w}));
				entry_ir.SetVectorReg(static_cast<IR::VectorReg>(reg++),
				                      entry_ir.BitCastU32(w));
			}
			if (ps->ps_front_face) {
				entry_ir.SetVectorReg(static_cast<IR::VectorReg>(reg++),
				                      builtin(IR::StageInputKind::FrontFacing));
			}
			if (ps->ps_ancillary) {
				entry_ir.SetVectorReg(static_cast<IR::VectorReg>(reg),
				                      builtin(IR::StageInputKind::PackedAncillary));
			}
		} else if (options.stage == ShaderType::Vertex) {
			// Vulkan owns primitive assembly; each vertex subgroup is one NGG wave.
			// ESVertCount describes input vertices, independently of lane ordinals.
			auto vertex_count = IR::U32(entry_ir.Emit(IR::ValueOpcode::BitCount32, {initial_lo}));
			if (options.wave_size == 64u) {
				vertex_count = entry_ir.IAdd(vertex_count, IR::U32(entry_ir.Emit(
				    IR::ValueOpcode::BitCount32, {initial_hi})));
			}
			entry_ir.SetScalarReg(static_cast<IR::ScalarReg>(2),
			                      IR::U32(IR::Value(options.wave_size << 12u)));
			entry_ir.SetScalarReg(static_cast<IR::ScalarReg>(NggVertexCountSgpr),
			                      entry_ir.BitwiseOr(vertex_count, IR::U32(IR::Value(1u << 28u))));
			auto vertex_id   = builtin(IR::StageInputKind::VertexIndex);
			auto instance_id = builtin(IR::StageInputKind::InstanceIndex);
			// --gpu-indirect: the ID VGPRs exclude the draw's bases, which the packet's user
			// SGPRs carry (see ShaderIndirectDrawInfo).
			if (const auto& indirect = options.input_info.vertex->indirect; indirect.enabled) {
				const auto base_vertex   = builtin(IR::StageInputKind::BaseVertex);
				const auto base_instance = builtin(IR::StageInputKind::BaseInstance);
				vertex_id   = entry_ir.ISub(vertex_id, base_vertex);
				instance_id = entry_ir.ISub(instance_id, base_instance);
				if (indirect.vertex_sgpr >= 0) {
					entry_ir.SetScalarReg(static_cast<IR::ScalarReg>(indirect.vertex_sgpr),
					                      base_vertex);
				}
				if (indirect.instance_sgpr >= 0) {
					entry_ir.SetScalarReg(static_cast<IR::ScalarReg>(indirect.instance_sgpr),
					                      base_instance);
				}
			}
			entry_ir.SetVectorReg(static_cast<IR::VectorReg>(5), vertex_id);
			entry_ir.SetVectorReg(static_cast<IR::VectorReg>(8), instance_id);
		}
	}
	const bool flush_f32_inputs = options.stage == ShaderType::Compute &&
	                              (options.input_info.compute->float_mode & 0x10u) == 0;
	const auto live_exec_pc = options.live_vertex_exec && options.stage == ShaderType::Vertex
	                              ? FindLiveVertexExecPc(decoded, cfg, options.wave_size)
	                              : std::nullopt;
	result.info.live_vertex_exec = live_exec_pc.has_value();
	result.pixel_live_election =
	    options.stage == ShaderType::Pixel && options.pixel_live_election;
	for (const auto& cfg_block: cfg.blocks) {
		auto*      block = blocks_by_id.at(cfg_block.id);
		Translator translator(result, block, vector_limit, flush_f32_inputs,
		    options.stage == ShaderType::Pixel ? options.input_info.pixel : nullptr);
		translator.SetHalfRatePlan(half_rate.has_value() ? &*half_rate : nullptr);
		for (uint32_t index = cfg_block.inst_begin; index < cfg_block.inst_end; index++) {
			const auto& instruction = decoded.instructions[index];
			if (IsCodeTableLoad(cfg, instruction.pc)) {
				continue;
			}
			const auto* embedded = FindEmbeddedFetchLoad(options.embedded_fetch, instruction.pc);
			if (embedded != nullptr && IsBufferDwordLoad(instruction.opcode) &&
			    instruction.data_dwords == embedded->components &&
			    instruction.dst.kind == Decoder::OperandKind::Vgpr) {
				const auto resource =
				    ResolveEmbeddedFetchResource(*options.input_info.vertex, *embedded);
				if (resource < 0 || resource >= options.input_info.vertex->resources_num) {
					EXIT("embedded vertex fetch at 0x%08x has no resource for attribute %d",
					     instruction.pc, embedded->attrib_id);
				}
				translator.TranslateEmbeddedFetch(instruction, static_cast<uint32_t>(resource),
				                                  embedded->components,
				                                  options.input_info.vertex->resources[resource]);
				continue;
			}
			translator.HalfRateBefore(instruction);
			translator.TranslateInstruction(instruction);
			translator.HalfRateAfter(instruction);
			if (live_exec_pc == instruction.pc) {
				translator.MarkExecLive();
			}
		}
		// The split culling block ends in its last tail block (the emitter is there by now).
		translator.AddBranchCondition(cfg, cfg_block, *terminal_block(cfg_block.id));
	}
	IR::ValidateProgram(result, false);
	return result;
}

} // namespace Libs::Graphics::ShaderRecompiler::Frontend
