#pragma once
// ---- Bloom --------------------------------------------------------------------------------------------------------
// A real lens and a real eye spill a little of anything very bright over what's round it. That's most of what tells you
// a lamp is a lamp and not white paint, as a screen can't get any brighter than white.
//
// This is part of the after-stage (see "The after-stage" in engine.cpp).
//  1. A half-size picture of just what's brighter than white. Each tile makes its own piece as soon as it's drawn, while its
//     pixels are still in the processor's cache, and the next two sizes down as well. It also notes if there's nothing there.
//  2. Halved three more times. Each of the six is blurred by the same few pixels, which on the smallest is a big part of
//     the screen, so together they give a tight glow with a wide, faint one round it. The biggest is only blurred near
//     tiles that have something in them: everywhere else it's nothing, and stays nothing.
//  3. Added together again from the smallest up, and the sum is laid over the picture, which only then goes to the screen.
// Nothing is kept from one frame to the next, and nothing depends on which thread does what.
//
// Reading and writing whole pictures is what costs, not the sums. So the last step takes a band of the screen and does
// everything left to do there, from the blur to the screen, in a little memory of its own.
//
// The pictures are kept as rows of red, rows of green and rows of blue, with 8 spare numbers at both ends of each row that
// repeat the end one. So blurring sideways and up-and-down are the same sum, and 8 pixels are done at once with no edges to mind.
// The plain loops are for processors without AVX2. They do the same sums in the same order.

const float BLOOM_FROM = 1.0f;		// what counts as too bright for the screen: white
const float BLOOM_MOST = 4.0f;		// one pixel can't give more than this, or the sun would drown everything
const float BLOOM_LAMP = 3.0f;		// a lamp is drawn in its own colour, never past white: for its glow it's this much brighter
const float BLOOM_GAIN = 0.2f;		// how much of the sum is added at strength 1
const float BLOOM_BLUR[5] = { 0.227f, 0.1946f, 0.1216f, 0.054f, 0.0162f };	// a bell curve, from the middle outwards
const int BLOOM_SIZES = 6;

struct BloomPicture {
	int W = 0, H = 0, stride = 0;
	std::vector<float> v;
	void size(int w, int h) { W = w; H = h; stride = ((w + 15) & ~15) + 16; v.assign(static_cast<size_t>(stride) * 3 * h, 0.0f); }
	float* row(int y, int c) { return v.data() + (static_cast<size_t>(y) * 3 + c) * stride + 8; }
	const float* near_row(int y, int c) { return row(std::min(std::max(y, 0), H - 1), c); }
	void ends(int y) { for (int c = 0; c < 3; c++) { float* p = row(y, c); for (int i = 1; i <= 8; i++) { p[-i] = p[0]; p[W - 1 + i] = p[W - 1]; } } }
};
static BloomPicture bl_size[BLOOM_SIZES], bl_side[BLOOM_SIZES];		// each size, and room to blur it in
static BloomPicture bl_third;		// the third size as the tiles leave it. bl_size has it blurred and added to, and a tile with nothing in it doesn't write a thing
static std::vector<uint8_t> bl_busy;		// per tile: is anything in it brighter than white?

static void bloom_setup()
{
	if (bl_size[0].W) return;
	for (int i = 0, w = (SCREEN_WIDTH + 1) / 2, h = (SCREEN_HEIGHT + 1) / 2; i < BLOOM_SIZES; i++, w = (w + 1) / 2, h = (h + 1) / 2) { bl_size[i].size(w, h); if (i) bl_side[i].size(w, h); }
	bl_third.size(bl_size[2].W, bl_size[2].H);
	bl_busy.assign(static_cast<size_t>(TILES_X) * TILES_Y, 0);
}

