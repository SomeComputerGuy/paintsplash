// SPDX-License-Identifier: MPL-2.0
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace gfx {
inline bool vk_full_precision() {
    const char* e = getenv("PAINTSPLASH_VK_FULL_PRECISION");
    return e && strcmp(e, "1") == 0;
}
inline size_t strip_relaxed_precision(std::vector<uint32_t>& words) {
    constexpr uint32_t kOpDecorate = 71, kOpMemberDecorate = 72, kRelaxedPrecision = 0;
    if (words.size() < 5 || words[0] != 0x07230203u) return 0;
    std::vector<uint32_t> out;
    size_t removed = 0, i = 5;
    out.reserve(words.size());
    out.insert(out.end(), words.begin(), words.begin() + 5);
    while (i < words.size()) {
        const uint32_t count = words[i] >> 16, opcode = words[i] & 0xFFFF;
        if (!count || i + count > words.size()) return 0;
        const bool relaxed = (opcode == kOpDecorate && count >= 3 && words[i + 2] == kRelaxedPrecision) ||
                             (opcode == kOpMemberDecorate && count >= 4 && words[i + 3] == kRelaxedPrecision);
        if (relaxed) ++removed;
        else out.insert(out.end(), words.begin() + i, words.begin() + i + count);
        i += count;
    }
    if (removed) words.swap(out);
    return removed;
}

inline size_t add_relaxed_precision(std::vector<uint32_t>& words) {
    if (words.size() < 5 || words[0] != 0x07230203u) return 0;
    const uint32_t bound = words[3];
    if (!bound || bound > 0x400000u) return 0;

    constexpr uint32_t kOpExtInstImport = 11, kOpExtInst = 12;
    constexpr uint32_t kOpTypeFloat = 22, kOpTypeVector = 23;
    constexpr uint32_t kOpFunction = 54, kOpFunctionEnd = 56, kOpFunctionCall = 57;
    constexpr uint32_t kOpVariable = 59, kOpLoad = 61, kOpStore = 62;
    constexpr uint32_t kOpAccessChain = 65, kOpInBoundsAccessChain = 66;
    constexpr uint32_t kOpDecorate = 71;
    constexpr uint32_t kOpVectorShuffle = 79, kOpCompositeConstruct = 80, kOpCompositeExtract = 81;
    constexpr uint32_t kOpConvertFToU = 109, kOpConvertFToS = 110, kOpBitcast = 124;
    constexpr uint32_t kOpFNegate = 127, kOpFAdd = 129, kOpFSub = 131, kOpFMul = 133;
    constexpr uint32_t kOpFDiv = 136, kOpFRem = 140, kOpFMod = 141, kOpVectorTimesScalar = 142, kOpDot = 148;
    constexpr uint32_t kOpIsNan = 156, kOpIsInf = 157, kOpSelect = 169, kOpPhi = 245;

    std::vector<uint8_t> isFloat32Scalar(bound, 0), isFloat32Type(bound, 0);
    std::vector<uint8_t> alreadyRelaxed(bound, 0), isBuiltIn(bound, 0), tainted(bound, 0);
    std::vector<uint16_t> defOp(bound, 0);
    std::vector<uint32_t> defType(bound, 0), defExtSet(bound, 0), defExtOp(bound, 0), ptrBase(bound, 0);
    std::vector<std::vector<uint32_t>> operands(bound), storeSrc(bound);

    uint32_t glslStdId = 0;
    size_t insertPos = 5;
    bool foundInsert = false, inFunc = false;

    auto is_safe_glsl_ext = [](uint32_t e) {
        return e == 4u || e == 37u || e == 40u || e == 43u || e == 46u;
    };

    for (size_t i = 5; i < words.size();) {
        const uint32_t count = words[i] >> 16, op = words[i] & 0xFFFFu;
        if (!count || i + count > words.size()) return 0;

        if (!foundInsert && ((op >= 19 && op <= 39) || (op >= 41 && op <= 52) || op == kOpVariable || op == kOpFunction)) {
            insertPos = i;
            foundInsert = true;
        }
        if (op == kOpExtInstImport && count >= 3) {
            const uint32_t id = words[i + 1];
            const char* name = reinterpret_cast<const char*>(&words[i + 2]);
            const size_t maxBytes = (count - 2) * 4;
            if (maxBytes >= 13 && memcmp(name, "GLSL.std.450", 13) == 0) glslStdId = id;
        } else if (op == kOpTypeFloat && count >= 3 && words[i + 1] < bound && words[i + 2] == 32) {
            isFloat32Scalar[words[i + 1]] = 1;
            isFloat32Type[words[i + 1]] = 1;
        } else if (op == kOpTypeVector && count >= 4 && words[i + 1] < bound && words[i + 2] < bound && isFloat32Scalar[words[i + 2]]) {
            isFloat32Type[words[i + 1]] = 1;
        } else if (op == kOpDecorate && count >= 3 && words[i + 1] < bound) {
            if (words[i + 2] == 0u) alreadyRelaxed[words[i + 1]] = 1;
            if (words[i + 2] == 11u) isBuiltIn[words[i + 1]] = 1;
        } else if (op == kOpFunction) {
            inFunc = true;
        } else if (op == kOpFunctionEnd) {
            inFunc = false;
        } else if (inFunc) {
            auto root_of = [&](uint32_t id) -> uint32_t {
                return (id < bound && ptrBase[id]) ? ptrBase[id] : id;
            };
            auto add_op = [&](uint32_t res, uint32_t id) {
                if (id > 0 && id < bound) operands[res].push_back(id);
            };
            if (op == kOpStore && count >= 3) {
                const uint32_t ptr = words[i + 1], val = words[i + 2];
                const uint32_t base = root_of(ptr);
                if (base < bound && val < bound) {
                    storeSrc[base].push_back(val);
                    if (isBuiltIn[base] || (ptr < bound && isBuiltIn[ptr])) tainted[val] = 1;
                }
            } else if ((op == kOpAccessChain || op == kOpInBoundsAccessChain) && count >= 4 && words[i + 2] < bound) {
                const uint32_t res = words[i + 2], base = words[i + 3];
                ptrBase[res] = root_of(base);
                for (uint32_t k = 4; k < count; ++k)
                    if (words[i + k] < bound) tainted[words[i + k]] = 1;
            } else if (op == kOpLoad && count >= 4 && words[i + 2] < bound) {
                const uint32_t res = words[i + 2];
                defOp[res] = (uint16_t)op;
                defType[res] = words[i + 1];
                add_op(res, root_of(words[i + 3]));
            } else if (op == kOpFunctionCall && count >= 4) {
                if (words[i + 2] < bound) tainted[words[i + 2]] = 1;
                for (uint32_t k = 4; k < count; ++k)
                    if (words[i + k] < bound) tainted[words[i + k]] = 1;
            } else if (op == kOpExtInst && count >= 5 && words[i + 2] < bound) {
                const uint32_t res = words[i + 2];
                defOp[res] = (uint16_t)op;
                defType[res] = words[i + 1];
                defExtSet[res] = words[i + 3];
                defExtOp[res] = words[i + 4];
                const bool safe = glslStdId && words[i + 3] == glslStdId && is_safe_glsl_ext(words[i + 4]);
                for (uint32_t k = 5; k < count; ++k) {
                    add_op(res, words[i + k]);
                    if (!safe && words[i + k] < bound) tainted[words[i + k]] = 1;
                }
                if (!safe) tainted[res] = 1;
            } else if (op == kOpVectorShuffle && count >= 5 && words[i + 2] < bound) {
                const uint32_t res = words[i + 2];
                defOp[res] = (uint16_t)op;
                defType[res] = words[i + 1];
                add_op(res, words[i + 3]);
                add_op(res, words[i + 4]);
            } else if ((op == 77u || op == 78u || op == 82u) && count >= 5 && words[i + 2] < bound) {
                const uint32_t res = words[i + 2];
                defOp[res] = (uint16_t)op;
                defType[res] = words[i + 1];
                add_op(res, words[i + 3]);
                add_op(res, words[i + 4]);
                if (op == 78u && count >= 6 && words[i + 5] < bound) tainted[words[i + 5]] = 1;
                if (op == 77u && words[i + 4] < bound) tainted[words[i + 4]] = 1;
            } else if ((op == kOpCompositeExtract || op == 83u || op == 84u) && count >= 4 && words[i + 2] < bound) {
                const uint32_t res = words[i + 2];
                defOp[res] = (uint16_t)op;
                defType[res] = words[i + 1];
                add_op(res, words[i + 3]);
            } else if (op == kOpPhi && count >= 3 && words[i + 2] < bound) {
                const uint32_t res = words[i + 2];
                defOp[res] = (uint16_t)op;
                defType[res] = words[i + 1];
                for (uint32_t k = 3; k + 1 < count; k += 2) add_op(res, words[i + k]);
            } else if ((op >= 87 && op <= 108) || (op >= 207 && op <= 215)) {
                if (op >= 207 && op <= 215 && count >= 3 && words[i + 2] < bound) tainted[words[i + 2]] = 1;
                const uint32_t start = (op == 99) ? 1u : 3u;
                for (uint32_t k = start; k < count; ++k)
                    if (words[i + k] < bound) tainted[words[i + k]] = 1;
            } else if (op == kOpFDiv || op == kOpFRem || op == kOpFMod || op == kOpDot || op == kOpConvertFToU || op == kOpConvertFToS ||
                       op == kOpIsNan || op == kOpIsInf || (op >= 170 && op <= 206) ||
                       op == 126u || op == 128u || op == 130u || op == 132u || (op >= 134u && op <= 139u) ||
                       (op >= 143u && op <= 147u) || (op >= 149u && op <= 152u) || (op >= 164u && op <= 168u) || op == 253u) {
                if (count >= 3 && words[i + 2] < bound) {
                    defOp[words[i + 2]] = (uint16_t)op;
                    defType[words[i + 2]] = words[i + 1];
                    tainted[words[i + 2]] = 1;
                }
                for (uint32_t k = 3; k < count; ++k)
                    if (words[i + k] < bound) tainted[words[i + k]] = 1;
            } else if (op == kOpBitcast || op == kOpCompositeConstruct || op == kOpSelect || op == kOpFNegate ||
                       op == kOpFAdd || op == kOpFSub || op == kOpFMul || op == kOpVectorTimesScalar) {
                if (count >= 3 && words[i + 2] < bound) {
                    const uint32_t res = words[i + 2];
                    defOp[res] = (uint16_t)op;
                    defType[res] = words[i + 1];
                    for (uint32_t k = 3; k < count; ++k) add_op(res, words[i + k]);
                }
            }
        }
        i += count;
    }

    if (!foundInsert) return 0;

    std::vector<uint32_t> queue;
    for (uint32_t id = 1; id < bound; ++id)
        if (tainted[id]) queue.push_back(id);
    for (size_t q = 0; q < queue.size(); ++q) {
        const uint32_t id = queue[q];
        for (uint32_t src : operands[id]) {
            if (!tainted[src]) {
                tainted[src] = 1;
                queue.push_back(src);
            }
        }
        for (uint32_t src : storeSrc[id]) {
            if (!tainted[src]) {
                tainted[src] = 1;
                queue.push_back(src);
            }
        }
    }

    std::vector<uint32_t> add;
    for (uint32_t id = 1; id < bound; ++id) {
        if (tainted[id] || alreadyRelaxed[id] || !defType[id] || defType[id] >= bound || !isFloat32Type[defType[id]]) continue;
        const uint16_t op = defOp[id];
        bool ok = (op == kOpFAdd || op == kOpFSub || op == kOpFMul || op == kOpFNegate || op == kOpVectorTimesScalar || op == kOpSelect);
        if (!ok && op == kOpExtInst && glslStdId && defExtSet[id] == glslStdId)
            ok = is_safe_glsl_ext(defExtOp[id]);
        if (ok) add.push_back(id);
    }
    if (add.empty()) return 0;

    std::vector<uint32_t> out;
    out.reserve(words.size() + add.size() * 3);
    out.insert(out.end(), words.begin(), words.begin() + insertPos);
    for (uint32_t id : add) {
        out.push_back((3u << 16) | kOpDecorate);
        out.push_back(id);
        out.push_back(0u);
    }
    out.insert(out.end(), words.begin() + insertPos, words.end());
    words.swap(out);
    return add.size();
}
}
