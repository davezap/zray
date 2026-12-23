#pragma once
// ---- Depth of field -------------------------------------------------------------------------------------------------
// A lens is only sharp at one distance. A point nearer or further spreads into a disc, the bigger the further out of focus
// it is. Here the picture is drawn sharp, and each pixel is then spread by as much as its distance calls for. There's no chance in it and
// nothing's kept from one frame to the next, so it doesn't flicker. Only the distance in focus takes a moment to change: it slides to what's
// in the middle of the view.
//
// This is part of the after-stage (see "The after-stage" in engine.cpp), before bloom.
//  1. As each tile is drawn, how wide each pixel spreads is noted (focus_note). A half-size copy is made in two layers (focus_take):
//     what's in focus or further, and what's nearer.
//  2. Each tile then adds up the discs that reach it (focus_tile), from its own half-size pixels and its neighbours'. All possible
//     places are looked at, not a few, so discs come out round and even.
//     - Further: a pixel only takes from what's at least as far out of focus as the step between them, so nothing sharp leaks into what's behind it.
//     - Nearer: it spreads over whatever's behind it, and its own edge goes thin. What shows there is filled in from round about.
//  3. Where hardly anything's spread, the full-size picture is used, and in between the two are blended.
// A tile with nothing out of focus in it or beside it is left alone.

std::vector<float> g_focus_steps = { 0.2f, 0.4f };		// world.json "focus": how wide the lens is (half of it, in the world's units) at each press of F12;
float g_focus_aperture = 0.2f, g_focus_most = 12;		// how wide it is now; and the widest a point can spread, in pixels from its middle
bool g_option_focus = false, gro_focus = false;			// F12; and is it on for this frame?
static size_t fo_step = 0;		// which of the steps comes next. Off, each of them in turn, and off again
static void focus_next()
{
	g_option_focus = fo_step < g_focus_steps.size();
	if (g_option_focus) g_focus_aperture = g_focus_steps[fo_step++]; else fo_step = 0;
}
const int FOCUS_N = TILE_SIZE / 2, FOCUS_REACH = 8, FOCUS_ROW = 24;		// half-size pixels: in a tile, the furthest a disc reaches, and what's kept for a row
const float FOCUS_SHARP = 0.5f, FOCUS_SOFT = 2.0f;		// spread less than this many pixels, it's the sharp picture; more than this, it's all the blurred one
struct alignas(32) FocusLayer { float v[5][FOCUS_N][FOCUS_ROW]; };		// red, green, blue, how much of the pixel is in this layer (they're times this), and how wide it spreads
struct FocusTile { float far_ = 0, near_ = 0; };		// the most anything in the tile spreads
static std::vector<FocusLayer> fo_far, fo_near; static std::vector<FocusTile> fo_tile; static std::vector<uint16_t> fo_wide;		// fo_wide: per pixel, tile by tile: + further, - nearer
float fo_at = 0; static float fo_seen = -1, fo_scale = 0;		// in focus: 1 / distance; has a frame been looked at yet (-1 = no); and how much spread there is
struct FocusStep { int x, y; float d; };
static std::vector<FocusStep> fo_steps; static float fo_share[FOCUS_REACH * 16 + 1];		// all the places a disc can reach, nearest first; and 1 / how many pixels a disc covers

