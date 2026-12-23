#pragma once
// ---- Rough reflections ----------------------------------------------------------------------------------------------
// Satin metal shows you the room, but soft: sharp where something touches it, and more blurred the further off a thing is.
// Properly that takes many rays for each pixel. Here the sharp reflection is traced once, as for a mirror, and then blurred
// on the screen by as much as the roughness and the distance call for. No chance is involved and nothing's kept from
// one frame to the next, so it doesn't flicker, and it looks the same moving or still.
//
// This is part of the after-stage (see "The after-stage" in engine.cpp).
//  1. A tile that has something rough in it keeps that reflection apart from its picture (rough_take), with how far off what
//     it shows is. A half-size copy goes with it.
//  2. The half-size copy is blurred, sideways then up-and-down, three times over with the steps further apart each time. A pixel
//     only takes from others on the same thing, so nothing leaks over an edge.
//  3. It's laid over the picture, tile by tile. Where there's hardly any blur, the sharp one is used.
// Only tiles with something rough in them do any of this.

const float ROUGH_MOST = 44;		// the widest blur, in pixels of the screen (one standard deviation)
struct alignas(16) RoughPixel { uint16_t c[3], k[3], wide, id; };		// the reflection; how much of it gets to the eye (its share, the metal's colour, the mist); how wide to blur it, in pixels; and what it's on, 0 = nothing rough. All but the last in half the space
struct alignas(16) RoughHalf { float r, g, b, wide; };
bool g_option_rough = true, gro_rough = false;		// F11; and is there anything rough to be seen in this frame?
static std::vector<RoughPixel> rg_full;				// a tile's pixels together
static std::vector<RoughHalf> rg_half[2]; static std::vector<uint16_t> rg_id;
static std::vector<uint8_t> rg_tile;				// has it anything rough in it, this frame?
const int ROUGH_W = SCREEN_WIDTH / 2, ROUGH_H = SCREEN_HEIGHT / 2, ROUGH_N = TILE_SIZE / 2;

static bool is_rough(const Material& m) { return gro_rough && m.rough > 0 && m.reflect > 0 && m.glass <= 0; }

// What a tile has so far. Taken out of the picture before it's lit, and finished when its mist is known.
struct RoughTile { bool any = false; RoughPixel p[TILE_SIZE * TILE_SIZE]; float sharp[TILE_SIZE * TILE_SIZE][3], share[TILE_SIZE * TILE_SIZE][3], wide[TILE_SIZE * TILE_SIZE]; };
thread_local std::unique_ptr<RoughTile> gtl_rough;
static void rough_start()
{
	if (!gro_rough) return;
	if (!gtl_rough) gtl_rough = std::make_unique<RoughTile>();
	if (gtl_rough->any) for (auto& p : gtl_rough->p) p.id = 0;
	gtl_rough->any = false;
}
// The reflections on one thing: `seen` has them, and how far off each is.
static void rough_take(const ZRay_Object* o, int id, int first, const std::vector<EyeHit>& hits, std::vector<FogPixel>& seen)
{
	RoughTile& R = *gtl_rough; const Material& m = o->material; R.any = true;
	const float spread = m.rough * m.rough * std::fabs(static_cast<float>(gro_eye)), bend = o->pType == 2 && o->tube < 0 ? 2 / std::sqrt(o->radius_squared) : 0;
	for (int k = first; k >= 0; k = hits[k].next) {
		FogPixel& s = seen[k];
		if (!s.done) continue;
		R.p[k].id = static_cast<uint16_t>(id + 1);
		const float c[3] = { s.pixel.r + s.glow.r, s.pixel.g + s.glow.g, s.pixel.b + s.glow.b }, tint[3] = { o->colour.r, o->colour.g, o->colour.b };
		for (int q = 0; q < 3; q++) { R.sharp[k][q] = std::min(std::max(c[q], 0.0f), 1000.0f); R.share[k][q] = m.reflect * (m.metal ? tint[q] : 1.0f); }
		// Seen from here, something h behind a mirror that's D away is blurred by an angle of spread * h / (D + h). A ball also squeezes what it shows.
		const float h = s.T, D = hits[k].dist;
		R.wide[k] = std::min(spread * h / (D + h + h * bend * D), ROUGH_MOST);
		s.pixel = { 0,0,0,0 }; s.glow = { 0,0,0,0 };
	}
}
// The tile's done: keep its rough pixels where the later steps find them. `clear(k)`: how much gets through the mist.
template<class F> ZRAY_HALF static void rough_keep(int t, float exposure, const F& clear)
{
	RoughTile& R = *gtl_rough; const int N = TILE_SIZE;
	for (int k = 0; k < N * N; k++) {
		RoughPixel& p = R.p[k];
		if (!p.id) continue;
		const float through = clear(k) * exposure;
		const uint16_t id = p.id;
		_mm_store_si128(reinterpret_cast<__m128i*>(&p), _mm256_cvtps_ph(_mm256_setr_ps(R.sharp[k][0], R.sharp[k][1], R.sharp[k][2], R.share[k][0] * through, R.share[k][1] * through, R.share[k][2] * through, R.wide[k], 0), _MM_FROUND_TO_NEAREST_INT));
		p.id = id;
	}
	std::memcpy(&rg_full[static_cast<size_t>(t) * N * N], R.p, sizeof(R.p));
	const int x0 = t % TILES_X * ROUGH_N, y0 = t / TILES_X * ROUGH_N;
	for (int y = 0; y < ROUGH_N; y++) for (int x = 0; x < ROUGH_N; x++) {
		const int a = 2 * y * N + 2 * x, at[4] = { a, a + 1, a + N, a + N + 1 }; int id = 0;
		for (int q = 0; q < 4 && !id; q++) id = R.p[at[q]].id;
		const size_t to = static_cast<size_t>(y0 + y) * ROUGH_W + x0 + x; rg_id[to] = static_cast<uint16_t>(id);
		if (!id) continue;
		RoughHalf s = { 0,0,0,0 }; float n = 0;
		for (int k : at) if (R.p[k].id == id) { s.r += R.sharp[k][0]; s.g += R.sharp[k][1]; s.b += R.sharp[k][2]; s.wide += R.wide[k]; n++; }
		rg_half[0][to] = { s.r / n, s.g / n, s.b / n, s.wide / n };
	}
}

