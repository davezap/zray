#pragma once
// ---- The planetarium's dome ---------------------------------------------------------------------------
// A huge sphere seen from inside, showing a night sky: the Milky Way with its dust lanes and glowing core, stars of
// many colours and brightnesses, a few galaxies and nebulae. The sky never changes, so it's worked out once at the
// start into a cube of six pictures, and a ray that hits the dome just looks it up.
//
// The dome isn't one of the world's objects: it's only ever seen from inside (from outside, the far side shows, as
// the back of a one-sided wall would), it casts no shadows and takes no light. A doorway is a hole in it: a ray that
// hits the dome inside the hole goes on to whatever is beyond. There's one each side, the way through.
#include <vector>
#include <cmath>
#include <cstdint>
#include <thread>
#include <algorithm>
#include "z_types.h"

struct Dome {
	bool on = false;			// there is one in this world
	Vec3 c = { 0,0,0 }; float R = 0;
	int room = -1;				// the room it's in: it's only tested while that room can be seen
	float hole[4] = { 0,0,0,0 };	// the doorways: z0, z1, y0, y1, on the sides of the dome facing +x and -x (a way straight through)
	float bright = 1;
	static constexpr int N = 1024;	// each face of the cube
	std::vector<uint16_t> sky;		// 6 faces, N x N, r g b, in 1/4096ths

	// Does a ray from o along r (unit) hit the inside of the dome nearer than R? Then R becomes that distance.
	inline bool hit(const Vec3& o, const Vec3& r, float& Rmax) const
	{
		const Vec3 L = c - o;
		const float b = r.dot(L), disc = b * b - (L.dot(L) - R * R);
		if (disc < 0) return false;
		const float t = b + std::sqrt(disc);		// the far side: from inside, the only side
		if (t <= 0.01f || t >= Rmax) return false;
		const Vec3 p = o + r * t;
		if (p.z > hole[0] && p.z < hole[1] && p.y > hole[2] && p.y < hole[3]) return false;	// a doorway
		Rmax = t;
		return true;
	}

	// The sky in direction d (unit), from the cube.
	inline Colour<float> look(const Vec3& d) const
	{
		int f; float u, v;
		to_face(d, f, u, v);
		const float x = std::min(std::max(u * N - 0.5f, 0.0f), N - 1.001f), y = std::min(std::max(v * N - 0.5f, 0.0f), N - 1.001f);
		const int x0 = static_cast<int>(x), y0 = static_cast<int>(y);
		const float fx = x - x0, fy = y - y0;
		const uint16_t* p = &sky[((static_cast<size_t>(f) * N + y0) * N + x0) * 3];
		const size_t row = static_cast<size_t>(N) * 3;
		Colour<float> out = { 0,0,0,0 };
		const float k = bright / 4096.0f;
		float* ch[3] = { &out.r, &out.g, &out.b };
		for (int i = 0; i < 3; i++) {
			const float a = p[i] + (p[i + 3] - p[i]) * fx, b = p[row + i] + (p[row + i + 3] - p[row + i]) * fx;
			*ch[i] = (a + (b - a) * fy) * k;
		}
		return out;
	}

	static inline void to_face(const Vec3& d, int& f, float& u, float& v)
	{
		const float ax = std::fabs(d.x), ay = std::fabs(d.y), az = std::fabs(d.z);
		float m, a, b;
		if (ax >= ay && ax >= az) { f = d.x > 0 ? 0 : 1; m = ax; a = d.x > 0 ? -d.z : d.z; b = d.y; }
		else if (ay >= az) { f = d.y > 0 ? 2 : 3; m = ay; a = d.x; b = d.y > 0 ? d.z : -d.z; }
		else { f = d.z > 0 ? 4 : 5; m = az; a = d.z > 0 ? d.x : -d.x; b = d.y; }
		u = 0.5f * (a / m + 1); v = 0.5f * (b / m + 1);
	}
	static inline Vec3 from_face(int f, float u, float v)
	{
		const float a = 2 * u - 1, b = 2 * v - 1;
		Vec3 d;
		switch (f) {
		case 0: d = { 1, b, -a }; break;
		case 1: d = { -1, b, a }; break;
		case 2: d = { a, 1, b }; break;
		case 3: d = { a, -1, -b }; break;
		case 4: d = { a, b, 1 }; break;
		default: d = { -a, b, -1 }; break;
		}
		return d.unitary();
	}