// What to focus on: the distances in a small patch round the middle of the view, the middle ones counting for more. Put in order, it's the one
// halfway, so it's always the distance of something that's there, and a leaf or the edge of a pillar passing by doesn't make it jump. Only this frame's distances count, so the same view always ends the same.
const int FOCUS_SEES = 9; int g_focus_patch = 6;		// so many each way, so many pixels apart
static float fo_patch[FOCUS_SEES][FOCUS_SEES];		// 1 / distance
static float focus_middle()
{
	struct One { float at, weight; }; One all[FOCUS_SEES * FOCUS_SEES]; int n = 0; float sum = 0, before = 0;
	for (int y = 0; y < FOCUS_SEES; y++) for (int x = 0; x < FOCUS_SEES; x++) { const float u = x - FOCUS_SEES / 2.0f + 0.5f, v = y - FOCUS_SEES / 2.0f + 0.5f, w = std::exp(-(u * u + v * v) / 6); all[n++] = { fo_patch[y][x], w }; sum += w; }
	std::sort(all, all + n, [](const One& a, const One& b) { return a.at != b.at ? a.at < b.at : a.weight < b.weight; });
	for (const One& o : all) if ((before += o.weight) > 0.5001f * sum) return o.at;		// (furthest first, so an even split goes to the nearer)
	return all[n - 1].at;
}
static void focus_plan()
{
	if (fo_tile.empty()) {
		const size_t tiles = static_cast<size_t>(TILES_X) * TILES_Y; fo_far.resize(tiles); fo_near.resize(tiles); fo_tile.resize(tiles); fo_wide.resize(tiles * TILE_SIZE * TILE_SIZE);
		for (int y = -FOCUS_REACH; y <= FOCUS_REACH; y++) for (int x = -FOCUS_REACH; x <= FOCUS_REACH; x++) if (const float d = std::sqrt(static_cast<float>(x * x + y * y)); d < FOCUS_REACH + 0.5f) fo_steps.push_back({ x, y, d });
		std::stable_sort(fo_steps.begin(), fo_steps.end(), [](const FocusStep& a, const FocusStep& b) { return a.d < b.d; });
		for (int k = 0; k <= FOCUS_REACH * 16; k++) { float n = 0; for (auto& s : fo_steps) n += std::min(std::max(k / 16.0f - s.d + 0.5f, 0.0f), 1.0f); fo_share[k] = 1 / std::max(n, 0.5f); }
	}
	static Uint64 last = 0; static Vec3 was; static int jump = 2; const Uint64 now = SDL_GetTicks();
	const Vec3 went = g_camera_position - was; was = g_camera_position;
	if (went.dot(went) > 100 * 100 || now - last > 500) jump = 2;		// somewhere else, or it was off: no sliding
	const float dt = std::min((now - last) * 0.001f, 0.1f); last = now;
	fo_scale = fo_seen < 0 ? 0 : g_focus_aperture * std::fabs(static_cast<float>(gro_eye));
	const float to = fo_seen < 0 ? 0 : focus_middle();
	if (jump > 0) { fo_at = to; if (fo_seen >= 0) jump--; }
	else { fo_at += (to - fo_at) * (1 - std::exp(-dt / 0.07f)); if (std::fabs(to - fo_at) * fo_scale < 0.02f) fo_at = to; }
}

#ifdef ZRAY_X86
ZRAY_FN static inline __m256 focus_ramp(__m256 c)		// 0 = sharp, 1 = all blurred
{
	const __m256 x = _mm256_min_ps(_mm256_max_ps(_mm256_mul_ps(_mm256_sub_ps(c, _mm256_set1_ps(FOCUS_SHARP)), _mm256_set1_ps(1 / (FOCUS_SOFT - FOCUS_SHARP))), _mm256_setzero_ps()), _mm256_set1_ps(1));
	return _mm256_mul_ps(_mm256_mul_ps(x, x), _mm256_sub_ps(_mm256_set1_ps(3), _mm256_add_ps(x, x)));
}
ZRAY_FN static inline float focus_top(__m256 v) { alignas(32) float f[8]; _mm256_store_ps(f, v); return *std::max_element(f, f + 8); }

