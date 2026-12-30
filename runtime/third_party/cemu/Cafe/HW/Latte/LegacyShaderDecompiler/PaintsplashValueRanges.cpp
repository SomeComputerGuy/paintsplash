// PAINTSPLASH: which values of a pixel program are certainly finite.
//
// What the console's chip does: MUL and MULADD give 0 when one operand is 0, also for 0 times infinity
// and 0 times not-a-number. A host multiply gives not-a-number there, so the translation writes
// mul_nonIEEE(a, b) = (b == 0 ? 0 : a) * (a == 0 ? 0 : b), a multiply with two selects
// (LatteDecompilerEmitGLSL.cpp, _emitStrictMul). With two finite operands a plain a * b has the same
// value, and one select is enough when one is finite (mul_nonIEEE1).
//
// What is proven here: for every value of the program a range [lo, hi] and whether it can be
// not-a-number, followed through the whole program from its inputs. From that:
//  - srcMayBeNonFinite loses the bits of the sources that are finite. The first pass in
//    LatteDecompilerAnalyzer.cpp (_finitenessClause) has set them with what one clause shows; this pass
//    never sets a bit the first pass left clear. The emitter looks at them for strict multiplies only.
//  - srcCappedRoot marks x * (1 / sqrt(x*x + ...)), which is written as a plain multiply by the capped
//    root.
//  - exportFinite marks the colour components that need no check for infinity and not-a-number.
// Only the sign of a zero can differ: 0 * -5 is -0 in a plain multiply and +0 in mul_nonIEEE. Where an ALU
// instruction could show that (1/x, integer work on the bits) the multiplies in question stay as the first
// pass left them: keepZeroSign. Not looked at: integer texture coordinates (LD) and exported colours.
//
// What is taken for granted about the inputs, and who makes sure of it:
//  - Values from the vertex program are finite: its translation passes every value through
//    paintsplash_bounded, which keeps it within 2^32 and turns not-a-number into 0.
//  - A uniform the program reads one by one is within 2^32, and a texture of a fixed-point format
//    gives -1 to 1. Neither is known when the program is translated. Every input a result here rests on
//    is listed in checkedUniforms and fixedPointTextures, and the renderer tests the list before each
//    draw (vk_draw.cpp, inputs_hold). A draw that fails the test, or whose vertex program comes from a
//    graphics pack, is drawn with a second translation of the same program made with checkedInputs
//    off: there vertex values, uniforms and textures have no range. What holds without them (constants,
//    the pixel's position, point coordinates, compares) still does, so some multiplies are plain there too.
//
// Only pixel programs without loops and subroutines come here (LatteDecompiler_analyzeFiniteness):
// their clauses run once, in the order they are stored.
//
// An instruction with a known range has three places: resultRange (the range), inputsOfResult (the inputs
// it rests on) and zeroSignOfResult (what it does with the sign of a zero). For one with two operands,
// leaving out the last two is safe and only costs tests and selects. With three
// operands they are not: inputsOfResult takes every instruction after MULADD_IEEE for a select, whose
// source 0 only decides, and zeroSignOfResult takes all but the MULADDs for one.
#include "Cafe/HW/Latte/Core/LatteConst.h"
#include "Cafe/HW/Latte/Core/LatteShaderAssembly.h"
#include "Cafe/HW/Latte/ISA/RegDefines.h"
#include "Cafe/HW/Latte/Core/Latte.h"
#include "Cafe/HW/Latte/LegacyShaderDecompiler/LatteDecompiler.h"
#include "Cafe/HW/Latte/LegacyShaderDecompiler/LatteDecompilerInternal.h"
#include "Cafe/HW/Latte/LegacyShaderDecompiler/LatteDecompilerInstructions.h"
#include "Cafe/HW/Latte/LegacyShaderDecompiler/PaintsplashValueRanges.h"
#include "Cafe/HW/Latte/Core/LatteShader.h"
#include "Cafe/HW/Latte/ISA/LatteReg.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// The seven register words of a texture unit: true for a format whose samples are fixed-point numbers
// from -1 to 1. Bits 8 and 9 of word 4 must say "normalised" (not integer, not scaled). The 8-bit
// formats also need all four components unsigned (bits 0 to 7 of word 4): a signed one may be kept in
// a float image by the renderer (vk_formats.cpp, snorm8), which can hold larger values. No other
// format counts: float, depth, and those with 16 or more bits per component.
bool LatteDecompiler_isFixedPointTexture(const uint32* words)
{
	using enum Latte::E_HWFMT;
	if ((words[4] & 0x300) != 0)
		return false;
	switch ((Latte::E_HWFMT)(words[1] >> 26))
	{
	case HWFMT_BC1:
	case HWFMT_BC2:
	case HWFMT_BC3:
	case HWFMT_BC4:
	case HWFMT_BC5:
	case HWFMT_4_4:
	case HWFMT_5_6_5:
	case HWFMT_1_5_5_5:
	case HWFMT_4_4_4_4:
	case HWFMT_5_5_5_1:
	case HWFMT_2_10_10_10:
	case HWFMT_10_10_10_2:
		return true;
	case HWFMT_8:
	case HWFMT_8_8:
	case HWFMT_8_8_8_8:
		return (words[4] & 0xFF) == 0;
	default:
		return false;
	}
}

bool LatteDecompiler_isFiniteFloatTexture(const uint32* words)
{
	using enum Latte::E_HWFMT;
	if ((words[4] & 0x300) != 0)
		return false;
	switch ((Latte::E_HWFMT)(words[1] >> 26))
	{
	case HWFMT_10_11_11_FLOAT:
	case HWFMT_16_16_16_16_FLOAT:
	case HWFMT_16_16_FLOAT:
	case HWFMT_16_FLOAT:
		return true;
	default:
		return false;
	}
}

namespace
{
	// A computed bound beyond this counts as infinite. The largest float is 3.4e38; the difference is room
	// for the rounding of the host, which the ranges, computed in double, do not follow step by step.
	constexpr double kCountsAsInfinite = 1e38;
	// The range given to a checked uniform and to a value from the vertex program. Both are held to 2^32
	// (kCheckedUniformEnd; paintsplash_bounded has the same number), but what the pixel program reads can be
	// larger: the renderer changes a few uniforms after the test (bloom strength, texel steps, the grid of
	// the light buffer; a picture made between two real ones mixes the uniforms of both), and the chip
	// interpolates the vertex values. 16 is room for that. It is an allowance, not a bound worked out
	// from those changes; without it the range would miss them.
	constexpr double kInputProofEnd = 16.0 * LatteDecompilerShader::kCheckedUniformEnd;
	constexpr double kInfinity = std::numeric_limits<double>::infinity();

