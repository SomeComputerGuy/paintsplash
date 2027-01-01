// Android window <-> renderer interface (called from the UI thread through JNI).
#pragma once
#include <cstdint>
#include <vector>

struct ANativeWindow;

namespace gfx {

// A new window surface (the renderer takes its own reference), or null when the surface is destroyed.
// Returns once the renderer no longer uses the previous window.
void set_window(ANativeWindow* w);

// Where the TV and GamePad images go, in window pixels. A zero-sized TV rect means "letterbox to
// the whole window".
struct ScreenRect {
    float x = 0, y = 0, w = 0, h = 0;
};
// tv.w < 0: the TV picture is not drawn (the app's "GamePad on demand" shows only the GamePad)
void set_layout(ScreenRect tv, ScreenRect drc, bool drcVisible, bool offTv);
void set_off_tv_drawn(bool offTv);
void set_page_drawn(bool page);
void set_scene_covered(bool covered);
void set_backdrop_tv(bool on);  // the TV picture in the GamePad picture's place (controller view)

// The GamePad picture on its own display (the second screen of dual-screen devices): its window
// surface, or null. The main window's layout then usually leaves the GamePad picture out.
void set_drc_window(ANativeWindow* w);
float drc_picture_aspect();  // width / height of the GamePad picture the game sent last

// write the Vulkan pipeline cache to disk (the app is going to the background)
void save_caches();

// performance overlay: {game fps, game frame time avg ms, worst ms, presented fps, frame generation GPU ms}
// over the last second, {game frames so far, their seconds}, then live {resolution scale, 3D view width,
// height, dynamic resolution's minimum (0 = off), its GPU busy share (-1 = off)} (any thread)
constexpr int kPerfStats = 12;
void perf_stats(float out[kPerfStats]);
// The last second of play (last_pictures.h); times are per picture of the game, 0 when not known
struct Play {
    bool current = false;  // a whole second at this place, with the frame rate, generation and graphics settings of now
    bool between = false;  // pictures are to be calculated between the game's
    double steady = 0;     // pictures a second
    double game_ms = 0, scale = 0;       // the lowest resolution scale
    float between_fixed_ms = 0, between_sized_ms = 0;  // the graphics chip's work for them: whatever the resolution, and at scale 1
    uint64_t place = 0;
    std::vector<float> with;  // those settings; only to be compared
};
Play last_play();
void note_game_time(uint64_t us);  // the game's own thread at work so far
void note_place(uint64_t place);   // any number that changes with the place, a battle and a loaded save
void note_pause(bool on);          // from the wish on: stopping the game slows the last pictures
// the running GPU driver's name and version ("" before the renderer started)
const char* driver_info();
const char* gpu_name();
// the shader cache's replay at start (vk_draw.cpp): {state 0 not started / 1 loading / 2 done, bytes
// read, file size, shader variants prepared}, for the app's loading screen
void cache_progress(uint64_t out[4]);
// an installed GPU driver was chosen but couldn't be loaded: the system's runs
bool driver_fallback();

// rendering resolution scale (the app's setting); applied from the next frame on (any thread)
void set_resolution_scale(float scale);
void set_drc_resolution_scale(float scale);
void set_tv_physical(uint32_t w, uint32_t h);
void set_drc_physical(uint32_t w, uint32_t h);
void tv_physical(uint32_t& w, uint32_t& h);
uint32_t drc_physical();
// dynamic resolution's lowest scale, 0 = off (vk_dynres.cpp)
void set_dynamic_resolution_min(float min);
float dynamic_resolution_min();
void hold_dynamic_resolution(bool on);  // the full setting meanwhile; after it dynamic resolution goes on where it was
bool dynamic_resolution_possible();
bool vsync_usual();
bool vsync_off_tears();
bool vsync_matters();
void trim_memory();      // Android runs low on memory: pipelines unused lately are freed (any thread; vk_draw.cpp)
void set_memory_headroom(int mb);  // MB above Android's low-memory line
void set_memory_threshold(int mb);  // Android's low-memory line itself (dynres reads /proc/meminfo against it)

// frame generation settings (the app's menu); applied from the next frame on (any thread)
void request_frame_generation(bool on, const char* dll, bool quality, float flowScale, int multiplier, bool uiDetection);
// built-in in-between frames (reproj.cpp): 0 off, 1 or 2 for 60 fps, 4 for 120 fps; it goes before LSFG
void request_builtin_frame_generation(int multiplier);
bool builtin_frame_generation();

// how the TV picture fills its area: 0 original aspect ratio (bars), 1 stretched, 2 filled (cut), 3 more of the scene: above and below up to 16:10, at the sides up to 21.5:9
void set_tv_aspect(int mode);
int tv_aspect();
int picture_shape();  // the same for the one picture of a single screen, 0 while there are two
float tv_taller();  // height of the picture to draw over that of 16:9
float tv_wider();   // the same for the width
void set_dark_sides(float dark);  // the parts of a wide picture beyond 16:9 fade to black
void set_drc_shape(int shape);
void set_drc_spread(float aspect, bool whole);
void set_cut(uint32_t parts, float missingLeft, float missingRight, float white);
bool cut_full();
void set_drc_hidden(bool hidden);
void set_drc_entry(bool on, float paper);
void set_drc_asleep(bool asleep);
bool drc_asleep();
void set_drc_unseen(bool unseen);
void set_drc_back(uint32_t rgb);
int drc_ready();
void set_game_drawn(bool drawn);
void set_game_step(int parts);  // native_rate::kStepParts are 1/30 s
bool game_shown();
bool drc_spread();
uint64_t frames_submitted();
uint64_t frames_finished();
int drc_shape();
void drc_physical(uint32_t& w, uint32_t& h);
bool aniso_enabled();
void set_aniso(bool v);
bool vsync();
void set_vsync(bool v);
void forget_vsync();  // back to what is usual
void set_vsync_by_rate(bool on);  // what counts as long as the player has not chosen
void set_drc_window_tv(bool on);
int bloom_strength();
void set_bloom_strength(int pct);
bool fsr();  // pictures smaller than their place on the display are enlarged with FSR 1
void set_fsr(bool on);
void set_sharpening(int pct);  // 0 to 100
void set_saturation(int pct);  // these: 100 is the game's own picture
void set_brightness(int pct);
void set_contrast(int pct);
void set_gamma(int pct);
int shadows();
void set_shadows(int v);
bool sharp_shadows();
void set_sharp_shadows(bool v);
bool sharp_shadows_left_out();  // on, but there is no memory for the larger maps: the game's own size (any thread)
void set_hdr_white(int nits);  // cd/m2; 0: automatic
bool hdr_running();            // the setting, as it was when the game started
// the display of the TV picture's window, or of the second one: whether it can show HDR now, how bright the system shows white on it and how bright it can get
// (cd/m2, 0 unknown; on macOS its white counts as 200)
void set_hdr_display(bool on, float white, float peak, bool second = false);
enum class HdrOffer { Yes, NoDisplay, NoDriver };
HdrOffer hdr_offer();
bool edge_smoothing();
void set_edge_smoothing(bool v);
bool smaa();  // edges are smoothed with SMAA, not with the game's own way
void set_smaa(bool v);
bool depth_of_field();
void set_depth_of_field(bool v);
bool fast_shaders();
void set_fast_shaders(bool v);
void request_capture();

}  // namespace gfx
