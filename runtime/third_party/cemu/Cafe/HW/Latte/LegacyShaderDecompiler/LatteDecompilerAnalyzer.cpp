#include "Cafe/HW/Latte/Core/LatteConst.h"
#include "Cafe/HW/Latte/Core/LatteShaderAssembly.h"
#include "Cafe/HW/Latte/ISA/RegDefines.h"
#include "Cafe/HW/Latte/Core/Latte.h"
#include "Cafe/HW/Latte/LegacyShaderDecompiler/LatteDecompiler.h"
#include "Cafe/HW/Latte/LegacyShaderDecompiler/LatteDecompilerInternal.h"
#include "Cafe/HW/Latte/LegacyShaderDecompiler/LatteDecompilerInstructions.h"
#include "Cafe/HW/Latte/Core/FetchShader.h"
#include "Cafe/HW/Latte/Core/LatteShader.h"
#include "Cafe/HW/Latte/Renderer/Renderer.h"
#include "Common/MemPtr.h"
#include "Cafe/HW/Latte/ISA/LatteReg.h" // patched include path
#ifdef ENABLE_METAL
#include "HW/Latte/Renderer/Metal/MetalCommon.h"
#include "HW/Latte/Renderer/Metal/MetalRenderer.h"
#endif

// Defined in LatteTextureLegacy.cpp
Latte::E_GX2SURFFMT LatteTexture_ReconstructGX2Format(const Latte::LATTE_SQ_TEX_RESOURCE_WORD1_N& texUnitWord1, const Latte::LATTE_SQ_TEX_RESOURCE_WORD4_N& texUnitWord4);

/*
 * Return index of used color attachment based on shader pixel export index (0-7)
 */
sint32 LatteDecompiler_getColorOutputIndexFromExportIndex(LatteDecompilerShaderContext* shaderContext, sint32 exportIndex)
{
	sint32 colorOutputIndex = -1;
	sint32 outputCounter = 0;
	uint32 cbShaderMask = shaderContext->contextRegisters[mmCB_SHADER_MASK];
	uint32 cbShaderControl = shaderContext->contextRegisters[mmCB_SHADER_CONTROL];
	for(sint32 m=0; m<8; m++)
	{
		uint32 outputMask = (cbShaderMask>>(m*4))&0xF;
		if( outputMask == 0 )
			continue;
		cemu_assert_debug(outputMask == 0xF); // mask is unsupported
		if( outputCounter == exportIndex )
		{
			colorOutputIndex = m;
			break;
		}
		outputCounter++;
	}
	cemu_assert_debug(colorOutputIndex != -1); // real outputs and outputs defined via mask do not match up
	return colorOutputIndex;
}

void _remapUniformAccess(LatteDecompilerShaderContext* shaderContext, bool isRegisterUniform, uint32 kcacheBankId, uint32 uniformIndex)
{
	auto& list_uniformMapping = shaderContext->shader->list_remappedUniformEntries;
	for(uint32 i=0; i<list_uniformMapping.size(); i++)
	{
		LatteDecompilerRemappedUniformEntry_t* ufMapping = list_uniformMapping.data()+i;
		if( isRegisterUniform )
		{
			if( ufMapping->isRegister == true && ufMapping->index == uniformIndex )
			{
				return;
			}
		}
		else
		{
			if( ufMapping->isRegister == false && ufMapping->kcacheBankId == kcacheBankId && ufMapping->index == uniformIndex )
			{
				return;
			}
		}
	}
	// add new mapping
	LatteDecompilerRemappedUniformEntry_t newMapping = {0};
	if( isRegisterUniform )
	{
		newMapping.isRegister = true;
		newMapping.index = uniformIndex;
		newMapping.mappedIndex = (uint32)list_uniformMapping.size();
	}
	else
	{
		newMapping.isRegister = false;
		newMapping.kcacheBankId = kcacheBankId;
		newMapping.index = uniformIndex;
		newMapping.mappedIndex = (uint32)list_uniformMapping.size();
	}
	list_uniformMapping.emplace_back(newMapping);
}

/*
 * Returns true if the instruction takes integer operands or returns a integer value
 */
bool _isIntegerInstruction(const LatteDecompilerALUInstruction& aluInstruction)
{
	if (aluInstruction.isOP3 == false)
	{
		// OP2
		switch (aluInstruction.opcode)
		{
		case ALU_OP2_INST_ADD:
		case ALU_OP2_INST_MUL:
		case ALU_OP2_INST_MUL_IEEE:
		case ALU_OP2_INST_MAX:
		case ALU_OP2_INST_MIN:
		case ALU_OP2_INST_FLOOR:
		case ALU_OP2_INST_FRACT:
		case ALU_OP2_INST_TRUNC:
		case ALU_OP2_INST_MOV:
		case ALU_OP2_INST_NOP:
		case ALU_OP2_INST_DOT4:
		case ALU_OP2_INST_DOT4_IEEE:
		case ALU_OP2_INST_CUBE:
		case ALU_OP2_INST_EXP_IEEE:
		case ALU_OP2_INST_LOG_CLAMPED:
		case ALU_OP2_INST_LOG_IEEE:
		case ALU_OP2_INST_SQRT_IEEE:
		case ALU_OP2_INST_SIN:
		case ALU_OP2_INST_COS:
		case ALU_OP2_INST_RNDNE:
		case ALU_OP2_INST_MAX_DX10:
		case ALU_OP2_INST_MIN_DX10:
		case ALU_OP2_INST_SETGT:
		case ALU_OP2_INST_SETGE:
		case ALU_OP2_INST_SETNE:
		case ALU_OP2_INST_SETE:
		case ALU_OP2_INST_PRED_SETE:
		case ALU_OP2_INST_PRED_SETGT:
		case ALU_OP2_INST_PRED_SETGE:
		case ALU_OP2_INST_PRED_SETNE:
		case ALU_OP2_INST_KILLE:
		case ALU_OP2_INST_KILLGT:
		case ALU_OP2_INST_KILLGE:
		case ALU_OP2_INST_RECIP_CLAMPED:
		case ALU_OP2_INST_RECIP_FF:
		case ALU_OP2_INST_RECIP_IEEE:
		case ALU_OP2_INST_RECIPSQRT_CLAMPED:
		case ALU_OP2_INST_RECIPSQRT_FF:
		case ALU_OP2_INST_RECIPSQRT_IEEE:
			return false;
		case ALU_OP2_INST_FLT_TO_INT:
		case ALU_OP2_INST_INT_TO_FLOAT:
		case ALU_OP2_INST_UINT_TO_FLOAT:
		case ALU_OP2_INST_ASHR_INT:
		case ALU_OP2_INST_LSHR_INT:
		case ALU_OP2_INST_LSHL_INT:
		case ALU_OP2_INST_MULLO_INT:
		case ALU_OP2_INST_MULLO_UINT:
		case ALU_OP2_INST_FLT_TO_UINT:
		case ALU_OP2_INST_AND_INT:
		case ALU_OP2_INST_OR_INT:
		case ALU_OP2_INST_XOR_INT:
		case ALU_OP2_INST_NOT_INT:
		case ALU_OP2_INST_ADD_INT:
		case ALU_OP2_INST_SUB_INT:
		case ALU_OP2_INST_MAX_INT:
		case ALU_OP2_INST_MIN_INT:
		case ALU_OP2_INST_MAX_UINT:
		case ALU_OP2_INST_MIN_UINT:
		case ALU_OP2_INST_SETE_INT:
		case ALU_OP2_INST_SETGT_INT:
		case ALU_OP2_INST_SETGE_INT:
		case ALU_OP2_INST_SETNE_INT:
		case ALU_OP2_INST_SETGT_UINT:
		case ALU_OP2_INST_SETGE_UINT:
		case ALU_OP2_INST_PRED_SETE_INT:
		case ALU_OP2_INST_PRED_SETGT_INT:
		case ALU_OP2_INST_PRED_SETGE_INT:
		case ALU_OP2_INST_PRED_SETNE_INT:
		case ALU_OP2_INST_KILLE_INT:
		case ALU_OP2_INST_KILLGT_INT:
		case ALU_OP2_INST_KILLNE_INT:
		case ALU_OP2_INST_MOVA_FLOOR:
		case ALU_OP2_INST_MOVA_INT:
			return true;
		// these return an integer result but are usually used only for conditionals
		case ALU_OP2_INST_SETE_DX10:
		case ALU_OP2_INST_SETGT_DX10:
		case ALU_OP2_INST_SETGE_DX10:
		case ALU_OP2_INST_SETNE_DX10:
			return true;
		default:
#ifdef CEMU_DEBUG_ASSERT
			debug_printf("_isIntegerInstruction(): OP3=%s opcode=%02x\n", aluInstruction.isOP3 ? "true" : "false", aluInstruction.opcode);
			cemu_assert_debug(false);
#endif
			break;
		}
	}
	else
	{
		// OP3
		switch (aluInstruction.opcode)
		{
		case ALU_OP3_INST_MULADD:
		case ALU_OP3_INST_MULADD_D2:
		case ALU_OP3_INST_MULADD_M2:
		case ALU_OP3_INST_MULADD_M4:
		case ALU_OP3_INST_MULADD_IEEE:
		case ALU_OP3_INST_CMOVE:
		case ALU_OP3_INST_CMOVGT:
		case ALU_OP3_INST_CMOVGE:
			return false;
		case ALU_OP3_INST_CNDE_INT:
		case ALU_OP3_INST_CNDGT_INT:
		case ALU_OP3_INST_CMOVGE_INT:
			return true;
		default:
#ifdef CEMU_DEBUG_ASSERT
			debug_printf("_isIntegerInstruction(): OP3=%s opcode=%02x\n", aluInstruction.isOP3?"true":"false", aluInstruction.opcode);
#endif
			break;
		}
	}
	return false;
}

/*
 * Analyze ALU CF instruction and all instructions within the ALU clause
 */
