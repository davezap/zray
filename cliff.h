#pragma once
#include "rock.h"
// A wall of rugged rock along the way in: the rooms are inside it. Included by terrain.h.
//
// The land is a grid of heights, which can't make a steep face: a few long thin triangles, and no overhangs. So the cliff
// is a grid stood on its side: for each place along it (x) and each height, how far out the rock comes (z). A row of the grid
// is a share of the way up, so the top can be as jagged as it likes. Its triangles go in the same tree as the land's.
struct Cliff : RockDice
{
	bool on = false;
	float level = 100, front = 0, high = 4000, cell = 26;		// y of the flat land; z of the way in, where the rock is flat behind its stone front; how high the rock goes
	float flat[3] = {};			// that stone front: x0, x1, and how high
	float hole[4] = {};			// the way in: x0, x1, y0, y1
	static constexpr float DEEP = 70;		// it starts this far under the grass
	struct Corner { Vec3 at, up; float tint, green; float sun = 1; };		// up: out of the rock. green: how much grass grows there
	std::vector<float> xs, vs, tops, foot; std::vector<int> x_at, v_at;		// x_at, v_at: which line starts each strip, so finding one is quick
	 std::vector<Corner> corners;

	static float ridge(float x, float y, unsigned seed) { return 1 - std::fabs(2 * lumps(x, y, seed) - 1); }		// 0..1, sharp along its crests
	// Broken rock: slabs, each with a face of its own at its own tilt.
	static float slabs(float x, float y, unsigned seed)
	{
		const int i = static_cast<int>(std::floor(x)), j = static_cast<int>(std::floor(y)); float best = 1e9f; unsigned who = 0; float dx = 0, dy = 0;
		for (int b = -1; b <= 1; b++) for (int a = -1; a <= 1; a++) {
			const float px = i + a + dice(i + a, j + b, seed) - x, py = j + b + dice(i + a, j + b, seed + 1) - y, d = px * px + py * py;
			if (d < best) { best = d; who = hash(i + a, j + b, seed + 2); dx = px; dy = py; }
		}
		return (who & 255) / 255.0f - 0.5f + dx * (((who >> 8) & 255) / 255.0f - 0.5f) + dy * (((who >> 16) & 255) / 255.0f - 0.2f);
	}

