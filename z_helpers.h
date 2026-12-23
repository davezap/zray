
#pragma once

#include <filesystem>
#include <regex>
#include <vector>
#include <cmath>
#include <algorithm>
#include <SDL3/SDL.h>
#include "z_types.h"
#include "starship.h"
#include "plaque.h"
#include "rock.h"
#include "config.h"
#include "z_helpers.h"
#include <cstring>



inline unsigned char g_keyboard_buffer[256];

void handle_key_event_down(SDL_Scancode code);
void handle_key_event_up(SDL_Scancode code);





inline bool key_get_clear(SDL_Scancode code)
{
	if (code > 0 && code < 256) {
		if ((g_keyboard_buffer[code] & 0x02) == 0x02)
		{
			g_keyboard_buffer[code] |= 0x04;
			g_keyboard_buffer[code] &= 0xFD;
			return true;
		}
	}
	return false;
}

inline bool key_get(SDL_Scancode code)
{
	if (code > 0 && code < 256 && g_keyboard_buffer[code] & 0x01) return true;
	return false;
}



inline int8_t pack_normal(float v)
{
	return static_cast<int8_t>(std::lround(std::min(std::max(v, -1.0f), 1.0f) * 127));
}

// Box blur of a wrapping W x H image, r pixels each way.
inline void blur(std::vector<float>& a, int W, int H, int r)
{
	std::vector<float> t(a.size());
	const float k = 1.0f / (2 * r + 1);
	auto pass = [&](const std::vector<float>& in, std::vector<float>& out, int len, int lines, int step, int line_step) {
		for (int l = 0; l < lines; l++) {
			const size_t base = static_cast<size_t>(l) * line_step;
			double s = 0;	// running sum, so the cost doesn't depend on r
			for (int d = -r; d <= r; d++) s += in[base + static_cast<size_t>(((d % len) + len) % len) * step];
			for (int x = 0; x < len; x++) {
				out[base + static_cast<size_t>(x) * step] = static_cast<float>(s * k);
				s += in[base + static_cast<size_t>((x + r + 1) % len) * step] - in[base + static_cast<size_t>(((x - r) % len + len) % len) * step];
			}
		}
	};
	pass(a, t, W, H, 1, W);
	pass(t, a, H, W, W, 1);
}

// Smallest (or largest) value within r pixels each way, wrapping.
inline void spread(std::vector<float>& a, int W, int H, int r, bool largest)
{
	std::vector<float> t(a.size());
	for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
		float m = a[static_cast<size_t>(y) * W + x];
		for (int d = -r; d <= r; d++) { float v = a[static_cast<size_t>(y) * W + ((x + d) % W + W) % W]; m = largest ? std::max(m, v) : std::min(m, v); }
		t[static_cast<size_t>(y) * W + x] = m;
	}
	for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
		float m = t[static_cast<size_t>(y) * W + x];
		for (int d = -r; d <= r; d++) { float v = t[static_cast<size_t>(((y + d) % H + H) % H) * W + x]; m = largest ? std::max(m, v) : std::min(m, v); }
		a[static_cast<size_t>(y) * W + x] = m;
	}
}

