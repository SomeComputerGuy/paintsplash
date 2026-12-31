// GX2 command stream.
//
// Every GX2 API call that affects the GPU produces a command. Outside of
// display-list recording, commands execute immediately against the current
// register file and the renderer. While a display list is being recorded
// (GX2BeginDisplayListEx .. GX2EndDisplayList), commands are appended to the
// guest buffer instead and execute whenever the list is called.
//
// The encoding is our own (native-endian 32-bit words):
//   word 0: op | (payload word count << 8)
//   word 1..n: payload
#pragma once
#include <cstdint>
#include <initializer_list>
#include <vector>

struct Cpu;

namespace gx2 {

enum Op : uint32_t {
    OP_NOP = 0,
    OP_SET_REGS,        // first register, values...
    OP_DRAW,            // prim, count, baseVertex, instances
    OP_DRAW_INDEXED,    // prim, count, indexType, indexAddr, baseVertex, instances
    OP_CLEAR_COLOR,     // GX2ColorBuffer*, r, g, b, a (float bits)
    OP_CLEAR_DEPTH,     // GX2DepthBuffer*, depth (float bits), stencil, flags
    OP_CLEAR_BUFFERS,   // GX2ColorBuffer*, GX2DepthBuffer*, r, g, b, a, depth, stencil, flags
    OP_COPY_SURFACE,    // src GX2Surface*, srcMip, srcSlice, dst GX2Surface*, dstMip, dstSlice
    OP_COPY_TO_SCAN,    // GX2ColorBuffer*, target (1 = TV, 4 = DRC)
    OP_CALL,            // display list address, size in bytes
    OP_SET_CONTEXT,     // GX2ContextState* (0 = none)
    OP_INVALIDATE,      // flags, address, size
    OP_EXPAND_COLOR,    // GX2ColorBuffer*
    OP_EXPAND_DEPTH,    // GX2DepthBuffer*
    OP_LAYOUT_ROOT,     // nw::lyt root pane: drawn into the target bound now (which screen it goes to)
    // host-only (render queue)
    OP_FLUSH,           // submit queued GPU work
    OP_DRAW_DONE,       // wait for the GPU to finish
    OP_SWAP,            // present
    OP_SETUP_CONTEXT,   // GX2ContextState*: allocate shadow state and make it current
    OP_FENCE,           // fence id: the game thread waits until the render thread got here
    OP_WARM,            // the game holds without frames (gx2::warm_while_held): warm the shader cache
    OP_FRAMEGEN_CAMERA, // 60 fps (generated): the frame's camera (scene_camera::View)
    OP_STREAMOUT_CTX,
    OP_QUERY,
    OP_SPECIAL_STATE,
    OP_CALL_PM4,
    OP_VTX_SEMANTICS,
    OP_DRC_BLACK,
    OP_TITLE_SHOW,
    OP_TITLE_PICTURE,
    OP_TITLE_SHAPE,
    OP_SHOW_AGAIN,
    OP_SHOW_PAGE,
    OP_LEAVE,
    OP_COME_BACK,
    OP_SHADOW_BLOCKS,
    OP_STILL_PICTURE,   // still_picture.h: 0 begin, 1 draw for payload[1] ms, 2 end
    OP_COUNT
};

// emit a command (records into the active display list, or executes now)
void emit(Op op, const uint32_t* payload, uint32_t n);
inline void emit(Op op, std::initializer_list<uint32_t> payload) { emit(op, payload.begin(), (uint32_t)payload.size()); }
void query_exec(uint32_t q, uint32_t type, uint32_t begin);
uint32_t special_state(uint32_t id);
void emit_now(Op op, const uint32_t* payload, uint32_t n);

// register writes
void set_reg(uint32_t reg, uint32_t value);
void set_regs(uint32_t first, const uint32_t* values, uint32_t count);

// while the game thread holds without drawing (the save state picker at the start): the renderer
// builds cached shaders and pipelines meanwhile, as it does a few per frame in play
void warm_while_held();
void show_again();
void show_page();
void still_picture(uint32_t what, uint32_t ms);
bool picture_kept();
void leave();
void come_back();
void drain_render();
void sync_render();
void draw_done(Cpu* c);  // GX2DrawDone
void title_picture(uint32_t colorBuffer, uint32_t kind, const float view[3]);
void set_viewport(float x, float y, float w, float h, float n, float f);

// the live register file used for execution
uint32_t* regs();

// execute a sequence of encoded commands
void execute(const uint32_t* words, uint32_t count);

void apply_regs_exec(uint32_t first, const uint32_t* values, uint32_t count);
bool display_list_recording();
void pm4_execute_payload(const uint32_t* payload, uint32_t count);
void pm4_ss_save_copies(std::vector<uint32_t>& out);
void pm4_ss_load_copies(const uint32_t* p, uint32_t n);

// float <-> bits helpers for command payloads
inline uint32_t fbits(float f) { uint32_t u; __builtin_memcpy(&u, &f, 4); return u; }
inline float bitsf(uint32_t u) { float f; __builtin_memcpy(&f, &u, 4); return f; }

}  // namespace gx2