	// What is known about one value. An unknown value is [-inf, inf] with mayBeNaN.
	struct Range
	{
		// The value lies in lo to hi, unless it is not-a-number. The default is the number 0.
		double lo = 0.0, hi = 0.0;
		bool mayBeNaN = false;
		// Two ranges with the same number other than 0 stand for the very same value (a copy, or the same
		// register read again), before the abs and neg of the operand that reads it: that is how x * x and
		// the x in x / sqrt(x*x + ...) are recognised.
		uint32 valueId = 0;
		// Index into zeroSignNodes. 0: when this value is zero, the zero has the sign it has without this pass.
		// Otherwise the entry leads to the multiplies made plain here that can change that sign (keepZeroSign).
		uint32 zeroSignNode = 0;
		// Index into assumptionNodes. 0: the range holds whatever the uniforms and textures are. Otherwise the
		// entry leads to the uniforms and texture units that must be as assumed for it to hold (relyOn).
		uint32 assumptionNode = 0;
		bool isFinite() const { return !mayBeNaN && lo > -kInfinity && hi < kInfinity; }
		// Does not see a value so small that the float is 0: a range from 1e-60 on counts as never zero.
		bool mayBeZero() const { return lo <= 0.0 && hi >= 0.0; }
	};

	Range unknownRange() { return {-kInfinity, kInfinity, true}; }

	// A computed range: each bound moved outwards by a millionth, so that the host's result of the same
	// operation lies inside (unless it is so small that the float is 0, see mayBeZero). One rounding of a
	// float is at most 6e-8 of the value; Vulkan allows 1/x and 1/sqrt an error of up to 3e-7. An outer bound
	// beyond 1e38 or -1e38 becomes infinite; when the whole range lies beyond, the inner bound is set to it.
	Range widened(double lo, double hi, bool mayBeNaN = false)
	{
		if (lo != 0.0)
			lo -= std::abs(lo) * 1e-6;
		if (hi != 0.0)
			hi += std::abs(hi) * 1e-6;
		return {
			lo < -kCountsAsInfinite ? -kInfinity : std::min(lo, kCountsAsInfinite),
			hi > kCountsAsInfinite ? kInfinity : std::max(hi, -kCountsAsInfinite),
			mayBeNaN
		};
	}

	// The value is one of two. The caller sets zeroSignNode and assumptionNode.
	Range eitherOf(const Range& a, const Range& b)
	{
		return {std::min(a.lo, b.lo), std::max(a.hi, b.hi), a.mayBeNaN || b.mayBeNaN, a.valueId == b.valueId ? a.valueId : 0, 0};
	}

	// zeroWins: 0 times infinity is 0, as on the chip; otherwise it is not-a-number, as on the host. When an
	// operand may be not-a-number, so may the result, in both cases. square: both operands are the same
	// value, the result is not negative.
	Range productOf(const Range& a, const Range& b, bool square, bool zeroWins)
	{
		auto mul = [](double x, double y) { return x == 0.0 || y == 0.0 ? 0.0 : x * y; };
		const double p[4] = {mul(a.lo, b.lo), mul(a.lo, b.hi), mul(a.hi, b.lo), mul(a.hi, b.hi)};
		const bool mayBeNaN = a.mayBeNaN || b.mayBeNaN ||
			(!zeroWins && ((!a.isFinite() && b.mayBeZero()) || (!b.isFinite() && a.mayBeZero())));
		double lo = *std::min_element(p, p + 4);
		if (square)
			lo = std::max(lo, 0.0);
		return widened(lo, *std::max_element(p, p + 4), mayBeNaN);
	}

	// infinity minus infinity is not-a-number
	Range sumOf(const Range& a, const Range& b)
	{
		const bool mayBeNaN = a.mayBeNaN || b.mayBeNaN ||
			(a.hi == kInfinity && b.lo == -kInfinity) ||
			(a.lo == -kInfinity && b.hi == kInfinity);
		return mayBeNaN ? unknownRange() : widened(a.lo + b.lo, a.hi + b.hi);
	}

	// max or min. GLSL does not say which operand comes out when one of them is not-a-number.
	Range largerOrSmallerOf(const Range& a, const Range& b, bool smaller)
	{
		if (a.mayBeNaN || b.mayBeNaN)
			return unknownRange();
		return {
			smaller ? std::min(a.lo, b.lo) : std::max(a.lo, b.lo),
			smaller ? std::min(a.hi, b.hi) : std::max(a.hi, b.hi)
		};
	}

	// a literal of the program, read as a float
	Range ofLiteralBits(uint32 v)
	{
		// all exponent bits set: infinity or not-a-number
		if ((v & 0x7F800000) == 0x7F800000)
			return unknownRange();
		float f;
		memcpy(&f, &v, 4);
		return {f, f};
	}

	struct ValueRanges
	{
		LatteDecompilerShaderContext* ctx;
		// The registers. The emitter sets them to 0 at the start of the program, as the default range says.
		Range gprRanges[128][4];
		// PV and PS: the last result of each unit in this clause
		Range prevVector[4], prevScalar;
		uint32 lastValueId = 0;
		// sumOfSquaresTerms: from the valueId of a dot product x*x + y*y + ... to the valueIds of x, y, ...
		// inverseLengthTerms: from the valueId of 1 / sqrt of such a sum to the same list
		std::unordered_map<uint32, std::vector<uint32>> sumOfSquaresTerms, inverseLengthTerms;
		// valueIds of the width and height of a 2D texture, as integers
		std::unordered_set<uint32> texture2DSizes;
		// A multiply this pass made plain, with srcMayBeNonFinite as the first pass had it, or (inst == nullptr)
		// only the joining of two earlier entries. Entry 0 is "none".
		struct ZeroSignNode
		{
			LatteDecompilerALUInstruction* inst = nullptr;
			uint8 nonFiniteBefore = 0;
			uint32 parents[2]{};
		};
		std::vector<ZeroSignNode> zeroSignNodes{1};
		// One input (a uniform component: its place in the gathered uniforms + 1; a texture unit:
		// kTextureInputs + unit), or (input == 0) the joining of two earlier entries. Entry 0 is "none".
		struct AssumptionNode
		{
			uint32 input = 0;
			uint32 parents[2]{};
		};
		std::vector<AssumptionNode> assumptionNodes{1};
		static constexpr uint32 kTextureInputs = 0x10000; // 16384 uniforms would reach it, no program has so many
		static constexpr uint32 kFiniteFloatInputs = 0x20000;

		// the range of an input that is tested before each draw
		Range restingOnInput(uint32 input, double lo, double hi)
		{
			assumptionNodes.push_back({input});
			return {lo, hi, false, 0, 0, (uint32)assumptionNodes.size() - 1};
		}

		uint32 inputsOfBoth(uint32 a, uint32 b)
		{
			if (!a || !b || a == b)
				return a ? a : b;
			assumptionNodes.push_back({0, {a, b}});
			return (uint32)assumptionNodes.size() - 1;
		}

