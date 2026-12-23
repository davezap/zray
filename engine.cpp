#include <condition_variable>
#include <bit>
#include <cmath>
#include <cstdarg>
#include <cstring>
#include <cwchar>
#if !defined(ZRAY_NO_SIMD) && (defined(_M_X64) || defined(__x86_64__))
#define ZRAY_X86 1
#include <immintrin.h>
#endif
#include <memory>
#include <chrono>
#include <algorithm>
#include <map>
//#define _CRT_SECURE_NO_WARNINGS
#include <cstdio>
#include <cstdlib>
#include <string>
#include <format>
#include <iostream>
#include <fstream>
#include <thread>
#include <future>
#include <vector>
#include <random>
#include <atomic>
#include <mutex>

#include "z_types.h"
#include "z_helpers.h"
#include "dome.h"
#include "geodesic.h"
#include "physics.h"
#include "krill.h"
#include "fin.h"
#include "tube.h"
#include "optic.h"
#include "video.h"
#include "sound.h"
#include "config.h"
#include "engine.h"
#include "model.h"
#include "neon.h"



//unsigned int gro_screen_len = 0;
//unsigned int gro_screen_width_half = 0;
//unsigned int gro_screen_height_half = 0;

const unsigned int gro_screen_len = SCREEN_WIDTH * SCREEN_HEIGHT;
const unsigned int gro_screen_width_half = (SCREEN_WIDTH / 2);
const unsigned int gro_screen_height_half = (SCREEN_HEIGHT / 2);

// Core rendering variables. //////

Uint64 g_render_timer;			// Tracks the number of ms to render one frame
Uint64 g_render_timer_lowest = 10000;
Uint64 g_fps_timer = 0;			// Tracks time for FPS counter.
int g_fps_timer_low_pass_filter = 0;
float gro_sub_sample_size = 0;



long g_eye;						// fp distance from screen
long gro_eye;					// read only copy for threads if needed.
Colour<float> g_light_ambient;	// global additive illumination 
std::atomic<float> gatm_exposure(1.0f);
// ---- Auto-exposure --------------------------------------------------------------------------------------------
// Like an eye or a camera: it meters the whole picture, not its brightest pixel, so a small bright thing (a caustic,
// a lamp-lit box, daylight at the end of a corridor) is allowed to be bright instead of darkening everything else.
// Each frame every thread counts its pixels' brightness, before exposure, into a histogram of quarter stops. The
// exposure aims to put the picture's average (in stops, leaving out the darkest 2% and brightest 5%) at EXPO_KEY,
// unless that would push the brightest 10% near white, then moves there smoothly: faster when it has to darken, as eyes do.
// What's still too bright rolls off gently to white (see tone()), and only well past white turns pink.
const int EXPO_BINS = 80;					// quarter stops from 2^-12 up to 2^8
const float EXPO_KEY = 0.36f;				// where the average goes (0 to 1 on screen)
const float EXPO_BRIGHT_SHARE = 0.9f, EXPO_BRIGHT_TOP = -0.25f;	// this share of the picture is kept below this many stops under white
const float EXPO_MIN = -5, EXPO_MAX = 1.5f;	// the exposure's range, in stops
const float EXPO_DARKEN = 0.35f, EXPO_BRIGHTEN = 0.9f;	// seconds it takes to get two thirds of the way there
std::atomic<uint32_t> g_meter[EXPO_BINS];
float g_exposure_stops = 0;					// the exposure now, in stops (log2 of gatm_exposure)
int g_exposure_snap = 1;					// go straight to the right exposure for this many frames: 1 at the start, 2 after a jump (the first still meters the place you left)
bool g_option_overexposed = true;			// show what's far too bright in pink
Uint64 g_exposure_ticks = 0;
static inline int meter_bin(float l)
{
	uint32_t bits; std::memcpy(&bits, &l, 4);
	const int i = static_cast<int>(bits >> 21) - (115 << 2);		// 4 x (stops above 2^-12) + the top 2 bits of the mantissa
	return i < 0 ? 0 : i >= EXPO_BINS ? EXPO_BINS - 1 : i;
}
// Once a frame, from the last frame's histogram.
static void update_exposure()
{
	uint32_t h[EXPO_BINS]; uint64_t n = 0;
	for (int i = 0; i < EXPO_BINS; i++) { h[i] = g_meter[i].exchange(0, std::memory_order_relaxed); n += h[i]; }
	const Uint64 now = SDL_GetTicks();
	const float dt = std::min((now - g_exposure_ticks) * 0.001f, 0.1f);
	g_exposure_ticks = now;
	if (n == 0) return;
	// Average stops, leaving out the ends.
	const double lo = n * 0.02, hi = n * 0.95;
	double seen = 0, sum = 0, w = 0; float bright = -12;
	for (int i = 0; i < EXPO_BINS; i++) {
		const double a = std::max(lo - seen, 0.0), b = std::min(hi - seen, static_cast<double>(h[i]));
		if (b > a) { sum += (b - a) * ((i + 0.5) / 4 - 12); w += b - a; }
		if (seen < n * EXPO_BRIGHT_SHARE) bright = (i + 1.0f) / 4 - 12;
		seen += h[i];
	}
	if (w <= 0) return;
	// ...but a big bright patch (a lit wall filling a quarter of the view) isn't let go past white.
	const float target = std::clamp(std::min(std::log2(EXPO_KEY) - static_cast<float>(sum / w), EXPO_BRIGHT_TOP - bright), EXPO_MIN, EXPO_MAX);
	if (g_exposure_snap > 0) { g_exposure_stops = target; g_exposure_snap--; }
	else g_exposure_stops += (target - g_exposure_stops) * (1 - std::exp(-dt / (target < g_exposure_stops ? EXPO_DARKEN : EXPO_BRIGHTEN)));
	gatm_exposure = std::exp2(g_exposure_stops);
}
// Bright parts roll off towards white instead of stopping dead at it, so a white box in lamplight keeps some shading.
// Up to TONE_KNEE nothing changes. Past white, it fades to pink by TONE_PINK times white, if that's switched on.
const float TONE_KNEE = 0.7f, TONE_PINK0 = 2.5f, TONE_PINK = 5.0f;
static inline float tone(float x) { return x <= TONE_KNEE ? x : TONE_KNEE + (1 - TONE_KNEE) * (1 - std::exp(-(x - TONE_KNEE) / (1 - TONE_KNEE))); }
// `matte`: how bright the part that may turn pink is (0 for none). `over`: how pink that makes it, 0 to 1.
static inline float pinkness(float matte) { return std::clamp((matte - TONE_PINK0) / (TONE_PINK - TONE_PINK0), 0.0f, 1.0f); }
static inline void tone_over(Colour<float>& p, float over)
{
	const float m = std::max(p.r, std::max(p.g, p.b));
	if (m <= TONE_KNEE) return;
	p.r = tone(p.r); p.g = tone(p.g); p.b = tone(p.b);
	if (over > 0) { p.r += (1 - p.r) * over; p.g -= p.g * over; p.b += (1 - p.b) * over; }
}
static inline void tone_map(Colour<float>& p, float matte) { tone_over(p, pinkness(matte)); }
thread_local Vec3  gtl_intersect;	// ray plane intersection point
thread_local UV gtl_surface_uv;
thread_local float gtl_matrix[4][4];

// pointer to our display surface. Note that all threads
// activly write to this buffer, but if we're careful they will 
// never write to the same address.
ScreenPixel* g_pixels = NULL;

int gro_screen_divisor; // ... All other pixels are made the same colour.




// Multithreaded rendering.	///////

#define MAX_THREADS 128			// I mean, how many is too many?
#ifdef _DEBUG
BYTE g_threads_requested = 1;	// It's way easyer to debug a single thread.
int g_screen_divisor = 3;	// This is the step the x/y pixel loops, 2 = half screen resolution
#else
BYTE g_threads_requested = 6;	// Only if the processor won't say how many it can run: see init_world().
int g_screen_divisor = 1;	// This is the step the x/y pixel loops, 2 = half screen resolution
#endif

size_t g_threads_allocated = 0;	// Currently allocated threads.

std::vector<std::thread> g_threads;
std::atomic<bool> gatm_threads_exit_now(false);

// Frame start/finish signalling (OPT 6). Two atomics replace the old mutex + 3 condition variables:
//  - main bumps gatm_frame_gen to start a frame; threads sleep in gatm_frame_gen.wait(last_seen).
//  - each thread decrements gatm_threads_busy when done; the last one sets gatm_frame_done and wakes main.
// std::atomic::wait/notify (C++20) map to WaitOnAddress/WakeByAddress on Windows (futex on Linux).
std::atomic<uint32_t> gatm_frame_gen(0);
std::atomic<int> gatm_threads_busy(0);
const int TILE_SIZE = 40;				// pixels
std::atomic<uint32_t> gatm_frame_done(0);
std::atomic<int> gatm_next_tile(0);
// Slowest tiles first. Each tile is timed, and the next frame hands them out in that order, so what's left at the end of a
// frame is quick ones: nobody waits for one slow tile that started last.
std::vector<int> g_tile_order;			// which tile is handed out when
std::vector<uint32_t> g_tile_took;		// per tile: how long it took last time, in ticks of SDL_GetPerformanceCounter()
static void order_tiles(size_t n)
{
	if (g_tile_order.size() != n) { g_tile_order.resize(n); for (size_t k = 0; k < n; k++) g_tile_order[k] = static_cast<int>(k); g_tile_took.assign(n, 0); return; }
	std::sort(g_tile_order.begin(), g_tile_order.end(), [](int a, int b) { return g_tile_took[a] != g_tile_took[b] ? g_tile_took[a] > g_tile_took[b] : a < b; });
}

// ---- The after-stage ----------------------------------------------------------------------------------------------
// What needs the whole picture at once, like bloom (see bloom.h), is done by the same threads once every tile is drawn.
// The tiles then leave their pixels in g_after, exposed but not rolled off to white yet, and the last step puts them on the
// screen. Each tile first goes in an AfterTile, which also has how far away each pixel is, for what may want it: see after_tile(). With nothing to do afterwards there are no steps, and the tiles go straight to
// the screen as they always did.
// Each step is cut into jobs that the threads take from a counter, and the next step starts when the last job is done, not
// when the last thread has turned up: one that's busy elsewhere holds nobody up.
struct AfterPixel { float r, g, b, dist; };
const int TILES_X = SCREEN_WIDTH / TILE_SIZE, TILES_Y = SCREEN_HEIGHT / TILE_SIZE;
struct AfterTile { AfterPixel p[TILE_SIZE][TILE_SIZE + 8] = {}; float mark[TILE_SIZE][TILE_SIZE + 8] = {}; };	// mark: how pink it is (see tone_map), or -1 for a lamp, which is shown as it is. The spare 8 stay 0
struct alignas(64) AfterEight { uint16_t r[8], g[8], b[8], mark[8]; };		// 8 pixels side by side, in half the space (see bloom.h)
static_assert(SCREEN_WIDTH % 8 == 0 && TILE_SIZE % 8 == 0);
std::vector<AfterEight> g_after;
struct AfterStep { int jobs; void (*work)(int job); };
std::vector<AfterStep> g_after_steps;	// this frame's
const int AFTER_MOST = 16;				// steps
struct alignas(64) AfterCount { std::atomic<int> next{ 0 }, left{ 0 }; };
static AfterCount g_after_count[AFTER_MOST];
alignas(64) static std::atomic<int> gatm_tiles_left(0);
float g_bloom = 0, gro_bloom = 0;		// how strong the glow round bright things is: world.json "bloom": { "strength" }; and this frame's, 0 = off
bool g_option_bloom = true;
bool g_soft_bloom = false;		// does any material glow more or less than usual ("bloom")? Then, for each tile that shows one, how much each of its pixels does:
static std::vector<float> g_soft; static std::vector<uint8_t> g_soft_tile;
thread_local const ZRay_Object* tl_eye_met = nullptr;		// what the last trace_eye() met
static void after_plan();
static void after_tile(int t, const AfterTile& T);
// Steps are short, so look for a while before going to sleep.
static void wait_for_none(std::atomic<int>& left)
{
	for (int k = 0; k < 2000; k++) { if (left.load() == 0) return; SDL_CPUPauseInstruction(); }
	for (int n; (n = left.load()) != 0; ) left.wait(n);
}
static inline void one_less(std::atomic<int>& left) { if (left.fetch_sub(1) == 1) left.notify_all(); }
#ifdef ZRAY_AFTER_TIMES		// for bloom_t's "parts": when each step ended, and how much work it was for all the threads together
std::atomic<Uint64> g_after_end[AFTER_MOST + 1], g_after_work[AFTER_MOST + 1];
#endif
static void after_work()
{
	wait_for_none(gatm_tiles_left);
	for (size_t s = 0; s < g_after_steps.size(); s++) {
		const AfterStep& S = g_after_steps[s]; AfterCount& C = g_after_count[s];
		for (int job; (job = C.next.fetch_add(1)) < S.jobs; ) {
#ifdef ZRAY_AFTER_TIMES
			const Uint64 t0 = SDL_GetPerformanceCounter(); S.work(job); const Uint64 t1 = SDL_GetPerformanceCounter(); g_after_work[s + 1] += t1 - t0; if (C.left.load() == 1) g_after_end[s + 1] = t1;
#else
			S.work(job);
#endif
			one_less(C.left);
		}
		wait_for_none(C.left);
	}
}

// Double buffering (OPT 7): threads render frame N+1 into one buffer while the caller of main_loop()
// copies frame N (the other buffer) to the window, draws the overlay and presents.
std::vector<ScreenPixel> g_frame_buf[2];
int g_frame_back = 0;				// buffer the threads are (or were last) rendering into
bool g_frame_in_flight = false;		// a frame was started and main_loop() hasn't collected it yet
bool g_frame_have_prev = false;		// g_frame_buf[g_frame_back] holds a finished frame
Uint64 g_frame_kick_ticks = 0;		// when the frame in flight was started
Uint64 g_frame_done_ticks = 0;		// written by the last thread to finish, before it sets gatm_frame_done

// Wait for the frame in flight (if any) to finish. Threads are idle afterwards.
static void frame_collect()
{
	if (!g_frame_in_flight) return;
	gatm_frame_done.wait(0);
	g_frame_in_flight = false;
	g_render_timer = g_frame_done_ticks - g_frame_kick_ticks;
}



// Scene definitions. ////////////////

std::vector<ZRay_Object> g_objects;	// All objects
std::vector<Tube> g_tubes;				// cylinders and capsules. Each belongs to a ball that holds it (ZRay_Object::tube)
std::vector<Fin> g_fins;				// each belongs to a ball that holds it (ZRay_Object::fin)
z_size_t g_objects_cnt;			// ...and number off

std::vector<ZRay_Object*> g_objects_shadowers; // Ob[]'s here after transforms, rotate, and frustum check.
z_size_t g_objects_shadowers_cnt;

std::vector<ZRay_Object*> g_objects_in_view;	// back-face culled subset of g_objects_shadowers, 
z_size_t g_objects_in_view_cnt;			// this is what the camera can see.

std::vector<Light> g_lights;
std::vector<Light*> g_lights_active;
z_size_t g_lights_cnt;				// Number of lights
z_size_t g_lights_active_cnt;

z_size_t g_textures_cnt = 0;
std::shared_ptr<Texture> g_textures[32];		// shared with g_texture_cache, so a picture is in memory once

Vec3 g_camera_angle = { 0, 0, 0 };				// View Point Angle
Vec3 g_camera_position;				// View Point Pos
Camera g_camera;
thread_local Camera gtl_camera;



// user options.. ////////////
// Mouse look. Main.cpp adds up movement while the mouse is captured; process_inputs() uses it once per frame.
float g_walk_speed = 0;					// how fast you're walking now, eased (see process_inputs)
float g_mouse_dx = 0, g_mouse_dy = 0;	// pixels since the last frame
float g_mouse_sensitivity = 0.15f;		// degrees per pixel
bool g_mouse_captured = false;
bool g_mouse_left = false;
bool g_mouse_click = false;				// the left button has gone down since the last frame, however briefly
float g_movement_multiplier = 1;// multiplier for holding left-Shift or left-Crtl for movement.
bool g_option_shadows;
bool g_option_lighting;
bool g_option_render_lights;
bool g_option_antialias;
bool g_option_textures;
bool g_option_specular = true;
bool g_option_bump = true;
bool g_option_glow = true;	// things that shine by themselves
std::vector<NeonSign> g_signs;
int g_reflect_depth = 2;	// most bounces a reflection may take, 0 = reflections off



// Demo specific variables..///////
 
std::string g_world_file = "world.json";	// or the one named on the command line
z_size_t g_sky_texture_idx;		// Skybox texture, if any.
extern bool g_use_simd;
Vec3 box_angle = { 0,0,0 };
const z_size_t NONE = static_cast<z_size_t>(-1);
z_size_t g_box_idx = NONE;		// spinning cube!! 
static void flap();						// the whale's flippers (see Flippers)
static void see_krill();
static bool lift_moving();				// you're riding in one, between doors (see Lifts)
float g_anim_t = 0;				// seconds, for what moves by itself (a starship's screens, the view at warp); set between frames
// The starship (see starship.h): the room you hear its hum in, how loud, and which way it's going (for the view at warp).
struct Starship {
	std::string room_name; int room = -1; float hum = 0.5f; Vec3 ahead = { 0, 0, -1 };
	std::string song_name; int song = -1;		// the room with the whale in ("song"): it sings there, and faintly through an open door
	std::vector<std::string> aboard_names; uint32_t aboard = 0;		// other rooms on the ship ("aboard"): the hum's there too
	bool on(int r) const { return r >= 0 && (r == room || (aboard >> r) & 1); }
} g_ship;
// Sliding doors: leaves that slide aside as you come near, and back when you go. Each leaf is a block (see physics.h)
// that only this moves. While a door is shut, the rooms either side of it can't see each other.
struct Door { std::vector<int> leaves; std::vector<physics::V2> slide; physics::V2 at; float near_ = 220, open = 0; int rooms[2] = { -1, -1 }; std::string between[2]; bool opening = false; };
std::vector<Door> g_doors;
extern physics::World g_phys;
z_size_t g_box_texture = -1;
z_size_t g_panda_ball_idx = -1;



void dbg(const wchar_t* szFormat, ...)
{
#ifdef _DEBUG
	wchar_t  szBuff[1024];
	va_list arg;
	va_start(arg, szFormat);
	std::vswprintf(szBuff, 1024, szFormat, arg);
	va_end(arg);
	std::wcout << szBuff;
#endif
}


// called once by SDL_AppInit()
bool init_world()
{
	g_exposure_snap = 1;
#if defined(__AVX512F__) && defined(ZRAY_X86)
	g_use_simd = SDL_HasAVX512F();
#elif defined(ZRAY_X86)
	g_use_simd = SDL_HasAVX2();
#endif

	g_sky_texture_idx = 0;


	g_eye = -600;//TMS = -300;
	g_option_antialias = false;
	g_option_shadows = true;
	g_option_textures = true;
	g_option_lighting = true;
	g_option_render_lights = true;

#ifndef _DEBUG
	// One render thread for each one the processor can run. 0 means it couldn't tell, so keep the default.
	if (const unsigned n = std::thread::hardware_concurrency()) g_threads_requested = static_cast<BYTE>(std::min<unsigned>(n, MAX_THREADS));
#endif

	g_light_ambient = { 1.0, 0.08, 0.08, 0.08 };

	load_world();

	return true;
}

// Called once by SDL_AppQuit()
static void bounce_stop();
void deinit_world()
{
	video_close();
	threads_clear();
	extern void water_stop(); water_stop();
	bounce_stop();

	for (z_size_t i = 0; i < g_textures_cnt; i++) {
		if (g_textures[i] && g_textures[i]->pixels_normal) SDL_free(g_textures[i]->pixels_normal);
		if (g_textures[i]) g_textures[i]->pixels_normal = NULL;
		
	}
}


// called by SDL_AppIterate() and capped to max SCREEN_FPS_MAX
void main_loop(ScreenPixel* src_pixels)
{
	bool offscreen = false;

	// Finish the frame started by the previous call. Everything below changes shared scene
	// state, so it must only run while the threads are idle.
	frame_collect();
	if (g_frame_buf[0].empty()) {
		g_frame_buf[0].resize(gro_screen_len);
		g_frame_buf[1].resize(gro_screen_len);
	}
	const ScreenPixel* finished = g_frame_have_prev ? g_frame_buf[g_frame_back].data() : nullptr;

	process_inputs();

	gro_sub_sample_size = float(gro_screen_divisor) / 5218.9524 * 2;

	z_size_t a = 0;
	if (g_panda_ball_idx != -1)
	{
		//g_objects[g_panda_ball_idx].radius_squared = 8000;
		//g_objects[g_panda_ball_idx].s.y = 0;
		if (g_objects[g_panda_ball_idx].radius_squared <= 8000)
		{			
			g_objects[g_panda_ball_idx].radius_squared *= 1 + (8050 - g_objects[g_panda_ball_idx].radius_squared) / 40000;
			g_objects[g_panda_ball_idx].s.y = 100 - std::sqrt(g_objects[g_panda_ball_idx].radius_squared);
		}
	}
	
	box_angle.z += 0.1f;
	box_angle.y += 1.0f;
	box_angle.roll360();

	Matrix44 mtrx;
	mtrx.rotate(box_angle);

	if (g_box_idx != NONE) rebuild_box(g_box_idx, { -25, -25, -25 }, { 50, 50, 50 });
	if (g_box_idx != NONE) for (a = g_box_idx; a < g_box_idx + 6; a++)
	{
		mtrx.transform(g_objects[a].s);
		mtrx.transform(g_objects[a].dA);
		mtrx.transform(g_objects[a].dB);
		mtrx.transform(g_objects[a].dAu);
		mtrx.transform(g_objects[a].dBu);
		mtrx.transform(g_objects[a].n);
		mtrx.transform(g_objects[a].nu);
		g_objects[a].gA = g_objects[a].dAu; g_objects[a].gB = g_objects[a].dBu;
	}


	flap();
	transform_camera();
	see_krill();

	// Check the number of requested threads is running and start them if not.
	if (g_threads_requested != g_threads_allocated)
	{
		BYTE thd = 0;

		threads_clear();	// tier down existing thread pool.

		if (g_threads_requested < 1) g_threads_requested = 1;
		if (g_threads_requested > MAX_THREADS) g_threads_requested = MAX_THREADS;

		// Work is split into tiles that threads pull from a shared counter, so threads need no fixed area.
		uint32_t start_gen = gatm_frame_gen.load();
		for (thd = 0; thd < g_threads_requested; thd++)
			g_threads.emplace_back(std::thread(render_thread, thd, start_gen));
		g_threads_allocated = g_threads.size();
	}

	/////////////////////////////////////////
	/// Start normal render pass starts here.

	// All threads are idle here: the previous frame finished before main_loop returned.

	// Make copies of all variables that are used by threads that may
	// change during the rendering pass. App usually crashes if you don't.
	gro_screen_divisor = g_screen_divisor;
	gro_eye = g_eye;

	update_exposure();
	g_anim_t = static_cast<float>(SDL_GetTicks() % 3600000) * 0.001f;
	for (size_t l = 0, w = 0; l < g_lights.size(); l++) if (g_lights[l].warp) {		// the light from space flickers
		const float k = ship::warp_light(g_anim_t, static_cast<int>(w++));
		g_lights[l].colour = { 0, g_lights[l].base.b * k, g_lights[l].base.g * k, g_lights[l].base.r * k };
	}


	// Render the next frame into the other buffer.
	g_frame_back ^= 1;
	g_pixels = g_frame_buf[g_frame_back].data();

	g_frame_kick_ticks = SDL_GetTicks();
	// Start the frame: reset the tile counter and the busy count, then wake every thread at once.
	order_tiles(static_cast<size_t>(SCREEN_WIDTH / TILE_SIZE) * (SCREEN_HEIGHT / TILE_SIZE));
	gatm_next_tile.store(0);
	gro_bloom = g_option_bloom ? g_bloom : 0;
	after_plan();
	gatm_tiles_left.store(static_cast<int>(g_tile_order.size()));
	for (size_t s = 0; s < g_after_steps.size(); s++) { g_after_count[s].next.store(0); g_after_count[s].left.store(g_after_steps[s].jobs); }
	gatm_frame_done.store(0);
	gatm_threads_busy.store(static_cast<int>(g_threads_allocated));
	gatm_frame_gen.fetch_add(1);
	gatm_frame_gen.notify_all();

	g_frame_in_flight = true;

	// While the threads work, hand the previous frame to the caller. The caller then uploads,
	// draws the overlay and presents, all overlapped with rendering. Costs one frame of latency.
	if (finished) std::memcpy(src_pixels, finished, gro_screen_len * sizeof(ScreenPixel));
	g_frame_have_prev = true;

}




// ---- Sky ------------------------------------------------------------------------------------------
// The sky is blue because air scatters blue light more than red. Looking straight up you see through little
// air; near the horizon you look through a lot, so every colour has been scattered and it goes pale. At sunset
// the sunlight itself has crossed a lot of air, and has lost its blue on the way. Mist scatters all colours
// alike, mostly straight ahead, which makes the glow round the sun.
// That's two terms, air and mist. How strong each is depends only on how high you look, so it's worked out
// once for 257 heights whenever the sun moves. How they spread depends only on the angle to the sun.
bool g_sky_on = false;
const float SKY_ALPHA = 0.001f;		// marks a sky pixel: it counts towards the exposure, but clips to white, not pink
float g_sky_time = 12;					// hour of the day: the sun is up from 6 to 18
float g_sky_mist = 0.03f;
Colour<float> g_sky_ground = { 0,0.2f,0.25f,0.25f };	// what's below the horizon where there's nothing else
Vec3 g_sun = { 0,-1,0 };				// towards the sun
Colour<float> g_sun_light = { 0,0,0,0 };
static float g_sky_air[257][3], g_sky_glow[257][3];	// r, g, b by height: index = 256 * sqrt(height)
static float g_sky_up = 0;				// how strong the sun is, 0 at night
const float SUN_FAR = 100000;
// How much brighter daylight is than the room's lamps. Real daylight is hundreds of times brighter than a room; an
// eye copes by adapting, and so does auto-exposure. Seen from a dark corridor, the outside is then properly bright.
float g_daylight = 1;					// world.json: "sky": { "daylight" }			// the sun is a lamp this far off, so everything that works for lamps works for it

static inline Colour<float> sky_colour(const Vec3& d)
{
	const float h = std::sqrt(std::max(-d.y, 0.0f)) * 256;
	const int i = std::min(static_cast<int>(h), 255); const float f = std::min(h - i, 1.0f);
	const float mu = d.dot(g_sun), air = 0.75f * (1 + mu * mu), q = 1.5776f - 1.52f * mu, glow = 0.4224f / (q * std::sqrt(q));	// q: the mist sends light ahead, g = 0.76
	float c[3];
	for (int k = 0; k < 3; k++) {
		const float x = (g_sky_air[i][k] + (g_sky_air[i + 1][k] - g_sky_air[i][k]) * f) * air + (g_sky_glow[i][k] + (g_sky_glow[i + 1][k] - g_sky_glow[i][k]) * f) * glow;
		c[k] = x / (1 + x) * g_daylight;		// ease off as it gets bright, as film does
	}
	return { 0, c[2], c[1], c[0] };		// a, b, g, r
}

// What a ray that hits nothing sees. The sun itself goes in `glow`, so it doesn't darken everything else.
static inline void add_sky(const Vec3& d, Colour<float>& pixel, Colour<float>& glow)
{
	Colour<float> c = sky_colour(d);
	if (d.y > 0) {
		const float k = std::min(d.y * 8, 1.0f);
		c.r += (g_sky_ground.r * (g_sun_light.r + c.r) * 0.6f - c.r) * k; c.g += (g_sky_ground.g * (g_sun_light.g + c.g) * 0.6f - c.g) * k; c.b += (g_sky_ground.b * (g_sun_light.b + c.b) * 0.6f - c.b) * k;
	}
	else {
		const float s = (d.dot(g_sun) - 0.99985f) * (1 / 0.00006f);		// about twice its real size, with a soft edge
		if (s > 0) { const float k = std::min(s, 1.0f) * 8; glow.r += g_sun_light.r * k; glow.g += g_sun_light.g * k; glow.b += g_sun_light.b * k; }
	}
	pixel.r += c.r; pixel.g += c.g; pixel.b += c.b;
}

// Put the sun where it is at g_sky_time, and work out everything that follows from it.
extern Colour<float> g_ambient_above, g_ambient_below;
Colour<float> g_day_above = { 0,0,0,0 }, g_day_below = { 0,0,0,0 };	// the soft light outdoors
static bool has_sun() { for (auto& L : g_lights) if (L.Type == 3) return true; return false; }
static bool has_hill();
static void shade_hills();
static void set_sun()
{
	const float a = (g_sky_time - 6) / 12 * 3.14159265f, tilt = 0.6f;		// rises in +x, sets in -x, leans to -z at noon
	g_sun = Vec3{ std::cos(a), -std::sin(a) * std::cos(tilt), -std::sin(a) * std::sin(tilt) }.unitary();
	const float high = -g_sun.y, air[3] = { 0.06f, 0.14f, 0.33f }, way[3] = { 0.05f, 0.19f, 0.40f };	// scattered by air; lost from sunlight on its way here
	auto ramp = [](float x) { x = std::min(std::max(x, 0.0f), 1.0f); return x * x * (3 - 2 * x); };
	g_sky_up = 0.06f + 0.94f * ramp((high + 0.25f) / 0.35f);
	const float to_sun = 1 / (std::max(high, 0.0f) + 0.08f);
	for (int i = 0; i <= 256; i++) {
		const float h = (i / 256.0f) * (i / 256.0f), thick = 1 / (h + 0.12f);
		for (int k = 0; k < 3; k++) {
			const float loss = air[k] + g_sky_mist, caught = g_sky_up * 3 * (1 - std::exp(-loss * thick)) / loss * std::exp(-way[k] * to_sun * (0.12f + 0.9f * std::exp(-h * 5)));
			g_sky_air[i][k] = air[k] * caught; g_sky_glow[i][k] = g_sky_mist * caught;
		}
	}
	const float shine = 1.15f * g_daylight * ramp(high / 0.06f);
	g_sun_light = { 0, shine * std::exp(-0.5f * way[2] * to_sun), shine * std::exp(-0.5f * way[1] * to_sun), shine * std::exp(-0.5f * way[0] * to_sun) };
	for (auto& L : g_lights) if (L.Type == 3) { L.s = g_sun * SUN_FAR; L.colour = g_sun_light; }

	// The soft light from all round is the sky's own colour from above, and lit ground from below.
	Colour<float> sum = { 0,0,0,0 }; float total = 0;
	for (int j = 0; j < 8; j++) for (int i = 0; i < 16; i++) {
		const float y = (j + 0.5f) / 8, q = std::sqrt(1 - y * y), t = i * 0.3926991f;
		const Colour<float> c = sky_colour({ q * std::cos(t), -y, q * std::sin(t) });
		sum.r += c.r * y; sum.g += c.g * y; sum.b += c.b * y; total += y;
	}
	const float k = 0.38f / total, b = 0.35f;
	g_day_above = { 0, sum.b * k, sum.g * k, sum.r * k };
	g_day_below = { 0, g_sky_ground.b * b * (g_sun_light.b * high + g_day_above.b), g_sky_ground.g * b * (g_sun_light.g * high + g_day_above.g), g_sky_ground.r * b * (g_sun_light.r * high + g_day_above.r) };
	if (has_hill()) shade_hills();
	if (has_sun() && !has_hill()) { g_ambient_above = g_day_above; g_ambient_below = g_day_below; }	// with a hill, the rooms inside keep their own
}
// For the benchmark.
void bench_time(float t) { g_sky_time = t; set_sun(); }
void bench_tree(int rays);
void bench_key(SDL_Scancode k, bool down) { if (down) handle_key_event_down(k); else handle_key_event_up(k); }
// Rounding leaves hairline cracks where two walls meet. In a closed room the sky would shine through them, so
// there a ray that hits nothing gets two more tries, a hair to each side.
static inline Vec3 nudged(const Vec3& r, int tries) { const float k = tries ? -3e-4f : 1e-4f; return Vec3{ r.x + 1.3f * k, r.y + 0.9f * k, r.z - 1.1f * k }.unitary(); }
struct ReflNode {
	unsigned tile = 0;					// which tile this was traced for (see ReflGrid::tile)
	const ZRay_Object* mirror = nullptr;
	const ZRay_Object* hit = nullptr;	// what the reflection shows here
	bool ok = false;
	Colour<float> seen, shine;
};
struct ReflGrid {
	ReflNode node[21][21];				// the even pixels of a 40 x 40 tile, and one more row and column
	unsigned tile = 0;					// goes up by one per tile, so old nodes needn't be cleared
	float x0 = 0, y0 = 0;				// screen position of node 0,0
};
struct PixelPos { ReflGrid* grid; int x, y; };	// grid = null: always trace in full

// What the fog needs to know about each pixel of a tile (see fog_tile).
struct FogPixel { Colour<float> pixel, glow, caught; Vec3 r; float T; const ZRay_Object* hit; bool done = false; };	// done: a reflection that's been worked out (see see_in)
static void fog_tile(std::vector<FogPixel>& px, int W, int H);
// A pixel that has found its wall (or ball) but hasn't been lit yet (see light_tile).
struct EyeHit { Vec3 r, p; float R, dist, u, v; struct ZRay_Object* face; int next; };	// R along r to the point p; dist = all the way from the eye
static void light_tile(std::vector<EyeHit>& hits, std::vector<FogPixel>& px, int W, ReflGrid* grid);
static void fill_land(std::vector<FogPixel>& px, int W);
static void fog_start_tile(int x0, int y0, int size);
static void start_tile(int x0, int y0, int size);
static void far_leaves(std::vector<FogPixel>& px, int W);
static float trace_eye(Vec3& o, Vec3& r_in, const PixelPos* px, Colour<float>& pixel, Colour<float>& glow, const ZRay_Object** hit = nullptr, int tries = 0, EyeHit* later = nullptr);
extern float g_fog_sigma;
extern bool g_simple_tanks;
static void krill_tile(int tile, int x0, int y0, int size, std::vector<FogPixel>& px);
extern bool gro_rough; static bool rough_has(int t); static void rough_start(); static void rough_finish(int t, float exposure, const std::vector<FogPixel>& px);
thread_local int tl_tile = 0; thread_local float tl_x = 0, tl_y = 0;	// the pixel trace() is doing, for krill_at()
static inline void water_view(const Vec3& o, const Vec3& r, float T, Colour<float>& seen, Colour<float>& shine);

static void soft_pixel(int t, int x, int y, const ZRay_Object* met)		// not in keep(): that's for every pixel there is, and this made it slower
{
	if (!met || met->material.bloom == 1) return;
	float* const soft = &g_soft[static_cast<size_t>(t) * TILE_SIZE * TILE_SIZE];
	if (!g_soft_tile[t]) { g_soft_tile[t] = 1; std::fill(soft, soft + TILE_SIZE * TILE_SIZE, 1.0f); }
	for (int v = y; v < std::min(y + gro_screen_divisor, TILE_SIZE); v++) for (int u = x; u < std::min(x + gro_screen_divisor, TILE_SIZE); u++) soft[v * TILE_SIZE + u] = met->material.bloom;
}
void render_thread(BYTE thread_num, uint32_t start_gen)
{
	dbg(L"[%d] Thread Start\n", thread_num);

	uint32_t seen_gen = start_gen;
	std::vector<FogPixel> fog_px;
	std::vector<EyeHit> hits;
	std::unique_ptr<AfterTile> kept;		// the tile being drawn, if there's something to do afterwards
	for (;;)
	{
		// Sleep until main starts a new frame (or asks us to exit).
		gatm_frame_gen.wait(seen_gen);
		seen_gen = gatm_frame_gen.load();
		if (gatm_threads_exit_now.load()) {
			return;
		}


		Colour<float> pixel = { 0.0f, 0.0f, 0.0f, 0.0f };		// Temp Color
		Colour<float> glow = { 0.0f, 0.0f, 0.0f, 0.0f };		// Shine, added after exposure
		uint32_t meter[EXPO_BINS] = {};		// this thread's share of the exposure meter
		float exposure = gatm_exposure.load();
		const bool pink = g_option_overexposed;

		// Define out fixed FP in space
		gtl_camera = g_camera;

		const auto grid = std::make_unique<ReflGrid>();
		const int TILE = TILE_SIZE, tilesX = SCREEN_WIDTH / TILE, tilesY = SCREEN_HEIGHT / TILE;
		const bool tiled = gro_screen_divisor == 1 && !g_option_antialias;	// light and fog a whole tile at once (otherwise trace() does it)
		if (tiled) { fog_px.resize(static_cast<size_t>(TILE) * TILE); hits.resize(fog_px.size()); }

		const bool after = !g_after_steps.empty();		// not onto the screen yet

		if (after && !kept) kept = std::make_unique<AfterTile>();

		// Exposure, then onto the screen.
		auto finish = [&](float Xr, float Yr, Colour<float>& pixel, Colour<float>& glow) {
			// The trace function sets alpha (not really used for transparency) 
			// to indicate if the pixel contributes to our overall scene luminance.
			if(pixel.a < 0.01f)
			{
				// The meter sees the shine too: a neon sign's light on its wall is shine, and it's what makes it bright.
				const float r = pixel.r + glow.r, g = pixel.g + glow.g, b = pixel.b + glow.b;
				meter[meter_bin(0.2126f * r + 0.7152f * g + 0.0722f * b)]++;
				// Only the matte part can turn pink: a glint of the sun is meant to be too bright. The sky goes white.
				const float matte = std::max(pixel.r, std::max(pixel.g, pixel.b)) * exposure;
				const bool sky = pixel.a != 0;
				pixel.r = r * exposure; pixel.g = g * exposure; pixel.b = b * exposure;
				tone_map(pixel, pink && !sky ? matte : 0);
			}
			else {		// a lamp: as it is
				pixel.r = std::min(pixel.r + glow.r * exposure, 1.0f);
				pixel.g = std::min(pixel.g + glow.g * exposure, 1.0f);
				pixel.b = std::min(pixel.b + glow.b * exposure, 1.0f);
			}

			//int sd = gro_screen_divisor;
			z_size_t XrW = static_cast<int>(Xr) + gro_screen_width_half;
			z_size_t YrH = static_cast<int>(Yr) + gro_screen_height_half;
			
			if (gro_screen_divisor == 1)
			{
				g_pixels[YrH * SCREEN_WIDTH + XrW].fromFloatC(pixel);
			} else {
				ScreenPixel pixel_final;
				pixel_final.fromFloatC(pixel);
				for (z_size_t x = XrW; x < XrW + gro_screen_divisor; x++)
				{
					for (z_size_t y = YrH; y < YrH + gro_screen_divisor; y++)
					{
						ScreenPixel* p = &g_pixels[(y * SCREEN_WIDTH  +  x) % gro_screen_len];
						*p = pixel_final;
					}
				}
			}
		};

		// The same, but kept for the after-stage. x and y are in the tile; `dist`: how far away what it shows is.
		auto keep = [&](int x, int y, Colour<float>& pixel, Colour<float>& glow, float dist) {
			AfterPixel p; float mark = -1;
			if (pixel.a < 0.01f) {
				const float r = pixel.r + glow.r, g = pixel.g + glow.g, b = pixel.b + glow.b;
				meter[meter_bin(0.2126f * r + 0.7152f * g + 0.0722f * b)]++;
				mark = pink && pixel.a == 0 ? pinkness(std::max(pixel.r, std::max(pixel.g, pixel.b)) * exposure) : 0;
				p = { r * exposure, g * exposure, b * exposure, dist };
			}
			else p = { std::min(pixel.r + glow.r * exposure, 1.0f), std::min(pixel.g + glow.g * exposure, 1.0f), std::min(pixel.b + glow.b * exposure, 1.0f), dist };
			for (int v = y; v < std::min(y + gro_screen_divisor, TILE_SIZE); v++) for (int u = x; u < std::min(x + gro_screen_divisor, TILE_SIZE); u++) { kept->p[v][u] = p; kept->mark[v][u] = mark; }
		};

		for (;;) {
		const int turn = gatm_next_tile.fetch_add(1, std::memory_order_relaxed);
		if (turn >= tilesX * tilesY) break;
		const int t = g_tile_order[turn];
		const Uint64 began = SDL_GetPerformanceCounter();
		int Xmin = -(SCREEN_WIDTH / 2) + (t % tilesX) * TILE, Xmax = Xmin + TILE;
		int Ymin = -(SCREEN_HEIGHT / 2) + (t / tilesX) * TILE, Ymax = Ymin + TILE;
		start_tile(Xmin, Ymin, TILE);
		if (g_soft_bloom) g_soft_tile[t] = 0;
		tl_tile = t;
		if (g_fog_sigma > 0) fog_start_tile(Xmin, Ymin, TILE);
		grid->tile++; grid->x0 = static_cast<float>(Xmin); grid->y0 = static_cast<float>(Ymin);
		for (float Yr = static_cast <float>(Ymin); Yr < Ymax; Yr += gro_screen_divisor)	// tsDefRenderStp
		{

			for (float Xr = static_cast <float>(Xmin); Xr < Xmax; Xr += gro_screen_divisor)
			{
				
				// This is the point we cast the ray through
				Vec3 pixelPos = (gtl_camera.screen.s - gtl_camera.fp) + (gtl_camera.screen.dA * Xr) + (gtl_camera.screen.dB * Yr);
				//Vec3 pixelPos = { Xr, Yr, 600 };
				pixelPos = pixelPos.unitary();
				// Reset our Point colour..
				pixel = { 0,0,0,0 };
				glow = { 0,0,0,0 };
				const PixelPos at = { gro_screen_divisor == 1 ? grid.get() : nullptr, static_cast<int>(Xr) - Xmin, static_cast<int>(Yr) - Ymin };
				
				//if (Xr == Xmin && Yr == Ymin)
				if (Xr == 0 && Yr == 0)
				{
					pixel = { 0,0,0,0 };
				}
				
				
				/*
				int n = 10;
				//if (gro_screen_divisor == 1) n = 100;
				for (int a = 0; a < n; a++)
				{
					float rndx = static_cast<float>(std::rand() % 1000 - 500) / 2000;
					float rndy = static_cast<float>(std::rand() % 1000 - 500) / 2000;
					Vec3 fp = gtl_camera.fp + (gtl_camera.screen.dA * rndx) + (gtl_camera.screen.dB * rndy);
					trace(fp, pixelPos, pixel);
				}
				pixel /= n;
				*/

				if (tiled) {
					FogPixel& p = fog_px[static_cast<size_t>(at.y) * TILE + at.x];
					p.pixel = pixel; p.glow = glow; p.r = pixelPos;
					EyeHit& h = hits[static_cast<size_t>(at.y) * TILE + at.x];
					h.face = nullptr;
					p.T = trace_eye(gtl_camera.fp, pixelPos, &at, p.pixel, p.glow, &p.hit, 0, g_use_simd ? &h : nullptr);
					continue;
				}

				tl_x = Xr; tl_y = Yr;
				const float dist = trace(gtl_camera.fp, pixelPos, &at, pixel, glow);


				if (g_option_antialias)
				{
					// Sample around center point
					pixelPos.offset({ gro_sub_sample_size, gro_sub_sample_size, 0 });
					trace(gtl_camera.fp, pixelPos, &at, pixel, glow);

					pixelPos.offset({ 0, 2 * gro_sub_sample_size, 0 });
					trace(gtl_camera.fp, pixelPos, &at, pixel, glow);

					pixelPos.offset({ -2 * gro_sub_sample_size, 0, 0 });
					trace(gtl_camera.fp, pixelPos, &at, pixel, glow);

					pixelPos.offset({ 0, -2 * gro_sub_sample_size, 0 });
					trace(gtl_camera.fp, pixelPos, &at, pixel, glow);
					pixel /= 5;
					glow /= 5;
				}

				if (after) { keep(at.x, at.y, pixel, glow, dist); if (g_soft_bloom) soft_pixel(t, at.x, at.y, tl_eye_met); }
				else finish(Xr, Yr, pixel, glow);
			}

		}
		if (tiled) {
			fill_land(fog_px, TILE);
			rough_start();
			if (g_use_simd) light_tile(hits, fog_px, TILE, grid.get());
			if (g_simple_tanks) for (FogPixel& p : fog_px) water_view(gtl_camera.fp, p.r, p.T, p.pixel, p.glow);
			krill_tile(t, Xmin, Ymin, TILE, fog_px);
			if (g_fog_sigma > 0) fog_tile(fog_px, TILE, TILE);
			far_leaves(fog_px, TILE);
			if (gro_rough) rough_finish(t, exposure, fog_px);
			if (after) for (int y = 0; y < TILE; y++) for (int x = 0; x < TILE; x++) { FogPixel& p = fog_px[static_cast<size_t>(y) * TILE + x]; keep(x, y, p.pixel, p.glow, p.T); }
			else for (int y = 0; y < TILE; y++) for (int x = 0; x < TILE; x++) { FogPixel& p = fog_px[static_cast<size_t>(y) * TILE + x]; finish(static_cast<float>(Xmin + x), static_cast<float>(Ymin + y), p.pixel, p.glow); }
		}
		if (after && tiled && g_soft_bloom) {		// only what's past white can glow, and that's few
			const bool all = gro_rough && rough_has(t);		// (its reflections aren't in yet)
			for (int y = 0; y < TILE; y++) for (int x = 0; x < TILE; x++) {
				const AfterPixel& p = kept->p[y][x];
				if (all || p.r > 1 || p.g > 1 || p.b > 1 || kept->mark[y][x] < 0) soft_pixel(t, x, y, fog_px[static_cast<size_t>(y) * TILE + x].hit);
			}
		}
		if (after) after_tile(t, *kept);
		g_tile_took[t] = static_cast<uint32_t>(SDL_GetPerformanceCounter() - began);
#ifdef ZRAY_AFTER_TIMES
		if (gatm_tiles_left.load() == 1) g_after_end[0] = SDL_GetPerformanceCounter();
#endif
		if (after) one_less(gatm_tiles_left);
		} // OPT tile loop
		if (after) after_work();
		
		for (int i = 0; i < EXPO_BINS; i++) if (meter[i]) g_meter[i].fetch_add(meter[i], std::memory_order_relaxed);

		// Last thread out wakes main.
		if (gatm_threads_busy.fetch_sub(1) == 1) {
			g_frame_done_ticks = SDL_GetTicks();
			gatm_frame_done.store(1);
			gatm_frame_done.notify_one();
		}

	}
}

Vec3 lv = { 0,0,0 };

// ---- OPT: per-frame lists built in transform_camera() ----
std::vector<ZRay_Object*> g_view_planes;     // planes whose front face can be seen from the camera
std::vector<ZRay_Object*> g_view_spheres;
// The cylinders among them, laid out so a ray can be tested against several at once: most miss, and a miss is found quickly.
struct ViewTubes { int n = 0, padded = 0; std::vector<float> ax, ay, az, dx, dy, dz, rr, mx, my, mz, RR; std::vector<ZRay_Object*> obj; };
ViewTubes g_view_tubes; std::vector<ZRay_Object*> g_view_balls;		// and the rest of them

// ---- Rooms ------------------------------------------------------------------------------------------
// Walled rooms, from world.json: a box, and the rooms that can be seen from inside it (through doorways). Things
// wholly inside a room's box belong to it, and while the eye is in a room that can't see it they're left out of the
// frame altogether: not drawn, no shadows, no reflections, and its lamps are off. "elsewhere" = everywhere else.
struct Room { std::string name; Vec3 lo, hi; uint32_t sees = 0; float fog = -1; bool from_elsewhere = false, hidden = false; };	// from_elsewhere: seen from outside every room, though it doesn't see out. hidden: the other way round	// fog: 0 = clear air in it, -1 = as the world
std::vector<Room> g_rooms;
int g_eye_room = -1;				// the room the eye is in this frame
uint32_t g_rooms_seen = ~0u;		// this frame: a bit for each room in view, and the top bit for elsewhere
constexpr uint32_t ROOM_ELSEWHERE = 1u << 31;

static int room_at(const Vec3& p)
{
	for (size_t i = 0; i < g_rooms.size(); i++) {
		const Room& R = g_rooms[i];
		if (p.x >= R.lo.x && p.x <= R.hi.x && p.y >= R.lo.y && p.y <= R.hi.y && p.z >= R.lo.z && p.z <= R.hi.z) return static_cast<int>(i);
	}
	return -1;
}
static inline bool room_seen(int room) { return (g_rooms_seen & (room < 0 ? ROOM_ELSEWHERE : 1u << room)) != 0; }
Dome g_dome;					// the planetarium's (see dome.h)
bool g_dome_seen = false;		// this frame: its room can be seen
bool g_video_sound = true;		// play a video's sound (not in tests)
ZRay_Object g_dome_face;		// stands for the dome as "what a ray hit"; never shaded like an object
// A video shown on the dome (see video.h): a big curved screen in front of you as you walk in, its middle `up`
// degrees above the walkway, `across` degrees wide. Round it, the stars.
struct DomeVideo {
	std::string file; float across = 150, up = 20, bright = 1; bool on = false;
	// Where it's heard: full in `loud` rooms; in the `heard` rooms by how far you are from `at` (x and z on the floor):
	// full within `near`, nothing from `far` on; nowhere else (and it's paused when it isn't heard). Full is `volume`.
	std::vector<int> loud, heard; float at[2] = { 0,0 }, near_ = 0, far_ = 0, volume = 1;
} g_dome_video;

static float video_volume(const Vec3& eye)
{
	const DomeVideo& V = g_dome_video;
	for (int r : V.loud) if (r == g_eye_room) return V.volume;
	for (const Door& D : g_doors) if (D.open > 0) for (int k = 0; k < 2; k++)		// through an open door from a loud room: it plays on till the door shuts
		if (D.rooms[k] == g_eye_room) for (int r : V.loud) if (r == D.rooms[1 - k]) return V.volume * 0.7f;
	if (V.far_ <= V.near_ || std::find(V.heard.begin(), V.heard.end(), g_eye_room) == V.heard.end()) return -1;
	const float d = std::hypot(eye.x - V.at[0], eye.z - V.at[1]);
	if (d >= V.far_) return -1;
	const float k = std::min((V.far_ - d) / (V.far_ - V.near_), 1.0f);
	return k * k * V.volume;		// it sounds like it grows evenly
}
const VideoFrame* g_video_now = nullptr;	// this frame's picture

static inline Colour<float> dome_colour(const Vec3& d)		// d: unit, from the dome's middle
{
	Colour<float> c = g_dome.look(d);
	const VideoFrame* F = g_video_now;
	if (!F || F->px.empty()) return c;
	const float k = Pi / 180;
	const float yaw = std::atan2(d.z, -d.x), pitch = std::asin(std::min(std::max(-d.y, -1.0f), 1.0f));	// facing -x; y points down
	if (F->w == 2 * F->h) {		// a 360 degree video (equirectangular): all round, its middle straight ahead
		const float u = 0.5f + yaw / (2 * Pi), v = 0.5f - pitch / Pi;
		const uint32_t p = F->px[std::min(static_cast<size_t>(v * F->h), static_cast<size_t>(F->h - 1)) * F->w + std::min(static_cast<size_t>(u * F->w), static_cast<size_t>(F->w - 1))];
		const float s = g_dome_video.bright / 255;
		return { 0, s * (p & 255), s * ((p >> 8) & 255), s * ((p >> 16) & 255) };
	}
	const float wide = g_dome_video.across * k, high = wide * F->h / F->w;
	const float u = 0.5f + yaw / wide, v = 0.5f - (pitch - g_dome_video.up * k) / high;
	if (u <= 0 || u >= 1 || v <= 0 || v >= 1) return c;
	const float edge = std::min(std::min(u, 1 - u) * F->w / F->h, std::min(v, 1 - v)) * 40;		// a soft edge, 1/40 of its height
	const float a = std::min(edge, 1.0f);
	const uint32_t p = F->px[static_cast<size_t>(v * F->h) * F->w + static_cast<size_t>(u * F->w)];
	const float s = g_dome_video.bright / 255;
	c.r = c.r * (1 - a) + a * s * ((p >> 16) & 255);
	c.g = c.g * (1 - a) + a * s * ((p >> 8) & 255);
	c.b = c.b * (1 - a) + a * s * (p & 255);
	return c;
}
constexpr int ROOM_LAMP_ELSEWHERE = -2;		// a lamp outside every room (-1 = it goes everywhere: the sun, the camera's)
// OPT 8: everything about a plane that depends only on the plane and the ray ORIGIN is fixed for a whole
// frame (all camera rays start at fp, all shadow rays at the light). Precompute it, so the per-ray test is
// three dot products and some compares.
struct ViewPlane {		// camera ray r from fp: D = r.n, D2 = r.P, D3 = r.Q, t*D = tD
	Vec3 n, P, Q;		// P = dB x (s-fp), Q = (s-fp) x dA   (scalar triple product rearranged)
	float tD;			// (s-fp).n, > 0 for every plane in the list
	ZRay_Object* obj;
	float cut;			// see ZRay_Object
};
struct ShadowPlane {	// shadow ray r from light L to the surface point (unnormalised)
	Vec3 nu, dAu, dBu;	// the last two are the object's gA and gB, which for a rectangle are dAu and dBu
	float D1;			// (s-L).nu
	float ka, kb;		// (s-L).dAu, (s-L).dBu
	float lenA, lenB;	// dA_len, dB_len
	ZRay_Object* obj;
	float a2 = 1, b2 = 1;	// dAu and dBu squared
	float q = 0, c2 = 1;	// the cut edge, if it has one: a + q * b <= lenA, and that direction squared
	ShadowPlane(ZRay_Object* o, const Vec3& sr, float D1) : nu(o->nu), dAu(o->gA), dBu(o->gB), D1(D1), ka(sr.dot(o->gA)), kb(sr.dot(o->gB)), lenA(o->dA_len), lenB(o->dB_len), obj(o), a2(o->gA2), b2(o->gB2) {
		if (o->cut > 0) { q = o->cut * lenA / lenB; const Vec3 e = dAu + dBu * q; c2 = e.dot(e); }
	}
};
struct LightLists {
	float lamp = 0;		// lamp radius this frame, 0 = hard shadows
	bool hill = false;	// it's the sun, and there's a hill
	std::vector<ShadowPlane> planes; std::vector<ZRay_Object*> spheres;			// every shadow caster
	std::vector<ShadowPlane> st_planes; std::vector<ZRay_Object*> st_spheres;	// OPT 10: the ones that never move
	std::vector<ZRay_Object*> glass;	// see-through balls: in none of the other lists
	std::vector<ShadowPlane> dyn_planes; std::vector<ZRay_Object*> dyn_spheres;	// OPT 10: the ones that do (box, panda ball, balls you push)
	std::vector<ShadowPlane> mov_planes; std::vector<int> mov_block;	// the sides of blocks you push, and which block (g_mov_blocks)
	// For a ball being lit: the few still balls that can come between it and the lamp (by the ball's index; -1 = use
	// st_spheres). A room full of balls would otherwise test every ball for every point on every ball.
	std::vector<int32_t> ball_list_of; std::vector<std::vector<ZRay_Object*>> ball_lists;
	const std::vector<ZRay_Object*>& st_spheres_for(const ZRay_Object* self) const;
};
std::vector<LightLists> g_light_shadowers;   // per active light: shadowers that can possibly block it
struct MovBlock { Vec3 c; float R; bool moving; };
std::vector<MovBlock> g_mov_blocks;			// a ball round each block you can push, this frame
static inline int obj_id(const ZRay_Object* o);
inline const std::vector<ZRay_Object*>& LightLists::st_spheres_for(const ZRay_Object* self) const
{
	if (self->pType != 2 || ball_list_of.empty()) return st_spheres;
	const int32_t k = ball_list_of[obj_id(self)];
	return k < 0 ? st_spheres : ball_lists[k];
}

// ---- OPT 9: SIMD plane tests ----------------------------------------------------------------------
// The plane lists are also stored "structure of arrays": every field in its own float array, padded to a
// multiple of the SIMD width with planes that can never be hit (normal = 0 so D = 0 fails "D > 0").
// One instruction then tests the same ray against 8 (AVX2) or 16 (AVX-512) planes. The arithmetic is the
// same as the scalar code, op for op (multiply then add, no FMA), so the image is bit-identical.
//
// The program has to start on any processor, so it can't just be compiled for AVX2. Only the functions marked
// ZRAY_FN use it, and they're only called if the processor has it (g_use_simd). Everywhere else, including ARM,
// the plain loops run instead. Both give the same picture, except in mirrors (see mirror_layer), where it's very close.
bool g_use_simd = false;	// set in init_world()
#if defined(__GNUC__) && defined(ZRAY_X86)	// GCC and Clang must be told per function; MSVC needn't be
#if defined(__AVX512F__)
#define ZRAY_FN __attribute__((target("avx512f")))
#else
#define ZRAY_FN __attribute__((target("avx2")))
#endif
#else
#define ZRAY_FN
#endif
#if defined(__AVX512F__) && defined(ZRAY_X86)
#define ZRAY_SIMD 16
typedef __m512 vf; typedef __m512i vi; typedef __mmask16 vm;
ZRAY_FN static inline vf vset(float a) { return _mm512_set1_ps(a); }
ZRAY_FN static inline vf vld(const float* p) { return _mm512_loadu_ps(p); }
ZRAY_FN static inline vf vadd(vf a, vf b) { return _mm512_add_ps(a, b); }
ZRAY_FN static inline vf vsub(vf a, vf b) { return _mm512_sub_ps(a, b); }
ZRAY_FN static inline vf vmul(vf a, vf b) { return _mm512_mul_ps(a, b); }
ZRAY_FN static inline vf vdiv(vf a, vf b) { return _mm512_div_ps(a, b); }
ZRAY_FN static inline vf vsqrt(vf a) { return _mm512_sqrt_ps(a); }
ZRAY_FN static inline vf vfloor(vf a) { return _mm512_roundscale_ps(a, _MM_FROUND_TO_NEG_INF | _MM_FROUND_NO_EXC); }
ZRAY_FN static inline vm vgt(vf a, vf b) { return _mm512_cmp_ps_mask(a, b, _CMP_GT_OQ); }
ZRAY_FN static inline vm vge(vf a, vf b) { return _mm512_cmp_ps_mask(a, b, _CMP_GE_OQ); }
ZRAY_FN static inline vm vlt(vf a, vf b) { return _mm512_cmp_ps_mask(a, b, _CMP_LT_OQ); }
ZRAY_FN static inline vm vle(vf a, vf b) { return _mm512_cmp_ps_mask(a, b, _CMP_LE_OQ); }
ZRAY_FN static inline vm vand(vm a, vm b) { return a & b; }
ZRAY_FN static inline unsigned vbits(vm m) { return m; }
ZRAY_FN static inline vm vexclude(vm m, const int* ids, int id) { return m & _mm512_cmpneq_epi32_mask(_mm512_loadu_si512(ids), _mm512_set1_epi32(id)); }
ZRAY_FN static inline void vst(float* p, vf a) { _mm512_storeu_ps(p, a); }
ZRAY_FN static inline vf vmax(vf a, vf b) { return _mm512_max_ps(a, b); }
ZRAY_FN static inline vf vmin(vf a, vf b) { return _mm512_min_ps(a, b); }
ZRAY_FN static inline vf vpick(vm m, vf a, vf b) { return _mm512_mask_blend_ps(m, b, a); }	// m ? a : b
#elif defined(ZRAY_X86)
#define ZRAY_SIMD 8
typedef __m256 vf; typedef __m256 vm;
ZRAY_FN static inline vf vset(float a) { return _mm256_set1_ps(a); }
ZRAY_FN static inline vf vld(const float* p) { return _mm256_loadu_ps(p); }
ZRAY_FN static inline vf vadd(vf a, vf b) { return _mm256_add_ps(a, b); }
ZRAY_FN static inline vf vsub(vf a, vf b) { return _mm256_sub_ps(a, b); }
ZRAY_FN static inline vf vmul(vf a, vf b) { return _mm256_mul_ps(a, b); }
ZRAY_FN static inline vf vdiv(vf a, vf b) { return _mm256_div_ps(a, b); }
ZRAY_FN static inline vf vsqrt(vf a) { return _mm256_sqrt_ps(a); }
ZRAY_FN static inline vf vfloor(vf a) { return _mm256_floor_ps(a); }
ZRAY_FN static inline vm vgt(vf a, vf b) { return _mm256_cmp_ps(a, b, _CMP_GT_OQ); }
ZRAY_FN static inline vm vge(vf a, vf b) { return _mm256_cmp_ps(a, b, _CMP_GE_OQ); }
ZRAY_FN static inline vm vlt(vf a, vf b) { return _mm256_cmp_ps(a, b, _CMP_LT_OQ); }
ZRAY_FN static inline vm vle(vf a, vf b) { return _mm256_cmp_ps(a, b, _CMP_LE_OQ); }
ZRAY_FN static inline vm vand(vm a, vm b) { return _mm256_and_ps(a, b); }
ZRAY_FN static inline unsigned vbits(vm m) { return static_cast<unsigned>(_mm256_movemask_ps(m)); }
ZRAY_FN static inline vm vexclude(vm m, const int* ids, int id) {
	__m256i eq = _mm256_cmpeq_epi32(_mm256_loadu_si256(reinterpret_cast<const __m256i*>(ids)), _mm256_set1_epi32(id));
	return _mm256_andnot_ps(_mm256_castsi256_ps(eq), m);
}
ZRAY_FN static inline void vst(float* p, vf a) { _mm256_storeu_ps(p, a); }
ZRAY_FN static inline vf vmax(vf a, vf b) { return _mm256_max_ps(a, b); }
ZRAY_FN static inline vf vmin(vf a, vf b) { return _mm256_min_ps(a, b); }
ZRAY_FN static inline vf vpick(vm m, vf a, vf b) { return _mm256_blendv_ps(b, a, m); }	// m ? a : b
#endif

#include "bloom.h"
#include "rough.h"
#include "focus.h"
static bool rough_has(int t) { return rg_tile[t] != 0; }
static bool rough_seen()
{
	if (!g_option_rough || !g_use_simd || g_option_antialias || g_reflect_depth == 0 || !g_option_lighting || gro_screen_divisor != 1) return false;		// (those draw the sharp one)
	for (auto* o : g_objects_in_view) if (o->material.rough > 0 && o->material.reflect > 0 && o->material.glass <= 0) return true;
	return false;
}

#ifdef ZRAY_SIMD
// dot(r, (x,y,z)) for W planes, in the same order as Vec3::dot: (x*X + y*Y) + z*Z
ZRAY_FN static inline vf vdot(vf rx, vf ry, vf rz, const float* X, const float* Y, const float* Z, int k) {
	return vadd(vadd(vmul(rx, vld(X + k)), vmul(ry, vld(Y + k))), vmul(rz, vld(Z + k)));
}
struct ViewPlanesSoA {
	int n = 0, padded = 0;
	std::vector<float> nx, ny, nz, Px, Py, Pz, Qx, Qy, Qz, tD, cut;
	std::vector<ZRay_Object*> obj;
};
struct ShadowPlanesSoA {
	int n = 0, padded = 0;
	std::vector<float> nx, ny, nz, ax, ay, az, bx, by, bz, D1, ka, kb, lenA, lenB, a2, b2, q;
	std::vector<int> id;
	std::vector<ZRay_Object*> obj;
};
struct AnyPlanesSoA {	// plain geometry, for rays that start anywhere (reflections)
	int n = 0, padded = 0;
	std::vector<float> nx, ny, nz, sx, sy, sz, ax, ay, az, bx, by, bz, cut;
	std::vector<ZRay_Object*> obj;
};
AnyPlanesSoA g_asoa;
// The few things a bundle of rays could meet: rays from close together that go much the same way, such as those one patch of
// the screen sends through a piece of glass. Kept in the same order as the full lists, so the answer is the same (see make_bundle).
struct RayBundle { AnyPlanesSoA planes; ViewTubes tubes; std::vector<ZRay_Object*> balls; std::vector<Vec3> ways; bool in = false; };		// in: they all start in one room
thread_local RayBundle gtl_bundle; thread_local bool gtl_bundled = false;
std::vector<ShadowPlanesSoA> g_lsoa;	// per active light
std::vector<ShadowPlanesSoA> g_lsoa_static;	// per active light, static casters only (OPT 10)
static inline int pad_to_simd(int n) { return (n + ZRAY_SIMD - 1) / ZRAY_SIMD * ZRAY_SIMD; }
#endif
#include "terrain.h"
#include "mesh.h"
std::vector<std::unique_ptr<SmoothMesh>> g_smooth;		// each belongs to a ball that holds it (ZRay_Object::smooth)
static bool has_hill() { return g_ground.on; }
static void shade_hills() { for (auto& L : g_lights) if (L.Type == 3) g_ground.shade_hills(g_sun, L.size / SUN_FAR); }
bool g_eye_in = false;			// the camera is inside the hill, this frame
bool g_sunny = false;			// this world has a sun

// After the planes and balls: the land, and whether the ray could really have got where it seems to.
// Inside, the rooms are closed except for the tunnel mouth. A ray that gets out any other way went through a
// hairline crack where two walls meet, so it's tried again, a hair to one side. Returns true for that.
thread_local int gtl_land_tri = -1;		// which triangle of the land the last ray to reach it met
template <class List> static inline bool meet_ground(const Vec3& o, const Vec3& r, bool in, float& R, ZRay_Object*& face, List near_)
{
	if (!g_ground.on) return !face && g_sky_on && !g_sunny;
	if (in) {
		if (face && face->indoors) return false;		// nothing in the rooms ever needs the hill
		if (!g_ground.leaves(o, r, 0)) { face = nullptr; return true; }
	}
	int tri = -1; const TriangleTree::Near* L = near_();
	const float t = L ? g_ground.tree.look(*L, o, r, 0.01f, R, &tri) : g_ground.tree.walk<false, true>(o, r, 0.01f, R, &tri);
	if (t < R) { R = t; gtl_land_tri = tri; face = g_ground.object; }
	return false;
}

// Planes prepared for rays that all start at one point: the eye, or the eye mirrored through a reflective
// plane. Every ray that leaves the eye and bounces off a flat mirror lies on a straight line from the
// mirrored eye, so reflections get the same once-per-frame constants as camera rays.
struct PlaneView {
	Vec3 eye;
	Vec3 mirror = { 0,0,0 };	// the mirror's normal, if this is a mirrored eye
	std::vector<ViewPlane> planes;
#ifdef ZRAY_SIMD
	ViewPlanesSoA soa;
#endif
};
PlaneView g_eye_view;
struct TileView { PlaneView view; std::vector<ZRay_Object*> spheres; };
thread_local TileView gtl_in_tile;			// the part of it one tile can see (see start_tile)
std::vector<PlaneView> g_mirror_views;
std::vector<int> g_mirror_view_of;	// per object: index into g_mirror_views, -1 = none
thread_local int gtl_last_occluder[64];	// per light: 0 = none, k+1 = plane k of its list, -(k+1) = sphere k
static inline int obj_id(const ZRay_Object* o) { return o ? static_cast<int>(o - g_objects.data()) : -1; }

// One plane of a light's list. Multiplied through by D (> 0) so there is no divide:
// t = D1/D, u = t*(r.dAu) - ka  =>  u*D = D1*(r.dAu) - D*ka. The SIMD loop below does exactly these
// operations in the same order, so every path gives the same answer for the same plane.
static inline bool shadow_plane_hit(const ShadowPlane& P, const Vec3& r)
{
	float D = r.dot(P.nu);
	if (D <= 0 || P.D1 > D) return false;
	float uD = P.D1 * r.dot(P.dAu) - D * P.ka;
	if (uD < 0.0f || uD > P.lenA * D) return false;
	float vD = P.D1 * r.dot(P.dBu) - D * P.kb;
	return !(vD < 0.0f || vD > P.lenB * D || uD + P.q * vD > P.lenA * D);
}

#ifdef ZRAY_SIMD
// Index of the first plane in S (list order) that blocks r, ignoring object `self`; -1 if none.
ZRAY_FN static inline int soa_first_hit(const ShadowPlanesSoA& S, const Vec3& r, int self)
{
	const vf rx = vset(r.x), ry = vset(r.y), rz = vset(r.z), zero = vset(0.0f);
	for (int k = 0; k < S.padded; k += ZRAY_SIMD) {
		vf D = vdot(rx, ry, rz, S.nx.data(), S.ny.data(), S.nz.data(), k);
		vf D1 = vld(S.D1.data() + k);
		vm m = vand(vgt(D, zero), vle(D1, D));
		if (!vbits(m)) continue;
		vf uD = vsub(vmul(D1, vdot(rx, ry, rz, S.ax.data(), S.ay.data(), S.az.data(), k)), vmul(D, vld(S.ka.data() + k)));
		m = vand(m, vand(vge(uD, zero), vle(uD, vmul(vld(S.lenA.data() + k), D))));
		if (!vbits(m)) continue;
		vf vD = vsub(vmul(D1, vdot(rx, ry, rz, S.bx.data(), S.by.data(), S.bz.data(), k)), vmul(D, vld(S.kb.data() + k)));
		m = vand(m, vand(vge(vD, zero), vle(vD, vmul(vld(S.lenB.data() + k), D))));
		if (!vbits(m)) continue;
		m = vand(m, vle(vadd(uD, vmul(vld(S.q.data() + k), vD)), vmul(vld(S.lenA.data() + k), D)));
		m = vexclude(m, S.id.data() + k, self);
		unsigned bits = vbits(m);
		if (bits) {	// lowest lane = first in list order, as in the scalar loop
			const int lane = std::countr_zero(bits);
			return k + lane;
		}
	}
	return -1;
}
#endif

// Sphere shadow test (half-b quadratic). o = light, r = light-to-point, r_len = |r|.
// (The same for the balls that only hold a smooth mesh or a cylinder. Apart, so the loops over plain balls stay short.)
TUBE_APART static bool held_hit(const ZRay_Object* ball, const Vec3& o, const Vec3& r, float r_len)
{
	if (ball->smooth >= 0) return g_smooth[ball->smooth]->blocks(o, r);
	return g_tubes[ball->tube].hit(o + r, r * (-1.0f / r_len), r_len) > 0;		// from the point to the lamp: the sun is too far off to start from
}
static inline bool shadow_sphere_hit(const ZRay_Object* MyObb, const Vec3& o, const Vec3& r, float r_len)
{
	if ((MyObb->smooth & MyObb->tube) >= 0) return held_hit(MyObb, o, r, r_len);		// either: -1 is all ones
	Vec3 dir = r * (1.0f / r_len);
	Vec3 Lv = MyObb->s - o;
	float b = dir.dot(Lv);			// half-b form
	if (b < 0) return false;
	float c = Lv.dot(Lv) - MyObb->radius_squared;
	float disc = b * b - c;
	if (r_len > 10000) { Vec3 d = Lv - dir * b; disc = MyObb->radius_squared - d.dot(d); }	// the sun: those squares are too big to subtract
	if (disc < 0) return false;
	float sq = std::sqrt(disc);
	float t0 = b - sq; if (t0 < 0) t0 = b + sq;
	return t0 >= 0 && t0 <= r_len;
}

// Does the hill keep the sun off a point? Inside, sunlight only comes through the tunnel mouth, so that's one
// look at where the ray to the sun crosses it. Outside, the ray has to be followed through the land.
static inline bool sun_shut_out(const Vec3& p, float spread) { return !g_ground.leaves(p, g_sun, spread); }
static inline bool sun_behind_hill(const Vec3& p) { return g_ground.tree.walk<true>({ p.x, p.y - 1.5f, p.z }, g_sun, 0.01f, 1e30f) < 1e30f; }

static inline bool trace_light_opt(const Vec3& o, const Vec3& r, float r_len, const ZRay_Object* OBJ, z_size_t li)
{
	const LightLists& L = g_light_shadowers[li];
	if (L.hill && (OBJ->indoors ? sun_shut_out(o + r, 0) : OBJ->pType != 3 && sun_behind_hill(o + r))) return true;
	auto test_sphere = [&](const ZRay_Object* MyObb) -> bool { return shadow_sphere_hit(MyObb, o, r, r_len); };
	const int nP = static_cast<int>(L.planes.size()), nS = static_cast<int>(L.spheres.size());
	int* cache = li < 64 ? &gtl_last_occluder[li] : nullptr;

	// 1) Last occluder first: neighbouring pixels are usually shadowed by the same object.
	//    It is tested with the same function as the list, so the answer never depends on which
	//    thread rendered which tile before (a stale entry just names some other plane of the list).
	int lastP = -1, lastS = -1;
	if (cache && *cache > 0 && *cache - 1 < nP) {
		lastP = *cache - 1;
		if (L.planes[lastP].obj != OBJ && shadow_plane_hit(L.planes[lastP], r)) return true;
	}
	else if (cache && *cache < 0 && -*cache - 1 < nS) {
		lastS = -*cache - 1;
		if (L.spheres[lastS] != OBJ && test_sphere(L.spheres[lastS])) return true;
	}

	// 2) The rest of the list. Any hit will do: a shadow ray only needs to know *whether* it's blocked.
#ifdef ZRAY_SIMD
	if (g_use_simd) {
		// The cached plane is not excluded: it was just tested and missed, so it misses again.
		int k = soa_first_hit(g_lsoa[li], r, obj_id(OBJ));
		if (k >= 0) { if (cache) *cache = k + 1; return true; }
	}
	else
#endif
	for (int k = 0; k < nP; k++) {
		const ShadowPlane& P = L.planes[k];
		if (k == lastP || P.obj == OBJ) continue;
		if (shadow_plane_hit(P, r)) { if (cache) *cache = k + 1; return true; }
	}
	if (OBJ->pType == 2 && !L.ball_list_of.empty() && L.ball_list_of[obj_id(OBJ)] >= 0) {		// a ball: only what can come between
		for (auto* sp : L.st_spheres_for(OBJ)) if ((sp != OBJ || sp->smooth >= 0) && test_sphere(sp)) return true;	// a mesh can shade itself
		for (auto* sp : L.dyn_spheres) if (sp != OBJ && test_sphere(sp)) return true;
		return false;
	}
	for (int k = 0; k < nS; k++) {
		if (k == lastS || (L.spheres[k] == OBJ && OBJ->smooth < 0)) continue;
		if (test_sphere(L.spheres[k])) { if (cache) *cache = -(k + 1); return true; }
	}
	return false;
}


// ---- OPT 10: cached shadows for static lights ----------------------------------------------------
// For a light that doesn't move and a plane that doesn't move, "is this point on the plane in shadow
// from things that don't move?" never changes. So it is worked out once, on a grid over the plane
// (a "shadow mask" in the plane's own u/v coordinates, one bit per g_shadow_texel x g_shadow_texel
// world units), and
// looked up afterwards. Things that do move (the spinning box, the panda ball) are still traced live,
// against a short per-light list. Light 0 rides on the camera, so it is never cached; neither are
// moving receivers (box faces) or spheres.
//
// Edges stay exact: each cell also has an "edge" bit, set when any of its 8 neighbours disagrees with
// it. A point in an edge cell gets a live trace against the static casters instead. Only a shadow
// thinner than a cell, falling entirely between cell centres, can be missed.
//
// Masks are baked lazily by whichever render thread first needs one (other threads trace live until
// it's ready), and thrown away if their light moves.
float g_shadow_texel = 2.0f;	// world units per mask cell
bool g_option_shadow_cache = true;
struct ShadowMask {
	std::atomic<int> state{ 0 };	// 0 = not baked, 1 = baking, 2 = ready
	int resU = 0, resV = 0;
	std::vector<uint64_t> lit;		// 1 bit per cell: 1 = lit (no static caster in the way), 0 = shadowed
	std::vector<uint64_t> edge;		// 1 bit per cell: some neighbouring cell disagrees, so trace exactly here
	bool exact = false;				// trace the smooth meshes' shadows here after all: see ready_mask()
	std::vector<BYTE> curved;		// 255 * how much of the lamp the smooth meshes hide from each cell. Empty = none of it. That takes many rays to find out, so it's kept, not traced
	// Cylinders are thin and there may be many, so most of what they shade is half-shadow, and in half-shadow everything that
	// might be in the way gets tested. So it's noted which of them shade each 8 x 8 cells, and where nothing else does.
	std::vector<const Tube*> tubes;		// the ones that shade any of this. Empty = none, or more than 64: then they're tested like the rest
	std::vector<uint64_t> tubes_at;		// per 8 x 8 cells: a bit for each of `tubes`
	std::vector<uint64_t> tubes_only;	// 1 bit per cell: nothing but cylinders (and smooth meshes) hides any of the lamp from here
	// It's filled in a patch at a time, as each is first seen.
	static const int PATCH = 16;		// cells, each way
	int patches = 0;					// across. 0 = all of it was done at once
	std::vector<std::atomic<uint8_t>> done;		// per patch: 0 = not yet, 1 = somebody's at it, 2 = yes
	void clear() {
		if (state.load() == 0) return;
		if (patches) { state.store(0); return; }		// it'll be wanted again next frame, so keep the memory. ready_mask() wipes it
		state.store(0); exact = false; lit.clear(); lit.shrink_to_fit(); edge.clear(); edge.shrink_to_fit(); curved.clear(); curved.shrink_to_fit();
		tubes.clear(); tubes.shrink_to_fit(); tubes_at.clear(); tubes_at.shrink_to_fit(); tubes_only.clear(); tubes_only.shrink_to_fit();
	}
	float curved_at(float u, float v) const {		// blended between the four nearest cells
		if (curved.empty()) return 0;
		const float x = std::min(std::max(u * resU - 0.5f, 0.0f), static_cast<float>(resU - 1)), y = std::min(std::max(v * resV - 0.5f, 0.0f), static_cast<float>(resV - 1));
		const int i = static_cast<int>(x), j = static_cast<int>(y), i1 = std::min(i + 1, resU - 1), j1 = std::min(j + 1, resV - 1);
		const float a = x - i, b = y - j;
		auto at = [&](int i, int j) { return static_cast<float>(curved[static_cast<size_t>(j) * resU + i]); };
		return ((at(i, j) * (1 - a) + at(i1, j) * a) * (1 - b) + (at(i, j1) * (1 - a) + at(i1, j1) * a) * b) * (1 / 255.0f);
	}
};
std::vector<std::unique_ptr<ShadowMask>> g_masks;	// [light index * object count + object index]
const float BIG_PLANE = 4000;						// planes this long get no masks and no corner shading grid
std::vector<int> g_mask_wait;						// per light: frames until it has been still long enough to be worth a mask
std::vector<Vec3> g_mask_light_pos;					// per light: position its masks were baked for
int g_mask_soft = -1;								// and the softness
std::atomic<long long> gatm_bake_us(0), gatm_bake_cells(0);

static inline bool is_dynamic_object(const ZRay_Object* o)
{
	int id = obj_id(o);
	if (g_box_idx == NONE) return id == static_cast<int>(g_panda_ball_idx) && g_panda_ball_idx != NONE;
	return (id >= static_cast<int>(g_box_idx) && id < static_cast<int>(g_box_idx) + 6) || id == static_cast<int>(g_panda_ball_idx);
}

// Static casters only: used to bake masks and for the exact test near mask edges.
static inline bool static_blocked(z_size_t li, const Vec3& o, const Vec3& r, float r_len, const ZRay_Object* self)
{
	const LightLists& L = g_light_shadowers[li];
	if (L.hill && (self->indoors ? sun_shut_out(o + r, 0) : self->pType != 3 && sun_behind_hill(o + r))) return true;
#ifdef ZRAY_SIMD
	if (g_use_simd) { if (soa_first_hit(g_lsoa_static[li], r, obj_id(self)) >= 0) return true; }
	else
#endif
	for (const ShadowPlane& P : L.st_planes) if (P.obj != self && shadow_plane_hit(P, r)) return true;
	for (auto* sp : L.st_spheres_for(self)) if ((sp != self || sp->smooth >= 0) && shadow_sphere_hit(sp, o, r, r_len)) return true;
	return false;
}
// ---- Soft shadows ---------------------------------------------------------------------------------
// A real lamp has a size, so at the edge of a shadow you can see part of it. The usual way to find how
// much is to fire many rays at different spots on the lamp. This works it out directly instead.
//
// Stand at the shaded point and look at the lamp: it's a disc. Slide that disc back along the ray to the
// plane of something in the way, and it's a smaller disc of radius lamp * (1 - t), where t is how far along
// the ray from the lamp the plane is. The hard test already gives u and v, where the middle of the disc lands.
// So how much of the lamp a rectangle hides is how much of a disc lies inside a rectangle. No noise,
// and one ray per lamp. Where the thing touches the surface t is 1, so the shadow starts sharp and
// widens with distance, as real ones do.
int g_soft_shadows = 1;		// lamp size multiplier: 0 = hard shadows

// Share of a disc of radius h that's on the inner side of a straight edge, x = how far in its middle is.
// The smoothstep curve is within 2% of the true circle formula.
static inline float disc_inside(float x, float h)
{
	if (x >= h) return 1;
	if (x <= -h) return 0;
	float q = x / h;
	return 0.5f + q * (0.75f - 0.25f * q * q);
}

// Share of the lamp hidden by one plane. Lengths are multiplied by D, as in shadow_plane_hit().
static inline float plane_cover(const ShadowPlane& P, const Vec3& r, float lamp)
{
	float D = r.dot(P.nu);
	if (D <= 0 || P.D1 >= D) return 0;
	float k = lamp * (1 - P.D1 / D);
	// The disc faces the ray, not the plane, so on the plane it's stretched to an ellipse. Its half-width
	// along an edge direction a works out as k * sqrt(1 + (r.a / r.n)^2).
	float ra = r.dot(P.dAu), uD = P.D1 * ra - D * P.ka, hu = k * std::sqrt(D * D * P.a2 + ra * ra), lu = P.lenA * D;
	if (uD <= -hu || uD >= lu + hu) return 0;
	float rb = r.dot(P.dBu), vD = P.D1 * rb - D * P.kb, hv = k * std::sqrt(D * D * P.b2 + rb * rb), lv = P.lenB * D;
	if (vD <= -hv || vD >= lv + hv) return 0;
	if (P.q > 0) {		// the far edge leans
		const float rc = ra + P.q * rb;
		return std::max(0.0f, disc_inside(uD, hu) + disc_inside(lu - uD - P.q * vD, k * std::sqrt(D * D * P.c2 + rc * rc)) - 1) * std::max(0.0f, disc_inside(vD, hv) + disc_inside(lv - vD, hv) - 1);
	}
	return std::max(0.0f, disc_inside(uD, hu) + disc_inside(lu - uD, hu) - 1) * std::max(0.0f, disc_inside(vD, hv) + disc_inside(lv - vD, hv) - 1);
}

TUBE_APART static float held_cover(const ZRay_Object* ball, const Vec3& o, const Vec3& r, float r_len, float lamp)
{
	if (ball->smooth >= 0) return g_smooth[ball->smooth]->cover(o, r, r_len, lamp);
	return g_tubes[ball->tube].cover(o + r, r * (-1.0f / r_len), r_len, lamp, disc_inside);
}
static inline float sphere_cover(const ZRay_Object* ball, const Vec3& o, const Vec3& r, float r_len, float lamp)
{
	if ((ball->smooth & ball->tube) >= 0) return held_cover(ball, o, r, r_len, lamp);
	Vec3 oc = ball->s - o;
	float t = oc.dot(r) / (r_len * r_len);
	if (t <= 0 || t >= 1) return 0;
	Vec3 d = r * t - oc;
	float h = lamp * (1 - t), R2 = ball->radius_squared, d2 = d.dot(d), R = std::sqrt(R2);
	if (d2 >= (R + h) * (R + h)) return 0;
	float c = disc_inside(R - std::sqrt(d2), h);
	return R < h ? std::min(c, R2 / (h * h)) : c;	// a ball smaller than the disc can't hide all of it
}

thread_local int gtl_last_static[64];	// per light: static plane that last hid the whole lamp, + 1

#ifdef ZRAY_SIMD
// The planes' part of static_cover(): find the few that could touch the disc, then work those out one at a time.
ZRAY_FN static float static_planes_cover_simd(const LightLists& L, z_size_t li, const Vec3& r, const ZRay_Object* self, int* last)
{
	const ShadowPlanesSoA& S = g_lsoa_static[li];
	float sum = 0;
	const vf rx = vset(r.x), ry = vset(r.y), rz = vset(r.z), zero = vset(0.0f), lamp = vset(L.lamp);
	for (int k = 0; k < S.padded; k += ZRAY_SIMD) {
		vf D = vdot(rx, ry, rz, S.nx.data(), S.ny.data(), S.nz.data(), k);
		vf D1 = vld(S.D1.data() + k);
		vm m = vand(vgt(D, zero), vlt(D1, D));
		if (!vbits(m)) continue;
		vf hk = vdiv(vmul(lamp, vsub(D, D1)), D), DD = vmul(D, D);
		vf ra = vdot(rx, ry, rz, S.ax.data(), S.ay.data(), S.az.data(), k);
		vf uD = vsub(vmul(D1, ra), vmul(D, vld(S.ka.data() + k))), hu = vmul(hk, vsqrt(vadd(vmul(DD, vld(S.a2.data() + k)), vmul(ra, ra))));
		m = vand(m, vand(vge(vadd(uD, hu), zero), vle(vsub(uD, hu), vmul(vld(S.lenA.data() + k), D))));
		if (!vbits(m)) continue;
		vf rb = vdot(rx, ry, rz, S.bx.data(), S.by.data(), S.bz.data(), k);
		vf vD = vsub(vmul(D1, rb), vmul(D, vld(S.kb.data() + k))), hv = vmul(hk, vsqrt(vadd(vmul(DD, vld(S.b2.data() + k)), vmul(rb, rb))));
		m = vand(m, vand(vge(vadd(vD, hv), zero), vle(vsub(vD, hv), vmul(vld(S.lenB.data() + k), D))));
		m = vexclude(m, S.id.data() + k, obj_id(self));
		for (unsigned bits = vbits(m); bits; bits &= bits - 1) {
			const int lane = std::countr_zero(bits);
			const int i = k + lane;
			float c = plane_cover(L.st_planes[i], r, L.lamp);
			if (c >= 1) { if (last) *last = i + 1; return 1; }
			sum += c;
			if (sum >= 1) return 1;
		}
	}
	return sum;
}
#endif

// Share of the lamp hidden by things that never move. Their shares are added: the sides of one thing, or
// two walls that meet, sit next to each other in front of the lamp and don't overlap.
// `curved`: count the smooth meshes too. TUBES: and the cylinders.
template<bool TUBES = true> static inline float static_cover(z_size_t li, const Vec3& o, const Vec3& r, float r_len, const ZRay_Object* self, bool curved = true)
{
	const LightLists& L = g_light_shadowers[li];
	if (L.hill) {
		if (self->indoors) { if (sun_shut_out(o + r, L.lamp / r_len)) return 1; }
		else if (!g_ground.behind_things(o + r, g_sun, L.lamp / r_len)) return self->pType == 3 ? 0.0f : sun_behind_hill(o + r) ? 1.0f : 0.0f;
	}
	int* last = li < 64 ? &gtl_last_static[li] : nullptr;
	if (last && *last > 0 && *last <= static_cast<int>(L.st_planes.size())) {
		const ShadowPlane& P = L.st_planes[*last - 1];
		if (P.obj != self && plane_cover(P, r, L.lamp) >= 1) return 1;
	}
	float sum = 0;
#ifdef ZRAY_SIMD
	if (g_use_simd) sum = static_planes_cover_simd(L, li, r, self, last);
	else
#endif
	for (int i = 0; i < static_cast<int>(L.st_planes.size()) && sum < 1; i++) {
		if (L.st_planes[i].obj == self) continue;
		float c = plane_cover(L.st_planes[i], r, L.lamp);
		if (c >= 1 && last) *last = i + 1;
		sum += c;
	}
	if (sum >= 1) return 1;
	for (auto* sp : L.st_spheres_for(self)) if (sp->smooth < 0 ? sp != self && (TUBES || sp->tube < 0) : curved) sum += sphere_cover(sp, o, r, r_len, L.lamp);
	if (L.hill && sum < 1 && self->pType != 3 && !self->indoors && sun_behind_hill(o + r)) return 1;
	return std::min(sum, 1.0f);
}

Vec3 g_dyn_centre; float g_dyn_radius = 0, g_dyn_radius2 = -1;	// a sphere round the spinning box, per frame; -1 = no box

// Does the line from the lamp to the point pass near the spinning box? Mostly not, and then its sides needn't be
// tested. (The ball needs no such check: its own test starts with one.)
static inline bool near_box(const Vec3& o, const Vec3& r, float r_len, float lamp)
{
	if (g_dyn_radius2 < 0) return false;
	Vec3 oc = g_dyn_centre - o;
	float t = oc.dot(r) / (r_len * r_len);
	t = std::min(std::max(t, 0.0f), 1.0f);
	Vec3 d = r * t - oc;
	const float reach = g_dyn_radius + lamp;
	return d.dot(d) <= reach * reach;
}

// Does the line from the lamp to the point pass near block b?
static inline bool near_block(size_t b, const Vec3& o, const Vec3& r, float r_len, float lamp)
{
	const Vec3 oc = g_mov_blocks[b].c - o;
	const float t = std::min(std::max(oc.dot(r) / (r_len * r_len), 0.0f), 1.0f);
	const Vec3 d = r * t - oc;
	const float reach = g_mov_blocks[b].R + lamp;
	return d.dot(d) <= reach * reach;
}

static inline bool dynamic_blocked(z_size_t li, const Vec3& o, const Vec3& r, float r_len, const ZRay_Object* self)
{
	const LightLists& L = g_light_shadowers[li];
	for (size_t b = 0; b < g_mov_blocks.size(); b++) if (g_mov_blocks[b].moving && near_block(b, o, r, r_len, 0))
		for (size_t k = 0; k < L.mov_planes.size(); k++) if (L.mov_block[k] == static_cast<int>(b) && L.mov_planes[k].obj != self && shadow_plane_hit(L.mov_planes[k], r)) return true;
	if (near_box(o, r, r_len, 0)) for (const ShadowPlane& P : L.dyn_planes) if (P.obj != self && shadow_plane_hit(P, r)) return true;
	for (auto* sp : L.dyn_spheres) if (sp != self && shadow_sphere_hit(sp, o, r, r_len)) return true;
	return false;
}

// Share of the lamp you can see past the things that move. The box and the ball are separate things that may
// overlap in front of the lamp, so what each lets through is multiplied.
// `vis`: how much of the lamp the things that stay put leave. Something pushed is counted as it will be at rest: added to what they hide.
static inline float dynamic_visible(z_size_t li, const Vec3& o, const Vec3& r, float r_len, const ZRay_Object* self, float vis)
{
	const LightLists& L = g_light_shadowers[li];
	float box = 0;
	if (near_box(o, r, r_len, L.lamp)) for (const ShadowPlane& P : L.dyn_planes) if (P.obj != self) box += plane_cover(P, r, L.lamp);
	if (box >= 1) return 0;
	for (size_t b = 0; b < g_mov_blocks.size(); b++) if (g_mov_blocks[b].moving && near_block(b, o, r, r_len, L.lamp)) {
		float cover = 0;
		for (size_t k = 0; k < L.mov_planes.size(); k++) if (L.mov_block[k] == static_cast<int>(b) && L.mov_planes[k].obj != self) cover += plane_cover(L.mov_planes[k], r, L.lamp);
		vis = std::max(vis - cover, 0.0f);
	}
	for (auto* sp : L.dyn_spheres) if (sp != self) { const float cover = sphere_cover(sp, o, r, r_len, L.lamp); vis = sp->movable ? std::max(vis - cover, 0.0f) : vis * (1 - cover); }
	return vis * (1 - box);
}

static bool scatter_live(const ZRay_Object& q);
// A mask is filled in a patch at a time, as each is first seen, by whichever thread sees it. (It was a whole wall at once, by one thread, while the
// frame waited: when a ball came to rest, or you turned to a wall for the first time, that was up to 0.18 s.) Here nothing is worked out yet, only made ready.
static void ready_mask(ShadowMask& M, z_size_t li, const ZRay_Object* face)
{
	M.resU = std::max(1, static_cast<int>(std::ceil(face->dA_len / g_shadow_texel)));
	M.resV = std::max(1, static_cast<int>(std::ceil(face->dB_len / g_shadow_texel)));
	const size_t cells = static_cast<size_t>(M.resU) * M.resV;
	M.lit.assign((cells + 63) / 64, 0); M.edge.assign(M.lit.size(), 0);
	bool bent = false;
	if (g_light_shadowers[li].lamp > 0) for (auto* sp : g_light_shadowers[li].st_spheres) bent |= sp->smooth >= 0;
	if (bent) M.curved.assign(cells, 0); else M.curved.clear();
	// Something you can push had a smooth mesh's shadow traced exactly while it moved. So it is at rest too, near the shadow's edges, or they'd change as it stops.
	M.exact = bent && scatter_live(*face);
	M.tubes.clear(); M.tubes_at.clear(); M.tubes_only.clear();
	if (g_light_shadowers[li].lamp > 0 && g_lights_active[li]->Type != 3 && !g_tubes.empty()) {
		for (auto* sp : g_light_shadowers[li].st_spheres) if (sp->tube >= 0 && sp != face) M.tubes.push_back(&g_tubes[sp->tube]);
		if (M.tubes.size() > 64) M.tubes.clear();
	}
	if (!M.tubes.empty()) { M.tubes_at.assign(static_cast<size_t>((M.resU + 7) / 8) * ((M.resV + 7) / 8), 0); M.tubes_only.assign(M.lit.size(), 0); }
	M.patches = (M.resU + ShadowMask::PATCH - 1) / ShadowMask::PATCH;
	const size_t n = static_cast<size_t>(M.patches) * ((M.resV + ShadowMask::PATCH - 1) / ShadowMask::PATCH);
	if (M.done.size() != n) M.done = std::vector<std::atomic<uint8_t>>(n);
	for (auto& d : M.done) d.store(0, std::memory_order_relaxed);
}
// Could something, held by a ball at c of radius R, come between the lamp and any of a patch? (For flat things.)
struct PatchWay {
	Vec3 mid, way; float wide, spread;
	PatchWay(const ShadowMask& M, const ZRay_Object* face, const Vec3& lpos, float lamp, int pi, int pj)
	{
		const int P = ShadowMask::PATCH, a0 = std::max(pi * P - 1, 0), a1 = std::min(pi * P + P + 1, M.resU), b0 = std::max(pj * P - 1, 0), b1 = std::min(pj * P + P + 1, M.resV);
		auto spot = [&](float i, float j) { return face->s + face->dA * (i / M.resU) + face->dB * (j / M.resV); };
		mid = spot((a0 + a1) * 0.5f, (b0 + b1) * 0.5f); const Vec3 to = lpos - mid; const float far_ = to.length();
		wide = Vec3(spot(static_cast<float>(a0), static_cast<float>(b0)) - mid).length() + Vec3(spot(static_cast<float>(a1), static_cast<float>(b0)) - mid).length();
		spread = (lamp + wide) / far_ * 1.01f; way = to * (1 / far_);
	}
	bool operator()(const Vec3& c, float R) const
	{
		const Vec3 d = c - mid; const float t = d.dot(way), all = R + wide + 1;
		if (t < -all) return false;
		const float reach = all + (t + all) * spread; const Vec3 off = d - way * t;
		return off.dot(off) <= reach * reach;
	}
};
// Something still has woken, or something moving has come to rest, at c: only the patches it could shade are out of date. Between frames.
static void forget_near(ShadowMask& M, const Light& L, const ZRay_Object* face, const Vec3& c, float R)
{
	if (M.state.load() == 0) return;
	const float lamp = L.size * g_soft_shadows;
	if (lamp <= 0 || face->tube >= 0 || !M.patches) { M.clear(); return; }
	const int P = ShadowMask::PATCH;
	for (size_t n = 0; n < M.done.size(); n++) {
		const int pi = static_cast<int>(n % M.patches), pj = static_cast<int>(n / M.patches);
		if (!M.done[n].load(std::memory_order_relaxed) || !PatchWay(M, face, L.s, lamp, pi, pj)(c, R)) continue;
		M.done[n].store(0, std::memory_order_relaxed);
		for (int j = pj * P; j < std::min(pj * P + P, M.resV); j++) for (int i = pi * P; i < std::min(pi * P + P, M.resU); i++) {
			const size_t b = static_cast<size_t>(j) * M.resU + i; const uint64_t keep = ~(1ull << (b & 63));
			M.lit[b >> 6] &= keep; M.edge[b >> 6] &= keep;
			if (!M.tubes.empty()) { M.tubes_only[b >> 6] &= keep; M.tubes_at[static_cast<size_t>(j / 8) * ((M.resU + 7) / 8) + i / 8] = 0; }
		}
	}
}
static void bake_patch(ShadowMask& M, z_size_t li, const ZRay_Object* face, const Vec3& lpos, int pi, int pj)
{
	const int P = ShadowMask::PATCH, i0 = pi * P, j0 = pj * P, i1 = std::min(i0 + P, M.resU), j1 = std::min(j0 + P, M.resV);
	const float lamp = g_light_shadowers[li].lamp;
	BYTE state[(P + 2) * (P + 2)];		// with the cells next to it all round, as they say where the edges are
	auto at = [&](int i, int j) -> BYTE& { return state[(j - j0 + 1) * (P + 2) + i - i0 + 1]; };
	const int a0 = std::max(i0 - 1, 0), a1 = std::min(i1 + 1, M.resU), b0 = std::max(j0 - 1, 0), b1 = std::min(j1 + 1, M.resV);
	auto spot = [&](float i, float j) { const float u = i / M.resU, v = j / M.resV; return face->tube >= 0 ? g_tubes[face->tube].point(u, v) : face->s + face->dA * u + face->dB * v; };
	// Which things could come between the lamp and any of it? Mostly none, or very few.
	const LightLists& L = g_light_shadowers[li];
	thread_local std::vector<const ShadowPlane*> planes; thread_local std::vector<const ZRay_Object*> balls;
	thread_local std::vector<int> tubes; tubes.clear();		// of M.tubes. If there are any, `balls` has no cylinders
	planes.clear(); balls.clear();
	const bool few = lamp > 0 && face->tube < 0;
	if (few) {
		const PatchWay near_it(M, face, lpos, lamp, pi, pj);
		for (const ShadowPlane& P : L.st_planes) if (P.obj != face && near_it(P.obj->s + P.obj->dA * 0.5f + P.obj->dB * 0.5f, (P.obj->dA.length() + P.obj->dB.length()) * 0.5f)) planes.push_back(&P);
		for (auto* sp : L.st_spheres_for(face)) if (sp != face && (sp->tube < 0 || M.tubes.empty()) && near_it(sp->s, std::sqrt(sp->radius_squared))) balls.push_back(sp);
		for (size_t k = 0; k < M.tubes.size(); k++) if (near_it(M.tubes[k]->middle(), M.tubes[k]->radius())) tubes.push_back(static_cast<int>(k));
		if (!L.hill && planes.empty() && balls.empty() && tubes.empty()) {		// nothing in the way of any of it
			for (int j = j0; j < j1; j++) for (int i = i0; i < i1; i++) { const size_t b = static_cast<size_t>(j) * M.resU + i; std::atomic_ref<uint64_t>(M.lit[b >> 6]).fetch_or(1ull << (b & 63), std::memory_order_relaxed); }
			return;
		}
	}
	else {
		for (auto* sp : L.st_spheres) if (sp->smooth >= 0) balls.push_back(sp);
		for (size_t k = 0; k < M.tubes.size(); k++) tubes.push_back(static_cast<int>(k));
	}
	BYTE other[(P + 2) * (P + 2)]; uint64_t by[(P + 2) * (P + 2)];		// if there are cylinders: does something else hide some of the lamp, and which of them do?
	bool hill = few && L.hill && !face->indoors;		// could the hills be in the way?
	if (hill) {
		Vec3 lo = { 1e30f, 1e30f, 1e30f }, hi = { -1e30f, -1e30f, -1e30f };
		for (int c = 0; c < 4; c++) { const Vec3 p = spot(static_cast<float>(c & 1 ? a1 : a0), static_cast<float>(c & 2 ? b1 : b0)); lo = { std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z) }; hi = { std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z) }; }
		hill = g_ground.tree.near_way((lo + hi) * 0.5f - Vec3{ 0, 1.5f, 0 }, (hi - lo) * 0.5f + Vec3{ 0.1f, 0.1f, 0.1f }, g_sun);
		if (!hill && planes.empty() && balls.empty()) {		// in the sun, all of it. The usual thing
			for (int j = j0; j < j1; j++) for (int i = i0; i < i1; i++) { const size_t b = static_cast<size_t>(j) * M.resU + i; std::atomic_ref<uint64_t>(M.lit[b >> 6]).fetch_or(1ull << (b & 63), std::memory_order_relaxed); }
			return;
		}
	}
	auto cover = [&](const Vec3& r, float len) {		// as static_cover(), but only of those
		const Vec3 p = lpos + r;
		if (L.hill) {
			if (face->indoors) { if (sun_shut_out(p, lamp / len)) return 1.0f; }
			else if (planes.empty() && balls.empty() || !g_ground.behind_things(p, g_sun, lamp / len)) return hill && sun_behind_hill(p) ? 1.0f : 0.0f;
		}
		float sum = 0;
		for (const ShadowPlane* P : planes) if ((sum += plane_cover(*P, r, lamp)) >= 1) return 1.0f;
		for (const ZRay_Object* sp : balls) if (sp->smooth < 0) sum += sphere_cover(sp, lpos, r, len, lamp);
		return hill && sum < 1 && sun_behind_hill(p) ? 1.0f : std::min(sum, 1.0f);
	};
	for (int j = b0; j < b1; j++) for (int i = a0; i < a1; i++) {
		const Vec3 r = spot(i + 0.5f, j + 0.5f) - lpos; const float len = r.length();
		float bent = 0;
		if (!M.curved.empty()) {
			for (auto* sp : balls) if (sp->smooth >= 0) bent += sphere_cover(sp, lpos, r, len, lamp);
			std::atomic_ref<BYTE>(M.curved[static_cast<size_t>(j) * M.resU + i]).store(static_cast<BYTE>(std::lround(255 * std::min(bent, 1.0f))), std::memory_order_relaxed);
		}
		float hidden = few ? cover(r, len) + bent : lamp > 0 ? (M.tubes.empty() ? static_cover(li, lpos, r, len, face, false) : static_cover<false>(li, lpos, r, len, face, false)) + bent : static_blocked(li, lpos, r, len, face);
		if (!M.tubes.empty()) {
			const size_t c = &at(i, j) - state; other[c] = hidden - bent > 0; by[c] = 0;
			const Vec3 p = lpos + r, to = r * (-1.0f / len);
			for (int k : tubes) if (const float q = M.tubes[k]->cover(p, to, len, lamp, disc_inside); q > 0) { hidden += q; by[c] |= 1ull << k; }
		}
		at(i, j) = hidden <= 0 ? 0 : hidden >= 1 ? 1 : 2;
	}
	for (int j = j0; j < j1; j++) for (int i = i0; i < i1; i++) {
		const BYTE c = at(i, j); bool e = c == 2;
		for (int y = std::max(j - 1, b0); y <= std::min(j + 1, b1 - 1) && !e; y++) for (int x = std::max(i - 1, a0); x <= std::min(i + 1, a1 - 1); x++) e |= at(x, y) != c;
		const size_t b = static_cast<size_t>(j) * M.resU + i; const uint64_t bit = 1ull << (b & 63);
		if (c != 1) std::atomic_ref<uint64_t>(M.lit[b >> 6]).fetch_or(bit, std::memory_order_relaxed);
		if (e) std::atomic_ref<uint64_t>(M.edge[b >> 6]).fetch_or(bit, std::memory_order_relaxed);
		if (!M.tubes.empty()) {		// (what's true of a cell next to it may be true of part of this one)
			bool any = false; uint64_t near_ = 0;
			for (int y = std::max(j - 1, b0); y <= std::min(j + 1, b1 - 1); y++) for (int x = std::max(i - 1, a0); x <= std::min(i + 1, a1 - 1); x++) { const size_t c = &at(x, y) - state; any |= other[c] != 0; near_ |= by[c]; }
			if (!any) std::atomic_ref<uint64_t>(M.tubes_only[b >> 6]).fetch_or(bit, std::memory_order_relaxed);
			if (near_) std::atomic_ref<uint64_t>(M.tubes_at[static_cast<size_t>(j / 8) * ((M.resU + 7) / 8) + i / 8]).fetch_or(near_, std::memory_order_relaxed);
		}
	}
}
// Which patch a spot is in.
static inline size_t mask_patch(const ShadowMask& M, float u, float v) { return static_cast<size_t>(std::min(static_cast<int>(v * M.resV), M.resV - 1) / ShadowMask::PATCH) * M.patches + std::min(static_cast<int>(u * M.resU), M.resU - 1) / ShadowMask::PATCH; }
static void need_patch(ShadowMask& M, z_size_t li, const ZRay_Object* face, const Vec3& lpos, float u, float v)
{
	const size_t n = mask_patch(M, u, v);
	if (M.done[n].load(std::memory_order_acquire) == 2) return;
	uint8_t expect = 0;
	if (M.done[n].compare_exchange_strong(expect, 1)) {
		const auto t0 = std::chrono::steady_clock::now();
		bake_patch(M, li, face, lpos, static_cast<int>(n % M.patches), static_cast<int>(n / M.patches)); M.done[n].store(2, std::memory_order_release);
		gatm_bake_cells += ShadowMask::PATCH * ShadowMask::PATCH; gatm_bake_us += std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count();
	}
	else while (M.done[n].load(std::memory_order_acquire) != 2) std::this_thread::yield();		// it takes less time than doing it as well
}

// 1 = lit, 0 = shadowed (by static casters), -1 = near an edge, or not worked out yet: trace it. u, v are in [0, 1].
static inline int mask_lookup(const ShadowMask& M, float u, float v)
{
	int i = std::min(static_cast<int>(u * M.resU), M.resU - 1), j = std::min(static_cast<int>(v * M.resV), M.resV - 1);
	size_t b = static_cast<size_t>(j) * M.resU + i;
	uint64_t bit = 1ull << (b & 63);
	if (M.patches && M.done[mask_patch(M, u, v)].load(std::memory_order_acquire) != 2) return -1;
	if (M.edge[b >> 6] & bit) return -1;
	return (M.lit[b >> 6] & bit) ? 1 : 0;
}

// In half-shadow, on something with a mask that knows its cylinders: how much of the lamp the still things hide.
TUBE_APART static float masked_cover(const ShadowMask& M, z_size_t li, const Vec3& o, const Vec3& r, float len, const ZRay_Object* face, float u, float v)
{
	const int i = std::min(static_cast<int>(u * M.resU), M.resU - 1), j = std::min(static_cast<int>(v * M.resV), M.resV - 1);
	const size_t b = static_cast<size_t>(j) * M.resU + i;
	float sum = M.tubes_only[b >> 6] >> (b & 63) & 1 ? 0.0f : static_cover<false>(li, o, r, len, face, false);
	if (sum < 1 && !M.tubes_at.empty()) {
		uint64_t near_ = M.tubes_at[static_cast<size_t>(j / 8) * ((M.resU + 7) / 8) + i / 8];
		const Vec3 p = o + r, to = r * (-1.0f / len);
		for (; near_ && sum < 1; near_ &= near_ - 1) sum += M.tubes[std::countr_zero(near_)]->cover(p, to, len, g_light_shadowers[li].lamp, disc_inside);
	}
	return std::min(sum, 1.0f);
}

#ifdef ZRAY_SOFT_REFERENCE
// The slow way, to check the fast one against: many rays, spread over the lamp's disc.
int g_soft_samples = 0;
static float reference_visible(const Light* LS, float lamp, const Vec3& r, float len, const ZRay_Object* self)
{
	Vec3 p = LS->s + r, dir = r * (1 / len);
	Vec3 up = std::fabs(dir.y) < 0.9f ? Vec3{ 0,1,0 } : Vec3{ 1,0,0 };
	Vec3 a = dir.cross_product(up).unitary(), b = dir.cross_product(a);
	int open = 0;
	for (int k = 0; k < g_soft_samples; k++) {
		float q = lamp * std::sqrt((k + 0.5f) / g_soft_samples), th = k * 2.399963f;
		Vec3 o = LS->s + a * (q * std::cos(th)) + b * (q * std::sin(th)), rr = p - o;
		float rl = rr.length(); bool hit = false;
		for (auto* O : g_objects_shadowers) {
			if (O == self || O->material.glass > 0 || O->pType == 3) continue;
			if (O->pType == 2) hit = shadow_sphere_hit(O, o, rr, rl);
			else {
				Vec3 sr = O->s - o; float D1 = sr.dot(O->nu);
				hit = D1 >= 0 && shadow_plane_hit(ShadowPlane(O, sr, D1), rr);
			}
			if (hit) break;
		}
		open += !hit;
	}
	return static_cast<float>(open) / g_soft_samples;
}
// For tests: how far the quick way is from the slow one, at random spots on the faces called `desc`, for every lamp near
// enough. Counts of the differences, a tenth of the lamp to a step.
extern std::vector<std::string> g_object_desc;
void bench_cover(const std::string& desc, int spots, int* steps, double& mean)
{
	std::mt19937 rng(5); std::uniform_real_distribution<float> U(0, 1);
	std::vector<const ZRay_Object*> faces;
	for (auto& o : g_objects) if (o.pType == 1 && static_cast<size_t>(obj_id(&o)) < g_object_desc.size() && g_object_desc[obj_id(&o)].rfind(desc, 0) == 0 && o.material.glass <= 0) faces.push_back(&o);
	double sum = 0; int n = 0;
	for (int k = 0; k < spots && !faces.empty(); k++) {
		const ZRay_Object* f = faces[rng() % faces.size()]; const float v = U(rng), u = f->in_cut(U(rng), v);
		const Vec3 p = f->s + f->dA * u + f->dB * v;
		for (size_t li = 0; li < g_lights_active.size(); li++) {
			const Light* L = g_lights_active[li]; const Vec3 r = p - L->s; const float len = r.length();
			if (L->Type == 3 || g_light_shadowers[li].lamp <= 0 || (L->reach > 0 && len >= L->reach) || r.dot(f->nu) <= 0) continue;
			const float quick = 1 - static_cover(li, L->s, r, len, f), slow = reference_visible(L, g_light_shadowers[li].lamp, r, len, f), d = std::fabs(quick - slow);
			steps[std::min(static_cast<int>(d * 10), 9)]++; sum += d; n++;
		}
	}
	mean = n ? sum / n : 0;
}
#endif

// ---- Light through glass --------------------------------------------------------------------------
// A glass ball is a lens, so its shadow has a bright spot where the light it caught is squeezed together.
// Tracing that properly means following light out from the lamps. This is the lens formula instead:
// 1/image = 1/focal - 1/lamp distance gives where the light comes to a point, and so how wide the beam is
// when it gets to the surface. The same light in a smaller circle is brighter. Can be more than 1.
bool g_option_glass = true;
std::vector<Optic> g_optics;		// prisms and lenses (see optic.h)
// ---- Splitting light into colours (dispersion) ----
// Glass bends blue more than red. A ray that goes into glass with a "dispersion" is followed as several, one for each band
// of colour from red to violet, each with its own index; what they see is added up, each counting for its own share of the red,
// green and blue. The shares add up to 1, so white stays white. A ray that's already one band isn't split again.
bool g_option_dispersion = true;		// 1
const int BANDS_MOST = 16;
int g_bands = 6;
struct Band { float off; Colour<float> share, near_; } g_band[BANDS_MOST];		// off: where between red (-0.5) and violet (0.5) its index is. near_: how much a colour right at it counts for (see band_edges)
thread_local int tl_band = -1;		// the band this thread is following now; -1 = white light
void set_bands(int n)
{
	g_bands = std::min(std::max(n, 3), BANDS_MOST);
	float sum[3] = { 0,0,0 };
	for (int k = 0; k < g_bands; k++) {
		Band& B = g_band[k];
		B.off = static_cast<float>(k) / (g_bands - 1) - 0.5f;
		// The index goes up with 1 / wavelength squared (Cauchy's formula), and each colour of the screen sees a hump of wavelengths
		const float red = 1 / (660.0f * 660), violet = 1 / (425.0f * 425), nm = 1 / std::sqrt(red + (violet - red) * (B.off + 0.5f)), w = k == 0 || k == g_bands - 1 ? 0.5f : 1;		// from the first to the last, so those two have only half a stretch each
		auto hump = [&](float at, float wide) { const float q = (nm - at) / wide; return std::exp(-q * q); };
		B.near_ = { 0, hump(455, 30), hump(540, 38), hump(620, 45) + 0.25f * hump(425, 18) };
		if (g_bands == 3) B.near_ = { 0, k == 2 ? 1.0f : 0.0f, k == 1 ? 1.0f : 0.0f, k == 0 ? 1.0f : 0.0f };
		B.share = { 0, B.near_.b * w, B.near_.g * w, B.near_.r * w };
		sum[0] += B.share.r; sum[1] += B.share.g; sum[2] += B.share.b;
	}
	for (int k = 0; k < g_bands; k++) for (Colour<float>* c : { &g_band[k].share, &g_band[k].near_ }) { c->r /= sum[0]; c->g /= sum[1]; c->b /= sum[2]; }
}
static inline int bands_of(const Material& m) { return m.dispersion > 0 && g_option_dispersion && tl_band < 0 ? g_bands : 1; }
static inline float index_of(const Material& m) { return m.dispersion > 0 && g_option_dispersion && tl_band >= 0 ? m.glass + m.dispersion * g_band[tl_band].off : m.glass; }
static inline float glass_light(const ZRay_Object* ball, const Vec3& o, const Vec3& r, float r_len, float lamp)
{
	const float hidden = sphere_cover(ball, o, r, r_len, lamp);
	if (hidden <= 0) return 1;
	Vec3 oc = ball->s - o;
	const float t = oc.dot(r) / (r_len * r_len);
	Vec3 d = r * t - oc;
	const float R2 = ball->radius_squared, R = std::sqrt(R2), n = ball->material.glass;
	const float before = t * r_len, after = (1 - t) * r_len;			// lamp to ball, ball to surface
	const float bend = 2 * (n - 1) / (n * R) - 1 / before;				// 1 / image distance
	const float beam = std::max(std::fabs(1 - after * bend) * t, 0.2f);	// width of the beam against the width of the shadow
	const float x2 = d.dot(d) / R2 / (2.25f * beam * beam);				// how far from its middle we are, squared
	const float spot = x2 < 1 ? (1 - x2) * (1 - x2) * std::min(1 / (beam * beam), 6.0f) : 0;
	return 1 - hidden + hidden * (0.12f + 0.85f * spot);
}

// How much of a light gets past the solid things to a point on MyFace (u,v = where on the plane):
// 0 = full shadow, 1 = all of it.

// The same for a spot on a smooth mesh: blended from its triangle's corners, each worked out the first time it's needed.
static float scatter_pass(const SmoothMesh& M, size_t li, const Light& L, const Vec3& r, float len, bool through_glass = true);
static inline float mesh_visible(const Light* MyLS, z_size_t li, const Vec3& r, float len, ZRay_Object* o, float u, float v)
{
	SmoothMesh& M = *g_smooth[o->smooth];
	const size_t lamp = MyLS - g_lights.data(); const bool soft = g_light_shadowers[li].lamp > 0;
	const float LIFT = 0.6f;		// clear of its own surface
	auto look = [&](const Vec3& p) {
		const Vec3 d = p - MyLS->s; const float l = d.length();
		if (M.trunk) {		// a tree keeps only the shadows of what can never move. The rest are worked out live, moving or still, so nothing changes when they stop
			const LightLists& L = g_light_shadowers[li]; float sum = L.hill && !o->indoors && sun_behind_hill(p) ? 1.0f : 0.0f;
			for (const ShadowPlane& P : L.st_planes) if (sum < 1 && !scatter_live(*P.obj)) sum += soft ? plane_cover(P, d, L.lamp) : shadow_plane_hit(P, d) ? 1.0f : 0.0f;
			for (auto* sp : L.st_spheres_for(o)) if (sum < 1 && !scatter_live(*sp) && (sp != o || sp->smooth >= 0)) sum += soft ? sphere_cover(sp, MyLS->s, d, l, L.lamp) : shadow_sphere_hit(sp, MyLS->s, d, l) ? 1.0f : 0.0f;
			return std::max(1 - sum, 0.0f);
		}
		return soft ? 1 - static_cover(li, MyLS->s, d, l, o) : static_blocked(li, MyLS->s, d, l, o) ? 0.0f : 1.0f;
	};
	float vis = 0;
	if (g_option_shadow_cache && lamp != 0 && (g_mask_wait[lamp] == 0 || MyLS->Type == 3) && lamp < M.seen.size()) {		// (at its corners for the sun even while it moves: many pixels share them, and it looks the same as when it stops)
		const SmoothMesh::Spot s = M.spot(u, v);
		for (int k = 0; k < 3; k++) {
			if (s.w[k] <= 0) continue;
			std::atomic<uint8_t>& kept = M.seen[lamp][s.at[k]];
			uint8_t q = kept.load(std::memory_order_relaxed);
			if (!q) {		// two threads may both work it out: they get the same answer
				const SmoothMesh::Corner& c = M.corners[s.at[k]];
				q = static_cast<uint8_t>(1 + std::lround(254 * std::max(look(c.at + c.out * LIFT), 0.0f)));
				kept.store(q, std::memory_order_relaxed);
			}
			vis += s.w[k] * (q - 1) * (1 / 254.0f);
		}
	}
	else vis = look(MyLS->s + r - M.inwards(u, v) * LIFT);
	if (vis <= 0) return 0;
	if (M.trunk) return li < M.passers.size() && !M.passers[li].empty() ? vis * scatter_pass(M, li, *MyLS, r, len, false) : vis;
	if (M.clear[li]) return vis;
	return soft ? dynamic_visible(li, MyLS->s, r, len, o, vis) : dynamic_blocked(li, MyLS->s, r, len, o) ? 0 : vis;
}

static inline float solid_visible(const Light* MyLS, z_size_t li, const Vec3& r, float len, ZRay_Object* MyFace, float u, float v)
{
	if (MyFace->smooth >= 0) return mesh_visible(MyLS, li, r, len, MyFace, u, v);
	const int Lidx = static_cast<int>(MyLS - g_lights.data());
	const bool soft = g_light_shadowers[li].lamp > 0;
#ifdef ZRAY_SOFT_REFERENCE
	if (soft && g_soft_samples) return reference_visible(MyLS, g_light_shadowers[li].lamp, r, len, MyFace);
#endif
	if (g_option_shadow_cache && Lidx != 0 && (g_mask_wait[Lidx] == 0 || MyLS->Type == 3) && (MyFace->pType == 1 || MyFace->tube >= 0) && MyFace->dA_len < BIG_PLANE && MyFace->dB_len < BIG_PLANE && !is_dynamic_object(MyFace) && !MyFace->moving) {
		ShadowMask& M = *g_masks[static_cast<size_t>(Lidx) * g_objects.size() + obj_id(MyFace)];
		int st = M.state.load(std::memory_order_acquire);
		if (st == 0) {
			int expect = 0;
			if (M.state.compare_exchange_strong(expect, 1)) {
				ready_mask(M, li, MyFace);
				M.state.store(2, std::memory_order_release);
				st = 2;
			}
		}
		if (st != 2) while ((st = M.state.load(std::memory_order_acquire)) != 2) std::this_thread::yield();		// (it's quick)
		if (st == 2) {
			if (M.patches) need_patch(M, li, MyFace, MyLS->s, u, v);
			int m = mask_lookup(M, u, v);
			if (soft) {
				float vis = m < 0 && M.exact ? 1 - static_cover(li, MyLS->s, r, len, MyFace) : m < 0 ? 1 - (M.tubes.empty() ? static_cover(li, MyLS->s, r, len, MyFace, false) : masked_cover(M, li, MyLS->s, r, len, MyFace, u, v)) - M.curved_at(u, v) : static_cast<float>(m);
				return vis > 0 ? dynamic_visible(li, MyLS->s, r, len, MyFace, vis) : 0;
			}
			bool stat = m == 0 || (m < 0 && static_blocked(li, MyLS->s, r, len, MyFace));
			return stat || dynamic_blocked(li, MyLS->s, r, len, MyFace) ? 0.0f : 1.0f;
		}
		// Another thread is baking this mask right now: trace live this time.
	}
	if (soft) {
		float vis = dynamic_visible(li, MyLS->s, r, len, MyFace, 1.0f);
		return vis > 0 ? vis * (1 - static_cover(li, MyLS->s, r, len, MyFace)) : 0;
	}
	return trace_light_opt(MyLS->s, r, len, MyFace, li) ? 0.0f : 1.0f;
}

static inline float light_visible(const Light* MyLS, z_size_t li, const Vec3& r, float len, ZRay_Object* MyFace, float u, float v)
{
	float vis = solid_visible(MyLS, li, r, len, MyFace, u, v);
	if (MyFace->smooth >= 0 && g_smooth[MyFace->smooth]->clear[li]) return vis;
	if (vis > 0) for (auto* ball : g_light_shadowers[li].glass) if (ball != MyFace) vis *= glass_light(ball, MyLS->s, r, len, g_light_shadowers[li].lamp);
	return vis;
}

// Follow a ray through a glass ball. It bends going in and again coming out; the second bend mirrors the first,
// so there's nothing to search for. r comes in unit length; `out` is the unit outward normal where it hits.
// Returns how far it went inside.
static inline float through_glass(const Vec3& r, const Vec3& out, float R, float n, const ZRay_Object* ball, const Vec3& p, Vec3& exit_p, Vec3& exit_r)
{
	const float ci = std::max(-r.dot(out), 0.0f), ct = std::sqrt(1 - (1 - ci * ci) / (n * n));	// Snell's law, as cosines
	Vec3 in = r * (1 / n) + out * (ci / n - ct);
	exit_p = p + in * (2 * R * ct);
	Vec3 out2 = (exit_p - ball->s) * (1 / R);
	exit_r = (in * n - out2 * (n * ct - ci)).unitary();
	return 2 * R * ct;
}

// ---- Ambient light and corner shading (ambient occlusion) -------------------------------------------
// Light that has bounced around the room reaches everywhere a little, so real shadows aren't black. That's
// faked with a faint light from all round: one colour from above, another from below. Corners get less of
// it, because the surfaces next to them block some directions.
//
// How open each spot is never changes for things that don't move, so it's worked out once at the start, on
// a coarse grid over every fixed plane, and blended between grid points when drawing. The ball and the box
// move, so what they block is worked out live, treating each as a ball.
bool g_option_ambient = true, g_option_ao = true;
Colour<float> g_ambient_above = { 0,0,0,0 }, g_ambient_below = { 0,0,0,0 };	// from world.json; none = black shadows, as before
const float AO_REACH = 100;		// things further away than this don't shade a corner
const float AO_CELL = 5;		// world units per grid cell
struct AoGrid {
	int W = 0, H = 0; std::vector<BYTE> open;	// 255 = nothing in the way
	inline float at(float u, float v) const
	{
		const float x = std::min(std::max(u * W - 0.5f, 0.0f), W - 1.001f), y = std::min(std::max(v * H - 0.5f, 0.0f), H - 1.001f);
		const int i = static_cast<int>(x), j = static_cast<int>(y);
		const float fx = x - i, fy = y - j;
		const BYTE* a = &open[static_cast<size_t>(j) * W + i], * b = a + W;
		return ((a[0] * (1 - fx) + a[1] * fx) * (1 - fy) + (b[0] * (1 - fx) + b[1] * fx) * fy) * (1.0f / 255);
	}
};
std::vector<AoGrid> g_ao;		// per object; W = 0 for the ones that move
std::atomic<long long> gatm_ao_us(0), gatm_ao_cells(0);

static void bake_ao()
{
	auto t0 = std::chrono::steady_clock::now();
	std::vector<const ZRay_Object*> walls;
	for (auto& o : g_objects) if (o.pType == 1 && o.casts_shadows && o.shades && !is_dynamic_object(&o) && !o.movable) walls.push_back(&o);
	g_ao.assign(g_objects.size(), AoGrid());

	// Nearest thing from p along d, whichever way it faces. `back` = it was hit from behind.
	auto nearest = [](const std::vector<const ZRay_Object*>& among, const Vec3& p, const Vec3& d, const ZRay_Object* self, bool fronts_only, bool& back) {
		float best = 1e30f;
		for (auto* w : among) {
			if (w == self) continue;
			float D = d.dot(w->nu);
			if (D == 0 || (fronts_only && D < 0)) continue;
			float t = (w->s - p).dot(w->nu) / D;
			if (t <= 0.01f || t >= best) continue;
			Vec3 q = p + d * t - w->s;
			float u = q.dot(w->gA), v = q.dot(w->gB);
			if (u < 0 || v < 0 || u > w->dA_len || v > w->dB_len) continue;
			if (w->cut > 0 && u / w->dA_len + w->cut * v / w->dB_len > 1) continue;
			best = t; back = D < 0;
		}
		return best;
	};

	auto G_rows = [&](const ZRay_Object* w) { return g_ao[obj_id(w)].H; };
	// At least how far apart a row of points and a panel are: the gap between the boxes round them.
	auto gap = [](const Vec3& p, const Vec3& along, const Vec3& s, const Vec3& a, const Vec3& b) {
		auto one = [](float p, float along, float s, float a, float b) {
			const float lo = s + std::min(a, 0.0f) + std::min(b, 0.0f), hi = s + std::max(a, 0.0f) + std::max(b, 0.0f);
			return std::max(std::max(lo - (p + std::max(along, 0.0f)), p + std::min(along, 0.0f) - hi), 0.0f);
		};
		const float x = one(p.x, along.x, s.x, a.x, b.x), y = one(p.y, along.y, s.y, a.y, b.y), z = one(p.z, along.z, s.z, a.z, b.z);
		return std::sqrt(x * x + y * y + z * z);
	};

	// Directions spread over the half-sphere, more of them near straight up, as that's where most light comes from.
	const int RAYS = 128;
	struct Dir { float a, b, n; };
	std::vector<Dir> dirs(RAYS);
	for (int k = 0; k < RAYS; k++) {
		float q = std::sqrt((k + 0.5f) / RAYS), th = k * 2.399963f;
		dirs[k] = { q * std::cos(th), q * std::sin(th), std::sqrt(1 - q * q) };
	}

	// The same for the smooth meshes near by.
	auto nearest_mesh = [](const std::vector<const SmoothMesh*>& among, const Vec3& p, const Vec3& d, float t) {
		for (auto* m : among) if (m->near_line(p, d * AO_REACH, 0)) t = m->tree.walk<false>(p, d, 0.05f, t);
		return t;
	};
	// And the cylinders. Thin ones are left out: too few rays would find them, and that shows as blotches.
	std::vector<const Tube*> tubes;
	for (auto& o : g_objects) if (o.tube >= 0 && o.casts_shadows && o.shades && g_tubes[o.tube].r >= 5) tubes.push_back(&g_tubes[o.tube]);
	auto tubes_near = [&](const Vec3& lo, const Vec3& hi, std::vector<const Tube*>& found) {
		found.clear();
		const float R = AO_REACH + 1;
		for (auto* t : tubes) { Vec3 a, b; t->box(a, b); if (a.x < hi.x + R && b.x > lo.x - R && a.y < hi.y + R && b.y > lo.y - R && a.z < hi.z + R && b.z > lo.z - R) found.push_back(t); }
	};
	auto nearest_tube = [](const std::vector<const Tube*>& among, const Vec3& p, const Vec3& d, float t) {
		for (auto* q : among) if (const float h = q->hit(p, d, t); h > 0) t = h;
		return t;
	};
	auto meshes_near = [](const Vec3& lo, const Vec3& hi, std::vector<const SmoothMesh*>& found) {
		found.clear();
		const float R = AO_REACH + 1;
		for (auto& m : g_smooth) if (m->lo.x < hi.x + R && m->hi.x > lo.x - R && m->lo.y < hi.y + R && m->hi.y > lo.y - R && m->lo.z < hi.z + R && m->hi.z > lo.z - R) found.push_back(m.get());
	};

	struct Job { const ZRay_Object* w; int row; };
	std::vector<Job> jobs;
	for (auto* w : walls) {
		if (w->dA_len > BIG_PLANE || w->dB_len > BIG_PLANE) continue;
		AoGrid& G = g_ao[obj_id(w)];
		G.W = std::max(2, static_cast<int>(std::ceil(w->dA_len / AO_CELL))); G.H = std::max(2, static_cast<int>(std::ceil(w->dB_len / AO_CELL)));
		G.open.assign(static_cast<size_t>(G.W) * G.H, 255);
		for (int j = 0; j < G.H; j++) jobs.push_back({ w, j });
		gatm_ao_cells += static_cast<long long>(G.W) * G.H;
	}
	std::vector<std::vector<BYTE>> covered(g_objects.size());
	for (auto* w : walls) covered[obj_id(w)].assign(g_ao[obj_id(w)].open.size(), 0);

	std::atomic<size_t> next(0);
	auto work = [&]() {
		std::vector<const ZRay_Object*> close;		// only what's near enough to shade this row
		std::vector<const SmoothMesh*> curved; std::vector<const Tube*> pipes;
		for (size_t n; (n = next.fetch_add(1)) < jobs.size();) {
			const ZRay_Object* w = jobs[n].w; const int j = jobs[n].row;
			const Vec3 from = w->s + w->dB * ((j + 0.5f) / G_rows(w));
			close.clear();
			for (auto* q : walls) if (gap(from, w->dA, q->s, q->dA, q->dB) <= AO_REACH + 1) close.push_back(q);
			const Vec3 to = from + w->dA;
			meshes_near({ std::min(from.x, to.x), std::min(from.y, to.y), std::min(from.z, to.z) }, { std::max(from.x, to.x), std::max(from.y, to.y), std::max(from.z, to.z) }, curved);
			tubes_near({ std::min(from.x, to.x), std::min(from.y, to.y), std::min(from.z, to.z) }, { std::max(from.x, to.x), std::max(from.y, to.y), std::max(from.z, to.z) }, pipes);
			AoGrid& G = g_ao[obj_id(w)];
			const Vec3 out = -w->nu, across = w->square_to_dA();
			for (int i = 0; i < G.W; i++) {
				const size_t c = static_cast<size_t>(j) * G.W + i;
				const float v = (j + 0.5f) / G.H;
				Vec3 p = w->s + w->dA * w->in_cut((i + 0.5f) / G.W, v) + w->dB * v;
				bool back = false;
				nearest(walls, p, out, w, false, back);
				if (back) { covered[obj_id(w)][c] = 1; continue; }	// under something: filled in below
				float blocked = 0;
				for (const Dir& d : dirs) {
					const Vec3 dir = w->dAu * d.a + across * d.b + out * d.n;
					float t = nearest(close, p, dir, w, true, back);
					if (!curved.empty()) t = nearest_mesh(curved, p, dir, t);
					if (!pipes.empty()) t = nearest_tube(pipes, p, dir, t);
					if (t < AO_REACH) { float f = 1 - t / AO_REACH; blocked += f * f; }
				}
				G.open[c] = static_cast<BYTE>(std::lround(255 * (1 - blocked / RAYS)));
			}
		}
	};
	std::vector<std::thread> pool;
	for (unsigned k = 0; k < std::max(1u, std::thread::hardware_concurrency()); k++) pool.emplace_back(work);
	for (auto& th : pool) th.join();

	const int FEW = 32;		// for a mesh of many small triangles: fewer rays from each corner
	Dir few[FEW];
	for (int k = 0; k < FEW; k++) { const float q = std::sqrt((k + 0.5f) / FEW), th = k * 2.399963f; few[k] = { q * std::cos(th), q * std::sin(th), std::sqrt(1 - q * q) }; }
	for (auto& m : g_smooth) {		// the smooth meshes' own corners
		const bool many = m->corners.size() > 20000; const Dir* const use = many ? few : &dirs[0]; const int rays = many ? FEW : RAYS;
		std::vector<const ZRay_Object*> close; std::vector<const SmoothMesh*> curved;
		const Vec3 size = m->hi - m->lo;
		for (auto* q : walls) if (gap(m->lo, { size.x, 0, 0 }, q->s, q->dA, q->dB) <= AO_REACH + 1 + size.y + size.z) close.push_back(q);
		meshes_near(m->lo, m->hi, curved);
		std::atomic<size_t> at(0); pool.clear();
		for (unsigned k = 0; k < std::max(1u, std::thread::hardware_concurrency()); k++) pool.emplace_back([&]() {
			for (size_t n; (n = at.fetch_add(1)) < m->corners.size();) {
				const Vec3 out = m->corners[n].out, p = m->corners[n].at + out * 0.3f, a = (std::fabs(out.y) < 0.9f ? Vec3{ 0,1,0 } : Vec3{ 1,0,0 }).cross_product(out).unitary(), b = out.cross_product(a);
				float blocked = 0; bool back = false;
				for (int k = 0; k < rays; k++) {
					const Dir& d = use[k];
					const Vec3 dir = a * d.a + b * d.b + out * d.n;
					const float t = nearest_mesh(curved, p, dir, nearest(close, p, dir, nullptr, true, back));
					if (t < AO_REACH) { const float f = 1 - t / AO_REACH; blocked += f * f; }
				}
				m->open[n] = 1 - blocked / rays;
			}
		});
		for (auto& th : pool) th.join();
	}

	for (Tube& T : g_tubes) {		// the cylinders' own spots
		Vec3 lo, hi; T.box(lo, hi); const Vec3 size = hi - lo;
		std::vector<const ZRay_Object*> close; std::vector<const SmoothMesh*> curved; std::vector<const Tube*> pipes;
		for (auto* q : walls) if (gap(lo, { size.x, 0, 0 }, q->s, q->dA, q->dB) <= AO_REACH + 1 + size.y + size.z) close.push_back(q);
		meshes_near(lo, hi, curved); tubes_near(lo, hi, pipes);
		std::erase(pipes, &T);
		for (size_t n = 0; n < T.spots(); n++) {
			Vec3 p, out; T.spot(n, p, out);
			const Vec3 from = p + out * 0.1f, a = (std::fabs(out.y) < 0.9f ? Vec3{ 0,1,0 } : Vec3{ 1,0,0 }).cross_product(out).unitary(), b = out.cross_product(a);
			float blocked = 0; bool back = false;
			for (const Dir& d : dirs) {
				const Vec3 dir = a * d.a + b * d.b + out * d.n;
				const float t = nearest_tube(pipes, from, dir, nearest_mesh(curved, from, dir, nearest(close, from, dir, nullptr, true, back)));
				if (t < AO_REACH) { const float f = 1 - t / AO_REACH; blocked += f * f; }
			}
			T.open[n] = 1 - blocked / RAYS;
		}
	}

	// A grid point hidden under something (a poster on the wall) has no real answer, but blending would let it
	// show round the edges. Give it the average of its neighbours, working inwards.
	for (auto* w : walls) {
		AoGrid& G = g_ao[obj_id(w)]; auto& cov = covered[obj_id(w)];
		for (int pass = 0; pass < 3; pass++) {
			auto was = cov;
			for (int j = 0; j < G.H; j++) for (int i = 0; i < G.W; i++) {
				const size_t c = static_cast<size_t>(j) * G.W + i;
				if (!was[c]) continue;
				int sum = 0, cnt = 0;
				for (int dj = -1; dj <= 1; dj++) for (int di = -1; di <= 1; di++) {
					int x = i + di, y = j + dj;
					if (x < 0 || y < 0 || x >= G.W || y >= G.H || was[static_cast<size_t>(y) * G.W + x]) continue;
					sum += G.open[static_cast<size_t>(y) * G.W + x]; cnt++;
				}
				if (cnt) { G.open[c] = static_cast<BYTE>(sum / cnt); cov[c] = 0; }
			}
		}
	}
	gatm_ao_us += std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count();
}

// For the live part: the two moving things, and the big fixed planes near each. Set once a frame.
struct AoMover { Vec3 c = { 0,0,0 }; float R2 = 0; std::vector<const ZRay_Object*> near_planes; };
AoMover g_ao_ball, g_ao_box;

static void find_ao_movers()
{
	g_ao_ball.R2 = g_ao_box.R2 = 0;
	if (g_panda_ball_idx < g_objects.size()) { g_ao_ball.c = g_objects[g_panda_ball_idx].s; g_ao_ball.R2 = g_objects[g_panda_ball_idx].radius_squared; }
	if (g_box_idx != NONE && g_box_idx + 6 <= g_objects.size() && is_dynamic_object(&g_objects[g_box_idx])) {
		Vec3 c = { 0,0,0 };
		for (z_size_t k = g_box_idx; k < g_box_idx + 6; k++) { const ZRay_Object& f = g_objects[k]; c = c + f.s + f.dA * 0.5f + f.dB * 0.5f; }
		float R = g_objects[g_box_idx].dA_len * 0.69f;	// a ball that looks the same size as the cube, on average
		g_ao_box.c = c * (1.0f / 6); g_ao_box.R2 = R * R;
	}
	for (AoMover* m : { &g_ao_ball, &g_ao_box }) {
		m->near_planes.clear();
		for (auto* w : g_objects_shadowers) {
			if (w->pType != 1 || is_dynamic_object(w) || w->dA_len < 150 || w->dB_len < 150) continue;
			Vec3 q = m->c - w->s;
			float h = -q.dot(w->nu), u = q.dot(w->gA), v = q.dot(w->gB);
			if (h > 0 && h < AO_REACH + std::sqrt(m->R2) && u >= 0 && v >= 0 && u <= w->dA_len && v <= w->dB_len) m->near_planes.push_back(w);
		}
	}
}

// Share of the light from all round that a ball blocks, at p on a surface facing `out`.
static inline float ball_blocks(const AoMover& m, const Vec3& p, const Vec3& out)
{
	Vec3 d = m.c - p;
	float d2 = d.dot(d), up = d.dot(out);
	if (up <= 0 || m.R2 <= 0) return 0;
	d2 = std::max(d2, m.R2);
	return m.R2 * up / (d2 * std::sqrt(d2));
}

// What the ball and the box leave open, for something that doesn't move.
static inline float movers_open(const ZRay_Object* face, const Vec3& p, const Vec3& out)
{
	if (is_dynamic_object(face)) return 1 - ball_blocks(face->pType == 2 ? g_ao_box : g_ao_ball, p, out);
	return (1 - ball_blocks(g_ao_ball, p, out)) * (1 - ball_blocks(g_ao_box, p, out));
}

// 1 = open to light from every side, 0 = none gets in. u, v are in [0, 1].
static inline float openness(const ZRay_Object* face, const Vec3& p, const Vec3& out, float u, float v)
{
	if (face->pType == 3) return 1;
	if (face->smooth >= 0) return g_smooth[face->smooth]->openness(u, v) * ((1 - ball_blocks(g_ao_ball, p, out)) * (1 - ball_blocks(g_ao_box, p, out)));
	if (face->tube >= 0) return g_tubes[face->tube].openness(u, v) * ((1 - ball_blocks(g_ao_ball, p, out)) * (1 - ball_blocks(g_ao_box, p, out)));
	const AoGrid& G = g_ao[obj_id(face)];
	if (G.W) return G.at(u, v) * ((1 - ball_blocks(g_ao_ball, p, out)) * (1 - ball_blocks(g_ao_box, p, out)));
	if (!is_dynamic_object(face)) return (1 - ball_blocks(g_ao_ball, p, out)) * (1 - ball_blocks(g_ao_box, p, out));	// no grid: a huge plane, or a ball
	// A moving thing: the big planes near it, and the other moving thing.
	const bool ball = face->pType == 2;
	float open = 1 - ball_blocks(ball ? g_ao_box : g_ao_ball, p, out);
	for (auto* w : (ball ? g_ao_ball : g_ao_box).near_planes) {
		float f = 1 - std::max((w->s - p).dot(w->nu), 0.0f) / AO_REACH;		// 1 = touching it
		if (f > 0) open *= 1 - f * f * 0.5f * (1 + out.dot(w->nu));			// a wall fills half the view if you're side on to it
	}
	return open;
}

// x to the power n, by repeated squaring.
static inline float ipow(float x, int n)
{
	float p = 1;
	for (; n; n >>= 1, x *= x) if (n & 1) p *= x;
	return p;
}

// Colour of the point ii on MyFace, seen along the unit ray r. Adds the matte colour to `pixel` and the
// shine to `glow`. They are kept apart because only the matte part is shown in pink when it's far too bright:
// a highlight is meant to be.
static const ZRay_Object* trace_reflection(const Vec3& o, const Vec3& r, const PlaneView* view, float dist, int depth, float weight, Colour<float>& pixel, Colour<float>& glow, int tries = 0, EyeHit* later = nullptr);
thread_local float tl_hit = 0;		// how far the last trace_reflection() went before it hit something

// ---- Half-detail reflections ----
// A faint reflection (a polished floor, not a mirror) doesn't need a ray for every pixel. It's traced at
// every second pixel each way, and the pixels between take the average of their neighbours. That's only done
// where the neighbours all see the same object; anywhere else the pixel gets its own ray, so edges stay sharp.
bool g_option_reflect_full = false;
// ---- Fog ------------------------------------------------------------------------------------------
// Mist in the air does two things: it hides what's far away, and it catches light on its way past, so you see
// the light itself, with shadows hanging in it.
//
// The usual way to draw that is to step along every ray and ask at each step whether each lamp can be seen,
// which takes many steps or it looks grainy. This works it out exactly instead, with no steps:
//  * The shadow behind a flat panel is a solid shape with flat sides: one where the panel is, and one through
//    the lamp and each edge. A ray is inside between two distances, and each side needs one division.
//    A ball's shadow is a cone, so that's a square root.
//  * The light caught between two distances has a formula, an arctangent.
// So: the light caught along the whole ray, less what would have been caught in each shadow.
int g_fog = 1;							// how thick: 0 = none, else a multiplier
float g_fog_density = 0;				// from world.json: share of the light lost per unit of distance; 0 = no fog
float g_haze_density = 0;				// the same outdoors
float g_haze_sigma = 0;					// and this frame
float g_fog_light = 1;					// how brightly the mist shows up the lamps
float g_fog_reach = 120;				// how far from a lamp its light is half as strong in the air
Colour<float> g_fog_colour = { 0,1,1,1 };
bool g_fog_sun = false;					// the sun is shining on it
struct FogLight {
	int n = 0, padded = 0;
	std::vector<float> x[5], y[5], z[5], eye[5];	// inside the shadow: dot(side, point - lamp) >= near, for all five sides
	std::vector<float> near_;						// only the first side (the panel itself) isn't through the lamp
	struct Ball { Vec3 c; float R2, D2; };
	std::vector<Ball> balls;						// c = from the lamp to the ball
	int cones = 0; float cone[4] = {}; Vec3 axis;	// a spotlight's soft edge, as four cones inside each other
};
std::vector<FogLight> g_fog_lights;		// per active light, rebuilt every frame
float g_fog_sigma = 0;					// density this frame, 0 = off
std::vector<const Room*> g_clear_rooms;	// this frame: rooms in view with clear air

#include "beams.h"
Beams g_beams;
float g_glare = 0;						// from world.json, for fog x4: 0 = no sunbeams
// At x1 the air is too clear to see beams in, so they start at x2. That also leaves the desert as it is.
static void ready_beams()
{
	g_beams.share = g_glare > 0 && g_fog > 1 && g_fog_sun && g_ground.on ? std::min(std::max((-g_sun.y - 0.02f) * 10, 0.0f), 1.0f) : 0;
	g_beams.glare = g_glare * std::min((g_fog - 1) / 3.0f + 0.33f, 1.0f) * g_beams.share;
	if (g_beams.share <= 0) return;
	auto old = [](const BeamMap& m) { return m.half <= 0 || (m.sun - g_sun).length() > 1e-6f; };
	bool do_land = old(g_beams.land), do_tree = g_beams.has_tree && old(g_beams.tree);
	if (!do_land && !do_tree) return;
	if (g_ground.inside(g_camera.fp) && !room_seen(-1)) return;		// not while nothing outdoors can be seen
	// While the sun moves they take turns, one a frame. If there's no old one, or it's from hours ago, it's both.
	if (do_land && do_tree && g_beams.land.half > 0 && g_beams.tree.half > 0 && (g_beams.tree.sun - g_sun).length() < 0.1f) { g_beams.turn = !g_beams.turn; (g_beams.turn ? do_tree : do_land) = false; }
	auto land = [](const Vec3& o, const Vec3& r) { int tri = -1; const float d = g_ground.tree.walk<false, true>(o, r, 0.01f, 1e7f, &tri); return d < 1e7f ? d + 12 : 0.0f; };		// 12: or the ground would shade the air on it
	if (do_land) g_beams.land.make(Vec3{ (g_ground.mouth_x0 + g_ground.mouth_x1) * 0.5f, 0, g_ground.mouth_z }, 2600, g_sun, land);
	if (!do_tree) return;
	g_beams.has_tree = false;
	for (auto& M : g_smooth) if (M->trunk) {
		g_beams.has_tree = true;
		g_beams.tree.make(M->middle(), M->radius(), g_sun, [&](const Vec3& o, const Vec3& r) { float which = 0; const float a = M->hit(o, r, 1e7f, which), b = land(o, r); return a > 0 && a < 1e7f && (b <= 0 || a < b) ? a : b; });
		break;		// one tree
	}
}

static void build_fog()
{
	g_fog_sigma = g_option_lighting ? g_fog_density * g_fog : 0;
	// Rooms with clear air are cut out of every ray (fog_way), wherever the eye is. If none of what can be seen has
	// any mist, there's none to work out.
	g_clear_rooms.clear();
	bool misty = false;
	for (size_t i = 0; i < g_rooms.size(); i++) {
		if (g_rooms[i].fog == 0) { if (room_seen(static_cast<int>(i)) || static_cast<int>(i) == g_eye_room) g_clear_rooms.push_back(&g_rooms[i]); }
		else misty |= room_seen(static_cast<int>(i)) || static_cast<int>(i) == g_eye_room;
	}
	misty |= room_seen(-1);
	if (!misty) g_fog_sigma = 0;
	g_haze_sigma = std::max(g_haze_density * g_fog, 1e-9f);
	g_beams.share = 0;
	if (g_fog_sigma <= 0) return;
	g_fog_lights.resize(g_lights_active.size());
	g_fog_sun = false;
	for (auto* L : g_lights_active) g_fog_sun |= L->Type == 3 && g_sky_on;
	ready_beams();
	for (size_t i = 0; i < g_lights_active.size(); i++) {
		FogLight& F = g_fog_lights[i]; const Light& L = *g_lights_active[i];
		// Biggest first. Walls are ruled out by their first side alone, but only if the whole group of 8 is.
		std::vector<ShadowPlane> P = g_light_shadowers[i].planes;
		const bool sun = L.Type == 3;
		if (g_ground.on) std::erase_if(P, [&](const ShadowPlane& p) { return p.obj->indoors == sun; });	// lamps light the mist inside, the sun the haze outside
		std::stable_sort(P.begin(), P.end(), [](const ShadowPlane& a, const ShadowPlane& b) { return a.lenA * a.lenB > b.lenA * b.lenB; });
		F.n = g_option_shadows ? static_cast<int>(P.size()) : 0; F.padded = (F.n + 15) / 16 * 16;
		for (int e = 0; e < 5; e++) { for (auto* v : { &F.x[e], &F.y[e], &F.z[e] }) v->assign(F.padded, 0.0f); F.eye[e].assign(F.padded, -1.0f); }
		F.near_.assign(F.padded, 1.0f);
		const Vec3 eye = g_camera.fp - L.s;
		for (int k = 0; k < F.n; k++) {
			const ShadowPlane& p = P[k];
			const Vec3 side[5] = { p.nu, p.dAu * p.D1 - p.nu * p.ka, p.nu * (p.ka + p.q * p.kb + p.lenA) - (p.dAu + p.dBu * p.q) * p.D1, p.dBu * p.D1 - p.nu * p.kb, p.nu * (p.kb + p.lenB) - p.dBu * p.D1 };
			F.near_[k] = p.D1;
			for (int e = 0; e < 5; e++) { F.x[e][k] = side[e].x; F.y[e][k] = side[e].y; F.z[e][k] = side[e].z; F.eye[e][k] = side[e].dot(eye) - (e ? 0 : p.D1); }
		}
		F.balls.clear();
		if (g_option_shadows) for (auto* b : g_light_shadowers[i].spheres) { if ((g_ground.on && b->indoors == sun) || b->smooth >= 0 || b->tube >= 0) continue; Vec3 c = b->s - L.s; if (c.dot(c) > b->radius_squared) F.balls.push_back({ c, b->radius_squared, c.dot(c) }); }
		F.cones = 0;
		if (L.Type == 2) {
			F.cones = 4; F.axis = (Vec3(L.direction) - L.s).unitary();
			const float edge = 1 - L.Cone, full = 1 - L.FuzFactor * L.Cone;
			for (int k = 0; k < 4; k++) F.cone[k] = std::max(edge + (full - edge) * (k + 0.5f) / 4, 0.001f);
		}
	}
}

const float FOG_FAR = 40000;
struct FogSpan { float a, b; };
// Which part of a ray is inside the hill and which is outside. The air is different: inside it's mist lit by the
// lamps, outside it's thin haze lit by the sun. The only way between them is the tunnel mouth.
struct FogWay { FogSpan in, out; };
// The mist inside, less the rooms with clear air: a ray from mist into one stops catching mist at its doorway, and
// one starting in one starts catching it where it leaves. (One through a clear room and out again into mist keeps
// only the near part: rare, and it hardly shows.)
static inline FogSpan clear_out(const Vec3& o, const Vec3& r, FogSpan s)
{
	for (const Room* R : g_clear_rooms) {
		if (s.b <= s.a) break;
		float lo = s.a, hi = s.b;
		for (int k = 0; k < 3 && lo < hi; k++) {
			const float d = k == 0 ? r.x : k == 1 ? r.y : r.z, p = k == 0 ? o.x : k == 1 ? o.y : o.z;
			const float a = k == 0 ? R->lo.x : k == 1 ? R->lo.y : R->lo.z, b = k == 0 ? R->hi.x : k == 1 ? R->hi.y : R->hi.z;
			if (std::fabs(d) < 1e-9f) { if (p < a || p > b) hi = lo; continue; }
			float t0 = (a - p) / d, t1 = (b - p) / d; if (t0 > t1) std::swap(t0, t1);
			lo = std::max(lo, t0); hi = std::min(hi, t1);
		}
		if (lo >= hi) continue;
		if (lo <= s.a) s.a = hi;		// starts in it
		else s.b = lo;					// goes into it
	}
	if (s.b < s.a) s.b = s.a;
	return s;
}
static inline FogWay fog_way(const Vec3& o, const Vec3& r, float T, bool starts_in, const ZRay_Object* hit, bool clear = true)		// clear: it may meet a room with clear air
{
	FogWay w;
	if (!g_ground.on) w = g_fog_sun ? FogWay{ { 0,0 }, { 0,T } } : FogWay{ { 0,T }, { 0,0 } };
	else {
		const bool ends_in = hit && hit->indoors;
		if (starts_in == ends_in) w = starts_in ? FogWay{ { 0,T }, { 0,0 } } : FogWay{ { 0,0 }, { 0,T } };
		else { const float t = std::min(std::max((g_ground.mouth_z - o.z) / r.z, 0.0f), T); w = starts_in ? FogWay{ { 0,t }, { t,T } } : FogWay{ { t,T }, { 0,t } }; }
	}
	if (clear && !g_clear_rooms.empty() && w.in.b > w.in.a) w.in = clear_out(o, r, w.in);
	return w;
}

// Where a ray is inside a cone with its tip at the lamp. q = from the lamp to the start of the ray.
static inline bool cone_span(const Vec3& q, const Vec3& r, const Vec3& axis, float cos2, float& lo, float& hi)
{
	const float rd = r.dot(axis), qd = q.dot(axis);
	const float a = rd * rd - cos2, b = rd * qd - cos2 * r.dot(q), c = qd * qd - cos2 * q.dot(q);
	const float disc = b * b - a * c;
	if (disc <= 0 || std::fabs(a) < 1e-9f) return false;
	const float sq = std::sqrt(disc);
	float t0 = (-b - sq) / a, t1 = (-b + sq) / a;
	if (a < 0) { std::swap(t0, t1); if (qd + rd * (t0 + t1) * 0.5f <= 0) return false; lo = std::max(lo, t0); hi = std::min(hi, t1); }
	else if (rd > 0) lo = std::max(lo, t1);
	else hi = std::min(hi, t0);
	return lo < hi;
}

// The stretches of a ray that lie in the shadow of a flat panel. `from_eye`: the ray starts at the camera.
#ifdef ZRAY_SIMD
ZRAY_FN static int fog_planes_simd(const FogLight& F, const Vec3& q, const Vec3& r, float T, bool from_eye, FogSpan* out, int room)
{
	int n = 0;
	const vf rx = vset(r.x), ry = vset(r.y), rz = vset(r.z), qx = vset(q.x), qy = vset(q.y), qz = vset(q.z), zero = vset(0.0f), tiny = vset(1e-12f), big = vset(1e30f), thin = vset(0.01f);
	for (int k = 0; k < F.n; k += ZRAY_SIMD) {
		vf lo = zero, hi = vset(T);
		for (int e = 0; e < 5; e++) {
			vf f0 = from_eye ? vld(F.eye[e].data() + k) : vdot(qx, qy, qz, F.x[e].data(), F.y[e].data(), F.z[e].data(), k);
			if (!from_eye && e == 0) f0 = vsub(f0, vld(F.near_.data() + k));
			vf f1 = vdot(rx, ry, rz, F.x[e].data(), F.y[e].data(), F.z[e].data(), k);
			vf t = vdiv(f0, vmax(vmax(f1, vsub(zero, f1)), tiny));
			vm in = vgt(f1, zero);
			lo = vmax(lo, vpick(in, vsub(zero, t), zero)); hi = vmin(hi, vpick(in, big, t));
			if (!vbits(vlt(vadd(lo, thin), hi))) break;
		}
		unsigned bits = vbits(vlt(vadd(lo, thin), hi));
		if (!bits) continue;
		float a[ZRAY_SIMD], b[ZRAY_SIMD]; vst(a, lo); vst(b, hi);
		for (; bits && n < room; bits &= bits - 1) { int l = std::countr_zero(bits); if (k + l < F.n) out[n++] = { a[l], b[l] }; }
	}
	return n;
}
#endif
static int fog_planes(const FogLight& F, const Vec3& q, const Vec3& r, float T, bool from_eye, FogSpan* out, int room)
{
	int n = 0;
	for (int k = 0; k < F.n && n < room; k++) {
		float lo = 0, hi = T;
		for (int e = 0; e < 5 && lo + 0.01f < hi; e++) {
			const Vec3 s = { F.x[e][k], F.y[e][k], F.z[e][k] };
			const float f0 = from_eye ? F.eye[e][k] : q.dot(s) - (e ? 0 : F.near_[k]), f1 = r.dot(s);
			const float t = f0 / std::max(std::fabs(f1), 1e-12f);
			if (f1 > 0) lo = std::max(lo, -t); else hi = std::min(hi, t);
		}
		if (lo + 0.01f < hi) out[n++] = { lo, hi };
	}
	return n;
}

// atan2 for y >= 0, to within 0.0001.
static inline float quick_angle(float y, float x)
{
	const float ax = std::fabs(x), m = std::min(ax, y) / std::max(std::max(ax, y), 1e-20f), s = m * m;
	float a = (((-0.0464964749f * s + 0.15931422f) * s - 0.327622764f) * s + 1) * m;
	if (y > ax) a = 1.57079633f - a;
	return x < 0 ? 3.14159265f - a : a;
}

static float sky_beams() { return 0.6f * (1 - std::exp(-g_haze_sigma * Beams::FAR_)); }		// how much sunlit mist the sky's colour already has in it
// The light from all the lamps caught along a ray, before the fog has dimmed it.
static Colour<float> fog_light(const std::vector<FogLight>& lights, const Vec3& o, const Vec3& r, float T, bool from_eye, const FogWay& way)
{
	T = std::min(T, FOG_FAR);
	const FogSpan inside = { std::min(way.in.a, T), std::min(way.in.b, T) }, outside = { std::min(way.out.a, T), std::min(way.out.b, T) };
	const float far_out = outside.b - outside.a;
	float R = 0, G = 0, B = 0, sunlit = 0;	// sunlit: how much of the ray the sun reaches
#ifdef ZRAY_FOG_REFERENCE
	// The slow way, to check the formulas against: many small steps, asking at each if the lamp can be seen.
	for (size_t li = 0; li < lights.size(); li++) {
		const Light& L = *g_lights_active[li]; const int STEPS = 1000;
		const FogSpan part = L.Type == 3 ? outside : inside;
		double sum = 0;
		for (int k = 0; k < STEPS; k++) {
			const float at = T * (k + 0.5f) / STEPS;
			if (at < part.a || at > part.b) continue;
			Vec3 q = o + r * at - L.s; float len = q.length(), F = 1;
			if (L.Type == 2) {
				F = q.dot((Vec3(L.direction) - L.s).unitary()) / len;
				const float edge = 1 - L.Cone, full = 1 - L.FuzFactor * L.Cone;
				F = F < edge ? 0 : F > full ? 1 : (F - edge) / (full - edge);
			}
			if (F <= 0) continue;
			bool hit = false;
			if (g_option_shadows) {
				for (const ShadowPlane& P : g_light_shadowers[li].planes) if (!(g_ground.on && P.obj->indoors == (L.Type == 3)) && (hit = shadow_plane_hit(P, q))) break;
				if (!hit) for (auto* b : g_light_shadowers[li].spheres) if ((hit = shadow_sphere_hit(b, L.s, q, len))) break;
			}
			if (!hit && L.Type == 3) sum += 1;
			else if (!hit) sum += F * g_fog_reach * g_fog_reach / (len * len + g_fog_reach * g_fog_reach);
		}
		const float k = static_cast<float>(sum * T / STEPS);
		if (L.Type == 3) { sunlit += k; continue; }
		R += L.colour.r * k; G += L.colour.g * k; B += L.colour.b * k;
	}
	if (sunlit > 0) sunlit *= 0.6f * (1 - std::exp(-g_haze_sigma * far_out)) / far_out;
	return { sunlit, B, G, R };
#endif
	for (size_t li = 0; li < lights.size(); li++) {
		const FogLight& F = lights[li]; const Light& L = *g_lights_active[li];
		const FogSpan part = L.Type == 3 ? outside : inside;
		if (part.b <= part.a) continue;
		const Vec3 q = o - L.s;
		// The light caught between a and b is an angle: the one that stretch covers, seen from H to the side.
		const float tp = -q.dot(r), H2 = std::max(q.dot(q) - tp * tp, 0.0f) + g_fog_reach * g_fog_reach, H = std::sqrt(H2);
		float faded = 1;
		if (L.reach > 0) {		// a glowing panel: by how near the ray comes to it
			const Vec3 d = q + r * std::min(std::max(tp, part.a), part.b);
			const float left = 1 - d.dot(d) / (L.reach * L.reach);
			if (left <= 0) continue;
			faded = left * left;
		}
		const bool sun = L.Type == 3;		// its light is as strong everywhere, so what's caught is just the length
		auto caught = [&](float a, float b) { return sun ? b - a : quick_angle(H * (b - a), H2 + (a - tp) * (b - tp)); };

		FogSpan cone[4] = { part }; int cones = 1;
		if (F.cones) {
			cones = 0;
			for (int k = 0; k < F.cones; k++) { float lo = part.a, hi = part.b; if (cone_span(q, r, F.axis, F.cone[k] * F.cone[k], lo, hi)) cone[cones++] = { lo, hi }; }
			if (!cones) continue;
		}
		FogSpan s[96];
		int n;
#ifdef ZRAY_SIMD
		if (g_use_simd) n = fog_planes_simd(F, q, r, T, from_eye, s, 90);
		else
#endif
		n = fog_planes(F, q, r, T, from_eye, s, 90);
		for (const auto& b : F.balls) {
			if (n >= 96) break;
			// Behind the ball is a cone that just touches it, from where it touches onwards, plus the ball itself.
			if (sun) {	// so far off that the cone is a tube
				const Vec3 axis = g_sun * -1, c = b.c - q;		// c = from the start of the ray to the ball
				const float ra = r.dot(axis), ca = c.dot(axis), A = 1 - ra * ra;
				const Vec3 u = r - axis * ra, w = c - axis * ca;
				const float m = u.dot(w), disc = m * m - A * (w.dot(w) - b.R2);
				if (disc <= 0 || A < 1e-9f) continue;
				const float sq = std::sqrt(disc); float lo = std::max((m - sq) / A, 0.0f), hi = std::min((m + sq) / A, T);
				if (ra > 0) lo = std::max(lo, ca / ra); else if (ra < 0) hi = std::min(hi, ca / ra);	// only behind its middle
				if (lo + 0.01f < hi) s[n++] = { lo, hi };
				continue;
			}
			const float D = std::sqrt(b.D2); const Vec3 axis = b.c * (1 / D);
			float lo = 0, hi = T, a = 1e30f, z = -1e30f;
			if (cone_span(q, r, axis, 1 - b.R2 / b.D2, lo, hi)) {
				const float f0 = q.dot(axis) - (D - b.R2 / D), f1 = r.dot(axis);
				if (f1 > 0) lo = std::max(lo, -f0 / f1); else if (f1 < 0) hi = std::min(hi, -f0 / f1); else if (f0 < 0) hi = lo;
				if (lo < hi) { a = lo; z = hi; }
			}
			const Vec3 qc = b.c - q; const float m = qc.dot(r), disc = m * m - qc.dot(qc) + b.R2;
			if (disc > 0) { const float sq = std::sqrt(disc), e = std::max(m - sq, 0.0f), x = std::min(m + sq, T); if (e < x) { a = std::min(a, e); z = std::max(z, x); } }
			if (a + 0.01f < z) s[n++] = { a, z };
		}
		// Join up shadows that overlap.
		for (int i = 1; i < n; i++) { FogSpan v = s[i]; int j = i; for (; j > 0 && s[j - 1].a > v.a; j--) s[j] = s[j - 1]; s[j] = v; }
		int m = 0;
		for (int i = 0; i < n; i++) { if (m && s[i].a <= s[m - 1].b) s[m - 1].b = std::max(s[m - 1].b, s[i].b); else s[m++] = s[i]; }

		float sum = 0;
		for (int c = 0; c < cones; c++) {
			sum += caught(cone[c].a, cone[c].b);
			for (int i = 0; i < m; i++) { float a = std::max(s[i].a, cone[c].a), b = std::min(s[i].b, cone[c].b); if (a < b) sum -= caught(a, b); }
		}
		if (sun) {
			if (g_beams.share > 0) {		// what's left between those shadows, less what the tree and the land keep off it
				if (T >= FOG_FAR) {			// the sky: only so far
					sum = std::min(part.b, Beams::FAR_) - part.a;
					for (int i = 0; i < m; i++) if (const float a = std::max(s[i].a, part.a), b = std::min(s[i].b, Beams::FAR_); a < b) sum -= b - a;
				}
				float at = part.a;
				for (int i = 0; i <= m && g_option_shadows; i++) {
					const float to = i < m ? std::min(s[i].a, part.b) : part.b;
					if (to > at) sum -= g_beams.shade(o, r, at, to);
					if (i < m) at = std::max(at, s[i].b);
				}
			}
			sunlit += std::max(sum, 0.0f); continue;
		}
		const float k = std::max(sum, 0.0f) / (F.cones ? F.cones : 1) * g_fog_reach * g_fog_reach / H * faded;
		R += L.colour.r * k; G += L.colour.g * k; B += L.colour.b * k;
	}
	if (g_beams.share > 0) {
		if (T >= FOG_FAR) sunlit = outside.a < Beams::FAR_ && far_out > 0 ? sunlit / (Beams::FAR_ - outside.a) * sky_beams() * g_beams.towards(r, g_sun) : 0;
		else if (sunlit > 0) sunlit *= 0.6f * (1 - std::exp(-g_haze_sigma * far_out)) / far_out * g_beams.towards(r, g_sun);
		return { sunlit, B, G, R };
	}
	if (sunlit > 0) sunlit *= 0.6f * (1 - std::exp(-g_haze_sigma * far_out)) / far_out;
	return { sunlit, B, G, R };
}

// Put that fog in front of what a ray hit, T away.
static inline void put_fog(const Colour<float>& caught, const Vec3& r, const FogWay& way, Colour<float>& pixel, Colour<float>& glow)
{
	const float R = caught.r, G = caught.g, B = caught.b;
	auto outdoors = [&]() {
		if (way.out.b >= 1e6f) {		// the sky's colour already has its own haze in it, so only what the beams change
			if (g_beams.share <= 0) return;
			const float d = caught.a - sky_beams();
			if (d < 0) { pixel.r *= 1 + d; pixel.g *= 1 + d; pixel.b *= 1 + d; glow.r *= 1 + d; glow.g *= 1 + d; glow.b *= 1 + d; return; }
			const Colour<float> h = sky_colour(Vec3{ r.x, 0, r.z }.unitary());
			glow.r += h.r * d; glow.g += h.g * d; glow.b += h.b * d;
			return;
		}
		const float T = std::min(way.out.b, FOG_FAR) - way.out.a;
		if (T <= 0) return;
		const float clear = std::exp(-g_haze_sigma * T);	// what gets through from the far end
		// things fade into the colour of the sky behind them, less where the sun can't get in
		const Colour<float> h = sky_colour(Vec3{ r.x, 0, r.z }.unitary());
		pixel.r *= clear; pixel.g *= clear; pixel.b *= clear;
		glow.r = glow.r * clear + h.r * (0.4f * (1 - clear) + caught.a);
		glow.g = glow.g * clear + h.g * (0.4f * (1 - clear) + caught.a);
		glow.b = glow.b * clear + h.b * (0.4f * (1 - clear) + caught.a);
	};
	if (way.out.a > 0) outdoors();		// the far part first
	if (float T = std::min(way.in.b, FOG_FAR) - way.in.a; T > 0 && !(g_sky_on && way.in.b >= 1e6f)) {
	const float clear = std::exp(-g_fog_sigma * T), fade = (1 - clear) / (g_fog_sigma * T);	// what gets through from the far end, and on average
	const float in = g_fog_light * g_fog_sigma * fade, all = g_option_ambient ? 0.25f * (1 - clear) : 0;		// `all`: the ambient light it catches
	pixel.r *= clear; pixel.g *= clear; pixel.b *= clear;
	glow.r = glow.r * clear + g_fog_colour.r * (R * in + all * (g_ambient_above.r + g_ambient_below.r));
	glow.g = glow.g * clear + g_fog_colour.g * (G * in + all * (g_ambient_above.g + g_ambient_below.g));
	glow.b = glow.b * clear + g_fog_colour.b * (B * in + all * (g_ambient_above.b + g_ambient_below.b));
	}
	if (way.out.a <= 0) outdoors();
}

static inline void add_fog(const Vec3& o, const Vec3& r, float T, bool from_eye, const ZRay_Object* hit, Colour<float>& pixel, Colour<float>& glow)
{
	const FogWay way = fog_way(o, r, T, from_eye ? g_eye_in : g_ground.inside(o), hit);
	put_fog(fog_light(g_fog_lights, o, r, T, from_eye, way), r, way, pixel, glow);
}

// Most shadows are nowhere near a given tile of the screen, and one look at its corners rules them out. The same
// goes for what a flat mirror shows in that tile, looking from the mirrored eye.
struct FogTile { unsigned tile = 0; std::vector<FogLight> lights; };
thread_local unsigned gtl_tile = 0;		// goes up by one per tile
thread_local Vec3 gtl_corner[4];		// rays through the tile's corners, and a pixel more
thread_local std::vector<FogTile> gtl_fog_views;	// [0] the eye, [k + 1] mirror view k

static void fog_start_tile(int x0, int y0, int size)
{
	const Camera& C = gtl_camera;
	gtl_tile++;
	for (int k = 0; k < 4; k++) gtl_corner[k] = ((C.screen.s - C.fp) + (C.screen.dA * static_cast<float>(k & 1 ? x0 + size + 1 : x0 - 1)) + (C.screen.dB * static_cast<float>(k & 2 ? y0 + size + 1 : y0 - 1))).unitary();
	if (gtl_fog_views.size() < g_mirror_views.size() + 1) gtl_fog_views.resize(g_mirror_views.size() + 1);
}

static const std::vector<FogLight>& fog_near(const PlaneView* mirror, float far_)
{
	FogTile& N = gtl_fog_views[mirror ? mirror - g_mirror_views.data() + 1 : 0];
	if (N.tile == gtl_tile) return N.lights;
	N.tile = gtl_tile;
	N.lights.resize(g_fog_lights.size());
	Vec3 corner[4];
	for (int k = 0; k < 4; k++) corner[k] = mirror ? gtl_corner[k] - mirror->mirror * (2 * gtl_corner[k].dot(mirror->mirror)) : gtl_corner[k];
	far_ = std::min(far_, FOG_FAR) * 1.01f;		// a little more: the rays between the corners
	for (size_t li = 0; li < g_fog_lights.size(); li++) {
		const FogLight& A = g_fog_lights[li]; FogLight& F = N.lights[li];
		const Vec3 q = mirror ? mirror->eye - g_lights_active[li]->s : Vec3{ 0,0,0 };
		F.balls = A.balls; F.cones = A.cones; F.axis = A.axis; for (int k = 0; k < 4; k++) F.cone[k] = A.cone[k];
		F.near_.resize(A.padded);
		for (int e = 0; e < 5; e++) for (auto* v : { &F.x[e], &F.y[e], &F.z[e], &F.eye[e] }) v->resize(A.padded);
		F.n = 0;
		if (const Light& L = *g_lights_active[li]; L.reach > 0) {	// a glowing panel too far off to one side: fog_light() will skip it
			const Vec3 to = L.s - (mirror ? mirror->eye : gtl_camera.fp), middle = corner[0] + corner[1] + corner[2] + corner[3];
			const int round[5] = { 0, 1, 3, 2, 0 };
			bool out = false;
			for (int k = 0; k < 4 && !out; k++) {
				Vec3 n = corner[round[k]].cross_product(corner[round[k + 1]]).unitary();
				if (n.dot(middle) < 0) n = n * -1;		// pointing into the tile
				out = to.dot(n) < -L.reach;
				if (!out && L.kept_in >= 0) {		// nor does the light leave this room: is all of it to one side?
					const Room& R = g_rooms[L.kept_in]; const Vec3 e = mirror ? mirror->eye : gtl_camera.fp;
					out = (n.x > 0 ? R.hi.x - e.x : R.lo.x - e.x) * n.x + (n.y > 0 ? R.hi.y - e.y : R.lo.y - e.y) * n.y + (n.z > 0 ? R.hi.z - e.z : R.lo.z - e.z) * n.z < 0;
				}
			}
			if (out) { F.balls.clear(); continue; }
		}
		for (int k = 0; k < A.n; k++) {
			bool out = false;
			for (int e = 0; e < 5 && !out; e++) {
				float best = 0;
				for (const Vec3& c : corner) best = std::max(best, c.x * A.x[e][k] + c.y * A.y[e][k] + c.z * A.z[e][k]);
				const float start = mirror ? q.x * A.x[e][k] + q.y * A.y[e][k] + q.z * A.z[e][k] - (e ? 0 : A.near_[k]) : A.eye[e][k];
				out = start + best * far_ <= 0;
			}
			if (out) continue;
			const int n = F.n++;
			F.near_[n] = A.near_[k];
			for (int e = 0; e < 5; e++) { F.x[e][n] = A.x[e][k]; F.y[e][n] = A.y[e][k]; F.z[e][n] = A.z[e][k]; F.eye[e][n] = A.eye[e][k]; }
		}
	}
	return N.lights;
}

// Fog for one tile, done after everything in it has been traced. Fog is smooth, so it's worked out for every
// second pixel and blended in between, except where the pixels show different things.
const float FOG_AGREE = 0.1f;		// the four may differ by this share and still be blended
static ZRay_Object NOTHING;				// for pixels that need no fog
thread_local bool tl_fog_loose = false;		// through a prism or a lens: things as far off as each other, to 1%, count as the same thing
template<class Exact> static void fill_fog(std::vector<FogPixel>& px, int W, int H, const Exact& exact)
{
	// Fog is smooth nearly everywhere, so work it out at every 8th pixel and then halve the gaps. A pixel in a gap gets
	// the blend of the four round it if they all see the same thing and nearly agree; otherwise it's worked out too.
	// The last gap, one pixel wide, is filled in without asking whether they agree.
	// Most blocks of 8 by 8 see one thing all over and agree at their corners. Those are blended in one go, which gives
	// the same as halving the gaps would, only quicker.
	const int FIRST = 8;
	auto on = [](int x, int size, int step) { return x % step == 0 || x == size - 1; };
	for (int y = 0; y < H; y++) if (on(y, H, FIRST)) for (int x = 0; x < W; x++) if (on(x, W, FIRST)) exact(x, y);
	auto spread = [](float q, float r, float s, float t) { const float hi = std::max(std::max(q, r), std::max(s, t)); return hi - std::min(std::min(q, r), std::min(s, t)) > FOG_AGREE * hi; };
	const bool loose = tl_fog_loose;
	auto other = [loose](const FogPixel& a, const FogPixel& b) { return a.hit != b.hit && !(loose && a.hit != &NOTHING && b.hit != &NOTHING && std::fabs(a.T - b.T) < 0.01f * a.T); };
	auto differ = [&](const FogPixel& a, const FogPixel& b, const FogPixel& c, const FogPixel& d) {
		return spread(a.caught.r, b.caught.r, c.caught.r, d.caught.r) || spread(a.caught.b, b.caught.b, c.caught.b, d.caught.b) || spread(a.caught.a, b.caught.a, c.caught.a, d.caught.a);
	};
	for (int Y0 = 0; Y0 < H - 1; Y0 += FIRST) for (int X0 = 0; X0 < W - 1; X0 += FIRST) {
		const int X1 = std::min(X0 + FIRST, W - 1), Y1 = std::min(Y0 + FIRST, H - 1);
		const FogPixel& A = px[Y0 * W + X0], & B = px[Y0 * W + X1], & C = px[Y1 * W + X0], & D = px[Y1 * W + X1];
		bool one = !differ(A, B, C, D);
		for (int y = Y0; y <= Y1 && one; y++) for (int x = X0; x <= X1; x++) if (other(A, px[y * W + x])) { one = false; break; }
		if (one) {
			if (A.hit == &NOTHING) continue;
			const float du = 1.0f / (X1 - X0), dv = 1.0f / (Y1 - Y0);
			for (int y = Y0; y <= Y1; y++) {
				const float v = (y - Y0) * dv;
				const Colour<float> left = { A.caught.a + (C.caught.a - A.caught.a) * v, A.caught.b + (C.caught.b - A.caught.b) * v, A.caught.g + (C.caught.g - A.caught.g) * v, A.caught.r + (C.caught.r - A.caught.r) * v };
				const Colour<float> right = { B.caught.a + (D.caught.a - B.caught.a) * v, B.caught.b + (D.caught.b - B.caught.b) * v, B.caught.g + (D.caught.g - B.caught.g) * v, B.caught.r + (D.caught.r - B.caught.r) * v };
				const bool yn = y == Y0 || y == Y1;
				for (int x = X0; x <= X1; x++) {
					if (yn && (x == X0 || x == X1)) continue;
					const float u = (x - X0) * du;
					px[y * W + x].caught = { left.a + (right.a - left.a) * u, left.b + (right.b - left.b) * u, left.g + (right.g - left.g) * u, left.r + (right.r - left.r) * u };
				}
			}
			continue;
		}
		for (int step = FIRST; step > 1; step /= 2) {
			for (int y = Y0; y <= Y1; y++) {
				if (!on(y, H, step / 2)) continue;
				const bool yn = on(y, H, step);
				const int y0 = yn ? y : y - y % step, y1 = yn ? y : std::min(y0 + step, H - 1);
				for (int x = X0; x <= X1; x++) {
					const bool xn = on(x, W, step);
					if ((xn && yn) || !on(x, W, step / 2)) continue;
					const int x0 = xn ? x : x - x % step, x1 = xn ? x : std::min(x0 + step, W - 1);
					FogPixel& p = px[y * W + x];
					if (p.hit == &NOTHING) continue;
					const FogPixel& a = px[y0 * W + x0], & b = px[y0 * W + x1], & c = px[y1 * W + x0], & d = px[y1 * W + x1];
					if (other(p, a) || other(p, b) || other(p, c) || other(p, d)) { exact(x, y); continue; }
					if (step > 2 && differ(a, b, c, d)) { exact(x, y); continue; }
					const float u = x1 > x0 ? static_cast<float>(x - x0) / (x1 - x0) : 0, v = y1 > y0 ? static_cast<float>(y - y0) / (y1 - y0) : 0;
					auto mix = [&](float q, float r, float s, float t) { const float up = q + (r - q) * u, down = s + (t - s) * u; return up + (down - up) * v; };
					p.caught = { mix(a.caught.a, b.caught.a, c.caught.a, d.caught.a), mix(a.caught.b, b.caught.b, c.caught.b, d.caught.b), mix(a.caught.g, b.caught.g, c.caught.g, d.caught.g), mix(a.caught.r, b.caught.r, c.caught.r, d.caught.r) };
				}
			}
		}
	}
}
// put_fog() for a whole tile. Most pixels see only mist, none of the haze outside, and those have a short way of their own.
static inline void fog_on(FogPixel& p, const FogWay& w)
{
	const float sigma = g_fog_sigma, lit = g_fog_light * g_fog_sigma, all = g_option_ambient ? 0.25f : 0;
	const Colour<float> F = g_fog_colour, A = { 0, g_ambient_above.b + g_ambient_below.b, g_ambient_above.g + g_ambient_below.g, g_ambient_above.r + g_ambient_below.r };
	if (w.out.b > w.out.a || (g_sky_on && w.in.b >= 1e6f)) { put_fog(p.caught, p.r, w, p.pixel, p.glow); return; }
	const float T = std::min(w.in.b, FOG_FAR) - w.in.a;
	if (T <= 0) return;
	const float clear = std::exp(-sigma * T), in = lit * (1 - clear) / (sigma * T), amb = all * (1 - clear);
	p.pixel.r *= clear; p.pixel.g *= clear; p.pixel.b *= clear;
	p.glow.r = p.glow.r * clear + F.r * (p.caught.r * in + amb * A.r);
	p.glow.g = p.glow.g * clear + F.g * (p.caught.g * in + amb * A.g);
	p.glow.b = p.glow.b * clear + F.b * (p.caught.b * in + amb * A.b);
}
template<class Way> static void apply_fog(std::vector<FogPixel>& px, const Way& way_of)
{
	static thread_local std::vector<FogWay> ways;
	ways.resize(px.size());
	for (size_t i = 0; i < px.size(); i++) ways[i] = way_of(px[i]);
	const float sigma = g_fog_sigma, lit = g_fog_light * g_fog_sigma, all = g_option_ambient ? 0.25f : 0;
	const Colour<float> F = g_fog_colour, A = { 0, g_ambient_above.b + g_ambient_below.b, g_ambient_above.g + g_ambient_below.g, g_ambient_above.r + g_ambient_below.r };
	for (size_t i = 0; i < px.size(); i++) {
		FogPixel& p = px[i]; const FogWay& w = ways[i];
		if (p.hit == &NOTHING) continue;
		if (w.out.b > w.out.a || (g_sky_on && w.in.b >= 1e6f)) { put_fog(p.caught, p.r, w, p.pixel, p.glow); continue; }
		const float T = std::min(w.in.b, FOG_FAR) - w.in.a;
		if (T <= 0) continue;
		const float clear = std::exp(-sigma * T), in = lit * (1 - clear) / (sigma * T), amb = all * (1 - clear);
		p.pixel.r *= clear; p.pixel.g *= clear; p.pixel.b *= clear;
		p.glow.r = p.glow.r * clear + F.r * (p.caught.r * in + amb * A.r);
		p.glow.g = p.glow.g * clear + F.g * (p.caught.g * in + amb * A.g);
		p.glow.b = p.glow.b * clear + F.b * (p.caught.b * in + amb * A.b);
	}
}

// The rough reflections of a tile that's otherwise done: the mist in front of them dims them as it does the rest.
static void rough_finish(int t, float exposure, const std::vector<FogPixel>& px)
{
	if (!gtl_rough->any) return;
	rg_tile[t] = 1;
	rough_keep(t, exposure, [&](int k) {
		if (g_fog_sigma <= 0) return 1.0f;
		const FogPixel& p = px[k]; const FogWay w = fog_way(gtl_camera.fp, p.r, p.T, g_eye_in, p.hit);
		const float out = std::max(std::min(w.out.b, FOG_FAR) - w.out.a, 0.0f), in = std::max(std::min(w.in.b, FOG_FAR) - w.in.a, 0.0f);
		return std::exp(-(g_haze_sigma * out + g_fog_sigma * in));
	});
}
static void fog_tile(std::vector<FogPixel>& px, int W, int H)
{
	float far_ = 0;
	for (const auto& p : px) far_ = std::max(far_, p.T);
	const std::vector<FogLight>& near_here = fog_near(nullptr, far_);
	const Vec3& o = gtl_camera.fp;
	auto exact = [&](int x, int y) { FogPixel& p = px[y * W + x]; p.caught = fog_light(near_here, o, p.r, p.T, true, fog_way(o, p.r, p.T, g_eye_in, p.hit)); };
#ifdef ZRAY_FOG_REFERENCE
	for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) exact(x, y);
	for (auto& p : px) put_fog(p.caught, p.r, fog_way(o, p.r, p.T, g_eye_in, p.hit), p.pixel, p.glow);
	return;
#endif
	fill_fog(px, W, H, exact);
	apply_fog(px, [&](const FogPixel& p) { return fog_way(o, p.r, p.T, g_eye_in, p.hit); });
}
// The same for what's seen in a mirror (see mirror_layer). `at` says where on the mirror each pixel is.
// Two things every ray through the mist asks, and often one answer does for a whole layer of them: are they all inside the hill
// (they start in one room), and can none of them meet a room with clear air?
struct LayerAir { bool in, clear; };
static bool all_in_one_room(const Vec3& lo, const Vec3& hi) { return g_ground.on && lo.z > g_ground.mouth_z && g_ground.one_room(lo, hi); }
static LayerAir layer_air(const std::vector<FogPixel>& px, const std::vector<EyeHit>& at)
{
	Vec3 lo = { 1e30f,1e30f,1e30f }, hi = { -1e30f,-1e30f,-1e30f }, l2 = lo, h2 = hi;
	auto grow = [](Vec3& a, Vec3& b, const Vec3& c) { a = { std::min(a.x, c.x), std::min(a.y, c.y), std::min(a.z, c.z) }; b = { std::max(b.x, c.x), std::max(b.y, c.y), std::max(b.z, c.z) }; };
	for (size_t k = 0; k < px.size(); k++) if (px[k].hit != &NOTHING) { grow(lo, hi, at[k].p); grow(l2, h2, at[k].p + px[k].r * px[k].T); }
	LayerAir a = { lo.x <= hi.x && all_in_one_room(lo, hi), false };
	grow(l2, h2, lo); grow(l2, h2, hi);
	for (const Room* R : g_clear_rooms) if (R->lo.x <= h2.x + 1 && R->hi.x >= l2.x - 1 && R->lo.y <= h2.y + 1 && R->hi.y >= l2.y - 1 && R->lo.z <= h2.z + 1 && R->hi.z >= l2.z - 1) a.clear = true;
	return a;
}
static void fog_layer(std::vector<FogPixel>& px, const std::vector<EyeHit>& at, int W, const PlaneView* view)
{
	const LayerAir air = layer_air(px, at);
	const std::vector<FogLight>& near_here = view ? fog_near(view, FOG_FAR) : g_fog_lights;
	auto way = [&](int k) { return fog_way(at[k].p, px[k].r, px[k].T, air.in || g_ground.inside(at[k].p), px[k].hit, air.clear); };
	fill_fog(px, W, static_cast<int>(px.size()) / W, [&](int x, int y) {
		const int k = y * W + x; FogPixel& p = px[k];
		if (p.hit != &NOTHING) p.caught = fog_light(near_here, at[k].p, p.r, p.T, false, way(k));
	});
	apply_fog(px, [&](const FogPixel& p) { const int k = static_cast<int>(&p - px.data()); return p.hit == &NOTHING ? FogWay{} : way(k); });
}

static const ReflNode& reflection_node(ReflGrid& G, int i, int j, const ZRay_Object* M, const PlaneView& V, int depth, float weight)
{
	ReflNode& N = G.node[j][i];
	if (N.tile == G.tile && N.mirror == M) return N;
	N.tile = G.tile; N.mirror = M; N.ok = false;
	// The ray through that pixel, carried on to the mirror's plane. It doesn't matter if something else is in
	// front there, or if it's just past the mirror's edge: this is only what the mirror would show.
	const Camera& C = gtl_camera;
	Vec3 r = ((C.screen.s - C.fp) + (C.screen.dA * (G.x0 + 2 * i)) + (C.screen.dB * (G.y0 + 2 * j))).unitary();
	float D = r.dot(M->nu);
	if (D < 1e-4f) return N;		// misses the plane
	float R = (M->s - C.fp).dot(M->nu) / D;
	N.seen = { 0,0,0,0 }; N.shine = { 0,0,0,0 };
	N.hit = trace_reflection(C.fp + r * R, r - M->nu * (2 * D), &V, R, depth, weight, N.seen, N.shine);
	N.ok = true;
	return N;
}

static bool blend_reflection(const PixelPos& P, const ZRay_Object* M, const PlaneView& V, int depth, float weight, Colour<float>& seen, Colour<float>& shine)
{
	const int i = P.x / 2, j = P.y / 2, di = P.x & 1, dj = P.y & 1;
	const ReflNode* n[4]; int count = 0;
	for (int b = 0; b <= dj; b++) for (int a = 0; a <= di; a++) {
		n[count] = &reflection_node(*P.grid, i + a, j + b, M, V, depth, weight);
		if (!n[count]->ok || n[count]->hit != n[0]->hit) return false;
		count++;
	}
	const float k = 1.0f / count;
	for (int c = 0; c < count; c++) {
		seen.r += n[c]->seen.r * k; seen.g += n[c]->seen.g * k; seen.b += n[c]->seen.b * k;
		shine.r += n[c]->shine.r * k; shine.g += n[c]->shine.g * k; shine.b += n[c]->shine.b * k;
	}
	seen.a = n[0]->seen.a;
	return true;
}

float g_reflect_cutoff = 0.05f;	// a reflection making up less than this share of a pixel is not traced

// The light falling on a point: what shade() works out first.
// kept: what the neon tubes keep off the wall with their shadows. They're lit by it themselves.
uint32_t g_fin_frame = 0;		// goes up by one a frame
// Something rough seen in a mirror can't be blurred on the screen. There it shows a small picture of what's all round it instead:
// 16 x 16 directions, looked at from its middle, made afresh in every frame in which a mirror shows it.
struct RoughRound { std::atomic<uint32_t> made{ 0 }; float c[256][3]; };		// made: twice the frame it was made in; one less while somebody's at it
std::vector<std::unique_ptr<RoughRound>> g_rough_round;		// per object; only the rough ones have one
static Vec3 round_way(int k)		// all the directions there are, folded into a square
{
	float x = (k % 16 + 0.5f) / 8 - 1, y = (k / 16 + 0.5f) / 8 - 1; const float z = 1 - std::fabs(x) - std::fabs(y);
	if (z < 0) { const float a = (1 - std::fabs(y)) * (x < 0 ? -1.0f : 1.0f), b = (1 - std::fabs(x)) * (y < 0 ? -1.0f : 1.0f); x = a; y = b; }
	return Vec3{ x, y, z }.unitary();
}
static Colour<float> rough_round(const ZRay_Object* o, const Vec3& way)
{
	RoughRound& E = *g_rough_round[obj_id(o)]; const uint32_t ready = 2 * static_cast<uint32_t>(g_fin_frame); uint32_t was = E.made.load(std::memory_order_acquire);
	if (was != ready) {
		if (was != ready - 1 && E.made.compare_exchange_strong(was, ready - 1)) {
			float raw[256][3];
			for (int k = 0; k < 256; k++) {
				Vec3 d = round_way(k), from = o->s;
				if (o->pType == 1) { const float in = d.dot(o->nu); if (in > 0) d = d - o->nu * (2 * in); from = o->s + o->dA * 0.5f + o->dB * 0.5f - o->nu * 0.05f; }		// a flat thing only shows what's in front of it
				else from = o->s + d * (std::sqrt(o->radius_squared) + 0.05f);
				Colour<float> a = { 0,0,0,0 }, b = { 0,0,0,0 }; trace_reflection(from, d, nullptr, 0, 0, 1, a, b);
				raw[k][0] = a.r + b.r; raw[k][1] = a.g + b.g; raw[k][2] = a.b + b.b;
			}
			for (int k = 0; k < 256; k++) for (int c = 0; c < 3; c++) {
				float sum = 0, all = 0;
				for (int y = -1; y <= 1; y++) for (int x = -1; x <= 1; x++) { const int u = k % 16 + x, v = k / 16 + y; if (u < 0 || v < 0 || u > 15 || v > 15) continue; const float w = (x ? 1.0f : 2.0f) * (y ? 1.0f : 2.0f); sum += raw[v * 16 + u][c] * w; all += w; }
				E.c[k][c] = sum / all;
			}
			E.made.store(ready, std::memory_order_release);
		}
		else while (E.made.load(std::memory_order_acquire) != ready) std::this_thread::yield();
	}
	const float one = 1 / (std::fabs(way.x) + std::fabs(way.y) + std::fabs(way.z)); float x = way.x * one, y = way.y * one;
	if (way.z < 0) { const float a = (1 - std::fabs(y)) * (x < 0 ? -1.0f : 1.0f), b = (1 - std::fabs(x)) * (y < 0 ? -1.0f : 1.0f); x = a; y = b; }
	x = std::min(std::max((x + 1) * 8 - 0.5f, 0.0f), 14.999f); y = std::min(std::max((y + 1) * 8 - 0.5f, 0.0f), 14.999f);
	const int i = static_cast<int>(x), j = static_cast<int>(y); const float fx = x - i, fy = y - j; float r[3];
	for (int c = 0; c < 3; c++) r[c] = (E.c[j * 16 + i][c] * (1 - fx) + E.c[j * 16 + i + 1][c] * fx) * (1 - fy) + (E.c[j * 16 + i + 16][c] * (1 - fx) + E.c[j * 16 + i + 17][c] * fx) * fy;
	return { 0, r[2], r[1], r[0] };
}
struct Lit { Colour<float> light = { 0,0,0,0 }, glow = { 0,0,0,0 }, focused = { 0,0,0,0 }, kept = { 0,0,0,0 }; const Colour<BYTE>* texel = nullptr; const FogPixel* mirrored = nullptr, * through = nullptr; bool done = false; };	// done: the light has been worked out

// `dist` is how far the light has travelled from here to the eye, `depth` how many more bounces are
// allowed, `weight` how much of the final pixel this point makes up. `px` is the screen pixel if
// the ray came straight from the eye, or null.
// The neon sign on a wall: its light on the stone, and then the tubes in front (see neon.h). `own` is the stone's colour
// here and `light` the light that falls on it; `was` is what the pixel held before the wall was added.
static void draw_sign(const NeonSign& S, const ZRay_Object& wall, const Vec3& r, float u, float v, float dist, bool shining, const Colour<float>& own, const Colour<float>& light,
	const Colour<float>& was, const Colour<float>& was_glow, Colour<float>& pixel, Colour<float>& glow)
{
	float halo[3];
	if (shining && S.light_at(u, v, halo)) { glow.r += halo[0] * own.r; glow.g += halo[1] * own.g; glow.b += halo[2] * own.b; }

	const Vec3 back = { -r.dot(wall.dAu), -r.dot(wall.dBu), r.dot(wall.nu) };	// the way the ray came, as the wall sees it
	NeonSign::Hit h;
	if (!S.tube_at(u, v, back, dist / std::fabs(static_cast<float>(gro_eye)), h)) return;
	const float wall_share = 1 - h.cover;		// the tube hides the rest of the wall
	pixel.r = was.r + (pixel.r - was.r) * wall_share; pixel.g = was.g + (pixel.g - was.g) * wall_share; pixel.b = was.b + (pixel.b - was.b) * wall_share;
	glow.r = was_glow.r + (glow.r - was_glow.r) * wall_share; glow.g = was_glow.g + (glow.g - was_glow.g) * wall_share; glow.b = was_glow.b + (glow.b - was_glow.b) * wall_share;

	const bool glass = h.colour != NeonSign::POST;
	const float up = std::max(h.n.dot({ -0.3f, -0.6f, 0.74f }), 0.0f);
	// The shape shows by daylight: milky glass, or a black post, with a small highlight.
	const float body = (glass ? 0.7f : 0.06f) * (0.35f + 0.65f * up) * h.cover, shine = 0.35f * ipow(up, 40) * h.cover;
	if (!(glass && shining)) {
		pixel.r += light.r * body; pixel.g += light.g * body; pixel.b += light.b * body;
		glow.r += light.r * shine; glow.g += light.g * shine; glow.b += light.b * shine;
		return;
	}
	// Lit: nearly white along the middle, where you look through the most gas, and its own deep colour at the rim. Divided by
	// the exposure, so it looks the same in a dark corridor, where everything else is turned up.
	const float* c = NeonSign::colour(h.colour);
	const float f2 = h.facing * h.facing, k = h.cover / std::max(gatm_exposure.load(std::memory_order_relaxed), 0.1f), rim = 0.5f + 0.5f * h.facing, white = 0.9f * f2 * f2;
	glow.r += k * (c[0] * rim + white); glow.g += k * (c[1] * rim + white); glow.b += k * (c[2] * rim + white);
}

// How much of a glowing panel's light goes towards a point d away from it: most straight ahead, none behind, and fading
// to exactly nothing at its reach, so everything further off can be skipped.
static inline float panel_light(const Light& L, const Vec3& d, float len)
{
	const float left = 1 - len * len / (L.reach * L.reach), ahead = L.panel ? L.faces.dot(d) / len : 1;
	return left > 0 && ahead > 0 ? left * left * ahead : 0;
}

// ---- Bounced light --------------------------------------------------------------------------------
// Light that lands on a red wall leaves it red, and lights what's opposite. The ambient light above is a guess at all
// that, the same everywhere. This works it out, once, at the start, for everything indoors that doesn't move: a coarse
// grid over every wall, where each point looks round the room in many directions and adds up the light coming back.
//
// Light simply adds up, so it's kept for each lamp on its own. Switching a lamp only means adding the grids again. The
// ball and the box are lit by what reaches their middles from six sides, and what they block is still done live.
//
// A block you've pushed somewhere else: see bounce_refresh_work().
//
// The balls you can push stand in as small boxes, so they block it and throw their colour too (see bake_bounce()).
// What it leaves out: the spinning box and the bouncing ball don't throw colour on the walls, and daylight at the tunnel mouth has its own rule.
bool g_option_bounce = true;
float g_bounce = 0;					// strength, from world.json. 0 = this world doesn't have it
float g_bounce_ambient = 1;			// how much of the plain ambient light is left when it's on
const float BOUNCE_CELL = 20;		// world units per grid cell
const int BOUNCE_RAYS = 192, BOUNCES = 4;
struct BounceGrid { int W = 0, H = 0; size_t first = 0; };
std::vector<BounceGrid> g_bounce_grid;			// per object; W = 0 for none
std::vector<std::vector<Rgb4>> g_bounce_by_lamp;	// [lamp][cell], in white light: the lamp's colour goes in when they're added up
std::vector<Rgb4> g_bounce_sum;					// all the lamps that are on
size_t g_bounce_mover[2] = { 0, 0 };			// where the six sides of the ball's light start, and the box's
std::vector<Light*> g_bounce_lamps;				// what g_bounce_sum was added up for
bool g_bounce_on = false;						// this frame

// How much of a lamp shines on a spot, if nothing's in the way. The same sums as in shade().
static float lamp_on(const Light& L, const Vec3& p, const Vec3& nu)
{
	const Vec3 d = p - L.s;
	const float len = std::max(d.length(), 1e-3f), facing = nu.dot(d) / len;
	if (facing <= 0) return 0;
	float F = L.reach > 0 ? panel_light(L, d, len) : 1;
	if (L.Type == 2) {
		const Vec3 ld = L.s - L.direction;
		const float c = -ld.dot(d) / len / ld.length(), full = 1 - L.FuzFactor * L.Cone, edge = 1 - L.Cone;
		F *= c < edge ? 0 : c <= full ? (c - edge) / (full - edge) : 1;
	}
	return F * facing;
}

// The walls the light bounces between, as they stood when they were noted down: a refresh (below) works from its own
// copy, on other threads, while the real ones may be moving.
// A ball you can push stands in as a box of six (see bake_bounce): `off` is where a side starts from the ball's middle.
struct BounceWall { Vec3 s, dA, dB, dAu, dBu, nu; float dA_len, dB_len; float albedo[3]; bool mirror; int id, room; BounceGrid G; Vec3 off = { 0,0,0 }; bool away = false; float cut = 0; Vec3 along = { 0,0,0 }, across = { 0,0,0 }; };	// dAu and dBu here are the object's gA and gB; along and across are square to each other. away: a ball outside the rooms that are redone, left out
extern uint32_t g_bounce_rooms;
static inline bool bounce_listed(int room) { return room >= 0 && (g_bounce_rooms & (1u << room)); }
std::vector<int> g_bounce_ball;				// per object: for a ball that stands in as a box, its six sides' first cell (2 x 2 each); else -1
struct BounceLamp { Light L; size_t at; };		// `at`: where it is in g_lights
std::vector<BounceWall> g_bounce_walls;
std::vector<BounceLamp> g_bounce_from;		// the lamps, where they were at the start (the first one goes with the camera)
std::vector<std::vector<float>> g_bounce_direct;	// [lamp][cell]: how much of the lamp lands on it, nothing bounced

// The nearest wall from p along d, not counting the backs of things. `among`: only these walls, if given, in that
// order. `any`: the first one found will do.
static int bounce_nearest(const std::vector<BounceWall>& walls, const Vec3& p, const Vec3& d, int self, float most, float& t, float& u, float& v, const std::vector<int>* among = nullptr, bool any = false)
{
	int hit = -1; t = most;
	const size_t n = among ? among->size() : walls.size();
	for (size_t q = 0; q < n; q++) {
		const int k = among ? (*among)[q] : static_cast<int>(q);
		const BounceWall& w = walls[k];
		const float D = d.dot(w.nu);
		if (D <= 0 || k == self || w.away) continue;
		const float s = (w.s - p).dot(w.nu) / D;
		if (s <= 0.01f || s >= t) continue;
		const Vec3 r = p + d * s - w.s;
		const float a = r.dot(w.dAu), b = r.dot(w.dBu);
		if (a < 0 || b < 0 || a > w.dA_len || b > w.dB_len) continue;
		if (w.cut > 0 && a / w.dA_len + w.cut * b / w.dB_len > 1) continue;
		hit = k; t = s; u = a / w.dA_len; v = b / w.dB_len;
		if (any) break;
	}
	return hit;
}

// Which cell each of BOUNCE_RAYS rays from p lands on (-1 = none), over the half-sphere round `out`. The directions are
// crowded towards straight out, as light from there counts for more. `among` must hold every wall that can be hit from p.
static void bounce_look(const std::vector<BounceWall>& walls, int32_t* sees, const Vec3& p, const Vec3& a, const Vec3& b, const Vec3& out, int self, const std::vector<int>* among = nullptr)
{
	struct Dir { float a, b, n; };
	static const std::vector<Dir> dirs = [] {
		std::vector<Dir> all(BOUNCE_RAYS);
		for (int k = 0; k < BOUNCE_RAYS; k++) {
			const float q = std::sqrt((k + 0.5f) / BOUNCE_RAYS), th = k * 2.399963f;
			all[k] = { q * std::cos(th), q * std::sin(th), std::sqrt(1 - q * q) };
		}
		return all;
	}();
	// All the rays start here, so most walls can be ruled out once for all of them: the ones that face away, and the ones
	// wholly behind `out`.
	static thread_local std::vector<int> ahead; ahead.clear();
	const size_t n = among ? among->size() : walls.size();
	for (size_t q = 0; q < n; q++) {
		const int k = among ? (*among)[q] : static_cast<int>(q);
		const BounceWall& w = walls[k];
		const Vec3 r = w.s - p;
		if (k == self || w.away || r.dot(w.nu) <= 0) continue;
		const float at = r.dot(out), da = w.dA.dot(out), db = w.dB.dot(out);
		if (at + std::max(da, 0.0f) + std::max(db, 0.0f) >= -0.01f) ahead.push_back(k);
	}
	for (int k = 0; k < BOUNCE_RAYS; k++) {
		sees[k] = -1;
		Vec3 d = a * dirs[k].a + b * dirs[k].b + out * dirs[k].n, from = p; float t, u = 0, v = 0;
		int h = bounce_nearest(walls, from, d, self, 1e30f, t, u, v, &ahead);
		if (h >= 0 && walls[h].mirror) {		// a mirror: what does it show?
			const int m = h;
			from = from + d * t; d = d - walls[m].nu * (2 * d.dot(walls[m].nu));
			h = bounce_nearest(walls, from, d, m, 1e30f, t, u, v);
		}
		if (h < 0) continue;
		const BounceGrid& G = walls[h].G;
		sees[k] = static_cast<int32_t>(G.first + static_cast<size_t>(std::min(static_cast<int>(v * G.H), G.H - 1)) * G.W + std::min(static_cast<int>(u * G.W), G.W - 1));
	}
}

static void bounce_look(const std::vector<BounceWall>& walls, int32_t* sees, int wall, int i, int j, const std::vector<int>* among = nullptr)
{
	const BounceWall& w = walls[wall];
	const float v = (j + 0.5f) / w.G.H, u = keep_in_cut((i + 0.5f) / w.G.W, v, w.cut, w.dA_len);
	bounce_look(walls, sees, w.s + w.dA * u + w.dB * v, w.along, w.across, -w.nu, wall, among);
}

// How much of a lamp lands on a cell: the average of four spots. `between`: every wall that could be in the way, if given.
static float bounce_lit(const std::vector<BounceWall>& walls, const Light& L, int wall, int i, int j, const std::vector<int>* between = nullptr)
{
	const BounceWall& w = walls[wall];
	float lit = 0;
	for (int k = 0; k < 4; k++) {
		const float pv = (j + 0.25f + 0.5f * (k >> 1)) / w.G.H, pu = keep_in_cut((i + 0.25f + 0.5f * (k & 1)) / w.G.W, pv, w.cut, w.dA_len);
		const Vec3 p = w.s + w.dA * pu + w.dB * pv;
		const float F = lamp_on(L, p, w.nu);
		float t, u, v;
		if (F > 0 && bounce_nearest(walls, L.s, p - L.s, wall, 0.999f, t, u, v, between, true) < 0) lit += 0.25f * F;
	}
	return lit;
}

// The light a cell gets from the cells it sees.
static inline Rgb4 bounce_gather(const int32_t* sees, const std::vector<Rgb4>& leaves)
{
	Rgb4 sum;
	for (int k = 0; k < BOUNCE_RAYS; k++) if (sees[k] >= 0) for (int q = 0; q < 4; q++) sum.c[q] += leaves[sees[k]].c[q];
	for (float& q : sum.c) q /= BOUNCE_RAYS;
	return sum;
}

static void bounce_stop();
static void bounce_note_blocks();
static void bake_bounce()
{
	bounce_stop();
	g_bounce_grid.assign(g_objects.size(), BounceGrid()); g_bounce_by_lamp.clear(); g_bounce_sum.clear(); g_bounce_lamps.clear();
	g_bounce_walls.clear(); g_bounce_direct.clear();
	g_bounce_ball.assign(g_objects.size(), -1);
	if (g_bounce <= 0) return;
	const auto t0 = std::chrono::steady_clock::now();

	std::vector<BounceWall>& walls = g_bounce_walls;
	struct Job { int wall, row; };
	std::vector<Job> jobs;
	size_t cells = 0;
	auto picture = [](const ZRay_Object& o, float* albedo) {		// the picture's average colour
		if (o.SurfaceTexture < 0 || o.SurfaceTexture >= static_cast<int32_t>(g_textures_cnt)) return;
		const Texture& T = *g_textures[o.SurfaceTexture];
		double sum[3] = { 0,0,0 }; size_t n = 0;
		for (size_t k = 0; k < static_cast<size_t>(T.bmWidth) * T.bmHeight; k += 97, n++) { const Colour<BYTE>& c = T.pixels()[k]; sum[0] += c.r; sum[1] += c.g; sum[2] += c.b; }
		for (int c = 0; c < 3; c++) albedo[c] *= static_cast<float>(sum[c] / (255.0 * std::max<size_t>(n, 1)));
	};
	auto add = [&](BounceWall& w, int W, int H) {
		BounceGrid& G = w.G;
		G.W = W; G.H = H; G.first = cells; cells += static_cast<size_t>(W) * H;
		for (int j = 0; j < H; j++) jobs.push_back({ static_cast<int>(walls.size()), j });
		walls.push_back(w);
	};
	for (auto& o : g_objects) {
		if (o.pType != 1 || !o.casts_shadows || !o.shades || is_dynamic_object(&o) || (g_ground.on && !o.indoors) || o.dA_len > BIG_PLANE || o.dB_len > BIG_PLANE) continue;
		BounceWall w = { o.s, o.dA, o.dB, o.gA, o.gB, o.nu, o.dA_len, o.dB_len, { o.colour.r, o.colour.g, o.colour.b }, o.material.reflect >= 0.5f, obj_id(&o), o.room, BounceGrid() };
		w.cut = o.cut; w.along = o.dAu; w.across = o.square_to_dA();
		picture(o, w.albedo);
		for (float& a : w.albedo) a = std::min(a * (1 - o.material.reflect) + 0.5f * o.material.reflect, 0.9f);
		add(w, std::max(2, static_cast<int>(std::ceil(o.dA_len / BOUNCE_CELL))), std::max(2, static_cast<int>(std::ceil(o.dB_len / BOUNCE_CELL))));
		g_bounce_grid[w.id] = walls.back().G;
	}
	// The balls you can push: each stands in as a box of six sides, 1.6 times its radius across (about as much in the
	// way as the ball), 2 x 2 cells a side. They're in the way of the light, they throw their colour, and the ball is
	// lit by what lands on them. A shiny ball counts as a dull one of its colour: what it shows is mostly the room.
	for (const physics::Body& B : g_phys.bodies) {
		if (!B.ball || B.fixed || B.parts.empty()) continue;
		const ZRay_Object& o = g_objects[B.parts[0]];
		if (o.pType != 2 || !o.casts_shadows || o.material.glass > 0 || (g_ground.on && !o.indoors)) continue;
		const float h = 0.8f * std::sqrt(o.radius_squared);
		float albedo[3] = { o.colour.r, o.colour.g, o.colour.b };
		picture(o, albedo);
		for (float& a : albedo) a = std::min(a * (1 - 0.2f * o.material.reflect), 0.9f);
		g_bounce_ball[obj_id(&o)] = static_cast<int>(cells);
		const Vec3 axis[3] = { { 1,0,0 }, { 0,1,0 }, { 0,0,1 } };
		for (int f = 0; f < 6; f++) {		// +x, -x, +y, -y, +z, -z: the way out of each
			const Vec3 n = axis[f / 2] * (f & 1 ? -1.0f : 1.0f), a = axis[(f / 2 + 1) % 3], b = axis[(f / 2 + 2) % 3];
			const Vec3 off = n * h - a * h - b * h;
			BounceWall w = { o.s + off, a * (2 * h), b * (2 * h), a, b, n * -1.0f, 2 * h, 2 * h, { albedo[0], albedo[1], albedo[2] }, false, obj_id(&o), o.room, BounceGrid(), off, !bounce_listed(o.room), 0, a, b };
			add(w, 2, 2);
		}
	}
	const size_t on_walls = cells;
	for (int m = 0; m < 2; m++) { g_bounce_mover[m] = cells; cells += 6; }
	for (auto& o : g_objects) if (o.smooth >= 0 && (o.indoors || !g_ground.on)) { auto& m = g_smooth[o.smooth]; m->bounce = cells; m->bounced = true; cells += m->bounce_cells(); }		// lit by it, but not in its way
	for (Tube& t : g_tubes) { t.bounce = cells; t.bounced = true; cells += t.spots(); }					// and so are these

	std::vector<BounceLamp>& lamps = g_bounce_from;
	lamps.clear();
	for (size_t l = 0; l < g_lights.size(); l++) if (g_lights[l].Type != 3) lamps.push_back({ g_lights[l], l });
	g_bounce_direct.assign(g_lights.size(), {});
	for (auto& l : lamps) g_bounce_direct[l.at].assign(on_walls, 0.0f);
	std::vector<int32_t> sees(cells * BOUNCE_RAYS, -1);		// which cell each ray lands on
	auto everyone = [](auto work) {
		std::vector<std::thread> pool;
		for (unsigned k = 0; k < std::max(1u, std::thread::hardware_concurrency()); k++) pool.emplace_back(work);
		for (auto& th : pool) th.join();
	};

	// What each cell sees, and how much of each lamp lands on it.
	std::atomic<size_t> next(0);
	everyone([&]() {
		for (size_t n; (n = next.fetch_add(1)) < jobs.size();) {
			const int w = jobs[n].wall, j = jobs[n].row; const BounceGrid& G = walls[w].G;
			for (int i = 0; i < G.W; i++) {
				const size_t c = G.first + static_cast<size_t>(j) * G.W + i;
				bounce_look(walls, &sees[c * BOUNCE_RAYS], w, i, j);
				for (auto& l : lamps) g_bounce_direct[l.at][c] = bounce_lit(walls, l.L, w, i, j);
			}
		}
	});
	const Vec3 side[6] = { { 1,0,0 }, { -1,0,0 }, { 0,1,0 }, { 0,-1,0 }, { 0,0,1 }, { 0,0,-1 } };
	for (int m = 0; m < 2; m++) {
		Vec3 at = { 0,0,0 };		// the box spins round the middle of the room
		if (m == 0) { if (g_panda_ball_idx >= g_objects.size()) continue; at = g_objects[g_panda_ball_idx].s; at.y = 100 - std::sqrt(8000.0f); }	// where the ball ends up
		for (int k = 0; k < 6; k++) bounce_look(walls, &sees[(g_bounce_mover[m] + k) * BOUNCE_RAYS], at, side[(k + 2) % 6], side[(k + 4) % 6], side[k], -1);
	}

	for (auto& m : g_smooth) {
		next = 0;
		everyone([&]() {
			for (size_t n; (n = next.fetch_add(1)) < m->bounce_cells();) {
				if (m->across[0]) { const size_t k = n % 6; bounce_look(walls, &sees[(m->bounce + n) * BOUNCE_RAYS], m->probe(n / 6), side[(k + 2) % 6], side[(k + 4) % 6], side[k], -1); continue; }
				const Vec3 out = m->corners[n].out, a = (std::fabs(out.y) < 0.9f ? Vec3{ 0,1,0 } : Vec3{ 1,0,0 }).cross_product(out).unitary();
				bounce_look(walls, &sees[(m->bounce + n) * BOUNCE_RAYS], m->corners[n].at + out * 0.3f, a, out.cross_product(a), out, -1);
			}
		});
	}

	for (Tube& t : g_tubes) for (size_t n = 0; n < t.spots(); n++) {
		Vec3 p, out; t.spot(n, p, out);
		const Vec3 a = (std::fabs(out.y) < 0.9f ? Vec3{ 0,1,0 } : Vec3{ 1,0,0 }).cross_product(out).unitary();
		bounce_look(walls, &sees[(t.bounce + n) * BOUNCE_RAYS], p + out * 0.1f, a, out.cross_product(a), out, -1);
	}

	// Then pass the light round the room a few times. Each round adds what one more bounce brings.
	std::vector<const float*> albedo(on_walls);
	for (auto& w : walls) for (size_t c = 0; c < static_cast<size_t>(w.G.W) * w.G.H; c++) albedo[w.G.first + c] = w.albedo;
	g_bounce_by_lamp.assign(g_lights.size(), {});
	next = 0;
	everyone([&]() {
		for (size_t n; (n = next.fetch_add(1)) < lamps.size();) {
			const std::vector<float>& D = g_bounce_direct[lamps[n].at];
			std::vector<Rgb4> in(cells), leaves(on_walls);
			for (int round = 0; round < BOUNCES; round++) {
				for (size_t c = 0; c < on_walls; c++) for (int k = 0; k < 3; k++) leaves[c].c[k] = albedo[c][k] * (D[c] + in[c].c[k]);
				for (size_t c = 0; c < cells; c++) in[c] = bounce_gather(&sees[c * BOUNCE_RAYS], leaves);
			}
			g_bounce_by_lamp[lamps[n].at] = std::move(in);
		}
	});
	g_bounce_sum.assign(cells, Rgb4());
	if (!g_smooth.empty()) { size_t n = 0; for (auto& m : g_smooth) n += m->tris.size(); SDL_Log("smooth meshes: %d, %d triangles", static_cast<int>(g_smooth.size()), static_cast<int>(n)); }
	bounce_note_blocks();
	SDL_Log("bounced light: %d cells, %d lamps, %lld ms", static_cast<int>(cells), static_cast<int>(lamps.size()), static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count()));
}

// ---- Bounced light, after a block has moved ----
// Push one of the Cornell box's blocks across the room, and once it has stopped, the light bounced off the walls is
// worked out again: for the room it stopped in and the one it came from, and only if world.json lists them
// ("bounce": { "rooms": [ names ] }). Everywhere else keeps what it had, and still shines into those rooms as before.
// A few threads do it while the frames go on (not low-priority ones: on a busy computer those hardly got a turn, and
// it took half a minute), then the light fades over to the new. One at a time: wait
// for the blocks to stop, work it out, fade. If a block is pushed again before it's done, it's dropped and done later.
uint32_t g_bounce_rooms = 0;			// a bit for each room listed
uint32_t g_bounce_redo = 0;				// and for each that's waiting to be done
const float BOUNCE_FADE = 0.7f;			// seconds
struct BlockSpot { physics::V2 at; int room = -1; };
std::vector<BlockSpot> g_bounce_spots;	// per body (g_phys.bodies): where the bounced light has it
struct BounceRefresh {
	std::vector<BounceWall> walls; std::vector<BounceLamp> lamps;		// copies
	uint32_t rooms = 0;
	std::vector<size_t> cells;						// the ones it works out
	std::vector<std::vector<float>> direct;			// [lamp][one of cells]
	std::vector<std::vector<Rgb4>> light;			// the same. Once it's fading: what was there before
	std::atomic<bool> stop{ false };
	double ms = 0;
	bool fading = false; Uint64 since = 0;
};
std::unique_ptr<BounceRefresh> g_bounce_refresh;	// what's being worked out, or faded in
std::future<void> g_bounce_job;

// On other threads. Of what's shared it only reads g_bounce_by_lamp and g_bounce_direct, which stay as they are while it runs.
static void bounce_refresh_work(BounceRefresh& R)
{
	const auto t0 = std::chrono::steady_clock::now();
	std::vector<Vec3> corners;		// of everything it works out
	struct Job { int wall, row; size_t first; };
	std::vector<Job> jobs;
	size_t on_walls = 0;
	for (size_t k = 0; k < R.walls.size(); k++) {
		const BounceWall& w = R.walls[k];
		on_walls = std::max(on_walls, w.G.first + static_cast<size_t>(w.G.W) * w.G.H);
		if (w.room < 0 || !(R.rooms & (1u << w.room))) continue;
		for (const Vec3& c : { w.s, w.s + w.dA, w.s + w.dB, w.s + w.dA + w.dB }) corners.push_back(c);
		for (int j = 0; j < w.G.H; j++) {
			jobs.push_back({ static_cast<int>(k), j, R.cells.size() });
			for (int i = 0; i < w.G.W; i++) R.cells.push_back(w.G.first + static_cast<size_t>(j) * w.G.W + i);
		}
	}
	// Which walls can be seen from here: not the ones with every corner behind them. And which can come between each lamp
	// and here: they face the lamp, and reach into the box round it and everything here. The rooms' own go first, as
	// they're the likeliest.
	std::vector<int> among;
	std::vector<std::vector<int>> between(R.lamps.size());
	auto grow = [](Vec3& lo, Vec3& hi, const Vec3& p) {
		lo = { std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z) };
		hi = { std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z) };
	};
	if (corners.empty()) return;
	Vec3 lo = corners[0], hi = lo;
	for (const Vec3& c : corners) grow(lo, hi, c);
	for (int own = 1; own >= 0; own--) for (size_t k = 0; k < R.walls.size(); k++) {
		const BounceWall& w = R.walls[k];
		if ((w.room >= 0 && (R.rooms & (1u << w.room))) != (own == 1)) continue;
		for (const Vec3& c : corners) if ((w.s - c).dot(w.nu) > 0) { among.push_back(static_cast<int>(k)); break; }
		Vec3 wlo = w.s, whi = w.s;
		for (const Vec3& c : { w.s + w.dA, w.s + w.dB, w.s + w.dA + w.dB }) grow(wlo, whi, c);
		for (size_t l = 0; l < R.lamps.size(); l++) {
			const Vec3& at = R.lamps[l].L.s;
			Vec3 a = lo, b = hi; grow(a, b, at);
			if ((w.s - at).dot(w.nu) > 0 && wlo.x <= b.x && whi.x >= a.x && wlo.y <= b.y && whi.y >= a.y && wlo.z <= b.z && whi.z >= a.z) between[l].push_back(static_cast<int>(k));
		}
	}
	const size_t n_cells = R.cells.size();
	R.direct.assign(R.lamps.size(), std::vector<float>(n_cells, 0.0f));
	R.light.assign(R.lamps.size(), std::vector<Rgb4>(n_cells));
	std::vector<int32_t> sees(n_cells * BOUNCE_RAYS, -1);
	auto some = [](auto work) {
		std::vector<std::thread> pool;
		for (unsigned k = 0; k < std::max(1u, std::thread::hardware_concurrency() / 4); k++) pool.emplace_back(work);
		for (auto& th : pool) th.join();
	};
	std::atomic<size_t> next(0);
	some([&]() {
		for (size_t n; !R.stop && (n = next.fetch_add(1)) < jobs.size();) {
			const Job& J = jobs[n];
			for (int i = 0; i < R.walls[J.wall].G.W; i++) {
				bounce_look(R.walls, &sees[(J.first + i) * BOUNCE_RAYS], J.wall, i, J.row, &among);
				for (size_t l = 0; l < R.lamps.size(); l++) R.direct[l][J.first + i] = bounce_lit(R.walls, R.lamps[l].L, J.wall, i, J.row, &between[l]);
			}
		}
	});
	if (R.stop) return;

	// Only the cells that matter: the ones it works out, then those of the rest of the world that they see.
	std::vector<int32_t> place(on_walls, -1);
	std::vector<size_t> matter = R.cells;
	for (size_t c = 0; c < n_cells; c++) place[matter[c]] = static_cast<int32_t>(c);
	for (int32_t& h : sees) if (h >= 0) {
		if (place[h] < 0) { place[h] = static_cast<int32_t>(matter.size()); matter.push_back(h); }
		h = place[h];
	}
	std::vector<const float*> albedo(matter.size());
	for (auto& w : R.walls) for (size_t c = 0; c < static_cast<size_t>(w.G.W) * w.G.H; c++) if (const int32_t at = place[w.G.first + c]; at >= 0) albedo[at] = w.albedo;
	next = 0;
	some([&]() {
		for (size_t n; !R.stop && (n = next.fetch_add(1)) < R.lamps.size();) {
			const std::vector<float>& D0 = g_bounce_direct[R.lamps[n].at], & D = R.direct[n];
			const std::vector<Rgb4>& in0 = g_bounce_by_lamp[R.lamps[n].at];
			std::vector<Rgb4> leaves(matter.size()), & in = R.light[n];
			bool dark = true;
			for (size_t c = n_cells; c < matter.size(); c++) for (int k = 0; k < 3; k++) {		// the rest of the world: as it was
				leaves[c].c[k] = albedo[c][k] * (D0[matter[c]] + in0[matter[c]].c[k]);
				dark &= leaves[c].c[k] == 0;
			}
			for (float d : D) dark &= d == 0;
			for (int round = 0; round < BOUNCES && !R.stop && !dark; round++) {
				for (size_t c = 0; c < n_cells; c++) for (int k = 0; k < 3; k++) leaves[c].c[k] = albedo[c][k] * (D[c] + in[c].c[k]);
				for (size_t c = 0; c < n_cells; c++) in[c] = bounce_gather(&sees[c * BOUNCE_RAYS], leaves);
			}
		}
	});
	R.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

static void bounce_stop()		// before the world or its lamps go
{
	if (g_bounce_refresh) g_bounce_refresh->stop = true;
	if (g_bounce_job.valid()) g_bounce_job.get();
	g_bounce_refresh.reset(); g_bounce_redo = 0;
}

// Which room it's in, -1 = none. Some rooms stick up out of the hill; what's on the hill isn't in them.
static int room_of(const physics::Body& B) { return B.outside ? -1 : room_at({ B.c.x, (B.top + B.bottom) / 2, B.c.z }); }

static void bounce_note_blocks()
{
	g_bounce_spots.clear();
	for (const physics::Body& B : g_phys.bodies) g_bounce_spots.push_back({ B.c, room_of(B) });
}

// A block has just been woken, or gone to sleep where it is (see place_bodies()).
static void bounce_block(size_t body)
{
	const physics::Body& B = g_phys.bodies[body];
	if (B.fixed || body >= g_bounce_spots.size() || !g_bounce_rooms) return;
	if (!B.asleep) {		// what's being worked out has it in the wrong place now (if it's in one of those rooms)
		if (!bounce_listed(g_objects[B.parts[0]].room) && !bounce_listed(g_bounce_spots[body].room)) return;
		if (g_bounce_refresh && !g_bounce_refresh->fading) g_bounce_refresh->stop = true;
		return;
	}
	BlockSpot& was = g_bounce_spots[body];
	const int room = room_of(B);
	if ((B.c - was.at).len() < 0.5f && room == was.room) return;		// it's back where it was
	for (int r : { was.room, room }) if (r >= 0) g_bounce_redo |= g_bounce_rooms & (1u << r);
	was = { B.c, room };
}

// The rooms' cells in g_bounce_sum: `left` of what was there before, and the rest of the new.
static void bounce_blend(const BounceRefresh& R, float left)
{
	for (size_t c : R.cells) g_bounce_sum[c] = Rgb4();
	for (size_t l = 0; l < R.lamps.size(); l++) {
		const Light& L = g_lights[R.lamps[l].at];
		if (std::find(g_bounce_lamps.begin(), g_bounce_lamps.end(), &L) == g_bounce_lamps.end()) continue;
		const std::vector<Rgb4>& now = g_bounce_by_lamp[R.lamps[l].at], & was = R.light[l];
		const float k[3] = { L.colour.r * g_bounce, L.colour.g * g_bounce, L.colour.b * g_bounce };
		for (size_t n = 0; n < R.cells.size(); n++) {
			const Rgb4& a = now[R.cells[n]]; Rgb4& sum = g_bounce_sum[R.cells[n]];
			for (int q = 0; q < 3; q++) sum.c[q] += (a.c[q] + (was[n].c[q] - a.c[q]) * left) * k[q];
		}
	}
}

// Once a frame, while the threads wait: start a refresh, or take in one that's done. How much of the old light is left
// to fade is 1 to 0, or -1 if nothing's fading.
static float bounce_refresh()
{
	if (g_bounce_refresh) {
		BounceRefresh& R = *g_bounce_refresh;
		if (!R.fading) {
			if (g_bounce_job.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return -1;
			g_bounce_job.get();
			if (R.stop) { g_bounce_redo |= R.rooms; g_bounce_refresh.reset(); return -1; }
			for (size_t l = 0; l < R.lamps.size(); l++) {		// swap them: the new light goes in, and R keeps the old to fade from
				std::vector<Rgb4>& light = g_bounce_by_lamp[R.lamps[l].at]; std::vector<float>& direct = g_bounce_direct[R.lamps[l].at];
				for (size_t n = 0; n < R.cells.size(); n++) { std::swap(light[R.cells[n]], R.light[l][n]); direct[R.cells[n]] = R.direct[l][n]; }
			}
			R.fading = true; R.since = SDL_GetTicks();
			SDL_Log("bounced light: %d cells again in %.0f ms", static_cast<int>(R.cells.size()), R.ms);
		}
		const float left = 1 - (SDL_GetTicks() - R.since) / (1000 * BOUNCE_FADE);
		return std::max(left, 0.0f);
	}
	if (!g_bounce_redo || g_bounce_sum.empty()) return -1;
	for (size_t b = 0; b < g_phys.bodies.size(); b++) { const physics::Body& B = g_phys.bodies[b]; if (!B.fixed && !B.asleep && (bounce_listed(g_objects[B.parts[0]].room) || (b < g_bounce_spots.size() && bounce_listed(g_bounce_spots[b].room)))) return -1; }	// only the ones in the rooms being redone
	g_bounce_refresh = std::make_unique<BounceRefresh>();
	BounceRefresh& R = *g_bounce_refresh;
	R.rooms = g_bounce_redo; g_bounce_redo = 0;
	for (BounceWall& w : g_bounce_walls) if (g_objects[w.id].movable) { w.s = g_objects[w.id].s + w.off; w.room = g_objects[w.id].room; if (g_bounce_ball[w.id] >= 0) w.away = !bounce_listed(w.room); }
	R.walls = g_bounce_walls; R.lamps = g_bounce_from;
	g_bounce_job = std::async(std::launch::async, [&R]() { bounce_refresh_work(R); });
	return -1;
}

// Once a frame, while the threads wait: if a lamp went on or off, add them up again.
static void add_up_bounce()
{
	const float left = bounce_refresh();
	g_bounce_on = g_option_bounce && g_option_ambient && !g_bounce_sum.empty();
	if (g_bounce_on && g_bounce_lamps != g_lights_active) {
		g_bounce_lamps = g_lights_active;
		std::fill(g_bounce_sum.begin(), g_bounce_sum.end(), Rgb4());
		for (auto* L : g_lights_active) {
			const std::vector<Rgb4>& from = g_bounce_by_lamp[L - g_lights.data()];
			const float k[3] = { L->colour.r * g_bounce, L->colour.g * g_bounce, L->colour.b * g_bounce };
			for (size_t c = 0; c < from.size(); c++) for (int q = 0; q < 3; q++) g_bounce_sum[c].c[q] += from[c].c[q] * k[q];
		}
	}
	if (left < 0) return;
	bounce_blend(*g_bounce_refresh, left);
	if (left == 0) g_bounce_refresh.reset();		// all new
}

static inline bool bounced_on(const ZRay_Object* face) { const int id = obj_id(face); return (face->smooth >= 0 && g_smooth[face->smooth]->bounced) || (face->tube >= 0 && g_tubes[face->tube].bounced) || g_bounce_grid[id].W || (static_cast<size_t>(id) < g_bounce_ball.size() && g_bounce_ball[id] >= 0) || is_dynamic_object(face); }

// The bounced light at u, v on a face, whose normal there (into the surface) is n. False = none worked out for it.
static inline bool bounced(const ZRay_Object* face, float u, float v, const Vec3& n, Rgb4& out)
{
	if (face->smooth >= 0) {
		const SmoothMesh& M = *g_smooth[face->smooth];
		if (!M.bounced) return false;
		const SmoothMesh::Spot s = M.spot(u, v);
		out = Rgb4();
		if (M.across[0]) {		// between the eight places round it, from the three sides it faces
			const Vec3 p = M.corners[s.at[0]].at * s.w[0] + M.corners[s.at[1]].at * s.w[1] + M.corners[s.at[2]].at * s.w[2] - M.probe0;
			const float at[3] = { p.x / M.probe_step.x, p.y / M.probe_step.y, p.z / M.probe_step.z }, q[3] = { -n.x, -n.y, -n.z };
			int i[3]; float f[3];
			for (int k = 0; k < 3; k++) { i[k] = std::min(std::max(static_cast<int>(at[k]), 0), M.across[k] - 2); f[k] = std::min(std::max(at[k] - i[k], 0.0f), 1.0f); }
			for (int c = 0; c < 8; c++) {
				const float w = (c & 1 ? f[0] : 1 - f[0]) * (c & 2 ? f[1] : 1 - f[1]) * (c & 4 ? f[2] : 1 - f[2]);
				if (w <= 0) continue;
				const Rgb4* six = &g_bounce_sum[M.bounce + 6 * (static_cast<size_t>((i[2] + (c >> 2)) * M.across[1] + i[1] + (c >> 1 & 1)) * M.across[0] + i[0] + (c & 1))];
				for (int k = 0; k < 3; k++) { const Rgb4& b = six[k * 2 + (q[k] < 0)]; const float kw = w * q[k] * q[k]; for (int e = 0; e < 3; e++) out.c[e] += b.c[e] * kw; }
			}
			return true;
		}
		for (int k = 0; k < 3; k++) for (int c = 0; c < 4; c++) out.c[c] += g_bounce_sum[M.bounce + s.at[k]].c[c] * s.w[k];
		return true;
	}
	if (face->tube >= 0) {
		const Tube& T = g_tubes[face->tube];
		if (!T.bounced) return false;
		const Tube::Blend s = T.blend(u, v);
		out = Rgb4();
		for (int k = 0; k < 4; k++) for (int c = 0; c < 4; c++) out.c[c] += g_bounce_sum[T.bounce + s.at[k]].c[c] * s.w[k];
		return true;
	}
	const BounceGrid& G = g_bounce_grid[obj_id(face)];
	if (G.W) {
		const float x = std::min(std::max(u * G.W - 0.5f, 0.0f), G.W - 1.001f), y = std::min(std::max(v * G.H - 0.5f, 0.0f), G.H - 1.001f);
		const int i = static_cast<int>(x), j = static_cast<int>(y);
		const float fx = x - i, fy = y - j, w[4] = { (1 - fx) * (1 - fy), fx * (1 - fy), (1 - fx) * fy, fx * fy };
		const Rgb4* a = &g_bounce_sum[G.first + static_cast<size_t>(j) * G.W + i], * b = a + G.W;
#ifdef ZRAY_X86
		_mm_storeu_ps(out.c, _mm_add_ps(_mm_add_ps(_mm_mul_ps(_mm_loadu_ps(a[0].c), _mm_set1_ps(w[0])), _mm_mul_ps(_mm_loadu_ps(a[1].c), _mm_set1_ps(w[1]))),
			_mm_add_ps(_mm_mul_ps(_mm_loadu_ps(b[0].c), _mm_set1_ps(w[2])), _mm_mul_ps(_mm_loadu_ps(b[1].c), _mm_set1_ps(w[3])))));
#else
		for (int k = 0; k < 4; k++) out.c[k] = a[0].c[k] * w[0] + a[1].c[k] * w[1] + b[0].c[k] * w[2] + b[1].c[k] * w[3];
#endif
		return true;
	}
	if (const int first = static_cast<size_t>(obj_id(face)) < g_bounce_ball.size() ? g_bounce_ball[obj_id(face)] : -1; first >= 0) {		// a ball you can push: its box's sides, as the ball's six sides below
		const float q[3] = { -n.x, -n.y, -n.z };
		out = Rgb4();
		for (int k = 0; k < 3; k++) {
			const Rgb4* f = &g_bounce_sum[first + 4 * (k * 2 + (q[k] < 0))];
			const float w = 0.25f * q[k] * q[k];
			for (int c = 0; c < 4; c++) out.c[c] += (f[0].c[c] + f[1].c[c] + f[2].c[c] + f[3].c[c]) * w;
		}
		return true;
	}
	if (!is_dynamic_object(face)) return false;
	const Rgb4* s = &g_bounce_sum[g_bounce_mover[face->pType == 2 ? 0 : 1]];
	const float q[3] = { -n.x, -n.y, -n.z };		// out of the surface. The squares of its parts add up to 1
	out = Rgb4();
	for (int k = 0; k < 3; k++) { const Rgb4& f = s[k * 2 + (q[k] < 0)]; for (int c = 0; c < 4; c++) out.c[c] += f.c[c] * q[k] * q[k]; }
	return true;
}

// ---- Water tanks ---------------------------------------------------------------------------------------
// A glass box of water. Its walls and the water's surface are flat panels, as everything else is, but what you see in
// them is worked out here: light bends where it goes in and out (Snell's law), some of it is reflected, more at a
// glancing angle (Fresnel, by Schlick's formula), and the water swallows red first, so the deep parts look blue-green.
//
// The surface moves. Its waves are a few sine waves, and only their tilt is used: the surface itself stays flat,
// as a bump map does. The bright wavy lines on the bottom (caustics) are the sun, bent by those waves, landing more
// thickly in some places than others. They're worked out the way it happens: each frame a grid of sun rays goes
// through the waves and lands on the bottom, and the bottom is lit by how many land at each spot.
struct Tank {
	float x0, x1, z0, z1, top, level, bottom;		// y points down: top < level < bottom
	bool lit_by_day = true; Colour<float> light = { 0,0,0,0 };	// what lights the water itself: the day outdoors, or "light" indoors
	int room = -1;				// the room it's in, if any
	bool simple = false;		// its clear walls aren't drawn: what's in it is seen straight, and tinted by the water on the way (see water_view)
};
std::vector<Tank> g_tanks;
bool g_simple_tanks = false;		// a "simple" tank can be seen this frame (see water_view)
bool g_simple_tanks_any = false;	// there is one
enum { TANK_OUTSIDE, TANK_INSIDE, TANK_WATER_TOP, TANK_WATER_UNDER, TANK_FLOOR, TANK_GHOST };	// a ghost: a "simple" tank's clear wall, there only to walk into
const float WATER_N = 1.33f;								// how strongly water bends light
const float TANK_MIRROR_CUTOFF = 0.2f;						// fainter reflections in the glass and water are only guessed (see tank_surface)
const float WATER_TILE = 256;								// the waves repeat every this many units each way
const float WATER_ABSORB[3] = { 0.0045f, 0.0016f, 0.0010f };	// share of the red, green and blue lost per unit of water
const float WATER_SCATTER[3] = { 0.06f, 0.30f, 0.34f };		// the colour the water itself glows, lit by daylight
// One frame of waves: their tilt (as the slope of the surface each way) on a grid, and how much sun reaches the bottom.
struct WaterFrame {
	static const int G = 256, C = 128;		// tilt grid, light grid
	std::vector<float> hx, hz, light;
	float depth = -1;						// how deep the light grid was worked out for
};
WaterFrame g_water[2]; int g_water_now = 0;	// the one being drawn, and the one being worked out for the next frame
std::future<void> g_water_job;

// Each wave: how many times it fits across the tile each way, and how high it is. A wave's speed goes with its length,
// as it does in deep water: omega = sqrt(g k).
static const struct { float m, n, height; } WAVES[] = { { 3, 1, 0.9f }, { -2, 4, 0.6f }, { 5, -3, 0.35f }, { 1, 7, 0.22f }, { -8, -2, 0.14f }, { 11, 5, 0.07f } };

static void water_work(WaterFrame& W, float seconds, float depth)
{
	const int G = WaterFrame::G, C = WaterFrame::C;
	W.hx.assign(static_cast<size_t>(G) * G, 0.0f); W.hz.assign(W.hx.size(), 0.0f);
	std::vector<float> cx(G), sx(G), cz(G), sz(G);
	for (const auto& w : WAVES) {
		const float kx = 6.2831853f * w.m / WATER_TILE, kz = 6.2831853f * w.n / WATER_TILE, k = std::sqrt(kx * kx + kz * kz);
		const float phase = std::sqrt(981.0f * k) * seconds * 0.6f;
		for (int i = 0; i < G; i++) {		// cos(a + b) from the cos and sin of each, so there are only 4G of them to work out
			const float x = WATER_TILE * i / G;
			cx[i] = std::cos(kx * x); sx[i] = std::sin(kx * x);
			cz[i] = std::cos(kz * x - phase); sz[i] = std::sin(kz * x - phase);
		}
		for (int j = 0; j < G; j++) for (int i = 0; i < G; i++) {
			const float c = cx[i] * cz[j] - sx[i] * sz[j];		// cos(kx x + kz z - phase): the slope goes with it
			W.hx[static_cast<size_t>(j) * G + i] += w.height * kx * c;
			W.hz[static_cast<size_t>(j) * G + i] += w.height * kz * c;
		}
	}
	if (depth < 0) { W.light.clear(); W.depth = depth; return; }		// no sun gets there
	// The sun's rays, bent at the surface, landing `depth` below it. Each lands on the light grid, shared between
	// the four nearest points.
	W.light.assign(static_cast<size_t>(C) * C, 0.0f); W.depth = depth;
	const Vec3 sun = g_sun * -1;		// the way its light goes
	for (int j = 0; j < G; j++) for (int i = 0; i < G; i++) {
		const size_t k = static_cast<size_t>(j) * G + i;
		const Vec3 m = Vec3{ W.hx[k], 1, W.hz[k] }.unitary();		// into the water
		const float ci = std::max(sun.dot(m), 0.05f), eta = 1 / WATER_N, ct = std::sqrt(std::max(1 - eta * eta * (1 - ci * ci), 0.0f));
		const Vec3 d = sun * eta + m * (ct - eta * ci);
		const float x = (WATER_TILE * i / G + d.x / std::max(d.y, 0.05f) * depth) * C / WATER_TILE, z = (WATER_TILE * j / G + d.z / std::max(d.y, 0.05f) * depth) * C / WATER_TILE;
		const float fx = std::floor(x), fz = std::floor(z), u = x - fx, v = z - fz;
		const int x0 = ((static_cast<int>(fx) % C) + C) % C, z0 = ((static_cast<int>(fz) % C) + C) % C, x1 = (x0 + 1) % C, z1 = (z0 + 1) % C;
		W.light[static_cast<size_t>(z0) * C + x0] += (1 - u) * (1 - v); W.light[static_cast<size_t>(z0) * C + x1] += u * (1 - v);
		W.light[static_cast<size_t>(z1) * C + x0] += (1 - u) * v; W.light[static_cast<size_t>(z1) * C + x1] += u * v;
	}
	const float per = static_cast<float>(C) * C / (static_cast<float>(G) * G);		// so that on average it's 1
	for (auto& l : W.light) l = std::min(l * per, 5.0f);
}

void water_stop() { if (g_water_job.valid()) g_water_job.get(); }
// Called once a frame, while the render threads wait. The next frame's waves are worked out on a thread of their own
// while this one is drawn.
static void water_tick()
{
	extern bool shut_in(const Vec3& eye);
	// None, or none to be seen: from deep in the hill only one indoors can be, and only from near its room.
	const bool deep = !g_tanks.empty() && shut_in(g_camera.fp);
	if (g_tanks.empty() || (deep && !g_simple_tanks)) return;
	const float seconds = SDL_GetTicks() * 0.001f, depth = deep ? -1 : g_tanks[0].bottom - g_tanks[0].level;
	if (g_water_job.valid()) { g_water_job.get(); g_water_now ^= 1; }
	else water_work(g_water[g_water_now], seconds, depth);
	WaterFrame& next = g_water[g_water_now ^ 1];
	g_water_job = std::async(std::launch::async, [&next, seconds, depth]() { water_work(next, seconds + 1.0f / 60, depth); });
}

static inline float water_grid(const std::vector<float>& g, int N, float x, float z)
{
	x = x * N / WATER_TILE; z = z * N / WATER_TILE;
	const float fx = std::floor(x), fz = std::floor(z), u = x - fx, v = z - fz;
	const int x0 = ((static_cast<int>(fx) % N) + N) % N, z0 = ((static_cast<int>(fz) % N) + N) % N, x1 = (x0 + 1) % N, z1 = (z0 + 1) % N;
	return (g[static_cast<size_t>(z0) * N + x0] * (1 - u) + g[static_cast<size_t>(z0) * N + x1] * u) * (1 - v) + (g[static_cast<size_t>(z1) * N + x0] * (1 - u) + g[static_cast<size_t>(z1) * N + x1] * u) * v;
}
// The water's tilt at x, z, as a unit normal pointing down into the water.
static inline Vec3 water_normal(float x, float z)
{
	const WaterFrame& W = g_water[g_water_now];
	if (W.hx.empty()) return { 0, 1, 0 };
	return Vec3{ water_grid(W.hx, WaterFrame::G, x, z), 1, water_grid(W.hz, WaterFrame::G, x, z) }.unitary();
}
// How much of the sun gets to the bottom at x, z: 1 on average, with the bright lines.
static inline float caustic_at(float x, float z) { const WaterFrame& W = g_water[g_water_now]; return W.light.empty() ? 1.0f : water_grid(W.light, WaterFrame::C, x, z); }

// How far a ray from p goes before it leaves the water.
static inline float water_left(const Tank& K, const Vec3& p, const Vec3& d)
{
	float t = 1e30f;
	auto slab = [&](float o, float v, float lo, float hi) { if (v > 1e-6f) t = std::min(t, (hi - o) / v); else if (v < -1e-6f) t = std::min(t, (lo - o) / v); };
	slab(p.x, d.x, K.x0, K.x1); slab(p.y, d.y, K.level, K.bottom); slab(p.z, d.z, K.z0, K.z1);
	return std::max(t, 0.0f);
}
// What a ray sees after `L` of water: some of it is swallowed, and the water adds its own glow.
static inline void through_water(const Tank& K, float L, Colour<float>& seen, Colour<float>& shine)
{
	const Colour<float> day = K.lit_by_day ? Colour<float>{ 0, g_day_above.b + g_day_below.b, g_day_above.g + g_day_below.g, g_day_above.r + g_day_below.r } : K.light;
	const float a[3] = { std::exp(-WATER_ABSORB[0] * L), std::exp(-WATER_ABSORB[1] * L), std::exp(-WATER_ABSORB[2] * L) };
	const float misty = 1 - std::exp(-0.004f * L);
	seen.r = seen.r * a[0] + misty * WATER_SCATTER[0] * day.r;
	seen.g = seen.g * a[1] + misty * WATER_SCATTER[1] * day.g;
	seen.b = seen.b * a[2] + misty * WATER_SCATTER[2] * day.b;
	shine.r *= a[0]; shine.g *= a[1]; shine.b *= a[2];
}

// A ray from the eye, through any "simple" tank's water on its way to what it hit T along: the water takes its share.
// Nothing bends, so what's in the tank is found as everything else is, a fraction of the cost of following it through glass.
static inline void water_view(const Vec3& o, const Vec3& r, float T, Colour<float>& seen, Colour<float>& shine)
{
	for (const Tank& K : g_tanks) {
		if (!K.simple || (K.room >= 0 && !room_seen(K.room))) continue;
		float t0 = 0, t1 = T;
		auto slab = [&](float p, float d, float lo, float hi) {
			if (std::fabs(d) < 1e-9f) { if (p < lo || p > hi) t1 = -1; return; }
			float a = (lo - p) / d, b = (hi - p) / d; if (a > b) std::swap(a, b);
			t0 = std::max(t0, a); t1 = std::min(t1, b);
		};
		slab(o.x, r.x, K.x0, K.x1); slab(o.y, r.y, K.level, K.bottom); slab(o.z, r.z, K.z0, K.z1);
		if (t1 <= t0) continue;
		through_water(K, (t1 - t0) * std::sqrt(r.dot(r)), seen, shine);
		seen.r *= 0.9f; seen.g *= 0.95f; seen.b *= 0.94f;		// and the glass's own faint green
	}
}

// ---- Krill in a tank: see krill.h for how they move ---------------------------------------------------------------
// There can be thousands, so no ray ever looks for one. Once a frame each is projected onto the screen, lit, and
// tinted by the water between it and you, and put on the list of every tile it touches. Then each tile draws its own
// over its finished pixels, furthest first, wherever nothing nearer was hit.
krill::Swarm g_krill;
int g_krill_tank = -1;			// the tank they're in (g_tanks), -1 = this world has none
const float KRILL_LONG = 8, KRILL_WIDE = 1.15f;		// half as wide as it is thick at the head; its length, head to tail
struct KrillDot { float x, y, ax, ay, half, w, T, a, reach; Colour<float> c; };		// its middle, the way it points, half its length, and its width, in pixels
std::vector<KrillDot> g_krill_dots;
constexpr int KRILL_TILE = 40, KRILL_TX = SCREEN_WIDTH / KRILL_TILE, KRILL_TY = SCREEN_HEIGHT / KRILL_TILE;
std::vector<int> g_krill_in[KRILL_TX * KRILL_TY];

// Once a frame, after the camera's set up, while the render threads wait.
static void see_krill()
{
	if (!g_krill_dots.empty()) { g_krill_dots.clear(); for (auto& l : g_krill_in) l.clear(); }
	if (g_krill_tank < 0 || g_krill.all.empty()) return;
	const Tank& K = g_tanks[g_krill_tank];
	if (K.room >= 0 && !room_seen(K.room)) return;
	const Camera& C = g_camera;
	Vec3 ahead = C.screen.s - C.fp; const float f = ahead.length(); ahead = ahead * (1 / f);
	for (const krill::One& k : g_krill.all) {
		const Vec3 p = { k.p.x, k.p.y, k.p.z }, L = p - C.fp;
		const float z = L.dot(ahead); if (z < 5) continue;
		const float s = f / z;
		KrillDot d;
		d.x = L.dot(C.screen.dA) * s; d.y = L.dot(C.screen.dB) * s;
		const float size = k.size;
		d.half = KRILL_LONG * size * s / 2;
		if (std::fabs(d.x) > SCREEN_WIDTH / 2 + d.half * 2 || std::fabs(d.y) > SCREEN_HEIGHT / 2 + d.half * 2) continue;
		const float cp = std::cos(k.pitch);
		const Vec3 way = { std::cos(k.yaw) * cp, std::sin(k.pitch), std::sin(k.yaw) * cp };
		d.w = KRILL_WIDE * size * s;
		d.ax = way.dot(C.screen.dA); d.ay = way.dot(C.screen.dB);
		const float across = std::sqrt(d.ax * d.ax + d.ay * d.ay);		// shorter the more it points at you, but never thinner than it's wide
		if (across > 1e-3f) { d.ax /= across; d.ay /= across; } else { d.ax = 1; d.ay = 0; }
		d.half = std::max(d.half * across, d.w * 1.2f);
		d.T = L.length(); d.a = k.seen();
		if (d.w < 0.6f) { d.a *= d.w / 0.6f; d.w = 0.6f; }				// thinner than a pixel: fainter instead
		d.reach = d.half + 2 * d.w + 1;
		// Its light: the panels over the tank, as if it faced each halfway, and the light from all round. No shadows.
		float light[3] = { g_ambient_above.r, g_ambient_above.g, g_ambient_above.b };
		for (const Light* l : g_lights_active) if (l->panel && l->reach > 0 && l->room == K.room) {
			const Vec3 to = p - l->s; const float b = 0.7f * panel_light(*l, to, to.length());
			light[0] += l->colour.r * b; light[1] += l->colour.g * b; light[2] += l->colour.b * b;
		}
		const float tone = 0.8f + 0.4f * std::fabs(std::sin(k.phase * 7));
		Colour<float> c = { 0, 0.1f * tone * light[2], 0.2f * tone * light[1], 1.9f * light[0] }, none = { 0,0,0,0 };
		water_view(C.fp, L * (1 / d.T), d.T, c, none);
		d.c = c;
		g_krill_dots.push_back(d);
	}
	std::sort(g_krill_dots.begin(), g_krill_dots.end(), [](const KrillDot& a, const KrillDot& b) { return a.T > b.T; });
	for (size_t i = 0; i < g_krill_dots.size(); i++) {
		const KrillDot& d = g_krill_dots[i];
		auto tile = [](float v, int half, int most) { return std::clamp(static_cast<int>(std::floor((v + half) / KRILL_TILE)), 0, most - 1); };
		const int x0 = tile(d.x - d.reach, SCREEN_WIDTH / 2, KRILL_TX), x1 = tile(d.x + d.reach, SCREEN_WIDTH / 2, KRILL_TX);
		const int y0 = tile(d.y - d.reach, SCREEN_HEIGHT / 2, KRILL_TY), y1 = tile(d.y + d.reach, SCREEN_HEIGHT / 2, KRILL_TY);
		for (int y = y0; y <= y1; y++) for (int x = x0; x <= x1; x++) g_krill_in[y * KRILL_TX + x].push_back(static_cast<int>(i));
	}
}

// One krill over one pixel, `T` = how far off what's already there is. It's a bent sliver, fat at the head, with a
// dark eye and, close to, legs along the inside of the bend.
static inline void krill_over(const KrillDot& d, float px, float py, float T, Colour<float>& seen, Colour<float>& shine)
{
	if (d.T >= T) return;
	const float dx = px - d.x, dy = py - d.y;
	const float s = (dx * d.ax + dy * d.ay) / d.half;		// -1 at the tail, 1 at the head
	const float ends = (1 - std::fabs(s)) * d.half + 0.5f; if (ends <= 0) return;
	const float v = dy * d.ax - dx * d.ay - 0.22f * d.half * s * s * (d.ax < 0 ? -1 : 1);		// from its middle line, which bends down at both ends
	const float w = d.w * (0.72f + 0.28f * s), av = std::fabs(v);
	float a = std::min(ends, 1.0f) * std::clamp(w + 0.5f - av, 0.0f, 1.0f), dark = 1;
	const float under = (d.ax < 0 ? -v : v) - w;
	if (d.w > 1.5f && a < 0.5f && under > 0 && under < d.w * 1.1f && s > -0.6f && s < 0.75f) a = std::max(a, std::sin(s * 22) > 0.1f ? 0.45f : 0.0f);
	if (a <= 0) return;
	if (d.w > 1.1f && s > 0.62f && s < 0.62f + 1.1f * d.w / d.half && av < 0.55f * d.w) dark = 0.12f;		// its eye
	else if (d.w > 1.5f) dark = 0.82f + 0.18f * std::sin(s * 16);		// its rings
	a *= d.a;
	seen.r += (d.c.r * dark - seen.r) * a; seen.g += (d.c.g * dark - seen.g) * a; seen.b += (d.c.b * dark - seen.b) * a;
	if (a > 0.5f) seen.a = 0;		// not a lamp, or sky, any more
	shine *= 1 - a;
}

static void krill_tile(int tile, int x0, int y0, int size, std::vector<FogPixel>& px)
{
	for (int i : g_krill_in[tile]) {
		const KrillDot& d = g_krill_dots[i];
		const int ax = std::max(static_cast<int>(std::floor(d.x - d.reach)) - x0, 0), bx = std::min(static_cast<int>(std::ceil(d.x + d.reach)) - x0, size - 1);
		const int ay = std::max(static_cast<int>(std::floor(d.y - d.reach)) - y0, 0), by = std::min(static_cast<int>(std::ceil(d.y + d.reach)) - y0, size - 1);
		for (int y = ay; y <= by; y++) for (int x = ax; x <= bx; x++) {
			FogPixel& p = px[static_cast<size_t>(y) * size + x];
			krill_over(d, static_cast<float>(x0 + x), static_cast<float>(y0 + y), p.T, p.pixel, p.glow);
		}
	}
}
// The same for the one pixel trace() is doing, when it isn't a whole tile at a time.
static inline void krill_at(float T, Colour<float>& seen, Colour<float>& shine) { for (int i : g_krill_in[tl_tile]) krill_over(g_krill_dots[i], tl_x, tl_y, T, seen, shine); }

// world.json: "krill": { "tank": which, counting from 0, "at", "spread", "count", "most", "over", "sink", "rest" }: see krill::Swarm.
static void load_krill(json::JSON& world)
{
	g_krill = krill::Swarm(); g_krill_tank = -1; g_krill_dots.clear(); for (auto& l : g_krill_in) l.clear();
	if (!world.hasKey("krill")) return;
	json::JSON& j = world["krill"];
	auto num = [](json::JSON& v) { return static_cast<float>(v.JSONType() == json::JSON::Class::Integral ? v.ToInt() : v.ToFloat()); };
	auto vec = [&](const char* key) { return krill::V3{ num(j[key][0]), num(j[key][1]), num(j[key][2]) }; };
	const Vec3 in = { num(j["at"][0]), num(j["at"][1]), num(j["at"][2]) };
	for (size_t i = 0; i < g_tanks.size(); i++) { const Tank& K = g_tanks[i]; if (K.simple && in.x > K.x0 && in.x < K.x1 && in.y > K.top && in.y < K.bottom && in.z > K.z0 && in.z < K.z1) g_krill_tank = static_cast<int>(i); }
	if (g_krill_tank < 0) { SDL_Log("world.json: the krill's \"at\" isn't in a simple tank"); return; }
	const Tank& K = g_tanks[g_krill_tank];
	g_krill.at = vec("at");
	if (j.hasKey("spread")) g_krill.spread = vec("spread");
	if (j.hasKey("count")) g_krill.count = std::max(static_cast<int>(num(j["count"])), 1);
	if (j.hasKey("most")) g_krill.most = static_cast<int>(num(j["most"]));
	g_krill.most = std::max(g_krill.most, g_krill.count);
	if (j.hasKey("over")) g_krill.over = num(j["over"]);
	if (j.hasKey("sink")) g_krill.sink = num(j["sink"]);
	if (j.hasKey("rest")) g_krill.rest = num(j["rest"]);
	g_krill.lo = { K.x0 + 4, K.level + 2, K.z0 + 4 }; g_krill.hi = { K.x1 - 4, K.bottom - 1.5f, K.z1 - 4 };
	for (const ZRay_Object& o : g_objects) if (o.pType == 2 && o.fin < 0 && o.smooth < 0 && o.tube < 0 && o.s.x > K.x0 && o.s.x < K.x1 && o.s.y > K.level && o.s.y < K.bottom && o.s.z > K.z0 && o.s.z < K.z1)
		g_krill.solid.push_back({ { o.s.x, o.s.y, o.s.z }, std::sqrt(o.radius_squared) });
	g_krill.box_solid();
}

// A ray meets a glass wall or the water's surface at ii.
static void tank_surface(const Vec3& r, const Vec3& ii, const ZRay_Object* F, float dist, int depth, float weight, Colour<float>& pixel, Colour<float>& glow)
{
	const Tank& K = g_tanks[F->tank];
	const int part = F->tank_part;
	const bool surface = part == TANK_WATER_TOP || part == TANK_WATER_UNDER;
	Vec3 m;					// the normal, pointing back the way the ray came
	float n1, n2, f0;		// how strongly what it's in and what it goes into bend light, and how much a face-on ray reflects
	if (surface) {
		const Vec3 down = water_normal(ii.x - K.x0, ii.z - K.z0);
		m = part == TANK_WATER_TOP ? down * -1 : down;
		if (r.dot(m) > 0) m = m * -1;	// a wave tilted so far that the ray would skim it from behind
		n1 = part == TANK_WATER_TOP ? 1 : WATER_N; n2 = part == TANK_WATER_TOP ? WATER_N : 1;
		f0 = 0.02f;
	}
	else {
		const bool wet = ii.y > K.level;		// below the waterline
		m = F->nu * -1;
		n1 = part == TANK_OUTSIDE ? 1 : (wet ? WATER_N : 1); n2 = part == TANK_OUTSIDE ? (wet ? WATER_N : 1) : 1;
		f0 = 0.06f;							// two faces of glass
	}
	const float ci = std::min(std::max(-r.dot(m), 0.0f), 1.0f), eta = n1 / n2, k = 1 - eta * eta * (1 - ci * ci);
	const float ct = k > 0 ? std::sqrt(k) : 0, c = n1 > n2 ? ct : ci, e = 1 - c;
	const float mirror = k <= 0 ? 1 : f0 + (1 - f0) * e * e * e * e * e, clear = 1 - mirror;
	const bool starts_wet = (surface && part == TANK_WATER_UNDER) || (!surface && part == TANK_INSIDE && ii.y > K.level);
	auto add = [&](const Vec3& dir, int left, float share, bool wet, const float* tint) {
		Colour<float> seen = { 0,0,0,0 }, shine = { 0,0,0,0 };
		const Vec3 from = ii + dir * 0.05f;
		trace_reflection(from, dir, nullptr, dist, left, weight * share, seen, shine);
		if (wet) through_water(K, std::min(water_left(K, from, dir), tl_hit), seen, shine);
		Colour<float>& into = seen.a != 0 ? glow : pixel;
		into.r += seen.r * share * tint[0]; into.g += seen.g * share * tint[1]; into.b += seen.b * share * tint[2];
		glow.r += shine.r * share * tint[0]; glow.g += shine.g * share * tint[1]; glow.b += shine.b * share * tint[2];
	};
	// Where a ray isn't worth following (too faint, or out of bounces), something close stands in for what it would
	// have found: deep water if it's in the water, else the sky. That's also what most faint glass reflections show.
	auto guess = [&](const Vec3& dir, float share, bool wet) {
		Colour<float> seen = { 0,0,0,0 }, shine = { 0,0,0,0 };
		if (wet) through_water(K, 1e4f, seen, shine);
		else if (g_sky_on && dir.y < 0) add_sky(dir, seen, shine);
		else { seen.r = g_day_below.r; seen.g = g_day_below.g; seen.b = g_day_below.b; }	// the ground, roughly
		pixel.r += seen.r * share; pixel.g += seen.g * share; pixel.b += seen.b * share;
		glow.r += shine.r * share; glow.g += shine.g * share; glow.b += shine.b * share;
	};
	static const float GLASS[3] = { 0.93f, 0.98f, 0.96f }, CLEAR[3] = { 1, 1, 1 };
	const Vec3 through = r * eta + m * (eta * ci - ct), back = r + m * (2 * ci);
	if (clear > 0) {
		if (weight * clear >= g_reflect_cutoff) add(through, depth, clear, n2 > 1, surface ? CLEAR : GLASS);
		else guess(through, clear, n2 > 1);
	}
	// The underside of the water mirrors the inside of the tank, often wholly (total internal reflection): followed,
	// that's bounce after bounce between it and the walls for every pixel. Deep water stands in for it, as it does
	// for faint reflections; it's what that mirror mostly shows anyway.
	if (depth > 0 && weight * mirror >= TANK_MIRROR_CUTOFF && part != TANK_WATER_UNDER) add(back, depth - 1, mirror, starts_wet, CLEAR);
	else if (K.simple && part == TANK_WATER_UNDER) {		// indoors: the tank's own walls and depths, by how far off they are the way each ripple faces
		Colour<float> seen = { 0, K.light.b * 0.25f, K.light.g * 0.2f, K.light.r * 0.1f }, shine = { 0,0,0,0 };
		const Vec3 m2 = Vec3{ m.x * 2.5f, m.y, m.z * 2.5f }.unitary();		// ripples made steeper than they are, or from the floor of the bay the water looks still
		through_water(K, water_left(K, ii, r - m2 * (2 * r.dot(m2))), seen, shine);
		pixel.r += seen.r * mirror; pixel.g += seen.g * mirror; pixel.b += seen.b * mirror;
	}
	else guess(back, mirror, starts_wet);
}
// The sun on the bottom of a tank, or on anything under its water: bent into bright lines by the waves, and coloured by the water it came through.
static inline Colour<float> tank_sun(const ZRay_Object* F, const Vec3& ii, const Colour<float>& light)
{
	const Tank& K = g_tanks[F->tank];
	if (ii.y <= K.level || ii.x < K.x0 - 1 || ii.x > K.x1 + 1 || ii.z < K.z0 - 1 || ii.z > K.z1 + 1) return light;		// out of the water
	const float down = std::max(-g_sun.y, 0.05f), L = (ii.y - K.level) / down * 1.1f;		// a little longer: it's bent
	const float c = caustic_at(ii.x - K.x0, ii.z - K.z0);
	return { light.a, light.b * c * std::exp(-WATER_ABSORB[2] * L), light.g * c * std::exp(-WATER_ABSORB[1] * L), light.r * c * std::exp(-WATER_ABSORB[0] * L) };
}

Geodesic g_geodesic;		// the panels of any geodesic dome (see geodesic.h)
// A thin glowing strip along the foot of every wall indoors, so you can see where you're walking in the dark. world.json "trim".
struct Trim { bool on = false; float floor = 100, high = 3; Colour<float> colour; } g_trim;

// A ball's normal at ii, pointing in. For a geodesic dome, its panel's, and whether ii is on a strut.
static inline Vec3 ball_normal(const ZRay_Object* o, const Vec3& ii, float u, float v, bool* strut = nullptr)
{
	if (o->smooth >= 0) return g_smooth[o->smooth]->inwards(u, v);
	if (o->fin >= 0) return g_fins[o->fin].inwards(ii);
	if (o->tube >= 0) return g_tubes[o->tube].inwards(ii);
	const Vec3 n = (o->s - ii).unitary();
	if (o->material.geodesic <= 0 || g_geodesic.tris.empty()) return n;
	float in;
	const Geodesic::Tri& T = g_geodesic.find(n * -1, in);
	if (strut) *strut = in < o->material.geodesic;
	return T.n * -1;
}

// Through the glass cube: bend into it at ii, cross it (bouncing back in off a face, if the ray meets it too slantwise to
// get out), bend out again. Gives where the ray leaves, and which way it goes; returns how far it went inside.
static float glass_cube(const Vec3& r, const Vec3& ii, const ZRay_Object* face, float g, Vec3& out_p, Vec3& out_dir)
{
	auto bend = [](const Vec3& I, const Vec3& N, float eta, Vec3& T) {		// N against I; false = it can't get through
		const float c = -I.dot(N), k = 1 - eta * eta * (1 - c * c);
		if (k < 0) return false;
		T = (I * eta + N * (eta * c - std::sqrt(k))).unitary();
		return true;
	};
	Vec3 t;
	if (!bend(r, face->nu * -1, 1 / g, t)) t = r;
	Vec3 p = ii + t * 0.01f;
	float went = 0;
	for (int bounce = 0; bounce < 4; bounce++) {
		float best = 1e9f; const ZRay_Object* exit = nullptr;
		for (z_size_t k = g_box_idx; k < g_box_idx + 6; k++) {		// the face it leaves by: the nearest one it's heading out through
			const ZRay_Object& f = g_objects[k];
			const Vec3 N = f.nu * -1;		// out of the cube
			const float d = t.dot(N);
			if (d <= 1e-6f) continue;
			const float s = (f.s - p).dot(N) / d;
			if (s < best) { best = s; exit = &f; }
		}
		if (!exit) break;
		best = std::max(best, 0.0f);
		p = p + t * best; went += best;
		Vec3 o;
		if (bend(t, exit->nu, g, o)) { out_p = p + o * 0.02f; out_dir = o; return went; }
		t = t - (exit->nu * -1) * (2 * t.dot(exit->nu * -1));		// all reflected, back into the glass
		p = p + t * 0.01f;
	}
	out_p = p + t * 0.02f; out_dir = t;
	return went;
}

// Add what a ray saw to a sum: `share` of it, tinted. A lamp seen in it goes in with the glow.
static inline void add_seen(const Colour<float>& seen, const Colour<float>& shine, float share, const Colour<float>& tint, Colour<float>& pixel, Colour<float>& glow)
{
	Colour<float>& into = seen.a != 0 ? glow : pixel;
	into.r += seen.r * share * tint.r; into.g += seen.g * share * tint.g; into.b += seen.b * share * tint.b;
	glow.r += shine.r * share * tint.r; glow.g += shine.g * share * tint.g; glow.b += shine.b * share * tint.b;
}
static inline float glass_mirror(float n, float c)		// how much glass reflects (Schlick); c = cosine of the angle it's met at
{
	const float f0 = (n - 1) / (n + 1), e = 1 - std::min(std::max(c, 0.0f), 1.0f);
	return f0 * f0 + (1 - f0 * f0) * e * e * e * e * e;
}
const float BAND_WEIGHT = 0.5f;		// one band of several: small enough to skip faint reflections of reflections
// All the bands of a ray that lands on glass, one at a time. way(index, p, dir) sends it through.
template<class Way> static void split_ray(const Way& way, int bands, const Material& mat, float dist, int depth, float weight, float share, const Colour<float>& tint, Colour<float>& pixel, Colour<float>& glow)
{
	for (int k = 0; k < bands; k++) {
		tl_band = k;
		Vec3 p, dir; way(index_of(mat), p, dir);
		Colour<float> seen = { 0,0,0,0 }, shine = { 0,0,0,0 }; const Colour<float>& c = g_band[k].share;
		trace_reflection(p, dir, nullptr, dist, depth, weight * share * BAND_WEIGHT, seen, shine);
		add_seen(seen, shine, share, { 0, tint.b * c.b, tint.g * c.g, tint.r * c.r }, pixel, glow);
	}
	tl_band = -1;
}
// A prism or a lens: what's reflected in it, and what's seen through it.
static void optic_shade(const Vec3& r, const Vec3& ii, const ZRay_Object* o, float dist, int depth, float weight, Colour<float>& pixel, Colour<float>& glow, const Lit* lit)
{
	const Optic& S = g_optics[o->optic]; const Material& mat = o->material;
	const Vec3 out = S.outwards(ii);
	const float mirror = glass_mirror(mat.glass, -r.dot(out)), clear = (1 - mirror) * 0.97f;
	if (lit && lit->through) add_seen(lit->through->pixel, lit->through->glow, clear, o->colour, pixel, glow);
	else if (weight * clear >= g_reflect_cutoff) {
		auto way = [&](float n, Vec3& p, Vec3& dir) { S.through(r, ii, out, n, p, dir); };
		if (const int bands = bands_of(mat); bands > 1) split_ray(way, bands, mat, dist, depth, weight, clear, o->colour, pixel, glow);
		else {
			Vec3 p, dir; way(index_of(mat), p, dir);
			Colour<float> seen = { 0,0,0,0 }, shine = { 0,0,0,0 };
			trace_reflection(p, dir, nullptr, dist, depth, weight * clear, seen, shine);
			add_seen(seen, shine, clear, o->colour, pixel, glow);
		}
	}
	if (mat.edge > 0) if (const float b = S.bevel(ii, 0.35f) * mat.edge; b > 0) { pixel.r += b; pixel.g += b; pixel.b += b * 1.1f; }
	if (lit && lit->mirrored) add_seen(lit->mirrored->pixel, lit->mirrored->glow, mirror, { 0,1,1,1 }, pixel, glow);
	else if (depth > 0 && weight * mirror >= g_reflect_cutoff) {
		Colour<float> seen = { 0,0,0,0 }, shine = { 0,0,0,0 };
		trace_reflection(ii + out * 0.01f, r - out * (2 * r.dot(out)), nullptr, dist, depth - 1, weight * mirror, seen, shine);
		add_seen(seen, shine, mirror, { 0,1,1,1 }, pixel, glow);
	}
}

// ---- Light on a fin ----
// Every lamp and its shadow, for every pixel of a big flipper, costs a lot, and light changes slowly across one. So it's
// worked out on a grid over the fin (along it, and round it by angle, so the sharp front edge gets its share of points),
// each point once a frame when something first needs it, and pixels blend between the four round them.
struct FinLight {
	static constexpr int ROUND = 28;
	int along = 0;
	struct Point { std::atomic<uint32_t> state{ 0 }; Colour<float> light, glow; };		// 2 * frame + 1: being worked out; + 2: ready
	std::unique_ptr<Point[]> at;
};
std::vector<FinLight> g_fin_light;		// one for each of g_fins

static void fin_light_point(ZRay_Object* o, int i, int j, float dist, Colour<float>& light, Colour<float>& glow);

static inline void fin_light(ZRay_Object* o, const Vec3& ii, float dist, Lit& out)
{
	const Fin& f = g_fins[o->fin]; const FinLight& G = g_fin_light[o->fin];
	float x, round; f.where(ii, x, round);
	x *= G.along - 1; round *= FinLight::ROUND;
	const int i = std::min(static_cast<int>(x), G.along - 2), j = static_cast<int>(round);
	const float a = x - i, b = round - j;
	out.light = out.glow = out.focused = out.kept = { 0,0,0,0 };
	for (int k = 0; k < 4; k++) {
		const float w = (k & 1 ? a : 1 - a) * (k & 2 ? b : 1 - b);
		if (w <= 0) continue;
		Colour<float> l, g; fin_light_point(o, i + (k & 1), (j + (k >> 1)) % FinLight::ROUND, dist, l, g);
		out.light.r += l.r * w; out.light.g += l.g * w; out.light.b += l.b * w;
		out.glow.r += g.r * w; out.glow.g += g.g * w; out.glow.b += g.b * w;
	}
	out.done = true;
}

bool g_option_through = true;			// diffuse transmission: leaves let light through (F10)
#include "scatter.h"

// The cliff's picture and its relief, side by side in memory: finding them costs far more than the sums do.
struct RockPic
{
	struct Texel { uint8_t r, g, b, pad; int8_t x, y, z, pad2; };
	std::vector<std::vector<Texel>> size; int N = 0;		// [0] is N x N, a power of two, and each after it half that
	// Texels next to each other either way are next to each other in memory: row by row, every row would land on the same
	// few lines of the processor's cache (it's a power of two wide) and push the last one out.
	uint32_t spread[2048] = {};		// a number with a gap after each bit
	void make(Texture& T)
	{
		derive_normals(T); build_normal_mips(T); build_colour_mips(T); size.clear(); N = T.bmWidth; if (T.bmHeight != N || N > 2048 || (N & (N - 1))) { SDL_Log("the cliff's picture has to be square, and a power of two across"); N = 0; return; }
		for (uint32_t i = 0; i < 2048; i++) { spread[i] = 0; for (int b = 0; b < 11; b++) spread[i] |= (i >> b & 1) << (2 * b); }
		for (size_t k = 0; k < std::min(T.colour_mips.size(), T.normal_mips.size()); k++) {
			std::vector<Texel> t(T.colour_mips[k].c.size());
			for (size_t i = 0; i < t.size(); i++) { const auto& c = T.colour_mips[k].c[i]; const auto& n = T.normal_mips[k].n[i]; const int W = T.colour_mips[k].W; t[spread[i % W] | spread[i / W] << 1] = { c.r, c.g, c.b, 0, n.x, n.y, n.z, 0 }; }
			size.push_back(std::move(t));
		}
	}
	static int down(float x) { const int i = static_cast<int>(x); return i - (x < static_cast<float>(i)); }		// floor
	const Texel& at(int k, float u, float v) const { const int n = N >> k; return size[k][spread[down(u * n) & (n - 1)] | spread[down(v * n) & (n - 1)] << 1]; }		// it repeats
} g_rock_pic;
// It's laid on from the front, the side and above, each as much as the rock faces that way, so nothing's stretched. And
// again, much bigger, so it doesn't look like tiles. n: out of the rock. lean: what to take from the normal.
static inline Colour<float> rock_look(const Vec3& p, const Vec3& n, float dist, float green, Vec3& lean)
{
	const float k = 1 / Ground::ROCK_SIZE, texels = dist / std::fabs(static_cast<float>(gro_eye)) * g_rock_pic.N * k, B = 0.23f;
	float w[3] = { std::fabs(n.z), std::fabs(n.x), std::fabs(n.y) }, sum = 0; const float most = std::max(w[0], std::max(w[1], w[2]));
	for (float& q : w) { q = std::max(q - most + 0.2f, 0.0f); q *= q; sum += q; }
	const float at[3][2] = { { p.x * k, p.y * k }, { p.z * k + 0.37f, p.y * k }, { p.x * k, p.z * k } };
	const int last = static_cast<int>(g_rock_pic.size.size()) - 1; const float level = std::min(texels > 1 ? rough_log2(texels) : 0.0f, static_cast<float>(last)), f = level - static_cast<int>(level);
	const int fine = static_cast<int>(level), next = std::min(fine + 1, last), big = std::max(static_cast<int>(level - 1.6f), 0);		// blended between two sizes. For the big one the nearest will do
	Colour<float> c = { 0,0,0,0 }; lean = { 0,0,0 };
	for (int i = 0; i < 3; i++) {
		if (w[i] <= 0) continue;
		const float q = w[i] / sum, u = at[i][0], v = at[i][1];
		const RockPic::Texel& s = g_rock_pic.at(fine, u, v), & t = g_rock_pic.at(next, u, v), & b = g_rock_pic.at(big, u * B, v * B);
		const float m = q * (1.0f / (255 * 255)), g = 1.5f * q / 127, h = 1 - f;
		c.r += (s.r * h + t.r * f) * b.r * m; c.g += (s.g * h + t.g * f) * b.g * m; c.b += (s.b * h + t.b * f) * b.b * m;
		const float x = (s.x * h + t.x * f + b.x) * g, y = (s.y * h + t.y * f + b.y) * g;
		if (i == 0) { lean.x += x; lean.y += y; } else if (i == 1) { lean.z += x; lean.y += y; } else { lean.x += x; lean.z += y; }
	}
	c.r *= 1.5f * g_ground.tone.x; c.g *= 1.5f * g_ground.tone.y; c.b *= 1.5f * g_ground.tone.z;
	if (const Texture& T = *g_textures[g_ground.object->SurfaceTexture]; green > 0.02f && !T.colour_mips.empty()) {
		const Colour<float> g = T.get_blended(p.x / 200, p.z / 200, dist / std::fabs(static_cast<float>(gro_eye)) * T.bmWidth / 200);
		c.r += (g.r / 255 - c.r) * green; c.g += (g.g / 255 - c.g) * green; c.b += (g.b / 255 - c.b) * green;
	}
	return c;
}

// Rock lit by the sun and the sky and nothing else, which is nearly all of it: the same sums as shade() does, without all it
// has to ask on the way. False: something else lights it too, so it's for shade() after all.
static inline bool shade_rock(const Vec3& ii, const Ground::Rock& k, const Colour<float>& c, const Vec3& lean, float dist, const Material& mat, Colour<float>& pixel)
{
	if (!g_option_lighting || !g_option_textures || !g_option_ambient || !g_option_shadows || g_ground.restless || mat.specular > 0 || mat.reflect > 0) return false;
	const Light* sun = nullptr; z_size_t at = 0, li = 0;
	for (auto* L : g_lights_active) {
		if (L->Type == 3) { sun = L; at = li; }
		else if (!L->stays_in && !(L->reach > 0 && Vec3(ii - L->s).dot(ii - L->s) >= L->reach * L->reach)) return false;
		li++;
	}
	const Vec3 nrm = g_option_bump ? (k.up * -1 - lean).unitary() : k.up * -1; const float above = 0.5f + 0.5f * nrm.y;
	Colour<float> t = { 0, g_day_below.b + (g_day_above.b - g_day_below.b) * above, g_day_below.g + (g_day_above.g - g_day_below.g) * above, g_day_below.r + (g_day_above.r - g_day_below.r) * above };
	if (sun) if (float F = -nrm.dot(g_sun); F > 0) {
		F *= k.cut ? (g_ground.sunlit(ii, k.up) ? 1.0f : 0.0f) : g_ground.sun_on(k);
		if (F > 0 && g_ground.behind_things(ii, g_sun, g_light_shadowers[at].lamp / SUN_FAR)) { const Vec3 way = ii - sun->s; F *= std::min(light_visible(sun, at, way, way.length(), g_ground.object, ii.z, ii.x), 1.0f); }
		t.r += sun->colour.r * F; t.g += sun->colour.g * F; t.b += sun->colour.b * F;
	}
	const Colour<float>& paint = g_ground.object->colour;
	pixel.r += t.r * k.tint * c.r * paint.r; pixel.g += t.g * k.tint * c.g * paint.g; pixel.b += t.b * k.tint * c.b * paint.b;
	return true;
}

static inline void shade(const Vec3& r, const Vec3& ii, ZRay_Object* MyFace, float bestU, float bestV, float dist, int depth, float weight, const PixelPos* px, Colour<float>& pixel, Colour<float>& glow, const Lit* lit = nullptr, Lit* want = nullptr)
{
	Lit fin_lit;
	if (MyFace->fin >= 0 && !want && !(lit && lit->done) && g_option_lighting && MyFace->casts_shadows) { fin_light(MyFace, ii, dist, fin_lit); lit = &fin_lit; }
	Ground::Rock rock; Colour<float> rock_c = { 0,0,0,0 }; Vec3 rock_lean = { 0,0,0 };		// the cliff
	if (MyFace->pType == 3 && g_ground.cliff.on) {
		if (!g_ground.carved_at(ii, gtl_land_tri, rock)) rock = g_ground.rock_at(ii, gtl_land_tri);
		if (rock.on) { rock_c = rock_look(ii, rock.up, dist, rock.green, rock_lean); if (rock.cut) rock_lean = rock_lean * 0.45f; }
		if (rock.on && shade_rock(ii, rock, rock_c, rock_lean, dist, MyFace->material, pixel)) return;
	}
	bool strut = false;		// on a geodesic dome's frame
	if (MyFace->tank >= 0 && MyFace->tank_part != TANK_FLOOR) { tank_surface(r, ii, MyFace, dist, depth, weight, pixel, glow); return; }
	if (MyFace->material.screen == 2) {		// a window onto space at warp: what's seen depends only on which way you look
		float R, G, B; const Vec3 d = r.unitary();
		ship::warp_colour(d.x, d.y, d.z, g_ship.ahead.x, g_ship.ahead.y, g_ship.ahead.z, g_anim_t, R, G, B);
		glow.r += R; glow.g += G; glow.b += B; pixel.a = 1;
		return;
	}
	if (MyFace->material.glass > 0 && MyFace->pType == 1) {		// a thin pane of glass: see straight through it, darkened by its colour, plus a reflection that's faint face on and strong at a glance (Schlick)
		const float g = MyFace->material.glass, f0 = (g - 1) / (g + 1), e = 1 - std::min(std::max(r.dot(MyFace->nu), 0.0f), 1.0f);
		const float mirror = f0 * f0 + (1 - f0 * f0) * e * e * e * e * e, clear = 1 - mirror;
		auto add = [&](const Vec3& p, const Vec3& dir, int left, float share, const Colour<float>& tint) {
			Colour<float> seen = { 0,0,0,0 }, shine = { 0,0,0,0 };
			trace_reflection(p, dir, nullptr, dist, left, weight * share, seen, shine);
			Colour<float>& into = seen.a != 0 ? glow : pixel;
			into.r += seen.r * share * tint.r; into.g += seen.g * share * tint.g; into.b += seen.b * share * tint.b;
			glow.r += shine.r * share * tint.r; glow.g += shine.g * share * tint.g; glow.b += shine.b * share * tint.b;
		};
		if (weight * clear >= g_reflect_cutoff && MyFace->material.backed <= 0) {		// looking through doesn't use up a bounce
			if (is_dynamic_object(MyFace) && g_box_idx != NONE) {		// the spinning cube: solid glass, so the light bends going in and coming out
				Vec3 dir, p; const float d = glass_cube(r, ii, MyFace, g, p, dir);
				add(p, dir, depth, clear, MyFace->colour);
				(void)d;
			}
			else add(ii + r * 0.05f, r, depth, clear, MyFace->colour);
		}
		// Glass with nothing behind it, in a hall of it, would show reflections of reflections: one is enough
		if (depth > 0 && weight * mirror >= g_reflect_cutoff) add(ii, r - MyFace->nu * (2 * r.dot(MyFace->nu)), MyFace->material.backed > 0 ? 0 : depth - 1, mirror, { 0, 1, 1, 1 });
		return;
	}
	if (MyFace->optic >= 0) { optic_shade(r, ii, MyFace, dist, depth, weight, pixel, glow, lit); return; }
	Colour<float> tpixel = { 0.0f,0.0f,0.0f,0.0f };
	const Colour<float> was = pixel, was_glow = glow;	// before this surface adds to them
	const Material& mat = MyFace->material;
	const bool shiny = g_option_specular && mat.specular > 0, glass = mat.glass > 0 && MyFace->pType == 2;
	const SmoothMesh::Skin* skin = MyFace->smooth >= 0 && !g_smooth[MyFace->smooth]->skins.empty() ? &g_smooth[MyFace->smooth]->skin_of(bestU) : nullptr;		// one from a file has its own colours
	const Colour<float>& paint = skin ? skin->colour : MyFace->colour;
	Colour<float> kept = { 0,0,0,0 };		// see Lit
	Colour<float> focused = { 0,0,0,0 };	// light squeezed together by glass: added with the shine, or it would darken the room

	if (lit && lit->done) { tpixel = lit->light; glow.r += lit->glow.r; glow.g += lit->glow.g; glow.b += lit->glow.b; focused = lit->focused; kept = lit->kept; }	// worked out already, 8 pixels at a time
	else if (mat.scatter > 0 && MyFace->smooth >= 0 && g_option_scatter && g_option_lighting) scatter_shade(r, ii, MyFace, bestU, bestV, tpixel, glow);
	else if (g_option_lighting && MyFace->casts_shadows)
	{
		Vec3 sphere_n;
		float tint = 1;
		if (MyFace->pType == 2) sphere_n = ball_normal(MyFace, ii, bestU, bestV, &strut);
		else if (MyFace->pType == 3) { if (rock.on) { sphere_n = -rock.up; tint = rock.tint; } else sphere_n = -g_ground.up_at(ii, tint); }
		const Vec3& face_n = MyFace->pType == 1 ? MyFace->nu : sphere_n;
		// Normal map: tilt the normal used for brightness. Only planes, and only the lighting: shadow rays
		// and everything to do with the real shape keep the true normal.
		Vec3 nrm = face_n;
		const bool bumpy = g_option_bump && mat.bump != 0 && MyFace->pType <= 2 && MyFace->SurfaceTexture != -1 && !g_textures[MyFace->SurfaceTexture]->normal_mips.empty();
		if (bumpy && MyFace->tube >= 0) {		// a cylinder: across the texture is along it, down is round it
			Texture& T = *g_textures[MyFace->SurfaceTexture];
			const Vec3 tu = g_tubes[MyFace->tube].along_at(face_n), tv = (face_n * -1).cross_product(tu) * -1;
			const float slant = std::max(std::fabs(r.dot(face_n)), 0.02f);
			const Vec3 t = T.get_normal(bestU * MyFace->SurfaceMultW + MyFace->SurfaceStartW, bestV * MyFace->SurfaceMultH + MyFace->SurfaceStartH, dist / std::fabs(static_cast<float>(gro_eye)) * T.bmWidth * std::fabs(MyFace->SurfaceMultW) / MyFace->dA_len / std::sqrt(slant));
			nrm = (face_n * t.z - tu * (mat.bump * t.x) - tv * (mat.bump * t.y)).unitary();
		}
		else if (bumpy && MyFace->pType == 2) {		// a ball: the texture's across is round it, its down is pole to pole (see sphere_uv)
			Texture& T = *g_textures[MyFace->SurfaceTexture];
			const Vec3 q = sphere_n * -1;		// outwards
			const float ring = std::max(std::sqrt(q.x * q.x + q.z * q.z), 1e-4f);
			const Vec3 tu = { -q.z / ring, 0, q.x / ring }, tv = { q.x * q.y / ring, -ring, q.z * q.y / ring };
			const float slant = std::max(std::fabs(r.dot(face_n)), 0.02f);
			const float texels = dist / std::fabs(static_cast<float>(gro_eye)) * T.bmWidth * std::fabs(MyFace->SurfaceMultW) / (2 * Pi * std::sqrt(MyFace->radius_squared)) / std::sqrt(slant);
			Vec3 t = T.get_normal(bestU * MyFace->SurfaceMultW + MyFace->SurfaceStartW, bestV * MyFace->SurfaceMultH + MyFace->SurfaceStartH, texels);
			nrm = (face_n * t.z - tu * (mat.bump * t.x) - tv * (mat.bump * t.y)).unitary();
		}
		else if (bumpy) {
			Texture& T = *g_textures[MyFace->SurfaceTexture];
			// Texels per screen pixel: the pixel's width out at this distance, stretched when the wall is seen at
			// a shallow angle (square root: a compromise, as it's only stretched one way).
			float slant = std::max(std::fabs(r.dot(face_n)), 0.02f);
			float texels = dist / std::fabs(static_cast<float>(gro_eye)) * T.bmWidth * std::fabs(MyFace->SurfaceMultW) / MyFace->dA_len / std::sqrt(slant);
			Vec3 t = T.get_normal(bestU * MyFace->SurfaceMultW + MyFace->SurfaceStartW, bestV * MyFace->SurfaceMultH + MyFace->SurfaceStartH, texels);
			float a = mat.bump * (MyFace->SurfaceMultW < 0 ? -t.x : t.x), b = mat.bump * (MyFace->SurfaceMultH < 0 ? -t.y : t.y);
			// face_n points into the surface (see the light test below), so the tilt is subtracted.
			nrm = (face_n * t.z - MyFace->dAu * a - MyFace->dBu * b).unitary();
		}
		if (rock.on && g_option_bump) nrm = (face_n - rock_lean).unitary();
		float far_u = 0, far_v = 0;		// a leaf: light on its other side comes through
		const bool leaf = g_option_through && skin && skin->sheet && mat.through[1] > 0 && g_smooth[MyFace->smooth]->other_side(bestU, bestV, far_u, far_v);
		z_size_t li = 0;
		const uint8_t* near_it = MyFace->smooth >= 0 ? g_smooth[MyFace->smooth]->clear.data() : nullptr;
		for (auto* MyLS : g_lights_active)
		{
			if (near_it && near_it[li] == 2) { li++; continue; }
			if (MyLS->kept_in >= 0 && MyFace->room >= 0 && MyFace->room != MyLS->kept_in) { li++; continue; }
			if (g_ground.on && (MyFace->indoors ? MyLS->Type == 3 && sun_shut_out(ii, g_light_shadowers[li].lamp / SUN_FAR) : MyLS->stays_in)) { li++; continue; }	// can't get through the tunnel mouth
			Vec3 s_minus_ii = ii - MyLS->s;
			if (MyLS->reach > 0 && s_minus_ii.dot(s_minus_ii) >= MyLS->reach * MyLS->reach) { li++; continue; }	// a glowing panel too far off
			float len = s_minus_ii.length();
			float inv = 1.0f / len;
			float F = MyLS->reach > 0 ? panel_light(*MyLS, s_minus_ii, len) : 1;
			if (MyLS->Type == 2)
			{
				Vec3 ld = MyLS->s - MyLS->direction; const float fade = F;
				F = -ld.dot(s_minus_ii) * inv / ld.length();
				if ((F >= 1 - MyLS->Cone) && (F <= 1)) {
					if (F <= 1 - (MyLS->FuzFactor * MyLS->Cone))
						F = (F - (1 - MyLS->Cone)) / ((1 - (MyLS->FuzFactor * MyLS->Cone)) - (1 - MyLS->Cone));
					else F = 1;
					F *= fade;
				} else F = 0;
			}
			if (bumpy && face_n.dot(s_minus_ii) <= 0) F = 0;	// light is behind the surface, however it's tilted
			if (F > 0) {
				float facing = nrm.dot(s_minus_ii) * inv;	// nrm is unit length
				if (mat.upright > 0 && facing > 0) facing += (std::sqrt(facing) - facing) * mat.upright;
				F *= facing;
			}
			if (leaf && F < 0) {
				F = -F; if (g_option_shadows) F *= std::min(light_visible(MyLS, li, s_minus_ii, len, MyFace, far_u, far_v), 1.0f);
				tpixel.r += MyLS->colour.r * F * mat.through[0]; tpixel.g += MyLS->colour.g * F * mat.through[1]; tpixel.b += MyLS->colour.b * F * mat.through[2];
				li++; continue;
			}
			if (F > 0 && F <= 1)
			{
				if (MyFace->pType == 3 && MyLS->Type == 3 && g_option_shadows) F *= rock.cut ? (g_ground.sunlit(ii, rock.up) ? 1.0f : 0.0f) : rock.on ? g_ground.sun_on(rock) : g_ground.cliff.on && dist < 2500 ? (g_ground.sunlit(ii, { 0,-1,0 }) ? 1.0f : 0.0f) : g_ground.sun_at(ii.x, ii.z);
				if (g_option_shadows && F > 0) {
					// Most of the land and the cliff isn't behind anything: then there's nothing to go through.
					float vis = MyFace->pType == 3 && MyLS->Type == 3 && !g_ground.restless && !g_ground.behind_things(ii, g_sun, g_light_shadowers[li].lamp / len) ? 1.0f : light_visible(MyLS, li, s_minus_ii, len, MyFace, bestU, bestV);
					if (vis > 1) {
						const float k = F * (vis - 1);
						focused.r += MyLS->colour.r * k; focused.g += MyLS->colour.g * k; focused.b += MyLS->colour.b * k;
						vis = 1;
					}
					F *= vis;
					if (MyFace->sign >= 0 && F > 0) {
						const float q = F * g_signs[MyFace->sign].shade_at(MyLS - g_lights.data(), bestU, bestV);
						kept.r += MyLS->colour.r * q; kept.g += MyLS->colour.g * q; kept.b += MyLS->colour.b * q;
						F -= q;
					}
				}
				if (F > 0)
				{
					const Colour<float> lc = MyFace->tank >= 0 && MyLS->Type == 3 ? tank_sun(MyFace, ii, MyLS->colour) : MyLS->colour;
					tpixel.r += lc.r * F;
					tpixel.g += lc.g * F;
					tpixel.b += lc.b * F;
					if (shiny) {
						// Blinn-Phong: brightest where the normal lies halfway between the light and the eye.
						// nrm, r and s_minus_ii all point away from the viewer's side, so the signs cancel.
						Vec3 h = s_minus_ii * inv + r;
						float nh = nrm.dot(h);
						if (nh > 0) {
							float k = mat.specular * (skin ? skin->shine : 1) * F * ipow(nh / h.length(), mat.shininess);
							glow.r += MyLS->colour.r * k;
							glow.g += MyLS->colour.g * k;
							glow.b += MyLS->colour.b * k;
						}
					}
				}
			}
			li++;
		}
		if (g_option_ambient && !glass) {
			float above = 0.5f + 0.5f * nrm.y, k = g_option_ao ? openness(MyFace, ii, -face_n, bestU, bestV) : 1.0f;	// y points down, and nrm into the surface
			const float day = !g_ground.on ? 0 : MyFace->indoors ? g_ground.daylight(ii.z) : 1;
			float plain = 1;
			if (Rgb4 b; day < 1 && g_bounce_on && bounced(MyFace, bestU, bestV, nrm, b)) {
				const float q = (g_option_ao ? movers_open(MyFace, ii, -face_n) : 1.0f) * (1 - day) * nrm.dot(face_n);
				tpixel.r += q * b.c[0]; tpixel.g += q * b.c[1]; tpixel.b += q * b.c[2];
				plain = g_bounce_ambient;
			}
			if (day < 1) {
				const float room = k * (1 - day) * plain;
				tpixel.r += room * (g_ambient_below.r + (g_ambient_above.r - g_ambient_below.r) * above);
				tpixel.g += room * (g_ambient_below.g + (g_ambient_above.g - g_ambient_below.g) * above);
				tpixel.b += room * (g_ambient_below.b + (g_ambient_above.b - g_ambient_below.b) * above);
			}
			if (day > 0) {
				tpixel.r += k * day * (g_day_below.r + (g_day_above.r - g_day_below.r) * above);
				tpixel.g += k * day * (g_day_below.g + (g_day_above.g - g_day_below.g) * above);
				tpixel.b += k * day * (g_day_below.b + (g_day_above.b - g_day_below.b) * above);
				if (leaf) {		// and the sky on its other side
					const float q = day * (g_option_ao ? openness(MyFace, ii, face_n, far_u, far_v) : 1.0f), up = 1 - above;
					tpixel.r += q * mat.through[0] * (g_day_below.r + (g_day_above.r - g_day_below.r) * up);
					tpixel.g += q * mat.through[1] * (g_day_below.g + (g_day_above.g - g_day_below.g) * up);
					tpixel.b += q * mat.through[2] * (g_day_below.b + (g_day_above.b - g_day_below.b) * up);
				}
			}
		}
		if (tint != 1) { tpixel.r *= tint; tpixel.g *= tint; tpixel.b *= tint; }
	}
	else { tpixel.r = 1; tpixel.g = 1; tpixel.b = 1; }
	if (want) { want->light = tpixel; want->glow = glow; return; }		// only the light on it (see fin_light)

	// Glass: see through it, plus a reflection that's faint face on and strong at the rim (Fresnel, by
	// Schlick's formula). Looking through doesn't use up a bounce. What it costs is `weight`, which always shrinks.
	if (glass)
	{
		const Vec3 out = (ii - MyFace->s).unitary();
		const float f0 = (mat.glass - 1) / (mat.glass + 1), e = 1 - std::min(std::max(-r.dot(out), 0.0f), 1.0f);
		const float mirror = f0 * f0 + (1 - f0 * f0) * e * e * e * e * e, clear = (1 - mirror) * 0.97f;
		auto add = [&](const Vec3& p, const Vec3& dir, float d, int left, float share, const Colour<float>& tint, const FogPixel* known) {
			Colour<float> seen = { 0,0,0,0 }, shine = { 0,0,0,0 };
			if (known) { seen = known->pixel; shine = known->glow; }
			else trace_reflection(p, dir, nullptr, d, left, weight * share, seen, shine);
			Colour<float>& into = seen.a != 0 ? glow : pixel;
			into.r += seen.r * share * tint.r; into.g += seen.g * share * tint.g; into.b += seen.b * share * tint.b;
			glow.r += shine.r * share * tint.r; glow.g += shine.g * share * tint.g; glow.b += shine.b * share * tint.b;
		};
		if (weight * clear >= g_reflect_cutoff) {
			Vec3 p, dir;
			const float R = std::sqrt(MyFace->radius_squared), inside = through_glass(r, out, R, index_of(mat), MyFace, ii, p, dir);
			if (const int bands = bands_of(mat); bands > 1 && !(lit && lit->through))
				split_ray([&](float n, Vec3& at, Vec3& to) { through_glass(r, out, R, n, MyFace, ii, at, to); }, bands, mat, dist + inside, depth, weight, clear, MyFace->colour, pixel, glow);
			else add(p, dir, dist + inside, depth, clear, MyFace->colour, lit ? lit->through : nullptr);
		}
		if (depth > 0 && weight * mirror >= g_reflect_cutoff) add(ii, r + out * (-2 * r.dot(out)), dist, depth - 1, mirror, { 1,1,1,1 }, lit ? lit->mirrored : nullptr);
		return;
	}

	// Reflection: mix in what a ray bounced off the surface sees. The surface's own colour fades to make
	// room, so a perfect mirror has none left.
	if (mat.reflect > 0 && !strut && depth > 0 && weight * mat.reflect >= g_reflect_cutoff)
	{
		Vec3 n = MyFace->pType == 2 ? ball_normal(MyFace, ii, bestU, bestV) : MyFace->nu;
		Colour<float> seen = { 0,0,0,0 }, shine = { 0,0,0,0 };
		const int v = px ? g_mirror_view_of[obj_id(MyFace)] : -1;
		const bool faint = v >= 0 && px->grid && mat.reflect < 0.5f && !g_option_reflect_full;
		if (lit && lit->mirrored) { seen = lit->mirrored->pixel; shine = lit->mirrored->glow; }		// done already (see mirror_layer)
		else if (!px && mat.rough > 0 && g_option_rough && g_use_simd) seen = rough_round(MyFace, (r - n * (2 * r.dot(n))).unitary());
		else if (!(faint && blend_reflection(*px, MyFace, g_mirror_views[v], depth - 1, weight * mat.reflect, seen, shine)))
			trace_reflection(ii, r - n * (2 * r.dot(n)), v >= 0 ? &g_mirror_views[v] : nullptr, dist, depth - 1, weight * mat.reflect, seen, shine);
		if (mat.metal) {		// gold reflects gold
			const Colour<float>& m = paint;
			seen.r *= m.r; seen.g *= m.g; seen.b *= m.b; shine.r *= m.r; shine.g *= m.g; shine.b *= m.b;
		}
		// A reflected lamp (a = 1) is bright like a highlight, so it goes in with the shine.
		Colour<float>& into = seen.a != 0 ? glow : pixel;
		into.r += seen.r * mat.reflect; into.g += seen.g * mat.reflect; into.b += seen.b * mat.reflect;
		glow.r += shine.r * mat.reflect; glow.g += shine.g * mat.reflect; glow.b += shine.b * mat.reflect;
		const float keep = 1 - mat.reflect;
		tpixel.r *= keep; tpixel.g *= keep; tpixel.b *= keep;
	}

	Colour<float> own = paint;		// the surface's own colour here
	BYTE texel_a = 255;						// and the texture's alpha there (a starship screen's blinkers)
	if ((skin ? skin->picture != nullptr : MyFace->SurfaceTexture != -1) && g_option_textures)
	{
		Colour<float> pXColor;
		if (skin) {
			const float slant = std::max(std::fabs(r.dot(ball_normal(MyFace, ii, bestU, bestV))), 0.05f);
			const Colour<BYTE> c = g_smooth[MyFace->smooth]->texel(bestU, bestV, dist / std::fabs(static_cast<float>(gro_eye)) / std::sqrt(slant));
			pXColor = { 0, static_cast<float>(c.b), static_cast<float>(c.g), static_cast<float>(c.r) };
		}
		else if (rock.on) pXColor = { 0, rock_c.b * 255, rock_c.g * 255, rock_c.r * 255 };
		else if (Texture& T = *g_textures[MyFace->SurfaceTexture]; mat.blend && !T.colour_mips.empty()) {
			const Vec3 n = MyFace->tube >= 0 ? g_tubes[MyFace->tube].inwards(ii) : MyFace->pType == 2 ? (MyFace->s - ii).unitary() : MyFace->nu;
			const float slant = std::max(std::fabs(r.dot(n)), 0.0005f);
			pXColor = T.get_blended(bestU * MyFace->SurfaceMultW + MyFace->SurfaceStartW, bestV * MyFace->SurfaceMultH + MyFace->SurfaceStartH, dist / std::fabs(static_cast<float>(gro_eye)) * T.bmWidth * std::fabs(MyFace->SurfaceMultW) / MyFace->dA_len / std::sqrt(slant));
		}
		else {
			const float U = bestU * MyFace->SurfaceMultW + MyFace->SurfaceStartW, V = bestV * MyFace->SurfaceMultH + MyFace->SurfaceStartH;
			const bool sized = (MyFace->pType == 1 || MyFace->tube >= 0) && !T.colour_mips.empty();
			const Colour<BYTE> c = lit && lit->texel ? *lit->texel : sized ? T.get_sized(U, V, dist / std::fabs(static_cast<float>(gro_eye)) * std::min(T.bmWidth * std::fabs(MyFace->SurfaceMultW) / MyFace->dA_len, T.bmHeight * std::fabs(MyFace->SurfaceMultH) / MyFace->dB_len))
				: T.get_pixel(long((bestU * MyFace->SurfaceMultW + MyFace->SurfaceStartW) * T.bmWidth), long((bestV * MyFace->SurfaceMultH + MyFace->SurfaceStartH) * T.bmHeight));
			pXColor = { 0, static_cast<float>(c.b), static_cast<float>(c.g), static_cast<float>(c.r) };
			texel_a = c.a;
		}
		const float k = 1.0f / 255;
		pixel.r += tpixel.r * (pXColor.r * k * paint.r);
		pixel.g += tpixel.g * (pXColor.g * k * paint.g);
		pixel.b += tpixel.b * (pXColor.b * k * paint.b);
		const float lit = k * (1 - mat.reflect);
		glow.r += focused.r * pXColor.r * lit * paint.r;
		glow.g += focused.g * pXColor.g * lit * paint.g;
		glow.b += focused.b * pXColor.b * lit * paint.b;
		own.r *= pXColor.r * k; own.g *= pXColor.g * k; own.b *= pXColor.b * k;
	}
	else if (strut) {		// the frame: plain pale metal
		pixel.r += tpixel.r * 0.8f; pixel.g += tpixel.g * 0.8f; pixel.b += tpixel.b * 0.82f;
	}
	else {
		pixel.r += tpixel.r * paint.r;
		pixel.g += tpixel.g * paint.g;
		pixel.b += tpixel.b * paint.b;
		glow.r += focused.r * paint.r;
		glow.g += focused.g * paint.g;
		glow.b += focused.b * paint.b;
	}
	// Light of its own goes in with the shine, so it never shows pink.
	const bool shining = g_option_glow && g_option_lighting;
	if (shining && skin && skin->emit > 0) { glow.r += own.r * skin->emit; glow.g += own.g * skin->emit; glow.b += own.b * skin->emit; }
	if (shining && mat.emit > 0) {
		const float e = mat.screen == 1 ? mat.emit * ship::blink(texel_a, g_anim_t) : mat.emit;
		glow.r += own.r * e; glow.g += own.g * e; glow.b += own.b * e;
	}
	if (MyFace->trim && g_trim.on && MyFace->indoors && ii.y > g_trim.floor - g_trim.high - 0.5f) {		// the glowing strip at the foot of the wall, its top edge soft
		const float k = std::min((ii.y - (g_trim.floor - g_trim.high - 0.5f)) * 2, 1.0f) * (g_ground.on ? 1 - g_ground.daylight(ii.z) : 1.0f);		// it fades out towards the way in, where there's daylight to see by
		pixel.r *= 1 - k; pixel.g *= 1 - k; pixel.b *= 1 - k;
		glow.r += g_trim.colour.r * k; glow.g += g_trim.colour.g * k; glow.b += g_trim.colour.b * k;
	}
	if (MyFace->sign >= 0) draw_sign(g_signs[MyFace->sign], *MyFace, r, bestU, bestV, dist, shining, own, { 0, tpixel.b + kept.b, tpixel.g + kept.g, tpixel.r + kept.r }, was, was_glow, pixel, glow);
	if (!MyFace->casts_shadows) pixel.a = 1;
}

static void fin_light_point(ZRay_Object* o, int i, int j, float dist, Colour<float>& light, Colour<float>& glow)
{
	const FinLight& G = g_fin_light[o->fin]; FinLight::Point& P = G.at[static_cast<size_t>(i) * FinLight::ROUND + j];
	const uint32_t busy = 2 * g_fin_frame + 1, ready = busy + 1;
	uint32_t st = P.state.load(std::memory_order_acquire);
	if (st == ready) { light = P.light; glow = P.glow; return; }
	const Vec3 p = g_fins[o->fin].point(std::min(i / (G.along - 1.0f), 0.995f), j / static_cast<float>(FinLight::ROUND));
	Lit l; Colour<float> a = { 0,0,0,0 }, b = { 0,0,0,0 };
	shade((p - g_camera.fp).unitary(), p, o, 0, 0, dist, 0, 1, nullptr, a, b, nullptr, &l);
	light = l.light; glow = l.glow;
	if (st != busy && P.state.compare_exchange_strong(st, busy)) { P.light = light; P.glow = glow; P.state.store(ready, std::memory_order_release); }	// if another thread is at it, just use ours
}

#ifdef ZRAY_SIMD
// The lighting half of shade(), for up to ZRAY_SIMD pixels that all see the same wall. Same sums in the same order,
// so the same picture. The awkward pixels (at the edge of a shadow, or with the box or a ball near the line to the
// lamp) are found 8 at a time, and then each is done on its own by light_visible().
ZRAY_FN static void light_wide(ZRay_Object* face, int n, EyeHit* const* h, Lit* out)
{
	const int W = ZRAY_SIMD;
	struct Row { alignas(64) float v[ZRAY_SIMD]; };
	const Material& mat = face->material;
	const Vec3 fn = face->nu;
	const vf zero = vset(0), one = vset(1);
	Row ax, ay, az, aR, X, Y, Z;
	for (int k = 0; k < W; k++) { const EyeHit& e = *h[std::min(k, n - 1)]; ax.v[k] = e.r.x; ay.v[k] = e.r.y; az.v[k] = e.r.z; aR.v[k] = e.dist; X.v[k] = e.p.x; Y.v[k] = e.p.y; Z.v[k] = e.p.z; }
	const vf rx = vld(ax.v), ry = vld(ay.v), rz = vld(az.v), R = vld(aR.v);
	const vf px = vld(X.v), py = vld(Y.v), pz = vld(Z.v);
	// The box round these points, so a glowing panel that can't reach any of them is skipped before any sums.
	float lo[3] = { X.v[0], Y.v[0], Z.v[0] }, hi[3] = { X.v[0], Y.v[0], Z.v[0] };
	for (int k = 1; k < n; k++) { lo[0] = std::min(lo[0], X.v[k]); hi[0] = std::max(hi[0], X.v[k]); lo[1] = std::min(lo[1], Y.v[k]); hi[1] = std::max(hi[1], Y.v[k]); lo[2] = std::min(lo[2], Z.v[k]); hi[2] = std::max(hi[2], Z.v[k]); }
	auto out_of_reach = [&](const Light& L) {
		const float dx = std::max(std::max(lo[0] - L.s.x, L.s.x - hi[0]), 0.0f), dy = std::max(std::max(lo[1] - L.s.y, L.s.y - hi[1]), 0.0f), dz = std::max(std::max(lo[2] - L.s.z, L.s.z - hi[2]), 0.0f);
		return dx * dx + dy * dy + dz * dz >= L.reach * L.reach;
	};

	// Where in the texture. Finding the colour now, and only reading it in shade(), gives the memory time to arrive.
	Row tu, tv;
	const vf away = vdiv(R, vset(std::fabs(static_cast<float>(gro_eye))));
	if (face->SurfaceTexture != -1) {
		for (int k = 0; k < W; k++) { const EyeHit& e = *h[std::min(k, n - 1)]; tu.v[k] = e.u; tv.v[k] = e.v; }
		vf u = vadd(vmul(vld(tu.v), vset(face->SurfaceMultW)), vset(face->SurfaceStartW)), v = vadd(vmul(vld(tv.v), vset(face->SurfaceMultH)), vset(face->SurfaceStartH));
		vst(tu.v, vsub(u, vfloor(u))); vst(tv.v, vsub(v, vfloor(v)));
		const Texture& T = *g_textures[face->SurfaceTexture];
		if (g_option_textures && !mat.blend && !T.colour_mips.empty()) {
			Row size; vst(size.v, vmul(away, vset(std::min(T.bmWidth * std::fabs(face->SurfaceMultW) / face->dA_len, T.bmHeight * std::fabs(face->SurfaceMultH) / face->dB_len))));
			for (int k = 0; k < n; k++) { out[k].texel = T.find_sized(tu.v[k], tv.v[k], size.v[k]); _mm_prefetch(reinterpret_cast<const char*>(out[k].texel), _MM_HINT_T0); }
		}
	}

	vf nx = vset(fn.x), ny = vset(fn.y), nz = vset(fn.z);
	const bool bumpy = g_option_bump && mat.bump != 0 && face->SurfaceTexture != -1 && !g_textures[face->SurfaceTexture]->normal_mips.empty();
	if (bumpy) {
		const Texture& T = *g_textures[face->SurfaceTexture];
		const vf d = vadd(vadd(vmul(rx, nx), vmul(ry, ny)), vmul(rz, nz)), slant = vmax(vmax(d, vsub(zero, d)), vset(0.02f));
		Row tex, ta, tb, tz;
		vst(tex.v, vdiv(vdiv(vmul(vmul(away, vset(T.bmWidth)), vset(std::fabs(face->SurfaceMultW))), vset(face->dA_len)), vsqrt(slant)));
		for (int k = 0; k < W; k++) {
			const Vec3 t = T.find_normal(tu.v[k], tv.v[k], tex.v[k]);
			ta.v[k] = face->SurfaceMultW < 0 ? -t.x : t.x; tb.v[k] = face->SurfaceMultH < 0 ? -t.y : t.y; tz.v[k] = t.z;
		}
		const vf a = vmul(vset(mat.bump), vld(ta.v)), b = vmul(vset(mat.bump), vld(tb.v)), c = vld(tz.v);
		const Vec3& A = face->dAu, & B = face->dBu;
		nx = vsub(vsub(vmul(nx, c), vmul(vset(A.x), a)), vmul(vset(B.x), b));
		ny = vsub(vsub(vmul(ny, c), vmul(vset(A.y), a)), vmul(vset(B.y), b));
		nz = vsub(vsub(vmul(nz, c), vmul(vset(A.z), a)), vmul(vset(B.z), b));
		const vf k = vdiv(one, vsqrt(vadd(vadd(vmul(nx, nx), vmul(ny, ny)), vmul(nz, nz))));
		nx = vmul(nx, k); ny = vmul(ny, k); nz = vmul(nz, k);
	}

	const bool shiny = g_option_specular && mat.specular > 0;
	vf lr = zero, lg = zero, lb = zero, gr = zero, gg = zero, gb = zero;
	z_size_t li = 0;
	for (auto* L : g_lights_active) {
		const z_size_t me = li++;
		const LightLists& Q = g_light_shadowers[me];
		const bool sun_in = g_ground.on && face->indoors && L->Type == 3;
		if (g_ground.on && !face->indoors && L->stays_in) continue;
		if (L->reach > 0 && (std::fabs((face->s - L->s).dot(fn)) >= L->reach || out_of_reach(*L))) continue;		// too far from all of this wall, or these points
		unsigned skip = 0;
		if (sun_in) {
			for (int k = 0; k < n; k++) if (sun_shut_out({ X.v[k], Y.v[k], Z.v[k] }, Q.lamp / SUN_FAR)) skip |= 1u << k;
			if (skip == (1u << n) - 1) continue;
		}
		const vf dx = vsub(px, vset(L->s.x)), dy = vsub(py, vset(L->s.y)), dz = vsub(pz, vset(L->s.z));
		const vf len2 = vadd(vadd(vmul(dx, dx), vmul(dy, dy)), vmul(dz, dz)), len = vsqrt(len2), inv = vdiv(one, len);
		vf F = one;
		if (L->reach > 0) {		// as panel_light()
			const vf left = vmax(vsub(one, vdiv(len2, vset(L->reach * L->reach))), zero);
			const vf ahead = L->panel ? vmax(vmul(vadd(vadd(vmul(vset(L->faces.x), dx), vmul(vset(L->faces.y), dy)), vmul(vset(L->faces.z), dz)), inv), zero) : one;
			F = vmul(vmul(left, left), ahead);
			if (!vbits(vgt(F, zero))) continue;
		}
		if (L->Type == 2) {
			const Vec3 ld = L->s - L->direction;
			const float C = L->Cone, full = 1 - (L->FuzFactor * C), edge = 1 - C;
			const vf dot = vadd(vadd(vmul(vset(ld.x), dx), vmul(vset(ld.y), dy)), vmul(vset(ld.z), dz));
			const vf c = vdiv(vmul(vsub(zero, dot), inv), vset(ld.length()));
			F = vpick(vle(c, vset(full)), vdiv(vsub(c, vset(edge)), vset(full - edge)), one);
			F = vpick(vand(vge(c, vset(edge)), vle(c, one)), F, zero);
		}
		if (bumpy) F = vpick(vgt(vadd(vadd(vmul(vset(fn.x), dx), vmul(vset(fn.y), dy)), vmul(vset(fn.z), dz)), zero), F, zero);	// light is behind the surface, however it's tilted
		F = vmul(F, vmul(vadd(vadd(vmul(nx, dx), vmul(ny, dy)), vmul(nz, dz)), inv));
		F = vpick(vand(vgt(F, zero), vle(F, one)), F, zero);
		Row f; vst(f.v, F);
		for (int k = 0; k < n; k++) if (skip >> k & 1) f.v[k] = 0;

		if (g_option_shadows) {
			// Which pixels' lines to the lamp pass near something that moves, or a glass ball?
			unsigned lit = vbits(vgt(vld(f.v), zero)) & ((1u << n) - 1), near_it = 0;
			const int Lidx = static_cast<int>(L - g_lights.data());
			const ShadowMask* M = nullptr;
			if (Q.lamp > 0 && g_option_shadow_cache && Lidx != 0 && (g_mask_wait[Lidx] == 0 || L->Type == 3) && face->dA_len < BIG_PLANE && face->dB_len < BIG_PLANE && !is_dynamic_object(face) && !face->moving) {
				const ShadowMask& m = *g_masks[static_cast<size_t>(Lidx) * g_objects.size() + obj_id(face)];
				if (m.state.load(std::memory_order_acquire) == 2) M = &m;
			}
			if (M && lit) {
				auto near_ball = [&](const Vec3& c, float reach, float lamp, bool box) ZRAY_FN -> unsigned {
					const vf ox = vset(c.x - L->s.x), oy = vset(c.y - L->s.y), oz = vset(c.z - L->s.z);
					vf t = vdiv(vadd(vadd(vmul(ox, dx), vmul(oy, dy)), vmul(oz, dz)), vmul(len, len));
					vm on = box ? vge(one, zero) : vand(vgt(t, zero), vlt(t, one));
					if (box) t = vmin(vmax(t, zero), one);
					const vf ex = vsub(vmul(dx, t), ox), ey = vsub(vmul(dy, t), oy), ez = vsub(vmul(dz, t), oz);
					const vf far_ = box ? vset(reach + lamp) : vadd(vset(reach), vmul(vset(lamp), vsub(one, t)));
					return vbits(vand(on, vle(vadd(vadd(vmul(ex, ex), vmul(ey, ey)), vmul(ez, ez)), vmul(far_, far_))));
				};
				if (g_dyn_radius2 >= 0) near_it |= near_ball(g_dyn_centre, g_dyn_radius, Q.lamp, true);
				for (const MovBlock& B : g_mov_blocks) if (B.moving) near_it |= near_ball(B.c, B.R, Q.lamp, true);
				for (auto* sp : Q.dyn_spheres) near_it |= near_ball(sp->s, std::sqrt(sp->radius_squared) + 0.01f, Q.lamp, false);
				for (auto* sp : Q.glass) near_it |= near_ball(sp->s, std::sqrt(sp->radius_squared) + 0.01f, Q.lamp, false);
			}
			Row DX, DY, DZ, LEN; bool stored = false;
			for (int k = 0; k < n; k++) {
				if (!(lit >> k & 1)) continue;
				const EyeHit& e = *h[k];
				const int m = M ? mask_lookup(*M, e.u, e.v) : -1;
				if (m == 0) { f.v[k] = 0; continue; }
				if (m == 1 && !(near_it >> k & 1)) continue;
				if (!stored) { vst(DX.v, dx); vst(DY.v, dy); vst(DZ.v, dz); vst(LEN.v, len); stored = true; }
				float vis = light_visible(L, me, { DX.v[k], DY.v[k], DZ.v[k] }, LEN.v[k], face, e.u, e.v);
				if (vis > 1) {
					const float q = f.v[k] * (vis - 1);
					out[k].focused.r += L->colour.r * q; out[k].focused.g += L->colour.g * q; out[k].focused.b += L->colour.b * q;
					vis = 1;
				}
				f.v[k] *= vis;
			}
			if (face->sign >= 0) for (int k = 0; k < n; k++) if (f.v[k] > 0) {
				const float q = f.v[k] * g_signs[face->sign].shade_at(Lidx, h[k]->u, h[k]->v);
				out[k].kept.r += L->colour.r * q; out[k].kept.g += L->colour.g * q; out[k].kept.b += L->colour.b * q;
				f.v[k] -= q;
			}
		}
		F = vld(f.v);
		const vf cr = vset(L->colour.r), cg = vset(L->colour.g), cb = vset(L->colour.b);
		lr = vadd(lr, vmul(cr, F)); lg = vadd(lg, vmul(cg, F)); lb = vadd(lb, vmul(cb, F));
		if (shiny) {
			const vf hx = vadd(vmul(dx, inv), rx), hy = vadd(vmul(dy, inv), ry), hz = vadd(vmul(dz, inv), rz);
			const vf nh = vadd(vadd(vmul(nx, hx), vmul(ny, hy)), vmul(nz, hz));
			vf x = vdiv(nh, vsqrt(vadd(vadd(vmul(hx, hx), vmul(hy, hy)), vmul(hz, hz)))), p = one;
			for (int q = mat.shininess; q; q >>= 1, x = vmul(x, x)) if (q & 1) p = vmul(p, x);
			const vf k = vpick(vand(vgt(nh, zero), vgt(F, zero)), vmul(vmul(vset(mat.specular), F), p), zero);
			gr = vadd(gr, vmul(cr, k)); gg = vadd(gg, vmul(cg, k)); gb = vadd(gb, vmul(cb, k));
		}
	}

	if (g_option_ambient) {
		Row op, day; bool sunny = false;
		for (int k = 0; k < W; k++) { op.v[k] = 1; day.v[k] = !g_ground.on ? 0 : face->indoors ? g_ground.daylight(Z.v[k]) : 1; sunny |= day.v[k] > 0; }
		const bool bounce = g_bounce_on && bounced_on(face), moves = is_dynamic_object(face);
		vf movers = one;		// what the ball and the box leave open
		if (g_option_ao) {
			if (moves) {
				Row mo; for (int k = 0; k < W; k++) mo.v[k] = 1;
				for (int k = 0; k < n; k++) { const Vec3 p = { X.v[k], Y.v[k], Z.v[k] }; op.v[k] = openness(face, p, -fn, h[k]->u, h[k]->v); if (bounce) mo.v[k] = movers_open(face, p, -fn); }
				movers = vld(mo.v);
			}
			else {
				const AoGrid& G = g_ao[obj_id(face)];
				if (G.W) for (int k = 0; k < n; k++) op.v[k] = G.at(h[k]->u, h[k]->v);
				auto blocks = [&](const AoMover& m) ZRAY_FN {		// as ball_blocks()
					if (m.R2 <= 0) return zero;
					const vf dx = vsub(vset(m.c.x), px), dy = vsub(vset(m.c.y), py), dz = vsub(vset(m.c.z), pz), up = vadd(vadd(vmul(dx, vset(-fn.x)), vmul(dy, vset(-fn.y))), vmul(dz, vset(-fn.z)));
					const vf d2 = vmax(vadd(vadd(vmul(dx, dx), vmul(dy, dy)), vmul(dz, dz)), vset(m.R2));
					return vpick(vgt(up, zero), vdiv(vmul(vset(m.R2), up), vmul(d2, vsqrt(d2))), zero);
				};
				movers = vmul(vsub(one, blocks(g_ao_ball)), vsub(one, blocks(g_ao_box)));
			}
		}
		const vf above = vadd(vset(0.5f), vmul(vset(0.5f), ny)), k = moves ? vld(op.v) : vmul(vld(op.v), movers), D = vld(day.v), sky = vmul(k, D);
		vf room = vmul(k, vsub(one, D));
		if (bounce) {
			Row br, bg, bb;
			for (int k = 0; k < W; k++) {
				Rgb4 b; if (k < n) bounced(face, h[k]->u, h[k]->v, fn, b);
				br.v[k] = b.c[0]; bg.v[k] = b.c[1]; bb.v[k] = b.c[2];
			}
			const vf q = vmul(vmul(movers, vsub(one, D)), vadd(vadd(vmul(nx, vset(fn.x)), vmul(ny, vset(fn.y))), vmul(nz, vset(fn.z))));
			lr = vadd(lr, vmul(q, vld(br.v))); lg = vadd(lg, vmul(q, vld(bg.v))); lb = vadd(lb, vmul(q, vld(bb.v)));
			room = vmul(room, vset(g_bounce_ambient));
		}
		auto mix = [&](vf& to, vf part, float lo, float hi) ZRAY_FN { to = vadd(to, vmul(part, vadd(vset(lo), vmul(vset(hi - lo), above)))); };
		mix(lr, room, g_ambient_below.r, g_ambient_above.r); mix(lg, room, g_ambient_below.g, g_ambient_above.g); mix(lb, room, g_ambient_below.b, g_ambient_above.b);
		if (sunny) { mix(lr, sky, g_day_below.r, g_day_above.r); mix(lg, sky, g_day_below.g, g_day_above.g); mix(lb, sky, g_day_below.b, g_day_above.b); }
	}
	Row a[6]; vst(a[0].v, lr); vst(a[1].v, lg); vst(a[2].v, lb); vst(a[3].v, gr); vst(a[4].v, gg); vst(a[5].v, gb);
	for (int k = 0; k < n; k++) { out[k].light = { 0, a[2].v[k], a[1].v[k], a[0].v[k] }; out[k].glow = { 0, a[5].v[k], a[4].v[k], a[3].v[k] }; }
}
#endif

#ifdef ZRAY_SIMD
// Sort the pixels of a tile that hit a wall by which wall it was: `next` links each one to the next that hit the same.
struct TileWall { ZRay_Object* face; int first, last; };
static void sort_by_wall(std::vector<EyeHit>& hits, std::vector<TileWall>& walls)
{
	walls.clear();
	for (int k = 0; k < static_cast<int>(hits.size()); k++) {
		EyeHit& e = hits[k];
		if (!e.face) continue;
		e.next = -1;
		size_t w = walls.size();
		while (w && walls[w - 1].face != e.face) w--;
		if (w) { hits[walls[w - 1].last].next = k; walls[w - 1].last = k; }
		else walls.push_back({ e.face, k, k });
	}
}
// Light and colour all the pixels of one wall. `mirrored`: what they reflect, if that's been worked out.
static void light_wall(const TileWall& w, std::vector<EyeHit>& hits, std::vector<FogPixel>& px, int W, ReflGrid* grid, int depth, float weight, const std::vector<FogPixel>* mirrored, const std::vector<FogPixel>* through = nullptr)
{
	const bool wide = w.face->pType == 1 && g_option_lighting && w.face->casts_shadows && w.face->material.upright == 0 && w.face->tank < 0;
	for (int k = w.first; k >= 0;) {
		EyeHit* group[ZRAY_SIMD]; int at[ZRAY_SIMD], n = 0;
		for (; k >= 0 && n < ZRAY_SIMD; k = hits[k].next) { group[n] = &hits[k]; at[n++] = k; }
		Lit lit[ZRAY_SIMD];
		if (wide) light_wide(w.face, n, group, lit);
		for (int q = 0; q < n; q++) {
			const EyeHit& e = *group[q];
			FogPixel& p = px[at[q]];
			const PixelPos pos = { grid, at[q] % W, at[q] / W };
			lit[q].done = wide;
			if (mirrored && (*mirrored)[at[q]].done) lit[q].mirrored = &(*mirrored)[at[q]];
			if (through && (*through)[at[q]].done) lit[q].through = &(*through)[at[q]];
			shade(e.r, e.p, w.face, e.u, e.v, e.dist, depth, weight, grid ? &pos : nullptr, p.pixel, p.glow, &lit[q]);
		}
	}
}
// A polished floor seen in a mirror: a reflection of a reflection. Traced at every second pixel each way, and the ones
// between get the average if their neighbours are on the same floor and reflect the same thing (like blend_reflection).
static void faint_layer(const TileWall& w, const std::vector<EyeHit>& hits, std::vector<FogPixel>& seen, int W, int depth, float weight)
{
	seen.resize(hits.size());
	const Vec3& n = w.face->nu;
	const int H = static_cast<int>(hits.size()) / W;
	auto exact = [&](int k) {
		const EyeHit& e = hits[k]; FogPixel& p = seen[k];
		p.pixel = { 0,0,0,0 }; p.glow = { 0,0,0,0 };
		p.hit = trace_reflection(e.p, e.r - n * (2 * e.r.dot(n)), nullptr, e.dist, depth, weight, p.pixel, p.glow); p.done = true;
	};
	for (int k = w.first; k >= 0; k = hits[k].next) if (!(k % W & 1) && !(k / W & 1)) exact(k);
	for (int k = w.first; k >= 0; k = hits[k].next) {
		const int x = k % W, y = k / W, dx = x & 1, dy = y & 1;
		if (!dx && !dy) continue;
		const int c[4] = { k - dx - dy * W, k + dx - dy * W, k - dx + dy * W, k + dx + dy * W };
		bool same = x + dx < W && y + dy < H;
		for (int q = 0; q < 4 && same; q++) same = hits[c[q]].face == w.face && seen[c[q]].hit == seen[c[0]].hit;
		if (!same) { exact(k); continue; }
		FogPixel& p = seen[k];
		p.pixel = { 0,0,0,0 }; p.glow = { 0,0,0,0 }; p.hit = seen[c[0]].hit; p.done = true;
		for (int q : c) {
			const FogPixel& f = seen[q];
			p.pixel.r += f.pixel.r * 0.25f; p.pixel.g += f.pixel.g * 0.25f; p.pixel.b += f.pixel.b * 0.25f;
			p.glow.r += f.glow.r * 0.25f; p.glow.g += f.glow.g * 0.25f; p.glow.b += f.glow.b * 0.25f;
		}
		p.pixel.a = seen[c[0]].pixel.a;
	}
}
// Which things could the rays in `which` meet? They all start inside a ball and go within a cone, so a thing counts if the ball round
// it touches that cone. `turn` and `shift` widen it, for rays that are up to that far from these. False = too few rays, or they spread too widely, for it to be worth it.
template<class Way> static bool make_bundle(const Way& way, const std::vector<int>& which, const std::vector<EyeHit>& at, float turn = 0, float shift = 0)
{
	if (!g_use_simd || which.size() < 48) return false;
	RayBundle& B = gtl_bundle;
	B.ways.clear();
	Vec3 axis = { 0,0,0 }, lo = at[which[0]].p, hi = lo;
	for (int k : which) {
		const Vec3 r = way(k), &p = at[k].p; B.ways.push_back(r); axis = axis + r;
		lo = { std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z) }; hi = { std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z) };
	}
	if (axis.length() < 0.7f * which.size()) return false;
	axis = axis.unitary();
	float cone = 1; for (const Vec3& r : B.ways) cone = std::min(cone, r.dot(axis));
	if (cone < 0.6f) return false;
	const Vec3 from = (lo + hi) * 0.5f; const float start = (hi - lo).length() * 0.5f + shift, wide = std::acos(std::min(cone, 1.0f)) + 0.002f + turn, back = std::sin(std::min(wide, 1.5f));
	auto meets = [&](const Vec3& c, float R) {
		const Vec3 v = c - from; const float d = v.length(), all = (R + start) * 1.001f + 0.1f;
		if (d <= all) return true;
		const float a = wide + std::asin(all / d);
		return a >= 3.1415f || v.dot(axis) >= d * std::cos(a) - 1e-4f * d;
	};
	B.in = shift == 0 && all_in_one_room(lo, hi);
	const AnyPlanesSoA& S = g_asoa; AnyPlanesSoA& P = B.planes;
	P.obj.clear(); for (auto* v : { &P.nx, &P.ny, &P.nz, &P.sx, &P.sy, &P.sz, &P.ax, &P.ay, &P.az, &P.bx, &P.by, &P.bz, &P.cut }) v->clear();
	for (int k = 0; k < S.n; k++) {
		const ZRay_Object* o = S.obj[k];
		if (S.nx[k] * axis.x + S.ny[k] * axis.y + S.nz[k] * axis.z < -(back + 1e-3f) * std::sqrt(S.nx[k] * S.nx[k] + S.ny[k] * S.ny[k] + S.nz[k] * S.nz[k])) continue;		// they'd all come at it from behind
		if (!meets(o->s + (o->dA + o->dB) * 0.5f, 0.5f * std::max((o->dA + o->dB).length(), (o->dA - o->dB).length()))) continue;
		P.obj.push_back(S.obj[k]);
		P.nx.push_back(S.nx[k]); P.ny.push_back(S.ny[k]); P.nz.push_back(S.nz[k]); P.sx.push_back(S.sx[k]); P.sy.push_back(S.sy[k]); P.sz.push_back(S.sz[k]);
		P.ax.push_back(S.ax[k]); P.ay.push_back(S.ay[k]); P.az.push_back(S.az[k]); P.bx.push_back(S.bx[k]); P.by.push_back(S.by[k]); P.bz.push_back(S.bz[k]); P.cut.push_back(S.cut[k]);
	}
	P.n = static_cast<int>(P.obj.size()); P.padded = pad_to_simd(P.n); P.obj.resize(P.padded, nullptr);
	for (auto* v : { &P.nx, &P.ny, &P.nz, &P.sx, &P.sy, &P.sz, &P.ax, &P.ay, &P.az, &P.bx, &P.by, &P.bz, &P.cut }) v->resize(P.padded, 0.0f);
	const ViewTubes& U = g_view_tubes; ViewTubes& V = B.tubes;
	V.obj.clear(); for (auto* v : { &V.ax, &V.ay, &V.az, &V.dx, &V.dy, &V.dz, &V.rr, &V.mx, &V.my, &V.mz, &V.RR }) v->clear();
	for (int k = 0; k < U.n; k++) {
		if (!meets({ U.mx[k], U.my[k], U.mz[k] }, std::sqrt(U.RR[k]))) continue;
		V.obj.push_back(U.obj[k]);
		V.ax.push_back(U.ax[k]); V.ay.push_back(U.ay[k]); V.az.push_back(U.az[k]); V.dx.push_back(U.dx[k]); V.dy.push_back(U.dy[k]); V.dz.push_back(U.dz[k]); V.rr.push_back(U.rr[k]);
		V.mx.push_back(U.mx[k]); V.my.push_back(U.my[k]); V.mz.push_back(U.mz[k]); V.RR.push_back(U.RR[k]);
	}
	V.n = static_cast<int>(V.obj.size()); V.padded = pad_to_simd(V.n);
	for (auto* v : { &V.ax, &V.ay, &V.az, &V.dx, &V.dy, &V.dz, &V.rr, &V.mx, &V.my, &V.mz, &V.RR }) v->resize(V.padded, 0.0f);
	B.balls.clear();
	for (auto* o : g_view_balls) if (meets(o->s, std::sqrt(o->radius_squared))) B.balls.push_back(o);
	return true;
}
// What some points on something shiny see in it, done as a picture of its own: find everything, light it wall by wall, then
// fog it. `at` is a grid of points W wide, `which` the ones that matter, and way(k) the direction in which point k looks.
// `view` is for flat mirrors, where all the rays seem to come from one place. A ball or the sky is finished
// when it's found, and takes no part in the last two steps. `what`, if it's wanted, is what each point sees.
template<class Way> static void see_find(const Way& way, const std::vector<int>& which, const std::vector<EyeHit>& at, std::vector<EyeHit>& far_, std::vector<FogPixel>& seen, std::vector<const ZRay_Object*>* what, const PlaneView* view, int depth, float weight)
{
	far_.resize(at.size()); seen.resize(at.size());
	for (auto& e : far_) e.face = nullptr;
	for (auto& p : seen) { p.hit = &NOTHING; p.done = false; }
	gtl_bundled = !view && make_bundle(way, which, at);
	for (int k : which) {
		const EyeHit& e = at[k];
		FogPixel& p = seen[k];
		p.pixel = { 0,0,0,0 }; p.glow = { 0,0,0,0 }; p.done = true;
		const ZRay_Object* hit = trace_reflection(e.p, way(k), view, e.dist, depth, weight, p.pixel, p.glow, 0, &far_[k]);
		if (what) (*what)[k] = hit;
		p.T = tl_hit;
		if (far_[k].face) { p.hit = far_[k].face; p.r = far_[k].r; p.T = far_[k].R; }
	}
	gtl_bundled = false;
}
static void see_light(std::vector<EyeHit>& far_, const std::vector<EyeHit>& at, std::vector<FogPixel>& seen, int W, const PlaneView* view, int depth, float weight, bool fog = true)
{
	static thread_local std::vector<TileWall> walls;
	sort_by_wall(far_, walls);
	static thread_local std::vector<FogPixel> again;
	for (const TileWall& q : walls) {
		const Material& m = q.face->material;
		const bool faint = m.reflect > 0 && m.reflect < 0.5f && !(m.rough > 0 && g_option_rough) && !g_option_reflect_full && depth > 0 && weight * m.reflect >= g_reflect_cutoff
			&& g_option_lighting && q.face->casts_shadows && m.upright == 0;
		if (faint) faint_layer(q, far_, again, W, depth - 1, weight * m.reflect);
		light_wall(q, far_, seen, W, nullptr, depth, weight, faint ? &again : nullptr);
	}
	if (fog && g_fog_sigma > 0) fog_layer(seen, at, W, view);
}
template<class Way> static void see_in(const Way& way, const std::vector<int>& which, const std::vector<EyeHit>& at, std::vector<FogPixel>& seen, std::vector<const ZRay_Object*>* what, int W, const PlaneView* view, int depth, float weight)
{
	static thread_local std::vector<EyeHit> far_;
	see_find(way, which, at, far_, seen, what, view, depth, weight);
	see_light(far_, at, seen, W, view, depth, weight);
}
static void mirror_layer(const TileWall& w, const std::vector<EyeHit>& hits, std::vector<FogPixel>& seen, int W, const PlaneView& view, int depth, float weight)
{
	static thread_local std::vector<int> which;
	which.clear();
	for (int k = w.first; k >= 0; k = hits[k].next) which.push_back(k);
	const Vec3 n = w.face->nu;
	see_in([&](int k) { return hits[k].r - n * (2 * hits[k].r.dot(n)); }, which, hits, seen, nullptr, W, &view, depth, weight);
}
// The same for a faint reflection, at half the detail (see g_option_reflect_full): a grid of points two pixels apart, and the
// pixels between take the average of their neighbours if those all see the same thing. The rest are done in full.
static void shiny_layer(const TileWall& w, const std::vector<EyeHit>& hits, std::vector<FogPixel>& seen, int W, float x0, float y0, const PlaneView& view, int depth, float weight)
{
	static thread_local std::vector<int> which, rest;
	static thread_local std::vector<EyeHit> at;
	static thread_local std::vector<FogPixel> half;
	static thread_local std::vector<const ZRay_Object*> what;
	const int G = W / 2 + 1;
	const ZRay_Object* const MISSES = &NOTHING;		// the ray doesn't meet the floor at all
	at.resize(static_cast<size_t>(G) * G); what.assign(at.size(), nullptr); which.clear(); rest.clear();
	for (auto& e : at) e.next = 0;
	const Camera& C = gtl_camera;
	const Vec3 n = w.face->nu, corner = C.screen.s - C.fp;
	const float away = (w.face->s - C.fp).dot(n);
	auto want = [&](int i, int j) {
		EyeHit& e = at[static_cast<size_t>(j) * G + i];
		if (e.next) return;
		e.next = 1;
		// The ray through that pixel, carried on to the floor. It doesn't matter if something else is in front there, or
		// if it's just past the floor's edge: this is only what the floor would show.
		e.r = (corner + (C.screen.dA * (x0 + 2 * i)) + (C.screen.dB * (y0 + 2 * j))).unitary();
		const float D = e.r.dot(n);
		if (D < 1e-4f) { what[static_cast<size_t>(j) * G + i] = MISSES; return; }
		e.R = e.dist = away / D; e.p = C.fp + e.r * e.R;
		which.push_back(j * G + i);
	};
	for (int k = w.first; k >= 0; k = hits[k].next) {
		const int x = k % W, y = k / W, i = x / 2, j = y / 2;
		want(i, j); if (x & 1) want(i + 1, j); if (y & 1) want(i, j + 1); if (x & y & 1) want(i + 1, j + 1);
	}
	see_in([&](int k) { return at[k].r - n * (2 * at[k].r.dot(n)); }, which, at, half, &what, G, &view, depth, weight);

	auto near_by = [&](int k, int* c) {		// the points round a pixel: 1, 2 or 4
		const int x = k % W, y = k / W, m = (y / 2) * G + x / 2; int count = 0;
		for (int b = 0; b <= (y & 1); b++) for (int a = 0; a <= (x & 1); a++) c[count++] = m + b * G + a;
		return count;
	};
	// (Or if it'll be blurred so much that it makes no difference.)
	const bool rough = is_rough(w.face->material); const float spread = rough ? w.face->material.rough * w.face->material.rough * std::fabs(static_cast<float>(gro_eye)) : 0;
	auto same = [&](const int* c, int count) {
		bool ok = what[c[0]] != MISSES, soft = rough && ok; for (int q = 1; q < count; q++) { ok &= what[c[q]] == what[c[0]]; soft &= what[c[q]] != MISSES; }
		for (int q = 0; q < count && soft; q++) { const float h = half[c[q]].T; soft = spread * h > 3 * (at[c[q]].dist + h); }
		return ok || soft;
	};
	int c[4];
	for (int k = w.first; k >= 0; k = hits[k].next) if (const int count = near_by(k, c); !same(c, count)) rest.push_back(k);
	see_in([&](int k) { return hits[k].r - n * (2 * hits[k].r.dot(n)); }, rest, hits, seen, nullptr, W, &view, depth, weight);
	for (int k = w.first; k >= 0; k = hits[k].next) {
		const int count = near_by(k, c);
		if (!same(c, count)) continue;
		FogPixel& p = seen[k];
		p.pixel = { 0,0,0,0 }; p.glow = { 0,0,0,0 }; p.done = true;
		const float s = 1.0f / count; float T = 0;
		for (int q = 0; q < count; q++) {
			const FogPixel& f = half[c[q]];
			p.pixel.r += f.pixel.r * s; p.pixel.g += f.pixel.g * s; p.pixel.b += f.pixel.b * s;
			p.glow.r += f.glow.r * s; p.glow.g += f.glow.g * s; p.glow.b += f.glow.b * s;
			T += std::min(f.T, 1e6f) * s;
		}
		p.pixel.a = half[c[0]].pixel.a; p.T = T;
	}
}
// Something rough and flat that's blurred a lot: a ray for every fourth pixel each way is plenty, and between them it's blended.
// False if it isn't blurred enough all over this tile.
float g_rough_few = 9;		// how wide the blur must be for that
float g_rough_step = 1.2f;	// and how alike in brightness, 1 = white, what neighbouring rays see
int g_rough_rays = 4;		// pixels from one ray to the next, at most (for tests)
static bool satin_layer(const TileWall& w, const std::vector<EyeHit>& hits, std::vector<FogPixel>& seen, int W, float x0, float y0, const PlaneView& view, int depth, float weight)
{
	const int STEP = 4;
	if (g_rough_rays < STEP) return false;
	static thread_local std::vector<int> which; static thread_local std::vector<EyeHit> at; static thread_local std::vector<FogPixel> few;
	const int G = W / STEP + 1; const Camera& C = gtl_camera; const Vec3 n = w.face->nu, corner = C.screen.s - C.fp; const float away = (w.face->s - C.fp).dot(n);
	at.resize(static_cast<size_t>(G) * G); which.clear();
	for (auto& e : at) e.next = 0;
	bool ok = true;
	auto want = [&](int i, int j) {
		EyeHit& e = at[static_cast<size_t>(j) * G + i];
		if (e.next) return;
		e.next = 1; e.r = (corner + (C.screen.dA * (x0 + STEP * i)) + (C.screen.dB * (y0 + STEP * j))).unitary();
		const float D = e.r.dot(n);
		if (D < 1e-3f) { ok = false; return; }
		e.R = e.dist = away / D; e.p = C.fp + e.r * e.R; which.push_back(j * G + i);
	};
	for (int k = w.first; k >= 0; k = hits[k].next) { const int i = k % W / STEP, j = k / W / STEP; want(i, j); want(i + 1, j); want(i, j + 1); want(i + 1, j + 1); }
	if (!ok) return false;
	see_in([&](int k) { return at[k].r - n * (2 * at[k].r.dot(n)); }, which, at, few, nullptr, G, &view, depth, weight);
	const Material& m = w.face->material; const float spread = m.rough * m.rough * std::fabs(static_cast<float>(gro_eye));
	for (int k : which) if (const float h = few[k].T; spread * h < g_rough_few * (at[k].dist + h)) return false;
	// Not where something bright begins or ends: how much of it the rays meet would change as you move, and it'd shimmer.
	const float most = g_rough_step / std::max(gatm_exposure.load(), 1e-6f);
	auto bright = [&](int k) { const FogPixel& f = few[k]; return std::max(f.pixel.r + f.glow.r, std::max(f.pixel.g + f.glow.g, f.pixel.b + f.glow.b)); };
	for (int k : which) for (int to : { k % G + 1 < G ? k + 1 : k, k + G < G * G ? k + G : k }) if (at[to].next && std::fabs(bright(k) - bright(to)) > most) return false;
	seen.resize(hits.size());
	for (int k = w.first; k >= 0; k = hits[k].next) {
		const int x = k % W, y = k / W, a = y / STEP * G + x / STEP; const float fx = x % STEP * (1.0f / STEP), fy = y % STEP * (1.0f / STEP);
		const float u[4] = { (1 - fx) * (1 - fy), fx * (1 - fy), (1 - fx) * fy, fx * fy }; const int from[4] = { a, a + 1, a + G, a + G + 1 };
		FogPixel& p = seen[k]; p.pixel = { 0,0,0,0 }; p.glow = { 0,0,0,0 }; p.done = true; p.T = 0;
		for (int q = 0; q < 4; q++) {
			const FogPixel& f = few[from[q]];
			p.pixel.r += (f.pixel.r + f.glow.r) * u[q]; p.pixel.g += (f.pixel.g + f.glow.g) * u[q]; p.pixel.b += (f.pixel.b + f.glow.b) * u[q]; p.T += std::min(f.T, 1e6f) * u[q];
		}
	}
	return true;
}
// What some points see through glass that splits light: one picture for each band, added up. Every band finds what it hits, so
// however thin a bright thing is, it's never missed. But where bands next to each other land on the same plain wall they're so close
// together that only the first and last of them are lit (and the middle one of many, if those two differ); the rest are blended.
// And if everything is one plain wall, with nothing at all in front of it, the bands to be blended needn't even be followed.
struct BandView { std::vector<EyeHit> from, far_; std::vector<FogPixel> seen; std::vector<signed char> lo, hi; std::vector<int> path; std::vector<const ZRay_Object*> what; bool skip; };	// lo, hi: the two bands to blend, if it isn't lit itself
static bool plain(const ZRay_Object* f) { return (f->SurfaceTexture == -1 || !g_option_textures) && f->material.screen == 0; }
// Do the first, middle and last bands see only one wall, with nothing before it that a band between them might meet?
static bool one_wall(const ZRay_Object* self, const std::vector<int>& on, const BandView& A, const BandView& M, const BandView& Z)
{
	const ZRay_Object* F = A.far_[on[0]].face;
	if (!F || F->pType != 1 || !F->indoors || !plain(F)) return false;
	float least = 1, shift = 0;
	for (int k : on) {
		if (A.far_[k].face != F || M.far_[k].face != F || Z.far_[k].face != F) return false;
		least = std::min(least, A.from[k].r.dot(Z.from[k].r)); shift = std::max(shift, (A.from[k].p - Z.from[k].p).length());
	}
	if (least < 0.9f || !make_bundle([&](int k) { return M.from[k].r; }, on, M.from, std::acos(least), shift)) return false;
	// Is anything in the way? Where the rays cross a surface's plane, the crossings are inside a box on it: if that misses the
	// surface, so do they all, and those of the bands between. For a round thing, how near any ray comes, allowing for the gaps between bands.
	const float gap = std::sqrt([&] { float g = 0; for (int k : on) { const Vec3 d = A.far_[k].p - Z.far_[k].p; g = std::max(g, d.dot(d)); } return g; }()) * 0.5f + 0.1f;
	for (int k = 0; k < gtl_bundle.planes.n; k++) {
		const ZRay_Object* o = gtl_bundle.planes.obj[k];
		if (o == F) continue;
		bool behind = true; for (const Vec3& c : { o->s, o->s + o->dA, o->s + o->dB, o->s + o->dA + o->dB }) behind &= (c - F->s).dot(F->nu) >= -0.01f;
		if (behind) continue;
		float u0 = 1e30f, u1 = -1e30f, v0 = 1e30f, v1 = -1e30f;
		const Vec3 a = o->dA * (1 / o->dA.dot(o->dA)), b = o->dB * (1 / o->dB.dot(o->dB));		// (its sides are taken to be square: a slanted one only looks bigger or smaller by its slant)
		if (std::fabs(o->dA.dot(o->dB)) > 1e-3f * std::sqrt(o->dA.dot(o->dA) * o->dB.dot(o->dB))) return false;
		for (const BandView* B : { &A, &M, &Z }) for (int q : on) {
			const Vec3& p = B->from[q].p, & h = B->far_[q].p;
			const float x = (p - o->s).dot(o->nu), y = (h - o->s).dot(o->nu);
			if ((x > 0.05f && y > 0.05f) || (x < -0.05f && y < -0.05f)) continue;
			const float w = std::fabs(x - y) < 1e-4f ? 0 : std::min(std::max(x / (x - y), 0.0f), 1.0f);
			const Vec3 at = p + (h - p) * w - o->s; const float u = at.dot(a), v = at.dot(b);
			u0 = std::min(u0, u); u1 = std::max(u1, u); v0 = std::min(v0, v); v1 = std::max(v1, v);
		}
		const float mu = 0.3f / o->dA_len, mv = 0.3f / o->dB_len;
		if (u1 > -mu && u0 < 1 + mu && v1 > -mv && v0 < 1 + mv) return false;
	}
	for (auto* list : { &gtl_bundle.balls, &gtl_bundle.tubes.obj }) for (auto* o : *list) {
		if (o == self || (o->s - F->s).dot(F->nu) >= std::sqrt(o->radius_squared)) continue;		// (they've just left the glass, and it bulges outwards all over)
		const float all = std::sqrt(o->radius_squared) + gap;
		for (const BandView* B : { &A, &M, &Z }) for (int q : on) {
			const Vec3 v = o->s - B->from[q].p; const float along = std::min(std::max(v.dot(B->from[q].r), 0.0f), B->far_[q].R);
			const Vec3 d = v - B->from[q].r * along; if (d.dot(d) < all * all) return false;
		}
	}
	return true;
}
// Two bands next to each other see different things: how far from the first to the second (0 to 1) does it change? If one of the
// two is flat, that's where the ray, as it swings from one to the other, passes its edge.
static float band_edge(const BandView& A, const BandView& B, int k)
{
	auto leaves = [&](const BandView& S, const BandView& O) {		// from what S sees, going towards O
		const ZRay_Object* f = S.what[k];
		if (!f || f->pType != 1) return -1.0f;
		const float D = O.from[k].r.dot(f->nu); if (std::fabs(D) < 1e-5f) return -1.0f;
		const Vec3 a = S.from[k].p + S.from[k].r * S.seen[k].T - f->s, b = O.from[k].p + O.from[k].r * ((f->s - O.from[k].p).dot(f->nu) / D) - f->s;
		const float aa = f->dA.dot(f->dA), bb = f->dB.dot(f->dB), u0 = a.dot(f->dA) / aa, u1 = b.dot(f->dA) / aa, v0 = a.dot(f->dB) / bb, v1 = b.dot(f->dB) / bb;
		float t = 2;
		if (u1 < 0) t = std::min(t, u0 / (u0 - u1)); if (u1 > 1) t = std::min(t, (1 - u0) / (u1 - u0));
		if (v1 < 0) t = std::min(t, v0 / (v0 - v1)); if (v1 > 1) t = std::min(t, (1 - v0) / (v1 - v0));
		return t > 1 ? -1.0f : std::max(t, 0.0f);
	};
	if (const float t = leaves(A, B); t >= 0) return t;
	if (const float t = leaves(B, A); t >= 0) return 1 - t;
	return 0.5f;
}
// As the ray swings from one band to the next, does it pass right over a flat thing that neither sees? From lo to hi, if so.
static bool band_passes(const ZRay_Object* o, const BandView& A, const BandView& B, int k, float& lo, float& hi, float more = 0)		// more: count it as passed if it nearly is
{
	const EyeHit& a = A.from[k], & b = B.from[k];
	const float da = a.r.dot(o->nu), db = b.r.dot(o->nu); if (da < 1e-5f || db < 1e-5f) return false;
	const float ta = (o->s - a.p).dot(o->nu) / da, tb = (o->s - b.p).dot(o->nu) / db;
	if (ta <= 0 || tb <= 0 || (more == 0 && (ta >= A.seen[k].T || tb >= B.seen[k].T))) return false;
	const Vec3 p = a.p + a.r * ta - o->s, q = b.p + b.r * tb - o->s;
	lo = 0; hi = 1;
	for (const Vec3* d : { &o->dA, &o->dB }) {
		const float s = 1 / d->dot(*d), x = p.dot(*d) * s, y = q.dot(*d) * s;
		const float pad = more * std::fabs(q.x - p.x + q.y - p.y + q.z - p.z) * std::sqrt(s) + more * std::fabs(y - x);
		if (std::fabs(y - x) < 1e-7f) { if (x < -pad || x > 1 + pad) return false; continue; }
		const float m = (-pad - x) / (y - x), n = (1 + pad - x) / (y - x);
		lo = std::max(lo, std::min(m, n)); hi = std::min(hi, std::max(m, n));
		if (lo >= hi) return false;
	}
	return true;
}
template<class Pass> static void see_bands(const Pass& pass, const ZRay_Object* self, const Material& mat, const std::vector<int>& on, std::vector<EyeHit>& exits, std::vector<FogPixel>& through, int W)
{
	static thread_local BandView one[BANDS_MOST];
	struct Middle { int k, a, b, z; ZRay_Object* face; };		// a middle band that may not need lighting
	static thread_local std::vector<Middle> middles;
	const int N = g_bands, half = (N - 1) / 2;
	through.resize(exits.size());
	for (auto& p : through) p.done = false;
	if (on.empty()) return;
	bool every = true;		// were they all followed?
	auto follow = [&](int b) {
		BandView& B = one[b]; B.from.resize(exits.size()); B.path.resize(exits.size()); B.what.resize(exits.size()); B.skip = false;
		tl_band = b;
		const bool between = b != 0 && b != half && b != N - 1;
		// Its way out of the glass, if the first, middle and last band all met the same faces, is on a smooth curve through theirs
		const float x0 = g_band[0].off, x1 = g_band[half].off, x2 = g_band[N - 1].off, x = g_band[b].off;
		const float w0 = (x - x1) * (x - x2) / ((x0 - x1) * (x0 - x2)), w1 = (x - x0) * (x - x2) / ((x1 - x0) * (x1 - x2)), w2 = 1 - w0 - w1;
		for (int k : on) {
			const EyeHit& p = one[0].from[k], & q = one[half].from[k], & s = one[N - 1].from[k];
			if (between && one[0].path[k] >= 0 && one[0].path[k] == one[half].path[k] && one[0].path[k] == one[N - 1].path[k] && p.r.dot(s.r) > 0.97f) {
				B.from[k].p = p.p * w0 + q.p * w1 + s.p * w2; B.from[k].r = (p.r * w0 + q.r * w1 + s.r * w2).unitary(); B.from[k].dist = q.dist; B.path[k] = one[0].path[k];
			}
			else B.path[k] = pass(k, index_of(mat), B.from[k]);
		}
		see_find([&](int k) { return B.from[k].r; }, on, B.from, B.far_, B.seen, &B.what, nullptr, g_reflect_depth, BAND_WEIGHT);
	};
	middles.clear();
	for (int b = 0; b < N; b++) { one[b].lo.assign(exits.size(), -1); one[b].hi.resize(exits.size()); }
	auto blend = [&](int k, int a, int z) {		// bands a to z of point k are on one plain wall
		const int mid = z - a > 3 ? (a + z) / 2 : z;
		for (int b = a + 1; b < z; b++) { BandView& B = one[b]; B.lo[k] = static_cast<signed char>(b <= mid ? a : mid); B.hi[k] = static_cast<signed char>(b < mid ? mid : z); }
		if (mid < z) { one[mid].hi[k] = static_cast<signed char>(z); middles.push_back({ k, a, mid, z, one[mid].far_[k].face }); }
	};
	follow(0); follow(half); follow(N - 1);
	// The mist's light is worked out for the middle band, and serves for the others wherever they end on the same thing, or go as far
	static thread_local std::vector<Colour<float>> mist; static thread_local std::vector<float> met; static thread_local std::vector<const ZRay_Object*> on_what;
	const bool foggy = g_fog_sigma > 0;
	LayerAir air = { false, true };
	if (foggy) {
		std::vector<FogPixel>& px = one[half].seen; const std::vector<EyeHit>& at = one[half].from;
		air = layer_air(px, at); air.clear = true;
		fill_fog(px, W, static_cast<int>(px.size()) / W, [&](int x, int y) {
			const int k = y * W + x; FogPixel& p = px[k];
			if (p.hit != &NOTHING) p.caught = fog_light(g_fog_lights, at[k].p, p.r, p.T, false, fog_way(at[k].p, p.r, p.T, air.in || g_ground.inside(at[k].p), p.hit, air.clear));
		});
		mist.resize(px.size()); met.resize(px.size()); on_what.resize(px.size());
		for (int k : on) { mist[k] = px[k].caught; met[k] = px[k].T; on_what[k] = px[k].hit; }
	}
	auto add_mist = [&](BandView& B) {
		if (foggy) for (int k : on) {
			FogPixel& p = B.seen[k]; if (p.hit == &NOTHING) continue;
			const Vec3& o = B.from[k].p; const FogWay way = fog_way(o, p.r, p.T, air.in || g_ground.inside(o), p.hit, air.clear);
			p.caught = p.hit == on_what[k] || std::fabs(p.T - met[k]) < 0.01f * p.T ? mist[k] : fog_light(g_fog_lights, o, p.r, p.T, false, way);
			fog_on(p, way);
		}
	};
	if (N > 3 && one_wall(self, on, one[0], one[half], one[N - 1])) {
		for (int b = 1; b < N - 1; b++) one[b].skip = b != half;
		every = false;
		for (int k : on) blend(k, 0, N - 1);
	}
	else {
		for (int b = 1; b < N - 1; b++) if (b != half) follow(b);
		for (int k : on) for (int a = 0; a < N;) {
			const ZRay_Object* f = one[a].far_[k].face;
			int z = a + 1; while (z < N && f && one[z].far_[k].face == f) z++;
			if (z - a > 2 && plain(f)) blend(k, a, z - 1);
			a = z;
		}
	}
	for (int b = 0; b < N; b++) {
		BandView& B = one[b]; if (B.skip) continue;
		for (int k : on) if (B.lo[k] >= 0) { B.far_[k].face = nullptr; B.seen[k].hit = &NOTHING; }
		tl_band = b; see_light(B.far_, B.from, B.seen, W, nullptr, g_reflect_depth, BAND_WEIGHT, false); add_mist(B);
	}
	// Now the middle ones, where the ends differ
	auto level = [](const FogPixel& p) { return Colour<float>{ 0, p.pixel.b + p.glow.b, p.pixel.g + p.glow.g, p.pixel.r + p.glow.r }; };
	const float SAME = 0.01f;
	for (int b = 1; b < N - 1; b++) {
		BandView& B = one[b]; bool any = false;
		for (const Middle& m : middles) {
			if (m.b != b) continue;
			const Colour<float> x = level(one[m.a].seen[m.k]), y = level(one[m.z].seen[m.k]);
			const bool same = std::fabs(x.r - y.r) < SAME && std::fabs(x.g - y.g) < SAME && std::fabs(x.b - y.b) < SAME;
			if (!same && !any) { any = true; for (auto& e : B.far_) e.face = nullptr; for (auto& p : B.seen) p.hit = &NOTHING; }
			if (!same) { B.far_[m.k].face = m.face; B.seen[m.k].hit = m.face; B.lo[m.k] = -1; }
			else for (int q = m.a + 1; q < m.z; q++) { one[q].lo[m.k] = static_cast<signed char>(m.a); one[q].hi[m.k] = static_cast<signed char>(m.z); }
		}
		if (any) { tl_band = b; see_light(B.far_, B.from, B.seen, W, nullptr, g_reflect_depth, BAND_WEIGHT, false); add_mist(B); }
	}
	tl_band = -1;
	static thread_local std::vector<const ZRay_Object*> bright, passed;		// flat things that shine, and may be so thin that they fall between two bands
	bright.clear();
	if (every) {
		float least = 1, shift = 0;
		for (int k : on) { least = std::min(least, one[0].from[k].r.dot(one[N - 1].from[k].r)); shift = std::max(shift, (one[0].from[k].p - one[N - 1].from[k].p).length()); }
		const bool some = make_bundle([&](int k) { return one[half].from[k].r; }, on, one[half].from, std::acos(std::min(std::max(least, 0.0f), 1.0f)), shift);
		const std::vector<ZRay_Object*>& all = some ? gtl_bundle.planes.obj : g_asoa.obj;
		for (const ZRay_Object* o : all) if (o && o->material.emit > 0) bright.push_back(o);
	}
	for (int k : on) {
		FogPixel& p = through[k]; p.pixel = p.glow = { 0,0,0,0 }; p.done = true;
		for (int b = 0; b < N; b++) {
			const BandView& B = one[b]; const Colour<float>& c = g_band[b].share;
			if (B.lo[k] < 0) { add_seen(B.seen[k].pixel, B.seen[k].glow, 1, c, p.pixel, p.glow); continue; }
			const float t = static_cast<float>(b - B.lo[k]) / (B.hi[k] - B.lo[k]);
			const FogPixel& x = one[B.lo[k]].seen[k], & y = one[B.hi[k]].seen[k];
			add_seen(x.pixel, x.glow, 1 - t, c, p.pixel, p.glow); add_seen(y.pixel, y.glow, t, c, p.pixel, p.glow);
		}
		// So far each band counts for halfway to the next. Where those two see different things, move that to where it really changes:
		// then a bright thing's edge fades from pixel to pixel instead of going in steps.
		passed.clear();
		if (every) { float lo, hi; const bool alike = one[0].path[k] == one[N - 1].path[k]; for (const ZRay_Object* o : bright) if (!alike || band_passes(o, one[0], one[N - 1], k, lo, hi, 0.2f)) passed.push_back(o); }		// only these few can matter to this pixel
		if (every) for (int b = 0; b < N - 1; b++) {
			const BandView& B = one[b], & C = one[b + 1];
			if (B.path[k] != C.path[k] || B.path[k] < 0) continue;		// they went different ways through the glass, so there's nothing in between
			if (B.what[k] == C.what[k]) {		// a thin bright thing may be between them all the same
				float lo, hi;
				for (const ZRay_Object* o : passed) if (o != B.what[k] && band_passes(o, B, C, k, lo, hi)) {
					const float m = (lo + hi) * 0.5f, w = hi - lo; const Colour<float>& c = g_band[b].near_, & d = g_band[b + 1].near_;
					const Colour<float> part = { 0, w * (c.b + (d.b - c.b) * m), w * (c.g + (d.g - c.g) * m), w * (c.r + (d.r - c.r) * m) }, back = { 0, -part.b, -part.g, -part.r };
					Colour<float> seen = { 0,0,0,0 }, shine = { 0,0,0,0 };
					tl_band = b; trace_reflection(B.from[k].p + (C.from[k].p - B.from[k].p) * m, (B.from[k].r * (1 - m) + C.from[k].r * m).unitary(), nullptr, B.from[k].dist, 0, BAND_WEIGHT, seen, shine); tl_band = -1;
					add_seen(seen, shine, 1, part, p.pixel, p.glow);
					const FogPixel& wall = B.lo[k] >= 0 ? one[B.lo[k]].seen[k] : B.seen[k];
					add_seen(wall.pixel, wall.glow, 1, back, p.pixel, p.glow);
				}
				continue;
			}
			const float t = band_edge(B, C, k), t2 = t * t * 0.5f;
			const Colour<float>& c = g_band[b].near_, & d = g_band[b + 1].near_;
			auto more = [&](float x, float y) { return x * (t - t2 - 0.5f) + y * t2; };			// the first one's part, of what a colour on a straight line from c to d counts for, less the half it has
			auto less = [&](float x, float y) { return x * (0.5f - t + t2) - y * t2; };
			add_seen(B.seen[k].pixel, B.seen[k].glow, 1, { 0, more(c.b, d.b), more(c.g, d.g), more(c.r, d.r) }, p.pixel, p.glow);
			add_seen(C.seen[k].pixel, C.seen[k].glow, 1, { 0, less(c.b, d.b), less(c.g, d.g), less(c.r, d.r) }, p.pixel, p.glow);
		}
	}
}
// A ball: what it reflects and, if it's glass, what's behind it. The sums are the ones in shade().
static void ball_layer(const TileWall& w, const std::vector<EyeHit>& hits, std::vector<FogPixel>& seen, std::vector<FogPixel>& through, int W)
{
	static thread_local std::vector<int> back, on;
	static thread_local std::vector<EyeHit> exits;
	const ZRay_Object* ball = w.face; const Material& mat = ball->material;
	const bool glass = mat.glass > 0;
	back.clear(); on.clear();
	if (glass) exits.resize(hits.size());
	for (int k = w.first; k >= 0; k = hits[k].next) {
		const EyeHit& e = hits[k];
		if (!glass) { back.push_back(k); continue; }
		const Vec3 out = (e.p - ball->s).unitary();
		const float f0 = (mat.glass - 1) / (mat.glass + 1), q = 1 - std::min(std::max(-e.r.dot(out), 0.0f), 1.0f);
		const float mirror = f0 * f0 + (1 - f0 * f0) * q * q * q * q * q;
		if (g_reflect_depth > 0 && mirror >= g_reflect_cutoff) back.push_back(k);
		if ((1 - mirror) * 0.97f < g_reflect_cutoff) continue;
		EyeHit& x = exits[k];
		x.dist = e.dist + through_glass(e.r, out, std::sqrt(ball->radius_squared), mat.glass, ball, e.p, x.p, x.r);
		on.push_back(k);
	}
	see_in([&](int k) { const Vec3 n = ball->tube >= 0 ? g_tubes[ball->tube].inwards(hits[k].p) : (ball->s - hits[k].p).unitary(); return hits[k].r - n * (2 * hits[k].r.dot(n)); }, back, hits, seen, nullptr, W, nullptr, g_reflect_depth - 1, glass ? 0.2f : mat.reflect);
	if (!glass) return;
	if (bands_of(mat) == 1) { see_in([&](int k) { return exits[k].r; }, on, exits, through, nullptr, W, nullptr, g_reflect_depth, 0.93f); return; }
	see_bands([&](int k, float n, EyeHit& x) { const EyeHit& e = hits[k]; x.dist = e.dist + through_glass(e.r, (e.p - ball->s).unitary(), std::sqrt(ball->radius_squared), n, ball, e.p, x.p, x.r); return 0; }, ball, mat, on, exits, through, W);
}
// A prism or a lens, the same way.
static void optic_layer(const TileWall& w, const std::vector<EyeHit>& hits, std::vector<FogPixel>& seen, std::vector<FogPixel>& through, int W)
{
	static thread_local std::vector<int> back, on;
	static thread_local std::vector<EyeHit> exits;
	static thread_local std::vector<Vec3> outs;
	const Optic& S = g_optics[w.face->optic]; const Material& mat = w.face->material;
	struct Loose { Loose() { tl_fog_loose = true; } ~Loose() { tl_fog_loose = false; } } loose;
	back.clear(); on.clear(); exits.resize(hits.size()); outs.resize(hits.size());
	for (int k = w.first; k >= 0; k = hits[k].next) {
		const EyeHit& e = hits[k];
		outs[k] = S.outwards(e.p);
		const float mirror = glass_mirror(mat.glass, -e.r.dot(outs[k]));
		if (g_reflect_depth > 0 && mirror >= g_reflect_cutoff) back.push_back(k);
		if ((1 - mirror) * 0.97f >= g_reflect_cutoff) on.push_back(k);
	}
	// What it reflects is faint, so it's traced for every second pixel each way. The ones between take the average of the four round
	// them, if those are on the same side of the glass and show the same thing; the rest are done too.
	auto shine = [&](const EyeHit& e, const Vec3& out) { return e.r - out * (2 * e.r.dot(out)); };
	static thread_local std::vector<int> some, rest; static thread_local std::vector<const ZRay_Object*> what; static thread_local std::vector<FogPixel> half, more;
	static thread_local std::vector<EyeHit> at; static thread_local std::vector<Vec3> turned;
	const int H = static_cast<int>(hits.size()) / W, G = (W + 1) / 2;
	some.clear(); rest.clear(); at.resize(static_cast<size_t>(G) * ((H + 1) / 2)); what.assign(at.size(), nullptr); turned.resize(at.size()); seen.resize(hits.size());
	for (auto& p : seen) p.done = false;
	auto small = [&](int x, int y) { return (y >> 1) * G + (x >> 1); };
	for (int k : back) if (!(k % W & 1) && !(k / W & 1)) { const int s = small(k % W, k / W); at[s] = hits[k]; turned[s] = outs[k]; some.push_back(s); }
	see_in([&](int s) { return shine(at[s], turned[s]); }, some, at, half, &what, G, nullptr, g_reflect_depth - 1, 0.2f);
	for (int k : back) {
		const int x = k % W, y = k / W, dx = x & 1, dy = y & 1;
		if (!dx && !dy) { seen[k] = half[small(x, y)]; continue; }
		bool same = x + dx < W && y + dy < H;
		const int c[4] = { small(x - dx, y - dy), same ? small(x + dx, y - dy) : 0, same ? small(x - dx, y + dy) : 0, same ? small(x + dx, y + dy) : 0 };
		for (int q = 0; q < 4 && same; q++) same = half[c[q]].done && what[c[q]] == what[c[0]] && turned[c[q]].dot(outs[k]) > 0.99f;
		if (!same) { rest.push_back(k); continue; }
		FogPixel& p = seen[k]; p.pixel = p.glow = { 0,0,0,0 }; p.done = true;
		for (int q : c) {
			const FogPixel& f = half[q];
			p.pixel.r += f.pixel.r * 0.25f; p.pixel.g += f.pixel.g * 0.25f; p.pixel.b += f.pixel.b * 0.25f; p.glow.r += f.glow.r * 0.25f; p.glow.g += f.glow.g * 0.25f; p.glow.b += f.glow.b * 0.25f;
		}
		p.pixel.a = half[c[0]].pixel.a;
	}
	if (!rest.empty()) { see_in([&](int k) { return shine(hits[k], outs[k]); }, rest, hits, more, nullptr, W, nullptr, g_reflect_depth - 1, 0.2f); for (int k : rest) seen[k] = more[k]; }
	auto pass = [&](int k, float n, EyeHit& x) { x.dist = hits[k].dist; return S.through(hits[k].r, hits[k].p, outs[k], n, x.p, x.r); };
	if (bands_of(mat) > 1) { see_bands(pass, w.face, mat, on, exits, through, W); return; }
	for (int k : on) pass(k, index_of(mat), exits[k]);
	see_in([&](int k) { return exits[k].r; }, on, exits, through, nullptr, W, nullptr, g_reflect_depth, 0.93f);
}
#endif

// Light and colour the pixels of a tile that hit a wall, wall by wall.
static void light_tile(std::vector<EyeHit>& hits, std::vector<FogPixel>& px, int W, ReflGrid* grid)
{
#ifdef ZRAY_SIMD
	static thread_local std::vector<TileWall> walls;
	static thread_local std::vector<FogPixel> seen, through;
	sort_by_wall(hits, walls);
	for (const TileWall& w : walls) {
		const Material& mat = w.face->material;
		if (w.face->pType == 2) {
			const bool glass = mat.glass > 0, shiny = w.face->smooth >= 0 ? false : glass || (g_reflect_depth > 0 && mat.reflect >= g_reflect_cutoff && mat.reflect > 0);
			if (w.face->optic >= 0) optic_layer(w, hits, seen, through, W);
			else if (shiny) ball_layer(w, hits, seen, through, W);
			if (shiny && is_rough(mat)) rough_take(w.face, obj_id(w.face), w.first, hits, seen);
			light_wall(w, hits, px, W, grid, g_reflect_depth, 1, shiny ? &seen : nullptr, glass ? &through : nullptr);
			continue;
		}
		const int v = g_mirror_view_of[obj_id(w.face)];
		const bool mirror = v >= 0 && mat.reflect > 0 && g_reflect_depth > 0 && mat.reflect >= g_reflect_cutoff
			&& g_option_lighting && w.face->casts_shadows && mat.upright == 0;
		if (mirror && (!is_rough(mat) || g_rough_rays == 1) && (mat.reflect >= 0.5f || g_option_reflect_full)) mirror_layer(w, hits, seen, W, g_mirror_views[v], g_reflect_depth - 1, mat.reflect);
		else if (mirror && is_rough(mat) && satin_layer(w, hits, seen, W, grid->x0, grid->y0, g_mirror_views[v], g_reflect_depth - 1, mat.reflect)) {}
		else if (mirror) shiny_layer(w, hits, seen, W, grid->x0, grid->y0, g_mirror_views[v], g_reflect_depth - 1, mat.reflect);
		if (mirror && is_rough(mat)) rough_take(w.face, obj_id(w.face), w.first, hits, seen);
		light_wall(w, hits, px, W, grid, g_reflect_depth, 1, mirror ? &seen : nullptr);
	}
#endif
}

// u, v on a sphere. Only worked out for the nearest hit.
static inline void sphere_uv(const ZRay_Object* ball, const Vec3& ii, float& u, float& v)
{
	if (ball->fin >= 0) { g_fins[ball->fin].uv(ii, u, v); return; }
	if (ball->tube >= 0) { g_tubes[ball->tube].uv(ii, u, v); return; }
	if (ball->smooth >= 0) { v = g_smooth[ball->smooth]->pack(static_cast<int>(u), ii); return; }		// u is the triangle already
	Vec3 q = (ii - ball->s).unitary();
	float qx, qy, qz;
	if (ball->material.bump != 0) { qx = q.x; qy = q.y; qz = q.z; }		// a bumpy ball's pattern stays put
	else worldToLocal(q.x, q.y, q.z, 0.5f * g_camera_angle.y * 0.0174533f, qx, qy, qz);
	u = (std::atan2(qz, qx) + Pi) / (2.0f * Pi);
	v = std::acos(qy) / Pi;
}

#ifdef ZRAY_SIMD
template<bool CLIP> ZRAY_FN static inline void nearest_plane_simd(const PlaneView& V, const Vec3& r, float Rmin, float& R, float& bestU, float& bestV, ZRay_Object*& MyFace)
{
	const ViewPlanesSoA& S = V.soa;
	const vf rx = vset(r.x), ry = vset(r.y), rz = vset(r.z), zero = vset(0.0f), tmin = vset(Rmin);
	alignas(64) float Da[ZRAY_SIMD], D2a[ZRAY_SIMD], D3a[ZRAY_SIMD];
	for (int k = 0; k < S.padded; k += ZRAY_SIMD) {
		vf D = vdot(rx, ry, rz, S.nx.data(), S.ny.data(), S.nz.data(), k);
		vm m = vand(vgt(D, zero), vlt(vld(S.tD.data() + k), vmul(vset(R), D)));
		if constexpr (CLIP) m = vand(m, vgt(vld(S.tD.data() + k), vmul(tmin, D)));
		if (!vbits(m)) continue;
		vf D2 = vdot(rx, ry, rz, S.Px.data(), S.Py.data(), S.Pz.data(), k);
		m = vand(m, vand(vge(D2, zero), vle(D2, D)));
		if (!vbits(m)) continue;
		vf D3 = vdot(rx, ry, rz, S.Qx.data(), S.Qy.data(), S.Qz.data(), k);
		m = vand(m, vand(vand(vgt(D3, zero), vlt(D3, D)), vle(vadd(D2, vmul(vld(S.cut.data() + k), D3)), D)));
		unsigned bits = vbits(m);
		if (!bits) continue;
		vst(Da, D); vst(D2a, D2); vst(D3a, D3);
		while (bits) {	// usually one lane; take them in list order like the scalar loop
			const int lane = std::countr_zero(bits); bits &= bits - 1;
			float tD = S.tD[k + lane];
			if (tD >= R * Da[lane]) continue;	// R may have shrunk since the block test
			float invD = 1.0f / Da[lane];
			R = tD * invD; bestU = D2a[lane] * invD; bestV = D3a[lane] * invD; MyFace = S.obj[k + lane];
		}
	}
}
#endif

// Nearest plane along r from V's eye, closer than R. CLIP: and further than Rmin (the mirror's distance).
template<bool CLIP> static inline void nearest_plane(const PlaneView& V, const Vec3& r, float Rmin, float& R, float& bestU, float& bestV, ZRay_Object*& MyFace)
{
#ifdef ZRAY_SIMD
	if (g_use_simd) { nearest_plane_simd<CLIP>(V, r, Rmin, R, bestU, bestV, MyFace); return; }
#endif
	for (const ViewPlane& P : V.planes)
	{
		float D = r.dot(P.n);
		if (D <= 0) continue;
		if (P.tD >= R * D) continue;	// further than current best: reject early
		if (CLIP && P.tD <= Rmin * D) continue;
		float D2 = r.dot(P.P);
		if (D2 < 0 || D2 > D) continue;
		float D3 = r.dot(P.Q);
		if (D3 <= 0 || D3 >= D || D2 + P.cut * D3 > D) continue;
		float invD = 1.0f / D;
		R = P.tD * invD; bestU = D2 * invD; bestV = D3 * invD; MyFace = P.obj;
	}
}

#ifdef ZRAY_SIMD
// Nearest of every plane, for a ray that starts at o.
// The nearest cylinder a ray meets, if nearer than R. A ray can only meet one if it comes within r of the endless line along
// its middle, and meets the ball that holds it.
ZRAY_FN static void any_tube_simd(const ViewTubes& S, const Vec3& o, const Vec3& r, float& R, ZRay_Object*& MyFace)
{
	const vf rx = vset(r.x), ry = vset(r.y), rz = vset(r.z), ox = vset(o.x), oy = vset(o.y), oz = vset(o.z), slack = vset(1.001f), bit = vset(1e-4f);
	for (int k = 0; k < S.padded; k += ZRAY_SIMD) {
		const vf dx = vld(S.dx.data() + k), dy = vld(S.dy.data() + k), dz = vld(S.dz.data() + k);
		const vf nx = vsub(vmul(ry, dz), vmul(rz, dy)), ny = vsub(vmul(rz, dx), vmul(rx, dz)), nz = vsub(vmul(rx, dy), vmul(ry, dx));
		const vf gap = vadd(vadd(vmul(vsub(ox, vld(S.ax.data() + k)), nx), vmul(vsub(oy, vld(S.ay.data() + k)), ny)), vmul(vsub(oz, vld(S.az.data() + k)), nz));
		vm m = vle(vmul(gap, gap), vadd(vmul(vmul(vld(S.rr.data() + k), slack), vadd(vadd(vmul(nx, nx), vmul(ny, ny)), vmul(nz, nz))), bit));
		if (!vbits(m)) continue;
		const vf mx = vsub(vld(S.mx.data() + k), ox), my = vsub(vld(S.my.data() + k), oy), mz = vsub(vld(S.mz.data() + k), oz), RR = vmul(vld(S.RR.data() + k), slack);
		const vf b = vadd(vadd(vmul(rx, mx), vmul(ry, my)), vmul(rz, mz)), c = vsub(vadd(vadd(vmul(mx, mx), vmul(my, my)), vmul(mz, mz)), RR);
		m = vand(m, vle(c, vmax(vmul(b, vmul(b, slack)), bit)));
		for (unsigned bits = vbits(m); bits; bits &= bits - 1) {
			const int i = k + std::countr_zero(bits);
			if (i >= S.n) break;
			if (const float t = g_tubes[S.obj[i]->tube].hit(o, r, R); t > 0) { R = t; MyFace = S.obj[i]; }
		}
	}
}
ZRAY_FN static void any_plane_simd(const AnyPlanesSoA& S, const Vec3& o, const Vec3& r, float& R, float& bestU, float& bestV, ZRay_Object*& MyFace)
{
	const vf rx = vset(r.x), ry = vset(r.y), rz = vset(r.z), ox = vset(o.x), oy = vset(o.y), oz = vset(o.z), zero = vset(0.0f);
	alignas(64) float Da[ZRAY_SIMD], Ta[ZRAY_SIMD], D2a[ZRAY_SIMD], D3a[ZRAY_SIMD];
	for (int k = 0; k < S.padded; k += ZRAY_SIMD) {
		vf D = vdot(rx, ry, rz, S.nx.data(), S.ny.data(), S.nz.data(), k);
		vf sx = vsub(vld(S.sx.data() + k), ox), sy = vsub(vld(S.sy.data() + k), oy), sz = vsub(vld(S.sz.data() + k), oz);
		vf tD = vdot(sx, sy, sz, S.nx.data(), S.ny.data(), S.nz.data(), k);
		vm m = vand(vand(vgt(D, zero), vgt(tD, zero)), vlt(tD, vmul(vset(R), D)));
		if (!vbits(m)) continue;
		vf cx = vsub(vmul(sy, rz), vmul(sz, ry)), cy = vsub(vmul(sz, rx), vmul(sx, rz)), cz = vsub(vmul(sx, ry), vmul(sy, rx));
		vf D2 = vdot(cx, cy, cz, S.bx.data(), S.by.data(), S.bz.data(), k);
		m = vand(m, vand(vge(D2, zero), vle(D2, D)));
		vf D3 = vsub(zero, vdot(cx, cy, cz, S.ax.data(), S.ay.data(), S.az.data(), k));
		m = vand(m, vand(vand(vge(D3, zero), vle(D3, D)), vle(vadd(D2, vmul(vld(S.cut.data() + k), D3)), D)));
		unsigned bits = vbits(m);
		if (!bits) continue;
		vst(Da, D); vst(Ta, tD); vst(D2a, D2); vst(D3a, D3);
		while (bits) {
			const int lane = std::countr_zero(bits); bits &= bits - 1;
			if (Ta[lane] >= R * Da[lane]) continue;
			float invD = 1.0f / Da[lane];
			R = Ta[lane] * invD; bestU = D2a[lane] * invD; bestV = D3a[lane] * invD; MyFace = S.obj[k + lane];
		}
	}
}
#endif

// Follow a ray that starts anywhere. trace() can't do this: its plane list is culled and precomputed for
// rays from the camera. Here every plane is tested the long way: s-o, then a cross product per ray.
//
// No "nudge off the surface" is needed. A plane is only hit from its front, and a ray leaving a plane
// always heads away from that front; a ray leaving a sphere has the sphere's centre behind it.
//
// `view` is set for the first bounce of a camera ray off a plane: then the planes come from the mirrored eye.
// Returns what it hit (null = sky).
static const ZRay_Object* trace_reflection(const Vec3& o, const Vec3& r, const PlaneView* view, float dist, int depth, float weight, Colour<float>& pixel, Colour<float>& glow, int tries, EyeHit* later)
{
	float R = 10000000, bestU = 0, bestV = 0;
	ZRay_Object* MyFace = nullptr;
#ifdef ZRAY_SIMD
	const bool few = later && gtl_bundled;
	const std::vector<ZRay_Object*>& view_balls = few ? gtl_bundle.balls : g_view_balls;
#else
	const std::vector<ZRay_Object*>& view_balls = g_view_balls;
#endif
	if (view) {	// distances from the mirrored eye include the `dist` already travelled
		float Rv = R;
		nearest_plane<true>(*view, r, dist, Rv, bestU, bestV, MyFace);
		if (MyFace) R = Rv - dist;
	}
	else
#ifdef ZRAY_SIMD
	if (g_use_simd) any_plane_simd(few ? gtl_bundle.planes : g_asoa, o, r, R, bestU, bestV, MyFace);
	else
#endif
	for (auto* P : g_objects_in_view)
	{
		if (P->pType != 1) continue;
		float D = r.dot(P->n);
		if (D <= 0) continue;
		Vec3 sr = P->s - o;
		float tD = sr.dot(P->n);
		if (tD <= 0 || tD >= R * D) continue;
		Vec3 c = { sr.y * r.z - sr.z * r.y, sr.z * r.x - sr.x * r.z, sr.x * r.y - sr.y * r.x };
		float D2 = P->dB.dot(c);
		if (D2 < 0 || D2 > D) continue;
		float D3 = -P->dA.dot(c);
		if (D3 < 0 || D3 > D || D2 + P->cut * D3 > D) continue;
		float invD = 1.0f / D;
		R = tD * invD; bestU = D2 * invD; bestV = D3 * invD; MyFace = P;
	}
	bool each = true;
#ifdef ZRAY_SIMD
	if (g_use_simd) { each = false; if (const ViewTubes& tubes = few ? gtl_bundle.tubes : g_view_tubes; tubes.n) any_tube_simd(tubes, o, r, R, MyFace); }
#endif
	for (auto* tob : each ? g_view_spheres : view_balls)
	{
		if (each && tob->tube >= 0) { if (const float t = g_tubes[tob->tube].hit(o, r, R); t > 0) { R = t; MyFace = tob; } continue; }		// (its ball is no closer a fit, and you can be inside that)
		Vec3 Lv = tob->s - o;
		float b = r.dot(Lv);
		if (b < 0 && (tob->smooth < 0 || Lv.dot(Lv) > tob->radius_squared)) continue;		// behind you. But you can be inside the ball that holds a mesh
		float disc = b * b - (Lv.dot(Lv) - tob->radius_squared);
		if (disc < 0) continue;
		if (tob->smooth >= 0) { float tri = 0; if (const float t = g_smooth[tob->smooth]->hit(o, r, R, tri); t > 0) { R = t; bestU = tri; MyFace = tob; } continue; }
		if (tob->fin >= 0) { if (const float t = g_fins[tob->fin].hit(o, r, R); t > 0) { R = t; MyFace = tob; } continue; }
		if (tob->optic >= 0) { if (const float t = g_optics[tob->optic].hit(o, r, R); t > 0) { R = t; MyFace = tob; } continue; }
		float t0 = b - std::sqrt(disc);
		if (t0 > 0 && t0 < R) { R = t0; MyFace = tob; }
	}
	if (g_dome_seen && g_dome.hit(o, r, R)) MyFace = &g_dome_face;

#ifdef ZRAY_SIMD
	const bool in = (few && gtl_bundle.in) || g_ground.inside(o);
#else
	const bool in = g_ground.inside(o);
#endif
	const bool crack = meet_ground(o, r, in, R, MyFace, []() -> const TriangleTree::Near* { return nullptr; });
	struct Report { float& to; const float& R; ~Report() { to = R; } } report{ tl_hit, R };	// on the way out, after any rays it led to
	if (MyFace == &g_dome_face) { const Colour<float> c = dome_colour((o + r * R - g_dome.c) * (1 / g_dome.R)); glow.r += c.r; glow.g += c.g; glow.b += c.b; return nullptr; }
	if (!MyFace) {	// sky, as in trace()
		if (crack && tries < 2) return trace_reflection(o, nudged(r, tries), view, dist, depth, weight, pixel, glow, tries + 1, later);
		if (crack && g_ground.on) return nullptr;
		if (g_sky_on) {
			add_sky(r, pixel, glow); pixel.a = SKY_ALPHA;
			if (g_fog_sigma > 0 && in) { const FogWay way = fog_way(o, r, R, in, nullptr); put_fog(fog_light(g_fog_lights, o, r, R, false, way), r, way, pixel, glow); }
			return nullptr;
		}
		pixel.r += r.x * 0.5f; pixel.g += r.z * 0.5f; pixel.b += r.y * 0.5f;
		if (g_fog_sigma > 0) add_fog(o, r, R, false, nullptr, pixel, glow);
		return nullptr;
	}

	Vec3 ii = o + r * R;
	if (later && MyFace->pType == 1) { *later = { r, ii, R, dist + R, bestU, bestV, MyFace, -1 }; return MyFace; }	// the caller lights it, and adds the fog
	if (MyFace->pType == 2) sphere_uv(MyFace, ii, bestU, bestV);
	else if (MyFace->pType == 3) { bestU = ii.z; bestV = ii.x; }
	shade(r, ii, MyFace, bestU, bestV, dist + R, depth, weight, nullptr, pixel, glow);
	if (g_fog_sigma > 0) {	// both start at 0 in every caller
		const FogWay way = fog_way(o, r, R, in, MyFace);
		put_fog(fog_light(view ? fog_near(view, FOG_FAR) : g_fog_lights, o, r, R, false, way), r, way, pixel, glow);
	}
	return MyFace;
}

float trace(Vec3& o, Vec3& r, const PixelPos* px, Colour<float>& pixel, Colour<float>& glow)		// how far away what it hit is
{
	if (g_fog_sigma <= 0 && !g_simple_tanks) return trace_eye(o, r, px, pixel, glow);
	Colour<float> seen = { 0,0,0,0 }, shine = { 0,0,0,0 };
	const ZRay_Object* hit = nullptr;
	const float T = trace_eye(o, r, px, seen, shine, &hit);
	if (g_simple_tanks) { water_view(o, r, T, seen, shine); krill_at(T, seen, shine); }
	if (g_fog_sigma > 0) add_fog(o, r, T, true, hit, seen, shine);
	pixel += seen; glow += shine;
	return T;
}

// Returns how far away the thing it hit is.
// What this pixel's block of the screen could meet of a mesh. Worked out when the first ray needs it, and good for the rest of the tile.
const int NEAR_BLOCK = 8, NEAR_ACROSS = TILE_SIZE / NEAR_BLOCK;		// pixels
const int THE_LAND = 1 << 20;		// in place of a mesh's number
struct NearLists { int smooth = -1; bool made[NEAR_ACROSS * NEAR_ACROSS] = {}, made_all = false; TriangleTree::Near all; TriangleTree::Near list[NEAR_ACROSS * NEAR_ACROSS]; };
thread_local std::vector<std::unique_ptr<NearLists>> gtl_near; thread_local int gtl_near_x = 0, gtl_near_y = 0;		// and where the tile is on the screen
static const TriangleTree::Near* near_list(int smooth, const PixelPos& px)
{
	NearLists* L = nullptr;
	for (auto& q : gtl_near) { if (q->smooth == smooth) { L = q.get(); break; } if (q->smooth < 0 && !L) L = q.get(); }
	if (!L) { gtl_near.push_back(std::make_unique<NearLists>()); L = gtl_near.back().get(); }
	if (L->smooth != smooth) { L->smooth = smooth; L->made_all = false; std::fill(std::begin(L->made), std::end(L->made), false); }
	const int bx = px.x / NEAR_BLOCK, by = px.y / NEAR_BLOCK, b = by * NEAR_ACROSS + bx;
	if (!L->made[b]) {
		L->made[b] = true;
		const Camera& C = gtl_camera; Vec3 in[4];
		auto sides = [&](int x0, int y0, int size) {		// half a pixel more on every side
			Vec3 c[4];
			for (int k = 0; k < 4; k++) c[k] = (C.screen.s - C.fp) + (C.screen.dA * (x0 + (k == 1 || k == 2 ? size - 0.5f : -0.5f))) + (C.screen.dB * (y0 + (k >= 2 ? size - 0.5f : -0.5f)));
			const Vec3 middle = c[0] + c[2];
			for (int k = 0; k < 4; k++) { in[k] = c[k].cross_product(c[(k + 1) & 3]).unitary(); if (in[k].dot(middle) < 0) in[k] = in[k] * -1; }
		};
		if (!L->made_all) { L->made_all = true; sides(gtl_near_x, gtl_near_y, TILE_SIZE); (smooth == THE_LAND ? g_ground.tree : g_smooth[smooth]->tree).gather(C.fp, in, L->all); }
		if (L->all.boxes.empty()) { L->list[b].boxes.clear(); L->list[b].from.clear(); }
		else { sides(gtl_near_x + bx * NEAR_BLOCK, gtl_near_y + by * NEAR_BLOCK, NEAR_BLOCK); TriangleTree::narrow(L->all, C.fp, in, L->list[b]); }
	}
	return &L->list[b];
}

// Working out how rock looks takes longer than finding it. So every other pixel of it, as on a chessboard, waits until the
// rest of the tile is done, and then takes the average of the four round it. Not where they differ: at an edge, a crack
// or the side of a shadow it's worked out like any other.
struct LandHit { int at, tri; Vec3 r, p; float R; };
thread_local std::vector<LandHit> gtl_land_wait;
static void fill_land(std::vector<FogPixel>& px, int W)
{
	for (const LandHit& h : gtl_land_wait) {
		FogPixel& me = px[h.at]; const FogPixel* n[4] = { &me - 1, &me + 1, &me - W, &me + W };
		float lo = 1e30f, hi = 0; bool same = std::fabs(n[0]->T + n[1]->T - 2 * h.R) < 0.004f * h.R && std::fabs(n[2]->T + n[3]->T - 2 * h.R) < 0.004f * h.R;
		for (const FogPixel* q : n) { same &= q->hit == g_ground.object; const float v = q->pixel.r + q->pixel.g + q->pixel.b; lo = std::min(lo, v); hi = std::max(hi, v); }
		if (same && hi - lo < 0.3f * hi) { for (const FogPixel* q : n) { me.pixel.r += q->pixel.r * 0.25f; me.pixel.g += q->pixel.g * 0.25f; me.pixel.b += q->pixel.b * 0.25f; } continue; }
		gtl_land_tri = h.tri; shade(h.r, h.p, g_ground.object, h.p.z, h.p.x, h.R, g_reflect_depth, 1, nullptr, me.pixel, me.glow);
	}
	gtl_land_wait.clear();
}

static float trace_eye(Vec3& o, Vec3& r_in, const PixelPos* px, Colour<float>& pixel, Colour<float>& glow, const ZRay_Object** hit, int tries, EyeHit* later)
{
	Vec3 r = r_in;
	float R = 10000000;
	ZRay_Object* MyFace = nullptr;
	float bestU = 0, bestV = 0;

	// Planes: only those facing the camera (culled once per frame). Defer all point/uv maths.
	// o is always the camera focal point, so the per-plane constants were built once in build_opt_lists().
	nearest_plane<false>(gtl_in_tile.view, r, 0, R, bestU, bestV, MyFace);
	for (auto* tob : gtl_in_tile.spheres)
	{
		if (tob->tube >= 0) { if (const float t = g_tubes[tob->tube].hit(o, r, R); t > 0) { R = t; MyFace = tob; } continue; }		// (its ball is no closer a fit, and you can be inside that)
		Vec3 Lv = tob->s - o;
		float b = r.dot(Lv);
		if (b < 0 && (tob->smooth < 0 || Lv.dot(Lv) > tob->radius_squared)) continue;		// behind you. But you can be inside the ball that holds a mesh
		float c = Lv.dot(Lv) - tob->radius_squared;
		float disc = b * b - c;
		if (disc < 0) continue;
		if (tob->smooth >= 0) { float tri = 0; if (const float t = g_smooth[tob->smooth]->hit(o, r, R, tri, px && !tries && !g_option_antialias ? near_list(tob->smooth, *px) : nullptr); t > 0) { R = t; bestU = tri; MyFace = tob; } continue; }
		if (tob->fin >= 0) { if (const float t = g_fins[tob->fin].hit(o, r, R); t > 0) { R = t; MyFace = tob; } continue; }
		if (tob->optic >= 0) { if (const float t = g_optics[tob->optic].hit(o, r, R); t > 0) { R = t; MyFace = tob; } continue; }
		float sq = std::sqrt(disc);
		float t0 = b - sq; if (t0 < 0) { if (tob->material.geodesic > 0) continue; t0 = b + sq; }		// a dome is only a shell, seen from outside
		if (t0 > 0 && t0 < R) { R = t0; MyFace = tob; }
	}
	if (g_dome_seen && g_dome.hit(o, r, R)) MyFace = &g_dome_face;

	const bool crack = meet_ground(o, r, g_eye_in, R, MyFace, [&]() -> const TriangleTree::Near* { return px && !tries && !g_option_antialias ? near_list(THE_LAND, *px) : nullptr; });
	tl_eye_met = MyFace;
	if (MyFace == &g_dome_face) { if (hit) *hit = &g_dome_face;		// indoors, for the mist: not the sky
	 const Colour<float> c = dome_colour((o + r * R - g_dome.c) * (1 / g_dome.R)); glow.r += c.r; glow.g += c.g; glow.b += c.b; return R; }
	if (hit) *hit = MyFace;
	if (!MyFace) {
		if (crack && tries < 2) { Vec3 r2 = nudged(r, tries); return trace_eye(o, r2, px, pixel, glow, hit, tries + 1, later); }
		if (crack && g_ground.on) return 1;
		if (g_sky_on) { add_sky(r, pixel, glow); pixel.a += SKY_ALPHA; return R; }
		pixel.g += r.z * 0.5f; pixel.r += r.x * 0.5f; pixel.b += r.y * 0.5f;
		return R;
	}

	Vec3 ii = o + r * R;
	if (MyFace->pType == 2) sphere_uv(MyFace, ii, bestU, bestV);
	if (later && MyFace->pType != 3) { *later = { r, ii, R, R, bestU, bestV, MyFace, -1 }; return R; }
	else if (MyFace->pType == 3) {
		if (later && g_ground.cliff.on && ((px->x + px->y) & 1) && px->x > 0 && px->y > 0 && px->x < TILE_SIZE - 1 && px->y < TILE_SIZE - 1) { gtl_land_wait.push_back({ px->y * TILE_SIZE + px->x, gtl_land_tri, r, ii, R }); return R; }
		bestU = ii.z; bestV = ii.x;
	}

	shade(r, ii, MyFace, bestU, bestV, R, g_reflect_depth, 1, px, pixel, glow);
	return R;
}

// Far off, a leaf is no bigger than a pixel, and one ray either hits it or doesn't: walk, and the tree sparkles. So where there's
// a far tree, each pixel gets four more rays and the average. It comes in little by little with distance, so nothing jumps.
const float LEAVES_FROM = 1250, LEAVES_TO = 1700;		// the extra rays count for nothing at the first, and fully from the second
static void far_leaves(std::vector<FogPixel>& px, int W)
{
	for (size_t n = 0; n < gtl_near.size(); n++) {
		NearLists& L = *gtl_near[n];
		if (L.smooth < 0 || L.smooth == THE_LAND || !L.made_all || L.all.boxes.empty() || !g_smooth[L.smooth]->trunk) continue;
		const float w = std::min((Vec3(g_smooth[L.smooth]->middle() - gtl_camera.fp).length() - LEAVES_FROM) / (LEAVES_TO - LEAVES_FROM), 1.0f) * 0.2f;
		if (w <= 0) continue;
		for (int b = 0; b < NEAR_ACROSS * NEAR_ACROSS; b++) {
			if (!L.made[b] || L.list[b].boxes.empty()) continue;
			const float from = L.list[b].from[0];
			for (int k = 0; k < NEAR_BLOCK * NEAR_BLOCK; k++) {
				const int x = b % NEAR_ACROSS * NEAR_BLOCK + k % NEAR_BLOCK, y = b / NEAR_ACROSS * NEAR_BLOCK + k / NEAR_BLOCK;
				FogPixel& p = px[static_cast<size_t>(y) * W + x];
				if (p.T < from) continue;		// something nearer is in front of it
				const PixelPos at = { nullptr, x, y };
				Colour<float> sum = { 0,0,0,0 }, shine = { 0,0,0,0 };
				static const float OFF[4][2] = { { -0.125f, -0.375f }, { 0.375f, -0.125f }, { 0.125f, 0.375f }, { -0.375f, 0.125f } };
				for (const auto& o : OFF) {
					Colour<float> c = { 0,0,0,0 }, g = { 0,0,0,0 };
					Vec3 r = ((gtl_camera.screen.s - gtl_camera.fp) + (gtl_camera.screen.dA * (gtl_near_x + x + o[0])) + (gtl_camera.screen.dB * (gtl_near_y + y + o[1]))).unitary();
					trace(gtl_camera.fp, r, &at, c, g);
					sum.r += c.r; sum.g += c.g; sum.b += c.b; shine.r += g.r; shine.g += g.g; shine.b += g.b;
				}
				const float keep = 1 - 4 * w;
				p.pixel.r = p.pixel.r * keep + sum.r * w; p.pixel.g = p.pixel.g * keep + sum.g * w; p.pixel.b = p.pixel.b * keep + sum.b * w;
				p.glow.r = p.glow.r * keep + shine.r * w; p.glow.g = p.glow.g * keep + shine.g * w; p.glow.b = p.glow.b * keep + shine.b * w;
			}
		}
	}
}

inline bool trace_light(Vec3& o, Vec3& r, ZRay_Object* OBJ) { return false; }


#ifdef ZRAY_SIMD
static void fill_shadow_soa(const std::vector<ShadowPlane>& V, ShadowPlanesSoA& S)
{
	S.n = static_cast<int>(V.size()); S.padded = pad_to_simd(S.n);
	for (auto* v : { &S.nx, &S.ny, &S.nz, &S.ax, &S.ay, &S.az, &S.bx, &S.by, &S.bz, &S.D1, &S.ka, &S.kb, &S.lenA, &S.lenB, &S.a2, &S.b2, &S.q }) v->assign(S.padded, 0.0f);
	S.id.assign(S.padded, -2); S.obj.assign(S.padded, nullptr);
	for (int k = 0; k < S.n; k++) {
		const ShadowPlane& P = V[k];
		S.nx[k] = P.nu.x; S.ny[k] = P.nu.y; S.nz[k] = P.nu.z;
		S.ax[k] = P.dAu.x; S.ay[k] = P.dAu.y; S.az[k] = P.dAu.z;
		S.bx[k] = P.dBu.x; S.by[k] = P.dBu.y; S.bz[k] = P.dBu.z;
		S.D1[k] = P.D1; S.ka[k] = P.ka; S.kb[k] = P.kb; S.lenA[k] = P.lenA; S.lenB[k] = P.lenB; S.a2[k] = P.a2; S.b2[k] = P.b2; S.q[k] = P.q;
		S.id[k] = obj_id(P.obj); S.obj[k] = P.obj;
	}
}
#endif

#ifdef ZRAY_SIMD
static void fill_view_soa(PlaneView& V)
{
	ViewPlanesSoA& S = V.soa;
	S.n = static_cast<int>(V.planes.size()); S.padded = pad_to_simd(S.n);
	for (auto* v : { &S.nx, &S.ny, &S.nz, &S.Px, &S.Py, &S.Pz, &S.Qx, &S.Qy, &S.Qz, &S.cut }) v->assign(S.padded, 0.0f);
	S.tD.assign(S.padded, 1.0f); S.obj.assign(S.padded, nullptr);
	for (int k = 0; k < S.n; k++) {
		const ViewPlane& P = V.planes[k];
		S.nx[k] = P.n.x; S.ny[k] = P.n.y; S.nz[k] = P.n.z;
		S.Px[k] = P.P.x; S.Py[k] = P.P.y; S.Pz[k] = P.P.z;
		S.Qx[k] = P.Q.x; S.Qy[k] = P.Q.y; S.Qz[k] = P.Q.z;
		S.tD[k] = P.tD; S.obj[k] = P.obj; S.cut[k] = P.cut;
	}
}
#endif

static void build_plane_view(PlaneView& V, const Vec3& eye, const std::vector<ZRay_Object*>& list)
{
	V.eye = eye;
	V.planes.clear();
	for (auto* o : list) {
		Vec3 sr = o->s - eye;
		ViewPlane P;
		P.n = o->n;
		P.P = o->dB.cross_product(sr);
		P.Q = sr.cross_product(o->dA);
		P.tD = sr.dot(o->n);
		P.obj = o; P.cut = o->cut;
		if (P.tD > 0) V.planes.push_back(P);	// facing the eye
	}
#ifdef ZRAY_SIMD
	fill_view_soa(V);
#endif
}

// Of everything the camera can see, what could show in this tile? Usually two or three walls out of forty. Each test
// nearest_plane() makes is which side of a flat boundary the ray is on, so if all four corners of the tile are on the
// wrong side of one, every ray between them is too. The tile is taken 2 pixels bigger all round, for rounding.
static void start_tile(int x0, int y0, int size)
{
	TileView& t = gtl_in_tile;
	const Camera& C = gtl_camera;
	gtl_near_x = x0; gtl_near_y = y0;
	for (auto& q : gtl_near) { q->smooth = -1; }
	Vec3 c[4];
	for (int k = 0; k < 4; k++) {
		const float x = static_cast<float>(k == 1 || k == 2 ? x0 + size + 2 : x0 - 2), y = static_cast<float>(k >= 2 ? y0 + size + 2 : y0 - 2);	// in order round the edge
		c[k] = (C.screen.s - C.fp) + (C.screen.dA * x) + (C.screen.dB * y);
	}
	t.view.eye = g_eye_view.eye;
	t.view.planes.clear();
	for (const ViewPlane& P : g_eye_view.planes) {
		int out[5] = { 0,0,0,0,0 };
		for (const Vec3& r : c) {
			const float D = r.dot(P.n), D2 = r.dot(P.P), D3 = r.dot(P.Q);
			out[0] += D <= 0; out[1] += D2 < 0; out[2] += D2 + P.cut * D3 > D; out[3] += D3 < 0; out[4] += D3 > D;
		}
		if (out[0] < 4 && out[1] < 4 && out[2] < 4 && out[3] < 4 && out[4] < 4) t.view.planes.push_back(P);
	}
#ifdef ZRAY_SIMD
	fill_view_soa(t.view);
#endif
	t.spheres.clear();
	const Vec3 middle = c[0] + c[2];
	for (auto* b : g_view_spheres) {
		const Vec3 q = b->s - C.fp; const float R = std::sqrt(b->radius_squared);
		bool in = true;
		for (int k = 0; k < 4 && in; k++) {
			Vec3 n = c[k].cross_product(c[(k + 1) & 3]).unitary();
			if (n.dot(middle) < 0) n = n * -1;		// pointing into the tile
			if (b->smooth >= 0) {		// its box is a closer fit than the ball
				const SmoothMesh& M = *g_smooth[b->smooth];
				in = (Vec3{ n.x > 0 ? M.hi.x : M.lo.x, n.y > 0 ? M.hi.y : M.lo.y, n.z > 0 ? M.hi.z : M.lo.z } - C.fp).dot(n) > 0;
			}
			else if (b->tube >= 0) { const Tube& T = g_tubes[b->tube]; in = std::max((T.a - C.fp).dot(n), (T.b - C.fp).dot(n)) > -T.r; }
			else in = q.dot(n) > -R;
		}
		if (in) t.spheres.push_back(b);
	}
}

void build_opt_lists()
{
	// OPT 10: one mask slot per (light, object); throw a light's masks away if the light has moved.
	// Runs while the render threads are idle, so no locking is needed.
	if (g_masks.size() != g_lights.size() * g_objects.size()) {
		g_masks.clear();
		for (size_t k = 0; k < g_lights.size() * g_objects.size(); k++) g_masks.push_back(std::make_unique<ShadowMask>());
		g_mask_light_pos.assign(g_lights.size(), Vec3{ 1e30f, 1e30f, 1e30f });
		g_mask_wait.assign(g_lights.size(), 0);
	}
	{	// a sphere round the spinning box
		std::vector<Vec3> pts;
		for (auto* o : g_objects_shadowers) {
			if (o->pType != 1 || !is_dynamic_object(o)) continue;
			for (Vec3 c : { o->s, o->s + o->dA, o->s + o->dB, o->s + o->dA + o->dB }) pts.push_back(c);
		}
		g_dyn_radius2 = -1;
		if (!pts.empty()) {
			Vec3 c = { 0, 0, 0 };
			for (auto& q : pts) c = c + q;
			c = c * (1.0f / pts.size());
			float R = 0;
			for (size_t k = 0; k < pts.size(); k++) { Vec3 d = pts[k] - c; R = std::max(R, std::sqrt(d.dot(d))); }
			R += 1.0f;	// margin for rounding
			g_dyn_centre = c; g_dyn_radius = R; g_dyn_radius2 = R * R;
		}
	}
	for (size_t l = 0; l < g_lights.size(); l++) {
		const Vec3& p = g_lights[l].s, & q = g_mask_light_pos[l];
		if (g_mask_wait[l] > 0) g_mask_wait[l]--;
		if (p.x == q.x && p.y == q.y && p.z == q.z && g_mask_soft == g_soft_shadows) continue;
		for (size_t k = 0; k < g_objects.size(); k++) {
			ShadowMask& M = *g_masks[l * g_objects.size() + k];
			M.clear();
		}
		for (auto& M : g_smooth) M->forget(l);
		if (q.x < 1e29f) g_mask_wait[l] = 10;
		g_mask_light_pos[l] = p;
	}

	g_mask_soft = g_soft_shadows;
	find_ao_movers();
	if (g_rough_round.size() != g_objects.size()) g_rough_round.resize(g_objects.size());
	for (size_t k = 0; k < g_objects.size(); k++) if (g_objects[k].material.rough > 0 && !g_rough_round[k]) g_rough_round[k] = std::make_unique<RoughRound>();
	g_fin_frame++;

	g_eye_in = g_ground.inside(g_camera.fp);
	g_sunny = has_sun();
	g_view_planes.clear(); g_view_spheres.clear(); g_view_balls.clear(); g_view_tubes.obj.clear();
	for (auto* o : g_objects_in_view) {
		if (o->pType == 1) { if ((o->s - g_camera.fp).dot(o->n) > 0) g_view_planes.push_back(o); }
		else if (o->pType == 2) { g_view_spheres.push_back(o); (o->tube >= 0 ? g_view_tubes.obj : g_view_balls).push_back(o); }
	}
#ifdef ZRAY_SIMD
	{
		ViewTubes& S = g_view_tubes; S.n = static_cast<int>(S.obj.size()); S.padded = pad_to_simd(S.n);
		for (auto* v : { &S.ax, &S.ay, &S.az, &S.dx, &S.dy, &S.dz, &S.rr, &S.mx, &S.my, &S.mz, &S.RR }) v->assign(S.padded, 0.0f);
		for (int k = 0; k < S.n; k++) {
			const Tube& T = g_tubes[S.obj[k]->tube]; const Vec3 m = S.obj[k]->s;
			S.ax[k] = T.a.x; S.ay[k] = T.a.y; S.az[k] = T.a.z; S.dx[k] = T.axis.x; S.dy[k] = T.axis.y; S.dz[k] = T.axis.z; S.rr[k] = T.r * T.r;
			S.mx[k] = m.x; S.my[k] = m.y; S.mz[k] = m.z; S.RR[k] = S.obj[k]->radius_squared;
		}
	}
#endif
	build_plane_view(g_eye_view, g_camera.fp, g_view_planes);

	// One mirrored eye per reflective plane the camera can see.
	g_mirror_view_of.assign(g_objects.size(), -1);
	size_t views = 0;
	for (auto* M : g_view_planes) {
		if (M->material.reflect <= 0 || g_reflect_depth == 0) continue;
		std::vector<ZRay_Object*> seen;
		for (auto* o : g_objects_in_view) {
			if (o->pType != 1 || o == M) continue;
			// Only what's at least partly in front of the mirror (nu points behind it).
			bool front = false;
			for (Vec3 c : { o->s, o->s + o->dA, o->s + o->dB, o->s + o->dA + o->dB }) front |= (c - M->s).dot(M->nu) < 0;
			if (front) seen.push_back(o);
		}
		if (g_mirror_views.size() <= views) g_mirror_views.emplace_back();
		const Vec3 fp = g_camera.fp;
		build_plane_view(g_mirror_views[views], fp + M->nu * (2 * (M->s - fp).dot(M->nu)), seen);
		g_mirror_views[views].mirror = M->nu;
		g_mirror_view_of[obj_id(M)] = static_cast<int>(views++);
	}
#ifdef ZRAY_SIMD
	{	// every plane, whichever way it faces: a reflection can see what the camera can't
		AnyPlanesSoA& S = g_asoa;
		S.obj.clear();
		for (auto* o : g_objects_in_view) if (o->pType == 1) S.obj.push_back(o);
		S.n = static_cast<int>(S.obj.size()); S.padded = pad_to_simd(S.n);
		S.obj.resize(S.padded, nullptr);
		for (auto* v : { &S.nx, &S.ny, &S.nz, &S.sx, &S.sy, &S.sz, &S.ax, &S.ay, &S.az, &S.bx, &S.by, &S.bz, &S.cut }) v->assign(S.padded, 0.0f);
		for (int k = 0; k < S.n; k++) {
			const ZRay_Object& P = *S.obj[k];
			S.nx[k] = P.n.x; S.ny[k] = P.n.y; S.nz[k] = P.n.z;
			S.sx[k] = P.s.x; S.sy[k] = P.s.y; S.sz[k] = P.s.z;
			S.ax[k] = P.dA.x; S.ay[k] = P.dA.y; S.az[k] = P.dA.z;
			S.bx[k] = P.dB.x; S.by[k] = P.dB.y; S.bz[k] = P.dB.z; S.cut[k] = P.cut;
		}
	}
#endif
	g_light_shadowers.resize(g_lights_active.size());
	for (size_t i = 0; i < g_lights_active.size(); i++) {
		auto& LL = g_light_shadowers[i];
		LL.planes.clear(); LL.spheres.clear(); LL.st_planes.clear(); LL.st_spheres.clear(); LL.dyn_planes.clear(); LL.dyn_spheres.clear(); LL.glass.clear(); LL.mov_planes.clear(); LL.mov_block.clear();
		Vec3 ls = g_lights_active[i]->s;
		LL.lamp = g_lights_active[i]->size * g_soft_shadows;
		LL.hill = g_ground.on && g_lights_active[i]->Type == 3;
		for (auto* o : g_objects_shadowers) {
			if (o->pType == 3 || (g_lights_active[i]->stays_in && !o->indoors)) continue;
			if (g_lights_active[i]->kept_in >= 0 && o->room >= 0 && o->room != g_lights_active[i]->kept_in) continue;
			if (o->pType == 1) {
				Vec3 sr = o->s - ls;
				float D1 = sr.dot(o->nu);
				if (D1 < 0) continue;	// plane only blocks rays from its front side (same test as original D>0)
				if (const float reach = g_lights_active[i]->reach; reach > 0 && (D1 >= reach || (sr + o->dA * 0.5f + o->dB * 0.5f).length() - 0.5f * (o->dA_len + o->dB_len) >= reach)) continue;
				LL.planes.push_back(ShadowPlane(o, sr, D1));
				if (o->moving) { LL.mov_planes.push_back(LL.planes.back()); LL.mov_block.push_back(o->block); }
				else (is_dynamic_object(o) ? LL.dyn_planes : LL.st_planes).push_back(LL.planes.back());
			}
			else if (o->material.glass > 0) LL.glass.push_back(o);
			else {
				if (const float reach = g_lights_active[i]->reach; reach > 0) {		// a ball further off than the light goes shades nothing that's lit
					const Vec3 d = o->s - ls;
					const float R = std::sqrt(o->radius_squared) + reach;
					if (d.dot(d) >= R * R) continue;
				}
				LL.spheres.push_back(o);
				(is_dynamic_object(o) || o->moving ? LL.dyn_spheres : LL.st_spheres).push_back(o);
			}
		}
		// Each still ball's own short list: a ball can shade it only if it touches the tube from the lamp to it, as wide
		// as the lamp or the ball, whichever is wider.
		LL.ball_list_of.clear(); LL.ball_lists.clear();
		if (LL.st_spheres.size() > 8) {
			LL.ball_list_of.assign(g_objects.size(), -1);
			std::vector<ZRay_Object*> balls = LL.st_spheres;
			for (auto* o : g_view_spheres) if (!o->shades && o->material.glass <= 0 && !is_dynamic_object(o)) balls.push_back(o);	// ones that throw no shadow (a fin, say) are still shaded
			for (auto* b : balls) {
				const Vec3 lb = b->s - ls;
				const float lb2 = std::max(lb.dot(lb), 1e-6f), wide = std::max(std::sqrt(b->radius_squared), LL.lamp);
				std::vector<ZRay_Object*> near_;
				for (auto* c : LL.st_spheres) {
					if (c == b && c->smooth < 0) continue;
					const Vec3 lc = c->s - ls;
					const float t = std::min(std::max(lc.dot(lb) / lb2, 0.0f), 1.0f);
					const Vec3 d = lc - lb * t;
					const float R = std::sqrt(c->radius_squared) + wide;
					if (d.dot(d) < R * R) near_.push_back(c);
				}
				LL.ball_list_of[obj_id(b)] = static_cast<int32_t>(LL.ball_lists.size());
				LL.ball_lists.push_back(std::move(near_));
			}
		}
		for (auto* o : g_view_spheres) if (o->smooth >= 0) {
			SmoothMesh& M = *g_smooth[o->smooth];
			if (i == 0 && (M.trunk || (o->material.scatter > 0 && g_option_scatter))) scatter_look(*o);
			M.clear.resize(g_lights_active.size());
			const Vec3 to = o->s - ls; const float wide = std::max(std::sqrt(o->radius_squared), LL.lamp), len = std::max(to.length(), 1e-3f);
			bool clear = !near_box(ls, to, len, wide);
			for (size_t b = 0; b < g_mov_blocks.size() && clear; b++) clear = !(g_mov_blocks[b].moving && near_block(b, ls, to, len, wide));
			for (auto* list : { &LL.dyn_spheres, &LL.glass }) for (auto* sp : *list) {
				const Vec3 at = sp->s - ls; const float t = std::min(std::max(at.dot(to) / (len * len), 0.0f), 1.0f), R = std::sqrt(sp->radius_squared) + wide;
				const Vec3 d = at - to * t;
				if (d.dot(d) < R * R) { clear = false; break; }
			}
			const float reach = g_lights_active[i]->reach;
			const Vec3 off = { std::max(std::max(M.lo.x - ls.x, ls.x - M.hi.x), 0.0f), std::max(std::max(M.lo.y - ls.y, ls.y - M.hi.y), 0.0f), std::max(std::max(M.lo.z - ls.z, ls.z - M.hi.z), 0.0f) };
			M.clear[i] = reach > 0 && off.dot(off) >= reach * reach ? 2 : clear;
		}
#ifdef ZRAY_SIMD
		g_lsoa.resize(g_lights_active.size()); g_lsoa_static.resize(g_lights_active.size());
		fill_shadow_soa(LL.planes, g_lsoa[i]);
		fill_shadow_soa(LL.st_planes, g_lsoa_static[i]);
#endif
	}
	scatter_tick();
	build_fog();
	water_tick();
}
void threads_clear() {

	// Let any frame in flight finish, then ask the (now idle) threads to exit and wake them.
	frame_collect();
	gatm_threads_exit_now.store(true);
	gatm_frame_gen.fetch_add(1);
	gatm_frame_gen.notify_all();

	for (auto& th : g_threads) {
		th.join();
	}

	g_threads.clear();
	gatm_threads_exit_now.store(false);
	g_threads_allocated = 0;
}



bool g_show_panel = false;	// the settings panel (key Tab)

// ---- Places to jump to -------------------------------------------------------------------------------------------
// Key F1 goes to the next of these, in the order world.json lists them ("places"), and round again. "Next" is after
// the place you're in now, however you got there; somewhere that isn't on the list (a hallway), after the last one.
struct Place { std::string name; Vec3 s; float turn = 0, tilt = 0; };
std::vector<Place> g_places;
size_t g_place = 0;				// the last one you were seen in

static size_t next_place()
{
	auto outside = [](const Vec3& p) { return room_at(p) < 0 && g_ground.on && !g_ground.inside(p); };
	const int room = room_at(g_camera_position);
	float near_ = 1e30f;		// the one you're at: the nearest in the same room, or outdoors
	for (size_t i = 0; i < g_places.size(); i++)
		if (room_at(g_places[i].s) == room && outside(g_places[i].s) == outside(g_camera_position)) if (const float d = Vec3(g_places[i].s - g_camera_position).length(); d < near_) { near_ = d; g_place = i; }
	return (g_place + 1) % g_places.size();
}

// A bar that's always there, and a panel listing every key, what it does and what it's set to.
// SDL's debug font is 8 x 8 pixels.
static void text(SDL_Renderer* renderer, float x, float y, SDL_Color c, const std::string& s)
{
	SDL_SetRenderDrawColor(renderer, c.r, c.g, c.b, 255);
	SDL_RenderDebugText(renderer, x, y, s.c_str());
}

static void render_settings_panel(SDL_Renderer* renderer)
{
	const SDL_Color HEAD = { 255, 210, 90, 255 }, KEY = { 130, 200, 255, 255 }, NAME = { 215, 215, 215, 255 };
	const SDL_Color ON = { 90, 255, 90, 255 }, OFF = { 130, 130, 130, 255 };
	const float X = 8, Y = 24, W = 392, ROW = 13;

	struct Row { std::string key, name, value; bool on; };		// no key = a heading
	auto flag = [](const char* key, const char* name, bool v) { return Row{ key, name, v ? "on" : "off", v }; };
	auto num = [](const char* key, const char* name, std::string v, bool on = true) { return Row{ key, name, v, on }; };
	const Row rows[] = {
		{ "", "FEATURES" },
		num("F1", "Next place", g_places.empty() ? "none" : g_places[next_place()].name, !g_places.empty()),
		flag("F2", "Emissive materials", g_option_glow),
		flag("F3", "Global illumination (radiosity)", g_option_bounce && g_option_ambient && g_bounce > 0),
		flag("F4", "Ambient occlusion", g_option_ao && g_option_ambient),
		num("F5", "Volumetric fog", g_fog && g_fog_density > 0 ? std::format("x{}", g_fog) : "off", g_fog > 0 && g_fog_density > 0),
		num("F6", "Soft shadows (area lights)", g_soft_shadows ? std::format("x{}", g_soft_shadows) : "hard", g_soft_shadows > 0),
		flag("F7", "Subsurface scattering", g_option_scatter),
		flag("F8", "Chromatic dispersion", g_option_dispersion),
		flag("F9", "Bloom", g_option_bloom && g_bloom > 0),
		flag("F10", "Diffuse transmission (leaves)", g_option_through),
		flag("F11", "Glossy reflections (off: sharp)", g_option_rough),
		num("F12", "Depth of field (- / = fine)", g_option_focus ? std::format("{:.3g}", std::round(g_focus_aperture * 100) / 100) : "off", g_option_focus),
		flag("1", "Ray-traced reflections", g_reflect_depth > 0),
		{ "", "LIGHTING" },
		flag("L", "Lighting", g_option_lighting),
		flag("Q", "Shadows", g_option_shadows),
		flag("E", "Ambient light (F3, F4 need it)", g_option_ambient),
		flag("K", "Draw the lamps", g_option_render_lights),
		num(", / .", "Time of day", g_sky_on ? std::format("{:02}:{:02}", static_cast<int>(g_sky_time), static_cast<int>(g_sky_time * 60) % 60) : "no sky", g_sky_on),
		{ "", "MATERIALS" },
		flag("T", "Texture mapping", g_option_textures),
		flag("B", "Normal mapping (bumps)", g_option_bump),
		flag("G", "Specular highlights", g_option_specular),
		flag("U", "Glass sphere (refraction)", g_option_glass),
		{ "", "SPEED AND QUALITY" },
		num("V", "Reflection depth (max bounces)", g_reflect_depth ? std::format("{}", g_reflect_depth) : "off", g_reflect_depth > 0),
		flag("F", "Full-resolution reflections", g_option_reflect_full),
		flag("J", "Anti-aliasing (slow)", g_option_antialias),
		flag("C", "Shadow cache", g_option_shadow_cache),
		num("Z / X", "Pixel step", std::format("{}", g_screen_divisor)),
		num("N / M", "Threads", std::format("{}", g_threads_requested)),
		flag("I", "Overexposure warning (pink)", g_option_overexposed),
		num("R", "Reset best frame time", std::format("{} ms", g_render_timer_lowest)),
		{ "", "CAMERA" },
		num("WASD", "Move (or arrows)", std::format("{:.0f} {:.0f} {:.0f}", g_camera_position.x, g_camera_position.y, g_camera_position.z)),
		num("Mouse", "Look (also Y / H)", std::format("{:.0f} {:.0f}", g_camera_angle.y, g_camera_angle.x)),
		num("Shift", "Faster (Ctrl = slower)", std::format("x{}", g_movement_multiplier)),
		num("[ / ]", "Mouse speed", std::format("{:.2f}", g_mouse_sensitivity)),
		num("O / P", "Focal length (zoom)", std::format("{}", g_eye)),
		num("Click", "Use, or hold a ball or block", "", true),
		num("Esc", "Let go of the mouse", g_mouse_captured ? "held" : "free", g_mouse_captured),
	};

	float h = 10;
	for (const Row& r : rows) h += r.key.empty() ? ROW + 7 : ROW;
	SDL_SetRenderDrawColor(renderer, 0, 20, 0, 190);
	SDL_FRect box = { .x = X, .y = Y, .w = W, .h = h };
	SDL_RenderFillRect(renderer, &box);

	float y = Y + 3;
	for (const Row& r : rows) {
		if (r.key.empty()) { y += 7; text(renderer, X + 8, y, HEAD, r.name); y += ROW; continue; }
		text(renderer, X + 16, y, KEY, r.key);
		text(renderer, X + 80, y, NAME, r.name);
		text(renderer, X + W - 8 - r.value.size() * 8.0f, y, r.on ? ON : OFF, r.value);
		y += ROW;
	}
}

static void render_aim_dot(SDL_Renderer* renderer);
std::vector<std::string> g_problems;		// what went wrong while the world was loading, to show for a while

void render_text_overlay(SDL_Renderer* renderer)
{
	static Uint64 since = 0;
	if (!since) since = SDL_GetTicks();
	if (!g_problems.empty() && SDL_GetTicks() - since < 30000) {
		std::vector<std::string> lines;		// a long one goes on to the next line, broken at a space
		const size_t wide = SCREEN_WIDTH / 8 - 2;
		for (std::string s : g_problems) {
			while (s.size() > wide) { size_t cut = s.rfind(' ', wide); if (cut == std::string::npos || cut < wide / 2) cut = wide; lines.push_back(s.substr(0, cut)); s = "    " + s.substr(s[cut] == ' ' ? cut + 1 : cut); }
			lines.push_back(s);
		}
		const size_t most = std::min<size_t>(lines.size(), 10);
		SDL_SetRenderDrawColor(renderer, 60, 20, 0, 210);
		SDL_FRect box = { .x = 0, .y = SCREEN_HEIGHT - 10 - most * 14.0f, .w = SCREEN_WIDTH, .h = 10 + most * 14.0f };
		SDL_RenderFillRect(renderer, &box);
		for (size_t k = 0; k < most; k++) text(renderer, 8, box.y + 7 + k * 14, { 255, 210, 90, 255 }, lines[k]);
	}
	// FPS = frames presented over the last ~2 seconds. (The old low-pass filter mixed ms and ms*100,
	// so it really showed 1000 / (0.95 * the last frame's time), which jumps around and reads ~5% high.)
	static Uint64 fps_t0 = 0; static int fps_frames = 0; static float fps_avg = 0;
	Uint64 now = SDL_GetTicks();
	if (fps_t0 == 0) fps_t0 = now;
	fps_frames++;
	if (now - fps_t0 >= 2000) { fps_avg = fps_frames * 1000.0f / static_cast<float>(now - fps_t0); fps_frames = 0; fps_t0 = now; }
	if (g_render_timer > 0 && g_render_timer < g_render_timer_lowest) g_render_timer_lowest = g_render_timer;	// 0 = no frame collected yet

	SDL_SetRenderDrawColor(renderer, 0, 20, 0, 190);
	SDL_FRect bar = { .x = 0, .y = 0, .w = SCREEN_WIDTH, .h = 18 };
	SDL_RenderFillRect(renderer, &bar);
	text(renderer, 8, 5, { 90, 255, 90, 255 }, std::format("{:.1f} fps   {} ms a frame (best {})   {} threads   {}x{}", fps_avg, g_render_timer, g_render_timer_lowest, g_threads_requested, SCREEN_WIDTH, SCREEN_HEIGHT));
	const std::string scene = g_places.empty() ? g_world_file : std::format("F1: jump to {}", g_places[next_place()].name);
	text(renderer, (SCREEN_WIDTH + 80 - scene.size() * 8.0f) / 2, 5, { 255, 210, 90, 255 }, scene);
	const std::string hint = std::format("{}   Tab: {} settings", g_mouse_captured ? "Esc: let go of the mouse" : "Click: look with the mouse", g_show_panel ? "hide" : "show");
	text(renderer, SCREEN_WIDTH - 8 - hint.size() * 8.0f, 5, { 130, 200, 255, 255 }, hint);

	render_aim_dot(renderer);
	if (g_show_panel) render_settings_panel(renderer);
}

bool copy_obj = false;
inline void transform_camera()
{
	// Reset camera before translation.
	set_plane(g_camera.screen, { 0, 0, -static_cast <float>(g_eye) }, { 1, 0, 0 }, { 0, 1, 0 });
	g_camera.fp = { 0, 0, 0 };
	//g_camera.fp.x 

	Matrix44 mtrx;
	
	mtrx.ident();
	mtrx.rotate(g_camera_angle);
	// screen plane rotate around the origion (center of screen).
	mtrx.transform(g_camera.screen.dA);
	mtrx.transform(g_camera.screen.dB);
	// camera positions are also translated.
	mtrx.translate(g_camera_position);
	mtrx.transform(g_camera.screen.s);
	mtrx.transform(g_camera.fp);
	g_camera.screen.pre_compute();

	g_lights[0].s = g_camera.fp + (g_camera.screen.nu * 50);
	g_lights[0].s = g_lights[0].s + (g_camera.screen.dA * 50);
	g_lights[0].s.y += 30;
	g_lights[0].direction = g_camera.screen.s;

	g_objects[0].s = g_lights[0].s;

	// Now the camera is setup, we can consider optimizing the objects and 
	// lights to be included in the trace() operations.

	// TODO: Currently everything is included. 

	long b=0,c=0;


	g_objects_shadowers.clear();
	//g_objects_shadowers.reserve(g_objects_cnt);
	g_objects_in_view.clear();
	//g_objects_in_view.reserve(g_objects_cnt);


	// Deep inside the hill, where you can't see down the tunnel as far as sunlight reaches, nothing outside matters.
	extern bool shut_in(const Vec3& eye);
	const bool no_outside = shut_in(g_camera.fp);

	g_rooms_seen = ~0u; g_eye_room = -1;
	if (!g_rooms.empty()) {
		const int at = room_at(g_camera.fp);
		g_eye_room = at;
		g_rooms_seen = at < 0 ? ROOM_ELSEWHERE : (1u << at);
		for (size_t i = 0; i < g_rooms.size(); i++) if (at < 0 ? (((g_rooms[i].sees & ROOM_ELSEWHERE) && !g_rooms[i].hidden) || g_rooms[i].from_elsewhere) : (g_rooms[at].sees & (1u << i))) g_rooms_seen |= 1u << i;
		if (at >= 0 && (g_rooms[at].sees & ROOM_ELSEWHERE)) g_rooms_seen |= ROOM_ELSEWHERE;
		for (const Door& D : g_doors) {		// a shut door: nothing through it. Its leaves belong to whichever side you're on
			if (D.rooms[0] < 0 || D.rooms[1] < 0) continue;
			const int mine = at == D.rooms[1] ? D.rooms[1] : D.rooms[0];
			for (int b : D.leaves) for (int i : g_phys.bodies[b].parts) g_objects[i].room = static_cast<int8_t>(mine);
			if (at != D.rooms[0] && at != D.rooms[1]) continue;
			const int far_ = at == D.rooms[0] ? D.rooms[1] : D.rooms[0];
			if (D.open <= 0) g_rooms_seen &= ~(1u << far_);
			else {		// open: through it, and on through the rooms it looks into, but for any behind another shut door
				uint32_t on = g_rooms[far_].sees & ~ROOM_ELSEWHERE;
				for (const Door& E : g_doors) if (E.open <= 0 && E.rooms[0] >= 0 && E.rooms[1] >= 0) for (int k = 0; k < 2; k++) if (E.rooms[k] == far_) on &= ~(1u << E.rooms[1 - k]);
				g_rooms_seen |= on;
			}
		}
	}

	g_dome_seen = g_dome.on && (g_dome.room < 0 || room_seen(g_dome.room));
	g_simple_tanks = false;
	for (const Tank& K : g_tanks) if (K.simple && (K.room < 0 || room_seen(K.room))) g_simple_tanks = true;
	if (g_dome_video.on) {		// heard in the planetarium, faintly from the next room, paused further off
		video_set_volume(video_volume(g_camera_position));
		g_video_now = video_frame();
	}
	if (g_ship.room >= 0 && g_video_sound) {		// the starship's hum: in it, and faintly through an open door
		float hum = g_ship.on(g_eye_room) ? 1.0f : 0.0f;
		for (const Door& D : g_doors) if ((g_ship.on(D.rooms[0]) && D.rooms[1] == g_eye_room) || (g_ship.on(D.rooms[1]) && D.rooms[0] == g_eye_room)) {
			const float d = std::hypot(g_camera_position.x - D.at.x, g_camera_position.z - D.at.z);
			hum = std::max(hum, 0.3f * D.open * std::max(0.0f, 1 - d / 900));
		}
		sound_hum(hum * g_ship.hum * (lift_moving() ? 1.6f : 1));
		float song = g_eye_room >= 0 && g_eye_room == g_ship.song ? 1.0f : 0.0f;
		for (const Door& D : g_doors) if (g_ship.song >= 0 && ((D.rooms[0] == g_ship.song && D.rooms[1] == g_eye_room) || (D.rooms[1] == g_ship.song && D.rooms[0] == g_eye_room))) {
			const float d = std::hypot(g_camera_position.x - D.at.x, g_camera_position.z - D.at.z);
			song = std::max(song, 0.35f * D.open * std::max(0.0f, 1 - d / 900));
		}
		sound_whale(song);
	}

	for (z_size_t a = 0; a < g_objects_cnt; a++)
	{
		if (no_outside && !g_objects[a].indoors && g_objects[a].pType != 3) continue;
		if (g_objects[a].room >= 0 && !room_seen(g_objects[a].room)) continue;		// behind walls
		if (g_objects[a].material.glass > 0 && !g_option_glass) continue;
		if (g_objects[a].casts_shadows && g_objects[a].shades) {
			g_objects_shadowers.push_back(&g_objects[a]);
			b++;
		}

		if (g_objects[a].linked_light && (!g_option_render_lights ||  g_lights[g_objects[a].linked_light-1].Enabled == false)) continue;
		if (g_objects[a].tank_part == TANK_GHOST) continue;		// only there to walk into
		
		g_objects_in_view.push_back(&g_objects[a]);
		c++;
			
	}
	g_objects_shadowers_cnt = b;
	g_objects_in_view_cnt = c;


	b = 0;
	g_lights_active.clear();
	for (Light &light : g_lights)
	{
		if (light.Enabled && !(no_outside && light.Type == 3) && (!light.panel || g_option_glow) && (light.room == -1 || room_seen(light.room)))
		{
			g_lights_active.push_back(&light);
			b++;
		}
	}
	g_lights_active_cnt = b;
	add_up_bounce();
	extern void build_opt_lists(); build_opt_lists();



}


// ---- Things you can push: see physics.h --------------------------------------------------------------------
// world.json: "physics": { "balls in": [ rooms ], "balls": [ names of others, which may be glass ], "blocks": [ the start of their parts' names ] }
physics::World g_phys;
int g_held = -1;				// the body (g_phys.bodies) you're holding with the mouse, -1 = none (see grab())
float g_hold_at = 0;			// how far in front of you, seen from above
bool g_grab_tried = false;		// this press has looked already
std::vector<std::string> g_object_desc;		// what the world file called each thing ("desc")

static void place_bodies();

// ---- Flippers ---------------------------------------------------------------------------------------------------
// Things that flap gently by themselves, such as the whale's flippers: a list of parts (by the start of their names),
// along an animal whose body runs east to west through `body`. Each side's parts turn together about a line along
// the body through their root (the part nearest the body), up and down by `angle` degrees, once every `beat` seconds.
struct Flapper {
	Vec3 body; float angle = 6, beat = 5;
	struct Part { int obj; Vec3 s, dA, dB, pivot; float side; };
	std::vector<Part> parts;
	struct Blade { int obj; float side; };		// a fin (see fin.h): it turns about its own root, and bends as it goes
	std::vector<Blade> fins;
	// Or a tail ("tail": the parts' names): from `from` to `to` along x it bends up and down, `rise` at the end, the end a
	// little behind the rest. Its balls ride up and down; its fins do too, and tip with the bend.
	bool tail = false; float from = 0, to = 0, rise = 12;
	struct Bead { int obj; Vec3 s; };
	std::vector<Bead> beads;
};
std::vector<Flapper> g_flappers;

static void load_flappers(json::JSON& world)
{
	g_flappers.clear();
	if (!world.hasKey("flappers")) return;
	auto num = [](json::JSON& v) { return static_cast<float>(v.JSONType() == json::JSON::Class::Integral ? v.ToInt() : v.ToFloat()); };
	for (auto& j : world["flappers"].ArrayRange()) {
		Flapper F;
		F.body = { num(j["body"][0]), num(j["body"][1]), num(j["body"][2]) };
		if (j.hasKey("angle")) F.angle = num(j["angle"]);
		if (j.hasKey("beat")) F.beat = num(j["beat"]);
		if (j.hasKey("tail")) {
			F.tail = true; F.from = num(j["from"]); F.to = num(j["to"]); if (j.hasKey("rise")) F.rise = num(j["rise"]);
			for (size_t i = 0; i < g_objects.size() && i < g_object_desc.size(); i++) {
				bool in = false;
				for (auto& n : j["tail"].ArrayRange()) in |= g_object_desc[i].rfind(n.ToString(), 0) == 0;
				ZRay_Object& o = g_objects[i];
				if (in && o.pType == 2) F.beads.push_back({ static_cast<int>(i), o.fin >= 0 ? g_fins[o.fin].root : o.s });
			}
			g_flappers.push_back(std::move(F));
			continue;
		}
		for (size_t i = 0; i < g_objects.size() && i < g_object_desc.size(); i++) {
			bool in = false;
			for (auto& n : j["parts"].ArrayRange()) in |= g_object_desc[i].rfind(n.ToString(), 0) == 0;
			if (!in) continue;
			ZRay_Object& o = g_objects[i];
			if (o.fin >= 0) { F.fins.push_back({ static_cast<int>(i), g_fins[o.fin].root.z < F.body.z ? -1.0f : 1.0f }); continue; }
			F.parts.push_back({ static_cast<int>(i), o.s, o.dA, o.dB, o.s, o.s.z < F.body.z ? -1.0f : 1.0f });
			o.shades = false;		// moving shadows are traced live, and cost; these are thin, and lit from above
		}
		for (auto& P : F.parts) for (auto& Q : F.parts)		// each side turns about its root
			if (Q.side == P.side && std::fabs(Q.s.z - F.body.z) < std::fabs(P.pivot.z - F.body.z)) P.pivot = Q.s;
		if (!F.parts.empty() || !F.fins.empty()) g_flappers.push_back(std::move(F));
	}
}

// Once a frame, before it's drawn.
static void flap()
{
	if (g_flappers.empty()) return;
	static const float later = SDL_getenv("ZRAY_FLAP_T") ? static_cast<float>(SDL_atof(SDL_getenv("ZRAY_FLAP_T"))) : 0.0f;		// for tests: as if this many seconds on
	const float t = static_cast<float>(SDL_GetTicks() % 3600000) * 0.001f + later, TAU = 6.2831853f;
	for (const Flapper& F : g_flappers) {
		if (F.tail) {
			const float w = TAU * t / F.beat, LAG = 0.9f;
			for (const Flapper::Bead& B : F.beads) {
				ZRay_Object& o = g_objects[B.obj];
				const float s = std::max((B.s.x - F.from) / (F.to - F.from), 0.0f), up = F.rise * s * s * std::sin(w - LAG * s);
				if (o.fin < 0) { o.s.y = B.s.y - up; continue; }
				Fin& f = g_fins[o.fin];
				const float slope = F.rise * (2 * s * std::sin(w - LAG * s) - LAG * s * s * std::cos(w - LAG * s)) / std::fabs(F.to - F.from);
				f.root = { B.s.x, B.s.y - up, B.s.z };
				f.tip(std::atan(slope) * (F.to < F.from ? -1 : 1));
				f.flex = 0.6f * F.rise * std::cos(w - LAG * s);		// the tips trail behind
				f.set_box(); o.s = f.middle(); o.radius_squared = f.radius() * f.radius();
			}
			continue;
		}
		const float a = F.angle * 0.0174533f * std::sin(TAU * t / F.beat);
		for (const Flapper::Blade& B : F.fins) {
			ZRay_Object& o = g_objects[B.obj]; Fin& f = g_fins[o.fin];
			f.turn(a * B.side);
			f.flex = Fin::most_flex * std::min(F.angle / 8, 1.0f) * std::cos(TAU * t / F.beat);		// the tip trails behind: bent back most as it goes through the middle
			f.set_box(); o.s = f.middle(); o.radius_squared = f.radius() * f.radius();
		}
		for (const Flapper::Part& P : F.parts) {
			const float c = std::cos(a * P.side), s = std::sin(a * P.side);		// both sides up together
			auto rot = [&](const Vec3& v) { return Vec3{ v.x, v.y * c - v.z * s, v.y * s + v.z * c }; };
			ZRay_Object& o = g_objects[P.obj];
			o.s = P.pivot + rot(P.s - P.pivot); o.dA = rot(P.dA); o.dB = rot(P.dB); o.pre_compute();
		}
	}
}

static void load_physics(json::JSON& world)
{
	g_phys = physics::World(); g_held = -1; g_grab_tried = false;
	if (!world.hasKey("physics")) return;
	json::JSON& P = world["physics"];
	auto num = [](json::JSON& v) { return static_cast<float>(v.JSONType() == json::JSON::Class::Integral ? v.ToInt() : v.ToFloat()); };
	std::vector<std::array<float, 6>> boxes;
	if (P.hasKey("balls in") && world.hasKey("rooms")) for (auto& n : P["balls in"].ArrayRange())
		for (auto& r : world["rooms"].ArrayRange()) if (r["name"].ToString() == n.ToString()) {
			std::array<float, 6> b; for (int k = 0; k < 6; k++) b[k] = num(r["box"][k]); boxes.push_back(b);
		}
	for (size_t i = 0; i < g_objects.size(); i++) {
		ZRay_Object& o = g_objects[i];
		bool named = false;
		if (P.hasKey("balls") && o.pType == 2 && i < g_object_desc.size()) for (auto& n : P["balls"].ArrayRange()) named |= g_object_desc[i] == n.ToString();
		if (o.pType != 2 || o.smooth >= 0 || o.fin >= 0 || o.tube >= 0 || (o.material.glass > 0 && !named) || o.material.geodesic > 0 || o.material.emit > 0 || o.linked_light || is_dynamic_object(&o)) continue;		// not the lamps
		bool in = named;
		for (auto& b : boxes) in |= o.s.x > b[0] && o.s.x < b[3] && o.s.y > b[1] && o.s.y < b[4] && o.s.z > b[2] && o.s.z < b[5];
		if (!in) continue;
		physics::Body B; B.parts = { static_cast<int>(i) }; B.ball = true; B.r = std::sqrt(o.radius_squared);
		B.c = { o.s.x, o.s.z }; B.top = o.s.y - B.r; B.bottom = o.s.y + B.r; B.mass = B.r * B.r * B.r;
		B.floor = B.bottom; B.outside = g_ground.on && !o.indoors;
		g_phys.bodies.push_back(B); o.movable = true;
	}
	// A block: the flat objects whose names start with `start`, one of them its top. -1 if there isn't one.
	auto add_block = [&](const std::string& start, bool fixed) -> int {
		physics::Body B; B.ball = false; B.top = 1e9f; B.bottom = -1e9f; B.mass = 1e5f;
		int blocks = 0; for (auto& b : g_phys.bodies) blocks += !b.ball;
		const ZRay_Object* lid = nullptr;
		for (size_t at = 0; at < g_objects.size() && at < g_object_desc.size(); at++) {
			ZRay_Object& o = g_objects[at];
			if (g_object_desc[at].rfind(start, 0) != 0) continue;
			if (o.pType != 1) continue;
			B.parts.push_back(static_cast<int>(at)); o.movable = true; o.block = static_cast<int16_t>(blocks);
			for (const Vec3& c : { o.s, o.s + o.dA, o.s + o.dB, o.s + o.dA + o.dB }) { B.top = std::min(B.top, c.y); B.bottom = std::max(B.bottom, c.y); }
			if (std::fabs(o.nu.y) > 0.9f) lid = &o;
		}
		if (!lid) { for (int i : B.parts) { g_objects[i].movable = false; g_objects[i].block = -1; } printf("physics: %s has no top\n", start.c_str()); return -1; }
		const Vec3 m = lid->s + lid->dA * 0.5f + lid->dB * 0.5f;
		B.c = { m.x, m.z };
		B.u = { lid->dAu.x, lid->dAu.z }; B.v = { lid->dBu.x, lid->dBu.z };
		B.half = { lid->dA_len / 2, lid->dB_len / 2 };
		B.fixed = fixed;
		B.floor = B.bottom; B.outside = g_ground.on && !fixed && !lid->indoors;
		g_phys.bodies.push_back(B);
		return static_cast<int>(g_phys.bodies.size()) - 1;
	};
	if (P.hasKey("blocks")) for (auto& n : P["blocks"].ArrayRange()) add_block(n.ToString(), false);
	g_doors.clear();
	if (world.hasKey("doors")) for (auto& j : world["doors"].ArrayRange()) {
		Door D;
		for (int k = 0; k < static_cast<int>(j["leaves"].length()); k++) {
			const int b = add_block(j["leaves"][k].ToString(), true);
			if (b < 0) continue;
			D.leaves.push_back(b); D.slide.push_back({ num(j["slide"][k][0]), num(j["slide"][k][1]) });
		}
		D.at = { num(j["at"][0]), num(j["at"][1]) };
		if (j.hasKey("near")) D.near_ = num(j["near"]);
		if (j.hasKey("between")) for (int k = 0; k < 2; k++) D.between[k] = j["between"][k].ToString();		// rooms: found once they're loaded
		if (!D.leaves.empty()) g_doors.push_back(D);
	}
	g_ship = Starship();
	if (world.hasKey("starship")) {
		json::JSON& S = world["starship"];
		if (S.hasKey("room")) g_ship.room_name = S["room"].ToString();
		if (S.hasKey("hum")) g_ship.hum = num(S["hum"]);
		if (S.hasKey("song")) g_ship.song_name = S["song"].ToString();
		if (S.hasKey("aboard")) for (auto& a : S["aboard"].ArrayRange()) g_ship.aboard_names.push_back(a.ToString());
		if (S.hasKey("ahead")) g_ship.ahead = Vec3{ num(S["ahead"][0]), num(S["ahead"][1]), num(S["ahead"][2]) }.unitary();
	}
	for (const ZRay_Object& q : g_objects) {		// the walls, as keep_out_of_walls() sees them
		if (q.pType != 1 || q.movable || is_dynamic_object(&q) || std::fabs(q.nu.y) > 0.5f || (!q.casts_shadows && q.material.glass <= 0 && q.tank < 0)) continue;
		const Vec3& along = std::fabs(q.dA.y) < std::fabs(q.dB.y) ? q.dA : q.dB;
		physics::Wall w;
		w.a = { q.s.x, q.s.z }; w.b = { q.s.x + along.x, q.s.z + along.z };
		w.top = q.s.y + std::min(q.dA.y, 0.0f) + std::min(q.dB.y, 0.0f); w.bottom = q.s.y + std::max(q.dA.y, 0.0f) + std::max(q.dB.y, 0.0f);
		w.indoors = g_ground.on && q.indoors;
		g_phys.walls.push_back(w);
	}
	for (const ZRay_Object& q : g_objects) {		// and the balls that stay put
		if (q.pType != 2 || q.movable || q.smooth >= 0 || q.fin >= 0 || q.tube >= 0 || is_dynamic_object(&q) || !q.casts_shadows || !q.shades) continue;
		g_phys.posts.push_back({ { q.s.x, q.s.z }, std::sqrt(q.radius_squared), q.s.y, !g_ground.on || q.indoors });
	}
	for (const ZRay_Object& q : g_objects) if (q.tube >= 0) {		// cylinders and capsules
		const Tube& T = g_tubes[q.tube]; Vec3 lo, hi; T.box(lo, hi);
		g_phys.rails.push_back({ { T.a.x, T.a.z }, { T.b.x, T.b.z }, T.r, lo.y, hi.y, T.a.y, T.b.y, !g_ground.on || q.indoors });
	}
	if (g_ground.on) {
		const Ground& G = g_ground; physics::Land& L = g_phys.land;
		L.y = [&G](float x, float z) { return G.y_at(x, z); };
		L.mouth_x0 = G.mouth_x0; L.mouth_x1 = G.mouth_x1; L.mouth_z = G.mouth_z; L.edge = G.far_ - 100;
		if (G.cliff.on) {
			for (const auto& w : G.carved.walls) g_phys.walls.push_back({ { w[0], w[1] }, { w[2], w[3] }, G.level - 500, G.level + 100, false });
			for (const auto& q : G.carved.stones) { const float y = G.y_at(q.x, q.z); g_phys.rails.push_back({ { q.x, q.z }, { q.x, q.z }, q.r, y - q.r * 1.5f, y + 20, y - q.r * 1.5f, y + 20, false }); }
		}
		if (G.cliff.on) for (size_t i = 0; i + 1 < G.cliff.xs.size(); i++) {		// the foot of the cliff, for balls and blocks. The gap in it is the way in
			const float x0 = G.cliff.xs[i], x1 = G.cliff.xs[i + 1];
			if (x1 < -6000 || x0 > 7000 || (x1 > G.mouth_x0 && x0 < G.mouth_x1)) continue;		// the carved front stops things there
			g_phys.walls.push_back({ { x0, G.cliff.foot[i] }, { x1, G.cliff.foot[i + 1] }, G.level - 500, G.level + 100, false });
		}
	}
	for (auto& o : g_objects) if (o.smooth >= 0) {		// and the sides of the box round each smooth mesh
		const auto& m = g_smooth[o.smooth]; const bool in = g_ground.on && o.indoors;
		if (m->trunk) {		// where it goes into the ground, and how thick it is at the height of a ball
			float x0 = 1e30f, x1 = -1e30f, z0 = 1e30f, z1 = -1e30f, top = m->hi.y - 60;
			for (const auto& c : m->corners) if (c.at.y > top + 20 && c.at.y < top + 45) { x0 = std::min(x0, c.at.x); x1 = std::max(x1, c.at.x); z0 = std::min(z0, c.at.z); z1 = std::max(z1, c.at.z); }
			if (x1 > x0 && x1 - x0 < 120) { const physics::V2 at = { (x0 + x1) / 2, (z0 + z1) / 2 }; g_phys.rails.push_back({ at, at, (x1 - x0 + z1 - z0) / 4, top, m->hi.y, top, m->hi.y, in }); }
			continue;
		}
		const physics::V2 c[4] = { { m->lo.x, m->lo.z }, { m->hi.x, m->lo.z }, { m->hi.x, m->hi.z }, { m->lo.x, m->hi.z } };
		for (int k = 0; k < 4; k++) g_phys.walls.push_back({ c[k], c[(k + 1) & 3], m->lo.y, m->hi.y, in });
	}
	printf("physics: %zu things to push, %zu walls\n", g_phys.bodies.size(), g_phys.walls.size());
	place_bodies();
}

// The lawn only looks for shadows near the things standing on it (see Ground::behind_things()). A ball or block that has
// been taken outside and come to rest is one of them. While it moves its shadow is traced apart from the rest.
static void outdoor_things()
{
	Ground& G = g_ground;
	if (!G.on) return;
	std::copy(std::begin(G.still_things), std::end(G.still_things), G.things);
	for (const physics::Body& B : g_phys.bodies) {
		if (B.fixed || !B.asleep || g_objects[B.parts[0]].indoors) continue;
		const float x = B.ball ? (B.bottom - B.top) / 2 : std::sqrt(B.half.x * B.half.x + B.half.z * B.half.z);
		const float lo[3] = { B.c.x - x, B.top, B.c.z - x }, hi[3] = { B.c.x + x, B.bottom, B.c.z + x };
		for (int k = 0; k < 3; k++) { G.things[k] = std::min(G.things[k], lo[k]); G.things[k + 3] = std::max(G.things[k + 3], hi[k]); }
	}
}

// Move each body's parts to where it is now.
static void place_bodies()
{
	bool settled = false;
	g_mov_blocks.clear(); g_ground.restless = false;
	for (const physics::Body& B : g_phys.bodies) g_ground.restless |= !B.fixed && !B.asleep && B.outside;
	for (const physics::Body& B : g_phys.bodies) if (!B.ball) {
		const float h = (B.bottom - B.top) / 2;
		g_mov_blocks.push_back({ { B.c.x, (B.top + B.bottom) / 2, B.c.z }, std::sqrt(B.half.x * B.half.x + B.half.z * B.half.z + h * h) + 1, !B.asleep });
	}
	for (size_t body = 0; body < g_phys.bodies.size(); body++) {
		physics::Body& B = g_phys.bodies[body];
		ZRay_Object& first = g_objects[B.parts[0]];
		if (first.moving == B.asleep) {		// it's woken, or gone to sleep where it is: the kept shadows of lamps near it are out of date
			for (int i : B.parts) g_objects[i].moving = !B.asleep;
			settled = true;
			bounce_block(body);
			const Vec3 at = { B.c.x, (B.top + B.bottom) / 2, B.c.z };
			const float up = (B.bottom - B.top) / 2, across = B.ball ? B.r + 1 : std::sqrt(B.half.x * B.half.x + B.half.z * B.half.z + up * up) + 1;
			if (first.material.glass <= 0) for (size_t l = 0; l < g_lights.size() && l < g_mask_light_pos.size(); l++) {		// (glass is never in them)
				const Light& L = g_lights[l];
				const float reach = L.reach > 0 ? L.reach : 2000;
				if (L.Type == 3 ? !B.outside && g_ground.inside(at) && g_ground.daylight(at.z) <= 0 : (L.s - at).length() > reach + 200) continue;		// the sun doesn't get deep into the hill
				for (auto& M : g_smooth) if (!M->trunk) M->forget(l);
				for (size_t k = 0; k < g_objects.size(); k++) {
					ShadowMask& M = *g_masks[l * g_objects.size() + k];
					forget_near(M, L, &g_objects[k], at, across);
				}
			}
		}
		if (B.moved.x == 0 && B.moved.z == 0 && B.lifted == 0) continue;
		for (int i : B.parts) { g_objects[i].s.x += B.moved.x; g_objects[i].s.z += B.moved.z; g_objects[i].s.y += B.lifted; }
		B.moved = { 0, 0 }; B.lifted = 0;
		if (B.fixed) continue;		// a door's leaves: see the rooms
		const int room = room_of(B);		// it may have been pushed into another room
		const bool in = g_ground.on && !B.outside;		// or taken outside, where the sun is
		for (int i : B.parts) { g_objects[i].room = static_cast<int8_t>(room); if (g_ground.on) g_objects[i].indoors = in; }
	}
	if (settled) outdoor_things();
}

// The spot of a mesh's face nearest to (x, z), seen from above, counting only what's between heights `top` and `bottom`.
// False if none of it is. Its sides may lean and its corners needn't be square, so the part in between is cut out first.
static bool nearest_of_face(const Vec3* corners, int n, float top, float bottom, float& x, float& z)
{
	Vec3 p[8]; std::copy(corners, corners + n, p);
	for (int side = 0; side < 2 && n; side++) {
		Vec3 kept[8]; int m = 0;
		auto in = [&](const Vec3& v) { return side ? bottom - v.y : v.y - top; };
		for (int k = 0; k < n; k++) {
			const Vec3& a = p[k], & b = p[(k + 1) % n]; const float da = in(a), db = in(b);
			if (da >= 0) kept[m++] = a;
			if ((da >= 0) != (db >= 0)) kept[m++] = a + (b - a) * (da / (da - db));
		}
		n = m; std::copy(kept, kept + n, p);
	}
	float best = 1e30f; const float px = x, pz = z;
	for (int k = 0; k < n; k++) {
		const Vec3& a = p[k], & b = p[(k + 1) % n];
		const float ex = b.x - a.x, ez = b.z - a.z, len2 = ex * ex + ez * ez;
		const float t = len2 > 0 ? std::min(std::max(((px - a.x) * ex + (pz - a.z) * ez) / len2, 0.0f), 1.0f) : 0;
		const float nx = a.x + ex * t, nz = a.z + ez * t, d2 = (nx - px) * (nx - px) + (nz - pz) * (nz - pz);
		if (d2 < best) { best = d2; x = nx; z = nz; }
	}
	return n > 0;
}

// Keep `now` out of the walls, boxes and balls. Seen from above you're a circle, and anything upright between your
// knees and the top of your head is in the way. You're pushed straight out of whatever you touch, so walking into a
// wall at an angle slides you along it.
static void keep_out_of_walls(Vec3& now)
{
	const float YOU = 22, head = now.y - 10, knees = now.y + 80;
	for (int pass = 0; pass < 3; pass++) {		// more than once, for corners
		bool touched = false;
		for (const ZRay_Object& q : g_objects) {
			if (q.pType == 3 || q.fin >= 0 || (!q.casts_shadows && q.tank < 0) || (q.material.glass > 0 && !g_option_glass)) continue;
			float x, z, keep = YOU;		// the nearest point of it, seen from above
			if (q.pType == 2 && q.material.geodesic > 0) {		// a dome: you're kept out of it only from outdoors, as wide as it is at your eyes
				const Vec3 d = now - q.s;
				if ((g_ground.on && g_ground.inside(now)) || d.dot(d) < q.radius_squared) continue;		// from the hall you walk in through it
				const float h = now.y - q.s.y, w2 = q.radius_squared - h * h;
				if (w2 <= 0) continue;
				x = q.s.x; z = q.s.z; keep += std::sqrt(w2);
			}
			else if (q.smooth >= 0) {
				const SmoothMesh& M = *g_smooth[q.smooth];
				if (now.x < M.lo.x - YOU || now.x > M.hi.x + YOU || now.z < M.lo.z - YOU || now.z > M.hi.z + YOU || M.lo.y > knees || M.hi.y < head) continue;
				float best = 1e30f; x = z = 1e30f;
				M.near_spot(now.x, now.z, YOU, head, knees, [&](const std::array<int, 3>& t) {
					const Vec3 c[3] = { M.corners[t[0]].at, M.corners[t[1]].at, M.corners[t[2]].at };
					float nx = now.x, nz = now.z;
					if (!nearest_of_face(c, 3, head, knees, nx, nz)) return;
					const float d2 = (nx - now.x) * (nx - now.x) + (nz - now.z) * (nz - now.z);
					if (d2 < best) { best = d2; x = nx; z = nz; }
				});
				if (best > 1e29f) continue;
			}
			else if (q.tube >= 0) {
				const Tube& T = g_tubes[q.tube];
				x = now.x; z = now.z; keep += T.r;
				if (!T.near_spot(x, z, head, knees)) continue;
			}
			else if (q.pType == 2) {
				const float R = std::sqrt(q.radius_squared);
				const float slope = q.movable && !q.indoors && g_ground.on && !g_ground.inside(now) ? 60.0f : 0.0f;		// on a hillside it may be a step up or down from you
				if (q.s.y - R > knees + slope || q.s.y + R < head - slope) continue;
				x = q.s.x; z = q.s.z; keep += R;
			}
			else {
				if (std::fabs(q.nu.y) > 0.5f || is_dynamic_object(&q)) continue;		// a floor or ceiling, or the spinning box
				if (q.mesh) {
					const Vec3 c[4] = { q.s, q.s + q.dA, q.s + q.dA * (1 - q.cut) + q.dB, q.s + q.dB };
					x = now.x; z = now.z;
					if (!nearest_of_face(c, 4, head, knees, x, z)) continue;
				}
				else {
				const float y0 = q.s.y + std::min(q.dA.y, 0.0f) + std::min(q.dB.y, 0.0f), y1 = q.s.y + std::max(q.dA.y, 0.0f) + std::max(q.dB.y, 0.0f);
				if (y0 > knees || y1 < head) continue;
				const Vec3& along = std::fabs(q.dA.y) < std::fabs(q.dB.y) ? q.dA : q.dB;
				const float len2 = along.x * along.x + along.z * along.z, t = std::min(std::max(((now.x - q.s.x) * along.x + (now.z - q.s.z) * along.z) / len2, 0.0f), 1.0f);
				x = q.s.x + along.x * t; z = q.s.z + along.z * t;
				}
			}
			const float dx = now.x - x, dz = now.z - z, d = std::sqrt(dx * dx + dz * dz);
			if (d >= keep || d < 1e-4f) continue;
			now.x = x + dx * (keep / d); now.z = z + dz * (keep / d);
			touched = true;
		}
		if (g_ground.on && g_ground.cliff.on && now.z < g_ground.mouth_z + YOU && !g_ground.inside(now)) {		// the carved front and the broken rocks. You step over small ones
			const Carved& C = g_ground.carved; float best = 1e30f, x = 0, z = 0;
			C.near_spot(now.x, now.z, YOU, head, knees, [&](const std::array<int, 3>& t) {
				const Vec3 c[3] = { C.corners[t[0]].at, C.corners[t[1]].at, C.corners[t[2]].at }; float nx = now.x, nz = now.z;
				if (!nearest_of_face(c, 3, head, knees, nx, nz)) return;
				if (const float d2 = (nx - now.x) * (nx - now.x) + (nz - now.z) * (nz - now.z); d2 < best) { best = d2; x = nx; z = nz; }
			});
			if (const float d = std::sqrt(best); d < YOU && d > 1e-4f) { now.x = x + (now.x - x) * (YOU / d); now.z = z + (now.z - z) * (YOU / d); touched = true; }
		}
		if (!touched) break;
	}
}

// Outside, your feet stay on the ground, 100 below your eyes. The tunnel mouth is the only way in or out.
static void walk_on_ground(const Vec3& was, Vec3& now)
{
	const Ground& G = g_ground;
	const bool in = G.inside(was), doorway = now.x > G.mouth_x0 + 10 && now.x < G.mouth_x1 - 10;
	if (in ? now.z > G.mouth_z : doorway && now.z > G.mouth_z && was.z <= G.mouth_z) { now.y = in ? was.y : 0; return; }
	if (G.cliff.on && !(now.x > G.mouth_x0 && now.x < G.mouth_x1)) now.z = std::min(now.z, G.cliff.stop_at(now.x, 22) - 24);		// up against the rock
	now.y = G.y_at(now.x, now.z) - 100;
}

// So that a ball rolling down the hill stops when it gets to you, and one below you on a slope isn't stepped over.
static void you_are_here()
{
	g_phys.you.c = { g_camera_position.x, g_camera_position.z }; g_phys.you.feet = g_camera_position.y + 100;
	g_phys.you.outside = g_ground.on && !g_ground.inside(g_camera_position);
}

// For tests: what one ray from the eye hits, and how far off. -1 = nothing; -2 = the dome.
int bench_ray(Vec3 o, Vec3 r, float& dist, Colour<float>& seen)
{
	Colour<float> glow = { 0,0,0,0 }; seen = { 0,0,0,0 };
	r = r.unitary();
	const ZRay_Object* hit = trace_reflection(o, r, nullptr, 0, 2, 1, seen, glow);
	dist = tl_hit;
	seen.r += glow.r; seen.g += glow.g; seen.b += glow.b;
	return hit ? obj_id(hit) : -1;
}

void bench_bodies() { int awake = 0; for (auto& B : g_phys.bodies) { awake += !B.asleep; if (!B.ball) printf("  block at %.0f %.0f\n", B.c.x, B.c.z); } printf("  %d awake\n", awake); }
// Hold the left mouse button with something in the middle of the view, near enough, and you take hold of it: it
// stays that far in front of you, along the floor, wherever you walk or look, until you let go.
const float GRAB_REACH = 260;	// from your eye to the thing

static int body_of(const ZRay_Object* o)
{
	if (!o || !o->movable) return -1;
	const int id = obj_id(o);
	for (size_t b = 0; b < g_phys.bodies.size(); b++) for (int i : g_phys.bodies[b].parts) if (i == id) return g_phys.bodies[b].fixed ? -1 : static_cast<int>(b);
	return -1;
}

static void grab(float dt)
{
	const float yaw = g_camera_angle.y, pitch = g_camera_angle.x;
	const float sy = static_cast<float>(MySin(yaw)), cy = static_cast<float>(MyCos(yaw)), sp = static_cast<float>(MySin(pitch)), cp = static_cast<float>(MyCos(pitch));
	if (!g_mouse_left) {
		if (g_held >= 0) { g_phys.bodies[g_held].held = false; g_phys.bodies[g_held].nudge({ 0, 0 }); }		// awake, so it can roll off down a slope
		g_held = -1; g_grab_tried = false;
		return;
	}
	if (g_held < 0 && !g_grab_tried) {
		g_grab_tried = true;
		Vec3 o = g_camera_position, d = { sy * cp, -sp, cy * cp };
		Colour<float> seen = { 0,0,0,0 }, glow = { 0,0,0,0 };
		const ZRay_Object* hit = trace_reflection(o, d, nullptr, 0, 0, 1, seen, glow);
		const int b = tl_hit < GRAB_REACH ? body_of(hit) : -1;
		if (b >= 0) {
			physics::Body& B = g_phys.bodies[b];
			g_held = b; B.held = true;
			const float dx = B.c.x - g_camera_position.x, dz = B.c.z - g_camera_position.z;
			g_hold_at = std::max(std::sqrt(dx * dx + dz * dz), (B.ball ? B.r : std::max(B.half.x, B.half.z)) + 30);
		}
	}
	if (g_held < 0) return;
	physics::Body& B = g_phys.bodies[g_held];
	const physics::V2 to = { g_camera_position.x + sy * g_hold_at, g_camera_position.z + cy * g_hold_at };
	g_phys.drag(B, to, 200.0f * g_movement_multiplier * 1.5f, dt);
	place_bodies();
}

// For tests: stand at `eye`, looking `turn`, `tilt`, press the button, then walk `walk` (a second's worth) for
// `secs`. Says which body was taken hold of (-1 = none), and where it is now.
int bench_grab(Vec3 eye, float turn, float tilt, Vec3 walk, float secs, float& x, float& z)
{
	frame_collect();		// a frame may still be being drawn
	g_camera_position = eye; g_camera_angle = { tilt, turn, 0 };
	g_mouse_left = true;
	const float dt = 1.0f / 60;
	grab(dt);
	const int b = g_held;
	for (float t = 0; t < secs; t += dt) {
		g_camera_position = g_camera_position + walk * dt; keep_out_of_walls(g_camera_position);
		grab(dt); g_phys.step(dt); place_bodies();
	}
	if (b >= 0) { x = g_phys.bodies[b].c.x; z = g_phys.bodies[b].c.z; }
	g_mouse_left = false; grab(dt);
	return b;
}

// For tests: walk from `from` to `to` at walking speed, pushing things, then wait `after` seconds while they roll on.
// Says where you got to; `moved` gets how far each thing you can push ended up from where it started.
Vec3 bench_push_walk(Vec3 from, const Vec3& to, float after, std::vector<float>& moved)
{
	std::vector<physics::V2> start; for (auto& B : g_phys.bodies) start.push_back(B.c);
	Vec3 p = from;
	const float dx = to.x - from.x, dz = to.z - from.z, len = std::sqrt(dx * dx + dz * dz), dt = 5.0f / 200;
	for (int n = 0; n < static_cast<int>(len / 5) + 1; n++) {
		p.x += 5 * dx / len; p.z += 5 * dz / len;
		if (g_phys.push({ p.x, p.z }, 22, p.y - 10, p.y + 80, { 200 * dx / len, 200 * dz / len })) place_bodies();
		keep_out_of_walls(p);
		g_phys.step(dt); place_bodies();
	}
	for (float t = 0; t < after; t += 1.0f / 60) { g_phys.step(1.0f / 60); place_bodies(); }
	moved.clear(); for (size_t i = 0; i < start.size(); i++) moved.push_back((g_phys.bodies[i].c - start[i]).len());
	return p;
}

// For tests: put the `n`th ball you can push at x, z (no walls in the way), and let it settle. False if there's no such ball.
bool bench_put_ball(int n, float x, float z)
{
	for (physics::Body& B : g_phys.bodies) if (B.ball && !B.fixed && n-- == 0) {
		B.nudge(physics::V2{ x, z } - B.c); place_bodies();
		for (float t = 0; t < 2; t += 1.0f / 60) { g_phys.step(1.0f / 60); place_bodies(); }
		return true;
	}
	return false;
}

// For tests: walk in a straight line from `from` towards `to`, as the arrow keys would, and say where you got to.
Vec3 bench_walk(Vec3 from, const Vec3& to)
{
	Vec3 p = from;
	const float dx = to.x - from.x, dz = to.z - from.z, len = std::sqrt(dx * dx + dz * dz);
	for (int n = 0; n < static_cast<int>(len / 5) + 1; n++) { const Vec3 was = p; p.x += 5 * dx / len; p.z += 5 * dz / len; keep_out_of_walls(p); if (g_ground.on) walk_on_ground(was, p); }
	return p;
}

// ---- Things to use --------------------------------------------------------------------------------------------------
// Look straight at one, near enough, and a dot fades in at the middle of the view; click, and it does its job. The dot
// fades out when you look away. world.json lists them:
//   "interactive": [ { "parts": [ the start of its parts' names ], "does": "krill", "reach": 260, "push": [ 0, 9, 0 ] } ]
// "exact": you must look right at it, for buttons close together. "push" is how far its parts move in when it's pressed (they come back by themselves). To add another kind, give it a
// name and a line in use().
struct Interactive {
	std::vector<int> parts; std::vector<Vec3> home;		// its objects, and where they are when it isn't pressed
	std::string does, to; bool exact = false; float reach = 260; Vec3 push = { 0,0,0 };
	Vec3 c; float r = 0;		// a ball round it
	float t = 1e9f;				// seconds since it was pressed
};
std::vector<Interactive> g_interactive;
int g_aimed = -1;				// the one you're looking at, -1 = none
float g_aim_dot = 0;			// how much the dot shows, 0 to 1
const float AIM_SLACK = 0.035f;		// how far off counts as at it: 2 degrees

static void load_interactive(json::JSON& world)
{
	g_interactive.clear(); g_aimed = -1; g_aim_dot = 0;
	if (!world.hasKey("interactive")) return;
	auto num = [](json::JSON& v) { return static_cast<float>(v.JSONType() == json::JSON::Class::Integral ? v.ToInt() : v.ToFloat()); };
	for (auto& j : world["interactive"].ArrayRange()) {
		Interactive I;
		I.does = j["does"].ToString();
		if (j.hasKey("to")) I.to = j["to"].ToString();
		if (j.hasKey("exact")) I.exact = j["exact"].ToBool();
		if (j.hasKey("reach")) I.reach = num(j["reach"]);
		if (j.hasKey("push")) I.push = { num(j["push"][0]), num(j["push"][1]), num(j["push"][2]) };
		Vec3 lo = { 1e30f, 1e30f, 1e30f }, hi = { -1e30f, -1e30f, -1e30f };
		for (size_t i = 0; i < g_objects.size() && i < g_object_desc.size(); i++) {
			bool in = false;
			for (auto& n : j["parts"].ArrayRange()) in |= g_object_desc[i].rfind(n.ToString(), 0) == 0;
			const ZRay_Object& o = g_objects[i];
			if (!in || o.pType == 3) continue;
			I.parts.push_back(static_cast<int>(i)); I.home.push_back(o.s);
			const float R = o.pType == 2 ? std::sqrt(o.radius_squared) : 0;
			const Vec3 a = o.pType == 2 ? Vec3{ 0,0,0 } : o.dA, b = o.pType == 2 ? Vec3{ 0,0,0 } : o.dB;
			for (const Vec3& p : { o.s, o.s + a, o.s + b, o.s + a + b }) {
				lo = { std::min(lo.x, p.x - R), std::min(lo.y, p.y - R), std::min(lo.z, p.z - R) };
				hi = { std::max(hi.x, p.x + R), std::max(hi.y, p.y + R), std::max(hi.z, p.z + R) };
			}
		}
		if (I.parts.empty()) { SDL_Log("world.json: nothing is named as an interactive's parts are"); continue; }
		I.c = (lo + hi) * 0.5f;
		const Vec3 d = hi - lo; I.r = std::max({ d.x, d.y, d.z }) / 2;
		g_interactive.push_back(std::move(I));
	}
}

// ---- Lifts ----------------------------------------------------------------------------------------------------------
// Cabins that look alike, each with a door to a different part of the world. Press a button in one: its door shuts, bars
// of light run past in the walls, and while nothing outside can be seen you're put in the same spot of the other cabin,
// turned the way it's turned. Then its door opens. Nothing really travels. world.json lists them:
//   "lifts": [ { "name": "deck 7", "room": the cabin's room, "at": [ x, z ] its middle, "turn": degrees, "bands": the start of the bars' names } ]
// and a button is an "interactive" that "does": "lift", with "to": the name of the cabin it takes you to.
struct Lift {
	std::string name, room_name; int room = -1; physics::V2 at; float turn = 0;
	std::vector<int> bands; std::vector<float> home; float top = 0, run = 1;		// the bars, where they are at rest, and how far they run before starting again
};
std::vector<Lift> g_lifts;
struct Ride { int from = -1, to = -1; float t = 0, slid = 0; bool moving = false, there = false; } g_ride;		// from -1: not riding
const float RIDE_TIME = 6.4f, RIDE_EASE = 0.9f;

static void load_lifts(json::JSON& world)
{
	g_lifts.clear(); g_ride = Ride();
	if (!world.hasKey("lifts")) return;
	auto num = [](json::JSON& v) { return static_cast<float>(v.JSONType() == json::JSON::Class::Integral ? v.ToInt() : v.ToFloat()); };
	for (auto& j : world["lifts"].ArrayRange()) {
		Lift L;
		L.name = j["name"].ToString(); L.room_name = j["room"].ToString();
		L.at = { num(j["at"][0]), num(j["at"][1]) }; L.turn = num(j["turn"]);
		const std::string bars = j["bands"].ToString();
		float lo = 1e30f;
		for (size_t i = 0; i < g_objects.size() && i < g_object_desc.size(); i++) if (g_objects[i].pType == 1 && g_object_desc[i].rfind(bars, 0) == 0) { L.bands.push_back(static_cast<int>(i)); L.home.push_back(g_objects[i].s.y); lo = std::min(lo, g_objects[i].s.y); }
		float next = 1e30f;		// the bars are evenly spaced: they run on by one space, and it looks as if they never stop
		for (float y : L.home) if (y > lo + 1) next = std::min(next, y);
		L.top = lo; L.run = next < 1e29f ? next - lo : 1;
		g_lifts.push_back(std::move(L));
	}
}

// One button on each panel is lit: the one for where you are or, once you've pressed one, where you're going. The rest
// are grey. Their picture has the lit ones down its left half and the same ones in grey down its right.
static void light_buttons()
{
	for (const Interactive& I : g_interactive) {
		if (I.does != "lift") continue;
		int in = -1;		// the cabin it's in
		const int room = room_at(I.c);
		for (size_t i = 0; i < g_lifts.size(); i++) if (g_lifts[i].room == room) in = static_cast<int>(i);
		if (in < 0) continue;
		const bool lit = I.to == g_lifts[g_ride.from >= 0 ? g_ride.to : in].name;
		for (int k : I.parts) g_objects[k].SurfaceStartW = lit ? 0.0f : 0.5f;
	}
}

static int lift_at(const Vec3& p)		// the cabin p is in, -1 = none
{
	const int room = room_at(p);
	for (size_t i = 0; i < g_lifts.size(); i++) if (room >= 0 && g_lifts[i].room == room) return static_cast<int>(i);
	return -1;
}

static void place_bands()
{
	for (Lift& L : g_lifts) for (size_t i = 0; i < L.bands.size(); i++) g_objects[L.bands[i]].s.y = L.home[i] + std::fmod(g_ride.slid, L.run);
}

static void lift_to(const std::string& name)
{
	if (g_ride.from >= 0) return;		// already on the way
	const int from = lift_at(g_camera_position);
	for (size_t i = 0; i < g_lifts.size(); i++) if (from >= 0 && static_cast<int>(i) != from && g_lifts[i].name == name) { g_ride = Ride(); g_ride.from = from; g_ride.to = static_cast<int>(i); }
	light_buttons();
}

static bool lift_moving() { return g_ride.moving; }

// Is this the door of a cabin that has somebody riding in it? It's kept shut.
static bool riding(const Door& D)
{
	if (g_ride.from < 0) return false;
	for (int i : { g_ride.from, g_ride.to }) if (D.rooms[0] == g_lifts[i].room || D.rooms[1] == g_lifts[i].room) return true;
	return false;
}

// Once a frame, before the doors.
static void ride(float dt)
{
	if (g_ride.from < 0) return;
	const int in = lift_at(g_camera_position);
	if (in != (g_ride.there ? g_ride.to : g_ride.from)) { g_ride = Ride(); place_bands(); light_buttons(); return; }		// you stepped out before the door shut, or jumped away
	if (!g_ride.moving) {
		for (const Door& D : g_doors) if (D.open > 0 && riding(D)) return;		// wait for the doors
		g_ride.moving = true;
	}
	g_ride.t += dt;
	const float speed = std::clamp(std::min(g_ride.t, RIDE_TIME - g_ride.t) / RIDE_EASE, 0.0f, 1.0f);
	g_ride.slid += 330 * speed * dt;
	place_bands();
	if (!g_ride.there && g_ride.t >= RIDE_TIME / 2) {
		const Lift& A = g_lifts[g_ride.from], & B = g_lifts[g_ride.to];
		const float turn = B.turn - A.turn, s = static_cast<float>(MySin(turn)), c = static_cast<float>(MyCos(turn));
		const float dx = g_camera_position.x - A.at.x, dz = g_camera_position.z - A.at.z;
		g_camera_position.x = B.at.x + dx * c + dz * s;		// yaw goes from +z round to +x
		g_camera_position.z = B.at.z - dx * s + dz * c;
		g_camera_angle.y = std::fmod(g_camera_angle.y + turn + 360, 360.0f);
		g_ride.there = true;
	}
	if (g_ride.t >= RIDE_TIME) { g_ride = Ride(); place_bands(); light_buttons(); }
}

static void use(Interactive& I)
{
	I.t = 0;
	if (I.does == "krill") { if (g_krill_tank >= 0) g_krill.release(); }
	else if (I.does == "lift") lift_to(I.to);
	else SDL_Log("world.json: nothing knows how to do \"%s\"", I.does.c_str());
}

// Which one is in the middle of the view: the nearest to it that's close enough and has nothing in the way.
static int aimed_at()
{
	const float yaw = g_camera_angle.y, pitch = g_camera_angle.x, cp = static_cast<float>(MyCos(pitch));
	const Vec3 look = { static_cast<float>(MySin(yaw)) * cp, -static_cast<float>(MySin(pitch)), static_cast<float>(MyCos(yaw)) * cp };
	int best = -1; float least = 1e30f;
	for (size_t i = 0; i < g_interactive.size(); i++) {
		const Interactive& I = g_interactive[i];
		const Vec3 d = I.c - g_camera_position;
		const float L = d.length(), along = d.dot(look);
		if (L - I.r > I.reach || along <= 0) continue;
		const float off = (d - look * along).length() - I.r;
		if (off > AIM_SLACK * L || off >= least) continue;
		auto hits = [&](Vec3 way) {
			Vec3 o = g_camera_position; Colour<float> seen = { 0,0,0,0 }, glow = { 0,0,0,0 };
			const ZRay_Object* hit = trace_reflection(o, way, nullptr, 0, 0, 1, seen, glow);
			return hit && std::find(I.parts.begin(), I.parts.end(), obj_id(hit)) != I.parts.end();
		};
		if (!hits(look) && (I.exact || !hits(d * (1 / L)))) continue;
		best = static_cast<int>(i); least = off;
	}
	return best;
}

// Once a frame, before grab(): a click on one of these doesn't also take hold of something.
static void interact(float dt)
{
	const bool click = g_mouse_click; g_mouse_click = false;
	g_aimed = g_mouse_captured ? aimed_at() : -1;
	if (click && g_aimed >= 0) { use(g_interactive[g_aimed]); g_grab_tried = true; }
	const float want = g_aimed >= 0 ? 1.0f : 0.0f;
	g_aim_dot += (want - g_aim_dot) * (1 - std::exp(-dt / 0.06f));
	if (std::fabs(want - g_aim_dot) < 0.01f) g_aim_dot = want;
	for (Interactive& I : g_interactive) if (I.t < 1e8f) {		// in quickly, a moment, and back out
		I.t += dt;
		const float k = I.t < 0.06f ? I.t / 0.06f : I.t < 0.16f ? 1.0f : std::max(1 - (I.t - 0.16f) / 0.25f, 0.0f);
		for (size_t i = 0; i < I.parts.size(); i++) g_objects[I.parts[i]].s = I.home[i] + I.push * (k * k * (3 - 2 * k));
		if (k <= 0 && I.t > 0.2f) I.t = 1e9f;
	}
}

// The dot: white, with a thin dark edge so it shows on anything, a soft pixel round it.
static void render_aim_dot(SDL_Renderer* renderer)
{
	if (g_aim_dot <= 0) return;
	const float R = 3.0f, EDGE = 1.2f;
	for (int y = -6; y <= 6; y++) for (int x = -6; x <= 6; x++) {
		const float d = std::sqrt(static_cast<float>(x * x + y * y));
		const float in = std::clamp(R + 0.5f - d, 0.0f, 1.0f), out = std::clamp(R + EDGE + 0.5f - d, 0.0f, 1.0f);
		const float a = 0.8f * in + 0.4f * (out - in); if (a <= 0) continue;
		const Uint8 c = static_cast<Uint8>(255 * 0.8f * in / a);
		SDL_SetRenderDrawColor(renderer, c, c, c, static_cast<Uint8>(255 * a * g_aim_dot));
		SDL_RenderPoint(renderer, SCREEN_WIDTH / 2.0f + x, SCREEN_HEIGHT / 2.0f + y);
	}
}

// For tests: stand at `eye` looking `turn`, `tilt`; is something to use in the middle of the view? `click` it as well, if asked.
int bench_aim(Vec3 eye, float turn, float tilt, bool click)
{
	frame_collect();
	g_camera_position = eye; g_camera_angle = { tilt, turn, 0 };
	const bool was = g_mouse_captured; g_mouse_captured = true; g_mouse_click = click;
	interact(0);
	g_mouse_captured = was;
	return g_aimed;
}
// For tests: press the lift button for `name` from where you are, then let `secs` go by, standing still.
static void doors_move(float dt);
bool bench_lift(const std::string& name, float secs)
{
	frame_collect();
	if (!name.empty()) lift_to(name);
	const bool on = g_ride.from >= 0;
	for (float t = 0; t < secs; t += 1.0f / 60) { doors_move(1.0f / 60); g_phys.step(1.0f / 60); place_bodies(); }
	return on;
}
// For tests: let `secs` go by for the krill and anything that's been pressed. Says how many krill there are.
int bench_krill(float secs)
{
	frame_collect();
	for (float t = 0; t < secs; t += 1.0f / 60) g_krill.step(1.0f / 60);
	return static_cast<int>(g_krill.all.size());
}

// Each door opens as you come within its reach, and shuts once you're out of it, with a whoosh either way. The
// leaves start and stop gently.
static void doors_move(float dt)
{
	ride(dt);
	for (Door& D : g_doors) {
		const float d = std::hypot(g_camera_position.x - D.at.x, g_camera_position.z - D.at.z);
		const bool want = d < D.near_ && !riding(D);
		if (want != D.opening) { D.opening = want; if (g_video_sound) sound_whoosh(want, std::max(0.0f, 1 - d / 900)); }
		const float was = D.open;
		D.open = want ? std::min(D.open + dt / 0.4f, 1.0f) : std::max(D.open - dt / 0.5f, 0.0f);
		if (D.open == was) continue;
		auto ease = [](float x) { return x * x * (3 - 2 * x); };
		const float k = ease(D.open) - ease(was);
		for (size_t i = 0; i < D.leaves.size(); i++) g_phys.bodies[D.leaves[i]].nudge(D.slide[i] * k);
		place_bodies();
	}
}

// For tests: walk from `from` to `to` at walking speed (400 a second), a 60th of a second at a time, with the doors
// working, then stand `after` seconds. Prints where you are, how open each door is and what you'd hear, when any changes.
Vec3 bench_walk_doors(Vec3 from, const Vec3& to, float after)
{
	g_camera_position = from;
	const float dx = to.x - from.x, dz = to.z - from.z, len = std::sqrt(dx * dx + dz * dz), dt = 1.0f / 60;
	int was_room = -2; bool was_open = false, was_shut = false;
	for (float t = 0, walked = 0; walked < len || t < after; ) {
		if (walked < len) {
			const float step = std::min(400 * dt, len - walked); walked += step;
			for (int k = 0; k < 2; k++) {
				g_camera_position.x += step / 2 * dx / len; g_camera_position.z += step / 2 * dz / len;
				keep_out_of_walls(g_camera_position);
			}
		}
		else t += dt;
		doors_move(dt);
		g_phys.step(dt); place_bodies();
		g_eye_room = room_at(g_camera_position);
		const Door* nd = nullptr;		// the nearest door
		for (const Door& D : g_doors) if (!nd || std::hypot(g_camera_position.x - D.at.x, g_camera_position.z - D.at.z) < std::hypot(g_camera_position.x - nd->at.x, g_camera_position.z - nd->at.z)) nd = &D;
		const bool open = nd && nd->open >= 1, shut = nd && nd->open <= 0;
		if (g_eye_room != was_room || open != was_open || shut != was_shut)
			printf("  at %.0f %.0f: room %s, door %.2f, music %.2f\n", g_camera_position.x, g_camera_position.z, g_eye_room >= 0 ? g_rooms[g_eye_room].name.c_str() : "none",
				nd ? nd->open : -1.0f, video_volume(g_camera_position));
		was_room = g_eye_room; was_open = open; was_shut = shut;
	}
	return g_camera_position;
}

// For the benchmark: walk about at random inside. Nobody should get out except through the tunnel mouth.
void bench_hits(int walks)
{
	struct Room { float x0, x1, z0, z1; } rooms[5] = { { -400,400,-400,400 }, { -100,100,-1000,-400 }, { -400,600,-1200,-1000 }, { 400,600,-2800,-1200 }, { 400,600,-3400,-2800 } };
	unsigned seed = 7; auto rnd = [&]() { seed = seed * 1664525u + 1013904223u; return (seed >> 8) / 16777216.0f; };
	int out = 0, mouth = 0;
	for (int k = 0; k < walks; k++) {
		const Room& R = rooms[k % 5];
		Vec3 p = { R.x0 + 30 + rnd() * (R.x1 - R.x0 - 60), 0, R.z0 + 30 + rnd() * (R.z1 - R.z0 - 60) };
		keep_out_of_walls(p);
		for (int turn = 0; turn < 8; turn++) {
			const float a = rnd() * 6.2831853f;
			for (int n = 0; n < 150; n++) { const Vec3 was = p; p.x += 10 * std::sin(a); p.z += 10 * std::cos(a); keep_out_of_walls(p); if (g_ground.on) walk_on_ground(was, p); if (p.z < g_ground.mouth_z) break; }
			if (p.z < g_ground.mouth_z) break;
		}
		bool in = false;
		for (const Room& q : rooms) in |= p.x > q.x0 && p.x < q.x1 && p.z > q.z0 - 1 && p.z < q.z1 + 1;
		if (p.z < g_ground.mouth_z) mouth++; else if (!in) { if (out++ < 5) printf("got out at %.0f %.0f %.0f\n", p.x, p.y, p.z); }
	}
	printf("walks: %d, left by the mouth: %d, through a wall: %d\n", walks, mouth, out);
}

void process_inputs(void)
{
	// Seconds since the last call, so speed doesn't depend on the frame rate. Capped, so a stall can't
	// throw the camera across the room.
	static Uint64 last_ns = 0;
	Uint64 now_ns = SDL_GetTicksNS();
	float dt = last_ns ? std::min(static_cast<float>(now_ns - last_ns) * 1e-9f, 0.1f) : 0.0f;
	last_ns = now_ns;

	g_movement_multiplier = 2.0f;
	if (key_get(SDL_SCANCODE_LSHIFT)) g_movement_multiplier = 5.0f;
	else if (key_get(SDL_SCANCODE_LCTRL)) g_movement_multiplier = 0.5f;

	// Look: mouse movement since the last frame, plus the Y/H keys. Moving the mouse up looks up.
	if (key_get_clear(SDL_SCANCODE_LEFTBRACKET)) g_mouse_sensitivity = std::max(g_mouse_sensitivity - 0.01f, 0.01f);
	if (key_get_clear(SDL_SCANCODE_RIGHTBRACKET)) g_mouse_sensitivity = std::min(g_mouse_sensitivity + 0.01f, 1.0f);
	// The mouse and Y/H move where you mean to look; the view follows it, eased (most of the way in a tenth of
	// a second), so turning is smooth on video. Anything else that sets the view (F1, tests) is taken as is.
	static Vec3 want = g_camera_angle, shown = g_camera_angle;
	if (g_camera_angle.x != shown.x || g_camera_angle.y != shown.y) want = g_camera_angle;
	want.y += g_mouse_dx * g_mouse_sensitivity;
	want.x -= g_mouse_dy * g_mouse_sensitivity;
	g_mouse_dx = g_mouse_dy = 0;
	const float look = 45.0f * g_movement_multiplier * dt;		// degrees
	if (key_get(SDL_SCANCODE_Y)) want.x -= look;
	if (key_get(SDL_SCANCODE_H)) want.x += look;
	want.x = std::min(std::max(want.x, -85.0f), 85.0f);		// pitch stops short of straight up/down
	const float follow = 1 - std::exp(-dt / 0.045f);
	float dy = std::fmod(want.y - g_camera_angle.y, 360.0f);	// yaw the short way round
	if (dy > 180) dy -= 360; else if (dy < -180) dy += 360;
	g_camera_angle.y += dy * follow;
	g_camera_angle.x += (want.x - g_camera_angle.x) * follow;
	if (std::fabs(dy) < 0.01f && std::fabs(want.x - g_camera_angle.x) < 0.01f) { g_camera_angle.y = want.y; g_camera_angle.x = want.x; }
	g_camera_angle.y = std::fmod(g_camera_angle.y, 360.0f);		// yaw wraps to 0..360
	if (g_camera_angle.y < 0) g_camera_angle.y += 360.0f;
	want.y = g_camera_angle.y + std::fmod(want.y - g_camera_angle.y, 360.0f);
	shown = g_camera_angle;

	// Move: forward/back and strafe, always level with the floor.
	float fwd = 0, side = 0;
	if (key_get(SDL_SCANCODE_UP) || key_get(SDL_SCANCODE_W)) fwd += 1;
	if (key_get(SDL_SCANCODE_DOWN) || key_get(SDL_SCANCODE_S)) fwd -= 1;
	if (key_get(SDL_SCANCODE_RIGHT) || key_get(SDL_SCANCODE_D)) side += 1;
	if (key_get(SDL_SCANCODE_LEFT) || key_get(SDL_SCANCODE_A)) side -= 1;
	// Speed eases up to what the keys ask for and back down when they're let go (about a third of a second
	// either way), so the camera glides rather than jerks: better to film.
	{
		static float vf = 0, vs = 0;		// forward and sideways speed now, in units of the walking speed
		const float n = (fwd != 0 && side != 0) ? 0.7071f : 1.0f;			// no faster diagonally
		const float tf = fwd * n * g_movement_multiplier, ts = side * n * g_movement_multiplier;
		const float ease = 1 - std::exp(-dt / 0.12f);
		vf += (tf - vf) * ease; vs += (ts - vs) * ease;
		if (tf == 0 && std::fabs(vf) < 0.01f) vf = 0;
		if (ts == 0 && std::fabs(vs) < 0.01f) vs = 0;
		const float sp = std::sqrt(vf * vf + vs * vs);
		fwd = sp > 0 ? vf / sp : 0; side = sp > 0 ? vs / sp : 0;
		g_walk_speed = sp;
	}
	if (fwd != 0 || side != 0)
	{
		float step = 200.0f * g_walk_speed * dt;	// world units
		float sn = static_cast<float>(MySin(g_camera_angle.y)), cs = static_cast<float>(MyCos(g_camera_angle.y));
		const int steps = static_cast<int>(step / 10) + 1;		// short ones, so you can't step right through a wall
		for (int k = 0; k < steps; k++) {
			const Vec3 was = g_camera_position;
			g_camera_position.x += (fwd * sn + side * cs) * step / steps;
			g_camera_position.z += (fwd * cs - side * sn) * step / steps;
			if (!g_phys.bodies.empty() && dt > 0) {		// push whatever's in the way
				you_are_here();
				const physics::V2 walk = { (fwd * sn + side * cs) * step / dt, (fwd * cs - side * sn) * step / dt };
				if (g_phys.push({ g_camera_position.x, g_camera_position.z }, 22, g_camera_position.y - 10, g_camera_position.y + 80, walk)) place_bodies();
			}
			keep_out_of_walls(g_camera_position);
			if (g_ground.on) walk_on_ground(was, g_camera_position);
		}
	}

	interact(dt);
	g_krill.step(dt);
	if (!g_phys.bodies.empty()) grab(dt);
	doors_move(dt);
	if (!g_phys.bodies.empty() && dt > 0) { you_are_here(); g_phys.step(dt); place_bodies(); }		// rolling on, and slowing down

	// F-keys are for what zRay shows off, and letters for the rest.
	if (key_get_clear(SDL_SCANCODE_E)) g_option_ambient = !g_option_ambient;
	if (key_get_clear(SDL_SCANCODE_F4)) g_option_ao = !g_option_ao;
	if (key_get_clear(SDL_SCANCODE_F5)) g_fog = g_fog == 0 ? 1 : g_fog == 4 ? 0 : g_fog * 2;
	if (key_get_clear(SDL_SCANCODE_F8)) g_option_dispersion = !g_option_dispersion;
	if (key_get_clear(SDL_SCANCODE_U)) g_option_glass = !g_option_glass;
	if (key_get_clear(SDL_SCANCODE_TAB)) g_show_panel = !g_show_panel;
	if (key_get_clear(SDL_SCANCODE_J)) g_option_antialias = !g_option_antialias;
	if (key_get_clear(SDL_SCANCODE_Q)) g_option_shadows = !g_option_shadows;
	if (key_get_clear(SDL_SCANCODE_L)) g_option_lighting = !g_option_lighting;
	if (key_get_clear(SDL_SCANCODE_K)) g_option_render_lights = !g_option_render_lights;
	if (key_get_clear(SDL_SCANCODE_T)) g_option_textures = !g_option_textures;
	if (key_get_clear(SDL_SCANCODE_F6)) g_soft_shadows = g_soft_shadows == 0 ? 1 : g_soft_shadows == 4 ? 0 : g_soft_shadows * 2;
	if (key_get_clear(SDL_SCANCODE_F)) g_option_reflect_full = !g_option_reflect_full;
	if (key_get_clear(SDL_SCANCODE_V)) g_reflect_depth = (g_reflect_depth + 1) % 9;
	if (key_get_clear(SDL_SCANCODE_1)) {		// reflections off, or back on with as many bounces as they had
		static int depth = 2;
		if (g_reflect_depth > 0) { depth = g_reflect_depth; g_reflect_depth = 0; } else g_reflect_depth = depth;
	}
	if (key_get_clear(SDL_SCANCODE_B)) g_option_bump = !g_option_bump;
	if (key_get_clear(SDL_SCANCODE_F2)) g_option_glow = !g_option_glow;
	if (key_get_clear(SDL_SCANCODE_F3)) g_option_bounce = !g_option_bounce;
	if (key_get_clear(SDL_SCANCODE_I)) g_option_overexposed = !g_option_overexposed;
	if (key_get_clear(SDL_SCANCODE_F9)) g_option_bloom = !g_option_bloom;
	if (key_get_clear(SDL_SCANCODE_F7)) g_option_scatter = !g_option_scatter;
	if (key_get_clear(SDL_SCANCODE_F10)) g_option_through = !g_option_through;
	if (key_get_clear(SDL_SCANCODE_F11)) g_option_rough = !g_option_rough;
	if (key_get_clear(SDL_SCANCODE_F12)) focus_next();
	if (key_get_clear(SDL_SCANCODE_MINUS) && g_option_focus) g_focus_aperture = std::max(g_focus_aperture / 1.25f, 0.05f);
	if (key_get_clear(SDL_SCANCODE_EQUALS) && g_option_focus) g_focus_aperture = std::min(g_focus_aperture * 1.25f, 4.0f);
	if (key_get_clear(SDL_SCANCODE_G)) g_option_specular = !g_option_specular;
	if (key_get_clear(SDL_SCANCODE_C)) g_option_shadow_cache = !g_option_shadow_cache;
	if (key_get_clear(SDL_SCANCODE_Z) && g_screen_divisor > 1) g_screen_divisor--;
	if (key_get_clear(SDL_SCANCODE_X) && g_screen_divisor < 11) g_screen_divisor++;
	if (key_get_clear(SDL_SCANCODE_N) && g_threads_requested > 1) g_threads_requested -= 1;
	if (key_get_clear(SDL_SCANCODE_M) && g_threads_requested < MAX_THREADS) g_threads_requested += 1;

	// Time of day: hold to move the sun.
	const float hours = (key_get(SDL_SCANCODE_PERIOD) ? dt : 0) - (key_get(SDL_SCANCODE_COMMA) ? dt : 0);
	if (g_sky_on && hours != 0) { g_sky_time = std::min(std::max(g_sky_time + hours, 5.0f), 19.0f); set_sun(); }

	if (key_get_clear(SDL_SCANCODE_F1) && !g_places.empty()) {
		g_place = next_place();
		const Place& to = g_places[g_place];
		if (g_held >= 0) { g_phys.bodies[g_held].held = false; g_phys.bodies[g_held].nudge({ 0, 0 }); g_held = -1; g_grab_tried = true; }		// what you were holding stays behind
		g_camera_position = to.s; g_camera_angle.y = to.turn; g_camera_angle.x = to.tilt;
		keep_out_of_walls(g_camera_position);		// a ball may have been pushed there
		g_exposure_snap = 2;
	}

	if (key_get_clear(SDL_SCANCODE_R)) g_render_timer_lowest = 10000;

	if (key_get(SDL_SCANCODE_O)) g_eye += 10;
	if (key_get(SDL_SCANCODE_P)) g_eye -= 10;

}





inline void set_plane(ZRay_Object& Mesh, Vec3 s, Vec3 da, Vec3 db) {
	Mesh.pType = 1;
	//Mesh.SurfaceTexture = -1;
	//Mesh.SurfaceMultH = 1;
	//Mesh.SurfaceMultW = 1;
	Mesh.s = s;
	Mesh.dA = da;
	Mesh.dB = db;
	Mesh.pre_compute();
}

inline z_size_t create_plane(Vec3 s, Vec3 da, Vec3 db, Colour<float> c, int32_t tx, UV tx_mult) {

	ZRay_Object Mesh;// = g_objects[g_objects_cnt];
	Mesh.idx = g_objects_cnt;

	set_plane(Mesh, s, da, db);
	Mesh.SurfaceTexture = tx;
	Mesh.SurfaceMultW = tx_mult.u;
	Mesh.SurfaceMultH = tx_mult.v;
	Mesh.colour = c;
	g_objects.push_back(Mesh);

	g_objects_cnt += 1;
	
	return g_objects_cnt - 1;

}


// One face of a mesh: 3 corners, or 4 in order round the edge. `d` = `c` for a triangle. The way out of the solid is
// (b - a) x (c - a).
//
// A face is a plane (pType 1) like any other, so everything that works on planes works on it: kept shadows, corners
// that darken, bounced light, mirrors. A plane is a parallelogram with, maybe, its far edge cut at a slant (`cut` in
// ZRay_Object). That covers a triangle, a parallelogram, and any four-sided face with two sides parallel, which is most
// of what a hull is made of. Any other four corners become two triangles.
static void add_face(const Vec3& a, const Vec3& b, const Vec3& c, const Vec3& d, Colour<float> colour, int32_t tx, UV uvm)
{
	const Vec3 p[4] = { a, b, c, d }, out = Vec3(b - a).cross_product(c - a);
	const bool three = (c - d).length() < 1e-4f;
	const float size = std::sqrt(std::max(out.length(), 1e-12f));
	int base = three ? 0 : -1; float far_ = 0;		// the longer of two parallel sides goes from p[base] to the next, and the other is `far_` of it
	if (!three && std::fabs((d - a).dot(out.unitary())) < 1e-3f * size) for (int k = 0; k < 4; k++) {
		const Vec3 near_side = p[(k + 1) & 3] - p[k], other = p[(k + 2) & 3] - p[(k + 3) & 3];
		const float n1 = near_side.length(), n2 = other.length();
		if (n1 < 1e-4f || n2 > n1 * 1.00001f) continue;
		if (near_side.cross_product(other).length() > 1e-4f * n1 * n1 || near_side.dot(other) < 0) continue;
		base = k; far_ = std::min(n2 / n1, 1.0f); break;
	}
	if (base < 0) {		// not flat, or no two sides parallel: two triangles, split along the shorter diagonal
		if ((c - a).length() <= (d - b).length()) { add_face(a, b, c, c, colour, tx, uvm); add_face(a, c, d, d, colour, tx, uvm); }
		else { add_face(b, c, d, d, colour, tx, uvm); add_face(b, d, a, a, colour, tx, uvm); }
		return;
	}
	const Vec3& s = p[(base + 1) & 3];		// from the far end of that side, so that dA x dB points in
	Vec3 dA = p[base] - s, dB = p[(base + 2) & 3] - s;
	if (dA.cross_product(dB).length() < 1e-4f) return;		// nothing left of it
	// Each face is a hair bigger all round than its corners say. Two faces that share an edge work out where it is from
	// different corners, and the rounding could leave a crack for a ray to slip through. This makes them overlap.
	const float lenA = dA.length(), lenB = dB.length(), hair = 0.02f, q = far_ > 0.9999f ? 0 : (1 - far_) * lenA / lenB;
	const Vec3 au = dA * (1 / lenA), bu = dB * (1 / lenB);
	const float A = lenA + 2 * hair * (1 + q), B = lenB + 2 * hair;
	ZRay_Object& o = g_objects[create_plane(s - au * hair - bu * hair, au * A, bu * B, colour, tx, uvm)];
	o.mesh = true;
	o.cut = q * B / A;
}

inline z_size_t create_sphere(Vec3 s, float radius, Colour<float> c, int32_t tx, UV tx_mult)
{
	ZRay_Object Mesh; //' = g_objects[g_objects_cnt];
	Mesh.idx = g_objects_cnt;

	Mesh.pType = 2;
	Mesh.SurfaceTexture = tx;
	Mesh.SurfaceMultW = tx_mult.u;
	Mesh.SurfaceMultH = tx_mult.v;
	Mesh.colour = c;
	Mesh.s = s;
	Mesh.radius_squared = radius * radius;
	g_objects.push_back(Mesh);

	g_objects_cnt += 1;
	return g_objects_cnt - 1;

}


inline z_size_t create_box(Vec3 s, Vec3 e, Colour<float> c, int32_t tx, UV tx_mult)
{
	z_size_t StartInd = 0;
	StartInd = create_plane({ s.x + e.x, s.y + e.y, s.z }, { -e.x, 0, 0 }, { 0, -e.y, 0 }, c, tx,tx_mult);
	StartInd = create_plane({ s.x + e.x, s.y, s.z + e.z }, { -e.x, 0, 0 }, { 0, e.y, 0 }, c, tx, tx_mult);
	StartInd = create_plane({ s.x + e.x, s.y, s.z }, { -e.x, 0, 0 }, { 0, 0, e.z }, c, tx, tx_mult); // Top
	StartInd = create_plane({ s.x, e.y + s.y, s.z }, { e.x, 0, 0 }, { 0, 0, e.z }, c, tx, tx_mult); // Bottom
	StartInd = create_plane({ s.x, s.y, s.z }, { 0, e.y, 0 }, { 0, 0, e.z }, c, tx, tx_mult);
	StartInd = create_plane({ s.x + e.x, s.y + e.y, s.z }, { 0, -e.y, 0 }, { 0, 0, e.z }, c, tx, tx_mult);

	return StartInd - 5;
}


inline void rebuild_box(z_size_t mesh_idx, Vec3 s, Vec3 e)
{
	z_size_t StartInd = 0;
	//set_plane(Mesh, s, da, db);
	set_plane(g_objects[mesh_idx + 0], { s.x + e.x, s.y + e.y, s.z }, { -e.x, 0, 0 }, { 0, -e.y, 0 });
	set_plane(g_objects[mesh_idx + 1], { s.x + e.x, s.y, s.z + e.z }, { -e.x, 0, 0 }, { 0, e.y, 0 });
	set_plane(g_objects[mesh_idx + 2], { s.x + e.x, s.y, s.z }, { -e.x, 0, 0 }, { 0, 0, e.z }); // Top
	set_plane(g_objects[mesh_idx + 3], { s.x, e.y + s.y, s.z }, { e.x, 0, 0 }, { 0, 0, e.z }); // Bottom
	set_plane(g_objects[mesh_idx + 4], { s.x, s.y, s.z }, { 0, e.y, 0 }, { 0, 0, e.z });
	set_plane(g_objects[mesh_idx + 5], { s.x + e.x, s.y + e.y, s.z }, { 0, -e.y, 0 }, { 0, 0, e.z });

}


// Can any of the tunnel's cross-section at depth z be seen from p?
static bool sees_tunnel(const Vec3& p, float z)
{
	const Ground& G = g_ground;
	if (p.z <= z) return true;
	std::vector<ShadowPlane> walls;
	for (auto& q : g_objects) {
		if (q.pType != 1 || !q.indoors || is_dynamic_object(&q)) continue;
		const Vec3 sr = q.s - p; const float D1 = sr.dot(q.nu);
		if (D1 >= 0) walls.push_back(ShadowPlane(&q, sr, D1));
	}
	for (int k = 0; k < 400; k++) {
		const Vec3 to = Vec3{ G.mouth_x0 + (G.mouth_x1 - G.mouth_x0) * (k % 20 + 0.5f) / 20, G.mouth_y0 + (G.mouth_y1 - G.mouth_y0) * (k / 20 + 0.5f) / 20, z } - p;
		bool hidden = false;
		for (const ShadowPlane& w : walls) if ((hidden = shadow_plane_hit(w, to))) break;
		if (!hidden) return true;
	}
	return false;
}

// The land: see terrain.h. Everything is worked out from a few numbers in the world file.
static void load_hill(json::JSON& j, const Material& material)
{
	auto list = [&](const char* key, float* out, int n) { for (int k = 0; k < n; k++) { json::JSON& v = j[key][k]; out[k] = v.JSONType() == json::JSON::Class::Integral ? static_cast<float>(v.ToInt()) : static_cast<float>(v.ToFloat()); } };
	Ground& G = g_ground;
	float mouth[5], slopes[3];
	list("mouth", mouth, 5); list("slopes", slopes, 3); list("over", G.rooms, 4); list("detail", G.core, 4); list("lawn", G.meadow, 4); list("height", &G.height, 1);
	G.mouth_x0 = mouth[0]; G.mouth_x1 = mouth[1]; G.mouth_y0 = mouth[2]; G.mouth_y1 = mouth[3]; G.mouth_z = mouth[4];
	G.slope_x = slopes[0]; G.slope_front = slopes[1]; G.slope_back = slopes[2];
	G.cliff = Cliff(); G.rock = -1;
	if (j.hasKey("cliff")) {		// how high, then the stone front: x0, x1, and how high it is
		json::JSON& q = j["cliff"]; auto num = [](json::JSON& v) { return v.JSONType() == json::JSON::Class::Integral ? static_cast<float>(v.ToInt()) : static_cast<float>(v.ToFloat()); };
		Cliff& C = G.cliff; C.on = true; C.level = G.level; C.front = G.mouth_z; C.high = num(q["high"]);
		for (int k = 0; k < 3; k++) C.flat[k] = num(q["flat"][k]);
		for (int k = 0; k < 4; k++) C.hole[k] = mouth[k];
		G.rock = q["texture"].ToInt();
		G.rocks = q.hasKey("rocks") ? q["rocks"].ToInt() : 0; G.clear.clear(); G.tone = { 1, 1, 1 };
		if (q.hasKey("clear")) for (auto& b : q["clear"].ArrayRange()) G.clear.push_back({ num(b[0]), num(b[1]), num(b[2]), num(b[3]) });
		if (q.hasKey("tone")) G.tone = { num(q["tone"][0]), num(q["tone"][1]), num(q["tone"][2]) };
		g_rock_pic.make(*g_textures[G.rock]);
	}
	const auto t0 = std::chrono::steady_clock::now();
	G.build();
	SDL_Log("hill: %d triangles, %d boxes, %.0f ms", G.triangles, static_cast<int>(G.tree.wide.size()), std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());

	ZRay_Object o;
	o.idx = g_objects_cnt++; o.pType = 3;
	o.s = { 0, G.level, 0 }; o.dA = o.dAu = { 0,0,1 }; o.dB = o.dBu = { 1,0,0 }; o.dA_len = o.dB_len = 1; o.n = o.nu = { 0,1,0 }; o.radius_squared = 0;
	o.SurfaceTexture = j["texture"].ToInt(); o.SurfaceMultW = o.SurfaceMultH = 1.0f / 200;
	o.colour = { 0,1,1,1 };
	o.material = material;
	g_objects.push_back(o);
	G.object = &g_objects.back();
	G.on = true;
	for (auto& q : g_objects) if (q.pType != 3) q.indoors = q.material.geodesic <= 0 && G.inside(q.pType == 1 ? q.s + q.dA * 0.5f + q.dB * 0.5f : q.s);	// a dome stands out of the hill

	for (auto& q : g_objects) {
		if (q.pType == 3 || q.indoors || !q.casts_shadows || q.dA_len * q.dB_len > 1e6f) continue;		// the lawn only gets shadows
		if (q.smooth >= 0 && g_smooth[q.smooth]->trunk) { const SmoothMesh& M = *g_smooth[q.smooth]; G.tall.push_back({ M.lo.x, M.lo.y, M.lo.z, M.hi.x, M.hi.y, M.hi.z }); continue; }
		const float R = q.pType == 2 ? std::sqrt(q.radius_squared) : 0;
		const Vec3 a = q.pType == 2 ? Vec3{ 0,0,0 } : q.dA, b = q.pType == 2 ? Vec3{ 0,0,0 } : q.dB;
		const float s[3] = { q.s.x, q.s.y, q.s.z }, u[3] = { a.x, a.y, a.z }, v[3] = { b.x, b.y, b.z };
		for (int k = 0; k < 3; k++) {
			G.things[k] = std::min(G.things[k], s[k] + std::min(u[k], 0.0f) + std::min(v[k], 0.0f) - R);
			G.things[k + 3] = std::max(G.things[k + 3], s[k] + std::max(u[k], 0.0f) + std::max(v[k], 0.0f) + R);
		}
	}
	std::copy(std::begin(G.things), std::end(G.things), G.still_things);

	// Which lamps inside can't be seen from anywhere in the mouth? Nothing outside needs to ask about those.
	for (auto& L : g_lights) {
		if (L.Type == 3 || &L == &g_lights[0]) continue;		// 0 moves with the camera
		L.stays_in = G.inside(L.s) && !sees_tunnel(L.s, G.mouth_z);
	}
}

// For the benchmark: does the tree of boxes find the same triangle as testing every one?
void bench_tree(int rays)
{
	const TriangleTree& T = g_ground.tree;
	unsigned seed = 1; auto rnd = [&]() { seed = seed * 1664525u + 1013904223u; return (seed >> 8) / 16777216.0f; };
	int hits = 0, wrong = 0, wrong_any = 0;
	for (int k = 0; k < rays; k++) {
		const Vec3 o = { rnd() * 6000 - 2500, 80 - rnd() * 900, rnd() * 8000 - 6000 }, r = Vec3{ rnd() * 2 - 1, (rnd() * 2 - 1) * (k & 1 ? 1 : 0.1f), rnd() * 2 - 1 }.unitary();
		float all = 1e7f;
		for (const auto& B : T.blocks) all = block_nearest(B, o, r, 0.01f, all);
		hits += all < 1e7f; wrong += T.walk<false>(o, r, 0.01f, 1e7f) != all; wrong_any += (T.walk<true>(o, r, 0.01f, 1e7f) < 1e7f) != (all < 1e7f);
	}
	printf("tree: %d rays, %d hit, %d wrong, %d wrong for shadows\n", rays, hits, wrong, wrong_any);
}

bool shut_in(const Vec3& eye)
{
	if (!g_ground.inside(eye)) return false;
	// In a room that sees nowhere outside the rooms, there's no seeing the tunnel mouth either. (The test below only knows
	// about walls: from the planetarium, where there are none, it would see the mouth straight through the hill.)
	if (const int at = room_at(eye); at >= 0 && !(g_rooms[at].sees & ROOM_ELSEWHERE)) return true;
	return !sees_tunnel(eye, g_ground.mouth_z + 600);
}

std::map<std::string, std::shared_ptr<Texture>> g_texture_cache;		// so changing worlds doesn't load them again

// A lamp for a panel that lights what's in front of it: `out` in front of u, v on the wall.
static void add_panel_light(const ZRay_Object& wall, float u, float v, float out, float size, const Colour<float>& colour, float reach)
{
	Light L;
	L.Type = 1; L.Enabled = true;
	L.faces = wall.nu * -1;		// nu points into the wall
	L.panel = true;
	L.s = wall.s + wall.dA * u + wall.dB * v + L.faces * out;
	L.direction = L.s; L.Cone = L.FuzFactor = 0;
	L.colour = colour; L.size = size; L.reach = reach;
	g_lights.push_back(L); g_lights_cnt++;
}

static void load_glow(json::JSON& world)
{
	for (const ZRay_Object& o : g_objects) {
		if (o.pType != 1 || o.material.emit <= 0 || o.material.cast <= 0) continue;
		// The light has the panel's average colour, as bright as `cast` says.
		float c[3] = { o.colour.r, o.colour.g, o.colour.b };
		if (o.SurfaceTexture >= 0 && o.SurfaceTexture < static_cast<int32_t>(g_textures_cnt)) {
			const Texture& T = *g_textures[o.SurfaceTexture];
			double sum[3] = {};
			const size_t n = static_cast<size_t>(T.bmWidth) * T.bmHeight;
			for (size_t k = 0; k < n; k++) { const Colour<BYTE>& p = T.pixels()[k]; sum[0] += p.r; sum[1] += p.g; sum[2] += p.b; }
			for (int k = 0; k < 3; k++) c[k] *= static_cast<float>(sum[k] / n);
		}
		const float most = std::max(std::max(c[0], c[1]), std::max(c[2], 1e-6f)), k = o.material.cast / most;
		add_panel_light(o, 0.5f, 0.5f, 10, std::min(o.dA_len, o.dB_len) * 0.25f, { 0, c[2] * k, c[1] * k, c[0] * k }, o.material.reach);
	}

	// A starship's windows: the light of space at warp comes in through each (see starship.h), from just inside it.
	if (world.hasKey("starship") && world["starship"].hasKey("windows")) {
		json::JSON& W = world["starship"]["windows"];
		auto num = [](json::JSON& v) { return v.JSONType() == json::JSON::Class::Integral ? static_cast<float>(v.ToInt()) : static_cast<float>(v.ToFloat()); };
		Colour<float> c; c.fromJSON(W["colour"]);
		const Vec3 faces = Vec3{ num(W["faces"][0]), num(W["faces"][1]), num(W["faces"][2]) }.unitary();
		for (auto& at : W["at"].ArrayRange()) {
			Light L;
			L.Type = 1; L.Enabled = true; L.panel = true; L.warp = true;
			L.s = { num(at[0]), num(at[1]), num(at[2]) }; L.faces = faces;
			L.direction = L.s; L.Cone = L.FuzFactor = 0;
			L.colour = L.base = c; L.size = num(W["size"]); L.reach = num(W["reach"]);
			g_lights.push_back(L); g_lights_cnt++;
		}
	}

	g_signs.clear();
	if (!world.hasKey("neon")) return;
	// One sign, or a list of them, each on a wall of its own.
	std::vector<json::JSON*> list;
	if (world["neon"].JSONType() == json::JSON::Class::Array) for (int i = 0; i < static_cast<int>(world["neon"].length()); i++) list.push_back(&world["neon"][i]);
	else list.push_back(&world["neon"]);
	auto num = [&](json::JSON& v) { return v.JSONType() == json::JSON::Class::Integral ? static_cast<float>(v.ToInt()) : static_cast<float>(v.ToFloat()); };
	for (json::JSON* jp : list) {
		json::JSON& j = *jp;
		const size_t id = static_cast<size_t>(j["wall"].ToInt());		// counting the world file's objects from 0
		size_t at = 0;
		for (; at < g_objects.size() && g_objects[at].linked_light; at++) {}	// the lamps come first
		size_t n = 0;
		for (auto& o : world.at("objects").ArrayRange()) { if (n++ == id) break; at += o["type"].ToInt() == 3 ? 6 : 1; }
		if (at >= g_objects.size() || g_objects[at].pType != 1 || g_objects[at].sign >= 0) { SDL_Log("world.json: a neon sign's wall isn't a flat object, or has one already"); continue; }
		ZRay_Object& wall = g_objects[at];
		const float u = num(j["at"][0]), v = num(j["at"][1]), width = num(j["width"]), cast = num(j["cast"]), reach = std::max(num(j["reach"]), 1.0f);
		NeonSign S;
		if (j.hasKey("text")) {
			S.text = j["text"].ToString();
			auto ink = [](const std::string& c) { return c == "pink" ? NeonSign::PINK : c == "amber" ? NeonSign::AMBER : c == "green" ? NeonSign::GREEN : c == "red" ? NeonSign::RED : NeonSign::BLUE; };
			S.ink = ink(j.hasKey("colour") ? j["colour"].ToString() : "blue");
			S.ink2 = j.hasKey("colour2") ? ink(j["colour2"].ToString()) : S.ink;
		}
		S.hang(wall, u, v, width);
		if (cast > 0 && S.text.empty()) for (int c = 0; c < 2; c++) {	// one lamp for the blue-green part and one for the pink, so the two colours mix on the floor
			const float* k = NeonSign::colour(c), x = c ? 60.0f : 18.0f, y = c ? 24.0f : 30.0f;		// in the drawing's units
			add_panel_light(wall, S.u0 + S.du * (x - S.LEFT) / S.WIDE, S.v0 + S.dv * (y - S.TOP) / S.HIGH, 10, width * 0.06f, { 0, k[2] * cast, k[1] * cast, k[0] * cast }, reach);
		}
		else if (cast > 0) {		// words: one lamp in their middle, of their colours mixed
			const float* k1 = NeonSign::colour(S.ink), * k2 = NeonSign::colour(S.ink2);
			const float k[3] = { (k1[0] + k2[0]) / 2, (k1[1] + k2[1]) / 2, (k1[2] + k2[2]) / 2 };
			add_panel_light(wall, u, v, 10, width * 0.06f, { 0, k[2] * cast, k[1] * cast, k[0] * cast }, reach);
		}
		wall.sign = static_cast<int32_t>(g_signs.size());
		g_signs.push_back(std::move(S));
	}
}

// ---- Models from files ----
// world.json's "models": [ { "file": "plant.glb", "s": [ x, 100, z ], "size": 120, "turn": 90 } ]. The file is in models/.
//   s       where it stands: the middle of its underside. The floors are at y = 100
//   through how much light on the far side of its thin sheets comes through, for red, green and blue (none if it doesn't say)
//   trunk   true: a tree (see SmoothMesh::trunk)
//   size    its longest side (100 if it doesn't say). You're about 100 tall, up to the eyes
//   turn    which way it faces, in degrees, as in "places": 0 is north
//   material, colour, smooth   if you don't like the file's own: a finish, a tint for all of it, and how sharp an edge must be, in degrees, to show
//   most    more triangles than this and it isn't loaded (MODEL_MOST if it doesn't say)
// See model.h for what's read from the file, and mesh.h for how it's drawn.
const int MODEL_MOST = 200000;

static float json_num(json::JSON& j, const char* key, float def) { return !j.hasKey(key) ? def : static_cast<float>(j[key].JSONType() == json::JSON::Class::Integral ? j[key].ToInt() : j[key].ToFloat()); }

// Give every corner that has no direction one: the average of the faces round it that meet at less than `crease` degrees.
static void round_off(Model& M, float crease)
{
	auto key = [](const Vec3& v) { return std::array<uint32_t, 3>{ std::bit_cast<uint32_t>(v.x + 0.0f), std::bit_cast<uint32_t>(v.y + 0.0f), std::bit_cast<uint32_t>(v.z + 0.0f) }; };
	std::map<std::array<uint32_t, 3>, int> spots; std::vector<int> spot(M.corners.size());
	for (size_t k = 0; k < M.corners.size(); k++) spot[k] = spots.try_emplace(key(M.corners[k].at), static_cast<int>(spots.size())).first->second;		// corners in the same place count as one
	std::vector<Vec3> n(M.tris.size()); std::vector<std::vector<int>> round(spots.size()); std::vector<Vec3> all(spots.size(), Vec3{ 0,0,0 });
	for (size_t t = 0; t < M.tris.size(); t++) {
		const auto& q = M.tris[t]; const Vec3 a = M.corners[q[0]].at;
		n[t] = Vec3(M.corners[q[1]].at - a).cross_product(M.corners[q[2]].at - a);
		for (int c : q) { round[spot[c]].push_back(static_cast<int>(t)); all[spot[c]] = all[spot[c]] + n[t]; }
	}
	const float same = std::cos(crease * 0.0174533f); const std::vector<Model::Corner> was = std::move(M.corners);
	std::vector<std::vector<int>> made(was.size()); M.corners.clear();
	for (size_t t = 0; t < M.tris.size(); t++) for (int& c : M.tris[t]) {
		const float mine = n[t].length(); const int s = spot[c]; Vec3 sum = { 0,0,0 };
		if (round[s].size() > 300) sum = all[s];		// too many to go through for each
		else for (int g : round[s]) if (n[g].dot(n[t]) >= same * mine * n[g].length()) sum = sum + n[g];
		const float len = sum.length(); sum = len > 1e-20f ? sum * (1 / len) : Vec3{ 0,-1,0 };
		int id = -1;
		for (int q : made[c]) if (M.corners[q].out.dot(sum) > 0.9999f) id = q;
		if (id < 0) { id = static_cast<int>(M.corners.size()); made[c].push_back(id); M.corners.push_back({ was[c].at, sum, was[c].uv }); }
		c = id;
	}
}

template<class F> static void add_models(json::JSON& world, F read_material)
{
	g_problems.clear();
	if (!world.hasKey("models")) return;
	std::map<std::string, std::vector<std::shared_ptr<Texture>>> pictures;		// a file that's used twice needs them once
	for (auto& j : world["models"].ArrayRange()) {
		const auto t0 = std::chrono::steady_clock::now();
		const std::string file = j["file"].ToString();
		auto problem = [&](const std::string& s) { g_problems.push_back("Model " + file + ": " + s); SDL_Log("%s", g_problems.back().c_str()); };
		Model M; std::string why;
		if (!load_model("models/" + file, static_cast<size_t>(std::max(json_num(j, "most", MODEL_MOST), 1.0f)), M, why)) { problem(why); continue; }

		// To its size, its place, and the way it faces.
		Vec3 lo = { 1e30f, 1e30f, 1e30f }, hi = { -1e30f, -1e30f, -1e30f };
		for (const auto& t : M.tris) for (int c : t) { const Vec3& p = M.corners[c].at; lo = { std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z) }; hi = { std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z) }; }
		const float longest = std::max(hi.x - lo.x, std::max(hi.y - lo.y, hi.z - lo.z)), size = json_num(j, "size", 100);
		if (!(longest > 0) || !(size > 0)) { problem("it has no size"); continue; }
		Vec3 at = { 0, 100, 0 }; if (j.hasKey("s") && j["s"].length() >= 3) at.fromJSON(j["s"]);
		const float turn = json_num(j, "turn", 180) * 0.0174533f, s = -std::sin(turn), c = -std::cos(turn), k = size / longest;
		auto spin = [&](const Vec3& v) { return Vec3{ c * v.x + s * v.z, v.y, c * v.z - s * v.x }; };
		const Vec3 foot = { (lo.x + hi.x) * 0.5f, hi.y, (lo.z + hi.z) * 0.5f };		// y points down
		bool bare = j.hasKey("smooth");
		for (auto& q : M.corners) { q.at = spin((q.at - foot) * k) + at; q.out = spin(q.out); }
		for (const auto& t : M.tris) for (int q : t) bare |= M.corners[q].out.dot(M.corners[q].out) < 0.5f;
		if (bare) round_off(M, json_num(j, "smooth", 40));

		auto& pics = pictures[file];
		if (pics.empty()) for (size_t p = 0; p < M.pictures.size(); p++) {
			ModelPicture& P = M.pictures[p];
			if (P.px.empty()) { pics.push_back(nullptr); continue; }
			auto T = std::make_shared<Texture>();
			T->bmWidth = static_cast<uint16_t>(P.w); T->bmHeight = static_cast<uint16_t>(P.h); T->filename = file; T->blinks = P.holes;		// so the smaller copies keep the holes
			T->colour_mips.push_back({ P.w, P.h, std::move(P.px) });
			build_colour_mips(*T);
			pics.push_back(T);
		}

		// Which of its materials have edges with nothing on the other side: a leaf, a flag? You can see the back of those.
		std::vector<bool> sheet(M.finishes.size());
		{
			std::map<std::array<float, 3>, int> spots; std::vector<int> spot(M.corners.size());
			for (size_t q = 0; q < M.corners.size(); q++) { const Vec3& p = M.corners[q].at; spot[q] = spots.try_emplace({ p.x, p.y, p.z }, static_cast<int>(spots.size())).first->second; }
			std::vector<std::pair<uint64_t, int>> edges;
			for (size_t t = 0; t < M.tris.size(); t++) for (int n = 0; n < 3; n++) { const uint64_t a = spot[M.tris[t][n]], b = spot[M.tris[t][(n + 1) % 3]]; if (a != b) edges.push_back({ std::min(a, b) << 32 | std::max(a, b), M.finish[t] }); }
			std::sort(edges.begin(), edges.end());
			for (size_t e = 0; e < edges.size(); e++) if ((e == 0 || edges[e - 1].first != edges[e].first) && (e + 1 == edges.size() || edges[e + 1].first != edges[e].first)) sheet[edges[e].second] = true;
		}

		// One object for each kind of surface, whatever its colours: each is one more thing for every ray to look at.
		Colour<float> tint = { 0,1,1,1 }; if (j.hasKey("colour") && j["colour"].length() >= 3) { if (j["colour"].length() == 3) j["colour"].append(0); tint.fromJSON(j["colour"]); }
		const bool own = !j.hasKey("material"); const Material given = read_material(j, "material");
		std::vector<SmoothMesh::Skin> skins; std::map<std::pair<bool, int>, std::vector<int>> kinds; std::vector<std::pair<bool, int>> kind;
		for (const ModelFinish& f : M.finishes) {
			SmoothMesh::Skin S;
			S.colour = { 0, f.b * tint.b, f.g * tint.g, f.r * tint.r }; S.emit = f.emit;
			if (f.picture >= 0) S.picture = pics[f.picture];
			S.holes = f.holes && S.picture && S.picture->blinks;
			S.sheet = sheet[skins.size()];
			skins.push_back(S);
			kind.push_back(own ? std::pair(f.metal, static_cast<int>(std::lround(std::min(std::max(f.rough, 0.0f), 1.0f) * 4))) : std::pair(false, 0));
		}
		// A tree is quicker to search as one mesh. Then the shiniest thing on it says how sharp its highlights are, and each of the others how strong its own.
		if (own && j.hasKey("trunk") && j["trunk"].ToBool() && !kind.empty()) {
			const auto best = *std::min_element(kind.begin(), kind.end()); const float most = 1 - best.second / 4.0f;
			for (size_t f = 0; f < kind.size(); f++) { const float gloss = 1 - kind[f].second / 4.0f; skins[f].shine = most > 0 ? gloss * gloss / (most * most) : 1; kind[f] = best; }
		}
		if (skins.size() > 65000) { problem("it has too many materials"); continue; }
		for (size_t t = 0; t < M.tris.size(); t++) kinds[kind[M.finish[t]]].push_back(static_cast<int>(t));
		float area = 0; for (const auto& t : M.tris) area += 0.5f * Vec3(M.corners[t[1]].at - M.corners[t[0]].at).cross_product(M.corners[t[2]].at - M.corners[t[0]].at).length();
		const float biggest = std::max(24.0f, std::sqrt(area / (0.43f * 20000)));		// cutting up big triangles for the light may add 20,000 or so, not millions
		size_t drawn = 0;
		for (const auto& [what, tris] : kinds) {
			auto S = std::make_unique<SmoothMesh>();
			std::vector<int> id(M.corners.size(), -1);
			for (int t : tris) {
				std::array<int, 3> q;
				for (int n = 0; n < 3; n++) {
					int& to = id[M.tris[t][n]];
					if (to < 0) { const Model::Corner& g = M.corners[M.tris[t][n]]; to = static_cast<int>(S->corners.size()); S->corners.push_back({ g.at, g.out }); S->uv.push_back(g.uv); }
					q[n] = to;
				}
				S->tris.push_back(q); S->skin.push_back(static_cast<uint16_t>(M.finish[t]));
			}
			S->skins = skins;
			S->finish(biggest);
			S->set_probes();
			drawn += S->tris.size() - S->backs;
			Material m = given;
			if (own) {
				const float rough = what.second / 4.0f, gloss = 1 - rough;
				m.specular = what.first ? 0.3f + 0.7f * gloss : 0.8f * gloss * gloss; m.shininess = static_cast<int>(8 + 200 * gloss * gloss * gloss);
				m.metal = what.first;
				if (what.first && rough < 0.3f) m.reflect = rough > 0 ? 0.35f : 0.8f;		// only polished metal reflects: it costs a ray for every pixel
			}
			m.glass = 0; m.bump = 0;
			if (j.hasKey("through") && j["through"].length() >= 3) for (int q = 0; q < 3; q++) m.through[q] = static_cast<float>(j["through"][q].ToFloat());
			S->trunk = j.hasKey("trunk") && j["trunk"].ToBool();
			const z_size_t a = create_sphere(S->middle(), S->radius(), tint, -1, UV{ 1, 1 });
			g_objects[a].smooth = static_cast<int16_t>(g_smooth.size()); g_objects[a].material = m;
			if (j.hasKey("shades") && !j["shades"].ToBool()) g_objects[a].shades = false;
			g_object_desc.resize(g_objects_cnt); g_object_desc[a] = "model " + file;
			g_smooth.push_back(std::move(S));
		}
		SDL_Log("model %s: %zu triangles (%zu drawn), %zu surfaces, %zu pictures, %.0f x %.0f x %.0f, %.0f ms", file.c_str(), M.tris.size(), drawn, kinds.size(), M.pictures.size(), (hi.x - lo.x) * k, (hi.y - lo.y) * k, (hi.z - lo.z) * k, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
		for (const std::string& l : M.left_out) SDL_Log("model %s: left out %s", file.c_str(), l.c_str());
	}
}

void load_world(void)
{
	z_size_t a = 0;
	g_lights_cnt = 0;
	std::ifstream t(g_world_file);
	if (!t) { SDL_Log("can't open %s", g_world_file.c_str()); if (!g_objects.empty()) return; }
	std::string str((std::istreambuf_iterator<char>(t)),
		std::istreambuf_iterator<char>());
	json::JSON world = json::JSON::Load(str);

	g_masks.clear(); g_mask_light_pos.clear(); g_ground.on = false;
	g_box_idx = g_panda_ball_idx = NONE;
	g_camera_position = { 0, 0, -300 }; g_camera_angle.x = g_camera_angle.y = 0;
	if (world.hasKey("camera")) {
		json::JSON& c = world["camera"];
		g_camera_position.fromJSON(c["s"]);
		g_camera_angle.y = static_cast<float>(c["turn"].ToFloat()); g_camera_angle.x = static_cast<float>(c["tilt"].ToFloat());
	}

	g_places.clear(); g_place = 0;
	if (world.hasKey("places")) for (auto& j : world["places"].ArrayRange()) {
		auto num = [](json::JSON& v) { return static_cast<float>(v.JSONType() == json::JSON::Class::Integral ? v.ToInt() : v.ToFloat()); };
		g_places.push_back({ j["name"].ToString(), { num(j["s"][0]), num(j["s"][1]), num(j["s"][2]) }, num(j["turn"]), num(j["tilt"]) });
	}

	set_bands(g_bands);
	g_objects.clear(); g_fins.clear(); g_tubes.clear(); g_optics.clear(); g_fin_light.clear(); g_smooth.clear();
	g_objects_cnt = 0; g_object_desc.clear();
	g_tanks.clear(); g_simple_tanks = g_simple_tanks_any = false;
	g_lights.clear();
	g_lights_cnt = 0;
	// LIGHTS
	g_lights.clear();
	for (auto& j : world["lights"].ArrayRange())
	{
		Light light;
		
		light.Type = j["type"].ToInt();
		light.Enabled = j["enabled"].ToBool();
		if (light.Type == 3) {	// the sun: set_sun() fills in where it is and its colour
			light.size = SUN_FAR * (j.hasKey("size") ? static_cast<float>(j["size"].ToFloat()) : 0.5f) * 0.5f * 0.0174533f;	// size = degrees across
			g_lights.push_back(light); g_lights_cnt++;
			continue;
		}
		light.s.fromJSON(j["s"]);
		light.colour.fromJSON(j["colour"]);
		if (light.Type == 2) {
			light.direction.fromJSON(j["n"]);
			light.Cone = static_cast<float>(j["cone"].ToFloat());
			light.FuzFactor = static_cast<float>(j["falloff"].ToFloat());
		}

		if (j.hasKey("size")) light.size = static_cast<float>(j["size"].ToFloat());
		if (j.hasKey("reach")) light.reach = static_cast<float>(j["reach"].ToFloat());	// fades to nothing there, so it costs nothing further off
		light.keep = j.hasKey("stays in room") && j["stays in room"].ToBool();
		g_lights.push_back(light);
		g_lights_cnt++;

		// Create a sphere so we can visualise the light source in the scene.
		Vec3 s;
		Colour<float> c;
		float radius = light.size;
		z_size_t tx = -1;
		UV tx_uv;
		s.fromJSON(j["s"]);
		//s.x = s.x - 2;
		c.fromJSON(j["colour"]);
		c = c * 1.1;
		if (light.reach > 0) {		// a light ball: as bright as the screen goes, nearly white, tinted by its colour
			const float top = std::max(c.r, std::max(c.g, c.b));
			if (top > 0) { c.r = 0.4f + 0.6f * c.r / top; c.g = 0.4f + 0.6f * c.g / top; c.b = 0.4f + 0.6f * c.b / top; }
		}
		c.limit_rgba();
		int a = create_sphere(s, radius, c, -1, tx_uv);
		g_objects[a].casts_shadows = false;
		g_objects[a].linked_light = g_lights_cnt;

	}


	// Which lights start on is up to each light's "enabled" in world.json.

	// Done.

	// Materials: an optional table of named finishes that objects refer to.
	std::map<std::string, Material> materials;
	if (world.hasKey("materials"))
		for (auto& m : world["materials"].ObjectRange()) materials[m.first].fromJSON(m.second);

	// "material" is a name from that table or an inline { ... }. Missing or unknown means plain matte.
	auto read_material = [&](json::JSON& j, const char* key) {
		Material m;
		if (!j.hasKey(key)) return m;
		if (j[key].JSONType() == json::JSON::Class::Object) { m.fromJSON(j[key]); return m; }
		auto it = materials.find(j[key].ToString());
		if (it != materials.end()) return it->second;
		SDL_Log("world.json: unknown material \"%s\"", j[key].ToString().c_str());
		return m;
	};

	// Objects

	for (auto& j : world.at("objects").ArrayRange())
	{
		const z_size_t first = g_objects_cnt;
		int t =j["type"].ToInt();
		if (t == 1) {			// Plane
			Vec3 s, da, db;
			Colour<float> c;
			z_size_t tx = j["texture"].ToInt();
			UV tx_uv;
			tx_uv.fromJSON(j["uvm"]);
			s.fromJSON(j["s"]);
			da.fromJSON(j["da"]);
			db.fromJSON(j["db"]);
			c.fromJSON(j["colour"]);
			
			const z_size_t made = create_plane(s, da, db, c, tx, tx_uv);
			{	// a wall from the floor up (not a door, a mirror or glass) gets the trim along its foot
				const float y0 = std::min({ s.y, s.y + da.y, s.y + db.y, s.y + da.y + db.y }), y1 = std::max({ s.y, s.y + da.y, s.y + db.y, s.y + da.y + db.y });
				g_objects[made].trim = std::fabs(g_objects[made].nu.y) < 0.1f && y1 >= 99.5f && y0 <= -50 && j["desc"].ToString().find("door") == std::string::npos;
			}
			if (j.hasKey("uvs")) { UV start; start.fromJSON(j["uvs"]); g_objects.back().SurfaceStartW = start.u; g_objects.back().SurfaceStartH = start.v; }
		}
		else if (t == 2) {		// Sphere
			Vec3 s;
			Colour<float> c;
			float radius = j["r"].ToFloat();
			z_size_t tx = j["texture"].ToInt();
			UV tx_uv;
			tx_uv.fromJSON(j["uvm"]);
			s.fromJSON(j["s"]);
			c.fromJSON(j["colour"]);
			int a = create_sphere(s, radius, c, tx, tx_uv);
			if (j["desc"].ToString() == "panda ball") {
				g_panda_ball_idx = a;

			}
		}
		else if (t == 3) {
			Vec3 s, e;			// Box (of planes)
			Colour<float> c;
			z_size_t tx = j["texture"].ToInt();
			UV tx_uv;
			tx_uv.fromJSON(j["uvm"]);
			s.fromJSON(j["s"]);
			e.fromJSON(j["e"]);
			c.fromJSON(j["colour"]);
			int a = create_box(s, e, c, tx, tx_uv);

			if (j["desc"].ToString() == "vending") {
				g_objects[a].SurfaceTexture = 4;	g_objects[a].SurfaceMultW = 1.0f;	g_objects[a].SurfaceMultH = 1.0f;	// front face.
				g_objects[a].colour.b = 1.0f;		g_objects[a].colour.g = 1.0f;		g_objects[a].colour.r = 1.0f;
			}
			else if (j["desc"].ToString() == "spinbox") {
				g_box_texture = tx;
				g_box_idx = a;
			}

		}

		else if (t == 4) {		// a water tank: s = the corner with the least x, y and z; e = its size; "level" = y of the water
			Vec3 s, e; UV tx_uv;
			s.fromJSON(j["s"]); e.fromJSON(j["e"]); tx_uv.fromJSON(j["uvm"]);
			Tank K = { s.x, s.x + e.x, s.z, s.z + e.z, s.y, static_cast<float>(j["level"].ToFloat()), s.y + e.y };
			if (j.hasKey("light")) { K.lit_by_day = false; K.light.fromJSON(j["light"]); }	// indoors: the water's own glow is this, not the day's
			K.simple = j.hasKey("simple") && j["simple"].ToBool();
			if (K.simple) g_simple_tanks_any = true;
			const int id = static_cast<int>(g_tanks.size()); g_tanks.push_back(K);
			Colour<float> c; c.fromJSON(j["colour"]);
			// One face of a panel: n is the way a ray must be going to see it (see ZRay_Object::nu).
			auto face = [&](Vec3 at, Vec3 da, Vec3 db, Vec3 n, int part, int32_t tx, UV uvm) {
				if (da.cross_product(db).dot(n) < 0) std::swap(da, db);
				const z_size_t a = create_plane(at, da, db, c, tx, uvm);
				g_objects[a].tank = id; g_objects[a].tank_part = static_cast<int8_t>(part);
				if (part != TANK_FLOOR) g_objects[a].casts_shadows = false;	// light goes through
			};
			const float H = K.bottom - K.top; const UV none = { 1, 1 };
			const Vec3 walls[4][3] = { { { K.x0, K.top, K.z0 }, { 0, 0, e.z }, { -1, 0, 0 } }, { { K.x1, K.top, K.z0 }, { 0, 0, e.z }, { 1, 0, 0 } },
				{ { K.x0, K.top, K.z0 }, { e.x, 0, 0 }, { 0, 0, -1 } }, { { K.x0, K.top, K.z1 }, { e.x, 0, 0 }, { 0, 0, 1 } } };
			// "clear": which walls you can see through, x0 x1 z0 z1 (all, unless it says). The others are solid: "inner" is
			// their colour in the water, "outer" outside. Fewer clear walls is a lot less to work out.
			bool clear[4] = { true, true, true, true };
			if (j.hasKey("clear")) { int i = 0; for (auto& v : j["clear"].ArrayRange()) if (i < 4) clear[i++] = v.ToBool(); }
			Colour<float> inner = c, outer = c;
			if (j.hasKey("inner")) inner.fromJSON(j["inner"]);
			if (j.hasKey("outer")) outer.fromJSON(j["outer"]);
			for (int i = 0; i < 4; i++) {		// walls[i][2] points out of the tank
				const auto& w = walls[i];
				if (clear[i]) {
					face(w[0], w[1], { 0, H, 0 }, w[2] * -1, K.simple ? TANK_GHOST : TANK_OUTSIDE, -1, none);
					face(w[0], w[1], { 0, H, 0 }, w[2], K.simple ? TANK_GHOST : TANK_INSIDE, -1, none);
					continue;
				}
				Vec3 da = w[1], db = { 0, H, 0 };
				if (da.cross_product(db).dot(w[2] * -1) < 0) std::swap(da, db);
				create_plane(w[0], da, db, outer, -1, none);		// outside: an ordinary wall
				const Colour<float> keep = c; c = inner;
				face(w[0], w[1], { 0, H, 0 }, w[2], TANK_FLOOR, -1, none);	// inside: lit as the bottom is, through the waves
				c = keep;
			}
			face({ K.x0, K.level, K.z0 }, { e.x, 0, 0 }, { 0, 0, e.z }, { 0, 1, 0 }, TANK_WATER_TOP, -1, none);
			face({ K.x0, K.level, K.z0 }, { e.x, 0, 0 }, { 0, 0, e.z }, { 0, -1, 0 }, TANK_WATER_UNDER, -1, none);
			face({ K.x0, K.bottom - 0.5f, K.z0 }, { e.x, 0, 0 }, { 0, 0, e.z }, { 0, 1, 0 }, TANK_FLOOR, j["texture"].ToInt(), tx_uv);
		}

		else if (t == 5) {		// a fin (see fin.h): "root", the way it goes ("along") and the way its front edge faces ("front"), then its size and bend
			auto num = [&](const char* key, float def) { return !j.hasKey(key) ? def : static_cast<float>(j[key].JSONType() == json::JSON::Class::Integral ? j[key].ToInt() : j[key].ToFloat()); };
			Fin f; Colour<float> c; UV tx_uv;
			f.root.fromJSON(j["root"]); f.along.fromJSON(j["along"]); f.front.fromJSON(j["front"]);
			c.fromJSON(j["colour"]); tx_uv.fromJSON(j["uvm"]);
			f.along = f.along.unitary();
			f.front = (f.front - f.along * f.front.dot(f.along)).unitary();
			f.up = f.along.cross_product(f.front); if (f.up.y > 0) f.up = f.up * -1;		// y points down
			f.along0 = f.along; f.front0 = f.front; f.up0 = f.up;
			f.L = num("length", f.L); f.wide = num("wide", f.wide); f.thick = num("thick", f.thick);
			f.sweep = num("sweep", f.sweep); f.droop = num("droop", f.droop); f.knobs = num("knobs", 0);
			f.neck = num("neck", f.neck); f.taper = num("taper", f.taper);
			f.set_up();
			const z_size_t a = create_sphere(f.middle(), f.radius(), c, j["texture"].ToInt(), tx_uv);
			g_objects[a].fin = static_cast<int16_t>(g_fins.size());
			g_objects[a].shades = false;		// the ball isn't there, and a moving fin's shadow would cost
			g_fins.push_back(f);
			FinLight G; G.along = std::max(static_cast<int>(f.L / 3.5f), 4); G.at = std::make_unique<FinLight::Point[]>(static_cast<size_t>(G.along) * FinLight::ROUND);
			g_fin_light.push_back(std::move(G));
		}

		else if (t == 8) {		// a prism or a lens (see optic.h). "shape": "prism" has "side" and "height"; "lens" has "r" and "curves", the radius of each side. "s" is the middle, "turn" the way it faces
			auto num = [&](const char* key, float def) { if (!j.hasKey(key)) return def; json::JSON& v = j[key]; return static_cast<float>(v.JSONType() == json::JSON::Class::Integral ? v.ToInt() : v.ToFloat()); };
			Vec3 s; s.fromJSON(j["s"]); Colour<float> c; c.fromJSON(j["colour"]);
			Optic S;
			if (j["shape"].ToString() == "lens") { const float R = num("curve", 60); S.lens(s, num("r", 16), R, num("back_curve", R), num("turn", 0)); }
			else S.prism(s, num("side", 30), num("height", 40), num("turn", 0));
			UV tx_uv = { 1, 1 };
			const z_size_t a = create_sphere(s, S.around, c, -1, tx_uv);
			g_objects[a].optic = static_cast<int16_t>(g_optics.size()); g_objects[a].shades = false;
			g_optics.push_back(S);
		}

		else if (t == 7) {		// a cylinder (see tube.h): from "a" to "b", "r" thick from its middle. "round": true gives it round ends
			auto num = [](json::JSON& v) { return static_cast<float>(v.JSONType() == json::JSON::Class::Integral ? v.ToInt() : v.ToFloat()); };
			auto spot = [&](const char* key) { return Vec3{ num(j[key][0]), num(j[key][1]), num(j[key][2]) }; };
			Tube T; Colour<float> c; UV tx_uv = { 1, 1 };
			T.a = spot("a"); T.b = spot("b"); T.r = std::max(num(j["r"]), 0.05f); T.round = j.hasKey("round") && j["round"].ToBool();
			c.fromJSON(j["colour"]); if (j.hasKey("uvm")) tx_uv.fromJSON(j["uvm"]);
			T.set_up();
			const z_size_t a = create_sphere(T.middle(), T.radius(), c, j.hasKey("texture") ? static_cast<int32_t>(j["texture"].ToInt()) : -1, tx_uv);
			g_objects[a].tube = static_cast<int16_t>(g_tubes.size());
			g_objects[a].dA_len = T.all; g_objects[a].dB_len = 6.2831853f * T.r;		// for its shadows and its picture, which go by u and v
			g_tubes.push_back(std::move(T));
		}

		else if (t == 6) {		// a mesh: "points", and "parts", each with its own finish and its "faces", which are 3 or 4 numbers of points
			std::vector<Vec3> points;
			for (auto& q : j["points"].ArrayRange()) { float v[3]; for (int k = 0; k < 3; k++) v[k] = static_cast<float>(q[k].JSONType() == json::JSON::Class::Integral ? q[k].ToInt() : q[k].ToFloat()); points.push_back({ v[0], v[1], v[2] }); }
			for (auto& part : j["parts"].ArrayRange()) {
				const z_size_t start = g_objects_cnt;
				Colour<float> c; c.fromJSON(part["colour"]);
				UV tx_uv = { 1, 1 }; if (part.hasKey("uvm")) tx_uv.fromJSON(part["uvm"]);
				// "smooth": how sharply two faces must meet, in degrees, for the edge between them to stay an edge
				const float crease = !part.hasKey("smooth") ? 0 : static_cast<float>(part["smooth"].JSONType() == json::JSON::Class::Integral ? part["smooth"].ToInt() : part["smooth"].ToFloat());
				std::vector<std::vector<int>> curved;
				for (auto& f : part["faces"].ArrayRange()) {
					size_t at[4]; const int n = static_cast<int>(f.length()); bool ok = n == 3 || n == 4;
					for (int k = 0; k < n && ok; k++) { at[k] = static_cast<size_t>(f[k].ToInt()); ok = at[k] < points.size(); }
					if (!ok) { SDL_Log("world.json: a face of mesh \"%s\" is wrong, so it's left out", j["desc"].ToString().c_str()); continue; }
					if (crease > 0) { curved.emplace_back(at, at + n); continue; }
					add_face(points[at[0]], points[at[1]], points[at[2]], points[at[n - 1]], c, part.hasKey("texture") ? static_cast<int32_t>(part["texture"].ToInt()) : -1, tx_uv);
				}
				Material m = read_material(part, "material");
				if (!curved.empty()) {
					auto M = std::make_unique<SmoothMesh>();
					M->build(points, curved, crease, part.hasKey("biggest") ? static_cast<float>(part["biggest"].ToFloat()) : 24.0f);
					if (!M->tris.empty()) {
						const z_size_t a = create_sphere(M->middle(), M->radius(), c, -1, tx_uv);
						g_objects[a].smooth = static_cast<int16_t>(g_smooth.size());
						m.glass = 0; m.bump = 0;
						g_smooth.push_back(std::move(M));
					}
				}
				for (z_size_t k = start; k < g_objects_cnt; k++) { g_objects[k].material = m; if (m.glass > 0) g_objects[k].casts_shadows = false; }
			}
		}

		if (j.hasKey("shades") && !j["shades"].ToBool()) for (z_size_t k = first; k < g_objects_cnt; k++) g_objects[k].shades = false;	// too small for its shadow to matter

		// A box is six planes sharing one material; its front face can have its own.
		if (t != 6) for (z_size_t k = first; k < g_objects_cnt; k++) g_objects[k].material = read_material(j, "material");
		if (t == 7) { Material& m = g_objects[first].material; if (m.glass > 0) SDL_Log("world.json: cylinders can't be glass: \"%s\" is solid", j["desc"].ToString().c_str()); m.glass = m.geodesic = 0; }
		if (t == 8) { ZRay_Object& o = g_objects[first]; o.casts_shadows = false; if (o.material.glass <= 1) o.material.glass = 1.5f; }		// clear glass: the light goes through
		if (g_object_desc.size() < g_objects_cnt) g_object_desc.resize(g_objects_cnt);
		for (z_size_t k = first; k < g_objects_cnt; k++) g_object_desc[k] = j.hasKey("desc") ? j["desc"].ToString() : std::string();
		for (z_size_t k = first; k < g_objects_cnt; k++) { const Material& m = g_objects[k].material; if (m.reflect >= 0.5f || m.glass > 0 || m.emit > 0) g_objects[k].trim = false; }
		if (t == 3) for (z_size_t k = first; k < g_objects_cnt; k++) if (g_objects[k].material.glass > 0) g_objects[k].casts_shadows = false;	// clear glass: the light goes through
		for (z_size_t k = first; k < g_objects_cnt; k++) if (g_objects[k].material.screen == 2) { g_objects[k].casts_shadows = false; g_objects[k].trim = false; }	// space: nothing to light, nothing it shades
		if (t == 3 && j.hasKey("front_material")) g_objects[first].material = read_material(j, "front_material");
	}
	add_models(world, read_material);
	// A tank sunk into flat ground: cut a hole in the ground for it, and line the pit with the ground's own picture.
	for (size_t i = 0; i < g_tanks.size(); i++) {
		const Tank& K = g_tanks[i];
		const z_size_t count = g_objects_cnt;
		for (z_size_t k = 0; k < count; k++) {
			const ZRay_Object q = g_objects[k];
			if (q.pType != 1 || q.tank >= 0 || q.dA.y != 0 || q.dB.y != 0 || q.s.y <= K.top || q.s.y >= K.bottom) continue;
			// Where the tank's corners are on it, as shares of dA and dB (they're at right angles).
			auto at = [&](float x, float z) { const Vec3 d = Vec3{ x, q.s.y, z } - q.s; return std::pair<float, float>{ d.dot(q.dA) / q.dA.dot(q.dA), d.dot(q.dB) / q.dB.dot(q.dB) }; };
			const auto a = at(K.x0, K.z0), b = at(K.x1, K.z1);
			const float u0 = std::min(a.first, b.first), u1 = std::max(a.first, b.first), v0 = std::min(a.second, b.second), v1 = std::max(a.second, b.second);
			if (u0 <= 0 || u1 >= 1 || v0 <= 0 || v1 >= 1) continue;		// only one the tank is wholly inside
			// The ground goes round the hole in four pieces, each showing its part of the same picture.
			auto piece = [&](float pu0, float pu1, float pv0, float pv1, bool first) {
				ZRay_Object m = q;
				set_plane(m, q.s + q.dA * pu0 + q.dB * pv0, q.dA * (pu1 - pu0), q.dB * (pv1 - pv0));
				m.SurfaceStartW = q.SurfaceStartW + q.SurfaceMultW * pu0; m.SurfaceMultW = q.SurfaceMultW * (pu1 - pu0);
				m.SurfaceStartH = q.SurfaceStartH + q.SurfaceMultH * pv0; m.SurfaceMultH = q.SurfaceMultH * (pv1 - pv0);
				if (first) { m.idx = k; g_objects[k] = m; }
				else { m.idx = g_objects_cnt; g_objects.push_back(m); g_objects_cnt++; }
			};
			piece(0, 1, 0, v0, true); piece(0, 1, v1, 1, false); piece(0, u0, v0, v1, false); piece(u1, 1, v0, v1, false);
			// The pit's sides, just outside the glass, facing in.
			const float y = q.s.y, d = K.bottom - y, g = 0.5f;
			const UV side = { std::fabs(q.SurfaceMultW) * (K.x1 - K.x0) / q.dA_len, std::fabs(q.SurfaceMultH) * d / q.dB_len };
			const UV end = { std::fabs(q.SurfaceMultW) * (K.z1 - K.z0) / q.dA_len, side.v };
			auto wall = [&](Vec3 s, Vec3 along, Vec3 in, UV uvm) {
				Vec3 dn = { 0, d, 0 };
				if (along.cross_product(dn).dot(in) < 0) std::swap(along, dn);
				const z_size_t w = create_plane(s, along, dn, q.colour, q.SurfaceTexture, uvm);
				g_objects[w].material = q.material;
			};
			wall({ K.x0 - g, y, K.z0 - g }, { K.x1 - K.x0 + 2 * g, 0, 0 }, { 0, 0, 1 }, side);
			wall({ K.x0 - g, y, K.z1 + g }, { K.x1 - K.x0 + 2 * g, 0, 0 }, { 0, 0, -1 }, side);
			wall({ K.x0 - g, y, K.z0 - g }, { 0, 0, K.z1 - K.z0 + 2 * g }, { 1, 0, 0 }, end);
			wall({ K.x1 + g, y, K.z0 - g }, { 0, 0, K.z1 - K.z0 + 2 * g }, { -1, 0, 0 }, end);
		}
	}
	// Anything standing in a tank's water is lit as its bottom is: through the waves (see tank_sun).
	for (z_size_t k = 0; k < g_objects_cnt; k++) {
		ZRay_Object& q = g_objects[k];
		if (q.pType != 1 || q.tank >= 0) continue;
		const Vec3 c[4] = { q.s, q.s + q.dA, q.s + q.dB, q.s + q.dA + q.dB };
		float lo[3] = { 1e30f, 1e30f, 1e30f }, hi[3] = { -1e30f, -1e30f, -1e30f };
		for (const Vec3& v : c) { const float a[3] = { v.x, v.y, v.z }; for (int i = 0; i < 3; i++) { lo[i] = std::min(lo[i], a[i]); hi[i] = std::max(hi[i], a[i]); } }
		for (size_t i = 0; i < g_tanks.size(); i++) {
			const Tank& K = g_tanks[i];
			if (lo[0] < K.x1 + 1 && hi[0] > K.x0 - 1 && lo[2] < K.z1 + 1 && hi[2] > K.z0 - 1 && hi[1] > K.level && lo[1] < K.bottom) { q.tank = static_cast<int32_t>(i); q.tank_part = TANK_FLOOR; break; }
		}
	}
	



	// Textures

	g_textures_cnt = 0;
	for (auto& s : g_textures) if (!s) s = std::make_shared<Texture>();		// a slot no world fills is an empty texture, as before
	for (auto& j : world.at("textures").ArrayRange())
	{
		if (g_textures_cnt >= std::size(g_textures)) { SDL_Log("world.json: more than %zu textures", std::size(g_textures)); break; }
		const auto known = g_texture_cache.find(j.ToString());
		std::shared_ptr<Texture>& slot = g_textures[g_textures_cnt++];		// every name gets a slot, as objects refer to them by number
		if (known != g_texture_cache.end()) { slot = known->second; continue; }
		slot = std::make_shared<Texture>();
		if (!made_texture(*slot, j.ToString()) && !load_texture(*slot, j.ToString())) {
			SDL_Log("No picture %s%s, so a plain pattern stands in for it.", ASSETS_PATH, j.ToString().c_str());
			stand_in_texture(*slot, j.ToString());
		}
	}

	load_glow(world);		// before the hill, which works out which lamps can shine out of the tunnel

	g_ambient_above = g_ambient_below = { 0,0,0,0 };
	if (world.hasKey("ambient")) { g_ambient_above.fromJSON(world["ambient"]["above"]); g_ambient_below.fromJSON(world["ambient"]["below"]); }
	g_fog_density = g_haze_density = 0;
	if (world.hasKey("fog")) {
		json::JSON& f = world["fog"];
		g_fog_density = g_haze_density = static_cast<float>(f["density"].ToFloat());
		if (f.hasKey("light")) g_fog_light = static_cast<float>(f["light"].ToFloat());
		if (f.hasKey("reach")) g_fog_reach = std::max(static_cast<float>(f["reach"].ToFloat()), 1.0f);
		if (f.hasKey("colour")) g_fog_colour.fromJSON(f["colour"]);
	}
	g_glare = 0; g_beams = Beams();
	g_sky_on = world.hasKey("sky");
	if (g_sky_on) {
		json::JSON& k = world["sky"];
		g_sky_time = static_cast<float>(k["time"].ToFloat());
		if (k.hasKey("mist")) g_sky_mist = static_cast<float>(k["mist"].ToFloat());
		if (k.hasKey("ground")) g_sky_ground.fromJSON(k["ground"]);
		if (k.hasKey("glare")) g_glare = std::min(std::max(static_cast<float>(k["glare"].ToFloat()), 0.0f), 0.8f);
		if (k.hasKey("haze")) g_haze_density = static_cast<float>(k["haze"].ToFloat());
		g_daylight = k.hasKey("daylight") ? static_cast<float>(k["daylight"].ToFloat()) : 1.0f;
	}
	g_ground.rooms_in.clear();
	if (world.hasKey("rooms")) for (auto& j : world["rooms"].ArrayRange()) {		// inside, wherever the hill is
		std::array<float, 6> b;
		for (int k = 0; k < 6; k++) b[k] = static_cast<float>(j["box"][k].JSONType() == json::JSON::Class::Integral ? j["box"][k].ToInt() : j["box"][k].ToFloat());
		g_ground.rooms_in.push_back(b);
	}
	if (world.hasKey("hill")) load_hill(world["hill"], read_material(world["hill"], "material"));
	if (g_sky_on) set_sun();
	load_physics(world);
	load_flappers(world);
	load_krill(world);
	load_interactive(world);
	load_lifts(world);
	for (auto& m : g_smooth) for (size_t l = 0; l < g_lights.size(); l++) { m->seen.push_back(std::make_unique<std::atomic<uint8_t>[]>(m->corners.size())); m->forget(l); }
	bake_ao();
	scatter_tick(true);
	g_bounce = 0; g_bounce_rooms = 0;
	// Rooms (see g_rooms): which room each thing and lamp is in. Lamps in no room count as elsewhere only if
	// they're outside every room's box, which they are.
	g_rooms.clear(); g_rooms_seen = ~0u;
	if (world.hasKey("rooms")) {
		for (auto& j : world["rooms"].ArrayRange()) {
			Room R; R.name = j["name"].ToString();
			auto f = [&](int k) { auto& v = j["box"][k]; return v.JSONType() == json::JSON::Class::Integral ? static_cast<float>(v.ToInt()) : static_cast<float>(v.ToFloat()); };
			R.lo = { f(0), f(1), f(2) }; R.hi = { f(3), f(4), f(5) };
			if (j.hasKey("seen from elsewhere")) { R.from_elsewhere = j["seen from elsewhere"].ToBool(); R.hidden = !R.from_elsewhere; }
			if (j.hasKey("fog")) { auto& v = j["fog"]; R.fog = v.JSONType() == json::JSON::Class::Integral ? static_cast<float>(v.ToInt()) : static_cast<float>(v.ToFloat()); }
			g_rooms.push_back(R);
			if (j.hasKey("trim") && !j["trim"].ToBool())		// no glowing strip along this room's walls
				for (auto& o : g_objects) if (o.trim) {
					const Vec3 m = o.s + o.dA * 0.5f + o.dB * 0.5f;
					if (m.x > R.lo.x && m.x < R.hi.x && m.y > R.lo.y && m.y < R.hi.y && m.z > R.lo.z && m.z < R.hi.z) o.trim = false;
				}
		}
		size_t i = 0;
		for (auto& j : world["rooms"].ArrayRange()) {
			for (auto& s : j["sees"].ArrayRange()) {
				const std::string n = s.ToString();
				if (n == "elsewhere") g_rooms[i].sees |= ROOM_ELSEWHERE;
				for (size_t k = 0; k < g_rooms.size(); k++) if (g_rooms[k].name == n) {
					g_rooms[i].sees |= 1u << k;
					if (!(j.hasKey("one way") && j["one way"].ToBool())) g_rooms[k].sees |= 1u << i;
				}
			}
			i++;
		}
		for (auto& o : g_objects) {
			if (o.pType == 3) continue;
			Vec3 lo, hi;
			if (o.smooth >= 0) { lo = g_smooth[o.smooth]->lo; hi = g_smooth[o.smooth]->hi; }
			else if (o.tube >= 0) g_tubes[o.tube].box(lo, hi);
			else if (o.pType == 2) { const float r = std::sqrt(o.radius_squared); lo = o.s - Vec3{ r, r, r }; hi = o.s + Vec3{ r, r, r }; }
			else {
				lo = hi = o.s;
				for (Vec3 q : { o.s + o.dA, o.s + o.dB, o.s + o.dA + o.dB }) {
					lo = { std::min(lo.x, q.x), std::min(lo.y, q.y), std::min(lo.z, q.z) };
					hi = { std::max(hi.x, q.x), std::max(hi.y, q.y), std::max(hi.z, q.z) };
				}
			}
			// the first room whose box holds it whole (rooms may overlap a little where a doorway joins them)
			for (size_t r = 0; r < g_rooms.size(); r++) {
				const Room& R = g_rooms[r];
				if (lo.x >= R.lo.x && lo.y >= R.lo.y && lo.z >= R.lo.z && hi.x <= R.hi.x && hi.y <= R.hi.y && hi.z <= R.hi.z) { o.room = static_cast<int8_t>(r); break; }
			}
		}
		for (size_t r = 0; r < g_rooms.size(); r++) {
			for (Door& D : g_doors) for (int k = 0; k < 2; k++) if (D.between[k] == g_rooms[r].name) D.rooms[k] = static_cast<int>(r);
			if (g_ship.room_name == g_rooms[r].name) g_ship.room = static_cast<int>(r);
			for (Lift& L : g_lifts) if (L.room_name == g_rooms[r].name) L.room = static_cast<int>(r);
			for (const std::string& a : g_ship.aboard_names) if (a == g_rooms[r].name) g_ship.aboard |= 1u << r;
			if (g_ship.song_name == g_rooms[r].name) g_ship.song = static_cast<int>(r);
		}
		light_buttons();		// now that each cabin's room is known
		for (Tank& K : g_tanks) K.room = room_at(Vec3{ (K.x0 + K.x1) / 2, (K.top + K.bottom) / 2, (K.z0 + K.z1) / 2 });
		for (size_t l = 1; l < g_lights.size(); l++) if (g_lights[l].Type != 3) { const int r = room_at(g_lights[l].s); g_lights[l].room = static_cast<int8_t>(r < 0 ? ROOM_LAMP_ELSEWHERE : r); g_lights[l].kept_in = g_lights[l].keep && r >= 0 ? static_cast<int8_t>(r) : -1; }	// 0 follows the camera
		int n = 0;
		for (auto& o : g_objects) n += o.room >= 0;
		printf("rooms: %zu, %d things in them\n", g_rooms.size(), n);
	}

	if (g_geodesic.tris.empty()) g_geodesic.build();

	// The planetarium's dome (see dome.h): its sky is worked out once, here.
	video_close(); g_dome_video = DomeVideo(); g_video_now = nullptr;
	g_dome.on = false; g_dome.sky.clear(); g_dome_seen = false;
	g_dome_face = ZRay_Object(); g_dome_face.indoors = true; g_dome_face.pType = 2;
	if (world.hasKey("dome")) {
		json::JSON& j = world["dome"];
		auto num = [](json::JSON& v) { return v.JSONType() == json::JSON::Class::Integral ? static_cast<float>(v.ToInt()) : static_cast<float>(v.ToFloat()); };
		g_dome.c = { num(j["centre"][0]), num(j["centre"][1]), num(j["centre"][2]) };
		g_dome.R = num(j["r"]);
		for (int k = 0; k < 4; k++) g_dome.hole[k] = num(j["hole"][k]);
		g_dome.bright = j.hasKey("bright") ? num(j["bright"]) : 1.0f;
		g_dome.room = -1;
		if (j.hasKey("room")) for (size_t i = 0; i < g_rooms.size(); i++) if (g_rooms[i].name == j["room"].ToString()) g_dome.room = static_cast<int>(i);
		const auto t0 = std::chrono::steady_clock::now();
		g_dome.bake();
		g_dome.on = true;
		printf("dome: night sky made in %.0f ms\n", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
		if (j.hasKey("video")) {
			json::JSON& v = j["video"];
			if (v["file"].JSONType() == json::JSON::Class::Array) {		// a list: the first that's there
				for (int i = 0; i < static_cast<int>(v["file"].length()); i++) {
					std::error_code ec;
					g_dome_video.file = v["file"][i].ToString();
					if (std::filesystem::exists(g_dome_video.file, ec)) break;
				}
			}
			else g_dome_video.file = v["file"].ToString();
			if (v.hasKey("across")) g_dome_video.across = num(v["across"]);
			if (v.hasKey("up")) g_dome_video.up = num(v["up"]);
			if (v.hasKey("bright")) g_dome_video.bright = num(v["bright"]);
			if (v.hasKey("volume")) g_dome_video.volume = num(v["volume"]);
			auto room_named = [](const std::string& n) { for (size_t i = 0; i < g_rooms.size(); i++) if (g_rooms[i].name == n) return static_cast<int>(i); return -1; };
			if (v.hasKey("loud")) for (int i = 0; i < static_cast<int>(v["loud"].length()); i++) g_dome_video.loud.push_back(room_named(v["loud"][i].ToString()));
			else g_dome_video.loud.push_back(g_dome.room);
			if (v.hasKey("heard")) {		// { "at": [ x, z ], "near": full within, "far": silent from }
				json::JSON& q = v["heard"];
				for (int k = 0; k < 2; k++) g_dome_video.at[k] = num(q["at"][k]);
				g_dome_video.near_ = num(q["near"]); g_dome_video.far_ = num(q["far"]);
				if (q.hasKey("rooms")) for (auto& r : q["rooms"].ArrayRange()) { const int k = room_named(r.ToString()); if (k >= 0) g_dome_video.heard.push_back(k); }
			}
			g_dome_video.on = video_open(g_dome_video.file.c_str(), g_video_sound, v.hasKey("start") ? num(v["start"]) : 0);
			if (g_dome_video.on) video_set_volume(-1);		// until you're near
		}
	}

	g_trim = Trim();
	if (world.hasKey("trim")) {
		json::JSON& j = world["trim"];
		g_trim.on = true;
		g_trim.colour.fromJSON(j["colour"]);
		if (j.hasKey("high")) g_trim.high = static_cast<float>(j["high"].JSONType() == json::JSON::Class::Integral ? j["high"].ToInt() : j["high"].ToFloat());
	}

	g_bloom = world.hasKey("bloom") && world["bloom"].hasKey("strength") ? std::max(static_cast<float>(world["bloom"]["strength"].ToFloat() + world["bloom"]["strength"].ToInt()), 0.0f) : 0;		// 1 is as good as 1.0
	if (world.hasKey("focus")) {
		auto num = [&](const char* key, float& to) { if (world["focus"].hasKey(key)) to = std::max(static_cast<float>(world["focus"][key].ToFloat() + world["focus"][key].ToInt()), 0.0f); };
		num("most", g_focus_most);
		if (world["focus"].hasKey("apertures")) { g_focus_steps.clear(); for (auto& a : world["focus"]["apertures"].ArrayRange()) if (const float f = static_cast<float>(a.ToFloat() + a.ToInt()); f > 0) g_focus_steps.push_back(f); }
	}
	g_soft_bloom = false; for (const auto& o : g_objects) g_soft_bloom |= o.material.bloom != 1;
	if (g_soft_bloom) { g_soft.assign(static_cast<size_t>(TILES_X) * TILES_Y * TILE_SIZE * TILE_SIZE, 1.0f); g_soft_tile.assign(static_cast<size_t>(TILES_X) * TILES_Y, 0); }
	if (world.hasKey("bounce")) {
		g_bounce = static_cast<float>(world["bounce"]["strength"].ToFloat());
		g_bounce_ambient = static_cast<float>(world["bounce"]["ambient"].ToFloat());
		if (world["bounce"].hasKey("rooms")) for (auto& n : world["bounce"]["rooms"].ArrayRange())		// worked out again when a block has moved in them
			for (size_t r = 0; r < g_rooms.size(); r++) if (g_rooms[r].name == n.ToString()) g_bounce_rooms |= 1u << r;
	}
	bake_bounce();

	// The neon tubes' shadows on the wall behind, one lamp per thread.
	for (auto& wall : g_objects) if (wall.sign >= 0) {
		NeonSign& S = g_signs[wall.sign];
		S.shade.assign(g_lights.size(), {});
		std::vector<std::thread> pool;
		for (size_t l = 0; l < g_lights.size(); l++) if (const Light& L = g_lights[l]; L.Type != 3 && L.reach == 0) pool.emplace_back([&S, &wall, &L, l]() {
			const Vec3 d = L.s - wall.s;
			S.cast_shadow(l, { d.dot(wall.dAu), d.dot(wall.dBu), -d.dot(wall.nu) }, L.size, wall.dA_len, wall.dB_len);
		});
		for (auto& th : pool) th.join();
	}

	// Bumpy materials whose texture came without a normal map get one worked out from the colours.
	for (auto& o : g_objects)
		if (o.material.bump != 0 && o.SurfaceTexture >= 0 && o.SurfaceTexture < static_cast<int32_t>(g_textures_cnt))
		{
			derive_normals(*g_textures[o.SurfaceTexture], o.material.joints);
			build_normal_mips(*g_textures[o.SurfaceTexture]);
		}
	for (auto& o : g_objects) if ((o.material.blend || o.pType == 1) && o.SurfaceTexture >= 0 && o.SurfaceTexture < static_cast<int32_t>(g_textures_cnt)) build_colour_mips(*g_textures[o.SurfaceTexture]);
	for (z_size_t k = 0; k < g_textures_cnt; k++) g_texture_cache[g_textures[k]->filename] = g_textures[k];
	

}
// For the cliff's test: is this spot in front of the rock? gap: how far in front.
bool cliff_check(const Vec3& p, float& gap) { gap = g_ground.cliff.z_at(p.x, p.y) - p.z; return gap > 0; }
// And how near it is, seen from above, to the carved front or a broken rock tall enough to stop you. 99 = nowhere near.
float carved_gap(const Vec3& p)
{
	const Carved& C = g_ground.carved; float best = 99 * 99;
	C.near_spot(p.x, p.z, 22, p.y - 10, p.y + 80, [&](const std::array<int, 3>& t) { const Vec3 c[3] = { C.corners[t[0]].at, C.corners[t[1]].at, C.corners[t[2]].at }; float x = p.x, z = p.z; if (nearest_of_face(c, 3, p.y - 10, p.y + 80, x, z)) best = std::min(best, (x - p.x) * (x - p.x) + (z - p.z) * (z - p.z)); });
	return std::sqrt(best);
}