// How wide each pixel of a tile spreads: a lens's opening x how big things look x the difference in 1 / distance. A lens is in focus on a flat plane, so
// the distance is straight ahead, not along the ray: the whole of a wall you're facing is sharp.
static inline float focus_slant(int x, int y) { const float f = static_cast<float>(gro_eye), u = x + 0.5f - SCREEN_WIDTH / 2, v = y + 0.5f - SCREEN_HEIGHT / 2; return std::fabs(f) / std::sqrt(f * f + u * u + v * v); }
ZRAY_HALF static void focus_note(int t, const AfterTile& T)
{
	if (t == TILES_Y / 2 * TILES_X + TILES_X / 2) fo_seen = 1;		// (nobody reads these until the frame's done)
	const int left = t % TILES_X * TILE_SIZE, top = t / TILES_X * TILE_SIZE;
	if (std::abs(left + TILE_SIZE / 2 - SCREEN_WIDTH / 2) <= 2 * TILE_SIZE && std::abs(top + TILE_SIZE / 2 - SCREEN_HEIGHT / 2) <= 2 * TILE_SIZE)
		for (int y = 0; y < FOCUS_SEES; y++) for (int x = 0; x < FOCUS_SEES; x++) {
			const int X = SCREEN_WIDTH / 2 + (x - FOCUS_SEES / 2) * g_focus_patch - left, Y = SCREEN_HEIGHT / 2 + (y - FOCUS_SEES / 2) * g_focus_patch - top;
			if (X >= 0 && X < TILE_SIZE && Y >= 0 && Y < TILE_SIZE) { const float d = T.p[Y][X].dist * focus_slant(left + X, top + Y); fo_patch[y][x] = d > 1e5f ? 0 : 1 / std::max(d, 20.0f); }
		}
	uint16_t* to = &fo_wide[static_cast<size_t>(t) * TILE_SIZE * TILE_SIZE]; const float limit = std::min(g_focus_most, 2.0f * FOCUS_REACH - 1);
	const __m256 at = _mm256_set1_ps(fo_at), scale = _mm256_set1_ps(fo_scale), most = _mm256_set1_ps(limit), least = _mm256_set1_ps(-limit), one = _mm256_set1_ps(1);
	__m256 hi = _mm256_setzero_ps(), lo = hi; const float per = 1 / (static_cast<float>(gro_eye) * static_cast<float>(gro_eye));
	for (int y = 0; y < TILE_SIZE; y++) for (int x = 0; x < TILE_SIZE; x += 8) {
		const float v = top + y + 0.5f - SCREEN_HEIGHT / 2; const __m256 u = _mm256_add_ps(_mm256_set1_ps(left + x + 0.5f - SCREEN_WIDTH / 2), _mm256_setr_ps(0, 1, 2, 3, 4, 5, 6, 7));
		const __m256 slant = _mm256_sqrt_ps(_mm256_add_ps(_mm256_mul_ps(_mm256_mul_ps(u, u), _mm256_set1_ps(per)), _mm256_set1_ps(1 + v * v * per)));
		const float* f = &T.p[y][x].r;
		const __m256 d = _mm256_max_ps(_mm256_setr_ps(f[3], f[7], f[11], f[15], f[19], f[23], f[27], f[31]), one);
		const __m256 c = _mm256_min_ps(_mm256_max_ps(_mm256_mul_ps(_mm256_sub_ps(at, _mm256_div_ps(slant, d)), scale), least), most);
		hi = _mm256_max_ps(hi, c); lo = _mm256_max_ps(lo, _mm256_sub_ps(_mm256_setzero_ps(), c));
		_mm_storeu_si128(reinterpret_cast<__m128i*>(to + y * TILE_SIZE + x), _mm256_cvtps_ph(c, _MM_FROUND_TO_NEAREST_INT));
	}
	fo_tile[t] = { focus_top(hi), focus_top(lo) };
}
// A lamp is drawn in its own colour, as it is. This is the light that would come out as that colour once it's rolled off to white.
static inline float focus_lamp(float c) { c = std::min(c, 0.99f); return c <= TONE_KNEE ? c : TONE_KNEE - (1 - TONE_KNEE) * std::log(1 - (c - TONE_KNEE) / (1 - TONE_KNEE)); }