void LatteDecompiler_analyzeALUClause(LatteDecompilerShaderContext* shaderContext, LatteDecompilerCFInstruction* cfInstruction)
{
	// check if this shader has any clause that potentially modifies the pixel execution state
	if( cfInstruction->type == GPU7_CF_INST_ALU_PUSH_BEFORE || cfInstruction->type == GPU7_CF_INST_ALU_POP_AFTER || cfInstruction->type == GPU7_CF_INST_ALU_POP2_AFTER || cfInstruction->type == GPU7_CF_INST_ALU_BREAK || cfInstruction->type == GPU7_CF_INST_ALU_ELSE_AFTER )
	{
		shaderContext->analyzer.modifiesPixelActiveState = true;
	}
	// analyze ALU instructions
	for(auto& aluInstruction : cfInstruction->instructionsALU)
	{
		// ignore NOP instruction
		if( !aluInstruction.isOP3 && aluInstruction.opcode == ALU_OP2_INST_NOP )
			continue;
		// check for CUBE instruction
		if( !aluInstruction.isOP3 && aluInstruction.opcode == ALU_OP2_INST_CUBE )
		{
			shaderContext->analyzer.hasRedcCUBE = true;
		}
		// check for integer instruction
		if (_isIntegerInstruction(aluInstruction))
			shaderContext->analyzer.usesIntegerValues = true;
		// process all available operands (inputs)
		for(sint32 f=0; f<3; f++)
		{
			// check input for uniform access
			if( aluInstruction.sourceOperand[f].sel == 0xFFFFFFFF )
				continue; // source operand not set/used
			// about uniform register and buffer access tracking:
			// for absolute indices we can determine a maximum size that is accessed
			// relative accesses are tricky because the upper bound of accessed indices is unknown
			// worst case we have to load the full file (256 * 16 byte entries) or for buffers an arbitrary upper bound (64KB in our case)
			if( GPU7_ALU_SRC_IS_CFILE(aluInstruction.sourceOperand[f].sel) )
			{
				if (aluInstruction.sourceOperand[f].rel)
				{
					shaderContext->analyzer.uniformRegisterAccessTracker.TrackAccess(GPU7_ALU_SRC_GET_CFILE_INDEX(aluInstruction.sourceOperand[f].sel), true);
				}
				else
				{
					_remapUniformAccess(shaderContext, true, 0, GPU7_ALU_SRC_GET_CFILE_INDEX(aluInstruction.sourceOperand[f].sel));
					shaderContext->analyzer.uniformRegisterAccessTracker.TrackAccess(GPU7_ALU_SRC_GET_CFILE_INDEX(aluInstruction.sourceOperand[f].sel), false);
				}
			}
			else if( GPU7_ALU_SRC_IS_CBANK0(aluInstruction.sourceOperand[f].sel) )
			{
				// uniform bank 0 (uniform buffer with index cfInstruction->cBank0Index)
				uint32 uniformBufferIndex = cfInstruction->cBank0Index;
				cemu_assert(uniformBufferIndex < LATTE_NUM_MAX_UNIFORM_BUFFERS);
				uint32 offset = GPU7_ALU_SRC_GET_CBANK0_INDEX(aluInstruction.sourceOperand[f].sel)+cfInstruction->cBank0AddrBase;
				_remapUniformAccess(shaderContext, false, uniformBufferIndex, offset);
				shaderContext->analyzer.uniformBufferAccessTracker[uniformBufferIndex].TrackAccess(offset, aluInstruction.sourceOperand[f].rel);
			}
			else if( GPU7_ALU_SRC_IS_CBANK1(aluInstruction.sourceOperand[f].sel) )
			{
				// uniform bank 1 (uniform buffer with index cfInstruction->cBank1Index)
				uint32 uniformBufferIndex = cfInstruction->cBank1Index;
				cemu_assert(uniformBufferIndex < LATTE_NUM_MAX_UNIFORM_BUFFERS);
				uint32 offset = GPU7_ALU_SRC_GET_CBANK1_INDEX(aluInstruction.sourceOperand[f].sel)+cfInstruction->cBank1AddrBase;
				_remapUniformAccess(shaderContext, false, uniformBufferIndex, offset);
				shaderContext->analyzer.uniformBufferAccessTracker[uniformBufferIndex].TrackAccess(offset, aluInstruction.sourceOperand[f].rel);
			}
			else if( GPU7_ALU_SRC_IS_GPR(aluInstruction.sourceOperand[f].sel) )
			{
				sint32 gprIndex = GPU7_ALU_SRC_GET_GPR_INDEX(aluInstruction.sourceOperand[f].sel);
				shaderContext->analyzer.gprUseMask[gprIndex/8] |= (1<<(gprIndex%8));
				if( aluInstruction.sourceOperand[f].rel != 0 )
				{
					// if indexed register access is used, all possibly referenced registers are stored to a separate array at the beginning of the group
					shaderContext->analyzer.usesRelativeGPRRead = true;
					continue;
				}

			}
		}
		if( aluInstruction.destRel != 0 )
			shaderContext->analyzer.usesRelativeGPRWrite = true;
		shaderContext->analyzer.gprUseMask[aluInstruction.destGpr/8] |= (1<<(aluInstruction.destGpr%8));
	}
}

// analyze TEX CF instruction and all instructions within the TEX clause
void LatteDecompiler_analyzeTEXClause(LatteDecompilerShaderContext* shaderContext, LatteDecompilerCFInstruction* cfInstruction)
{
	LatteDecompilerShader* shader = shaderContext->shader;
	for(auto& texInstruction : cfInstruction->instructionsTEX)
	{
		if( texInstruction.opcode == GPU7_TEX_INST_SAMPLE ||
			texInstruction.opcode == GPU7_TEX_INST_SAMPLE_L ||
			texInstruction.opcode == GPU7_TEX_INST_SAMPLE_LB ||
			texInstruction.opcode == GPU7_TEX_INST_SAMPLE_LZ ||
			texInstruction.opcode == GPU7_TEX_INST_SAMPLE_C ||
			texInstruction.opcode == GPU7_TEX_INST_SAMPLE_C_L ||
			texInstruction.opcode == GPU7_TEX_INST_SAMPLE_C_LZ ||
			texInstruction.opcode == GPU7_TEX_INST_FETCH4 ||
			texInstruction.opcode == GPU7_TEX_INST_SAMPLE_G ||
			texInstruction.opcode == GPU7_TEX_INST_LD )
		{
			if (texInstruction.textureFetch.textureIndex < 0 || texInstruction.textureFetch.textureIndex >= LATTE_NUM_MAX_TEX_UNITS)
			{
				cemuLog_logDebug(LogType::Force, "Shader {:16x} has out of bounds texture access (texture {})", shaderContext->shader->baseHash, (sint32)texInstruction.textureFetch.textureIndex);
				continue;
			}
			if( texInstruction.textureFetch.samplerIndex < 0 || texInstruction.textureFetch.samplerIndex >= 0x12 )
				cemu_assert_debug(false);
			if(shaderContext->output->textureUnitMask[texInstruction.textureFetch.textureIndex] && shader->textureUnitSamplerAssignment[texInstruction.textureFetch.textureIndex] != texInstruction.textureFetch.samplerIndex && shader->textureUnitSamplerAssignment[texInstruction.textureFetch.textureIndex] != LATTE_DECOMPILER_SAMPLER_NONE )
			{
				cemu_assert_debug(false);
			}
			shaderContext->output->textureUnitMask[texInstruction.textureFetch.textureIndex] = true;
			shader->textureUnitSamplerAssignment[texInstruction.textureFetch.textureIndex] = texInstruction.textureFetch.samplerIndex;
			if( texInstruction.opcode == GPU7_TEX_INST_SAMPLE_C || texInstruction.opcode == GPU7_TEX_INST_SAMPLE_C_L || texInstruction.opcode == GPU7_TEX_INST_SAMPLE_C_LZ)
				shader->textureUsesDepthCompare[texInstruction.textureFetch.textureIndex] = true;

			bool useTexelCoords = false;
			if (texInstruction.opcode == GPU7_TEX_INST_SAMPLE && (texInstruction.textureFetch.unnormalized[0] && texInstruction.textureFetch.unnormalized[1] && texInstruction.textureFetch.unnormalized[2] && texInstruction.textureFetch.unnormalized[3]))
				useTexelCoords = true;
			else if (texInstruction.opcode == GPU7_TEX_INST_LD)
				useTexelCoords = true;
			else if ((texInstruction.opcode == GPU7_TEX_INST_SAMPLE || texInstruction.opcode == GPU7_TEX_INST_SAMPLE_L ||
			          texInstruction.opcode == GPU7_TEX_INST_SAMPLE_LZ) &&
			         (texInstruction.textureFetch.offsetX != 0 || texInstruction.textureFetch.offsetY != 0))
				useTexelCoords = true;
			if (useTexelCoords)
			{
				shaderContext->analyzer.texUnitUsesTexelCoordinates.set(texInstruction.textureFetch.textureIndex);
			}
		}
		else if( texInstruction.opcode == GPU7_TEX_INST_GET_COMP_TEX_LOD || texInstruction.opcode == GPU7_TEX_INST_GET_TEXTURE_RESINFO )
		{
			if( texInstruction.textureFetch.textureIndex < 0 || texInstruction.textureFetch.textureIndex >= LATTE_NUM_MAX_TEX_UNITS )
				debugBreakpoint();
			if( texInstruction.textureFetch.samplerIndex != 0 )
				debugBreakpoint(); // sampler is ignored and should be 0
			shaderContext->output->textureUnitMask[texInstruction.textureFetch.textureIndex] = true;
			if (texInstruction.opcode == GPU7_TEX_INST_GET_TEXTURE_RESINFO)
				shaderContext->analyzer.texUnitUsesTexelCoordinates.set(texInstruction.textureFetch.textureIndex);
		}
		else if( texInstruction.opcode == GPU7_TEX_INST_SET_CUBEMAP_INDEX )
		{
			// PAINTSPLASH: the index variable is declared for this unit even when the bound texture is no cube map
			// (the hardware then ignores the index; a head-start state may pair the program with such a texture)
			if (texInstruction.textureFetch.textureIndex >= 0 && texInstruction.textureFetch.textureIndex < LATTE_NUM_MAX_TEX_UNITS)
				shaderContext->analyzer.texUnitSetsCubeMapIndex.set(texInstruction.textureFetch.textureIndex);
		}
		else if (texInstruction.opcode == GPU7_TEX_INST_GET_GRADIENTS_H || texInstruction.opcode == GPU7_TEX_INST_GET_GRADIENTS_V)
		{
			// no analysis required
		}
		else if (texInstruction.opcode == GPU7_TEX_INST_SET_GRADIENTS_H || texInstruction.opcode == GPU7_TEX_INST_SET_GRADIENTS_V)
		{
			shaderContext->analyzer.hasGradientLookup = true;
		}
		else if( texInstruction.opcode == GPU7_TEX_INST_VFETCH )
		{
			// VFETCH is used to access uniform buffers dynamically
			if( texInstruction.textureFetch.textureIndex >= 0x80 && texInstruction.textureFetch.textureIndex <= 0x8F )
			{
				uint32 uniformBufferIndex = texInstruction.textureFetch.textureIndex - 0x80;
				shaderContext->analyzer.uniformBufferAccessTracker[uniformBufferIndex].TrackAccess(0, true);
			}
			else if( texInstruction.textureFetch.textureIndex == 0x9F && shader->shaderType == LatteConst::ShaderType::Geometry )
			{
				// instruction to read geometry shader input from ringbuffer
			}
			else
				debugBreakpoint();
		}
		else if (texInstruction.opcode == GPU7_TEX_INST_MEM)
		{
			// SSBO access
			shaderContext->analyzer.hasSSBORead = true;
		}
		else
			debugBreakpoint();
		// mark read and written registers as used
		if(texInstruction.dstGpr < LATTE_NUM_GPR)
			shaderContext->analyzer.gprUseMask[texInstruction.dstGpr/8] |= (1<<(texInstruction.dstGpr%8));
		if(texInstruction.srcGpr < LATTE_NUM_GPR)
			shaderContext->analyzer.gprUseMask[texInstruction.srcGpr/8] |= (1<<(texInstruction.srcGpr%8));
	}
}

/*
 * Analyze export CF instruction
 */