// Numbers in half the space: about 3 decimal digits, up to 65504. That's 8 steps to every one the screen can show.
// Every processor with AVX2 can turn 8 at a time to these and back. This does the same.
static inline uint16_t to_half(float f)
{
	uint32_t u; std::memcpy(&u, &f, 4); const uint32_t sign = (u >> 16) & 0x8000; u &= 0x7FFFFFFF;
	if (u > 0x7F800000) return static_cast<uint16_t>(sign | 0x7E00);
	if (u >= 0x477FF000) return static_cast<uint16_t>(sign | 0x7C00);
	if (u < 0x38800000) { float a; std::memcpy(&a, &u, 4); a += 0.5f; std::memcpy(&u, &a, 4); return static_cast<uint16_t>(sign | (u - 0x3F000000)); }
	const uint32_t odd = (u >> 13) & 1; return static_cast<uint16_t>(sign | ((u - 0x38000000 + 0xFFF + odd) >> 13));
}
static inline float from_half(uint16_t h)
{
	const uint32_t e = (h >> 10) & 31, m = h & 1023; float f;
	if (e == 0) f = m * (1.0f / 16777216); else { const uint32_t u = (e == 31 ? 0x7F800000 : (e + 112) << 23) | (m << 13); std::memcpy(&f, &u, 4); }
	return h & 0x8000 ? -f : f;
}
#if defined(__GNUC__) && defined(ZRAY_X86)
#define ZRAY_HALF __attribute__((target("avx2,f16c")))
#else
#define ZRAY_HALF
#endif

// The rows one at a time, 8 pixels at once. `n` is how many are wanted; they may write up to the next 16.
#ifdef ZRAY_X86
ZRAY_FN static inline void after_load8(const AfterPixel* p, __m256& r, __m256& g, __m256& b)
{
	const float* f = &p->r;
	const __m256 a0 = _mm256_insertf128_ps(_mm256_castps128_ps256(_mm_loadu_ps(f)), _mm_loadu_ps(f + 16), 1), a1 = _mm256_insertf128_ps(_mm256_castps128_ps256(_mm_loadu_ps(f + 4)), _mm_loadu_ps(f + 20), 1);
	const __m256 a2 = _mm256_insertf128_ps(_mm256_castps128_ps256(_mm_loadu_ps(f + 8)), _mm_loadu_ps(f + 24), 1), a3 = _mm256_insertf128_ps(_mm256_castps128_ps256(_mm_loadu_ps(f + 12)), _mm_loadu_ps(f + 28), 1);
	const __m256 rg01 = _mm256_unpacklo_ps(a0, a1), rg23 = _mm256_unpacklo_ps(a2, a3), b01 = _mm256_unpackhi_ps(a0, a1), b23 = _mm256_unpackhi_ps(a2, a3);
	r = _mm256_shuffle_ps(rg01, rg23, 0x44); g = _mm256_shuffle_ps(rg01, rg23, 0xEE); b = _mm256_shuffle_ps(b01, b23, 0x44);
}
// a0+a1, a2+a3, ... b0+b1, ...
ZRAY_FN static inline __m256 pairs(__m256 a, __m256 b) { return _mm256_castpd_ps(_mm256_permute4x64_pd(_mm256_castps_pd(_mm256_hadd_ps(a, b)), 0xD8)); }

