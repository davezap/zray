#pragma once
// ---- Bloom --------------------------------------------------------------------------------------------------------
// A real lens and a real eye spill a little of anything very bright over what's round it. That's most of what tells you
// a lamp is a lamp and not white paint, as a screen can't get any brighter than white.
//
// This is part of the after-stage (see "The after-stage" in engine.cpp): it starts once every tile is drawn.
//  1. A half-size picture of just what's brighter than white.
//  2. Halved five more times. Each of the six is blurred by the same few pixels, which on the smallest is a big part of
//     the screen, so together they give a tight glow with a wide, faint one round it.
//  3. Added together again from the smallest up, and the sum is laid over the picture, which only then goes to the screen.
// Nothing is kept from one frame to the next, and nothing depends on which thread does what.
//
// The pictures are kept as rows of red, rows of green and rows of blue, with 8 spare numbers at both ends of each row that
// repeat the end one. So blurring sideways and up-and-down are the same sum, and 8 pixels are done at once with no edges to mind.
// The plain loops are for processors without AVX2. They do the same sums in the same order.

const float BLOOM_FROM = 1.0f;		// what counts as too bright for the screen: white
const float BLOOM_MOST = 4.0f;		// one pixel can't give more than this, or the sun would drown everything
const float BLOOM_LAMP = 3.0f;		// a lamp is drawn in its own colour, never past white: for its glow it's this much brighter
const float BLOOM_GAIN = 0.2f;		// how much of the sum is added at strength 1
const float BLOOM_BLUR[5] = { 0.227f, 0.1946f, 0.1216f, 0.054f, 0.0162f };	// a bell curve, from the middle outwards
const int BLOOM_SIZES = 6, BLOOM_ROWS = 8;		// how many sizes; how many rows a thread takes at a time

struct BloomPicture {
	int W = 0, H = 0, stride = 0;
	std::vector<float> v;
	void size(int w, int h) { W = w; H = h; stride = ((w + 15) & ~15) + 16; v.assign(static_cast<size_t>(stride) * 3 * h, 0.0f); }
	float* row(int y, int c) { return v.data() + (static_cast<size_t>(y) * 3 + c) * stride + 8; }
	const float* near_row(int y, int c) { return row(std::min(std::max(y, 0), H - 1), c); }
	void ends(int y) { for (int c = 0; c < 3; c++) { float* p = row(y, c); for (int i = 1; i <= 8; i++) { p[-i] = p[0]; p[W - 1 + i] = p[W - 1]; } } }
	int jobs() const { return (H + BLOOM_ROWS - 1) / BLOOM_ROWS; }
};
static BloomPicture bl_size[BLOOM_SIZES], bl_side[BLOOM_SIZES];		// each size, and the same blurred sideways only

static void bloom_setup()
{
	if (bl_size[0].W) return;
	for (int i = 0, w = (SCREEN_WIDTH + 1) / 2, h = (SCREEN_HEIGHT + 1) / 2; i < BLOOM_SIZES; i++, w = (w + 1) / 2, h = (h + 1) / 2) { bl_size[i].size(w, h); bl_side[i].size(w, h); }
}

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