void LatteDecompiler_analyzeExport(LatteDecompilerShaderContext* shaderContext, LatteDecompilerCFInstruction* cfInstruction)
{
	LatteDecompilerShader* shader = shaderContext->shader;
	if( shader->shaderType == LatteConst::ShaderType::Pixel )
	{
		if (cfInstruction->exportType == 0 && cfInstruction->exportArrayBase < 8)
		{
			// remember color outputs that are written
			for(uint32 i=0; i<(cfInstruction->exportBurstCount+1); i++)
			{
				sint32 colorOutputIndex = LatteDecompiler_getColorOutputIndexFromExportIndex(shaderContext, cfInstruction->exportArrayBase+i);
				shader->pixelColorOutputMask |= (1<<colorOutputIndex);
			}
		}
		else if (cfInstruction->exportType == 0 && cfInstruction->exportArrayBase == 61)
		{
			// Only check for depth buffer mask on Metal, as its not in the PS hash on other backends
			if (g_renderer->GetType() != RendererAPI::Metal || LatteMRT::GetActiveDepthBufferMask(*shaderContext->contextRegistersNew))
				shader->depthMask = true;
		}
		else
			debugBreakpoint();
	}
	else if (shader->shaderType == LatteConst::ShaderType::Vertex)
	{
		if (cfInstruction->exportType == 2 && cfInstruction->exportArrayBase < 32)
		{
			shaderContext->shader->outputParameterMask |= (1<<cfInstruction->exportArrayBase);
		}
		else if (cfInstruction->exportType == 1 && cfInstruction->exportArrayBase == GPU7_DECOMPILER_CF_EXPORT_POINT_SIZE)
		{
			shaderContext->analyzer.writesPointSize = true;
		}
	}
	// mark input GPRs as used
	for(uint32 i=0; i<(cfInstruction->exportBurstCount+1); i++)
	{
		shaderContext->analyzer.gprUseMask[(cfInstruction->exportSourceGPR+i)/8] |= (1<<((cfInstruction->exportSourceGPR+i)%8));
	}
}

void LatteDecompiler_analyzeSubroutine(LatteDecompilerShaderContext* shaderContext, uint32 cfAddr)
{
	// analyze CF and clauses up to RET statement

	// todo - find cfInstruction index from cfAddr
	cemu_assert_debug(false);

	for(auto& cfInstruction : shaderContext->cfInstructions)
	{
		if (cfInstruction.type == GPU7_CF_INST_ALU || cfInstruction.type == GPU7_CF_INST_ALU_PUSH_BEFORE || cfInstruction.type == GPU7_CF_INST_ALU_POP_AFTER || cfInstruction.type == GPU7_CF_INST_ALU_POP2_AFTER || cfInstruction.type == GPU7_CF_INST_ALU_BREAK || cfInstruction.type == GPU7_CF_INST_ALU_ELSE_AFTER)
		{
			LatteDecompiler_analyzeALUClause(shaderContext, &cfInstruction);
		}
		else if (cfInstruction.type == GPU7_CF_INST_TEX)
		{
			LatteDecompiler_analyzeTEXClause(shaderContext, &cfInstruction);
		}
		else if (cfInstruction.type == GPU7_CF_INST_EXPORT || cfInstruction.type == GPU7_CF_INST_EXPORT_DONE)
		{
			LatteDecompiler_analyzeExport(shaderContext, &cfInstruction);
		}
		else if (cfInstruction.type == GPU7_CF_INST_ELSE || cfInstruction.type == GPU7_CF_INST_POP)
		{
			shaderContext->analyzer.modifiesPixelActiveState = true;
		}
		else if (cfInstruction.type == GPU7_CF_INST_LOOP_START_DX10 || cfInstruction.type == GPU7_CF_INST_LOOP_END ||
				 cfInstruction.type == GPU7_CF_INST_LOOP_START_NO_AL)
		{
			shaderContext->analyzer.modifiesPixelActiveState = true;
		}
		else if (cfInstruction.type == GPU7_CF_INST_LOOP_BREAK)
		{
			shaderContext->analyzer.modifiesPixelActiveState = true;
		}
		else if (cfInstruction.type == GPU7_CF_INST_EMIT_VERTEX)
		{
			// nothing to analyze
		}
		else if (cfInstruction.type == GPU7_CF_INST_CALL)
		{
			cemu_assert_debug(false); // CALLs inside subroutines are still todo
		}
		else
		{
			cemu_assert_unimplemented();
		}
	}
}

namespace LatteDecompiler
{
	void _initTextureBindingPointsGL(LatteDecompilerShaderContext* decompilerContext)
	{
		// for OpenGL we use the relative texture unit index
		sint8 bindingBase = 0;
		if (decompilerContext->shaderType == LatteConst::ShaderType::Vertex)
			bindingBase = LATTE_CEMU_VS_TEX_UNIT_BASE;
		else if (decompilerContext->shaderType == LatteConst::ShaderType::Geometry)
			bindingBase = LATTE_CEMU_GS_TEX_UNIT_BASE;
		else if (decompilerContext->shaderType == LatteConst::ShaderType::Pixel)
			bindingBase = LATTE_CEMU_PS_TEX_UNIT_BASE;

		for (sint32 i = 0; i < LATTE_NUM_MAX_TEX_UNITS; i++)
		{
			if (!decompilerContext->output->textureUnitMask[i])
				continue;
			decompilerContext->output->resourceMappingGL.textureUnitToBindingPoint[i] = bindingBase + i;
		}
	}

	void _initTextureBindingPointsVK(LatteDecompilerShaderContext* decompilerContext)
	{
		// for Vulkan we use consecutive indices
		decompilerContext->output->resourceMappingVK.textureUnitBaseBindingPoint = decompilerContext->currentBindingPointVK;
		sint32 relBindingPointIndex = 0;
		for (sint32 i = 0; i < LATTE_NUM_MAX_TEX_UNITS; i++)
		{
			if (!decompilerContext->output->textureUnitMask[i])
				continue;
			decompilerContext->output->resourceMappingVK.textureUnitToBindingPoint[i] = decompilerContext->currentBindingPointVK;
			decompilerContext->output->resourceMappingVK.relBindingPointToRelTextureUnit[relBindingPointIndex] = i;
			relBindingPointIndex++;
			decompilerContext->output->resourceMappingVK.textureUnitCount++;
			decompilerContext->currentBindingPointVK++;
		}
		if (relBindingPointIndex==0)
			decompilerContext->output->resourceMappingVK.textureUnitBaseBindingPoint = -1;
	}

#ifdef ENABLE_METAL
	void _initTextureBindingPointsMTL(LatteDecompilerShaderContext* decompilerContext)
	{
		decompilerContext->output->resourceMappingMTL.textureUnitBaseBindingPoint = decompilerContext->currentTextureBindingPointMTL;
		sint32 relBindingPointIndex = 0;
		for (sint32 i = 0; i < LATTE_NUM_MAX_TEX_UNITS; i++)
		{
			if (!decompilerContext->output->textureUnitMask[i] || decompilerContext->shader->textureRenderTargetIndex[i] != 255)
				continue;
			decompilerContext->output->resourceMappingMTL.textureUnitToBindingPoint[i] = decompilerContext->currentTextureBindingPointMTL;
			decompilerContext->output->resourceMappingMTL.relBindingPointToRelTextureUnit[relBindingPointIndex] = i;
			relBindingPointIndex++;
			decompilerContext->output->resourceMappingMTL.textureUnitCount++;
			decompilerContext->currentTextureBindingPointMTL++;
		}
		if (relBindingPointIndex==0)
			decompilerContext->output->resourceMappingMTL.textureUnitBaseBindingPoint = -1;
	}
#endif

	void _initHasUniformVarBlock(LatteDecompilerShaderContext* decompilerContext)
	{
		decompilerContext->hasUniformVarBlock = false;
		if (decompilerContext->shader->uniformMode == LATTE_DECOMPILER_UNIFORM_MODE_REMAPPED)
			decompilerContext->hasUniformVarBlock = true;
		else if (decompilerContext->shader->uniformMode == LATTE_DECOMPILER_UNIFORM_MODE_FULL_CFILE)
			decompilerContext->hasUniformVarBlock = true;

		bool hasAnyViewportScaleDisabled =
			!decompilerContext->contextRegistersNew->PA_CL_VTE_CNTL.get_VPORT_X_SCALE_ENA() ||
			!decompilerContext->contextRegistersNew->PA_CL_VTE_CNTL.get_VPORT_Y_SCALE_ENA() ||
			!decompilerContext->contextRegistersNew->PA_CL_VTE_CNTL.get_VPORT_Z_SCALE_ENA();
		// we currently only support all on/off. Individual component scaling is not supported
		cemu_assert_debug(decompilerContext->contextRegistersNew->PA_CL_VTE_CNTL.get_VPORT_X_SCALE_ENA() == !hasAnyViewportScaleDisabled);
		cemu_assert_debug(decompilerContext->contextRegistersNew->PA_CL_VTE_CNTL.get_VPORT_Y_SCALE_ENA() == !hasAnyViewportScaleDisabled);
		cemu_assert_debug(decompilerContext->contextRegistersNew->PA_CL_VTE_CNTL.get_VPORT_Z_SCALE_ENA() == !hasAnyViewportScaleDisabled);
		cemu_assert_debug(decompilerContext->contextRegistersNew->PA_CL_VTE_CNTL.get_VPORT_X_OFFSET_ENA() == !hasAnyViewportScaleDisabled);
		cemu_assert_debug(decompilerContext->contextRegistersNew->PA_CL_VTE_CNTL.get_VPORT_Y_OFFSET_ENA() == !hasAnyViewportScaleDisabled);
		cemu_assert_debug(decompilerContext->contextRegistersNew->PA_CL_VTE_CNTL.get_VPORT_Z_OFFSET_ENA() == !hasAnyViewportScaleDisabled);

		if (decompilerContext->shaderType == LatteConst::ShaderType::Vertex && hasAnyViewportScaleDisabled)
			decompilerContext->hasUniformVarBlock = true; // uf_windowSpaceToClipSpaceTransform
		bool alphaTestEnable = decompilerContext->contextRegistersNew->SX_ALPHA_TEST_CONTROL.get_ALPHA_TEST_ENABLE();
		if (decompilerContext->shaderType == LatteConst::ShaderType::Pixel && alphaTestEnable != 0)
			decompilerContext->hasUniformVarBlock = true; // uf_alphaTestRef
		if (decompilerContext->shaderType == LatteConst::ShaderType::Pixel && decompilerContext->analyzer.hasFragCoordAccess)
			decompilerContext->hasUniformVarBlock = true; // uf_fragCoordScale
		if (decompilerContext->shaderType == LatteConst::ShaderType::Vertex && decompilerContext->analyzer.outputPointSize && decompilerContext->analyzer.writesPointSize == false)
			decompilerContext->hasUniformVarBlock = true; // uf_pointSize
		if (decompilerContext->shaderType == LatteConst::ShaderType::Geometry && decompilerContext->analyzer.outputPointSize && decompilerContext->analyzer.writesPointSize == false)
			decompilerContext->hasUniformVarBlock = true; // uf_pointSize
		if (decompilerContext->analyzer.useSSBOForStreamout &&
			(decompilerContext->shaderType == LatteConst::ShaderType::Vertex && !decompilerContext->options->usesGeometryShader) ||
			(decompilerContext->shaderType == LatteConst::ShaderType::Geometry))
		{
			decompilerContext->hasUniformVarBlock = true; // uf_verticesPerInstance and uf_streamoutBufferBase*
		}
#ifdef ENABLE_METAL
		if (g_renderer->GetType() == RendererAPI::Metal)
		{
			if (static_cast<MetalRenderer*>(g_renderer.get())->SupportsFramebufferFetch())
			{
				for (sint32 t = 0; t < LATTE_NUM_MAX_TEX_UNITS; t++)
				{
					if (decompilerContext->shader->textureRenderTargetIndex[t] != 255)
						decompilerContext->hasUniformVarBlock = true; // framebufferFetchSize
				}
			}
            bool usesGeometryShader = UseGeometryShader(*decompilerContext->contextRegistersNew, decompilerContext->options->usesGeometryShader);

		    if (decompilerContext->shaderType == LatteConst::ShaderType::Vertex && usesGeometryShader)
				decompilerContext->hasUniformVarBlock = true; // uf_verticesPerInstance
		}
#endif
	}

