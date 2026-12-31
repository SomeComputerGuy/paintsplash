// Compiles the shaders of the generated pictures as the program does at run time: once for a normal window, once for one in HDR.
// shader_test FOLDER_OF_reproj_shaders.h
#include <SPIRV/GlslangToSpv.h>
#include <glslang/Public/ResourceLimits.h>
#include <glslang/Public/ShaderLang.h>

#include <cstdio>
#include <fstream>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "vk/hdr_range.h"
#include "vk/reproj_shaders.h"

namespace gfx::rp {
#define SHADER(name) {#name, name}
const struct { const char *name, *text; } kAll[] = {
    SHADER(kVertex), SHADER(kNear), SHADER(kNearFree), SHADER(kTiles), SHADER(kTilesAround), SHADER(kId), SHADER(kFree), SHADER(kFreeShaded),
    SHADER(kGen), SHADER(kGenBehind), SHADER(kGenBehindShaded), SHADER(kGenMoving), SHADER(kLight), SHADER(kLightDeep), SHADER(kThen), SHADER(kHudMask),
    SHADER(kCast), SHADER(kCastAgain), SHADER(kCover), SHADER(kDeep), SHADER(kSpot),
};
}  // namespace gfx::rp

static bool compiles(const std::string& text, EShLanguage stage, std::string& log) {
    glslang::TShader shader(stage);
    const char* source = text.c_str();
    shader.setStrings(&source, 1);
    shader.setEnvInput(glslang::EShSourceGlsl, stage, glslang::EShClientVulkan, 100);
    shader.setEnvClient(glslang::EShClientVulkan, glslang::EShTargetVulkan_1_1);
    shader.setEnvTarget(glslang::EShTargetSpv, glslang::EShTargetSpv_1_3);
    const EShMessages messages = (EShMessages)(EShMsgSpvRules | EShMsgVulkanRules);
    if (!shader.parse(GetDefaultResources(), 450, ECoreProfile, false, false, messages)) return log = shader.getInfoLog(), false;
    glslang::TProgram program;
    program.addShader(&shader);
    if (!program.link(messages)) return log = program.getInfoLog(), false;
    std::vector<uint32_t> code;
    glslang::GlslangToSpv(*program.getIntermediate(stage), code);
    return !code.empty();
}

int main(int argc, char** argv) {
    if (argc != 2) return fprintf(stderr, "shader_test FOLDER_OF_reproj_shaders.h\n"), 2;
    glslang::InitializeProcess();
    int failed = 0;
    std::set<std::string> tried;
    for (const auto& shader : gfx::rp::kAll) {
        tried.insert(shader.name);
        const bool vertex = shader.text == gfx::rp::kVertex;
        for (const bool bright : {false, true}) {
            std::string log;
            const bool good = compiles(gfx::hdr::with_light_range(shader.text, bright), vertex ? EShLangVertex : EShLangFragment, log);
            printf("%s %s%s\n", good ? "ok  " : "FAIL", shader.name, bright ? " in HDR" : "");
            if (!good) printf("%s\n", log.c_str());
            failed += !good;
        }
    }
    size_t written = 0;
    for (const char* name : {"reproj_shaders.h", "reproj_shades.h"}) {
        std::ifstream file(std::string(argv[1]) + "/" + name);
        std::stringstream text;
        text << file.rdbuf();
        const std::string all = text.str();
        static const std::regex shader("const char\\* (k[A-Za-z]+) =");
        for (std::sregex_iterator at(all.begin(), all.end(), shader), end; at != end; ++at, ++written)
            if (!tried.count((*at)[1])) failed++, printf("FAIL %s is not in this test\n", (*at)[1].str().c_str());
    }
    if (written != tried.size()) failed++, printf("FAIL %zu shaders tried, %zu in the files\n", tried.size(), written);
    printf("%d failed\n", failed);
    return failed != 0;
}