// Work out a normal map from the colour texture, for textures that don't come with one. It's a guess, made
// of two rules:
//  - Detail: darker than its surroundings = deeper (cracks, pits). Only compared with its surroundings, so a
//    dark stone isn't lower than a pale one.
//  - Joints: if `joints` > 0, thin pale lines are mortar and are sunk by that much.
inline void derive_normals(Texture& T, float joints = 0)
{
	const int W = T.bmWidth, H = T.bmHeight;
	if (W == 0 || H == 0 || T.pixels_normal) return;
	const size_t n = static_cast<size_t>(W) * H;
	const int px = std::max(1, std::min(W, H) / 1024);	// sizes below are for a 1024 texture
	std::vector<float> h(n), wide(n);
	for (size_t a = 0; a < n; a++) {
		const Colour<BYTE>& c = T.pixels()[a];
		h[a] = (0.299f * c.r + 0.587f * c.g + 0.114f * c.b) / 255;
	}
	blur(h, W, H, px);	// or single-pixel grain turns into sparkle
	wide = h;
	blur(wide, W, H, 16 * px); blur(wide, W, H, 16 * px);
	for (size_t a = 0; a < n; a++) h[a] = (h[a] - wide[a]) * 0.35f;	// detail is shallow next to a joint

	if (joints > 0) {
		// A "top hat": shrink then regrow the pale areas. Thin ones vanish, so what's lost is the thin pale
		// lines. Done at a quarter of the size, on the darkest channel, which tells mortar from orange stone.
		const int q = 2 * px, w = std::max(1, W / q), hh = std::max(1, H / q);
		std::vector<float> m(static_cast<size_t>(w) * hh);
		for (int y = 0; y < hh; y++) for (int x = 0; x < w; x++) {
			float s = 0;
			for (int dy = 0; dy < q; dy++) for (int dx = 0; dx < q; dx++) {
				const Colour<BYTE>& c = T.pixels()[std::min(y * q + dy, H - 1) * static_cast<size_t>(W) + std::min(x * q + dx, W - 1)];
				s += std::min(c.r, std::min(c.g, c.b)) / 255.0f;
			}
			m[static_cast<size_t>(y) * w + x] = s / (q * q);
		}
		blur(m, w, hh, 1);
		std::vector<float> open = m;
		spread(open, w, hh, 6, false); spread(open, w, hh, 6, true);
		for (size_t a = 0; a < m.size(); a++) {
			float t = std::min(std::max((m[a] - open[a] - 0.05f) / 0.08f, 0.0f), 1.0f);
			m[a] = t * t * (3 - 2 * t);
		}
		std::vector<float> J(n);
		for (int y = 0; y < H; y++) for (int x = 0; x < W; x++)
			J[static_cast<size_t>(y) * W + x] = m[static_cast<size_t>(std::min(y / q, hh - 1)) * w + std::min(x / q, w - 1)];
		blur(J, W, H, 3 * px); blur(J, W, H, 2 * px);	// rounds the edges of the stones
		for (size_t a = 0; a < n; a++) h[a] = h[a] * (1 - 0.7f * J[a]) - joints * J[a];
	}

	T.pixels_normal = static_cast<PackedNormal*>(SDL_malloc(n * sizeof(PackedNormal)));
	const float steep = 0.02f * std::min(W, H) / px;	// so the texture's resolution doesn't matter
	auto at = [&](int x, int y) { return h[static_cast<size_t>((y + H) % H) * W + (x + W) % W]; };
	for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
		float du = (at(x + px, y) - at(x - px, y)) * steep, dv = (at(x, y + px) - at(x, y - px)) * steep;
		float inv = 1 / std::sqrt(du * du + dv * dv + 1);	// the surface leans away from the uphill side
		T.pixels_normal[static_cast<size_t>(y) * W + x] = { pack_normal(-du * inv), pack_normal(-dv * inv), pack_normal(inv), 0 };
	}
}

// Half-size copies of the normal map, each texel the average of four. Far away, one pixel covers many texels;
// reading just one of them gives speckle, reading a smaller copy gives their average.
inline void build_normal_mips(Texture& T)
{
	if (!T.pixels_normal || !T.normal_mips.empty()) return;
	int W = T.bmWidth, H = T.bmHeight;
	T.normal_mips.push_back({ W, H, std::vector<PackedNormal>(T.pixels_normal, T.pixels_normal + static_cast<size_t>(W) * H) });
	SDL_free(T.pixels_normal); T.pixels_normal = NULL;
	while (W > 1 && H > 1) {
		NormalMip N{ W / 2, H / 2, {} };
		const NormalMip& P = T.normal_mips.back();
		N.n.resize(static_cast<size_t>(N.W) * N.H);
		for (int y = 0; y < N.H; y++) for (int x = 0; x < N.W; x++) {
			const PackedNormal* p = &P.n[static_cast<size_t>(2 * y) * P.W + 2 * x], * q = p + P.W;
			auto avg = [](int a, int b, int c, int d) { return static_cast<int8_t>((a + b + c + d) / 4); };
			N.n[static_cast<size_t>(y) * N.W + x] = { avg(p[0].x, p[1].x, q[0].x, q[1].x), avg(p[0].y, p[1].y, q[0].y, q[1].y), avg(p[0].z, p[1].z, q[0].z, q[1].z), 0 };
		}
		W = N.W; H = N.H;
		T.normal_mips.push_back(std::move(N));
	}
}

inline void build_colour_mips(Texture& T)
{
	if (T.colour_mips.size() != 1) return;		// already done, or no picture
	int W = T.bmWidth, H = T.bmHeight;
	while (W > 1 && H > 1) {
		Texture::ColourMip N{ W / 2, H / 2, {} };
		const Texture::ColourMip& P = T.colour_mips.back();
		N.c.resize(static_cast<size_t>(N.W) * N.H);
		for (int y = 0; y < N.H; y++) for (int x = 0; x < N.W; x++) {
			const Colour<BYTE>* p = &P.c[static_cast<size_t>(2 * y) * P.W + 2 * x], * q = p + P.W;
			auto avg = [](int a, int b, int c, int d) { return static_cast<BYTE>((a + b + c + d + 2) / 4); };
			N.c[static_cast<size_t>(y) * N.W + x] = { T.blinks ? p[0].a : BYTE(255), avg(p[0].b, p[1].b, q[0].b, q[1].b), avg(p[0].g, p[1].g, q[0].g, q[1].g), avg(p[0].r, p[1].r, q[0].r, q[1].r) };
		}
		W = N.W; H = N.H;
		T.colour_mips.push_back(std::move(N));
	}
}