// Its half-size copies, once its colours are final.
ZRAY_HALF static void focus_take(int t, const AfterTile& T)
{
	const int N = TILE_SIZE; const uint16_t* wide = &fo_wide[static_cast<size_t>(t) * N * N]; const bool near_too = fo_tile[t].near_ > FOCUS_SHARP;
	FocusLayer& F = fo_far[t], & R = fo_near[t]; const __m256 zero = _mm256_setzero_ps(), one = _mm256_set1_ps(1), quarter = _mm256_set1_ps(0.25f), half = _mm256_set1_ps(0.5f), tiny = _mm256_set1_ps(1e-6f), bit = _mm256_set1_ps(0.02f);
	for (int y = 0; y < FOCUS_N; y++) for (int x = 0; x < FOCUS_N; x += 8) {
		__m256 fs[6], ns[5]; for (auto& s : fs) s = zero; for (auto& s : ns) s = zero;
		for (int j = 0; j < 2; j++) {
			__m256 q[2][4];		// 16 pixels of a row. (The last 8 are spare for the third lot.)
			for (int i = 0; i < 2; i++) {
				const int X = 2 * x + 8 * i;
				if (X >= N) { for (auto& v : q[i]) v = zero; continue; }
				after_load8(&T.p[2 * y + j][X], q[i][0], q[i][1], q[i][2]); q[i][3] = _mm256_cvtph_ps(_mm_loadu_si128(reinterpret_cast<const __m128i*>(wide + (2 * y + j) * N + X)));
				for (int k = 0; k < 8; k++) if (T.mark[2 * y + j][X + k] < 0) { alignas(32) float c[3][8]; for (int h = 0; h < 3; h++) { _mm256_store_ps(c[h], q[i][h]); c[h][k] = focus_lamp(c[h][k]); q[i][h] = _mm256_load_ps(c[h]); } }
			}
			__m256 f[2][6], n[2][5];
			for (int i = 0; i < 2; i++) {
				const __m256 c = q[i][3], wn = near_too ? focus_ramp(_mm256_sub_ps(zero, c)) : zero, wf = _mm256_sub_ps(one, wn);
				const __m256 u = _mm256_mul_ps(wf, _mm256_add_ps(bit, focus_ramp(c)));		// what's out of focus counts for more: only that is looked for here
				for (int h = 0; h < 3; h++) { f[i][h] = _mm256_mul_ps(q[i][h], u); n[i][h] = _mm256_mul_ps(q[i][h], wn); }
				f[i][3] = wf; f[i][4] = _mm256_mul_ps(_mm256_max_ps(c, zero), u); f[i][5] = u; n[i][3] = wn; n[i][4] = _mm256_mul_ps(_mm256_max_ps(_mm256_sub_ps(zero, c), zero), wn);
			}
			for (int h = 0; h < 6; h++) fs[h] = _mm256_add_ps(fs[h], pairs(f[0][h], f[1][h]));
			if (near_too) for (int h = 0; h < 5; h++) ns[h] = _mm256_add_ps(ns[h], pairs(n[0][h], n[1][h]));
		}
		const __m256 w = _mm256_mul_ps(fs[3], quarter), per = _mm256_div_ps(one, _mm256_max_ps(fs[5], tiny));
		for (int h = 0; h < 3; h++) _mm256_store_ps(&F.v[h][y][x], _mm256_mul_ps(_mm256_mul_ps(fs[h], per), w));
		_mm256_store_ps(&F.v[3][y][x], w); _mm256_store_ps(&F.v[4][y][x], _mm256_mul_ps(_mm256_mul_ps(fs[4], per), half));		// in half-size pixels
		if (!near_too) continue;
		const __m256 r = _mm256_mul_ps(_mm256_div_ps(ns[4], _mm256_max_ps(ns[3], tiny)), half); _mm256_store_ps(&R.v[4][y][x], r);
		const __m256 share = _mm256_i32gather_ps(fo_share, _mm256_cvtps_epi32(_mm256_mul_ps(r, _mm256_set1_ps(16))), 4), k = _mm256_mul_ps(share, quarter);		// thinner the wider it's spread
		for (int h = 0; h < 4; h++) _mm256_store_ps(&R.v[h][y][x], _mm256_mul_ps(ns[h], k));
	}
}

