#pragma once

#include "z_types.h"

// main_loop() returns the previous frame while the next one renders (double buffering).
#define ZRAY_FRAME_LATENCY 1
// Static-light shadow masks (OPT 10); g_option_shadow_cache toggles them (key C).
#define ZRAY_SHADOW_CACHE 1

void dbg(const wchar_t* szFormat, ...);
bool init_world();
void deinit_world();
void main_loop(ScreenPixel* src_pixels);
void render_thread(BYTE thread_num, uint32_t start_gen);
struct PixelPos;
float trace(Vec3& o, Vec3& r, const PixelPos* px, Colour<float>& pixel, Colour<float>& glow);
// Material features; each has an on/off key.
#define ZRAY_SPECULAR 1
#define ZRAY_BUMP 1
#define ZRAY_REFLECT 1
#define ZRAY_REFLECT_CUTOFF 1
#define ZRAY_REFLECT_HALF 1
#define ZRAY_SOFT 1
#define ZRAY_AMBIENT 1
#define ZRAY_GLASS 1
#define ZRAY_FOG 1
#define ZRAY_SKY 1
extern std::string g_world_file;
#define ZRAY_SCREEN_PIXEL 1
inline bool trace_light(Vec3& o, Vec3& r, ZRay_Object* OBJ);
void threads_clear();
void render_text_overlay(SDL_Renderer* renderer);
inline void transform_camera();
void process_inputs(void);
extern float g_mouse_dx, g_mouse_dy;
extern bool g_mouse_captured;
extern bool g_mouse_click;		// it has gone down since the last frame
extern bool g_mouse_left;		// the left button is held (only counted while the mouse is captured)

inline void set_plane(ZRay_Object& Mesh, Vec3 s, Vec3 da, Vec3 db);
inline z_size_t create_plane(Vec3 s, Vec3 da, Vec3 db, Colour<float> c, int32_t tx, UV tx_mult);
inline z_size_t create_sphere(Vec3 s, float radius, Colour<float> c, int32_t tx, UV tx_mult);
inline z_size_t create_box(Vec3 s, Vec3 e, Colour<float> c, int32_t tx, UV tx_mult);
inline void rebuild_box(z_size_t mesh_idx, Vec3 s, Vec3 e);

void load_world(void);