inline bool load_texture(Texture& MyTexture, const std::string szFileName)
{
	std::string file = ASSETS_PATH;
	file += szFileName;
	SDL_Surface* bm2 = SDL_LoadBMP(file.c_str());

	if (bm2)
	{
		SDL_Surface* bm = SDL_ConvertSurface(bm2, SDL_PIXELFORMAT_ABGR32);
		SDL_DestroySurface(bm2);
		if (!bm) return false;
		// Copied into the texture's own memory, row by row (SDL may pad the rows), and SDL's copy let go.
		std::vector<Colour<BYTE>> c(static_cast<size_t>(bm->w) * bm->h);
		for (int y = 0; y < bm->h; y++) std::memcpy(&c[static_cast<size_t>(y) * bm->w], static_cast<const BYTE*>(bm->pixels) + static_cast<size_t>(y) * bm->pitch, static_cast<size_t>(bm->w) * sizeof(Colour<BYTE>));
		MyTexture.colour_mips.push_back({ bm->w, bm->h, std::move(c) });
		MyTexture.pixels_normal = NULL;

		MyTexture.bmBytesPixel = bm->pitch / bm->w;
		MyTexture.bmBitsPixel = MyTexture.bmBytesPixel * 8;
		MyTexture.bmType = bm->format;
		MyTexture.filename = szFileName;
		MyTexture.bmWidth = bm->w;
		MyTexture.bmHeight = bm->h;
		MyTexture.bmWidthBytes = MyTexture.bmWidth * 4;
		MyTexture.mat_diffuse = { 100,0,0 };

		MyTexture.hasAlpha = false;
		SDL_DestroySurface(bm);


		//  Try load surface normal texture.
		std::string file_normal = std::regex_replace(file, std::regex("\\_COL_"), "_NRM_");
		if(file_normal!=file && std::filesystem::exists(file_normal))
		{
			SDL_Surface* bm3 = SDL_LoadBMP(file_normal.c_str());
			if (bm3)
			{
				SDL_Surface* bm = SDL_ConvertSurface(bm3, SDL_PIXELFORMAT_ABGR32);
				SDL_DestroySurface(bm3);

				// Must match the colour texture's size, because both are read with the same x, y.
				if (bm->w == MyTexture.bmWidth && bm->h == MyTexture.bmHeight)
				{
					Colour<BYTE>* pm = (Colour<BYTE>*)bm->pixels;
					const size_t n = static_cast<size_t>(MyTexture.bmWidth) * MyTexture.bmHeight;
					MyTexture.pixels_normal = static_cast<PackedNormal*>(SDL_malloc(n * sizeof(PackedNormal)));
					// 0..255 means -1..1. Assumes the OpenGL convention, where green points up the image (-v).
					for (size_t a = 0; a < n; a++)
						MyTexture.pixels_normal[a] = { pack_normal(pm[a].r / 127.5f - 1), pack_normal(1 - pm[a].g / 127.5f), pack_normal(pm[a].b / 127.5f - 1), 0 };
				}
				SDL_DestroySurface(bm);
			}
		}

		return true;
	}

	return false;
}