		// Something written into the program now depends on these inputs being as assumed: they go on the
		// lists the renderer tests before each draw. Ranges that nothing ever relies on cost no test. An entry
		// is emptied when it is reached: its inputs are on the lists, a second visit has nothing to add.
		void relyOn(uint32 inputs)
		{
			std::vector<uint32> open{inputs};
			while (!open.empty())
			{
				const AssumptionNode node = assumptionNodes[open.back()];
				assumptionNodes[open.back()] = {};
				open.pop_back();
				if (node.input >= kFiniteFloatInputs)
					ctx->shader->finiteFloatTextures |= 1u << (node.input - kFiniteFloatInputs);
				else if (node.input >= kTextureInputs)
					ctx->shader->fixedPointTextures |= 1u << (node.input - kTextureInputs);
				else if (node.input)
				{
					auto& checked = ctx->shader->checkedUniforms;
					if (checked.size() < node.input)
						checked.resize(node.input);
					checked[node.input - 1] = 0x7FFFFFFF;
				}
				for (uint32 parent : node.parents)
					if (parent)
						open.push_back(parent);
			}
		}

		// The inputs a result's range rests on: those of the operands it was computed from. Compares, integer
		// to float and the masked integer have a range of their own, whatever the operand is. Three-operand
		// instructions after MULADD_IEEE are selects: source 0 only decides, the range is that of the others.
		uint32 inputsOfResult(const LatteDecompilerALUInstruction& inst, const Range* src, const Range& r)
		{
			if (r.mayBeNaN)
				return 0;
			if (inst.isOP3)
			{
				const uint32 a = inputsOfBoth(src[1].assumptionNode, src[2].assumptionNode);
				return inst.opcode <= ALU_OP3_INST_MULADD_IEEE ? inputsOfBoth(src[0].assumptionNode, a) : a;
			}
			switch (inst.opcode)
			{
			case ALU_OP2_INST_SETE:
			case ALU_OP2_INST_SETGT:
			case ALU_OP2_INST_SETGE:
			case ALU_OP2_INST_SETNE:
			case ALU_OP2_INST_INT_TO_FLOAT:
			case ALU_OP2_INST_AND_INT: return 0;
			default: return inputsOfBoth(src[0].assumptionNode, src[1].assumptionNode);
			}
		}

		uint32 zeroSignOfEither(uint32 a, uint32 b)
		{
			if (!a || !b || a == b)
				return a ? a : b;
			zeroSignNodes.push_back({nullptr, 0, {a, b}});
			return (uint32)zeroSignNodes.size() - 1;
		}

		// The value is about to be used where +0 and -0 differ: 1 / -0 is -infinity, and integer instructions
		// see the sign bit. The sign of the zero of a plain a * b comes from both operands, that of
		// mul_nonIEEE from the operand that is zero (+0 when both are). So every multiply made plain that can
		// reach this value gets back the srcMayBeNonFinite of the first pass, and the zero has the sign it has
		// without this pass.
		void keepZeroSign(uint32 zeroSign)
		{
			std::vector<uint32> open{zeroSign};
			while (!open.empty())
			{
				const ZeroSignNode node = zeroSignNodes[open.back()];
				zeroSignNodes[open.back()] = {};
				open.pop_back();
				if (node.inst)
					node.inst->srcMayBeNonFinite = node.nonFiniteBefore;
				for (uint32 parent : node.parents)
					if (parent)
						open.push_back(parent);
			}
		}

		// zeroSignNode of an instruction's result. nonFiniteBefore: its srcMayBeNonFinite from the first pass.
		uint32 zeroSignOfResult(LatteDecompilerALUInstruction& inst, const Range* src, uint8 nonFiniteBefore)
		{
			auto product = [&]() -> uint32 {
				// With no factor zero both forms are the same product, also when it is so small that the float is
				// 0. x * x is +0 in both forms.
				if ((!src[0].mayBeZero() && !src[1].mayBeZero()) || sameValue(inst, src[0], src[1]))
					return 0;
				const uint32 upstream = zeroSignOfEither(src[0].zeroSignNode, src[1].zeroSignNode);
				// Nothing new when the form is the first pass's, or x * capped root: the root is above 0, so a zero
				// has the sign of x in both forms.
				if (inst.srcCappedRoot || ((nonFiniteBefore ^ inst.srcMayBeNonFinite) & 3) == 0 || !multipliesStrictly(inst))
					return upstream;
				zeroSignNodes.push_back({&inst, nonFiniteBefore, {upstream, 0}});
				return (uint32)zeroSignNodes.size() - 1;
			};
			if (inst.isOP3)
				switch (inst.opcode)
				{
				case ALU_OP3_INST_MULADD:
				case ALU_OP3_INST_MULADD_M2:
				case ALU_OP3_INST_MULADD_M4:
				case ALU_OP3_INST_MULADD_D2:
				case ALU_OP3_INST_MULADD_IEEE:
				{
					const uint32 zeroSign = zeroSignOfEither(product(), src[2].zeroSignNode);
					// when source 2 is never zero, the sum is only zero as p + (-p), which is +0
					if (src[2].mayBeZero())
						return zeroSign;
					if (zeroSign)
						relyOn(src[2].assumptionNode);
					return 0;
				}
				case ALU_OP3_INST_CMOVE:
				case ALU_OP3_INST_CMOVGT:
				case ALU_OP3_INST_CMOVGE: return zeroSignOfEither(src[1].zeroSignNode, src[2].zeroSignNode);
				default:
					// the integer selects compare the bits of source 0
					keepZeroSign(src[0].zeroSignNode);
					return zeroSignOfEither(src[1].zeroSignNode, src[2].zeroSignNode);
				}
			switch (inst.opcode)
			{
			case ALU_OP2_INST_MUL:
			case ALU_OP2_INST_MUL_IEEE: return product();
			case ALU_OP2_INST_ADD:
				// a sum can only be -0 when both parts are zero
				if (src[0].mayBeZero() && src[1].mayBeZero())
					return zeroSignOfEither(src[0].zeroSignNode, src[1].zeroSignNode);
				if (src[0].zeroSignNode || src[1].zeroSignNode)
					relyOn(src[src[0].mayBeZero() ? 1 : 0].assumptionNode);
				return 0;
			// these may pass a zero on with its sign
			case ALU_OP2_INST_MAX:
			case ALU_OP2_INST_MAX_DX10:
			case ALU_OP2_INST_MIN:
			case ALU_OP2_INST_MIN_DX10:
			case ALU_OP2_INST_MOV:
			case ALU_OP2_INST_FLOOR:
			case ALU_OP2_INST_TRUNC:
			case ALU_OP2_INST_RNDNE:
			case ALU_OP2_INST_FRACT:
			case ALU_OP2_INST_SIN:
			case ALU_OP2_INST_SQRT_IEEE: return zeroSignOfEither(src[0].zeroSignNode, src[1].zeroSignNode);
			// these give the same result for +0 and -0
			case ALU_OP2_INST_COS:
			case ALU_OP2_INST_EXP_IEEE:
			case ALU_OP2_INST_LOG_CLAMPED:
			case ALU_OP2_INST_LOG_IEEE:
			case ALU_OP2_INST_FLT_TO_INT:
			case ALU_OP2_INST_FLT_TO_UINT:
			case ALU_OP2_INST_MOVA_FLOOR:
			case ALU_OP2_INST_SETE:
			case ALU_OP2_INST_SETGT:
			case ALU_OP2_INST_SETGE:
			case ALU_OP2_INST_SETNE:
			case ALU_OP2_INST_SETE_DX10:
			case ALU_OP2_INST_SETGT_DX10:
			case ALU_OP2_INST_SETGE_DX10:
			case ALU_OP2_INST_SETNE_DX10:
			case ALU_OP2_INST_PRED_SETE:
			case ALU_OP2_INST_PRED_SETGT:
			case ALU_OP2_INST_PRED_SETGE:
			case ALU_OP2_INST_PRED_SETNE:
			case ALU_OP2_INST_KILLE:
			case ALU_OP2_INST_KILLGT:
			case ALU_OP2_INST_KILLGE: return 0;
			// Everything else may show the sign: 1/x, 1/sqrt(x), integer work on the bits. An instruction this
			// pass does not know lands here too, which is always safe.
			default:
				keepZeroSign(src[0].zeroSignNode);
				keepZeroSign(src[1].zeroSignNode);
				return 0;
			}
		}

