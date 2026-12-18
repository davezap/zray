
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

// Work out a normal map from the colour texture, for textures that don't come with one. It treats brighter
// as higher, which suits things like stone with dark joints, but it's a guess: a dark stain becomes a dent.
inline void derive_normals(Texture& T)
{
	const int W = T.bmWidth, H = T.bmHeight;
	if (W == 0 || H == 0 || T.pixels_normal) return;
	const size_t n = static_cast<size_t>(W) * H;
	std::vector<float> h(n), b(n);
	for (size_t a = 0; a < n; a++) {
		const Colour<BYTE>& c = T.pixels_colour[a];
		h[a] = (0.299f * c.r + 0.587f * c.g + 0.114f * c.b) / 255;
	}
	// Blur first (5 wide, each way, wrapping round), or single-pixel grain turns into sparkle.
	auto wrap = [](int i, int m) { return (i % m + m) % m; };
	for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
		float s = 0; for (int d = -2; d <= 2; d++) s += h[y * static_cast<size_t>(W) + wrap(x + d, W)];
		b[y * static_cast<size_t>(W) + x] = s / 5;
	}
	for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
		float s = 0; for (int d = -2; d <= 2; d++) s += b[wrap(y + d, H) * static_cast<size_t>(W) + x];
		h[y * static_cast<size_t>(W) + x] = s / 5;
	}
	T.pixels_normal = static_cast<PackedNormal*>(SDL_malloc(n * sizeof(PackedNormal)));
	const float steep = 0.01f * std::min(W, H);	// relative to the texture's size, so resolution doesn't matter
	for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
		const size_t row = y * static_cast<size_t>(W);
		float du = (h[row + wrap(x + 2, W)] - h[row + wrap(x - 2, W)]) * steep;
		float dv = (h[wrap(y + 2, H) * static_cast<size_t>(W) + x] - h[wrap(y - 2, H) * static_cast<size_t>(W) + x]) * steep;
		float inv = 1 / std::sqrt(du * du + dv * dv + 1);	// the surface leans away from the uphill side
		T.pixels_normal[row + x] = { pack_normal(-du * inv), pack_normal(-dv * inv), pack_normal(inv), 0 };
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

