// SPDX-License-Identifier: MPL-2.0
#pragma once
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace game_programs {

struct Stage {
    std::vector<uint8_t> code;
    std::vector<std::pair<uint16_t, uint32_t>> regs;     // context registers (from 0xA000)
};
// One pair of the game's own graphics programs, as its files hold it
struct Program {
    uint32_t family = 0;                                 // programs with one purpose, which the game draws with the same kind of state
    uint32_t options = 0;                                // the choices that tell the programs of a family apart, without the number of bones
    uint32_t bones = 0;
    uint32_t vs = 0, ps = 0;                             // in stages
};
struct Layout {
    std::vector<uint8_t> fetch;
    std::vector<uint16_t> strides;
    uint32_t bones = 0;
};
struct State {
    uint32_t polygon = 0, depth = 0, alphaTest = 0, colour = 0, blend = 0;
};
// A program with the vertex layout and draw state that a model of the game asks for
struct Use {
    uint32_t program = 0, layout = 0, state = 0, models = 0;
};
// A file the game opens for a place (its path below content/) and what the models in it ask for
struct Place {
    std::string file;
    std::vector<uint32_t> uses;                          // places in Found::uses
};
struct Found {
    std::vector<Stage> stages;
    std::vector<Program> programs;
    std::vector<Layout> layouts;
    std::vector<State> states;
    std::vector<Use> uses;                               // the most common first
    std::vector<Place> places;
    uint64_t bytesRead = 0;
};

bool read(const std::string& content, Found& out);
bool save(const std::string& path, uint64_t key, const Found& found);
bool load(const std::string& path, uint64_t key, Found& out);

}