	// ---- Making the sky -----------------------------------------------------------------------------
	static inline uint32_t hash3(int x, int y, int z, uint32_t seed)
	{
		uint32_t h = static_cast<uint32_t>(x) * 73856093u ^ static_cast<uint32_t>(y) * 19349663u ^ static_cast<uint32_t>(z) * 83492791u ^ seed * 2654435761u;
		h ^= h >> 13; h *= 0x5bd1e995u; h ^= h >> 15; return h;
	}
	static inline float rnd(uint32_t h) { return (h & 0xFFFFFF) / 16777216.0f; }
	static float noise(const Vec3& p, uint32_t seed)		// smooth value noise in 3D
	{
		const int X = static_cast<int>(std::floor(p.x)), Y = static_cast<int>(std::floor(p.y)), Z = static_cast<int>(std::floor(p.z));
		const float fx = p.x - X, fy = p.y - Y, fz = p.z - Z;
		const float sx = fx * fx * (3 - 2 * fx), sy = fy * fy * (3 - 2 * fy), sz = fz * fz * (3 - 2 * fz);
		float v[8];
		for (int k = 0; k < 8; k++) v[k] = rnd(hash3(X + (k & 1), Y + (k >> 1 & 1), Z + (k >> 2), seed));
		const float a = v[0] + (v[1] - v[0]) * sx, b = v[2] + (v[3] - v[2]) * sx, cc = v[4] + (v[5] - v[4]) * sx, dd = v[6] + (v[7] - v[6]) * sx;
		const float e = a + (b - a) * sy, g = cc + (dd - cc) * sy;
		return e + (g - e) * sz;
	}
	static float fbm(Vec3 p, int octaves, uint32_t seed)
	{
		float s = 0, amp = 0.5f, total = 0;
		for (int k = 0; k < octaves; k++) { s += amp * noise(p, seed + k); total += amp; p = p * 2.03f; amp *= 0.5f; }
		return s / total;
	}
	static Colour<float> star_colour(float t)		// t 0..1: red dwarfs to blue giants
	{
		static const float C[5][3] = { { 1.0f, 0.62f, 0.45f }, { 1.0f, 0.82f, 0.65f }, { 1.0f, 0.97f, 0.92f }, { 0.85f, 0.9f, 1.0f }, { 0.66f, 0.76f, 1.0f } };
		const float x = std::min(std::max(t, 0.0f), 0.999f) * 4; const int i = static_cast<int>(x); const float f = x - i;
		return { 0, C[i][2] + (C[i + 1][2] - C[i][2]) * f, C[i][1] + (C[i + 1][1] - C[i][1]) * f, C[i][0] + (C[i + 1][0] - C[i][0]) * f };
	}

	struct Galaxy { Vec3 at, a, b; float size, tilt, arms; Colour<float> tint; };