ZRAY_FN static bool bloom_bright_8(const AfterPixel* const p[2], const float* const mark[2], float* const out[3], int n)
{
	bool some = false;
	const __m256 zero = _mm256_setzero_ps(), one = _mm256_set1_ps(1.0f), from = _mm256_set1_ps(BLOOM_FROM), most = _mm256_set1_ps(BLOOM_MOST), lamp = _mm256_set1_ps(BLOOM_LAMP), top = _mm256_set1_ps(10000.0f), tiny = _mm256_set1_ps(0.01f);
	for (int x = 0; x < n; x += 8) {
		__m256 c[2][2][3], w[2][2]; int any = 0;
		for (int j = 0; j < 2; j++) for (int i = 0; i < 2; i++) {
			__m256* q = c[j][i]; const int at = 2 * x + 8 * i;
			after_load8(p[j] + at, q[0], q[1], q[2]);
			const __m256 up = _mm256_blendv_ps(one, lamp, _mm256_cmp_ps(_mm256_loadu_ps(mark[j] + at), zero, _CMP_LT_OQ));
			for (int k = 0; k < 3; k++) q[k] = _mm256_mul_ps(_mm256_min_ps(_mm256_max_ps(q[k], zero), top), up);
			const __m256 m = _mm256_max_ps(q[0], _mm256_max_ps(q[1], q[2]));
			any |= _mm256_movemask_ps(_mm256_cmp_ps(m, from, _CMP_GT_OQ));
			w[j][i] = _mm256_div_ps(one, _mm256_add_ps(one, m));
			const __m256 k = _mm256_mul_ps(_mm256_div_ps(_mm256_min_ps(_mm256_max_ps(_mm256_sub_ps(m, from), zero), most), _mm256_max_ps(m, tiny)), w[j][i]);
			for (int h = 0; h < 3; h++) q[h] = _mm256_mul_ps(q[h], k);
		}
		if (!any) { for (int k = 0; k < 3; k++) _mm256_storeu_ps(out[k] + x, zero); continue; }
		some = true;
		const __m256 all = _mm256_div_ps(one, _mm256_add_ps(pairs(w[0][0], w[0][1]), pairs(w[1][0], w[1][1])));
		for (int k = 0; k < 3; k++) _mm256_storeu_ps(out[k] + x, _mm256_mul_ps(_mm256_add_ps(pairs(c[0][0][k], c[0][1][k]), pairs(c[1][0][k], c[1][1][k])), all));
	}
	return some;
}
ZRAY_FN static void bloom_halve_8(const float* a, const float* b, float* out, int n)
{
	const __m256 q = _mm256_set1_ps(0.25f);
	for (int x = 0; x < n; x += 8) _mm256_storeu_ps(out + x, _mm256_mul_ps(_mm256_add_ps(pairs(_mm256_loadu_ps(a + 2 * x), _mm256_loadu_ps(a + 2 * x + 8)), pairs(_mm256_loadu_ps(b + 2 * x), _mm256_loadu_ps(b + 2 * x + 8))), q));
}
ZRAY_FN static void bloom_blur_8(const float* const p[9], float* out, int n)		// p[4] is the middle
{
	__m256 w[5]; for (int i = 0; i < 5; i++) w[i] = _mm256_set1_ps(BLOOM_BLUR[i]);
	for (int x = 0; x < n; x += 8) {
		__m256 s = _mm256_mul_ps(_mm256_loadu_ps(p[4] + x), w[0]);
		for (int i = 1; i < 5; i++) s = _mm256_add_ps(s, _mm256_mul_ps(_mm256_add_ps(_mm256_loadu_ps(p[4 - i] + x), _mm256_loadu_ps(p[4 + i] + x)), w[i]));
		_mm256_storeu_ps(out + x, s);
	}
}
ZRAY_FN static void bloom_grow_8(const float* near_, const float* far_, float* out, int n, float k, bool add)
{
	const __m256 a = _mm256_set1_ps(0.75f), b = _mm256_set1_ps(0.25f), kk = _mm256_set1_ps(k);
	auto between = [&](int x) ZRAY_FN { return _mm256_add_ps(_mm256_mul_ps(_mm256_loadu_ps(near_ + x), a), _mm256_mul_ps(_mm256_loadu_ps(far_ + x), b)); };
	for (int x = 0; 2 * x < n; x += 8) {
		const __m256 mid = _mm256_mul_ps(between(x), a);
		const __m256 l = _mm256_mul_ps(_mm256_add_ps(mid, _mm256_mul_ps(between(x - 1), b)), kk), r = _mm256_mul_ps(_mm256_add_ps(mid, _mm256_mul_ps(between(x + 1), b)), kk);
		const __m256 lo = _mm256_unpacklo_ps(l, r), hi = _mm256_unpackhi_ps(l, r);
		__m256 o0 = _mm256_permute2f128_ps(lo, hi, 0x20), o1 = _mm256_permute2f128_ps(lo, hi, 0x31);
		if (add) { o0 = _mm256_add_ps(_mm256_loadu_ps(out + 2 * x), o0); o1 = _mm256_add_ps(_mm256_loadu_ps(out + 2 * x + 8), o1); }
		_mm256_storeu_ps(out + 2 * x, o0); _mm256_storeu_ps(out + 2 * x + 8, o1);
	}
}
#endif

