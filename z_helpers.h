
#pragma once

#include <filesystem>
#include <regex>
#include <vector>
#include <cmath>
#include <algorithm>
#include <SDL3/SDL.h>
#include "z_types.h"
#include "config.h"
#include "z_helpers.h"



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
		const Colour<BYTE>& c = T.pixels_colour[a];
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
				const Colour<BYTE>& c = T.pixels_colour[std::min(y * q + dy, H - 1) * static_cast<size_t>(W) + std::min(x * q + dx, W - 1)];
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
	if (!T.colour_mips.empty() || !T.pixels_colour) return;
	int W = T.bmWidth, H = T.bmHeight;
	T.colour_mips.push_back({ W, H, std::vector<Colour<BYTE>>(T.pixels_colour, T.pixels_colour + static_cast<size_t>(W) * H) });
	while (W > 1 && H > 1) {
		Texture::ColourMip N{ W / 2, H / 2, {} };
		const Texture::ColourMip& P = T.colour_mips.back();
		N.c.resize(static_cast<size_t>(N.W) * N.H);
		for (int y = 0; y < N.H; y++) for (int x = 0; x < N.W; x++) {
			const Colour<BYTE>* p = &P.c[static_cast<size_t>(2 * y) * P.W + 2 * x], * q = p + P.W;
			auto avg = [](int a, int b, int c, int d) { return static_cast<BYTE>((a + b + c + d + 2) / 4); };
			N.c[static_cast<size_t>(y) * N.W + x] = { 255, avg(p[0].b, p[1].b, q[0].b, q[1].b), avg(p[0].g, p[1].g, q[0].g, q[1].g), avg(p[0].r, p[1].r, q[0].r, q[1].r) };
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
		MyTexture.pixels_colour = (Colour<BYTE>*)bm->pixels;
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