	void _initUniformBindingPoints(LatteDecompilerShaderContext* decompilerContext)
	{
		// check if uniform vars block has at least one variable
		_initHasUniformVarBlock(decompilerContext);

		for (sint32 t = 0; t < LATTE_NUM_MAX_TEX_UNITS; t++)
		{
			if (decompilerContext->analyzer.texUnitUsesTexelCoordinates.test(t) == false)
				continue;
			decompilerContext->hasUniformVarBlock = true; // uf_tex%dScale
		}
		// assign binding point to uniform var block
		if (decompilerContext->hasUniformVarBlock)
		{
			decompilerContext->output->resourceMappingVK.uniformVarsBufferBindingPoint = decompilerContext->currentBindingPointVK;
			decompilerContext->currentBindingPointVK++;
			decompilerContext->output->resourceMappingMTL.uniformVarsBufferBindingPoint = decompilerContext->currentBufferBindingPointMTL;
			decompilerContext->currentBufferBindingPointMTL++;
		}
		else if (decompilerContext->shaderType == LatteConst::ShaderType::Pixel) // compatibility workaround to keep binding indices the same with existing gfx pack shader replacements, we now only emit uf_fragCoord when needed and it can lead to hasUniformVarBlock being false
		{
			decompilerContext->currentBindingPointVK++;
			decompilerContext->currentBufferBindingPointMTL++;
		}
		// assign binding points to uniform buffers
		if (decompilerContext->shader->uniformMode == LATTE_DECOMPILER_UNIFORM_MODE_FULL_CBANK)
		{
			// for Vulkan we use consecutive indices
			for (uint32 i = 0; i < LATTE_NUM_MAX_UNIFORM_BUFFERS; i++)
			{
				if (!decompilerContext->analyzer.uniformBufferAccessTracker[i].HasAccess())
					continue;
				sint32 uniformBindingPoint = i;
				if (decompilerContext->shaderType == LatteConst::ShaderType::Geometry)
					uniformBindingPoint += 64;
				else if (decompilerContext->shaderType == LatteConst::ShaderType::Vertex)
					uniformBindingPoint += 0;
				else if (decompilerContext->shaderType == LatteConst::ShaderType::Pixel)
					uniformBindingPoint += 32;

				decompilerContext->output->resourceMappingVK.uniformBuffersBindingPoint[i] = decompilerContext->currentBindingPointVK;
				decompilerContext->currentBindingPointVK++;
				decompilerContext->output->resourceMappingMTL.uniformBuffersBindingPoint[i] = decompilerContext->currentBufferBindingPointMTL;
				decompilerContext->currentBufferBindingPointMTL++;
			}
			// for OpenGL we use the relative buffer index
			for (uint32 i = 0; i < LATTE_NUM_MAX_UNIFORM_BUFFERS; i++)
			{
				if (!decompilerContext->analyzer.uniformBufferAccessTracker[i].HasAccess())
					continue;
				sint32 uniformBindingPoint = i;
				if (decompilerContext->shaderType == LatteConst::ShaderType::Geometry)
					uniformBindingPoint += 64;
				else if (decompilerContext->shaderType == LatteConst::ShaderType::Vertex)
					uniformBindingPoint += 0;
				else if (decompilerContext->shaderType == LatteConst::ShaderType::Pixel)
					uniformBindingPoint += 32;
				decompilerContext->output->resourceMappingGL.uniformBuffersBindingPoint[i] = uniformBindingPoint;
			}
		}
		// shader storage buffer for alternative transform feedback path
		if (decompilerContext->analyzer.useSSBOForStreamout)
		{
			decompilerContext->output->resourceMappingVK.tfStorageBindingPoint = decompilerContext->currentBindingPointVK;
			decompilerContext->currentBindingPointVK++;
			decompilerContext->output->resourceMappingMTL.tfStorageBindingPoint = decompilerContext->currentBufferBindingPointMTL;
			decompilerContext->currentBufferBindingPointMTL++;
		}
	}

	void _initAttributeBindingPoints(LatteDecompilerShaderContext* decompilerContext)
	{
		if (decompilerContext->shaderType != LatteConst::ShaderType::Vertex)
			return;
		// create input attribute binding mapping
		// OpenGL and Vulkan use consecutive indices starting at 0
		sint8 bindingIndex = 0;
		for (sint32 i = 0; i < LATTE_NUM_MAX_ATTRIBUTE_LOCATIONS; i++)
		{
			if (decompilerContext->analyzer.inputAttributSemanticMask[i])
			{
				decompilerContext->output->resourceMappingGL.attributeMapping[i] = bindingIndex;
				decompilerContext->output->resourceMappingVK.attributeMapping[i] = bindingIndex;
				decompilerContext->output->resourceMappingMTL.attributeMapping[i] = bindingIndex;
				bindingIndex++;
			}
		}
	}

}

/*
 * Analyze the shader program
 * This will help to determine:
 * 1) Uniform usage
 * 2) Texture usage
 * 3) Data types
 * 4) CF stack and execution flow
 */