// Average 2 x 2 pixels, keeping only what's past white. The brighter a pixel is the less it counts, so one glinting pixel
// that comes and goes as you move doesn't make the glow flicker. Two rows of a tile in, half of one out. Is anything there?
static bool bloom_bright(const AfterPixel* const p[2], const float* const mark[2], float* const out[3], int n)
{
#ifdef ZRAY_X86
	if (g_use_simd) return bloom_bright_8(p, mark, out, n);
#endif
	bool some = false;
	for (int x = 0; x < n; x++) {
		float c[2][2][3], w[2][2];
		for (int j = 0; j < 2; j++) for (int i = 0; i < 2; i++) {
			const AfterPixel& q = p[j][2 * x + i];
			const float in[3] = { q.r, q.g, q.b }, up = mark[j][2 * x + i] < 0 ? BLOOM_LAMP : 1.0f; float* o = c[j][i];
			for (int k = 0; k < 3; k++) o[k] = (in[k] > 0 ? std::min(in[k], 10000.0f) : 0.0f) * up;		// "not a number" would spread over the whole screen: it's 0 here
			const float m = std::max(o[0], std::max(o[1], o[2]));
			some |= m > BLOOM_FROM;
			w[j][i] = 1 / (1 + m);
			const float k = std::min(std::max(m - BLOOM_FROM, 0.0f), BLOOM_MOST) / std::max(m, 0.01f) * w[j][i];
			for (int h = 0; h < 3; h++) o[h] *= k;
		}
		const float all = 1 / ((w[0][0] + w[0][1]) + (w[1][0] + w[1][1]));
		for (int k = 0; k < 3; k++) out[k][x] = ((c[0][0][k] + c[0][1][k]) + (c[1][0][k] + c[1][1][k])) * all;
	}
	return some;
}
// A tile that's just been drawn: its piece of the three biggest sizes.
static void bloom_tile(int t, const AfterTile& tile)
{
	const AfterTile* from = &tile;
	if (g_soft_bloom && g_soft_tile[t]) {		// something here glows less than usual, or more: go by a copy that's that much less past white
		thread_local std::unique_ptr<AfterTile> copy; if (!copy) copy = std::make_unique<AfterTile>();
		*copy = tile; from = copy.get(); const float* soft = &g_soft[static_cast<size_t>(t) * TILE_SIZE * TILE_SIZE];
		for (int y = 0; y < TILE_SIZE; y++) for (int x = 0; x < TILE_SIZE; x++) {
			const float k = soft[y * TILE_SIZE + x]; if (k == 1) continue;
			AfterPixel& p = copy->p[y][x]; const float m = std::max(p.r, std::max(p.g, p.b)) * (tile.mark[y][x] < 0 ? BLOOM_LAMP : 1.0f);
			if (m > BLOOM_FROM) { const float less = (BLOOM_FROM + (m - BLOOM_FROM) * k) / m; p.r *= less; p.g *= less; p.b *= less; }
		}
	}
	const AfterTile& T = *from;
	const int N = TILE_SIZE / 2, x0 = t % TILES_X * N, y0 = t / TILES_X * N;
	float v[3][N][N + 4]; bool some = false;		// 8 at a time, so a little over
	for (int y = 0; y < N; y++) {
		const AfterPixel* const p[2] = { T.p[2 * y], T.p[2 * y + 1] }; const float* const mark[2] = { T.mark[2 * y], T.mark[2 * y + 1] }; float* const out[3] = { v[0][y], v[1][y], v[2][y] };
		some |= bloom_bright(p, mark, out, N + 4);
	}
	if (!some && !bl_busy[t]) return;		// it was clear, and still is
	bl_busy[t] = some;
	for (int c = 0; c < 3; c++) {
		for (int y = 0; y < N; y++) std::memcpy(bl_size[0].row(y0 + y, c) + x0, v[c][y], N * sizeof(float));
		for (int y = 0, n = N / 2; y < n; y++) for (int x = 0; x < n; x++) v[c][y][x] = ((v[c][2 * y][2 * x] + v[c][2 * y][2 * x + 1]) + (v[c][2 * y + 1][2 * x] + v[c][2 * y + 1][2 * x + 1])) * 0.25f;
		for (int y = 0, n = N / 2; y < n; y++) std::memcpy(bl_size[1].row(y0 / 2 + y, c) + x0 / 2, v[c][y], n * sizeof(float));
		for (int y = 0, n = N / 4; y < n; y++) { float* out = bl_third.row(y0 / 4 + y, c) + x0 / 4; for (int x = 0; x < n; x++) out[x] = ((v[c][2 * y][2 * x] + v[c][2 * y][2 * x + 1]) + (v[c][2 * y + 1][2 * x] + v[c][2 * y + 1][2 * x + 1])) * 0.25f; }
	}
}
// Row y of size i, from the size above.
static void bloom_halve(int i, int y)
{
	for (int c = 0; c < 3; c++) {
		const float* a = bl_size[i - 1].near_row(2 * y, c), * b = bl_size[i - 1].near_row(2 * y + 1, c); float* out = bl_size[i].row(y, c);
#ifdef ZRAY_X86
		if (g_use_simd) { bloom_halve_8(a, b, out, bl_size[i].W); continue; }
#endif
		for (int x = 0; x < bl_size[i].W; x++) out[x] = ((a[2 * x] + a[2 * x + 1]) + (b[2 * x] + b[2 * x + 1])) * 0.25f;
	}
	bl_size[i].ends(y);
}
static void bloom_blur_row(const float* const p[9], float* out, int n)
{
#ifdef ZRAY_X86
	if (g_use_simd) { bloom_blur_8(p, out, n); return; }
#endif
	for (int x = 0; x < n; x++) {
		float s = p[4][x] * BLOOM_BLUR[0];
		for (int i = 1; i < 5; i++) s += (p[4 - i][x] + p[4 + i][x]) * BLOOM_BLUR[i];
		out[x] = s;
	}
}
static void bloom_sideways(int i, int y)
{
	for (int c = 0; c < 3; c++) { const float* s = bl_size[i].row(y, c), * p[9]; for (int k = 0; k < 9; k++) p[k] = s + k - 4; bloom_blur_row(p, bl_side[i].row(y, c), bl_size[i].W); }
}
static void bloom_updown(int i, int y)
{
	for (int c = 0; c < 3; c++) { const float* p[9]; for (int k = 0; k < 9; k++) p[k] = bl_side[i].near_row(y + k - 4, c); bloom_blur_row(p, bl_size[i].row(y, c), bl_size[i].W); }
	bl_size[i].ends(y);
}
// A row of something twice as big, times k: smoothly between the four nearest. `a` is the nearer row, `b` the further.
static void bloom_grow(const float* a, const float* b, float* out, int n, float k, bool add)
{
#ifdef ZRAY_X86
	if (g_use_simd) { bloom_grow_8(a, b, out, n, k, add); return; }
#endif
	auto between = [&](int x) { return a[x] * 0.75f + b[x] * 0.25f; };
	for (int x = 0; x < n; x++) {
		const float v = (between(x >> 1) * 0.75f + between((x >> 1) + (x & 1 ? 1 : -1)) * 0.25f) * k;
		out[x] = add ? out[x] + v : v;
	}
}
static inline int further(int y) { return (y >> 1) + (y & 1 ? 1 : -1); }
static void bloom_add(int i, int y)		// size i + 1 onto size i
{
	for (int c = 0; c < 3; c++) bloom_grow(bl_size[i + 1].near_row(y >> 1, c), bl_size[i + 1].near_row(further(y), c), bl_size[i].row(y, c), bl_size[i].W, 1, true);
	bl_size[i].ends(y);
}