		// The multiplies the translation writes with the chip's zero rule: MUL and MULADD (not the IEEE
		// kinds) without a literal or constant operand. The others are written as a plain a * b.
		static bool multipliesStrictly(const LatteDecompilerALUInstruction& inst)
		{
			if (inst.isOP3 ? inst.opcode < ALU_OP3_INST_MULADD || inst.opcode > ALU_OP3_INST_MULADD_D2 : inst.opcode != ALU_OP2_INST_MUL)
				return false;
			for (int i = 0; i < 2; i++)
				if (GPU7_ALU_SRC_IS_LITERAL(inst.sourceOperand[i].sel) || GPU7_ALU_SRC_IS_ANY_CONST(inst.sourceOperand[i].sel))
					return false;
			return true;
		}

		Range asNewValue(Range r)
		{
			r.valueId = ++lastValueId;
			return r;
		}

		// A uniform has a range only when the renderer gathers the program's uniforms one by one
		// (UNIFORM_MODE_REMAPPED): those are the values it can test. Whole uniform blocks are not tested.
		Range uniformRange(const LatteDecompilerALUInstruction& inst, uint32 sel, uint32 chan)
		{
			const bool isRegister = GPU7_ALU_SRC_IS_CFILE(sel);
			uint32 bank = 0, index = 0;
			if (isRegister)
				index = GPU7_ALU_SRC_GET_CFILE_INDEX(sel);
			else if (GPU7_ALU_SRC_IS_CBANK0(sel))
			{
				bank = inst.cfInstruction->cBank0Index;
				index = GPU7_ALU_SRC_GET_CBANK0_INDEX(sel) + inst.cfInstruction->cBank0AddrBase;
			}
			else if (GPU7_ALU_SRC_IS_CBANK1(sel))
			{
				bank = inst.cfInstruction->cBank1Index;
				index = GPU7_ALU_SRC_GET_CBANK1_INDEX(sel) + inst.cfInstruction->cBank1AddrBase;
			}
			else
				return unknownRange();
			if (!ctx->options->checkedInputs || ctx->shader->uniformMode != LATTE_DECOMPILER_UNIFORM_MODE_REMAPPED)
				return unknownRange();
			for (auto& e : ctx->shader->list_remappedUniformEntries)
				if (e.isRegister == isRegister && e.index == index && (isRegister || e.kcacheBankId == bank))
					return restingOnInput(e.mappedIndex * 4 + chan + 1, -kInputProofEnd, kInputProofEnd);
			return unknownRange();
		}

		// source operand i before abs and neg
		Range operandUnmodified(const LatteDecompilerALUInstruction& inst, int i)
		{
			const auto& op = inst.sourceOperand[i];
			const uint32 sel = op.sel;
			if (GPU7_ALU_SRC_IS_GPR(sel))
				return op.rel ? unknownRange() : gprRanges[sel][op.chan & 3];
			if (GPU7_ALU_SRC_IS_PV(sel))
				return prevVector[op.chan & 3];
			if (GPU7_ALU_SRC_IS_PS(sel))
				return prevScalar;
			if (GPU7_ALU_SRC_IS_LITERAL(sel))
				return ofLiteralBits(inst.literalData.w[op.chan & 3]);
			if (GPU7_ALU_SRC_IS_CONST_1F(sel))
				return {1.0, 1.0};
			if (GPU7_ALU_SRC_IS_CONST_0_5F(sel))
				return {0.5, 0.5};
			if (GPU7_ALU_SRC_IS_CONST_0F(sel) || GPU7_ALU_SRC_IS_CONST_1I(sel))
				// The integer 1 is no operand of a float instruction (the emitter has no float form of it). Its
				// bits read as a float would be 1.4e-45, which is taken as 0.
				return {};
			if (GPU7_ALU_SRC_IS_ANY_CONST(sel))
				return unknownRange();
			return op.rel ? unknownRange() : uniformRange(inst, sel, op.chan & 3);
		}

		Range operand(const LatteDecompilerALUInstruction& inst, int i)
		{
			Range r = operandUnmodified(inst, i);
			if (inst.sourceOperand[i].abs)
				// abs clears the sign bit, also that of -0: no zero sign to keep
				r = {
					r.mayBeZero() ? 0.0 : std::min(std::abs(r.lo), std::abs(r.hi)),
					std::max(std::abs(r.lo), std::abs(r.hi)),
					r.mayBeNaN, r.valueId, 0, r.assumptionNode
				};
			if (inst.sourceOperand[i].neg)
				r = {-r.hi, -r.lo, r.mayBeNaN, r.valueId, r.zeroSignNode, r.assumptionNode};
			return r;
		}

		// both operands of the instruction are the same value with the same abs and neg: a square
		bool sameValue(const LatteDecompilerALUInstruction& inst, const Range& a, const Range& b)
		{
			return a.valueId && a.valueId == b.valueId &&
				inst.sourceOperand[0].abs == inst.sourceOperand[1].abs &&
				inst.sourceOperand[0].neg == inst.sourceOperand[1].neg;
		}

		// The instruction's times 2, times 4 or divided by 2, then its clamp to 0..1. A result that comes
		// without a valueId is a new value and gets one.
		Range withOutputModifier(const LatteDecompilerALUInstruction& inst, Range r)
		{
			if (inst.omod)
			{
				const double k = inst.omod == ALU_OMOD_MUL2 ? 2.0 : inst.omod == ALU_OMOD_MUL4 ? 4.0 : 0.5;
				r = widened(r.lo * k, r.hi * k, r.mayBeNaN);
			}
			if (inst.destClamp)
				r = r.mayBeNaN ? unknownRange() : Range{std::clamp(r.lo, 0.0, 1.0), std::clamp(r.hi, 0.0, 1.0)};
			return r.valueId ? r : asNewValue(r);
		}