// Pictures made here rather than loaded, named "made:...". "made:disc" is a white disc on black that fills the picture,
// with a soft edge a texel wide, for a round patch on a floor. "made:pitted" is cast metal: pale grey, mottled, and
// grainy with flakes, and scattered with small shallow pits with a pale rim; it tiles, and its relief is worked out from it like any other.
inline bool made_texture(Texture& T, const std::string& name)
{
	if (plaque::make_texture(T, name, Colour<BYTE>())) { T.bmType = SDL_PIXELFORMAT_ABGR32; T.mat_diffuse = { 100,0,0 }; return true; }
	if (ship::make_texture(T, name, Colour<BYTE>())) { T.bmType = SDL_PIXELFORMAT_ABGR32; T.mat_diffuse = { 100,0,0 }; T.blinks = true; return true; }
	if (rock_texture(T, name, Colour<BYTE>())) { T.bmType = SDL_PIXELFORMAT_ABGR32; T.mat_diffuse = { 100,0,0 }; return true; }
	if (name == "made:pitted") {
		const int N = 1024;
		T = Texture();
		T.colour_mips.push_back({ N, N, std::vector<Colour<BYTE>>(static_cast<size_t>(N) * N) });
		T.filename = name;
		T.bmWidth = T.bmHeight = N;
		T.bmBytesPixel = 4; T.bmBitsPixel = 32; T.bmType = SDL_PIXELFORMAT_ABGR32; T.bmWidthBytes = N * 4;
		T.mat_diffuse = { 100,0,0 };
		auto hash = [](uint32_t a, uint32_t b) { uint32_t h = a * 374761393u + b * 668265263u; h = (h ^ (h >> 13)) * 1274126177u; return h ^ (h >> 16); };
		auto noise = [&](int x, int y, int cell) {		// smooth value noise that tiles over N
			const int n = N / cell, X = x / cell, Y = y / cell;
			const float fx = (x % cell + 0.5f) / cell, fy = (y % cell + 0.5f) / cell;
			auto at = [&](int i, int j) { return (hash((i % n + n) % n, (j % n + n) % n + 7919) & 1023) / 1023.0f; };
			const float sx = fx * fx * (3 - 2 * fx), sy = fy * fy * (3 - 2 * fy);
			const float a = at(X, Y) + (at(X + 1, Y) - at(X, Y)) * sx, b = at(X, Y + 1) + (at(X + 1, Y + 1) - at(X, Y + 1)) * sx;
			return a + (b - a) * sy;
		};
		std::vector<float> h(static_cast<size_t>(N) * N);
		for (int y = 0; y < N; y++) for (int x = 0; x < N; x++)
			h[static_cast<size_t>(y) * N + x] = 0.74f + 0.06f * (noise(x, y, 128) - 0.5f) + 0.04f * (noise(x, y, 32) - 0.5f) + 0.07f * ((hash(x / 3, y / 3) & 255) / 255.0f - 0.5f) + 0.05f * ((hash(x, y) & 255) / 255.0f - 0.5f);	// mottled, with a fine grain of flakes
		for (uint32_t k = 0; k < 600; k++) {		// the pits: mostly small, a few bigger
			const uint32_t r0 = hash(k, 1), r1 = hash(k, 2), r2 = hash(k, 3);
			const float cx = static_cast<float>(r0 % N), cy = static_cast<float>(r1 % N), u = (r2 & 1023) / 1023.0f;
			const float R = 1.5f + 7.0f * u * u * u, deep = 0.08f + 0.14f * ((r2 >> 10) & 255) / 255.0f;
			const int span = static_cast<int>(R * 1.5f) + 1;
			for (int dy = -span; dy <= span; dy++) for (int dx = -span; dx <= span; dx++) {
				const float d = std::sqrt(static_cast<float>(dx * dx + dy * dy)) / R;
				float dh = 0;
				if (d < 1) dh = -deep * (1 - d * d);					// the hollow
				else if (d < 1.5f) dh = 0.05f * deep * (1.5f - d) * 2;	// a little lip
				if (dh == 0) continue;
				const int x = ((static_cast<int>(cx) + dx) % N + N) % N, y = ((static_cast<int>(cy) + dy) % N + N) % N;
				float& v = h[static_cast<size_t>(y) * N + x];
				v = dh < 0 ? std::min(v, 0.74f + dh) : v + dh;
			}
		}
		for (size_t a = 0; a < h.size(); a++) {
			const BYTE v = static_cast<BYTE>(std::min(std::max(h[a] * 255, 0.0f), 255.0f));
			Colour<BYTE>& px = T.colour_mips[0].c[a];
			px.r = px.g = px.b = v; px.a = 255;
		}
		return true;
	}
	if (name != "made:disc") return false;
	const int N = 1024;
	T = Texture();
	T.colour_mips.push_back({ N, N, std::vector<Colour<BYTE>>(static_cast<size_t>(N) * N) });
	T.filename = name;
	T.bmWidth = T.bmHeight = N;
	T.bmBytesPixel = 4; T.bmBitsPixel = 32; T.bmType = SDL_PIXELFORMAT_ABGR32; T.bmWidthBytes = N * 4;
	T.mat_diffuse = { 100,0,0 };
	const float c = N * 0.5f, R = c - 2;
	for (int y = 0; y < N; y++) for (int x = 0; x < N; x++) {
		const float d = std::sqrt((x + 0.5f - c) * (x + 0.5f - c) + (y + 0.5f - c) * (y + 0.5f - c));
		const BYTE v = static_cast<BYTE>(255 * std::min(std::max(R - d + 0.5f, 0.0f), 1.0f));
		Colour<BYTE>& px = T.colour_mips[0].c[x + y * N];
		px.r = px.g = px.b = v; px.a = 255;
	}
	return true;
}

