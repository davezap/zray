#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>
// Random lumps, for the cliff's shape (cliff.h), and a picture of rock to cover it.
struct RockDice
{
	static float ramp(float x) { x = std::min(std::max(x, 0.0f), 1.0f); return x * x * (3 - 2 * x); }
	static unsigned hash(int i, int j, unsigned seed) { unsigned h = (static_cast<unsigned>(i) * 374761393u + static_cast<unsigned>(j) * 668265263u) ^ (seed * 2246822519u); h = (h ^ (h >> 13)) * 1274126177u; return h ^ (h >> 16); }
	static float dice(int i, int j, unsigned seed) { return static_cast<float>(hash(i, j, seed) & 0xffff) / 65535.0f; }
	static float lumps(float x, float y, unsigned seed)		// smooth, 0..1
	{
		const float fx = std::floor(x), fy = std::floor(y), u = ramp(x - fx), v = ramp(y - fy); const int i = static_cast<int>(fx), j = static_cast<int>(fy);
		return (dice(i, j, seed) * (1 - u) + dice(i + 1, j, seed) * u) * (1 - v) + (dice(i, j + 1, seed) * (1 - u) + dice(i + 1, j + 1, seed) * u) * v;
	}
};

// A picture of rock that tiles, 1024 each way: grainy, cracked, and in thin beds. The relief is worked out from it.
template <class Texture, class Pixel>
inline bool rock_texture(Texture& T, const std::string& name, Pixel)
{
	const bool sand = name == "made:sand"; if (name != "made:rock" && !sand) return false;
	const int N = 1024;
	T = Texture(); T.colour_mips.push_back({ N, N, std::vector<Pixel>(static_cast<size_t>(N) * N) }); T.filename = name;
	T.bmWidth = T.bmHeight = N; T.bmBytesPixel = 4; T.bmBitsPixel = 32; T.bmWidthBytes = N * 4;
	auto wrap = [](int i, int n) { return ((i % n) + n) % n; };
	auto noise = [&](float x, float y, int nx, int ny, unsigned seed) {		// nx, ny lumps across the picture
		x *= nx / 1024.0f; y *= ny / 1024.0f; const float fx = std::floor(x), fy = std::floor(y), u = RockDice::ramp(x - fx), v = RockDice::ramp(y - fy); const int i = static_cast<int>(fx), j = static_cast<int>(fy);
		auto at = [&](int a, int b) { return RockDice::dice(wrap(i + a, nx), wrap(j + b, ny), seed); };
		return (at(0, 0) * (1 - u) + at(1, 0) * u) * (1 - v) + (at(0, 1) * (1 - u) + at(1, 1) * u) * v;
	};
	auto cracks = [&](float x, float y, int nx, int ny, unsigned seed, float& own) {		// how far to the nearest edge between two broken pieces
		x *= nx / 1024.0f; y *= ny / 1024.0f; const int i = static_cast<int>(std::floor(x)), j = static_cast<int>(std::floor(y)); float d1 = 9, d2 = 9;
		for (int b = -1; b <= 1; b++) for (int a = -1; a <= 1; a++) {
			const int p = wrap(i + a, nx), q = wrap(j + b, ny); const float px = i + a + RockDice::dice(p, q, seed) - x, py = j + b + RockDice::dice(p, q, seed + 1) - y, d = std::sqrt(px * px + py * py);
			if (d < d1) { d2 = d1; d1 = d; own = RockDice::dice(p, q, seed + 2); } else d2 = std::min(d2, d);
		}
		return d2 - d1;
	};
	auto to = [](float v) { return static_cast<uint8_t>(std::min(std::max(v * 255, 0.0f), 255.0f)); };
	if (sand) {		// a desert floor: hard sand, a little uneven, with gravel in it, each stone lit from one side
		for (int y = 0; y < N; y++) for (int x = 0; x < N; x++) {
			float g = 0.74f + 0.07f * (noise(x, y, 6, 6, 60) - 0.5f) + 0.08f * (noise(x, y, 23, 23, 61) - 0.5f) + 0.09f * (noise(x, y, 90, 90, 62) - 0.5f) + 0.10f * (noise(x, y, 300, 300, 63) - 0.5f) + 0.09f * (RockDice::dice(x, y, 64) - 0.5f), red = 0;
			for (int size = 0; size < 2; size++) {
				const int n = size ? 56 : 22; const float w = 1024.0f / n, px = x / w, py = y / w; const int i = static_cast<int>(px), j = static_cast<int>(py);
				for (int b = -1; b <= 1; b++) for (int a = -1; a <= 1; a++) {
					const int p = wrap(i + a, n), q = wrap(j + b, n); if (RockDice::dice(p, q, 70 + size) > (size ? 0.45f : 0.3f)) continue;
					const float r = 0.10f + 0.22f * RockDice::dice(p, q, 72 + size), dx = (px - (i + a + RockDice::dice(p, q, 74 + size))) / r, dy = (py - (j + b + RockDice::dice(p, q, 76 + size))) / (r * (0.6f + 0.5f * RockDice::dice(p, q, 78 + size)));
					const float d = std::sqrt(dx * dx + dy * dy), sx = dx - 0.55f, sy = dy - 0.55f;
					if (d < 1) { g = (0.55f + 0.25f * RockDice::dice(p, q, 80 + size)) * (1.02f - 0.22f * (dx + dy) * d) + 0.05f * (RockDice::dice(x, y, 65) - 0.5f); red = RockDice::dice(p, q, 82 + size) - 0.4f; }
					else if (const float s = sx * sx + sy * sy; s < 1) g *= 0.72f + 0.28f * s;		// its shadow
				}
			}
			Pixel& p = T.colour_mips[0].c[static_cast<size_t>(y) * N + x]; p.r = to(g * (1.0f + 0.06f * red)); p.g = to(g * (0.80f - 0.02f * red)); p.b = to(g * (0.58f + 0.03f * red)); p.a = 255;
		}
		return true;
	}
	for (int y = 0; y < N; y++) for (int x = 0; x < N; x++) {
		const float wx = x + 46 * (noise(x, y, 8, 8, 1) - 0.5f) + 16 * (noise(x, y, 32, 32, 2) - 0.5f), wy = y + 46 * (noise(x, y, 8, 8, 3) - 0.5f) + 16 * (noise(x, y, 32, 32, 4) - 0.5f);
		float g = 0.60f, own = 0, own2 = 0;
		g += 0.20f * (noise(wx, wy, 5, 9, 5) - 0.5f) + 0.16f * (noise(wx, wy, 14, 34, 6) - 0.5f) + 0.12f * (noise(x, y, 60, 90, 7) - 0.5f) + 0.10f * (noise(x, y, 200, 200, 8) - 0.5f) + 0.07f * (RockDice::dice(x, y, 9) - 0.5f);
		const float c1 = cracks(wx, wy, 6, 10, 10, own), c2 = cracks(wx, wy, 19, 30, 14, own2);
		g += 0.13f * (own - 0.5f) + 0.08f * (own2 - 0.5f);
		g *= 1 - 0.26f * RockDice::ramp(1 - c1 / 0.03f) * RockDice::ramp(noise(x, y, 6, 6, 21) * 2.4f - 0.7f); g *= 1 - 0.22f * RockDice::ramp(1 - c2 / 0.07f) * RockDice::ramp(noise(x, y, 9, 9, 22) * 2.4f - 0.7f);
		const float warm = noise(wx, wy, 7, 7, 20);		// rusty in places, grey in others
		Pixel& p = T.colour_mips[0].c[static_cast<size_t>(y) * N + x];
		p.r = to(g * (0.92f + 0.08f * warm)); p.g = to(g * (0.90f + 0.01f * warm)); p.b = to(g * (0.89f - 0.08f * warm)); p.a = 255;
	}
	return true;
}