// ---- What the threads do, step by step. Everything in a step can be done at once and in any order.
const int BLOOM_SECOND = 20, BLOOM_BAND = 10;		// rows a thread takes at a time: of the second size; and of the biggest, twice as many on the screen

// Blur rows y0 to y1 of size i, from x0 to x1, into `out` (`stride` from row to row, and from colour to colour `rows` rows).
// Nothing but this reads the rows either side, and it only reads, so others can be at them too.
static void bloom_blur_part(int i, int y0, int y1, int x0, int x1, float* out, int stride, int rows)
{
	thread_local std::vector<float> tl_side; const int W = bl_size[i].W, n = x1 - x0, wide = ((n + 7) & ~7) + 16, high = y1 - y0 + 8;
	tl_side.resize(static_cast<size_t>(wide) * high);
	float line[SCREEN_WIDTH / 2 + 48];
	for (int c = 0; c < 3; c++) {
		int last = -1;
		for (int k = 0; k < high; k++) {
			const int y = std::min(std::max(y0 + k - 4, 0), bl_size[i].H - 1); float* to = &tl_side[static_cast<size_t>(k) * wide];
			if (y == last) { std::memcpy(to, to - wide, n * sizeof(float)); continue; }		// past the top or bottom
			last = y;
			const float* s = bl_size[i].row(y, c); const int a = std::max(x0 - 4, 0), b = std::min(x1 + 4, W);
			float* at = line + 8; for (int x = -4; x < a - x0; x++) at[x] = s[0];
			std::memcpy(at + a - x0, s + a, (b - a) * sizeof(float)); for (int x = b - x0; x < n + 12; x++) at[x] = s[W - 1];
			if (b < W) std::memset(at + b - x0, 0, (n + 12 - (b - x0)) * sizeof(float));		// only spare room
			const float* p[9]; for (int j = 0; j < 9; j++) p[j] = at + j - 4; bloom_blur_row(p, to, n);
		}
		for (int y = 0; y < y1 - y0; y++) { const float* p[9]; for (int j = 0; j < 9; j++) p[j] = &tl_side[static_cast<size_t>(y + j) * wide]; bloom_blur_row(p, out + static_cast<size_t>(c * rows + y) * stride, n); }
	}
}
static void bloom_step_small(int job)		// the four smallest, which one thread does by itself in no time; the others blur the second size
{
	if (job > 0) {
		const int y0 = (job - 1) * BLOOM_SECOND, y1 = std::min(y0 + BLOOM_SECOND, bl_size[1].H), W = bl_size[1].W;
		thread_local std::vector<float> tl; const int stride = bl_size[1].stride; tl.resize(static_cast<size_t>(stride) * 3 * BLOOM_SECOND);
		bloom_blur_part(1, y0, y1, 0, W, tl.data(), stride, BLOOM_SECOND);
		for (int c = 0; c < 3; c++) for (int y = y0; y < y1; y++) std::memcpy(bl_side[1].row(y, c), &tl[static_cast<size_t>(c * BLOOM_SECOND + y - y0) * stride], W * sizeof(float));
		return;
	}
	bl_size[2].v = bl_third.v;
	for (int y = 0; y < bl_size[2].H; y++) bl_size[2].ends(y);
	for (int i = 3; i < BLOOM_SIZES; i++) for (int y = 0; y < bl_size[i].H; y++) bloom_halve(i, y);
	for (int i = 2; i < BLOOM_SIZES; i++) { for (int y = 0; y < bl_size[i].H; y++) bloom_sideways(i, y); for (int y = 0; y < bl_size[i].H; y++) bloom_updown(i, y); }
	for (int i = BLOOM_SIZES - 2; i >= 2; i--) for (int y = 0; y < bl_size[i].H; y++) bloom_add(i, y);
}