void LatteDecompiler_analyze(LatteDecompilerShaderContext* shaderContext, LatteDecompilerShader* shader)
{
	// analyze render state
	shaderContext->analyzer.isPointsPrimitive = shaderContext->contextRegistersNew->VGT_PRIMITIVE_TYPE.get_PRIMITIVE_MODE() == Latte::LATTE_VGT_PRIMITIVE_TYPE::E_PRIMITIVE_TYPE::POINTS;
	shaderContext->analyzer.hasStreamoutEnable = shaderContext->contextRegisters[mmVGT_STRMOUT_EN] != 0; // set if the shader is used for transform feedback operations
	if (shaderContext->shaderType == LatteConst::ShaderType::Vertex && !shaderContext->options->usesGeometryShader)
		shaderContext->analyzer.outputPointSize = shaderContext->analyzer.isPointsPrimitive;
	else if (shaderContext->shaderType == LatteConst::ShaderType::Geometry)
	{
		uint32 gsOutPrimType = shaderContext->contextRegisters[mmVGT_GS_OUT_PRIM_TYPE];
		if (gsOutPrimType == 0) // points
			shaderContext->analyzer.outputPointSize = true;
	}
	// analyze input attributes for vertex/geometry shader
	if (shader->shaderType == LatteConst::ShaderType::Vertex || shader->shaderType == LatteConst::ShaderType::Geometry)
	{
		if(shaderContext->fetchShader)
		{
			LatteFetchShader* parsedFetchShader = shaderContext->fetchShader;
			for(auto& bufferGroup : parsedFetchShader->bufferGroups)
			{
				for (sint32 i = 0; i < bufferGroup.attribCount; i++)
				{
					uint8 semanticId = bufferGroup.attrib[i].semanticId;
					if (semanticId == 0xFF)
					{
						// unused attribute? Found in Hot Wheels: World's best driver
						continue;
					}
					cemu_assert_debug(semanticId < 0x80);
					shaderContext->analyzer.inputAttributSemanticMask[semanticId] = true;
				}
			}
		}
	}
	// list of subroutines (call destinations)
	std::vector<uint32> list_subroutineAddrs;
	// analyze CF and clauses
	for(auto& cfInstruction : shaderContext->cfInstructions)
	{
		if (cfInstruction.type == GPU7_CF_INST_ALU || cfInstruction.type == GPU7_CF_INST_ALU_PUSH_BEFORE || cfInstruction.type == GPU7_CF_INST_ALU_POP_AFTER || cfInstruction.type == GPU7_CF_INST_ALU_POP2_AFTER || cfInstruction.type == GPU7_CF_INST_ALU_BREAK || cfInstruction.type == GPU7_CF_INST_ALU_ELSE_AFTER)
		{
			LatteDecompiler_analyzeALUClause(shaderContext, &cfInstruction);
		}
		else if (cfInstruction.type == GPU7_CF_INST_TEX)
		{
			LatteDecompiler_analyzeTEXClause(shaderContext, &cfInstruction);
		}
		else if (cfInstruction.type == GPU7_CF_INST_EXPORT || cfInstruction.type == GPU7_CF_INST_EXPORT_DONE)
		{
			LatteDecompiler_analyzeExport(shaderContext, &cfInstruction);
		}
		else if (cfInstruction.type == GPU7_CF_INST_ELSE || cfInstruction.type == GPU7_CF_INST_POP)
		{
			shaderContext->analyzer.modifiesPixelActiveState = true;
		}
		else if (cfInstruction.type == GPU7_CF_INST_LOOP_START_DX10 || cfInstruction.type == GPU7_CF_INST_LOOP_END ||
				 cfInstruction.type == GPU7_CF_INST_LOOP_START_NO_AL)
		{
			shaderContext->analyzer.modifiesPixelActiveState = true;
			shaderContext->analyzer.hasLoops = true;
		}
		else if (cfInstruction.type == GPU7_CF_INST_LOOP_BREAK)
		{
			shaderContext->analyzer.modifiesPixelActiveState = true;
			shaderContext->analyzer.hasLoops = true;
		}
		else if (cfInstruction.type == GPU7_CF_INST_MEM_STREAM0_WRITE ||
			cfInstruction.type == GPU7_CF_INST_MEM_STREAM1_WRITE)
		{
			uint32 streamoutBufferIndex;
			if (cfInstruction.type == GPU7_CF_INST_MEM_STREAM0_WRITE)
				streamoutBufferIndex = 0;
			else if (cfInstruction.type == GPU7_CF_INST_MEM_STREAM1_WRITE)
				streamoutBufferIndex = 1;
			else
				cemu_assert_debug(false);
			shaderContext->analyzer.hasStreamoutWrite = true;
			cemu_assert(streamoutBufferIndex < shaderContext->output->streamoutBufferWriteMask.size());
			shaderContext->output->streamoutBufferWriteMask[streamoutBufferIndex] = true;
			uint32 vectorWriteSize = 0;
			for (sint32 f = 0; f < 4; f++)
			{
				if ((cfInstruction.memWriteCompMask & (1 << f)) != 0)
					vectorWriteSize = (f + 1) * 4;
				shaderContext->output->streamoutBufferStride[f] = shaderContext->contextRegisters[mmVGT_STRMOUT_VTX_STRIDE_0 + f * 4] << 2;
			}

			cemu_assert_debug((cfInstruction.exportArrayBase * 4 + vectorWriteSize) <= shaderContext->output->streamoutBufferStride[streamoutBufferIndex]);
		}
		else if (cfInstruction.type == GPU7_CF_INST_MEM_RING_WRITE)
		{
			// track number of parameters that are output (simplified by just tracking the offset of the last one)
			if (cfInstruction.memWriteElemSize != 3)
				debugBreakpoint();
			if (cfInstruction.exportBurstCount != 0 && cfInstruction.memWriteElemSize != 3)
			{
				debugBreakpoint();
			}
			uint32 dwordWriteCount = (cfInstruction.exportBurstCount + 1) * 4;
			uint32 numRingParameter = (cfInstruction.exportArrayBase + dwordWriteCount) / 4;
			shader->ringParameterCount = std::max(shader->ringParameterCount, numRingParameter);
			// mark input GPRs as used
			for (uint32 i = 0; i < (cfInstruction.exportBurstCount + 1); i++)
			{
				shaderContext->analyzer.gprUseMask[(cfInstruction.exportSourceGPR + i) / 8] |= (1 << ((cfInstruction.exportSourceGPR + i) % 8));
			}
		}
		else if (cfInstruction.type == GPU7_CF_INST_EMIT_VERTEX)
		{
			shaderContext->analyzer.numEmitVertex++;
		}
		else if (cfInstruction.type == GPU7_CF_INST_CALL)
		{
			// CALL instruction does not need analyzing
			// and subroutines are analyzed separately
		}
		else
			cemu_assert_unimplemented();
	}
	// analyze subroutines
	for (auto subroutineAddr : list_subroutineAddrs)
	{
		LatteDecompiler_analyzeSubroutine(shaderContext, subroutineAddr);
	}
	// decide which uniform mode to use
	bool hasAnyDynamicBufferAccess = false;
	bool hasAnyBufferAccess = false;
	for(auto& it : shaderContext->analyzer.uniformBufferAccessTracker)
	{
		if( it.HasRelativeAccess() )
			hasAnyDynamicBufferAccess = true;
		if( it.HasAccess() )
			hasAnyBufferAccess = true;
	}
	if (hasAnyDynamicBufferAccess)
	{
		shader->uniformMode = LATTE_DECOMPILER_UNIFORM_MODE_FULL_CBANK;
	}
	else if(shaderContext->analyzer.uniformRegisterAccessTracker.HasRelativeAccess() )
	{
		shader->uniformMode = LATTE_DECOMPILER_UNIFORM_MODE_FULL_CFILE;
	}
	else if(hasAnyBufferAccess || shaderContext->analyzer.uniformRegisterAccessTracker.HasAccess() )
	{
		shader->uniformMode = LATTE_DECOMPILER_UNIFORM_MODE_REMAPPED;
	}
	else
	{
		shader->uniformMode = LATTE_DECOMPILER_UNIFORM_MODE_NONE;
	}
	// generate compact list of uniform buffers (for faster access)
	cemu_assert_debug(shader->list_quickBufferList.empty());
	for (uint32 i = 0; i < LATTE_NUM_MAX_UNIFORM_BUFFERS; i++)
	{
		if( !shaderContext->analyzer.uniformBufferAccessTracker[i].HasAccess() )
			continue;
		LatteDecompilerShader::QuickBufferEntry entry;
		entry.index = i;
		entry.size = shaderContext->analyzer.uniformBufferAccessTracker[i].DetermineSize(shaderContext->shaderBaseHash, LATTE_GLSL_DYNAMIC_UNIFORM_BLOCK_SIZE) * 16;
		shader->list_quickBufferList.push_back(entry);
	}
	// get dimension of each used texture
	_LatteRegisterSetTextureUnit* texRegs = nullptr;
	if( shader->shaderType == LatteConst::ShaderType::Vertex )
		texRegs = shaderContext->contextRegistersNew->SQ_TEX_START_VS;
	else if( shader->shaderType == LatteConst::ShaderType::Pixel )
		texRegs = shaderContext->contextRegistersNew->SQ_TEX_START_PS;
	else if( shader->shaderType == LatteConst::ShaderType::Geometry )
		texRegs = shaderContext->contextRegistersNew->SQ_TEX_START_GS;

	for(sint32 i=0; i<LATTE_NUM_MAX_TEX_UNITS; i++)
	{
		if (!shaderContext->output->textureUnitMask[i])
		{
			// texture unit not used
			shader->textureUnitDim[i] = (Latte::E_DIM)0xFF;
			continue;
		}
		auto& texUnit = texRegs[i];
		auto dim = texUnit.word0.get_DIM();
		shader->textureUnitDim[i] = dim;
		if(dim == Latte::E_DIM::DIM_CUBEMAP)
			shaderContext->analyzer.hasCubeMapTexture = true;
		shader->textureIsIntegerFormat[i] = texUnit.word4.get_NUM_FORM_ALL() == Latte::LATTE_SQ_TEX_RESOURCE_WORD4_N::E_NUM_FORMAT_ALL::NUM_FORMAT_INT;
	}
	// generate list of used texture units
	shader->textureUnitListCount = 0;
	for (sint32 i = 0; i < LATTE_NUM_MAX_TEX_UNITS; i++)
	{
		if (shaderContext->output->textureUnitMask[i])
		{
			shader->textureUnitList[shader->textureUnitListCount] = i;
			shader->textureUnitListCount++;
		}
		shader->textureRenderTargetIndex[i] = 255;
	}
	// check if textures are used as render targets
	if (shader->shaderType == LatteConst::ShaderType::Pixel)
	{
		struct {
		    sint32 index;
		    MPTR physAddr;
			Latte::E_GX2SURFFMT format;
			Latte::E_HWTILEMODE tileMode;
		} colorBuffers[LATTE_NUM_COLOR_TARGET]{};

        uint8 colorBufferMask = LatteMRT::GetActiveColorBufferMask(shader, *shaderContext->contextRegistersNew);
        sint32 colorBufferCount = 0;
		for (sint32 i = 0; i < LATTE_NUM_COLOR_TARGET; i++)
        {
            auto& colorBuffer = colorBuffers[colorBufferCount];
            if (((colorBufferMask) & (1 << i)) == 0)
                continue; // color buffer not enabled

            uint32* colorBufferRegBase = shaderContext->contextRegisters + (mmCB_COLOR0_BASE + i);
           	uint32 regColorBufferBase = colorBufferRegBase[mmCB_COLOR0_BASE - mmCB_COLOR0_BASE] & 0xFFFFFF00; // the low 8 bits are ignored? How to Survive seems to rely on this

            uint32 regColorInfo = colorBufferRegBase[mmCB_COLOR0_INFO - mmCB_COLOR0_BASE];

           	MPTR colorBufferPhysMem = regColorBufferBase;
            Latte::E_HWTILEMODE colorBufferTileMode = (Latte::E_HWTILEMODE)((regColorInfo >> 8) & 0xF);

            Latte::E_GX2SURFFMT colorBufferFormat = LatteMRT::GetColorBufferFormat(i, *shaderContext->contextRegistersNew);

            colorBuffer = {i, colorBufferPhysMem, colorBufferFormat, colorBufferTileMode};
            colorBufferCount++;
        }

	    for (sint32 i = 0; i < shader->textureUnitListCount; i++)
        {
            sint32 textureIndex = shader->textureUnitList[i];
      		const auto& texRegister = texRegs[textureIndex];

      		// get physical address of texture data
      		MPTR physAddr = (texRegister.word2.get_BASE_ADDRESS() << 8);
      		if (physAddr == MPTR_NULL)
                continue; // invalid data

            auto tileMode = texRegister.word0.get_TILE_MODE();

            // Check for dimension
            auto dim = shader->textureUnitDim[textureIndex];
            // TODO: 2D arrays could be supported as well
            if (dim != Latte::E_DIM::DIM_2D)
                continue;

            // Check for mip level
            auto lastMip = texRegister.word5.get_LAST_LEVEL();
            // TODO: multiple mip levels could be supported as well
            if (lastMip != 0)
                continue;

            Latte::E_GX2SURFFMT format = LatteTexture_ReconstructGX2Format(texRegister.word1, texRegister.word4);

            // Check if the texture is used as render target
            for (sint32 j = 0; j < colorBufferCount; j++)
            {
                const auto& colorBuffer = colorBuffers[j];

                if (physAddr == colorBuffer.physAddr && format == colorBuffer.format && tileMode == colorBuffer.tileMode)
                {
                    shader->textureRenderTargetIndex[textureIndex] = colorBuffer.index;
                    break;
                }
            }
        }
	}
	// for geometry shaders check the copy shader for stream writes
	if (shader->shaderType == LatteConst::ShaderType::Geometry && shaderContext->parsedGSCopyShader->list_streamWrites.empty() == false)
	{
		shaderContext->analyzer.hasStreamoutWrite = true;
		if (shaderContext->contextRegisters[mmVGT_STRMOUT_EN] != 0)
			shaderContext->analyzer.hasStreamoutEnable = true;
		for (auto& it : shaderContext->parsedGSCopyShader->list_streamWrites)
		{
			shaderContext->output->streamoutBufferWriteMask[it.bufferIndex] = true;
			uint32 vectorWriteSize = 0;
			for (sint32 f = 0; f < 4; f++)
			{
				if ((it.memWriteCompMask&(1 << f)) != 0)
					vectorWriteSize = (f + 1) * 4;
			}
			shaderContext->output->streamoutBufferStride[it.bufferIndex] = std::max(shaderContext->output->streamoutBufferStride[it.bufferIndex], it.exportArrayBase * 4 + vectorWriteSize);
		}
	}
	// analyze input attributes again (if shader has relative GPR read)
	if(shaderContext->analyzer.usesRelativeGPRRead && (shader->shaderType == LatteConst::ShaderType::Vertex || shader->shaderType == LatteConst::ShaderType::Geometry) )
	{
		if(shaderContext->fetchShader)
		{
			LatteFetchShader* parsedFetchShader = shaderContext->fetchShader;
			for(auto& bufferGroup : parsedFetchShader->bufferGroups)
			{
				for (sint32 i = 0; i < bufferGroup.attribCount; i++)
				{
					uint32 registerIndex;
					// get register index based on vtx semantic table
					uint32 attributeShaderLoc = 0xFFFFFFFF;
					for (sint32 f = 0; f < 32; f++)
					{
						if (shaderContext->contextRegisters[mmSQ_VTX_SEMANTIC_0 + f] == bufferGroup.attrib[i].semanticId)
						{
							attributeShaderLoc = f;
							break;
						}
					}
					if (attributeShaderLoc == 0xFFFFFFFF)
						continue; // attribute is not mapped to VS input
					registerIndex = attributeShaderLoc + 1;
					shaderContext->analyzer.gprUseMask[registerIndex / 8] |= (1 << (registerIndex % 8));
				}
			}
		}
	}
	else if (shaderContext->analyzer.usesRelativeGPRRead && shader->shaderType == LatteConst::ShaderType::Pixel)
	{
		// mark pixel shader inputs as used if there is any relative GPR access
		LatteShaderPSInputTable* psInputTable = LatteSHRC_GetPSInputTable();
		for (sint32 i = 0; i < psInputTable->count; i++)
		{
			shaderContext->analyzer.gprUseMask[i / 8] |= (1 << (i % 8));
		}
	}
	// check if shader accesses frag coord
	if (shader->shaderType == LatteConst::ShaderType::Pixel)
	{
		LatteShaderPSInputTable* psInputTable = LatteSHRC_GetPSInputTable();
		for (sint32 i = 0; i < psInputTable->count; i++)
		{
			sint32 gprIndex = i;
			if ((shaderContext->analyzer.gprUseMask[gprIndex / 8] & (1 << (gprIndex % 8))) == 0 && shaderContext->analyzer.usesRelativeGPRRead == false)
				continue;
			uint32 psInputSemanticId = psInputTable->import[i].semanticId;
			if (psInputSemanticId == LATTE_ANALYZER_IMPORT_INDEX_SPIPOSITION)
			{
				shaderContext->analyzer.hasFragCoordAccess = true;
				break;
			}
		}
		// some existing graphic pack replacement shaders rely on uf_fragCoordScale despite the original shader not needing it. We handle these exceptions here
		switch (shaderContext->shaderBaseHash)
		{
		case 0x21e6bc9b0cdbe8d7: case 0x37040a485a29d54e: case 0x37a4ec1a7dbc7391:
		case 0x50e29e8929cea348: case 0x572a6cfa3943923d: case 0x59df1c7e1806366c:
		case 0x6ea8b1aa69c0b6f7: case 0x88133ee405eaae28: case 0x95a5a89d62998e0d:
		case 0x998a9f67e353657b: case 0x9f6adb9a651f84b9: case 0xa5e9d150276a805c:
		case 0xa7f4801a8d29e333: case 0xbe99d80628d31127: case 0xc14019840473ff86:
		case 0xc612390d4c70f430: case 0xcb0e6e8cbec4502a: case 0xe334517825fdd599:
		case 0xe39a2a718bc419fe: case 0xfdf33c607cd1d737: case 0xff71dcd2ad4defdc:
			shaderContext->analyzer.hasFragCoordAccess = true;
			break;
		default:
			break;
		}
	}
	// analyze CF stack
	sint32 cfCurrentStackDepth = 0;
	sint32 cfCurrentMaxStackDepth = 0;
	for(auto& cfInstruction : shaderContext->cfInstructions)
	{
		if (cfInstruction.type == GPU7_CF_INST_ALU)
		{
			// no effect on stack depth
			cfInstruction.activeStackDepth = cfCurrentStackDepth;
		}
		else if (cfInstruction.type == GPU7_CF_INST_ALU_PUSH_BEFORE )
		{
			cfCurrentStackDepth++;
			cfCurrentMaxStackDepth = std::max(cfCurrentMaxStackDepth, cfCurrentStackDepth);
			cfInstruction.activeStackDepth = cfCurrentStackDepth;
		}
		else if (cfInstruction.type == GPU7_CF_INST_ALU_POP_AFTER)
		{
			cfInstruction.activeStackDepth = cfCurrentStackDepth;
			cfCurrentStackDepth--;
		}
		else if (cfInstruction.type == GPU7_CF_INST_ALU_POP2_AFTER)
		{
			cfInstruction.activeStackDepth = cfCurrentStackDepth;
			cfCurrentStackDepth -= 2;
		}
		else if (cfInstruction.type == GPU7_CF_INST_ALU_BREAK )
		{
			cfInstruction.activeStackDepth = cfCurrentStackDepth;
		}
		else if (cfInstruction.type == GPU7_CF_INST_ALU_ELSE_AFTER)
		{
			if (cfInstruction.popCount != 0)
				debugBreakpoint();
			cfInstruction.activeStackDepth = cfCurrentStackDepth;
		}
		else if (cfInstruction.type == GPU7_CF_INST_ELSE )
		{
			//if (cfInstruction.popCount != 0)
			//	debugBreakpoint(); -> Only relevant when ELSE jump is taken
			cfInstruction.activeStackDepth = cfCurrentStackDepth;
		}
		else if (cfInstruction.type == GPU7_CF_INST_POP)
		{
			cfInstruction.activeStackDepth = cfCurrentStackDepth;
			cfCurrentStackDepth -= cfInstruction.popCount;
			if (cfCurrentStackDepth < 0)
				debugBreakpoint();
		}
		else if (cfInstruction.type == GPU7_CF_INST_LOOP_START_DX10 || cfInstruction.type == GPU7_CF_INST_LOOP_END ||
				 cfInstruction.type == GPU7_CF_INST_LOOP_START_NO_AL)
		{
			// no effect on stack depth
			cfInstruction.activeStackDepth = cfCurrentStackDepth;
		}
		else if (cfInstruction.type == GPU7_CF_INST_LOOP_BREAK)
		{
			// since we assume that the break is not taken (for all pixels), we also don't need to worry about the stack depth adjustment
			cfInstruction.activeStackDepth = cfCurrentStackDepth;
		}
		else if (cfInstruction.type == GPU7_CF_INST_TEX)
		{
			// no effect on stack depth
			cfInstruction.activeStackDepth = cfCurrentStackDepth;
		}
		else if (cfInstruction.type == GPU7_CF_INST_EXPORT || cfInstruction.type == GPU7_CF_INST_EXPORT_DONE)
		{
			// no effect on stack depth
			cfInstruction.activeStackDepth = cfCurrentStackDepth;
		}
		else if (cfInstruction.type == GPU7_CF_INST_MEM_STREAM0_WRITE ||
			cfInstruction.type == GPU7_CF_INST_MEM_STREAM1_WRITE)
		{
			// no effect on stack depth
			cfInstruction.activeStackDepth = cfCurrentStackDepth;
		}
		else if (cfInstruction.type == GPU7_CF_INST_MEM_RING_WRITE)
		{
			// no effect on stack depth
			cfInstruction.activeStackDepth = cfCurrentStackDepth;
		}
		else if (cfInstruction.type == GPU7_CF_INST_EMIT_VERTEX)
		{
			// no effect on stack depth
			cfInstruction.activeStackDepth = cfCurrentStackDepth;
		}
		else if (cfInstruction.type == GPU7_CF_INST_CALL)
		{
			// no effect on stack depth
			cfInstruction.activeStackDepth = cfCurrentStackDepth;
		}
		else
		{
			cemu_assert_debug(false);
		}
	}
	shaderContext->analyzer.activeStackMaxDepth = cfCurrentMaxStackDepth;
	if (cfCurrentStackDepth != 0)
	{
		debug_printf("cfCurrentStackDepth is not zero after all CF instructions. depth is %d\n", cfCurrentStackDepth);
		cemu_assert_debug(false);
	}
	if(list_subroutineAddrs.empty() == false)
		cemuLog_logDebug(LogType::Force, "Todo - analyze shader subroutine CF stack");
	// TF mode
	if (shaderContext->options->useTFViaSSBO && shaderContext->output->streamoutBufferWriteMask.any())
	{
		shaderContext->analyzer.useSSBOForStreamout = true;
	}
	// PAINTSPLASH: units the host reads area-sampled need their resolution factor (uf_texNScale)
	if (shaderContext->shaderType == LatteConst::ShaderType::Pixel)
	{
		for (sint32 t = 0; t < LATTE_NUM_MAX_TEX_UNITS && t < 32; t++)
			if ((shaderContext->options->areaSampledTextures >> t) & 1 && shaderContext->output->textureUnitMask[t])
				shaderContext->analyzer.texUnitUsesTexelCoordinates.set(t);
	}
	// assign binding points
	if (shaderContext->shaderType == LatteConst::ShaderType::Vertex)
		shaderContext->output->resourceMappingVK.setIndex = 0;
	else if (shaderContext->shaderType == LatteConst::ShaderType::Pixel)
		shaderContext->output->resourceMappingVK.setIndex = 1;
	else if (shaderContext->shaderType == LatteConst::ShaderType::Geometry)
		shaderContext->output->resourceMappingVK.setIndex = 2;
	LatteDecompiler::_initTextureBindingPointsGL(shaderContext);
	LatteDecompiler::_initTextureBindingPointsVK(shaderContext);
#ifdef ENABLE_METAL
	LatteDecompiler::_initTextureBindingPointsMTL(shaderContext);
#endif
	LatteDecompiler::_initUniformBindingPoints(shaderContext);
	LatteDecompiler::_initAttributeBindingPoints(shaderContext);
	shaderContext->output->resourceMappingMTL.verticesPerInstanceBinding = shaderContext->currentBufferBindingPointMTL++;
	shaderContext->output->resourceMappingMTL.indexBufferBinding = shaderContext->currentBufferBindingPointMTL++;
	shaderContext->output->resourceMappingMTL.indexTypeBinding = shaderContext->currentBufferBindingPointMTL++;
}