	float top(float x) const { return high * (0.8f + 0.45f * lumps(x / 2300, 0.5f, 31)) + 420 * ridge(x / 620, 3.5f, 32) + 160 * lumps(x / 150, 7.5f, 33); }
	// Where the rock is at x, h above the grass. wide: how far apart the grid lines are here, so nothing's asked for that they can't show.
	float z(float x, float h, float wide) const
	{
		auto fine = [&](float size) { return ramp(size / wide * 0.5f - 0.5f); };
		const float mid = (flat[0] + flat[1]) / 2, off = std::fabs(x - mid);
		// Seen from above: headlands that come forward to both sides, so the lawn's in a bay.
		float out = ramp((off - (x < mid ? 1300 : 950)) / 2600) * (900 + 1500 * lumps(x / 2600, 1.5f, 21)) + ramp((off - 5000) / 16000) * 4000 * lumps(x / 9000, 2.5f, 22);
		// The strata: each layer stands back from the one below, by a ledge. They dip a little, and aren't all as thick.
		const float dip = h + x * 0.05f + 150 * lumps(x / 1100, h / 1500, 23) + 30 * lumps(x / 160, 0.5f, 24) * fine(160), q = dip / 290 + 0.9f * lumps(dip / 640, 0.5f, 30), n = std::floor(q), f = q - n;
		const float ledge = 150 * ramp(2.2f * lumps(x / 700, n * 1.7f, 25) - 0.8f);		// wide in some places, gone in others
		const float back = 0.2f * h + ledge * (ramp((f - 0.8f) / 0.2f) - f);
		// Buttresses and gullies, that run up it and wander as they go.
		const float wander = x + 260 * (lumps(x / 900, h / 900, 26) - 0.5f);
		out += 420 * ridge(wander / 1150, h / 5200, 27) + 110 * ridge(wander / 310, h / 2600, 28) * fine(310);
		out += 190 * slabs(x / 430, dip / 760, 46) + 85 * slabs(x / 135, dip / 250, 40) * fine(135) + 34 * slabs(x / 58, dip / 92, 43) * fine(58);
		out += 90 * ramp(1 - h / 170) * lumps(x / 210, 0.5f, 29);		// fallen stuff at the foot
		float at = front - 40 - (out - 60) + back;
		if (h < 420) at = std::min(at, front - 12);		// nowhere low down is behind the way in
		// Flat behind the stone front.
		const float dx = std::max(std::max(flat[0] - x, x - flat[1]), 0.0f), dy = std::max(h - flat[2], 0.0f), near_ = ramp(std::sqrt(dx * dx + dy * dy * 0.12f) / (x < flat[0] ? 230 + 350 * ramp((h - 60) / 500) : 230));		// slowly above it and on the afternoon sun's side, or it's always in the shade
		return front + 1 + (at - front - 1) * near_;
	}
	void build(float lo, float hi, float far_, std::vector<Tri>& tris)
	{
		std::vector<float> left; float step = cell;
		for (float v = lo; v > -far_;) { step *= 1.028f; v -= step; left.push_back(v); }
		xs.assign(left.rbegin(), left.rend());
		for (float v = lo; v < hi + 1; v += cell) xs.push_back(v);
		step = cell; for (float v = xs.back(); v < far_;) { step *= 1.028f; v += step; xs.push_back(v); }
		vs.clear(); step = cell / high;
		for (float v = 0; v < 1; v += step) { vs.push_back(v); if (v > 0.22f) step *= 1.025f; }
		vs.push_back(1);
		const int W = static_cast<int>(xs.size()), H = static_cast<int>(vs.size());
		tops.resize(W); foot.assign(W, 1e30f); corners.resize(static_cast<size_t>(W) * H);
		for (int i = 0; i < W; i++) tops[i] = top(xs[i]);
		auto c = [&](int i, int j) -> Corner& { return corners[static_cast<size_t>(j) * W + i]; };
		for (int j = 0; j < H; j++) for (int i = 0; i < W; i++) {
			const float h = vs[j] * (tops[i] + DEEP) - DEEP, wide = std::max(i ? xs[i] - xs[i - 1] : cell, j ? (vs[j] - vs[j - 1]) * high : cell);
			c(i, j).at = { xs[i], level - h, z(xs[i], h, wide) };
			if (h > -30 && h < 230) foot[i] = std::min(foot[i], c(i, j).at.z);
		}
		for (int j = 0; j < H; j++) for (int i = 0; i < W; i++) {
			Corner& k = c(i, j);
			const Vec3 a = c(std::min(i + 1, W - 1), j).at - c(std::max(i - 1, 0), j).at, b = c(i, std::min(j + 1, H - 1)).at - c(i, std::max(j - 1, 0)).at;
			k.up = a.cross_product(b).unitary(); if (k.up.z > 0) k.up = k.up * -1;
			// In a crack, or under a ledge, less of the sky gets in: how far back is it from the rock round it?
			float sum = 0; int n = 0;
			for (int q = -4; q <= 4; q += 2) for (int p = -4; p <= 4; p += 2) { const int u = i + p, v = j + q; if (u < 0 || v < 0 || u >= W || v >= H) continue; sum += c(u, v).at.z; n++; }
			const float deep = k.at.z - sum / n, h = level - k.at.y, dip = h + k.at.x * 0.05f + 150 * lumps(k.at.x / 1100, h / 1500, 23);
			k.tint = std::min(std::max(1 - deep / 110, 0.5f), 1.15f) * (0.9f + 0.2f * dice(static_cast<int>(std::floor(dip / 77)), 5, 50)) * (0.88f + 0.24f * lumps(k.at.x / 420, h / 700, 51));
			k.green = ramp((-k.up.y - 0.45f) / 0.3f) * ramp((lumps(k.at.x / 180, h / 180, 52) - 0.25f) * 3) * ramp((h - 40) / 60);
		}
		for (int j = 0; j + 1 < H; j++) for (int i = 0; i + 1 < W; i++) {
			const Vec3& a = c(i, j).at, & b = c(i + 1, j).at, & d = c(i, j + 1).at, & e = c(i + 1, j + 1).at;
			if (b.x > hole[0] && a.x < hole[1] && std::min(d.y, e.y) < hole[3] && std::max(a.y, b.y) > hole[2]) continue;		// the way in
			tris.push_back({ a, b, d }); tris.push_back({ e, d, b });
		}
		x_at.clear(); for (int s = 0, i = 0; s < static_cast<int>((xs.back() - xs.front()) / cell) + 1; s++) { while (i + 2 < W && xs[i + 1] <= xs.front() + s * cell) i++; x_at.push_back(i); }
		v_at.clear(); for (int s = 0, j = 0; s < 256; s++) { while (j + 2 < H && vs[j + 1] <= s / 256.0f) j++; v_at.push_back(j); }
		on = true;
	}
	struct Spot { const Corner* a, * b; float fx, fy; };
	Spot spot(float x, float y) const
	{
		const int W = static_cast<int>(xs.size());
		int i = x_at[std::min(std::max(static_cast<int>((x - xs[0]) / cell), 0), static_cast<int>(x_at.size()) - 1)]; while (i + 2 < W && xs[i + 1] <= x) i++;
		const float fx = std::min(std::max((x - xs[i]) / (xs[i + 1] - xs[i]), 0.0f), 1.0f), v = (level - y + DEEP) / (tops[i] + (tops[i + 1] - tops[i]) * fx + DEEP);
		int j = v_at[std::min(std::max(static_cast<int>(v * 256), 0), 255)]; while (j + 2 < static_cast<int>(vs.size()) && vs[j + 1] <= v) j++;
		const Corner* a = &corners[static_cast<size_t>(j) * W + i];
		return { a, a + W, fx, std::min(std::max((v - vs[j]) / (vs[j + 1] - vs[j]), 0.0f), 1.0f) };
	}
	template <class F> static auto mix(const Spot& s, F f) { return (f(s.a[0]) * (1 - s.fx) + f(s.a[1]) * s.fx) * (1 - s.fy) + (f(s.b[0]) * (1 - s.fx) + f(s.b[1]) * s.fx) * s.fy; }
	float z_at(float x, float y) const { return mix(spot(x, y), [](const Corner& c) { return c.at.z; }); }
	bool below_top(float x, float y) const { const Spot s = spot(x, y); return s.b != &corners[(vs.size() - 1) * xs.size() + (s.a - corners.data()) % xs.size()] || s.fy < 1; }
	// How far forward you can go at x, w to each side: the rock's nearest part, from your feet to over your head.
	float stop_at(float x, float w) const
	{
		int i = static_cast<int>(std::upper_bound(xs.begin(), xs.end(), x - w) - xs.begin()) - 1; float z = 1e30f;
		for (i = std::max(i, 0); i < static_cast<int>(xs.size()); i++) { z = std::min(z, foot[i]); if (xs[i] > x + w) break; }
		return z;
	}
};