// ---- The end of the after-stage: onto the screen, with the glow (if any) on top. Lamps stay as they are.
static inline void after_put(ScreenPixel& to, const AfterPixel& p, float mark, float r, float g, float b)
{
	Colour<float> c = { 0, p.b, p.g, p.r };
	if (mark > -1) { const float k = 1 + std::min(mark, 0.0f); c.r += r * k; c.g += g * k; c.b += b * k; tone_over(c, std::max(mark, 0.0f)); }		// (between -1 and 0: a lamp that's out of focus, see focus.h)
	to.fromFloatC(c);
}
#ifdef ZRAY_X86
ZRAY_HALF static void after_show_8(const AfterEight* p, const float* const glow[3], ScreenPixel* to, int n)
{
	const __m256 zero = _mm256_setzero_ps(), knee = _mm256_set1_ps(TONE_KNEE), k = _mm256_set1_ps(255.0f); const __m256i byte = _mm256_set1_epi32(255);
	for (int x = 0; x < n; x += 8, p++) {
		auto get = [&](const uint16_t* h) ZRAY_HALF { return _mm256_cvtph_ps(_mm_load_si128(reinterpret_cast<const __m128i*>(h))); };
		__m256 r = get(p->r), g = get(p->g), b = get(p->b); const __m256 mark = get(p->mark), plain = _mm256_cmp_ps(mark, _mm256_set1_ps(-1), _CMP_GT_OQ); const __m256 share = _mm256_and_ps(plain, _mm256_add_ps(_mm256_set1_ps(1), _mm256_min_ps(mark, zero)));
		const __m256 r0 = r, g0 = g, b0 = b;
		r = _mm256_add_ps(r, _mm256_mul_ps(_mm256_loadu_ps(glow[0] + x), share)); g = _mm256_add_ps(g, _mm256_mul_ps(_mm256_loadu_ps(glow[1] + x), share)); b = _mm256_add_ps(b, _mm256_mul_ps(_mm256_loadu_ps(glow[2] + x), share));
		auto whole = [&](__m256 v) ZRAY_FN { return _mm256_and_si256(_mm256_cvttps_epi32(_mm256_mul_ps(v, k)), byte); };
		_mm256_storeu_si256(reinterpret_cast<__m256i*>(to + x), _mm256_or_si256(_mm256_or_si256(whole(b), _mm256_slli_epi32(whole(g), 8)), _mm256_or_si256(_mm256_slli_epi32(whole(r), 16), _mm256_set1_epi32(static_cast<int>(0xFF000000u)))));
		// The few that are nearly white, or past it, are rolled off one at a time.
		int bright = _mm256_movemask_ps(_mm256_and_ps(plain, _mm256_cmp_ps(_mm256_max_ps(r, _mm256_max_ps(g, b)), knee, _CMP_GT_OQ)));
		if (!bright) continue;
		alignas(32) float q[4][8]; _mm256_store_ps(q[0], r0); _mm256_store_ps(q[1], g0); _mm256_store_ps(q[2], b0); _mm256_store_ps(q[3], mark);
		for (int i = 0; bright; i++, bright >>= 1) if (bright & 1) after_put(to[x + i], { q[0][i], q[1][i], q[2][i], 0 }, q[3][i], glow[0][x + i], glow[1][x + i], glow[2][x + i]);
	}
}
#endif
// A band of the screen: all that's left to do for it.
static void after_step_show(int job)
{
	const int H0 = bl_size[0].H, H1 = bl_size[1].H, W0 = bl_size[0].W, W1 = bl_size[1].W;
	const int y0 = job * BLOOM_BAND, y1 = std::min(y0 + BLOOM_BAND, H0), a0 = std::max(y0 - 1, 0), b0 = std::min(y1 + 1, H0);		// of the biggest size: a row more on both sides, to go between them
	const int a1 = std::max((a0 >> 1) - 1, 0), b1 = std::min(((b0 - 1) >> 1) + 2, H1);				// of the second
	const int R0 = BLOOM_BAND + 2, R1 = BLOOM_BAND / 2 + 4, S0 = SCREEN_WIDTH / 2 + 48, S1 = SCREEN_WIDTH / 4 + 48;
	alignas(32) float first[3][R0][S0], second[3][R1][S1], glow[3][SCREEN_WIDTH + 32];
	auto ends = [](float* p, int W) { for (int i = 1; i <= 8; i++) { p[-i] = p[0]; p[W - 1 + i] = p[W - 1]; } };
	for (int c = 0; c < 3; c++) for (int y = a1; y < b1; y++) {
		float* p = second[c][y - a1] + 8; std::memcpy(p, bl_side[1].row(y, c), W1 * sizeof(float));
		bloom_grow(bl_size[2].near_row(y >> 1, c), bl_size[2].near_row(further(y), c), p, W1, 1, true); ends(p, W1);
	}
	// Where is there anything to blur? A blur reaches 4 pixels, so not past the next tile.
	const int N = TILE_SIZE / 2; int x0 = TILES_X, x1 = -1;
	for (int ty = std::max(a0 - 4, 0) / N; ty <= std::min((b0 + 3) / N, TILES_Y - 1); ty++) for (int tx = 0; tx < TILES_X; tx++) if (bl_busy[static_cast<size_t>(ty) * TILES_X + tx]) { x0 = std::min(x0, tx); x1 = std::max(x1, tx); }
	const bool some = x1 >= 0;
	if (some) { x0 = std::max(x0 * N - 8, 0) & ~7; x1 = std::min((x1 + 1) * N + 8, W0); }
	for (int c = 0; c < 3; c++) for (int y = 0; y < b0 - a0; y++) std::memset(first[c][y], 0, sizeof(first[c][y]));
	if (some) bloom_blur_part(0, a0, b0, x0, x1, first[0][0] + 8 + x0, S0, R0);
	for (int c = 0; c < 3; c++) for (int y = a0; y < b0; y++) {
		float* p = first[c][y - a0] + 8;
		if (some) std::memset(p + x1, 0, (S0 - 8 - x1) * sizeof(float));		// 8 at a time goes a little over
		const int far_ = std::min(std::max(further(y), 0), H1 - 1);
		bloom_grow(second[c][(y >> 1) - a1] + 8, second[c][far_ - a1] + 8, p, W0, 1, true); ends(p, W0);
	}
	for (int y = 2 * y0; y < std::min(2 * y1, SCREEN_HEIGHT); y++) {
		const int near_ = (y >> 1) - a0, far_ = std::min(std::max(further(y), 0), H0 - 1) - a0;
		for (int c = 0; c < 3; c++) bloom_grow(first[c][near_] + 8, first[c][far_] + 8, glow[c], SCREEN_WIDTH, gro_bloom * BLOOM_GAIN, false);
		const AfterEight* p = &g_after[static_cast<size_t>(y) * (SCREEN_WIDTH / 8)]; ScreenPixel* to = g_pixels + static_cast<size_t>(y) * SCREEN_WIDTH;
#ifdef ZRAY_X86
		if (g_use_simd) { const float* const gl[3] = { glow[0], glow[1], glow[2] }; after_show_8(p, gl, to, SCREEN_WIDTH); continue; }
#endif
		for (int x = 0; x < SCREEN_WIDTH; x++) { const AfterEight& e = p[x >> 3]; const int i = x & 7; after_put(to[x], { from_half(e.r[i]), from_half(e.g[i]), from_half(e.b[i]), 0 }, from_half(e.mark[i]), glow[0][x], glow[1][x], glow[2][x]); }
	}
}

