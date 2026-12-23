#pragma once
// ---- The starship ---------------------------------------------------------------------------------------------
// Pictures for its corridor, made here when the world loads, and the view out of its windows, worked out for each
// ray as it's drawn. Nothing is copied from any film or show: the screens are made up of plain shapes, and the
// lettering is a small dot font of our own.
//   "made:console"  four control screens (each a quarter of the picture): dark glass with lit buttons, graphs, a
//                   wave, a dial and rows of codes. Its alpha says what blinks: 255 = steady, less = which blinker.
//   "made:flipper"  a humpback's flipper (see Fin::uv): pale, blotched dark on top.
//   "made:fluke"    half of its tail (the same way round): dark on top, pale beneath with a dark edge.
//   "made:krill"    the sign over the whale tank's red button.
//   "made:lift"     a lift's buttons; "made:dock" the signs round the lift and the shuttle dock, and the shuttle's name;
//                   "made:dockfloor" the dock's floor.
//   "made:signs"    four signs, one a quarter of the picture high: deck number, section, door number, restricted.
// warp_colour(): space at warp speed, seen along a direction. Stars stream past as streaks, out of a blue glow
// ahead, longest and fastest beside you, with a flash now and then.
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>
#include <algorithm>

namespace ship {

inline uint32_t hash(uint32_t a, uint32_t b = 0)
{
	uint32_t h = a * 374761393u + b * 668265263u + 0x9E3779B9u;
	h = (h ^ (h >> 13)) * 1274126177u;
	return h ^ (h >> 16);
}
inline float rnd01(uint32_t a, uint32_t b = 0) { return (hash(a, b) & 0xFFFFFF) / 16777216.0f; }

// 5 x 7 dots for each letter, top row first, the left dot the highest of 5 bits.
inline const uint8_t* glyph(char c)
{
	static const uint8_t D[][7] = {
		{ 0x0E,0x11,0x13,0x15,0x19,0x11,0x0E }, { 0x04,0x0C,0x04,0x04,0x04,0x04,0x0E }, { 0x0E,0x11,0x01,0x02,0x04,0x08,0x1F },
		{ 0x1F,0x02,0x04,0x02,0x01,0x11,0x0E }, { 0x02,0x06,0x0A,0x12,0x1F,0x02,0x02 }, { 0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E },
		{ 0x06,0x08,0x10,0x1E,0x11,0x11,0x0E }, { 0x1F,0x01,0x02,0x04,0x08,0x08,0x08 }, { 0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E },
		{ 0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C } };
	static const uint8_t A[][7] = {
		{ 0x0E,0x11,0x11,0x1F,0x11,0x11,0x11 }, { 0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E }, { 0x0E,0x11,0x10,0x10,0x10,0x11,0x0E },
		{ 0x1C,0x12,0x11,0x11,0x11,0x12,0x1C }, { 0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F }, { 0x1F,0x10,0x10,0x1E,0x10,0x10,0x10 },
		{ 0x0E,0x11,0x10,0x17,0x11,0x11,0x0F }, { 0x11,0x11,0x11,0x1F,0x11,0x11,0x11 }, { 0x0E,0x04,0x04,0x04,0x04,0x04,0x0E },
		{ 0x07,0x02,0x02,0x02,0x02,0x12,0x0C }, { 0x11,0x12,0x14,0x18,0x14,0x12,0x11 }, { 0x10,0x10,0x10,0x10,0x10,0x10,0x1F },
		{ 0x11,0x1B,0x15,0x15,0x11,0x11,0x11 }, { 0x11,0x11,0x19,0x15,0x13,0x11,0x11 }, { 0x0E,0x11,0x11,0x11,0x11,0x11,0x0E },
		{ 0x1E,0x11,0x11,0x1E,0x10,0x10,0x10 }, { 0x0E,0x11,0x11,0x11,0x15,0x12,0x0D }, { 0x1E,0x11,0x11,0x1E,0x14,0x12,0x11 },
		{ 0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E }, { 0x1F,0x04,0x04,0x04,0x04,0x04,0x04 }, { 0x11,0x11,0x11,0x11,0x11,0x11,0x0E },
		{ 0x11,0x11,0x11,0x11,0x11,0x0A,0x04 }, { 0x11,0x11,0x11,0x15,0x15,0x15,0x0A }, { 0x11,0x11,0x0A,0x04,0x0A,0x11,0x11 },
		{ 0x11,0x11,0x11,0x0A,0x04,0x04,0x04 }, { 0x1F,0x01,0x02,0x04,0x08,0x10,0x1F } };
	static const uint8_t DASH[7] = { 0,0,0,0x1F,0,0,0 }, DOT[7] = { 0,0,0,0,0,0x0C,0x0C }, NONE[7] = {};
	if (c >= '0' && c <= '9') return D[c - '0'];
	if (c >= 'A' && c <= 'Z') return A[c - 'A'];
	if (c == '-') return DASH;
	if (c == '.') return DOT;
	return NONE;
}

// A picture being drawn: colours as floats, 0..255, and what blinks.
struct Canvas {
	int W, H;
	std::vector<float> r, g, b; std::vector<uint8_t> a;
	float S = 1;		// pixels to each unit we draw in: drawing is laid out in units, so a finer canvas only needs a bigger S
	Canvas(int w, int h, float s = 1) : W(w), H(h), r(size_t(w) * h), g(size_t(w) * h), b(size_t(w) * h), a(size_t(w) * h, 255), S(s) {}
	void put(int x, int y, float cr, float cg, float cb, float k, uint8_t blink = 255)
	{
		if (x < 0 || y < 0 || x >= W || y >= H || k <= 0) return;
		const size_t i = size_t(y) * W + x;
		k = std::min(k, 1.0f);
		r[i] += (cr - r[i]) * k; g[i] += (cg - g[i]) * k; b[i] += (cb - b[i]) * k;
		if (k > 0.5f) a[i] = blink;
	}
	// A rectangle with round corners, filled, or just its edge `line` wide. Soft edges a pixel wide.
	void box(float x0, float y0, float x1, float y1, float rad, const float* c, float line = 0, uint8_t blink = 255, float k = 1)
	{
		x0 *= S; y0 *= S; x1 *= S; y1 *= S; rad *= S; line *= S;
		const float cx = (x0 + x1) / 2, cy = (y0 + y1) / 2, hx = (x1 - x0) / 2, hy = (y1 - y0) / 2;
		for (int y = int(y0) - 1; y <= int(y1) + 1; y++) for (int x = int(x0) - 1; x <= int(x1) + 1; x++) {
			const float qx = std::fabs(x + 0.5f - cx) - (hx - rad), qy = std::fabs(y + 0.5f - cy) - (hy - rad);
			const float d = std::sqrt(std::max(qx, 0.0f) * std::max(qx, 0.0f) + std::max(qy, 0.0f) * std::max(qy, 0.0f)) + std::min(std::max(qx, qy), 0.0f) - rad;
			const float cover = line > 0 ? std::min(std::max(0.5f - (std::fabs(d + line / 2) - line / 2), 0.0f), 1.0f) : std::min(std::max(0.5f - d, 0.0f), 1.0f);
			put(x, y, c[0], c[1], c[2], cover * k, blink);
		}
	}
	void ring(float cx, float cy, float R, float line, const float* c, float a0 = 0, float a1 = 6.2831853f, float k = 1)
	{
		cx *= S; cy *= S; R *= S; line *= S;
		for (int y = int(cy - R - line); y <= int(cy + R + line); y++) for (int x = int(cx - R - line); x <= int(cx + R + line); x++) {
			const float dx = x + 0.5f - cx, dy = y + 0.5f - cy, d = std::fabs(std::sqrt(dx * dx + dy * dy) - R);
			float ang = std::atan2(dy, dx); if (ang < 0) ang += 6.2831853f;
			if (ang < a0 || ang > a1) continue;
			put(x, y, c[0], c[1], c[2], std::min(std::max(line / 2 + 0.5f - d, 0.0f), 1.0f) * k);
		}
	}
	// Words in the dot font: each dot a small square `dot` pixels across, with a gap round it.
	float text(float x, float y, const std::string& s, float dot, const float* c, uint8_t blink = 255)
	{
		for (char ch : s) {
			const uint8_t* G = glyph(ch);
			for (int row = 0; row < 7; row++) for (int col = 0; col < 5; col++) if (G[row] & (0x10 >> col))
				box(x + col * dot, y + row * dot, x + (col + 1) * dot - std::max(dot * 0.2f, 0.6f), y + (row + 1) * dot - std::max(dot * 0.2f, 0.6f), dot * 0.15f, c, 0, blink);
			x += 6 * dot;
		}
		return x;
	}
};

inline const float DARK[3] = { 10, 14, 24 };
inline const float CYAN[3] = { 70, 205, 255 }, AMBER[3] = { 255, 168, 52 }, CORAL[3] = { 255, 96, 70 }, MINT[3] = { 96, 255, 160 },
	VIOLET[3] = { 172, 128, 255 }, PALE[3] = { 196, 218, 255 }, DIM[3] = { 40, 70, 110 }, RED[3] = { 255, 50, 40 };

// One control screen, in the w x h rectangle at (ox, oy). `kind` picks its layout, `seed` its details.
inline void draw_console(Canvas& C, int ox, int oy, int w, int h, int kind, uint32_t seed)
{
	auto R = [&](int k) { return rnd01(seed, k); };
	uint8_t next_blink = 1;
	auto blinker = [&]() { next_blink = static_cast<uint8_t>(next_blink % 240 + 1 + (hash(seed, next_blink) % 7)); return next_blink; };
	const int s = int(C.S);
	for (int y = 0; y < h * s; y++) for (int x = 0; x < w * s; x++) {		// the glass: near black, a faint grid in it
		const float grid = ((x / s) % 32 == 0 || (y / s) % 32 == 0) ? 6.0f : 0.0f, v = 1 - 0.3f * y / (h * s);
		C.put(ox * s + x, oy * s + y, (5 + grid * 0.5f) * v, (7 + grid) * v, (13 + grid * 1.6f) * v, 1);
	}
	const float* edge = kind % 2 ? AMBER : CYAN;
	C.box(ox + 6, oy + 6, ox + w - 6, oy + h - 6, 14, edge, 2.5f);			// the frame round it
	C.box(ox + 6, oy + 6, ox + 120, oy + 30, 10, edge);						// a heading tab
	C.text(ox + 16, oy + 11, kind == 0 ? "ENV 07" : kind == 1 ? "NAV 3A" : kind == 2 ? "PWR 12" : "COM 44", 2, DARK);
	// a block of buttons, some of them blinking
	const float* bc[5] = { AMBER, CORAL, CYAN, MINT, VIOLET };
	const int bx = kind < 2 ? 14 : w - 14 - 4 * 34, by = 42;
	for (int j = 0; j < 4; j++) for (int i = 0; i < 4; i++) {
		const int k = j * 4 + i;
		const float* c = bc[hash(seed, 100 + k) % 5];
		const bool blink = R(200 + k) < 0.3f;
		C.box(ox + bx + i * 34, oy + by + j * 22, ox + bx + i * 34 + 28, oy + by + j * 22 + 15, 5, c, 0, blink ? blinker() : 255, R(300 + k) < 0.2f ? 0.35f : 1);
	}
	// a bar graph
	const int gx = kind < 2 ? 170 : 14, gy = 42, gw = 150, gh = 86;
	C.box(ox + gx, oy + gy, ox + gx + gw, oy + gy + gh, 6, DIM, 1.5f);
	for (int i = 0; i < 12; i++) {
		const float v = 0.2f + 0.75f * R(400 + i), x0 = ox + gx + 8 + i * 11.5f;
		C.box(x0, oy + gy + gh - 6 - v * (gh - 14), x0 + 7, oy + gy + gh - 6, 1.5f, v > 0.8f ? CORAL : kind % 2 ? AMBER : MINT, 0, R(450 + i) < 0.15f ? blinker() : 255);
	}
	// a wave
	const int wx = 14, wy = 150, ww = w / 2 - 20, wh = 60;
	C.box(ox + wx, oy + wy, ox + wx + ww, oy + wy + wh, 6, DIM, 1.5f);
	const float f1 = 2 + 3 * R(500), f2 = 7 + 6 * R(501), p = 6.28f * R(502);
	for (int xp = 4 * s; xp < (ww - 4) * s; xp++) {		// in pixels
		const float t = xp / float(ww * s), yv = 0.5f + 0.32f * std::sin(6.2831853f * f1 * t + p) * (0.6f + 0.4f * std::sin(6.2831853f * f2 * t));
		const float y = (oy + wy + wh * yv) * s;
		for (int dy = -3 * s; dy <= 3 * s; dy++) C.put((ox + wx) * s + xp, int(y) + dy, kind == 2 ? AMBER[0] : CYAN[0], kind == 2 ? AMBER[1] : CYAN[1], kind == 2 ? AMBER[2] : CYAN[2], 1.6f * s - std::fabs(int(y) + dy + 0.5f - y));
	}
	// a dial
	const float dcx = ox + w * 0.78f, dcy = oy + 180, dR = 34;
	C.ring(dcx, dcy, dR, 2, DIM);
	C.ring(dcx, dcy, dR - 7, 5, kind % 2 ? CYAN : AMBER, 0.4f, 0.4f + 4.5f * R(600));
	for (int i = 0; i < 12; i++) {
		const float a = i * 6.2831853f / 12;
		for (float u = dR + 3; u < dR + 8; u += 0.5f / s) for (float v = -0.5f; v <= 0.5f; v += 1.0f / s)
			C.put(int((dcx + u * std::cos(a) - v * std::sin(a)) * s), int((dcy + u * std::sin(a) + v * std::cos(a)) * s), PALE[0], PALE[1], PALE[2], 0.8f);
	}
	C.box(dcx - 4, dcy - 4, dcx + 4, dcy + 4, 4, CORAL, 0, blinker());
	// rows of codes
	const int tx = kind < 2 ? 340 : 180, ty = 44;
	for (int row = 0; row < 7; row++) {
		std::string s;
		for (int k = 0; k < 7; k++) { const uint32_t v = hash(seed, 700 + row * 10 + k); s += k == 2 ? '-' : char(v % 3 ? '0' + v % 10 : 'A' + v % 26); }
		C.text(ox + tx, oy + ty + row * 12, s, 1.5f, row == 3 ? AMBER : PALE, row == 5 ? blinker() : 255);
	}
	// a strip of small lights along the foot
	for (int i = 0; i < 16; i++) {
		const float* c = bc[hash(seed, 800 + i) % 5];
		C.box(ox + w / 2 + 6 + i * 14, oy + h - 26, ox + w / 2 + 6 + i * 14 + 9, oy + h - 18, 3, c, 0, R(850 + i) < 0.5f ? blinker() : 255, R(870 + i) < 0.3f ? 0.3f : 1);
	}
}

inline void draw_sign(Canvas& C, int ox, int oy, int w, int h, const char* big, const char* small, const float* ink, const float* bar)
{
	for (int y = 0; y < h * int(C.S); y++) for (int x = 0; x < w * int(C.S); x++) C.put(int(ox * C.S) + x, int(oy * C.S) + y, 8, 9, 12, 1);
	C.box(ox + 6, oy + 8, ox + 30, oy + h - 8, 8, bar);
	C.box(ox + w - 30, oy + 8, ox + w - 6, oy + h - 8, 8, bar);
	const float dot = 7;
	const float wide = std::string(big).size() * 6 * dot;
	C.text(ox + (w - wide) / 2, oy + 16, big, dot, ink);
	const float dot2 = 3.2f, wide2 = std::string(small).size() * 6 * dot2;
	C.text(ox + (w - wide2) / 2, oy + h - 34, small, dot2, PALE);
}

// One button of a lift's panel, 512 x 128. `lit`: 1 = bright, less = dimmer.
inline void draw_button(Canvas& C, int ox, int oy, const char* big, const char* small, const float* c, float lit)
{
	const float bg[3] = { 4, 6, 11 }, face[3] = { c[0] * 0.16f * lit + 5, c[1] * 0.16f * lit + 7, c[2] * 0.16f * lit + 12 }, ink[3] = { c[0] * (0.2f + 0.8f * lit), c[1] * (0.2f + 0.8f * lit), c[2] * (0.2f + 0.8f * lit) };
	C.box(ox - 1, oy - 1, ox + 513, oy + 129, 0, bg);
	C.box(ox + 8, oy + 8, ox + 504, oy + 120, 30, face);
	C.box(ox + 8, oy + 8, ox + 504, oy + 120, 30, ink, 4);
	C.box(ox + 26, oy + 28, ox + 62, oy + 100, 14, ink);
	const float grey[3] = { PALE[0] * (0.2f + 0.7f * lit), PALE[1] * (0.2f + 0.7f * lit), PALE[2] * (0.2f + 0.7f * lit) };
	C.text(ox + 84, oy + 30, big, 5.4f, ink);
	C.text(ox + 84, oy + 82, small, 3, grey);
}

// The shuttle dock's floor, 1024 x 1024 for the whole of it (across: west to east; down: from the lift to the stars):
// big pale plates, a landing ring, a lane from the lift, and a striped line before the way out.
inline void draw_dock_floor(Canvas& C)
{
	const int W = C.W, H = C.H; const float S = C.S;
	auto line = [](float d, float half) { return std::min(std::max(half + 0.5f - std::fabs(d), 0.0f), 1.0f); };
	for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
		const float X = (x + 0.5f) / S, Y = (y + 0.5f) / S;
		const float px = X / 73.142857f, py = Y / 64.0f;		// a plate is 100 across in the world, near enough
		const float tone = 0.97f + 0.06f * rnd01(hash(uint32_t(px), uint32_t(py)), 9);
		float r = 122 * tone, g = 127 * tone, b = 134 * tone;
		const float ex = (px - std::floor(px + 0.5f)) * 73.142857f * S, ey = (py - std::floor(py + 0.5f)) * 64.0f * S;
		const float seam = std::max(line(ex, 0.7f * S * 0.5f), line(ey, 0.7f * S * 0.5f)) * 0.45f;
		r *= 1 - seam; g *= 1 - seam; b *= 1 - seam;
		C.put(x, y, r, g, b, 1);
	}
	const float YELLOW[3] = { 205, 150, 30 }, INK[3] = { 34, 36, 42 }, TEAL[3] = { 40, 105, 140 };
	// the landing ring: round in the world, so wider across the picture (1400 across, 1640 long)
	const float cx = 512, cy = 542, kx = 1400 / 1024.0f, ky = 1640 / 1024.0f;
	for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
		const float X = (x + 0.5f) / S, Y = (y + 0.5f) / S, dx = (X - cx) * kx, dy = (Y - cy) * ky, d = std::sqrt(dx * dx + dy * dy);
		C.put(x, y, YELLOW[0], YELLOW[1], YELLOW[2], line((d - 400) * S * 0.7f, 6 * S * 0.7f) * 0.95f);
		C.put(x, y, TEAL[0], TEAL[1], TEAL[2], line((d - 376) * S * 0.7f, 3 * S * 0.7f) * 0.9f);
		if (Y > 968 && Y < 990) { const float k = std::fmod(X * kx + Y * ky, 56.0f); C.put(x, y, k < 28 ? YELLOW[0] : INK[0], k < 28 ? YELLOW[1] : INK[1], k < 28 ? YELLOW[2] : INK[2], 0.95f); }
	}
	for (float s : { -1.0f, 1.0f }) C.box(cx + s * 58 - 2.5f, 6, cx + s * 58 + 2.5f, 290, 1, YELLOW, 0, 255, 0.95f);		// the lane
}