	static Colour<float> make_sky(const Vec3& d, const std::vector<Galaxy>& galaxies)
	{
		Colour<float> out = { 0, 0.0009f, 0.0005f, 0.0004f };	// not quite black: a hint of deep blue
		auto add = [&](const Colour<float>& c, float k) { out.r += c.r * k; out.g += c.g * k; out.b += c.b * k; };

		// The Milky Way: a band round the sky, brightest and warmest towards its middle, broken by dark dust.
		const Vec3 pole = Vec3{ 0.35f, 0.8f, 0.48f }.unitary(), core = Vec3{ 0.83f, -0.05f, -0.55f }.unitary();
		const float h = d.dot(pole);
		const float band = std::exp(-h * h / (2 * 0.11f * 0.11f)), wide = std::exp(-h * h / (2 * 0.3f * 0.3f));
		const Vec3 cd = d - core; const float bulge = std::exp(-cd.dot(cd) / (2 * 0.32f * 0.32f));
		const float clouds = fbm(d * 5.0f, 5, 11), fine = fbm(d * 18.0f, 4, 23);
		float dust = std::max(0.0f, fbm(d * 7.0f + Vec3{ 3, 1, 2 }, 5, 37) - 0.42f) * 3.2f;
		dust *= std::exp(-h * h / (2 * 0.045f * 0.045f));		// the lanes lie along the middle
		const float glow = (band * (0.35f + 0.9f * clouds * clouds) * (0.6f + 0.6f * fine) + 0.25f * wide * clouds) * std::max(0.0f, 1 - dust);
		const float k = 0.22f * glow + 0.8f * bulge * band * (0.5f + clouds) * std::max(0.0f, 1 - 0.8f * dust);
		const float warm = std::min(1.0f, bulge * 1.6f);
		add({ 0, 0.85f - 0.35f * warm, 0.78f - 0.05f * warm, 0.68f + 0.32f * warm }, k);

		// Nebulae: glowing gas, pink and teal, in patches along the band.
		const float neb = std::max(0.0f, fbm(d * 4.0f + Vec3{ 9, 4, 1 }, 5, 51) - 0.56f) * 6 * wide;
		const float neb2 = std::max(0.0f, fbm(d * 3.5f + Vec3{ 2, 8, 5 }, 5, 63) - 0.6f) * 6 * wide;
		add({ 0, 0.45f, 0.2f, 1.0f }, 0.16f * neb * neb);
		add({ 0, 0.85f, 0.75f, 0.25f }, 0.1f * neb2 * neb2);

		// Galaxies: little tilted spirals, a bright core in a bluer disc.
		for (const Galaxy& G : galaxies) {
			const float along = d.dot(G.at);
			if (along < 0.9f) continue;
			const float x = d.dot(G.a) / G.size, y = d.dot(G.b) / (G.size * G.tilt);
			const float r2 = x * x + y * y;
			if (r2 > 9) continue;
			const float r = std::sqrt(r2), th = std::atan2(y, x);
			const float arms = 0.5f + 0.5f * std::cos(2 * th - G.arms * std::log(r + 0.05f));
			const float disc = std::exp(-r * 1.6f) * (0.35f + 0.65f * arms), mid = std::exp(-r2 * 18);
			add(G.tint, 0.7f * disc);
			add({ 0, 0.7f, 0.9f, 1.0f }, 0.8f * mid);
		}

		// Stars: two layers of cells over the sky, at most one star in each; many more in the band.
		auto stars = [&](float scale, float chance, float big, uint32_t seed) {		// big: how wide, in texels of the cube
			const Vec3 p = d * scale;
			const int X = static_cast<int>(std::floor(p.x)), Y = static_cast<int>(std::floor(p.y)), Z = static_cast<int>(std::floor(p.z));
			for (int dz = -1; dz <= 1; dz++) for (int dy = -1; dy <= 1; dy++) for (int dx = -1; dx <= 1; dx++) {
				const uint32_t h0 = hash3(X + dx, Y + dy, Z + dz, seed);
				if (rnd(h0) > chance * (1 + 8 * band + 10 * bulge)) continue;
				const uint32_t h1 = hash3(X + dx, Y + dy, Z + dz, seed + 1), h2 = hash3(X + dx, Y + dy, Z + dz, seed + 2), h3 = hash3(X + dx, Y + dy, Z + dz, seed + 3);
				const Vec3 s = (Vec3{ X + dx + rnd(h1), Y + dy + rnd(h2), Z + dz + rnd(h3) } * (1.0f / scale)).unitary();
				const Vec3 q = d - s;
				const float ang2 = q.dot(q) * scale * scale;		// in cells, squared
				const float m = rnd(h1 ^ h2);
				const float bright = std::pow(m, 14.0f) * 8 + std::pow(m, 3.0f) * 0.3f + 0.03f;	// a few very bright, most faint
				const float w = big * (1.5f / N * 1.6f) * scale * (0.8f + 0.4f * std::sqrt(std::min(bright, 4.0f)));	// in cells: about a texel, or it'd show square
				const float spot = std::exp(-ang2 / (w * w)) + (bright > 3 ? 0.02f * bright * std::exp(-std::sqrt(ang2) / (w * 1.5f)) : 0);
				if (spot < 1e-4f) continue;
				add(star_colour(rnd(h3 ^ h0)), bright * spot);
			}
		};
		stars(160, 0.006f, 0.7f, 101);		// faint dust of stars, thick in the band (cells at least 4 stars wide, so
		stars(95, 0.006f, 0.8f, 211);		// one never spills past the cells next to its own)
		stars(40, 0.03f, 1.0f, 307);		// the bright ones you'd name
		return out;
	}

