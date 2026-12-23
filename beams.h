#pragma once
// ---- Sunbeams ----
// Walls and balls cut exact shadows out of the fog (see fog_light). A tree has thousands of leaves, and the land thousands of
// triangles, so for those there's a picture from the sun's side instead: how near to the sun the first thing is. A point in the
// air is in shade if it's further from the sun than that. Rays go through the picture in steps. The steps are always the same
// distances from the eye, and the first and last count for as much of them as the ray covers, so nothing jumps as you move.
// Only the sun moving makes the pictures afresh. Included by engine.cpp, after the vector helpers.

struct BeamMap {
	static constexpr int N = 512;
	Vec3 c, u, v, sun; float half = 0, highest = 0;		// a square, 2 * half wide, facing the sun; `highest`: nothing's nearer to the sun
	std::vector<float> top;

	// hit(o, r) = how far along r the first thing is, or 0 for nothing
	template<class Hit> void make(const Vec3& centre, float size, const Vec3& to_sun, const Hit& hit)
	{
		const float UP = 4000;		// from well above everything
		c = centre; half = size; sun = to_sun; u = Vec3{ 0,1,0 }.cross_product(sun).unitary(); v = sun.cross_product(u); top.assign(N * N, -1e30f);
		std::atomic<int> next{ 0 }; std::vector<std::thread> w;
		auto rows = [&] { for (int y; (y = next++) < N;) for (int x = 0; x < N; x++) {
			const Vec3 o = c + u * (((x + 0.5f) / N * 2 - 1) * half) + v * (((y + 0.5f) / N * 2 - 1) * half) + sun * UP;
			if (const float d = hit(o, sun * -1.0f); d > 0) top[y * N + x] = UP - d;
		} };
		for (unsigned q = std::max(std::thread::hardware_concurrency(), 1u); q > 1; q--) w.emplace_back(rows);
		rows();
		for (auto& q : w) q.join();
		highest = *std::max_element(top.begin(), top.end());
	}