// When a picture isn't there: a plain pattern in its place, so the world still works. The pictures aren't in the repo,
// because most of them aren't ours to give away. Which pattern depends on words in the file's name.
inline void stand_in_texture(Texture& T, const std::string& name)
{
	const int N = 512;
	T = Texture();
	T.colour_mips.push_back({ N, N, std::vector<Colour<BYTE>>(static_cast<size_t>(N) * N) });
	T.filename = name;
	T.bmWidth = T.bmHeight = N;
	T.bmBytesPixel = 4; T.bmBitsPixel = 32; T.bmType = SDL_PIXELFORMAT_ABGR32; T.bmWidthBytes = N * 4;
	T.mat_diffuse = { 100,0,0 };

	auto has = [&](const char* word) { return name.find(word) != std::string::npos; };
	auto noise = [](int a, int b) { uint32_t h = a * 374761393u + b * 668265263u; h = (h ^ (h >> 13)) * 1274126177u; return ((h ^ (h >> 16)) & 255) / 255.0f; };	// 0..1, the same every time
	static const float SWEETS[6][3] = { { 220,60,50 }, { 240,190,40 }, { 50,110,210 }, { 60,170,80 }, { 235,120,40 }, { 190,80,180 } };
	for (int y = 0; y < N; y++) for (int x = 0; x < N; x++) {
		float r, g, b, s = 0.94f + 0.06f * noise(x, y);		// s: shade, with a little grain
		if (has("tile")) { r = g = b = x % 64 < 3 || y % 64 < 3 ? 170.0f : 235.0f; }
		else if (has("Stone") || has("stone") || has("Brick") || has("wall")) {
			const int row = y / 64, xx = (x + (row & 1) * 64) % N, col = xx / 128;
			if (y % 64 < 5 || xx % 128 < 5) { r = 95; g = 90; b = 82; }
			else { r = 150; g = 138; b = 120; s *= 0.75f + 0.35f * noise(row + 7, col); }
		}
		else if (has("pexels") || has("wood")) {
			const int plank = y / 64;
			r = 176; g = 122; b = 58; s *= y % 64 < 3 ? 0.35f : 0.8f + 0.2f * noise(plank, 3) + 0.06f * std::sin(x * 0.05f + y * 0.6f + plank * 2.0f);
		}
		else if (has("grass")) { r = 88; g = 125; b = 48; s *= 0.8f + 0.2f * noise(x / 3, y / 5); }
		else if (has("vending")) {		// a black machine with rows of packets behind glass
			r = g = b = 28;
			const int sx = x - 118, sy = y - 150;
			if (sx >= 0 && sx < 358 && sy >= 0 && sy < 346) {
				const int c = sx / 45, w = sy / 58;
				if (sx % 45 > 5 && sy % 58 > 10 && c < 8) { const float* p = SWEETS[static_cast<int>(noise(c + 11, w + 5) * 5.99f)]; r = p[0]; g = p[1]; b = p[2]; }
				else r = g = b = 12;
			}
		}
		else {							// anything else: coloured dots on cream
			r = 240; g = 235; b = 222;
			const int c = x / 64, w = y / 64, dx = x % 64 - 32, dy = y % 64 - 32;
			if (dx * dx + dy * dy < 22 * 22) { const float* p = SWEETS[static_cast<int>(noise(c + 3, w + 17) * 5.99f)]; r = p[0]; g = p[1]; b = p[2]; }
		}
		auto byte = [&](float v) { return static_cast<BYTE>(std::min(std::max(v * s, 0.0f), 255.0f)); };
		Colour<BYTE>& px = T.colour_mips[0].c[x + y * N];
		px.r = byte(r); px.g = byte(g); px.b = byte(b); px.a = 255;
	}
}




// https://wiki.libsdl.org/SDL3/SDL_Scancode

inline void handle_key_event_down(SDL_Scancode code)
{
	if (code > 0 && code < 256) {
		if ((g_keyboard_buffer[code] & 0x01) == 0x00) g_keyboard_buffer[code] |= 0x01;
		if ((g_keyboard_buffer[code] & 0x04) == 0x00) g_keyboard_buffer[code] |= 0x02;
	}
}




inline void handle_key_event_up(SDL_Scancode code)
{
	if (code > 0 && code < 256)
	{
		if ((g_keyboard_buffer[code] & 0x04) == 0x04)
			g_keyboard_buffer[code] &= 0x00;
		else
			g_keyboard_buffer[code] &= 0xFE;
	}
}