// PAINTSPLASH: which ALU source operands may be infinite or NaN (srcMayBeNonFinite), so that the strict
// multiply (0*anything=0) is only needed where an operand can be: only then does it differ from a
// plain multiply (besides the sign of zero). Only literals and the inline constants are known; a value
// computed in the same ALU clause from known finite values by an operation that keeps them finite is
// finite too. Everything else may hold any bits: uniforms (the game's buffers, uninitialised memory),
// interpolants and attributes, texture and vertex fetches (float formats) and whatever an earlier clause
// left in a register. The R7xx ISA's MUL/MULADD give 0 for 0 times any of those; a host multiply gives
// NaN. Finite values overflowing to infinity are not considered.
namespace
{
	enum class FiniteOut { Propagate, Finite, NonFinite };

	// srcMask: the sources whose values flow into the result
	FiniteOut _finiteOutput(const LatteDecompilerALUInstruction& inst, uint8& srcMask)
	{
		srcMask = 7;
		if (inst.isOP3)
		{
			switch (inst.opcode)
			{
			case ALU_OP3_INST_MULADD:
			case ALU_OP3_INST_MULADD_M2:
			case ALU_OP3_INST_MULADD_M4:
			case ALU_OP3_INST_MULADD_D2:
			case ALU_OP3_INST_MULADD_IEEE:
				return FiniteOut::Propagate;
			case ALU_OP3_INST_CMOVE:
			case ALU_OP3_INST_CMOVGT:
			case ALU_OP3_INST_CMOVGE:
			case ALU_OP3_INST_CNDE_INT:
			case ALU_OP3_INST_CNDGT_INT:
			case ALU_OP3_INST_CMOVGE_INT:
				srcMask = 6; // selects source 1 or 2; source 0 is only compared
				return FiniteOut::Propagate;
			default:
				return FiniteOut::NonFinite;
			}
		}
		switch (inst.opcode)
		{
		case ALU_OP2_INST_ADD:
		case ALU_OP2_INST_MUL:
		case ALU_OP2_INST_MUL_IEEE:
		case ALU_OP2_INST_MAX:
		case ALU_OP2_INST_MIN:
		case ALU_OP2_INST_MAX_DX10:
		case ALU_OP2_INST_MIN_DX10:
		case ALU_OP2_INST_FLOOR:
		case ALU_OP2_INST_FRACT:
		case ALU_OP2_INST_TRUNC:
		case ALU_OP2_INST_RNDNE:
		case ALU_OP2_INST_MOV:
		case ALU_OP2_INST_NOP:
		case ALU_OP2_INST_DOT4: // whole group: see below
		case ALU_OP2_INST_DOT4_IEEE:
		case ALU_OP2_INST_CUBE:
		case ALU_OP2_INST_LOG_CLAMPED: // log2(max(0, x)), -inf clamped
		case ALU_OP2_INST_SIN:
		case ALU_OP2_INST_COS:
		case ALU_OP2_INST_RECIP_CLAMPED: // +-inf clamped
		case ALU_OP2_INST_RECIP_FF: // +-inf -> +-0
			return FiniteOut::Propagate;
		case ALU_OP2_INST_SETE: // 1.0 or 0.0
		case ALU_OP2_INST_SETGT:
		case ALU_OP2_INST_SETGE:
		case ALU_OP2_INST_SETNE:
		case ALU_OP2_INST_PRED_SETE:
		case ALU_OP2_INST_PRED_SETGT:
		case ALU_OP2_INST_PRED_SETGE:
		case ALU_OP2_INST_PRED_SETNE:
		case ALU_OP2_INST_INT_TO_FLOAT:
		case ALU_OP2_INST_UINT_TO_FLOAT:
			return FiniteOut::Finite;
		default:
			return FiniteOut::NonFinite;
		}
	}

	struct ClauseLocal
	{
		uint8 known[128][4]{}; // 0: not written in this clause yet, 1: finite, 2: may be non-finite
		bool pv[4] = {true, true, true, true}, ps = true; // not set at the clause start
	};

	bool _sourceMayBeNonFinite(const LatteDecompilerALUInstruction& inst, int i, const ClauseLocal& cl)
	{
		const auto& op = inst.sourceOperand[i];
		const uint32 sel = op.sel;
		if (GPU7_ALU_SRC_IS_GPR(sel))
			return op.rel || cl.known[sel][op.chan & 3] != 1;
		if (GPU7_ALU_SRC_IS_PV(sel))
			return cl.pv[op.chan & 3];
		if (GPU7_ALU_SRC_IS_PS(sel))
			return cl.ps;
		if (GPU7_ALU_SRC_IS_LITERAL(sel))
			return ((inst.literalData.w[op.chan & 3] >> 23) & 0xFF) == 0xFF;
		if (GPU7_ALU_SRC_IS_ANY_CONST(sel) || sel == (uint32)GPU7_ALU_SRC_UNUSED)
			return false;
		return true; // uniforms
	}