	struct Line { float x, y, h, dx, dy, dh; };		// a ray as the picture sees it: across and down in dots, and towards the sun
	Line line(const Vec3& o, const Vec3& r) const
	{
		const Vec3 q = o - c; const float k = N / (2 * half);
		return { q.dot(u) * k + N / 2 - 0.5f, q.dot(v) * k + N / 2 - 0.5f, q.dot(sun), r.dot(u) * k, r.dot(v) * k, r.dot(sun) };
	}
	// The part of a..b that's over the picture. False if none is.
	static bool over(const Line& L, float& a, float& b)
	{
		for (int e = 0; e < 2; e++) {
			const float s = e ? L.y : L.x, d = e ? L.dy : L.dx;
			if (std::fabs(d) < 1e-7f) { if (s < 0 || s > N - 2) return false; continue; }
			float m = -s / d, n = (N - 2 - s) / d; if (m > n) std::swap(m, n);
			a = std::max(a, m); b = std::min(b, n);
		}
		return a < b;
	}
	// How much of a..b is in shade
	float shade(const Line& L, float a, float b, float step) const
	{
		if (L.dh > 1e-6f) b = std::min(b, (highest - L.h) / L.dh); else if (L.dh < -1e-6f) a = std::max(a, (highest - L.h) / L.dh); else if (L.h > highest) return 0;
		if (a >= b) return 0;
		const int from = static_cast<int>(a / step), to = static_cast<int>(b / step);
#ifdef ZRAY_SIMD
		if (g_use_simd) return shade_simd(L, a, b, step, from, to);
#endif
		float sum = 0;
		for (int i = from; i <= to; i++) {
			const float lo = std::max(a, i * step), hi = std::min(b, (i + 1) * step), t = (lo + hi) * 0.5f;
			if (hi <= lo) continue;
			const float x = std::min(std::max(L.x + L.dx * t, 0.0f), N - 2.0f), y = std::min(std::max(L.y + L.dy * t, 0.0f), N - 2.0f), h = L.h + L.dh * t;
			const int px = static_cast<int>(x), py = static_cast<int>(y); const float fx = x - px, fy = y - py; const float* p = &top[py * N + px];
			sum += (hi - lo) * (((p[0] > h) * (1 - fx) + (p[1] > h) * fx) * (1 - fy) + ((p[N] > h) * (1 - fx) + (p[N + 1] > h) * fx) * fy);
		}
		return sum;
	}
#ifdef ZRAY_SIMD
	ZRAY_FN static vf dots(const float* p, vf at)
	{
#if ZRAY_SIMD == 16
		return _mm512_i32gather_ps(_mm512_cvtps_epi32(at), p, 4);
#else
		return _mm256_i32gather_ps(p, _mm256_cvtps_epi32(at), 4);
#endif
	}
	ZRAY_FN float shade_simd(const Line& L, float a, float b, float step, int from, int to) const
	{
		alignas(64) static const float COUNT[16] = { 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15 };
		const vf zero = vset(0.0f), one = vset(1.0f), last = vset(N - 2.0f), s = vset(step), va = vset(a), vb = vset(b), half_ = vset(0.5f), wide = vset(static_cast<float>(N));
		const float* p = top.data(); vf sum = zero;
		for (int i = from; i <= to; i += ZRAY_SIMD) {
			const vf k = vadd(vset(static_cast<float>(i)), vld(COUNT)), lo = vmax(va, vmul(k, s)), hi = vmin(vb, vmul(vadd(k, one), s)), t = vmul(vadd(lo, hi), half_), w = vmax(vsub(hi, lo), zero);
			const vf x = vmin(vmax(vadd(vset(L.x), vmul(vset(L.dx), t)), zero), last), y = vmin(vmax(vadd(vset(L.y), vmul(vset(L.dy), t)), zero), last), h = vadd(vset(L.h), vmul(vset(L.dh), t));
			const vf px = vfloor(x), py = vfloor(y), fx = vsub(x, px), fy = vsub(y, py), gx = vsub(one, fx), gy = vsub(one, fy), at = vadd(vmul(py, wide), px);
			const vf q0 = vpick(vgt(dots(p, at), h), gx, zero), q1 = vpick(vgt(dots(p + 1, at), h), fx, zero), q2 = vpick(vgt(dots(p + N, at), h), gx, zero), q3 = vpick(vgt(dots(p + N + 1, at), h), fx, zero);
			sum = vadd(sum, vmul(w, vadd(vmul(vadd(q0, q1), gy), vmul(vadd(q2, q3), fy))));
		}
		float all[ZRAY_SIMD], total = 0; vst(all, sum); for (float q : all) total += q;
		return total;
	}
#endif
};

// Fine for the tree and whatever land is round it, coarse for the rest of the land.
struct Beams {
	BeamMap tree, land; bool has_tree = true, turn = false;		// has_tree: until it's known there isn't one
	float share = 0;			// this frame: 0 = no beams, 1 = all of it. In between, the sun is nearly down
	float glare = 0;			// and how much more light the mist sends on than back: 0 = the same every way
	static constexpr float FAR_ = 3000, TREE_STEP = 6, LAND_STEP = 30;		// FAR_: how much of the air in front of the sky counts

	float shade(const Vec3& o, const Vec3& r, float a, float b) const		// how much of a..b is in shade
	{
		b = std::min(b, FAR_);
		if (a >= b) return 0;
		float sum = 0, p = b, q = b;		// p..q: over the tree's picture, which has the land in it too
		if (tree.half > 0) { const BeamMap::Line L = tree.line(o, r); float x = a, y = b; if (BeamMap::over(L, x, y)) { p = x; q = y; sum = tree.shade(L, p, q, TREE_STEP); } }
		if (land.half > 0) {
			const BeamMap::Line L = land.line(o, r); float x = a, y = b;
			if (BeamMap::over(L, x, y)) { if (x < std::min(y, p)) sum += land.shade(L, x, std::min(y, p), LAND_STEP); if (std::max(x, q) < y) sum += land.shade(L, std::max(x, q), y, LAND_STEP); }
		}
		return sum * share;
	}
	// How bright mist is seen along r. Over all directions it comes to 1. (Henyey and Greenstein's formula.)
	float towards(const Vec3& r, const Vec3& sun) const { const float q = 1 + glare * glare - 2 * glare * r.dot(sun); return (1 - glare * glare) / (q * std::sqrt(q)); }
};