// Everything a tile needs from round about, side by side.
const int FOCUS_PAD = 16, FOCUS_WIDE = 64, FOCUS_HIGH = FOCUS_N + 2 * FOCUS_REACH + 2;
struct alignas(32) FocusRound { float v[5][FOCUS_HIGH][FOCUS_WIDE]; };
static void focus_round(int t, bool near_, int reach, FocusRound& to)
{
	const int tx = t % TILES_X, ty = t / TILES_X, W = TILES_X * FOCUS_N, H = TILES_Y * FOCUS_N; const std::vector<FocusLayer>& from = near_ ? fo_near : fo_far;
	for (int y = -reach - 1; y < FOCUS_N + reach + 1; y++) {
		const int Y = std::min(std::max(ty * FOCUS_N + y, 0), H - 1), row = y + FOCUS_REACH + 1;
		for (int side = -1; side <= 1; side++) {
			const int x0 = side < 0 ? -reach - 1 : side * FOCUS_N, x1 = side > 0 ? FOCUS_N + reach + 1 : (side + 1) * FOCUS_N, u = tx + side;
			if (u < 0 || u >= TILES_X) {		// past the side of the screen: as its last pixel
				const size_t e = static_cast<size_t>(Y / FOCUS_N) * TILES_X + tx; const bool none = near_ && fo_tile[e].near_ <= FOCUS_SHARP; const int x = u < 0 ? 0 : FOCUS_N - 1;
				for (int h = 0; h < 5; h++) std::fill(to.v[h][row] + FOCUS_PAD + x0, to.v[h][row] + FOCUS_PAD + x1, none ? 0.0f : from[e].v[h][Y % FOCUS_N][x]);
				continue;
			}
			const size_t e = static_cast<size_t>(Y / FOCUS_N) * TILES_X + u; const bool none = near_ && fo_tile[e].near_ <= FOCUS_SHARP;
			for (int h = 0; h < 5; h++) { float* o = to.v[h][row] + FOCUS_PAD + x0; if (none) std::fill(o, o + (x1 - x0), 0.0f); else std::memcpy(o, from[e].v[h][Y % FOCUS_N] + (x0 - side * FOCUS_N), (x1 - x0) * sizeof(float)); }
		}
	}
	(void)W;
}