// What has been drawn, as a texture.
template <class Texture, class Pixel>
inline void to_texture(Texture& T, const Canvas& C, Pixel)
{
	const int W = C.W, H = C.H;
	T = Texture();
	T.colour_mips.push_back({ W, H, std::vector<Pixel>(size_t(W) * H) });
	T.bmWidth = W; T.bmHeight = H;
	T.bmBytesPixel = 4; T.bmBitsPixel = 32; T.bmWidthBytes = W * 4;
	for (size_t i = 0; i < size_t(W) * H; i++) {
		Pixel& p = T.colour_mips[0].c[i];
		p.r = static_cast<uint8_t>(std::min(std::max(C.r[i], 0.0f), 255.0f));
		p.g = static_cast<uint8_t>(std::min(std::max(C.g[i], 0.0f), 255.0f));
		p.b = static_cast<uint8_t>(std::min(std::max(C.b[i], 0.0f), 255.0f));
		p.a = C.a[i];
	}
}

template <class Texture, class Pixel>
inline bool make_texture(Texture& T, const std::string& name, Pixel)
{
	if (name != "made:console" && name != "made:signs" && name != "made:signs2" && name != "made:krill" && name != "made:flipper" && name != "made:fluke" && name != "made:whale" && name != "made:lift" && name != "made:dock" && name != "made:dockfloor") return false;
	const int S = name == "made:whale" || name == "made:krill" || name == "made:flipper" || name == "made:fluke" ? 1 : name == "made:lift" || name == "made:dockfloor" ? 2 : 4, W = 1024 * S, H = (name == "made:dockfloor" || name == "made:lift" ? 1024 : 512) * S;		// laid out in 1024 x 512 units, drawn at four times that
	Canvas C(W, H, S);
	if (name == "made:console") for (int k = 0; k < 4; k++) draw_console(C, (k % 2) * 512, (k / 2) * 256, 512, 256, k, 1000 + k * 77);
	else if (name == "made:lift") {		// left, the buttons lit; right, the same ones grey. Room for eight
		static const float GREY[3] = { 120, 126, 136 };
		static const struct { const char* big, * small; const float* c; } B[5] = { { "SHUTTLE DOCK", "DECK 07  STERN", AMBER }, { "CORRIDOR", "DECK 07  SECTION 12", CYAN }, { "CARGO BAY 2", "DECK 12", MINT }, { "BRIDGE", "NOT IN SERVICE", VIOLET }, { "ENGINEERING", "NOT IN SERVICE", CORAL } };
		for (int k = 0; k < 5; k++) { draw_button(C, 0, k * 128, B[k].big, B[k].small, B[k].c, 1); draw_button(C, 512, k * 128, B[k].big, B[k].small, GREY, k < 3 ? 0.45f : 0.2f); }
	}
	else if (name == "made:dockfloor") draw_dock_floor(C);
	else if (name == "made:dock") {
		draw_sign(C, 0, 0, 1024, 128, "TURBOLIFT", "ALL DECKS", AMBER, CYAN);
		draw_sign(C, 0, 128, 1024, 128, "SHUTTLE DOCK", "DECK 07  STERN", PALE, CYAN);
		draw_sign(C, 0, 256, 1024, 128, "FORCE FIELD", "KEEP BEHIND THE STRIPED LINE", CYAN, AMBER);
		draw_button(C, 0, 384, "KEA", "SHUTTLE 01", PALE, 1);
		draw_button(C, 512, 384, "", "", PALE, 0.25f);
	}
	else if (name == "made:signs2") {
		draw_sign(C, 0, 0, 1024, 128, "CARGO 2", "GRACIE - QUIET PLEASE", CYAN, AMBER);
		draw_sign(C, 0, 128, 1024, 128, "TA-1986", "TRANSPARENT ALUMINIUM", PALE, CYAN);
		draw_sign(C, 0, 256, 1024, 128, "GEORGE", "AND GRACIE", AMBER, MINT);
		draw_sign(C, 0, 384, 1024, 128, "DECK 12", "CARGO BAY 2", AMBER, CYAN);
	}
	else if (name == "made:krill") {		// the sign over the red button: a hazard-striped edge, big red letters, and arrows down to it
		const float CREAM[3] = { 250, 240, 205 }, INK[3] = { 205, 22, 16 };
		for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) { const bool k = ((x + y) / 48) % 2; C.put(x, y, k ? 24.0f : 250.0f, k ? 22.0f : 190.0f, k ? 20.0f : 20.0f, 1); }
		C.box(38, 38, W - 38.0f, H - 38.0f, 26, CREAM);
		auto words = [&](const std::string& s, float y, float dot) {		// solid letters: no gaps between the dots
			float x = W / 2 - (s.size() * 6 - 1) * dot / 2;
			for (char ch : s) { for (int row = 0; row < 7; row++) for (int col = 0; col < 5; col++) if (glyph(ch)[row] & (0x10 >> col)) C.box(x + col * dot, y + row * dot, x + (col + 1) * dot, y + (row + 1) * dot, 0, INK); x += 6 * dot; }
		};
		words("ADD", 66, 25); words("KRILL", 272, 25);
		for (float ax : { 165.0f, W - 165.0f }) {
			C.box(ax - 24, 70, ax + 24, 160, 6, INK);
			for (int y = 150; y < 240; y++) for (int x = -100; x <= 100; x++) C.put(int(ax) + x, y, INK[0], INK[1], INK[2], (240 - y) * 0.85f - std::fabs(float(x)));
		}
	}
	else if (name == "made:flipper" || name == "made:fluke") {		// across: from the body to the tip. Down: the top from its back edge to its front, then underneath, back again
		auto noise = [](float x, float y, uint32_t s) {		// smooth, 0 to 1
			const int ix = int(std::floor(x)), iy = int(std::floor(y)); float u = x - ix, v = y - iy; u = u * u * (3 - 2 * u); v = v * v * (3 - 2 * v);
			auto h = [&](int a, int b) { return rnd01(hash(uint32_t(a + 1000), uint32_t(b + 1000)), s); };
			return (h(ix, iy) * (1 - u) + h(ix + 1, iy) * u) * (1 - v) + (h(ix, iy + 1) * (1 - u) + h(ix + 1, iy + 1) * u) * v;
		};
		for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
			const float u = (x + 0.5f) / W, v = (y + 0.5f) / H; const bool top = v < 0.5f;
			const float edge = std::fabs(v - 0.5f) * 2;		// 0 at the front edge, 1 at the back
			const float n = 0.55f * noise(u * 14, v * 9, 1) + 0.3f * noise(u * 34, v * 22, 2) + 0.15f * noise(u * 90, v * 60, 3);
			float dark = top ? 1.15f - 2.1f * u + 0.5f * edge : 0.35f - 2.2f * u;		// dark where it joins the body, further along on top
			if (name == "made:fluke") {
				const float rim = std::max(std::max(edge - 0.7f, 0.0f) / 0.3f, std::max(0.12f - edge, 0.0f) / 0.12f);
				dark = top ? 2.0f : 0.05f + 0.9f * rim + std::max(u - 0.8f, 0.0f) * 3 + std::max(0.2f - u, 0.0f) * 4;
			}
			dark = std::min(std::max((dark + (n - 0.5f) * 2.4f) * 1.6f, 0.0f), top ? 0.95f : name == "made:fluke" ? 0.9f : 0.6f);
			const float fleck = std::max(noise(u * 120, v * 80, 4) - 0.8f, 0.0f) * 2;
			const float k = std::min(std::max(dark, fleck), 1.0f), grain = 0.94f + 0.12f * noise(u * 200, v * 40, 5);
			C.put(x, y, (150 - 118 * k) * grain, (154 - 119 * k) * grain, (156 - 114 * k) * grain, 1);
		}
	}
	else if (name == "made:whale") {		// a humpback's skin, top to bottom on a ball (see sphere_uv): dark grey above, pale below
		for (int y = 0; y < H; y++) {
			const float v = 1 - (y + 0.5f) / H;		// v: 1 at the top of the ball
			const float k = std::min(std::max((0.42f - v) / 0.14f, 0.0f), 1.0f), pale = k * k * (3 - 2 * k);
			const float sheen = 0.9f + 0.1f * v;
			for (int x = 0; x < W; x++) C.put(x, y, (26 + 178 * pale) * sheen, (29 + 174 * pale) * sheen, (35 + 165 * pale) * sheen, 1);
		}
	}
	else {
		draw_sign(C, 0, 0, 1024, 128, "DECK 07", "SECTION 12  FORWARD", AMBER, CYAN);
		draw_sign(C, 0, 128, 1024, 128, "DECK 07", "SECTION 12  AFT", AMBER, CYAN);
		draw_sign(C, 0, 256, 1024, 128, "07-0344", "OBSERVATION GALLERY", PALE, VIOLET);
		draw_sign(C, 0, 384, 1024, 128, "SEALED", "AUTHORISED CREW ONLY", RED, CORAL);
	}
	to_texture(T, C, Pixel{});
	T.filename = name;
	return true;
}