		// root is 1 / sqrt(x*x + y*y + ...) and other is one of x, y, ..., finite
		static bool isInverseLengthOver(const std::unordered_map<uint32, std::vector<uint32>>& of, const Range& root, const Range& other)
		{
			auto it = root.valueId ? of.find(root.valueId) : of.end();
			return it != of.end() && other.valueId && other.isFinite() &&
				std::find(it->second.begin(), it->second.end(), other.valueId) != it->second.end();
		}

		// The product of sources 0 and 1. writtenZero: the emitter writes the literal 0.0 in its place.
		Range multiplyRange(LatteDecompilerALUInstruction& inst, const Range* src, bool writtenZero = false)
		{
			const bool strict = multipliesStrictly(inst);
			if (strict)
				for (int i = 0; i < 2; i++)
					// x / sqrt(x*x + ...), written as x * min(root, 2^64) (srcCappedRoot). The root is infinite for
					// the zero vector: the chip gives 0 * infinity = 0, the capped product 0 * 2^64 = 0.
					// Sum at least 2^-126 (the smallest normal float): the root is at most 2^63, the cap changes
					// nothing and the product is within 1 and a rounding.
					// Smaller sum: the device may take it as 0 and the root as infinite. x is then below 2^-63
					// and the product below 2^64 * 2^-63 = 2. That is why the range is -2 to 2. A vector this short
					// can come out with any length from 0 to 2 instead of 1.
					// A negated root is left alone: min would not cap -infinity.
					if (!inst.sourceOperand[i].neg && isInverseLengthOver(inverseLengthTerms, src[i], src[1 - i]))
					{
						inst.srcCappedRoot = 1 << i;
						inst.srcMayBeNonFinite &= ~3;
						relyOn(src[0].assumptionNode);
						relyOn(src[1].assumptionNode);
						return {-2.0, 2.0};
					}
			return productOf(src[0], src[1], sameValue(inst, src[0], src[1]), strict || writtenZero);
		}

		Range resultRange(LatteDecompilerALUInstruction& inst, const Range* src)
		{
			if (inst.isOP3)
			{
				double k = 1.0;
				switch (inst.opcode)
				{
				case ALU_OP3_INST_MULADD_M2: k = 2.0; break;
				case ALU_OP3_INST_MULADD_M4: k = 4.0; break;
				case ALU_OP3_INST_MULADD_D2: k = 0.5; break;
				case ALU_OP3_INST_MULADD:
				case ALU_OP3_INST_MULADD_IEEE: break;
				case ALU_OP3_INST_CMOVE:
				case ALU_OP3_INST_CMOVGT:
				case ALU_OP3_INST_CMOVGE:
				case ALU_OP3_INST_CNDE_INT:
				case ALU_OP3_INST_CNDGT_INT:
				case ALU_OP3_INST_CMOVGE_INT: return asNewValue(eitherOf(src[1], src[2]));
				default: return unknownRange();
				}
				const Range r = sumOf(multiplyRange(inst, src), src[2]);
				return widened(r.lo * k, r.hi * k, r.mayBeNaN);
			}
			switch (inst.opcode)
			{
			case ALU_OP2_INST_ADD: return sumOf(src[0], src[1]);
			// MUL by the constant 0 is written as the literal 0.0; MUL_IEEE and MULADD by it are real multiplies
			case ALU_OP2_INST_MUL:
				return multiplyRange(inst, src, GPU7_ALU_SRC_IS_CONST_0F(inst.sourceOperand[0].sel) ||
					GPU7_ALU_SRC_IS_CONST_0F(inst.sourceOperand[1].sel));
			case ALU_OP2_INST_MUL_IEEE: return multiplyRange(inst, src);
			case ALU_OP2_INST_MAX:
			case ALU_OP2_INST_MAX_DX10: return largerOrSmallerOf(src[0], src[1], false);
			case ALU_OP2_INST_MIN:
			case ALU_OP2_INST_MIN_DX10: return largerOrSmallerOf(src[0], src[1], true);
			case ALU_OP2_INST_MOV: return src[0];
			// rounding moves a finite value by less than 1 and leaves infinity as it is
			case ALU_OP2_INST_FLOOR:
			case ALU_OP2_INST_TRUNC:
			case ALU_OP2_INST_RNDNE:
				return src[0].isFinite() ? widened(src[0].lo - 1.0, src[0].hi + 1.0) : src[0].mayBeNaN ? unknownRange() : Range{-kInfinity, kInfinity};
			// 1 is reached: x - floor(x) of a tiny negative x rounds to 1. fract(infinity) is not-a-number.
			case ALU_OP2_INST_FRACT: return src[0].isFinite() ? Range{0.0, 1.0} : unknownRange();
			// The argument is written divided by 0.159 (turns to radians): below 1e30 (a margin) that stays
			// finite, and the sine of a finite number is within 1. The 0.01 is an allowance for the host's
			// sine, whose precision Vulkan only promises from -pi to pi.
			case ALU_OP2_INST_SIN:
			case ALU_OP2_INST_COS:
				return src[0].lo > -1e30 && src[0].hi < 1e30 && !src[0].mayBeNaN ? Range{-1.01, 1.01} : unknownRange();
			case ALU_OP2_INST_SQRT_IEEE:
				return src[0].mayBeNaN || src[0].lo < 0.0 ? unknownRange() : widened(std::sqrt(src[0].lo), std::sqrt(src[0].hi));
			// 2^x, which may round down to 0. Above 1e38 it counts as infinite, so the exponent need not go past
			// 200, where the double is still finite. 1.01 is an allowance: the host's exp2 is not exact.
			case ALU_OP2_INST_EXP_IEEE:
				return src[0].mayBeNaN ? unknownRange() : widened(0.0, 1.01 * std::exp2(std::min(src[0].hi, 200.0)));
			// Written as log2(max(0, x)); nothing is claimed for an x that can be below 0. At 0 LOG_IEEE gives
			// -infinity and LOG_CLAMPED -3.4e38, which counts as infinite here as well. A device may take numbers
			// below 1.2e-38 as 0; from 1e-30 on (a margin) the logarithm of a finite number is finite everywhere.
			// The 0.01 is an allowance: the host's log2 is not exact. The 1.0 only keeps a bound of 0 out of log2.
			case ALU_OP2_INST_LOG_CLAMPED:
			case ALU_OP2_INST_LOG_IEEE:
				if (src[0].mayBeNaN || src[0].lo < 0.0)
					return unknownRange();
				return src[0].lo > 1e-30
					? widened(std::log2(src[0].lo) - 0.01, std::log2(src[0].hi) + 0.01)
					: widened(-kInfinity, std::log2(std::max(src[0].hi, 1.0)) + 0.01);
			case ALU_OP2_INST_RECIP_IEEE:
				if (src[0].mayBeNaN)
					return unknownRange();
				// 1/x of a value at least 1e-30 away from zero is at most 1e30, finite with much room. Otherwise
				// the result may be infinite, but it is never not-a-number.
				if (src[0].lo > 1e-30 || src[0].hi < -1e-30)
					return widened(1.0 / src[0].hi, 1.0 / src[0].lo);
				return {-kInfinity, kInfinity};
			case ALU_OP2_INST_RECIPSQRT_IEEE:
			{
				if (src[0].mayBeNaN || src[0].lo < 0.0)
					return unknownRange();
				// 1/sqrt(x) is +infinity at +0 and -infinity at -0. A sum with a square in it is never -0. (The
				// range here does not allow for two cases: such a sum that is always 0 and read negated, and a dot
				// product that consists only of always-zero terms, which counts as a sum of squares as well.)
				// 1e-30 as in the cases above.
				auto it = src[0].valueId ? sumOfSquaresTerms.find(src[0].valueId) : sumOfSquaresTerms.end();
				const bool isSumOfSquares = it != sumOfSquaresTerms.end();
				Range r = asNewValue(src[0].lo > 1e-30
					? widened(1.0 / std::sqrt(src[0].hi), 1.0 / std::sqrt(src[0].lo))
					: Range{isSumOfSquares ? 0.0 : -kInfinity, kInfinity});
				if (isSumOfSquares && !inst.omod && !inst.destClamp)
					inverseLengthTerms[r.valueId] = it->second;
				return r;
			}
			case ALU_OP2_INST_SETE:
			case ALU_OP2_INST_SETGT:
			case ALU_OP2_INST_SETGE:
			case ALU_OP2_INST_SETNE: return {0.0, 1.0};
			// Any signed 32-bit integer is within 2^31. The side of a 2D texture is at least 1 (the emitter asks
			// only for levels the texture has), and no texture is 65536 points wide.
			case ALU_OP2_INST_INT_TO_FLOAT:
				return texture2DSizes.count(src[0].valueId) ? Range{1.0, 65536.0} : Range{-2147483648.0, 2147483648.0};
			case ALU_OP2_INST_AND_INT:
				for (int i = 0; i < 2; i++)
					if (GPU7_ALU_SRC_IS_LITERAL(inst.sourceOperand[i].sel))
						// The bits of x & literal read as a float. Below 0x7F000000 the literal has no sign bit and
						// an exponent of at most 253, so the result is neither negative nor infinite nor
						// not-a-number, whatever x is (254 would do as well). It is at most the literal with all
						// fraction bits set.
						if (const uint32 v = inst.literalData.w[inst.sourceOperand[i].chan & 3]; v < 0x7F000000)
							return {0.0, ofLiteralBits(v | 0x7FFFFF).hi};
				return unknownRange();
			default: return unknownRange();
			}
		}