	void _finitenessClause(std::vector<LatteDecompilerALUInstruction>& insts)
	{
		ClauseLocal cl;
		struct Write { uint32 gpr, elem; bool rel, nf; };
		std::vector<Write> writes;
		const int numSrc[2] = {2, 3};
		size_t i = 0;
		while (i < insts.size())
		{
			size_t end = i;
			while (end < insts.size() && insts[end].instructionGroupIndex == insts[i].instructionGroupIndex)
				end++;
			// DOT4 / CUBE: every unit of the group gets the result of all its sources
			bool dot = false, cube = false;
			for (size_t k = i; k < end; k++)
			{
				auto& inst = insts[k];
				const bool isDot = !inst.isOP3 && (inst.opcode == ALU_OP2_INST_DOT4 || inst.opcode == ALU_OP2_INST_DOT4_IEEE);
				const bool isCube = !inst.isOP3 && inst.opcode == ALU_OP2_INST_CUBE;
				if (!isDot && !isCube)
					continue;
				for (int s = 0; s < numSrc[inst.isOP3]; s++)
					(isDot ? dot : cube) |= _sourceMayBeNonFinite(inst, s, cl);
			}
			// the group reads before it writes
			bool newPv[4] = {cl.pv[0], cl.pv[1], cl.pv[2], cl.pv[3]}, newPs = cl.ps;
			writes.clear();
			for (size_t k = i; k < end; k++)
			{
				auto& inst = insts[k];
				uint8 srcMask, nfMask = 0;
				FiniteOut kind = _finiteOutput(inst, srcMask);
				for (int s = 0; s < numSrc[inst.isOP3]; s++)
					if (_sourceMayBeNonFinite(inst, s, cl))
						nfMask |= 1 << s;
				inst.srcMayBeNonFinite = nfMask;
				bool res;
				if (kind == FiniteOut::Finite)
					res = false;
				else if (kind == FiniteOut::NonFinite)
					res = true;
				else if (!inst.isOP3 && (inst.opcode == ALU_OP2_INST_DOT4 || inst.opcode == ALU_OP2_INST_DOT4_IEEE))
					res = dot;
				else if (!inst.isOP3 && inst.opcode == ALU_OP2_INST_CUBE)
					res = cube;
				else
					res = (nfMask & srcMask) != 0;
				if (inst.aluUnit < 4)
					newPv[inst.aluUnit] = res;
				else
					newPs = res;
				if (inst.writeMask)
					writes.push_back({inst.destGpr, inst.destElem, inst.destRel != 0, res});
			}
			for (auto& w : writes)
			{
				if (w.rel) // any register: what was known is no longer
				{
					if (w.nf)
						for (uint32 g = 0; g < 128; g++)
							for (uint32 e = 0; e < 4; e++)
								if (cl.known[g][e] == 1)
									cl.known[g][e] = 2;
				}
				else if (w.gpr < 128 && w.elem < 4)
					cl.known[w.gpr][w.elem] = w.nf ? 2 : 1;
			}
			memcpy(cl.pv, newPv, sizeof newPv);
			cl.ps = newPs;
			i = end;
		}
	}
}

// Clauses whose conditions nest properly; loops, subroutines and exports under a condition keep the flags
static bool _nestsBranches(const LatteDecompilerShaderContext* ctx)
{
	std::vector<bool> elseSeen;
	for (auto& cf : ctx->cfInstructions)
	{
		const auto depth = (size_t)cf.activeStackDepth;
		size_t pops = 0;
		switch (cf.type)
		{
		case GPU7_CF_INST_ALU_PUSH_BEFORE:
			if (depth != elseSeen.size() + 1)
				return false;
			elseSeen.push_back(false);
			continue;
		case GPU7_CF_INST_ALU:
		case GPU7_CF_INST_TEX:
			break;
		case GPU7_CF_INST_ALU_POP_AFTER:
			pops = 1;
			break;
		case GPU7_CF_INST_ALU_POP2_AFTER:
			pops = 2;
			break;
		case GPU7_CF_INST_POP:
			pops = cf.popCount;
			break;
		case GPU7_CF_INST_ELSE:
		case GPU7_CF_INST_ALU_ELSE_AFTER:
			if (elseSeen.empty() || elseSeen.back())
				return false;
			elseSeen.back() = true;
			break;
		case GPU7_CF_INST_EXPORT:
		case GPU7_CF_INST_EXPORT_DONE:
			if (depth != 0)
				return false;
			break;
		default:
			return false;
		}
		if (depth != elseSeen.size() || pops > depth)
			return false;
		elseSeen.resize(depth - pops);
	}
	return elseSeen.empty();
}

static sint32 _stackDepthAfter(const LatteDecompilerCFInstruction& cf)
{
	return cf.activeStackDepth - (cf.type == GPU7_CF_INST_ALU_POP_AFTER ? 1 : cf.type == GPU7_CF_INST_ALU_POP2_AFTER ? 2 : cf.type == GPU7_CF_INST_POP ? (sint32)cf.popCount : 0);
}

// The alpha test stands where its value is final, when at least one texture read follows. A read that needs the
// neighbour points can follow only where the test may leave them running (demote)
static void _placeAlphaTest(LatteDecompilerShaderContext* ctx)
{
	const auto control = ctx->contextRegistersNew->SX_ALPHA_TEST_CONTROL;
	const auto func = control.get_ALPHA_FUNC();
	if (!control.get_ALPHA_TEST_ENABLE() || func == Latte::E_COMPAREFUNC::NEVER || func == Latte::E_COMPAREFUNC::ALWAYS)
		return;
	auto& cfs = ctx->cfInstructions;
	size_t at = cfs.size();
	uint32 gpr = 0, chan = 0;
	bool masked = false;
	for (size_t n = 0; n < cfs.size(); n++)
	{
		auto& cf = cfs[n];
		if (cf.activeStackDepth == 0 && (cf.type == GPU7_CF_INST_ELSE || cf.type == GPU7_CF_INST_ALU_ELSE_AFTER))
			masked = true;
		for (auto& i : cf.instructionsALU)
		{
			if (i.destRel)
				return;
			if (i.updateExecuteMask && cf.type != GPU7_CF_INST_ALU_PUSH_BEFORE && cf.activeStackDepth == 0)
				masked = true;
		}
		if ((cf.type != GPU7_CF_INST_EXPORT && cf.type != GPU7_CF_INST_EXPORT_DONE) || cf.exportType != 0 || cf.exportArrayBase >= 8)
			continue;
		for (uint32 b = 0; b <= cf.exportBurstCount; b++)
			if (LatteDecompiler_getColorOutputIndexFromExportIndex(ctx, cf.exportArrayBase + b) == 0)
			{
				if (at != cfs.size() || cf.exportComponentSel[3] >= 4)
					return;
				at = n;
				gpr = cf.exportSourceGPR + b;
				chan = cf.exportComponentSel[3];
			}
	}
	if (at == cfs.size())
		return;
	bool reads = false, needsNeighbours = false;
	LatteDecompilerALUInstruction* mul = nullptr;
	uint8 mulConst = 0;
	size_t next = at; // the clause that takes the value on from the register looked at
	for (size_t n = at; n-- > 0;)
	{
		auto& cf = cfs[n];
		bool final = false, neighbours = false;
		uint32 g = gpr, c = chan;
		LatteDecompilerALUInstruction* m = mul;
		uint8 mConst = mulConst;
		for (auto& t : cf.instructionsTEX)
			if ((uint32)t.dstGpr == g && t.dstSel[c] != 7)
				final = true;
			else if (t.opcode != GPU7_TEX_INST_SAMPLE_L && t.opcode != GPU7_TEX_INST_SAMPLE_LZ && t.opcode != GPU7_TEX_INST_SAMPLE_C_L && t.opcode != GPU7_TEX_INST_SAMPLE_C_LZ &&
				t.opcode != GPU7_TEX_INST_LD && t.opcode != GPU7_TEX_INST_FETCH4 && t.opcode != GPU7_TEX_INST_GET_TEXTURE_RESINFO && t.opcode != GPU7_TEX_INST_SET_CUBEMAP_INDEX)
			{
				neighbours = true;
				final |= !ctx->options->demote;
			}
		auto& a = cf.instructionsALU;
		for (size_t end = a.size(); end > 0 && !final;)
		{
			size_t begin = end - 1;
			while (begin > 0 && a[begin - 1].instructionGroupIndex == a[end - 1].instructionGroupIndex)
				begin--;
			LatteDecompilerALUInstruction* write = nullptr;
			for (size_t i = begin; i < end; i++)
				if ((a[i].isOP3 || a[i].writeMask) && a[i].destGpr == g && a[i].destElem == c)
				{
					final |= write != nullptr;
					write = &a[i];
				}
			if (write)
			{
				const bool multiplies = !write->isOP3 && !m && (write->opcode == ALU_OP2_INST_MUL || write->opcode == ALU_OP2_INST_MUL_IEEE);
				const uint8 from = multiplies && write->sourceOperand[0].sel >= 128 ? 1 : 0;
				const auto& s = write->sourceOperand[from];
				const auto& k = write->sourceOperand[1 - from];
				if (write->isOP3 || (write->opcode != ALU_OP2_INST_MOV && !multiplies) || write->omod || write->destClamp || s.sel >= 128 || s.rel || s.abs || s.neg || cf.type != GPU7_CF_INST_ALU || cf.activeStackDepth || masked ||
					(multiplies && (k.rel || !(GPU7_ALU_SRC_IS_ANY_CONST(k.sel) || GPU7_ALU_SRC_IS_LITERAL(k.sel)))))
					final = true;
				else
				{
					g = s.sel;
					c = s.chan;
					if (multiplies)
					{
						m = write;
						mConst = 1 - from;
					}
				}
			}
			end = begin;
		}
		if (final || n == 0)
		{
			size_t place = n;
			while (ctx->analyzer.nestsBranches && place < next && _stackDepthAfter(cfs[place]) > 0)
			{
				place++;
				reads = false;
				for (size_t later = place + 1; later < at; later++)
					reads |= !cfs[later].instructionsTEX.empty();
			}
			if (!reads || (place != n && place >= next))
				return;
			cfs[place].alphaTestGpr = gpr;
			cfs[place].alphaTestChan = chan;
			cfs[place].alphaTestDemotes = needsNeighbours;
			cfs[place].alphaTestMul = mul;
			cfs[place].alphaTestMulConst = mulConst;
			cfs[at].alphaTestDone = true;
			return;
		}
		reads |= !cf.instructionsTEX.empty();
		needsNeighbours |= neighbours;
		if (g != gpr || c != chan || m != mul)
			next = n;
		gpr = g;
		chan = c;
		mul = m;
		mulConst = mConst;
	}
}