// ---- What each tile does once it's drawn, when there's something to do afterwards: called straight after its last pixel.
#ifdef ZRAY_X86
ZRAY_HALF static void after_store_8(const AfterPixel* p, const float* mark, AfterEight* to, int n)
{
	for (int x = 0; x < n; x += 8, to++) {
		__m256 r, g, b; after_load8(p + x, r, g, b);
		auto put = [](uint16_t* h, __m256 v) ZRAY_HALF { _mm_store_si128(reinterpret_cast<__m128i*>(h), _mm256_cvtps_ph(v, _MM_FROUND_TO_NEAREST_INT)); };
		put(to->r, r); put(to->g, g); put(to->b, b); put(to->mark, _mm256_loadu_ps(mark + x));
	}
}
#endif
extern bool gro_rough; static bool rough_has(int t);
extern bool gro_focus; static void focus_note(int t, const AfterTile& T); static void focus_take(int t, const AfterTile& T); static void focus_tile(int t); static void focus_plan();		// see focus.h
static void after_done(int t, const AfterTile& T) { if (gro_focus) focus_take(t, T); else bloom_tile(t, T); }		// a tile's colours are final
static void after_tile(int t, const AfterTile& T)
{
	for (int y = 0; y < TILE_SIZE; y++) {
		AfterEight* to = &g_after[(static_cast<size_t>(t / TILES_X * TILE_SIZE + y) * SCREEN_WIDTH + t % TILES_X * TILE_SIZE) / 8];
#ifdef ZRAY_X86
		if (g_use_simd) { after_store_8(T.p[y], T.mark[y], to, TILE_SIZE); continue; }
#endif
		for (int x = 0; x < TILE_SIZE; x++) { const AfterPixel& p = T.p[y][x]; AfterEight& e = to[x >> 3]; const int i = x & 7; e.r[i] = to_half(p.r); e.g[i] = to_half(p.g); e.b[i] = to_half(p.b); e.mark[i] = to_half(T.mark[y][x]); }
	}
	if (gro_focus) focus_note(t, T);
	if (!gro_rough || !rough_has(t)) after_done(t, T);		// (else once its reflections are in)
}

// Set up this frame's steps. Called between frames.
static bool rough_seen(); static void rough_plan(); extern bool gro_rough, g_option_focus; extern float g_focus_aperture;		// see rough.h
static void after_plan()
{
	g_after_steps.clear();
	gro_rough = rough_seen();
	gro_focus = g_option_focus && g_focus_aperture > 0 && g_use_simd && g_option_lighting;
	if (gro_bloom <= 0 && !gro_rough && !gro_focus) return;		// nothing to do afterwards: the tiles go straight to the screen
	if (g_after.empty()) g_after.resize(gro_screen_len / 8);
	bloom_setup();
	if (gro_rough) rough_plan();
	if (gro_focus) { focus_plan(); g_after_steps.push_back({ TILES_X * TILES_Y, focus_tile }); }
	for (const AfterStep& s : { AfterStep{ 1 + (bl_size[1].H + BLOOM_SECOND - 1) / BLOOM_SECOND, bloom_step_small }, { (bl_size[0].H + BLOOM_BAND - 1) / BLOOM_BAND, after_step_show } }) g_after_steps.push_back(s);
}