		// One group of instructions: all of them read before any of them writes.
		void analyzeGroup(LatteDecompilerALUInstruction* first, LatteDecompilerALUInstruction* end)
		{
			struct Write
			{
				uint32 gpr, elem;
				bool rel;
				Range value;
			};
			std::vector<Write> writes;
			Range newPrevVector[4] = {prevVector[0], prevVector[1], prevVector[2], prevVector[3]}, newPrevScalar = prevScalar;
			// DOT4 and CUBE take the operands of all four instructions of the group together: dot is the sum so
			// far, cube the range all operands lie in.
			Range dot, cube;
			std::vector<uint32> squaredTerms;
			bool isSumOfSquares = true, hasDot = false;
			bool dotZeroIsPositive = false;
			uint32 groupZeroSign = 0, groupAssumptions = 0;
			LatteDecompilerALUInstruction* firstDot = nullptr;
			for (auto* inst = first; inst < end; inst++)
			{
				if (inst->isOP3 ||
					(inst->opcode != ALU_OP2_INST_DOT4 && inst->opcode != ALU_OP2_INST_DOT4_IEEE && inst->opcode != ALU_OP2_INST_CUBE))
					continue;
				const Range a = operand(*inst, 0), b = operand(*inst, 1);
				groupAssumptions = inputsOfBoth(groupAssumptions, inputsOfBoth(a.assumptionNode, b.assumptionNode));
				if (inst->opcode == ALU_OP2_INST_CUBE)
				{
					cube = eitherOf(cube, eitherOf(a, b));
					groupZeroSign = zeroSignOfEither(groupZeroSign, zeroSignOfEither(a.zeroSignNode, b.zeroSignNode));
					continue;
				}
				// the group has one result: with different modifiers nothing is claimed about it
				if (hasDot && (inst->omod != firstDot->omod || inst->destClamp != firstDot->destClamp))
					dot = unknownRange();
				if (!hasDot)
					firstDot = inst;
				hasDot = true;
				const bool square = sameValue(*inst, a, b);
				// written as GLSL dot(), which has no zero rule
				dot = sumOf(dot, productOf(a, b, square, false));
				groupZeroSign = zeroSignOfEither(groupZeroSign, zeroSignOfEither(a.zeroSignNode, b.zeroSignNode));
				// a sum with a square in it is never -0
				dotZeroIsPositive |= square;
				if (square)
					squaredTerms.push_back(a.valueId);
				// a term with a factor that is always 0 adds nothing (w in the length of a vector of three)
				else if (!(a.lo == 0.0 && a.hi == 0.0) && !(b.lo == 0.0 && b.hi == 0.0))
					isSumOfSquares = false;
			}
			if (hasDot)
			{
				if (firstDot->omod || firstDot->destClamp || !dot.isFinite())
					isSumOfSquares = false;
				dot = withOutputModifier(*firstDot, {dot.lo, dot.hi, dot.mayBeNaN});
				if (isSumOfSquares)
					sumOfSquaresTerms[dot.valueId] = squaredTerms;
			}
			for (auto* inst = first; inst < end; inst++)
			{
				if (!inst->isOP3 && inst->opcode == ALU_OP2_INST_NOP)
					continue;
				Range src[3];
				// For every instruction and source, although only strict multiplies use the bits: a bit the first
				// pass left clear stays clear, a bit it set is cleared when the range is finite. A strict multiply
				// written without that check then depends on the inputs behind the range.
				const uint8 nonFiniteBefore = inst->srcMayBeNonFinite;
				inst->srcMayBeNonFinite = 0;
				inst->srcCappedRoot = 0;
				for (int i = 0; i < (inst->isOP3 ? 3 : 2); i++)
				{
					src[i] = inst->sourceOperand[i].sel == (uint32)GPU7_ALU_SRC_UNUSED ? Range{} : operand(*inst, i);
					if (!src[i].isFinite())
						inst->srcMayBeNonFinite |= nonFiniteBefore & (1 << i);
					else if (i < 2 && (nonFiniteBefore & (1 << i)) && multipliesStrictly(*inst))
						relyOn(src[i].assumptionNode);
				}
				Range r;
				uint32 resultAssumptions = groupAssumptions;
				if (!inst->isOP3 && (inst->opcode == ALU_OP2_INST_DOT4 || inst->opcode == ALU_OP2_INST_DOT4_IEEE))
				{
					r = dot;
					if (inst->destClamp && !r.mayBeNaN)
					{
						inst->destCannotBeNaN = true;
						relyOn(resultAssumptions);
					}
				}
				else if (!inst->isOP3 && inst->opcode == ALU_OP2_INST_CUBE)
				{
					// The four results are two coordinates, twice the largest component and the face number 0 to 5.
					// With M the largest size of an operand the first three lie within 2 * M. The 5 covers the face
					// number; it would only be needed above.
					r = withOutputModifier(*inst, cube.isFinite()
						? widened(2.0 * std::min(cube.lo, -cube.hi) - 5.0, 2.0 * std::max(cube.hi, -cube.lo) + 5.0)
						: unknownRange());
					if (inst->destClamp && !r.mayBeNaN)
					{
						inst->destCannotBeNaN = true;
						relyOn(resultAssumptions);
					}
				}
				else
				{
					r = resultRange(*inst, src);
					resultAssumptions = inputsOfResult(*inst, src, r);
					// Not needed for the proof: the clamp is written the same way whatever the range is, and the
					// clamped range carries its assumptions like any other. It only puts more inputs on the lists
					// tested before a draw, and stays so that those lists stay the same.
					if (inst->destClamp)
					{
						relyOn(resultAssumptions);
						if (!r.mayBeNaN)
							inst->destCannotBeNaN = true;
					}
					// Only two results keep the valueId they come with: a MOV that changes nothing is the same value,
					// and 1/sqrt has just got the one inverseLengthTerms knows. All others get a new one below.
					if (!inst->isOP3 && inst->opcode == ALU_OP2_INST_MOV &&
						(inst->sourceOperand[0].abs || inst->sourceOperand[0].neg || inst->omod || inst->destClamp))
						r.valueId = 0;
					else if (!inst->isOP3 && inst->opcode == ALU_OP2_INST_RECIPSQRT_IEEE)
						;
					else if (inst->isOP3 || inst->opcode != ALU_OP2_INST_MOV)
						r.valueId = 0;
					r = withOutputModifier(*inst, r);
				}
				const bool reduction = !inst->isOP3 &&
					(inst->opcode == ALU_OP2_INST_DOT4 || inst->opcode == ALU_OP2_INST_DOT4_IEEE || inst->opcode == ALU_OP2_INST_CUBE);
				r.zeroSignNode = reduction ? (dotZeroIsPositive ? 0 : groupZeroSign) : zeroSignOfResult(*inst, src, nonFiniteBefore);
				r.assumptionNode = r.mayBeNaN ? 0 : resultAssumptions;
				// a value that is never zero has no zero sign to keep, as long as its range holds
				if (!r.mayBeZero())
				{
					if (r.zeroSignNode)
						relyOn(r.assumptionNode);
					r.zeroSignNode = 0;
				}
				(inst->aluUnit < 4 ? newPrevVector[inst->aluUnit] : newPrevScalar) = r;
				if (inst->writeMask)
					writes.push_back({inst->destGpr, inst->destElem, inst->destRel != 0, r});
			}
			for (auto& w : writes)
			{
				// written through an index: any register may now hold the value
				if (w.rel)
				{
					for (auto& g : gprRanges)
						for (Range& e : g)
						{
							const uint32 zeroSign = zeroSignOfEither(e.zeroSignNode, w.value.zeroSignNode);
							const uint32 assumptions = inputsOfBoth(e.assumptionNode, w.value.assumptionNode);
							e = asNewValue(eitherOf(e, w.value));
							e.zeroSignNode = zeroSign;
							e.assumptionNode = assumptions;
						}
				}
				else if (w.gpr < 128 && w.elem < 4)
					gprRanges[w.gpr][w.elem] = w.value;
			}
			std::copy(newPrevVector, newPrevVector + 4, prevVector);
			prevScalar = newPrevScalar;
		}