ZRAY_HALF static void focus_tile(int t)
{
	const int N = TILE_SIZE, tx = t % TILES_X, ty = t / TILES_X;
	thread_local std::unique_ptr<AfterTile> kept; if (!kept) kept = std::make_unique<AfterTile>();
	thread_local std::unique_ptr<FocusRound> far_, near_; if (!far_) { far_ = std::make_unique<FocusRound>(); near_ = std::make_unique<FocusRound>(); }
	float widest = 0; for (int y = std::max(ty - 1, 0); y <= std::min(ty + 1, TILES_Y - 1); y++) for (int x = std::max(tx - 1, 0); x <= std::min(tx + 1, TILES_X - 1); x++) widest = std::max(widest, fo_tile[static_cast<size_t>(y) * TILES_X + x].near_);
	const bool any_near = widest > FOCUS_SHARP, any = any_near || fo_tile[t].far_ > FOCUS_SHARP;
	alignas(32) float B[5][FOCUS_N + 2][32], A[4][FOCUS_N + 2][32];		// what the discs add up to, with a pixel more on each side
	const __m256 zero = _mm256_setzero_ps(), one = _mm256_set1_ps(1), half = _mm256_set1_ps(0.5f), tiny = _mm256_set1_ps(1e-6f);
	if (any) {
		const int reach_n = any_near ? std::min(static_cast<int>(widest / 2 + 0.5f) + 1, FOCUS_REACH) : 0, reach_f = std::min(std::max(static_cast<int>(fo_tile[t].far_ / 2 + 0.5f) + 1, reach_n), FOCUS_REACH);
		focus_round(t, false, reach_f, *far_); if (any_near) focus_round(t, true, reach_n, *near_);
		for (int y = -1; y <= FOCUS_N; y++) for (int x = -1; x <= FOCUS_N; x += 8) {
			const int row = y + FOCUS_REACH + 1, col = FOCUS_PAD + x;
			auto get = [&](const FocusRound& R, int h, const FocusStep& s) ZRAY_FN { return _mm256_loadu_ps(&R.v[h][row + s.y][col + s.x]); };
			const __m256 own = _mm256_loadu_ps(&far_->v[4][row][col]), hole = _mm256_cmp_ps(_mm256_loadu_ps(&far_->v[3][row][col]), _mm256_set1_ps(0.999f), _CMP_LT_OQ);
			const bool holes = _mm256_movemask_ps(hole) != 0;
			const float top = holes ? static_cast<float>(reach_f) : focus_top(own) + 0.5f;
			__m256 s[4] = { zero, zero, zero, zero }, front[4] = { zero, zero, zero, zero }; const __m256 mine = any_near ? _mm256_loadu_ps(&near_->v[4][row][col]) : zero;
			for (const FocusStep& q : fo_steps) {
				if (q.d >= top && q.d > 0) break;
				__m256 k = _mm256_min_ps(_mm256_max_ps(_mm256_sub_ps(_mm256_min_ps(get(*far_, 4, q), own), _mm256_set1_ps(q.d - 0.5f)), zero), one);
				if (q.d == 0) k = _mm256_max_ps(k, half);
				if (holes) k = _mm256_blendv_ps(k, _mm256_set1_ps(1 / (1 + q.d * q.d)), hole);
				for (int h = 0; h < 4; h++) s[h] = _mm256_add_ps(s[h], _mm256_mul_ps(get(*far_, h, q), k));
				if (!holes || !any_near || q.d > reach_n) continue;
				// Behind something near there may be something less near.
				const __m256 r = get(*near_, 4, q), wide_ = _mm256_add_ps(r, half), back = _mm256_min_ps(_mm256_max_ps(_mm256_sub_ps(_mm256_div_ps(_mm256_mul_ps(_mm256_set1_ps(4), _mm256_sub_ps(mine, r)), _mm256_add_ps(mine, half)), one), zero), one);
				const __m256 kn = _mm256_and_ps(hole, _mm256_mul_ps(_mm256_mul_ps(back, _mm256_set1_ps(3.1416f / (1 + q.d * q.d))), _mm256_mul_ps(wide_, wide_)));		// (they were thinned by about this much)
				for (int h = 0; h < 4; h++) s[h] = _mm256_add_ps(s[h], _mm256_mul_ps(get(*near_, h, q), kn));
			}
			const __m256 per = _mm256_div_ps(one, _mm256_max_ps(s[3], tiny));
			for (int h = 0; h < 3; h++) _mm256_storeu_ps(&B[h][y + 1][x + 1], _mm256_mul_ps(s[h], per));
			_mm256_storeu_ps(&B[3][y + 1][x + 1], _mm256_min_ps(_mm256_mul_ps(s[3], _mm256_blendv_ps(_mm256_set1_ps(1e3f), _mm256_set1_ps(0.7f), hole)), one)); _mm256_storeu_ps(&B[4][y + 1][x + 1], own);		// little to be had behind it: fill in less
			if (!any_near) continue;
			for (auto& v : s) v = zero;
			for (const FocusStep& q : fo_steps) {
				if (q.d >= widest / 2 + 0.5f) break;
				const __m256 k = _mm256_min_ps(_mm256_max_ps(_mm256_sub_ps(get(*near_, 4, q), _mm256_set1_ps(q.d - 0.5f)), zero), one);
				// What's nearer than this pixel's own thing goes in front of it.
				const __m256 before = _mm256_min_ps(_mm256_max_ps(_mm256_sub_ps(_mm256_div_ps(_mm256_mul_ps(_mm256_set1_ps(4), _mm256_sub_ps(get(*near_, 4, q), mine)), _mm256_add_ps(mine, half)), half), zero), one), kf = _mm256_mul_ps(k, before), kb = _mm256_sub_ps(k, kf);
				for (int h = 0; h < 4; h++) { const __m256 v = get(*near_, h, q); s[h] = _mm256_add_ps(s[h], _mm256_mul_ps(v, kb)); front[h] = _mm256_add_ps(front[h], _mm256_mul_ps(v, kf)); }
			}
			const __m256 fit = _mm256_div_ps(one, _mm256_max_ps(front[3], one)), rest = _mm256_mul_ps(_mm256_sub_ps(one, _mm256_mul_ps(front[3], fit)), _mm256_div_ps(one, _mm256_max_ps(s[3], one)));
			for (int h = 0; h < 4; h++) _mm256_storeu_ps(&A[h][y + 1][x + 1], _mm256_add_ps(_mm256_mul_ps(front[h], fit), _mm256_mul_ps(s[h], rest)));
		}
	}
	const uint16_t* wide = &fo_wide[static_cast<size_t>(t) * N * N];
	const __m256i twice = _mm256_setr_epi32(0, 0, 1, 1, 2, 2, 3, 3), left = _mm256_setr_epi32(0, 2, 1, 3, 2, 4, 3, 5);		// the nearer half-size pixel across, and the further
	const __m256 near2 = _mm256_set1_ps(0.5625f), side = _mm256_set1_ps(0.1875f), far2 = _mm256_set1_ps(0.0625f);
	for (int y = 0; y < N; y++) {
		AfterEight* row = &g_after[(static_cast<size_t>(ty * N + y) * SCREEN_WIDTH + tx * N) / 8];
		const int Y = (y >> 1) + 1, Y1 = Y + (y & 1 ? 1 : -1);
		for (int x = 0; x < N; x += 8) {
			AfterEight& e = row[x / 8]; uint16_t* const h4[4] = { e.r, e.g, e.b, e.mark }; __m256 c[4];
			for (int h = 0; h < 4; h++) c[h] = _mm256_cvtph_ps(_mm_load_si128(reinterpret_cast<const __m128i*>(h4[h])));
			alignas(32) float lamp[4][8]; int lamps = 0;		// bloom still gets the lamps as they were: its glow is far wider than this
			if (any) {
				const __m256 w = _mm256_cvtph_ps(_mm_loadu_si128(reinterpret_cast<const __m128i*>(wide + y * N + x))), wn = focus_ramp(_mm256_sub_ps(zero, w)), soft = _mm256_max_ps(focus_ramp(w), wn);
				const int X = x / 2 + 1; const __m256 k4[4] = { near2, side, side, far2 };
				auto four = [&](const float v[][32], int q) ZRAY_FN { const float* p = v[q & 2 ? Y1 : Y] + X; return q & 1 ? _mm256_permutevar8x32_ps(_mm256_loadu_ps(p - 1), left) : _mm256_permutevar8x32_ps(_mm256_loadu_ps(p), twice); };
				__m256 over = zero, n[3] = { zero, zero, zero };
				if (any_near) for (int q = 0; q < 4; q++) { over = _mm256_add_ps(over, _mm256_mul_ps(four(A[3], q), k4[q])); for (int h = 0; h < 3; h++) n[h] = _mm256_add_ps(n[h], _mm256_mul_ps(four(A[h], q), k4[q])); }
				const __m256 touched = _mm256_cmp_ps(_mm256_add_ps(soft, over), _mm256_set1_ps(1e-4f), _CMP_GT_OQ);
				if (const int m = _mm256_movemask_ps(touched)) {
					if (_mm256_movemask_ps(_mm256_and_ps(touched, _mm256_cmp_ps(c[3], zero, _CMP_LT_OQ)))) {
						alignas(32) float v[4][8]; for (int h = 0; h < 4; h++) _mm256_store_ps(v[h], c[h]);
						std::memcpy(lamp, v, sizeof(v));
						for (int i = 0; i < 8; i++) if ((m >> i & 1) && v[3][i] < 0) { lamps |= 1 << i; for (int h = 0; h < 3; h++) v[h][i] = focus_lamp(v[h][i]); v[3][i] = 0; }
						for (int h = 0; h < 4; h++) c[h] = _mm256_load_ps(v[h]);
					}
					// The half-size pixels that are as far out of focus as this one. For the edge of something near: any
					__m256 b[3] = { zero, zero, zero }, sum = tiny; const __m256 is_near = _mm256_cmp_ps(w, zero, _CMP_LT_OQ), per = _mm256_div_ps(_mm256_set1_ps(2), _mm256_max_ps(w, half));
					for (int q = 0; q < 4; q++) {
						const __m256 like = _mm256_add_ps(_mm256_set1_ps(0.01f), _mm256_min_ps(_mm256_mul_ps(four(B[4], q), per), one)), k = _mm256_mul_ps(_mm256_mul_ps(_mm256_blendv_ps(like, one, is_near), k4[q]), _mm256_add_ps(four(B[3], q), tiny));
						sum = _mm256_add_ps(sum, k); for (int h = 0; h < 3; h++) b[h] = _mm256_add_ps(b[h], _mm256_mul_ps(four(B[h], q), k));
					}
					const __m256 a = _mm256_min_ps(over, one), left_ = _mm256_sub_ps(one, a), an = _mm256_div_ps(a, _mm256_max_ps(over, tiny)), full = _mm256_div_ps(one, sum);
					const __m256 have = _mm256_mul_ps(soft, _mm256_min_ps(_mm256_mul_ps(sum, _mm256_blendv_ps(_mm256_set1_ps(1e3f), one, is_near)), one));		// deep inside something near there's nothing behind to be had
					for (int h = 0; h < 3; h++) {
						const __m256 base = _mm256_add_ps(c[h], _mm256_mul_ps(_mm256_sub_ps(_mm256_mul_ps(b[h], full), c[h]), have));
						c[h] = _mm256_blendv_ps(c[h], _mm256_add_ps(_mm256_mul_ps(base, left_), _mm256_mul_ps(n[h], an)), touched);
					}
					for (int h = 0; h < 4; h++) _mm_store_si128(reinterpret_cast<__m128i*>(h4[h]), _mm256_cvtps_ph(c[h], _MM_FROUND_TO_NEAREST_INT));
				}
			}
			alignas(32) float v[4][8]; for (int h = 0; h < 4; h++) _mm256_store_ps(v[h], c[h]);
			if (lamps) {		// what's still all lamp keeps its own colour, and the glow comes in towards its edge
				for (int i = 0; i < 8; i++) if (lamps >> i & 1) { const float f = std::min(std::max({ v[0][i], v[1][i], v[2][i] }) / std::max(focus_lamp(std::max({ lamp[0][i], lamp[1][i], lamp[2][i] })), 0.01f), 1.0f); v[3][i] = -0.999f * f * f; }
				_mm_store_si128(reinterpret_cast<__m128i*>(e.mark), _mm256_cvtps_ph(_mm256_load_ps(v[3]), _MM_FROUND_TO_NEAREST_INT));
			}
			if (lamps) for (int i = 0; i < 8; i++) if (lamps >> i & 1) for (int h = 0; h < 4; h++) v[h][i] = lamp[h][i];
			for (int i = 0; i < 8; i++) { kept->p[y][x + i] = { v[0][i], v[1][i], v[2][i], 0 }; kept->mark[y][x + i] = v[3][i]; }
		}
	}
	bloom_tile(t, *kept);
}
// For tests: how wide some pixels across the middle of the view spread.
void focus_say() { printf("focus %.1f:", 1 / fo_at); for (int x = 20; x < SCREEN_WIDTH; x += 103) { const int t = TILES_Y / 2 * TILES_X + x / TILE_SIZE; printf(" %.2f", _mm_cvtss_f32(_mm_cvtph_ps(_mm_cvtsi32_si128(fo_wide[static_cast<size_t>(t) * TILE_SIZE * TILE_SIZE + x % TILE_SIZE])))); } puts(""); }
#else
static void focus_note(int, const AfterTile&) {}
static void focus_take(int, const AfterTile&) {}
static void focus_tile(int) {}
#endif