// One blur of one tile, sideways or up-and-down. The width is blurred along with the colours, as what's near and sharp next to
// what's far and soft would otherwise have a hard edge.
const float ROUGH_BELL[5] = { 0.2042f, 0.1802f, 0.1238f, 0.0663f, 0.0276f };		// a bell curve two steps wide
template<int PASS> static void rough_blur(int t)
{
	if (!rg_tile[t]) return;
	const int x0 = t % TILES_X * ROUGH_N, y0 = t / TILES_X * ROUGH_N; const bool down = PASS & 1;
	const RoughHalf* from = rg_half[PASS & 1].data(); RoughHalf* to = rg_half[~PASS & 1].data();
	const float apart = PASS < 2 ? 1 / 3.0f : PASS < 4 ? 1.0f : 3.0f;
	for (int y = y0; y < y0 + ROUGH_N; y++) for (int x = x0; x < x0 + ROUGH_N; x++) {
		const size_t at = static_cast<size_t>(y) * ROUGH_W + x; const uint16_t id = rg_id[at];
		if (!id) continue;
		const RoughHalf c = from[at]; const float step = c.wide * (0.5f / 6.36f) * apart;		// the three together are 6.36 steps wide; and these are pixels twice the size
		if (4 * step < 0.5f) { to[at] = c; continue; }
		const int here = down ? y : x, end = down ? ROUGH_H : ROUGH_W, stride = down ? ROUGH_W : 1;
		__m128 s = _mm_mul_ps(_mm_load_ps(&c.r), _mm_set1_ps(ROUGH_BELL[0]));
		for (int i = 1; i < 5; i++) {
			const float far_ = i * step; const int d = static_cast<int>(far_); const float part = far_ - d;		// between two pixels: going to the nearest one leaves ripples
			const __m128 w[2] = { _mm_set1_ps(ROUGH_BELL[i] * (1 - part)), _mm_set1_ps(ROUGH_BELL[i] * part) };
			for (int side = -1; side <= 1; side += 2) for (int n = 0; n < 2; n++) {
				int e = side * (d + n);
				if (here + e < 0) e = -here; else if (here + e >= end) e = end - 1 - here;
				size_t q = at + static_cast<ptrdiff_t>(e) * stride;
				while (rg_id[q] != id) q -= static_cast<ptrdiff_t>(side) * stride;		// past the edge of it: the last one that's on it. Leaving those out makes stripes
				s = _mm_add_ps(s, _mm_mul_ps(_mm_load_ps(&from[q].r), w[n]));
			}
		}
		_mm_store_ps(&to[at].r, s);		// (the bell adds up to 1)
	}
}
// Onto the picture, and then what the tile would have done if it hadn't had to wait.
ZRAY_HALF static void rough_add(int t)
{
	if (!rg_tile[t]) return;
	const int N = TILE_SIZE, tx = t % TILES_X * N, ty = t / TILES_X * N; const RoughPixel* P = &rg_full[static_cast<size_t>(t) * N * N];
	thread_local std::unique_ptr<AfterTile> kept; if (!kept) kept = std::make_unique<AfterTile>();
	const __m128 near2 = _mm_set1_ps(0.5625f), side = _mm_set1_ps(0.1875f), far2 = _mm_set1_ps(0.0625f);
	for (int y = 0; y < N; y++) {
		AfterEight* row = &g_after[(static_cast<size_t>(ty + y) * SCREEN_WIDTH + tx) / 8]; alignas(32) float was[4][N];
		for (int x = 0; x < N; x += 8) {
			const uint16_t* const h[4] = { row[x / 8].r, row[x / 8].g, row[x / 8].b, row[x / 8].mark };
			for (int q = 0; q < 4; q++) _mm256_store_ps(was[q] + x, _mm256_cvtph_ps(_mm_load_si128(reinterpret_cast<const __m128i*>(h[q]))));
		}
		bool any = false;
		const int Y = (ty + y) >> 1, Y1 = std::min(std::max(Y + (y & 1 ? 1 : -1), 0), ROUGH_H - 1);
		for (int x = 0; x < N; x++) {
			const RoughPixel& q = P[y * N + x];
			if (!q.id) continue;
			any = true;
			const __m256 all_ = _mm256_cvtph_ps(_mm_load_si128(reinterpret_cast<const __m128i*>(&q)));		// colour, share 0; share 1 and 2, width
			alignas(32) float f[8]; _mm256_store_ps(f, all_);
			// The four half-size pixels round it, if they're on the same thing
			const int X = (tx + x) >> 1, X1 = std::min(std::max(X + (x & 1 ? 1 : -1), 0), ROUGH_W - 1);
			const size_t at[4] = { static_cast<size_t>(Y) * ROUGH_W + X, static_cast<size_t>(Y) * ROUGH_W + X1, static_cast<size_t>(Y1) * ROUGH_W + X, static_cast<size_t>(Y1) * ROUGH_W + X1 };
			const RoughHalf* H = rg_half[0].data(); const __m128 w[4] = { near2, side, side, far2 };
			__m128 s = _mm_setzero_ps(); float sum = 0;
			for (int k = 0; k < 4; k++) if (rg_id[at[k]] == q.id) { s = _mm_add_ps(s, _mm_mul_ps(_mm_load_ps(&H[at[k]].r), w[k])); sum += _mm_cvtss_f32(w[k]); }
			__m128 colour = _mm256_castps256_ps128(all_);
			if (sum > 0) {
				if (sum < 1) s = _mm_mul_ps(s, _mm_set1_ps(1 / sum));
				const float wide = _mm_cvtss_f32(_mm_shuffle_ps(s, s, 3)); float soft = std::min(std::max((wide - 0.5f) / 2, 0.0f), 1.0f); soft = soft * soft * (3 - 2 * soft);
				colour = _mm_add_ps(colour, _mm_mul_ps(_mm_sub_ps(s, colour), _mm_set1_ps(soft)));
			}
			alignas(16) float c[4]; _mm_store_ps(c, _mm_mul_ps(colour, _mm_loadu_ps(f + 3)));
			was[0][x] += c[0]; was[1][x] += c[1]; was[2][x] += c[2];
		}
		if (any) for (int x = 0; x < N; x += 8) {
			uint16_t* const h[3] = { row[x / 8].r, row[x / 8].g, row[x / 8].b };
			for (int q = 0; q < 3; q++) _mm_store_si128(reinterpret_cast<__m128i*>(h[q]), _mm256_cvtps_ph(_mm256_load_ps(was[q] + x), _MM_FROUND_TO_NEAREST_INT));
		}
		for (int x = 0; x < N; x++) { kept->p[y][x] = { was[0][x], was[1][x], was[2][x], 0 }; kept->mark[y][x] = was[3][x]; }
	}
	after_done(t, *kept);
}
static void rough_plan()		// before bloom's steps
{
	const size_t half = static_cast<size_t>(ROUGH_W) * ROUGH_H; const int tiles = TILES_X * TILES_Y;
	if (rg_full.empty()) { rg_full.resize(gro_screen_len); for (auto& h : rg_half) h.resize(half); }
	rg_id.assign(half, 0); rg_tile.assign(tiles, 0);
	for (auto* work : { rough_blur<0>, rough_blur<1>, rough_blur<2>, rough_blur<3>, rough_blur<4>, rough_blur<5>, rough_add }) g_after_steps.push_back({ tiles, work });
}