// How lit a screen's texel is now, from its alpha (see above): steady, or one of the blinkers, each with a rate
// and a moment of its own; some flash, some pulse.
inline float blink(uint8_t a, float t)
{
	if (a >= 250) return 1;
	const float rate = 0.4f + (a % 9) * 0.27f, phase = a * 0.618f, x = t * rate + phase;
	if (a % 3 == 0) return 0.55f + 0.45f * std::sin(6.2831853f * x);		// a slow pulse
	return x - std::floor(x) < (a % 2 ? 0.5f : 0.75f) ? 1.0f : 0.12f;		// on and off
}

// Now and then the deep flares up: 0 most of the time, up to 1.
inline float warp_flash(float t)
{
	const float beat = t * 0.23f, fl = std::max(0.0f, std::sin(6.2831853f * beat) * std::sin(6.2831853f * beat * 2.7f + 1.3f));
	return fl * fl * fl;
}
// How bright the light coming in through a window is, against its steady colour: it flickers as streaks go by,
// and flares with the deep.
inline float warp_light(float t, int window)
{
	const float s = 0.5f + 0.5f * std::sin(t * 9.1f + window * 1.7f) * std::sin(t * 3.3f + window * 0.9f);
	return 0.75f + 0.35f * s * s + 1.6f * warp_flash(t);
}

