#pragma once
// The plaques in the West Hall, and the board on the rope: drawn by the program, like the starship's signs (see starship.h).
//   "made:plaques"   four, two across and two down, each twice as wide as it's high:
//                    the Cornell room, the marble David, the room for splitting light, which isn't built yet, and UNDER CONSTRUCTION.
// The lettering is ours too: each letter a few strokes, 10 high, y down, drawn with a round pen.

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include "starship.h"

namespace plaque {

struct P { float x, y; };
typedef std::vector<std::vector<P>> Strokes;

// A letter's strokes, and how wide it is.
inline float letter(char c, Strokes& s)
{
	s.clear();
	auto arc = [](float x, float y, float rx, float ry, float from, float to) {		// degrees, from the right, the way a clock goes
		std::vector<P> p; const int n = 14;
		for (int k = 0; k <= n; k++) { const float a = (from + (to - from) * k / n) * 0.0174533f; p.push_back({ x + rx * std::cos(a), y + ry * std::sin(a) }); }
		return p;
	};
	auto join = [](std::vector<P> a, const std::vector<P>& b) { a.insert(a.end(), b.begin(), b.end()); return a; };
	switch (c) {
	case 'A': s = { { {0,10},{4,0},{8,10} }, { {1.4f,6.6f},{6.6f,6.6f} } }; return 8;
	case 'B': s = { join(join({ {0,5},{0,0} }, arc(3.6f, 2.4f, 2.4f, 2.4f, -90, 90)), { {0,4.8f} }), join(join({ {0,4.8f},{0,10} }, arc(3.9f, 7.4f, 2.7f, 2.6f, 90, -90)), { {0,4.8f} }) }; return 6.6f;
	case 'C': s = { arc(4.4f, 5, 4.4f, 5, -45, -315) }; return 7.8f;
	case 'D': s = { join(join({ {0,10},{0,0} }, arc(2.8f, 5, 4.6f, 5, -90, 90)), { {0,10} }) }; return 7.4f;
	case 'E': s = { { {5.6f,0},{0,0},{0,10},{5.6f,10} }, { {0,4.8f},{4.8f,4.8f} } }; return 5.6f;
	case 'F': s = { { {5.6f,0},{0,0},{0,10} }, { {0,4.8f},{4.6f,4.8f} } }; return 5.6f;
	case 'G': s = { join(arc(4.6f, 5, 4.6f, 5, -45, -325), { {8.4f,5.4f},{5.2f,5.4f} }) }; return 8.6f;
	case 'H': s = { { {0,0},{0,10} }, { {7,0},{7,10} }, { {0,4.8f},{7,4.8f} } }; return 7;
	case 'I': s = { { {0,0},{0,10} } }; return 0;
	case 'J': s = { join({ {4.6f,0},{4.6f,7.4f} }, arc(2.3f, 7.4f, 2.3f, 2.6f, 0, 170)) }; return 4.6f;
	case 'K': s = { { {0,0},{0,10} }, { {6.4f,0},{0,6} }, { {2.4f,3.9f},{6.8f,10} } }; return 6.8f;
	case 'L': s = { { {0,0},{0,10},{5.4f,10} } }; return 5.4f;
	case 'M': s = { { {0,10},{0.6f,0},{4.5f,7.4f},{8.4f,0},{9,10} } }; return 9;
	case 'N': s = { { {0,10},{0,0},{7.2f,10},{7.2f,0} } }; return 7.2f;
	case 'O': s = { arc(4.7f, 5, 4.7f, 5, 0, 360) }; return 9.4f;
	case 'P': s = { join(join({ {0,10},{0,0} }, arc(3.6f, 2.8f, 2.7f, 2.8f, -90, 90)), { {0,5.6f} }) }; return 6.3f;
	case 'Q': s = { arc(4.7f, 5, 4.7f, 5, 0, 360), { {5.6f,7},{9,10.8f} } }; return 9.4f;
	case 'R': s = { join(join({ {0,10},{0,0} }, arc(3.6f, 2.7f, 2.7f, 2.7f, -90, 90)), { {0,5.4f} }), { {3.4f,5.4f},{6.8f,10} } }; return 6.8f;
	case 'S': s = { join(arc(3, 2.5f, 2.8f, 2.5f, -30, -250), arc(3, 7.4f, 3, 2.6f, -70, 155)) }; return 6;
	case 'T': s = { { {0,0},{7,0} }, { {3.5f,0},{3.5f,10} } }; return 7;
	case 'U': s = { join(join({ {0,0},{0,6.6f} }, arc(3.4f, 6.6f, 3.4f, 3.4f, 180, 0)), { {6.8f,0} }) }; return 6.8f;
	case 'V': s = { { {0,0},{4,10},{8,0} } }; return 8;
	case 'W': s = { { {0,0},{2.8f,10},{5.6f,1.4f},{8.4f,10},{11.2f,0} } }; return 11.2f;
	case 'X': s = { { {0,0},{7,10} }, { {7,0},{0,10} } }; return 7;
	case 'Y': s = { { {0,0},{3.6f,5},{7.2f,0} }, { {3.6f,5},{3.6f,10} } }; return 7.2f;
	case 'Z': s = { { {0,0},{6.6f,0},{0,10},{6.6f,10} } }; return 6.6f;
	case '0': s = { arc(3.2f, 5, 3.2f, 5, 0, 360) }; return 6.4f;
	case '1': s = { { {0,2.2f},{2.6f,0},{2.6f,10} } }; return 2.6f;
	case '2': s = { join(arc(3, 2.9f, 2.9f, 2.9f, -170, 30), { {0,10},{6,10} }) }; return 6;
	case '3': s = { join(arc(2.8f, 2.5f, 2.5f, 2.5f, -150, 90), arc(2.8f, 7.4f, 3, 2.6f, -90, 150)) }; return 5.8f;
	case '4': s = { { {4.8f,10},{4.8f,0},{0,7},{6.4f,7} } }; return 6.4f;
	case '5': s = { join({ {5.2f,0},{0.8f,0},{0.4f,4.4f} }, arc(2.8f, 6.8f, 3, 3.2f, -110, 145)) }; return 5.8f;
	case '6': s = { { {4.6f,0},{0.8f,5} }, arc(3, 6.9f, 3, 3.1f, 0, 360) }; return 6;
	case '7': s = { { {0,0},{6,0},{2,10} } }; return 6;
	case '8': s = { arc(3, 2.4f, 2.5f, 2.4f, 0, 360), arc(3, 7.4f, 3, 2.6f, 0, 360) }; return 6;
	case '9': s = { { {1.4f,10},{5.2f,5} }, arc(3, 3.1f, 3, 3.1f, 0, 360) }; return 6;
	case '.': s = { { {0,10},{0,10} } }; return 0;
	case ',': s = { { {0.6f,9.8f},{0,11.6f} } }; return 0.6f;
	case ':': s = { { {0,3.6f},{0,3.6f} }, { {0,9.4f},{0,9.4f} } }; return 0;
	case '\'': s = { { {0.4f,0},{0,2.4f} } }; return 0.4f;
	case '-': s = { { {0,5.4f},{3.6f,5.4f} } }; return 3.6f;
	default: return 2.6f;		// a space
	}
}

// Words `high` tall with a pen `pen` wide, from (x, y), their top left. Returns where they end. `k` = 0: only measured.
inline float words(ship::Canvas& C, float x, float y, const std::string& text, float high, float pen, const float* ink, float k = 1)
{
	const float z = high / 10, gap = 2.7f * z; Strokes s;
	for (char ch : text) {
		const float w = letter(ch, s) * z;
		if (k > 0) for (auto& line : s) {
			float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
			for (auto& p : line) { x0 = std::min(x0, p.x); x1 = std::max(x1, p.x); y0 = std::min(y0, p.y); y1 = std::max(y1, p.y); }
			const float S = C.S, r = pen / 2;
			for (int j = int((y + y0 * z - r) * S) - 1; j <= int((y + y1 * z + r) * S) + 1; j++) for (int i = int((x + x0 * z - r) * S) - 1; i <= int((x + x1 * z + r) * S) + 1; i++) {
				const float px = (i + 0.5f) / S, py = (j + 0.5f) / S; float near2 = 1e9f;		// how far from the whole stroke, so joins don't show
				for (size_t n = 0; n + 1 < line.size(); n++) {
					const float ax = x + line[n].x * z, ay = y + line[n].y * z, ex = x + line[n + 1].x * z - ax, ey = y + line[n + 1].y * z - ay, len2 = ex * ex + ey * ey;
					const float t = len2 > 0 ? std::min(std::max(((px - ax) * ex + (py - ay) * ey) / len2, 0.0f), 1.0f) : 0, dx = ax + ex * t - px, dy = ay + ey * t - py;
					near2 = std::min(near2, dx * dx + dy * dy);
				}
				C.put(i, j, ink[0], ink[1], ink[2], std::min(std::max((r - std::sqrt(near2)) * S + 0.5f, 0.0f), 1.0f) * k);
			}
		}
		x += w + gap;
	}
	return x - gap;
}
inline float width(ship::Canvas& C, const std::string& text, float high) { return words(C, 0, 0, text, high, 1, nullptr, 0); }

struct Key { const char* key, * name, * what; };

// One plaque, 512 x 256: a dark plate with a thin gold line round it, what the room shows, then a row for each key.
inline void draw(ship::Canvas& C, float ox, float oy, const char* title, std::vector<const char*> about, std::vector<Key> keys)
{
	static const float PLATE[3] = { 20, 22, 27 }, GOLD[3] = { 214, 170, 92 }, CREAM[3] = { 238, 232, 216 }, SOFT[3] = { 176, 174, 168 };
	C.box(ox, oy, ox + 512, oy + 256, 0, PLATE);
	C.box(ox + 7, oy + 7, ox + 505, oy + 249, 5, GOLD, 1.2f);
	words(C, ox + 26, oy + 24, title, 19, 2.6f, GOLD);
	float y = oy + 56;
	float high = 11.2f;		// as big as fits its longest line
	for (auto* line : about) if (*line) high = std::min(high, 460 / width(C, line, 1));
	for (auto* line : about) { words(C, ox + 26, y, line, high, high * 0.13f, CREAM); y += high * 1.75f; }
	y += 7;
	for (auto& k : keys) {
		C.box(ox + 26, y - 4, ox + 63, y + 16.5f, 4, GOLD, 1.2f);		// a key
		words(C, ox + 44.5f - width(C, k.key, 10.5f) / 2, y + 1, k.key, 10.5f, 1.5f, GOLD);
		const float x = words(C, ox + 75, y + 1, k.name, 10.5f, 1.5f, CREAM);
		words(C, x + 12, y + 2, k.what, 9, 1.15f, SOFT);
		y += 24;
	}
}

template <class Texture, class Pixel>
inline bool make_texture(Texture& T, const std::string& name, Pixel)
{
	if (name != "made:plaques") return false;
	const int S = 3, W = 1024 * S, H = 512 * S;
	ship::Canvas C(W, H, S);
	draw(C, 0, 0, "THE CORNELL ROOM", { "ONE LAMP, AND LIGHT THAT BOUNCES FROM WALL TO", "WALL. RED AND GREEN TINT THE WHITE BLOCKS." }, {
		{ "F3", "GLOBAL ILLUMINATION", "THE BOUNCED LIGHT" }, { "F4", "AMBIENT OCCLUSION", "SHADE IN CORNERS" }, { "F7", "SOFT SHADOWS", "THREE SIZES, THEN HARD" },
		{ "F2", "EMISSIVE MATERIALS", "THINGS THAT GLOW" }, { "F8", "BLOOM", "THE HAZE ROUND THE LAMP" } });
	draw(C, 512, 0, "THE MARBLE DAVID", { "LIGHT SOAKS A LITTLE WAY INTO MARBLE AND COMES", "OUT NEARBY, SO ITS SHADOWS HAVE SOFT EDGES." }, {
		{ "F9", "SUBSURFACE SCATTERING", "LIGHT INSIDE THE MARBLE" }, { "F7", "SOFT SHADOWS", "THREE SIZES, THEN HARD" }, { "F4", "AMBIENT OCCLUSION", "SHADE IN THE FOLDS" } });
	draw(C, 0, 256, "SPLITTING LIGHT", { "GLASS BENDS BLUE LIGHT MORE THAN RED, SO WHITE", "LIGHT COMES OUT AS A RAINBOW. A LENS DOES IT TOO,", "WHICH PUTS COLOURED FRINGES ROUND WHAT YOU SEE.", "", "THIS ROOM IS STILL BEING BUILT, SO IT HAS", "NO KEYS TO TRY YET." }, {});
	static const float YELLOW[3] = { 246, 190, 30 }, BLACK[3] = { 20, 20, 22 };
	for (int y = 256 * S; y < H; y++) for (int x = 512 * S; x < W; x++) { const bool k = ((x + y) / (26 * S)) % 2; const float* c = k ? BLACK : YELLOW; C.put(x, y, c[0], c[1], c[2], 1.0f); }
	C.box(512 + 22, 256 + 22, 1024 - 22, 512 - 22, 8, YELLOW);
	for (int k = 0; k < 2; k++) { const char* w = k ? "CONSTRUCTION" : "UNDER"; const float high = k ? 37.0f : 58.0f; words(C, 768 - width(C, w, high) / 2, k ? 412.0f : 316.0f, w, high, k ? 7.5f : 10.5f, BLACK); }
	ship::to_texture(T, C, Pixel{});
	T.filename = name;
	T.filename = name;
	return true;
}

}
