#pragma once
// PAINTSPLASH: which values of a pixel program are certainly finite. Description: PaintsplashValueRanges.cpp

struct LatteDecompilerShaderContext;

// Follows the range of every value through a pixel program that has no loops and no subroutines.
// The analyzer's first pass (_finitenessClause) must have filled srcMayBeNonFinite. Writes:
//   LatteDecompilerALUInstruction::srcMayBeNonFinite  bit i is cleared where a multiply with the chip's zero
//                                                     rule needs no select for source i: the source is
//                                                     finite, or the root is capped (next line). Other
//                                                     instructions do not use the bits.
//   LatteDecompilerALUInstruction::srcCappedRoot      bit i: source i is 1/sqrt(x*x + ...) and the other
//                                                     source one of its terms; written as min(source, 2^64)
//   LatteDecompilerCFInstruction::exportFinite        bit 4*n + c: component c of the n-th exported
//                                                     register can be left out of the colour's check for
//                                                     infinity and not-a-number
//   LatteDecompilerShader::checkedUniforms            one word per component of the gathered uniforms, up
//                                                     to the last one to test: 0x7FFFFFFF (all bits but
//                                                     the sign, the renderer's mask) where its size must
//                                                     be at most kCheckedUniformEnd, otherwise 0
//   LatteDecompilerShader::fixedPointTextures         bit u: texture unit u must have a fixed-point format
// The last two are what the renderer has to test before every draw with this translation. With
// LatteDecompilerOptions::checkedInputs off they stay empty.
void PaintsplashValueRanges_prove(LatteDecompilerShaderContext* shaderContext);

// words: the seven register words of a texture unit (SQ_TEX_RESOURCE_WORD0 to 6). True when its samples
// are certainly fixed-point numbers from -1 to 1. The proof uses it for the assumption, the renderer for
// the test.
bool LatteDecompiler_isFixedPointTexture(const uint32* words);

// width | height << 16 of a 2D texture with one level, 0 for any other texture
uint32 LatteDecompiler_oneLevelSize(const uint32* words);