		// What a read of this texture unit gives. The border colours are 0 or 1 (vk_draw.cpp); the 0.001 is an
		// allowance for the rounding of the filter.
		Range textureResultRange(sint32 unit)
		{
			// The emitter writes nothing for a read of a unit that does not exist (_emitTEXSampleTextureCode):
			// the register keeps its old value. So the range 0 is not proven; it is a placeholder for programs
			// that are broken anyway.
			if (unit < 0 || unit >= LATTE_NUM_MAX_TEX_UNITS)
				return {};
			if (!ctx->options->checkedInputs)
				return unknownRange();
			const uint32* words = ctx->contextRegisters + Latte::REGADDR::SQ_TEX_RESOURCE_WORD0_N_PS + unit * 7;
			if (LatteDecompiler_isFixedPointTexture(words))
				return restingOnInput(kTextureInputs + unit, -1.001, 1.001);
			if (LatteDecompiler_isFiniteFloatTexture(words))
				return restingOnInput(kFiniteFloatInputs + unit, -65536.0, 65536.0);
			return unknownRange();
		}

		void analyzeTextureRead(const LatteDecompilerTEXInstruction& tex)
		{
			// these write no register
			if (tex.opcode == GPU7_TEX_INST_SET_CUBEMAP_INDEX ||
				tex.opcode == GPU7_TEX_INST_SET_GRADIENTS_H ||
				tex.opcode == GPU7_TEX_INST_SET_GRADIENTS_V)
				return;
			Range fetched[4];
			for (int chan = 0; chan < 4; chan++)
				switch (tex.opcode)
				{
				// a depth compare gives 0 to 1 for every format
				case GPU7_TEX_INST_SAMPLE_C:
				case GPU7_TEX_INST_SAMPLE_C_L:
				case GPU7_TEX_INST_SAMPLE_C_LZ: fetched[chan] = {0.0, 1.0}; break;
				case GPU7_TEX_INST_SAMPLE:
				case GPU7_TEX_INST_SAMPLE_L:
				case GPU7_TEX_INST_SAMPLE_LB:
				case GPU7_TEX_INST_SAMPLE_LZ:
				case GPU7_TEX_INST_SAMPLE_G:
				case GPU7_TEX_INST_FETCH4:
				case GPU7_TEX_INST_LD: fetched[chan] = textureResultRange(tex.textureFetch.textureIndex); break;
				default: fetched[chan] = unknownRange(); break;
				}
			for (int chan = 0; chan < 4; chan++)
				if (tex.dstSel[chan] != 7 && tex.dstGpr >= 0 && tex.dstGpr < 128)
				{
					// selectors 4 and 5 write the constants 0 and 1, 7 writes nothing
					gprRanges[tex.dstGpr][chan] = asNewValue(tex.dstSel[chan] < 4 ? fetched[chan] : Range{0.0, 1.0});
					// selectors 0 and 1: width and height
					if (tex.opcode == GPU7_TEX_INST_GET_TEXTURE_RESINFO && tex.dstSel[chan] < 2 &&
						ctx->shader->textureUnitDim[tex.textureFetch.textureIndex] == Latte::E_DIM::DIM_2D)
						texture2DSizes.insert(gprRanges[tex.dstGpr][chan].valueId);
				}
		}