// Space at warp, seen along unit direction d, at time t (seconds). The ship goes towards `ahead` (unit). Colours 0..1+.
inline void warp_colour(float dx, float dy, float dz, float ax, float ay, float az, float t, float& R, float& G, float& B)
{
	const float c = std::max(-1.0f, std::min(1.0f, dx * ax + dy * ay + dz * az));
	const float a = std::acos(c);											// from straight ahead: 0 to pi
	// round the line of travel: two directions square to it
	float ux = 0, uy = -1, uz = 0;											// up (y is down)
	const float k = ux * ax + uy * ay + uz * az; ux -= k * ax; uy -= k * ay; uz -= k * az;
	const float ul = std::sqrt(ux * ux + uy * uy + uz * uz); ux /= ul; uy /= ul; uz /= ul;
	const float vx = ay * uz - az * uy, vy = az * ux - ax * uz, vz = ax * uy - ay * ux;
	const float phi = std::atan2(dx * ux + dy * uy + dz * uz, dx * vx + dy * vy + dz * vz);		// -pi..pi
	const float s = std::sin(a);
	// the deep: dark blue, a glow ahead and a fainter one behind, and a flash now and then
	const float ahead = std::exp(-a * a * 5.0f), behind = std::exp(-(3.14159f - a) * (3.14159f - a) * 3.0f);
	const float flash = warp_flash(t) * 0.6f;
	R = 0.006f + 0.25f * ahead + 0.05f * behind + 0.05f * flash;
	G = 0.008f + 0.35f * ahead + 0.04f * behind + 0.08f * flash;
	B = 0.025f + 0.9f * ahead + 0.12f * behind + 0.22f * flash;
	// a faint swirl of colour, as if the space round the ship were bent
	const float sw = 0.5f + 0.5f * std::sin(phi * 3 + std::log(std::max(std::tan(a / 2), 1e-3f)) * 2.0f - t * 1.7f);
	R += 0.025f * sw * s; G += 0.01f * sw * s; B += 0.05f * sw * s;
	// the streaks: each a star in a thin slice round the line of travel, rushing out from ahead. Where along it
	// they are goes as log(tan(a/2)), so they speed up as they come past.
	const float u = std::log(std::max(std::tan(a / 2), 1e-4f));
	for (int layer = 0; layer < 5; layer++) {
		const int M = 70 + layer * 41;
		const float f = (phi + 3.14159265f) / 6.2831853f * M;
		const int cell = static_cast<int>(std::floor(f)) % M;
		const uint32_t id = hash(static_cast<uint32_t>(cell), static_cast<uint32_t>(layer + 1));
		for (int star = 0; star < 2; star++) {
			const uint32_t h = hash(id, static_cast<uint32_t>(star + 7));
			const float off = 0.15f + 0.7f * rnd01(h, 1);
			const float width = (0.0016f + 0.0026f * rnd01(h, 2)) / std::max(s, 0.05f);	// radians round, made a set width across
			const float dphi = (f - std::floor(f) - off) * 6.2831853f / M;
			if (std::fabs(dphi) > 3 * width) continue;
			const float speed = 0.18f + 0.3f * rnd01(h, 3), q = t * speed + rnd01(h, 4);
			const float head = -4.5f + 8.0f * (q - std::floor(q)), len = 0.25f + 0.45f * (head + 4.5f) / 8;
			if (u > head || u < head - len) continue;
			const float along = (u - (head - len)) / len, across = std::exp(-(dphi * dphi) / (width * width));
			const float bright = (0.6f + 1.6f * rnd01(h, 5)) * along * along * across * std::min((head + 4.5f) * 0.6f, 1.0f);
			const float tint = rnd01(h, 6);
			R += bright * (tint < 0.2f ? 1.0f : 0.75f); G += bright * (tint < 0.2f ? 0.7f : 0.85f); B += bright;
		}
	}
}

}	// namespace ship