	void bake(uint32_t seed = 7)
	{
		std::vector<Galaxy> galaxies;
		for (int i = 0; i < 18; i++) {
			const float u = rnd(hash3(i, 1, 2, seed)) * 2 - 1, phi = rnd(hash3(i, 3, 4, seed)) * 6.2832f, s = std::sqrt(1 - u * u);
			Galaxy G; G.at = i == 0 ? Vec3{ -0.7f, -0.55f, 0.35f }.unitary() : Vec3{ s * std::cos(phi), u, s * std::sin(phi) };	// the big one where you'll see it, walking in
			Vec3 up = std::fabs(G.at.y) < 0.9f ? Vec3{ 0,1,0 } : Vec3{ 1,0,0 };
			const float spin = rnd(hash3(i, 5, 6, seed)) * 6.2832f;
			Vec3 a0 = G.at.cross_product(up).unitary(); const Vec3 b0 = G.at.cross_product(a0);
			G.a = a0 * std::cos(spin) + b0 * std::sin(spin); G.b = b0 * std::cos(spin) - a0 * std::sin(spin);
			G.size = i == 0 ? 0.05f : i < 4 ? 0.02f : 0.006f + 0.01f * rnd(hash3(i, 7, 8, seed));
			G.tilt = 0.25f + 0.7f * rnd(hash3(i, 9, 10, seed));
			G.arms = 3 + 3 * rnd(hash3(i, 11, 12, seed));
			const float t = rnd(hash3(i, 13, 14, seed));
			G.tint = { 0, 0.75f + 0.25f * t, 0.78f, 0.85f - 0.2f * t };
			galaxies.push_back(G);
		}
		sky.assign(static_cast<size_t>(6) * N * N * 3, 0);
		const int T = std::max(1u, std::thread::hardware_concurrency());
		std::vector<std::thread> pool;
		for (int t = 0; t < T; t++) pool.emplace_back([&, t]() {
			for (int row = t; row < 6 * N; row += T) {
				const int f = row / N, y = row % N;
				for (int x = 0; x < N; x++) {
					const Colour<float> c = make_sky(from_face(f, (x + 0.5f) / N, (y + 0.5f) / N), galaxies);
					uint16_t* p = &sky[((static_cast<size_t>(f) * N + y) * N + x) * 3];
					p[0] = static_cast<uint16_t>(std::min(c.r * 4096, 65535.0f)); p[1] = static_cast<uint16_t>(std::min(c.g * 4096, 65535.0f)); p[2] = static_cast<uint16_t>(std::min(c.b * 4096, 65535.0f));
				}
			}
		});
		for (auto& th : pool) th.join();
	}
};