		// What the program starts with: the values of the vertex program (see kInputProofEnd), the pixel's
		// place in the picture in x and y (no picture is 65536 points wide), and 0 to 1 for point coordinates
		// and the front-face flag. The z and w of the position are not known.
		void setInputRanges()
		{
			const LatteShaderPSInputTable* table = LatteSHRC_GetPSInputTable();
			for (sint32 i = 0; i < table->count && i < 128; i++)
				for (int chan = 0; chan < 4; chan++)
				{
					const bool position = table->import[i].semanticId == LATTE_ANALYZER_IMPORT_INDEX_SPIPOSITION;
					// checkedInputs off: the vertex program may come from a graphics pack and give any value
					gprRanges[i][chan] = asNewValue(position
						? (chan < 2 ? Range{-65536.0, 65536.0} : unknownRange())
						: ctx->options->checkedInputs ? Range{-kInputProofEnd, kInputProofEnd} : unknownRange());
				}
			if (table->paramGen && table->paramGenGPR < 128)
				for (Range& e : gprRanges[table->paramGenGPR])
					e = asNewValue({0.0, 1.0});
			// front face: bit 8 on, bits 12 to 16 the register, bits 9 and 10 the component
			const uint32 control = ctx->contextRegisters[mmSPI_PS_IN_CONTROL_1];
			if ((control >> 8) & 1)
			{
				// the emitter does not write the flag in every program, so the register's old value stays possible
				Range& face = gprRanges[(control >> 12) & 0x1F][(control >> 9) & 3];
				face = asNewValue(eitherOf(face, {-1.0, 1.0}));
			}
		}

		void run()
		{
			setInputRanges();
			uint8 boundedFP16 = 0xFF;
			// executionMasked: at the outer level a condition was set without a push, or an ELSE stands: from
			// here on a clause may be skipped although its stack depth is 0. (An ALU_PUSH_BEFORE clause already
			// has the depth after its push, so it is never at the outer level.)
			bool executionMasked = false;
			for (auto& cf : ctx->cfInstructions)
			{
				if (cf.activeStackDepth == 0 && (cf.type == GPU7_CF_INST_ELSE || cf.type == GPU7_CF_INST_ALU_ELSE_AFTER))
					executionMasked = true;
				for (auto& i : cf.instructionsALU)
					if (!i.isOP3 && cf.type != GPU7_CF_INST_ALU_PUSH_BEFORE &&
						((i.opcode >= ALU_OP2_INST_PRED_SETE && i.opcode <= ALU_OP2_INST_PRED_SETNE) ||
						 (i.opcode >= ALU_OP2_INST_PRED_SETE_INT && i.opcode <= ALU_OP2_INST_PRED_SETNE_INT)) &&
						cf.activeStackDepth == 0)
						executionMasked = true;
				if (cf.type == GPU7_CF_INST_EXPORT || cf.type == GPU7_CF_INST_EXPORT_DONE)
				{
					// exportFinite: 4 bits per exported register, set where the component is certainly finite. The
					// emitter leaves such components out of the colour's check for infinity and not-a-number
					// (paintsplash_finite). While one component still needs the check, the components that rest on
					// inputs stay in it as well, so no input has to be tested for them. Only when the check can go
					// altogether are those inputs relied on.
					cf.exportFinite = 0; // has room for 8 registers, as many as there are colour targets
					for (uint32 b = 0; b <= cf.exportBurstCount && b < 8; b++)
					{
						uint32 finite = 0, resting = 0, bounded = 0;
						for (int chan = 0; chan < 4; chan++)
						{
							const uint32 from = cf.exportComponentSel[chan];
							// 4 and above: a constant or nothing, not a register
							const Range e = from >= 4
								? Range{}
								: cf.exportSourceGPR + b < 128 ? gprRanges[cf.exportSourceGPR + b][from] : unknownRange();
							finite |= (uint32)e.isFinite() << chan;
							resting |= (uint32)(e.assumptionNode != 0) << chan;
							bounded |= (uint32)(e.isFinite() && e.lo >= -65000.0 && e.hi <= 65000.0) << chan;
						}
						if (finite != 15)
							finite &= ~resting;
						cf.exportFinite |= finite << (4 * b);
						for (int chan = 0; chan < 4; chan++)
							if (((finite & resting) >> chan) & 1)
								relyOn(gprRanges[cf.exportSourceGPR + b][cf.exportComponentSel[chan]].assumptionNode);
						if (cf.exportType == 0 && cf.exportArrayBase + b < 8)
						{
							const sint32 target = LatteDecompiler_getColorOutputIndexFromExportIndex(ctx, cf.exportArrayBase + b);
							if (target >= 0 && target < 8 && (bounded != 15 || (finite != 15 && resting != 0)))
								boundedFP16 &= ~(uint8)(1u << target);
						}
					}
					continue;
				}
				if (cf.instructionsALU.empty() && cf.instructionsTEX.empty())
					continue;
				// A clause that may be skipped: afterwards a register it wrote holds the new or the old value. A
				// register whose valueId is still the same was not changed.
				const bool conditional = cf.activeStackDepth > 0 || executionMasked;
				auto gprsBefore = std::make_unique<Range[]>(128 * 4);
				if (conditional)
					std::copy(&gprRanges[0][0], &gprRanges[0][0] + 128 * 4, gprsBefore.get());
				// the previous results PV and PS do not outlive a clause
				for (Range& e : prevVector)
					e = unknownRange();
				prevScalar = unknownRange();
				auto& a = cf.instructionsALU;
				for (size_t i = 0; i < a.size();)
				{
					size_t end = i;
					while (end < a.size() && a[end].instructionGroupIndex == a[i].instructionGroupIndex)
						end++;
					analyzeGroup(&a[i], &a[0] + end);
					i = end;
				}
				for (auto& t : cf.instructionsTEX)
					analyzeTextureRead(t);
				if (conditional)
					for (int k = 0; k < 128 * 4; k++)
						if (Range& e = (&gprRanges[0][0])[k]; e.valueId != gprsBefore[k].valueId)
						{
							const uint32 zeroSign = zeroSignOfEither(e.zeroSignNode, gprsBefore[k].zeroSignNode);
							const uint32 assumptions = inputsOfBoth(e.assumptionNode, gprsBefore[k].assumptionNode);
							e = asNewValue(eitherOf(e, gprsBefore[k]));
							e.zeroSignNode = zeroSign;
							e.assumptionNode = assumptions;
						}
			}
			ctx->shader->exportBoundedFP16 = boundedFP16 & (uint8)ctx->shader->pixelColorOutputMask;
		}
	};
}

void PaintsplashValueRanges_prove(LatteDecompilerShaderContext* shaderContext)
{
	auto ranges = std::make_unique<ValueRanges>();
	ranges->ctx = shaderContext;
	ranges->run();
}