static void _analyzeDirectCubemaps(LatteDecompilerShaderContext* shaderContext)
{
	if (!shaderContext->options->fastShaders || shaderContext->analyzer.hasLoops || !shaderContext->list_subroutines.empty() ||
		!shaderContext->analyzer.hasRedcCUBE || !shaderContext->analyzer.hasCubeMapTexture)
		return;
	enum class CubeKind : uint8 { None, T, S, Major, Face, InvMajorAbs, InvMajorSigned, CoordS, CoordT };
	struct CubeTag { uint16 id{0}; CubeKind kind{CubeKind::None}; };
	CubeTag gprTag[128][4]{};
	CubeTag prevVec[4]{};
	CubeTag prevScalar{};
	LatteDecompilerALUInstruction* cubeInst[64]{};
	uint16 nextId = 0;
	auto clearAll = [&]() {
		std::memset(gprTag, 0, sizeof(gprTag));
		std::memset(prevVec, 0, sizeof(prevVec));
		prevScalar = {};
	};
	auto readTag = [&](const LatteDecompilerALUInstruction& inst, int opIdx) -> CubeTag {
		const auto& op = inst.sourceOperand[opIdx];
		if (op.rel)
			return {};
		if (GPU7_ALU_SRC_IS_GPR(op.sel) && op.sel < 128)
			return gprTag[op.sel][op.chan & 3];
		if (GPU7_ALU_SRC_IS_PV(op.sel))
			return prevVec[op.chan & 3];
		if (GPU7_ALU_SRC_IS_PS(op.sel))
			return prevScalar;
		return {};
	};
	auto isLiteral1_5 = [&](const LatteDecompilerALUInstruction& inst, int opIdx) -> bool {
		const auto& op = inst.sourceOperand[opIdx];
		return !op.abs && !op.neg && !op.rel && GPU7_ALU_SRC_IS_LITERAL(op.sel) && inst.literalData.w[op.chan & 3] == 0x3FC00000u;
	};
	bool executionMasked = false;
	for (auto& cf : shaderContext->cfInstructions)
	{
		if (cf.activeStackDepth == 0 && (cf.type == GPU7_CF_INST_ELSE || cf.type == GPU7_CF_INST_ALU_ELSE_AFTER))
			executionMasked = true;
		if (executionMasked || cf.activeStackDepth > 0 || cf.type == GPU7_CF_INST_ELSE || cf.type == GPU7_CF_INST_ALU_ELSE_AFTER ||
			cf.type == GPU7_CF_INST_ALU_PUSH_BEFORE || cf.type == GPU7_CF_INST_POP || cf.type == GPU7_CF_INST_ALU_POP_AFTER ||
			cf.type == GPU7_CF_INST_ALU_POP2_AFTER || cf.type == GPU7_CF_INST_JUMP || cf.type == GPU7_CF_INST_CALL ||
			cf.type == GPU7_CF_INST_RETURN)
		{
			clearAll();
			continue;
		}
		if (!cf.instructionsALU.empty())
		{
			std::memset(prevVec, 0, sizeof(prevVec));
			prevScalar = {};
			auto& a = cf.instructionsALU;
			for (size_t i = 0; i < a.size();)
			{
				size_t end = i;
				while (end < a.size() && a[end].instructionGroupIndex == a[i].instructionGroupIndex)
					end++;
				bool killsPred = false;
				for (size_t k = i; k < end; k++)
				{
					const auto& inst = a[k];
					if (inst.updateExecuteMask || (!inst.isOP3 && (inst.opcode == ALU_OP2_INST_PRED_SETE || inst.opcode == ALU_OP2_INST_PRED_SETGT ||
						inst.opcode == ALU_OP2_INST_PRED_SETGE || inst.opcode == ALU_OP2_INST_PRED_SETNE ||
						inst.opcode == ALU_OP2_INST_PRED_SETE_INT || inst.opcode == ALU_OP2_INST_PRED_SETGT_INT ||
						inst.opcode == ALU_OP2_INST_PRED_SETGE_INT || inst.opcode == ALU_OP2_INST_PRED_SETNE_INT)))
					{
						killsPred = true;
						executionMasked = true;
						break;
					}
				}
				if (killsPred)
				{
					clearAll();
					break;
				}
				CubeTag nextVec[4]{};
				CubeTag nextScalar{};
				struct PendingWrite { uint32 gpr, elem; CubeTag tag; bool rel; };
				PendingWrite writes[8];
				size_t nw = 0;
				size_t start = i;
				if (end - i >= 4 && !a[i].isOP3 && a[i].opcode == ALU_OP2_INST_CUBE &&
					!a[i + 1].isOP3 && a[i + 1].opcode == ALU_OP2_INST_CUBE &&
					!a[i + 2].isOP3 && a[i + 2].opcode == ALU_OP2_INST_CUBE &&
					!a[i + 3].isOP3 && a[i + 3].opcode == ALU_OP2_INST_CUBE)
				{
					uint16 id = (nextId < 63) ? ++nextId : 0;
					if (id)
						cubeInst[id] = &a[i];
					static constexpr CubeKind kCubeKinds[4] = {CubeKind::T, CubeKind::S, CubeKind::Major, CubeKind::Face};
					for (size_t f = 0; f < 4; f++)
					{
						const auto& inst = a[i + f];
						CubeTag tag = (id && !inst.omod && !inst.destClamp) ? CubeTag{id, kCubeKinds[f]} : CubeTag{};
						if (inst.aluUnit < 4)
							nextVec[inst.aluUnit] = tag;
						if (inst.writeMask && nw < 8)
							writes[nw++] = {inst.destGpr, inst.destElem, tag, inst.destRel != 0};
					}
					start = i + 4;
				}
				for (size_t k = start; k < end; k++)
				{
					const auto& inst = a[k];
					CubeTag tag{};
					if (!inst.isOP3 && !inst.omod && !inst.destClamp)
					{
						if (inst.opcode == ALU_OP2_INST_MOV && !inst.sourceOperand[0].abs && !inst.sourceOperand[0].neg)
						{
							tag = readTag(inst, 0);
						}
						else if (inst.opcode == ALU_OP2_INST_RECIP_IEEE || inst.opcode == ALU_OP2_INST_RECIP_FF || inst.opcode == ALU_OP2_INST_RECIP_CLAMPED)
						{
							CubeTag src0 = readTag(inst, 0);
							if (src0.id && src0.kind == CubeKind::Major && !inst.sourceOperand[0].neg)
								tag = {src0.id, inst.sourceOperand[0].abs ? CubeKind::InvMajorAbs : CubeKind::InvMajorSigned};
						}
					}
					else if (inst.isOP3 && !inst.destClamp &&
						(inst.opcode == ALU_OP3_INST_MULADD || inst.opcode == ALU_OP3_INST_MULADD_IEEE) &&
						isLiteral1_5(inst, 2))
					{
						CubeTag t0 = readTag(inst, 0);
						CubeTag t1 = readTag(inst, 1);
						auto matchMulAdd = [&](CubeTag minor, const auto& minorOp, CubeTag inv, const auto& invOp) -> CubeKind {
							if (!minor.id || minor.id != inv.id || minorOp.abs || minorOp.neg || invOp.neg)
								return CubeKind::None;
							const bool invOk = (inv.kind == CubeKind::InvMajorAbs) ||
								(inv.kind == CubeKind::InvMajorSigned && invOp.abs);
							if (!invOk)
								return CubeKind::None;
							if (minor.kind == CubeKind::S)
								return CubeKind::CoordS;
							if (minor.kind == CubeKind::T)
								return CubeKind::CoordT;
							return CubeKind::None;
						};
						CubeKind ck = matchMulAdd(t0, inst.sourceOperand[0], t1, inst.sourceOperand[1]);
						if (ck == CubeKind::None)
							ck = matchMulAdd(t1, inst.sourceOperand[1], t0, inst.sourceOperand[0]);
						if (ck != CubeKind::None)
							tag = {t0.id, ck};
					}
					if (inst.aluUnit < 4)
						nextVec[inst.aluUnit] = tag;
					else
						nextScalar = tag;
					if ((inst.isOP3 || inst.writeMask) && nw < 8)
						writes[nw++] = {inst.destGpr, inst.destElem, tag, inst.destRel != 0};
				}
				for (size_t w = 0; w < nw; w++)
				{
					if (writes[w].rel)
						std::memset(gprTag, 0, sizeof(gprTag));
					else if (writes[w].gpr < 128 && writes[w].elem < 4)
						gprTag[writes[w].gpr][writes[w].elem] = writes[w].tag;
				}
				std::memcpy(prevVec, nextVec, sizeof(prevVec));
				prevScalar = nextScalar;
				i = end;
			}
		}
		else if (!cf.instructionsTEX.empty())
		{
			for (auto& tex : cf.instructionsTEX)
			{
				const bool isSample = tex.opcode == GPU7_TEX_INST_SAMPLE || tex.opcode == GPU7_TEX_INST_SAMPLE_L ||
					tex.opcode == GPU7_TEX_INST_SAMPLE_LB || tex.opcode == GPU7_TEX_INST_SAMPLE_LZ;
				if (isSample && tex.textureFetch.textureIndex >= 0 && tex.textureFetch.textureIndex < LATTE_NUM_MAX_TEX_UNITS &&
					shaderContext->shader->textureUnitDim[tex.textureFetch.textureIndex] == Latte::E_DIM::DIM_CUBEMAP &&
					!shaderContext->shader->textureUsesDepthCompare[tex.textureFetch.textureIndex] &&
					tex.srcGpr >= 0 && tex.srcGpr < 128 &&
					tex.textureFetch.srcSel[0] >= 0 && tex.textureFetch.srcSel[0] < 4 &&
					tex.textureFetch.srcSel[1] >= 0 && tex.textureFetch.srcSel[1] < 4 &&
					tex.textureFetch.srcSel[2] >= 0 && tex.textureFetch.srcSel[2] < 4)
				{
					const CubeTag ts = gprTag[tex.srcGpr][tex.textureFetch.srcSel[0]];
					const CubeTag tt = gprTag[tex.srcGpr][tex.textureFetch.srcSel[1]];
					const CubeTag tf = gprTag[tex.srcGpr][tex.textureFetch.srcSel[2]];
					const uint16 id = tf.id;
					if (id > 0 && id < 64 && cubeInst[id] &&
						tf.kind == CubeKind::Face &&
						ts.id == id && ts.kind == CubeKind::CoordS &&
						tt.id == id && tt.kind == CubeKind::CoordT)
					{
						tex.directCubeId = id;
						cubeInst[id]->directCubeId = id;
						if (id > shaderContext->analyzer.directCubeCount)
							shaderContext->analyzer.directCubeCount = id;
					}
				}
				if (tex.opcode != GPU7_TEX_INST_SET_CUBEMAP_INDEX && tex.opcode != GPU7_TEX_INST_SET_GRADIENTS_H &&
					tex.opcode != GPU7_TEX_INST_SET_GRADIENTS_V && tex.dstGpr >= 0 && tex.dstGpr < 128)
				{
					for (int c = 0; c < 4; c++)
						if (tex.dstSel[c] != 7)
							gprTag[tex.dstGpr][c] = {};
				}
			}
		}
	}
}

void LatteDecompiler_analyzeFiniteness(LatteDecompilerShaderContext* shaderContext)
{
	for (auto& cf : shaderContext->cfInstructions)
		if (!cf.instructionsALU.empty())
			_finitenessClause(cf.instructionsALU);
	for (auto& sub : shaderContext->list_subroutines)
		for (auto& cf : sub.instructions)
			if (!cf.instructionsALU.empty())
				_finitenessClause(cf.instructionsALU);
	if (shaderContext->shaderType == LatteConst::ShaderType::Pixel && !shaderContext->analyzer.hasLoops && shaderContext->list_subroutines.empty())
	{
		PaintsplashValueRanges_prove(shaderContext);
		shaderContext->analyzer.nestsBranches = shaderContext->analyzer.modifiesPixelActiveState && _nestsBranches(shaderContext);
		_placeAlphaTest(shaderContext);
	}
	_analyzeDirectCubemaps(shaderContext);
}