ZRAY_FN static void bloom_bright_8(const AfterPixel* const p[2], const float* const mark[2], float* const out[3], int n)
{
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
		const __m256 all = _mm256_div_ps(one, _mm256_add_ps(pairs(w[0][0], w[0][1]), pairs(w[1][0], w[1][1])));
		for (int k = 0; k < 3; k++) _mm256_storeu_ps(out[k] + x, _mm256_mul_ps(_mm256_add_ps(pairs(c[0][0][k], c[0][1][k]), pairs(c[1][0][k], c[1][1][k])), all));
	}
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
// that comes and goes as you move doesn't make the glow flicker.
static void bloom_bright(int y)
{
	const int y0 = std::min(2 * y, SCREEN_HEIGHT - 1), y1 = std::min(2 * y + 1, SCREEN_HEIGHT - 1), n = bl_size[0].W;
	const AfterPixel* const p[2] = { &g_after[static_cast<size_t>(y0) * SCREEN_WIDTH], &g_after[static_cast<size_t>(y1) * SCREEN_WIDTH] };
	const float* const mark[2] = { &g_after_mark[static_cast<size_t>(y0) * SCREEN_WIDTH], &g_after_mark[static_cast<size_t>(y1) * SCREEN_WIDTH] };
	float* const out[3] = { bl_size[0].row(y, 0), bl_size[0].row(y, 1), bl_size[0].row(y, 2) };
	int x = 0;
#ifdef ZRAY_X86
	if (g_use_simd) { x = SCREEN_WIDTH / 16 * 8; bloom_bright_8(p, mark, out, x); }
#endif
	for (; x < n; x++) {
		float c[2][2][3], w[2][2];
		for (int j = 0; j < 2; j++) for (int i = 0; i < 2; i++) {
			const int at = std::min(2 * x + i, SCREEN_WIDTH - 1); const AfterPixel& q = p[j][at];
			const float in[3] = { q.r, q.g, q.b }, up = mark[j][at] < 0 ? BLOOM_LAMP : 1.0f; float* o = c[j][i];
			for (int k = 0; k < 3; k++) o[k] = (in[k] > 0 ? std::min(in[k], 10000.0f) : 0.0f) * up;		// "not a number" would spread over the whole screen: it's 0 here
			const float m = std::max(o[0], std::max(o[1], o[2]));
			w[j][i] = 1 / (1 + m);
			const float k = std::min(std::max(m - BLOOM_FROM, 0.0f), BLOOM_MOST) / std::max(m, 0.01f) * w[j][i];
			for (int h = 0; h < 3; h++) o[h] *= k;
		}
		const float all = 1 / ((w[0][0] + w[0][1]) + (w[1][0] + w[1][1]));
		for (int k = 0; k < 3; k++) out[k][x] = ((c[0][0][k] + c[0][1][k]) + (c[1][0][k] + c[1][1][k])) * all;
	}
	bl_size[0].ends(y);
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
// Row y of something twice as big as size i, times k: smoothly between the four nearest.
static void bloom_grow(int i, int y, int c, float* out, int n, float k, bool add)
{
	const float* a = bl_size[i].near_row(y >> 1, c), * b = bl_size[i].near_row((y >> 1) + (y & 1 ? 1 : -1), c);
#ifdef ZRAY_X86
	if (g_use_simd) { bloom_grow_8(a, b, out, n, k, add); return; }
#endif
	auto between = [&](int x) { return a[x] * 0.75f + b[x] * 0.25f; };
	for (int x = 0; x < n; x++) {
		const float v = (between(x >> 1) * 0.75f + between((x >> 1) + (x & 1 ? 1 : -1)) * 0.25f) * k;
		out[x] = add ? out[x] + v : v;
	}
}
static void bloom_add(int i, int y)		// size i + 1 onto size i
{
	for (int c = 0; c < 3; c++) bloom_grow(i + 1, y, c, bl_size[i].row(y, c), bl_size[i].W, 1, true);
	bl_size[i].ends(y);
}

// ---- What the threads do, step by step. Everything in a step can be done at once and in any order.
static inline void rows(int job, int H, void (*one)(int i, int y), int i) { for (int y = job * BLOOM_ROWS; y < std::min((job + 1) * BLOOM_ROWS, H); y++) one(i, y); }
static void bloom_step_bright(int job) { for (int y = job * BLOOM_ROWS; y < std::min((job + 1) * BLOOM_ROWS, bl_size[0].H); y++) bloom_bright(y); }
static void bloom_step_halve(int job)		// the second size; and start on the first
{
	const int a = bl_size[1].jobs();
	if (job < a) rows(job, bl_size[1].H, bloom_halve, 1); else rows(job - a, bl_size[0].H, bloom_sideways, 0);
}
static void bloom_step_blur(int job)		// the four smallest, which one thread does by itself in no time; and finish the first
{
	const int b = bl_size[1].jobs();
	if (job == 0) {
		for (int i = 2; i < BLOOM_SIZES; i++) for (int y = 0; y < bl_size[i].H; y++) bloom_halve(i, y);
		for (int i = 2; i < BLOOM_SIZES; i++) { for (int y = 0; y < bl_size[i].H; y++) bloom_sideways(i, y); for (int y = 0; y < bl_size[i].H; y++) bloom_updown(i, y); }
		for (int i = BLOOM_SIZES - 2; i >= 2; i--) for (int y = 0; y < bl_size[i].H; y++) bloom_add(i, y);
	}
	else if (job <= b) rows(job - 1, bl_size[1].H, bloom_sideways, 1);
	else rows(job - 1 - b, bl_size[0].H, bloom_updown, 0);
}
static void bloom_step_second(int job) { rows(job, bl_size[1].H, bloom_updown, 1); rows(job, bl_size[1].H, bloom_add, 1); }
static void bloom_step_first(int job) { rows(job, bl_size[0].H, bloom_add, 0); }

// ---- The end of the after-stage: onto the screen, with the glow (if any) on top. Lamps stay as they are.
static inline void after_put(ScreenPixel& to, const AfterPixel& p, float mark, float r, float g, float b)
{
	Colour<float> c = { 0, p.b, p.g, p.r };
	if (mark >= 0) { c.r += r; c.g += g; c.b += b; tone_over(c, mark); }
	to.fromFloatC(c);
}
#ifdef ZRAY_X86
ZRAY_FN static void after_show_8(const AfterPixel* p, const float* mark, const float* const glow[3], ScreenPixel* to, int n)
{
	const __m256 zero = _mm256_setzero_ps(), knee = _mm256_set1_ps(TONE_KNEE), k = _mm256_set1_ps(255.0f); const __m256i byte = _mm256_set1_epi32(255);
	for (int x = 0; x < n; x += 8) {
		__m256 r, g, b; after_load8(p + x, r, g, b);
		const __m256 plain = _mm256_cmp_ps(_mm256_loadu_ps(mark + x), zero, _CMP_GE_OQ);
		r = _mm256_add_ps(r, _mm256_and_ps(_mm256_loadu_ps(glow[0] + x), plain)); g = _mm256_add_ps(g, _mm256_and_ps(_mm256_loadu_ps(glow[1] + x), plain)); b = _mm256_add_ps(b, _mm256_and_ps(_mm256_loadu_ps(glow[2] + x), plain));
		auto whole = [&](__m256 v) ZRAY_FN { return _mm256_and_si256(_mm256_cvttps_epi32(_mm256_mul_ps(v, k)), byte); };
		_mm256_storeu_si256(reinterpret_cast<__m256i*>(to + x), _mm256_or_si256(_mm256_or_si256(whole(b), _mm256_slli_epi32(whole(g), 8)), _mm256_or_si256(_mm256_slli_epi32(whole(r), 16), _mm256_set1_epi32(static_cast<int>(0xFF000000u)))));
		// The few that are nearly white, or past it, are rolled off one at a time.
		int bright = _mm256_movemask_ps(_mm256_and_ps(plain, _mm256_cmp_ps(_mm256_max_ps(r, _mm256_max_ps(g, b)), knee, _CMP_GT_OQ)));
		for (int i = 0; bright; i++, bright >>= 1) if (bright & 1) after_put(to[x + i], p[x + i], mark[x + i], glow[0][x + i], glow[1][x + i], glow[2][x + i]);
	}
}
#endif
static void after_step_show(int job)
{
	alignas(32) float glow[3][SCREEN_WIDTH + 32];
	for (int y = job * BLOOM_ROWS; y < std::min((job + 1) * BLOOM_ROWS, SCREEN_HEIGHT); y++) {
		const size_t at = static_cast<size_t>(y) * SCREEN_WIDTH;
		for (int c = 0; c < 3; c++) bloom_grow(0, y, c, glow[c], SCREEN_WIDTH, gro_bloom * BLOOM_GAIN, false);
		int x = 0;
#ifdef ZRAY_X86
		if (g_use_simd) { const float* const gl[3] = { glow[0], glow[1], glow[2] }; x = SCREEN_WIDTH / 8 * 8; after_show_8(&g_after[at], &g_after_mark[at], gl, g_pixels + at, x); }
#endif
		for (; x < SCREEN_WIDTH; x++) after_put(g_pixels[at + x], g_after[at + x], g_after_mark[at + x], glow[0][x], glow[1][x], glow[2][x]);
	}
}

// Set up this frame's steps. Called between frames.
static void after_plan()
{
	g_after_steps.clear();
	if (gro_bloom <= 0) return;		// nothing to do afterwards: the tiles go straight to the screen
	if (g_after.empty()) { g_after.resize(gro_screen_len); g_after_mark.resize(gro_screen_len); }
	bloom_setup();
	const int a = bl_size[0].jobs(), b = bl_size[1].jobs();
	g_after_steps = { { a, bloom_step_bright }, { b + a, bloom_step_halve }, { 1 + b + a, bloom_step_blur }, { b, bloom_step_second }, { a, bloom_step_first }, { (SCREEN_HEIGHT + BLOOM_ROWS - 1) / BLOOM_ROWS, after_step_show } };
}
