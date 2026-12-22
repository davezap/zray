#pragma once
// ---- Fins -----------------------------------------------------------------------------------------------------------
// A whale's flipper, as one smooth solid shape: long, bending back and drooping towards a round tip, fat along its
// front edge and thin at the back, with knobs along the front if it wants them. It has a formula instead of being
// built from flat pieces, so its edge is smooth however near you are.
//
// In the fin's own space x runs along it (0 at the body to 1 at the tip), y across it (forwards), z through it (up).
// Cut across anywhere, it's a squashed egg. solid() is 0 on its surface, less than 0 inside. A ray walks towards it,
// each step about as far as the surface is, inside a box that just holds it; a ray that misses the box costs nothing.
#include <algorithm>
#include <cmath>
#include "z_types.h"

struct Fin {
	Vec3 root, along, front, up;		// where it joins the body, and its own directions (unit, at right angles), now
	Vec3 along0, front0, up0;			// the same when it's still
	float L = 230, wide = 58, thick = 13;		// its size: length, widest across, thickest through
	float sweep = 30, droop = 20;		// how far back, and how far down, its tip bends
	float neck = 0.28f, taper = 0.52f;	// how much narrower it is where it joins the body, and towards the tip
	float knobs = 0;					// how far the knobs along the front stand out; 0 = none
	float flex = 0;						// how far down the tip is bent now, on top of `droop`: it bends as it flaps
	float lo[3] = {}, hi[3] = {};		// the box round it, in its own space, bent as it is now
	static constexpr float most_flex = 14;

	struct Cut { float mid, half, thick, down; };	// one cut across it: the middle, half its width, half its thickness, how far it's drooped
	static constexpr int CUTS = 256;
	Cut cuts[CUTS + 2], slopes[CUTS + 2];	// worked out once by set_up(): cut() looks them up. And how fast each changes along x
	Cut cut(float x) const
	{
		const float f = x * CUTS; const int i = static_cast<int>(f); const float k = f - i;
		const Cut& a = cuts[i], & b = cuts[i + 1];
		return { a.mid + (b.mid - a.mid) * k, a.half + (b.half - a.half) * k, a.thick + (b.thick - a.thick) * k, (droop + flex) * x * x };
	}
	void set_up()
	{
		for (int i = 0; i <= CUTS + 1; i++) cuts[i] = work_out(std::min(i / static_cast<float>(CUTS), 1.0f));
		for (int i = 0; i <= CUTS + 1; i++) {
			const int a = std::max(i - 1, 0), b = std::min(i + 1, CUTS); const float k = b > a ? CUTS / static_cast<float>(b - a) : 0;
			slopes[i] = { (cuts[b].mid - cuts[a].mid) * k, (cuts[b].half - cuts[a].half) * k, (cuts[b].thick - cuts[a].thick) * k, 0 };
		}
		set_box();
	}
	Cut work_out(float x) const
	{
		const float in = std::min(x / 0.3f, 1.0f), out = std::max((x - 0.3f) / 0.7f, 0.0f);
		float w = (1 - neck + neck * in * (2 - in)) * (1 - taper * out * out);		// narrow at the body, widest a third of the way, then tapering
		float t = 1 - 0.6f * x;
		if (x > 0.84f) { const float e = (x - 0.84f) / 0.16f, k = std::sqrt(std::max(1 - e * e, 1e-4f)); w *= k; t *= 0.35f + 0.65f * k; }	// a round tip
		Cut c = { -sweep * x * x, wide * 0.5f * w, thick * 0.5f * t, (droop + flex) * x * x };
		if (knobs > 0 && x > 0.12f) {		// each knob swells the front edge: wider and thicker there
			const float s = 0.5f - 0.5f * std::cos(6.2831853f * (x - 0.12f) * 10.5f), k = knobs * s * s * s * (1 - 0.4f * x);
			c.mid += k * 0.5f; c.half += k * 0.5f; c.thick += k * 0.2f;
		}
		return c;
	}
	// How far through its egg a point is, 1 = on the surface; and about how far off the surface that is.
	static float egg(const Cut& c, float y, float z, float& off)
	{
		const float a = (y - c.mid) / c.half, f = std::clamp(a, -1.0f, 1.0f);
		const float t = c.thick * (0.62f + 0.38f * f), b = (z + c.down) / t;		// thinner towards the back
		const float k = std::sqrt(a * a + b * b), g = std::sqrt(a * a / (c.half * c.half) + b * b / (t * t));
		off = (k - 1) * k / std::max(g, 1e-6f);
		return k;
	}
	float solid(const Vec3& q) const { float off; return egg(cut(std::clamp(q.x / L, 0.0f, 1.0f)), q.y, q.z, off) - 1; }

	Vec3 in(const Vec3& d) const { return { d.dot(along), d.dot(front), d.dot(up) }; }		// a direction, from the world's space into its own
	Vec3 out(const Vec3& d) const { return along * d.x + front * d.y + up * d.z; }

	void set_box()
	{
		lo[0] = 0; hi[0] = L; lo[1] = lo[2] = 1e30f; hi[1] = hi[2] = -1e30f;
		for (int i = 0; i <= 64; i++) {
			const Cut c = cut(i / 64.0f);
			lo[1] = std::min(lo[1], c.mid - c.half); hi[1] = std::max(hi[1], c.mid + c.half);
			lo[2] = std::min(lo[2], -c.down - c.thick); hi[2] = std::max(hi[2], -c.down + c.thick);
		}
		for (int k = 1; k < 3; k++) { lo[k] -= 0.5f; hi[k] += 0.5f; }
	}
	Vec3 middle() const { return root + out({ (lo[0] + hi[0]) / 2, (lo[1] + hi[1]) / 2, (lo[2] + hi[2]) / 2 }); }
	float radius() const { return 0.5f * std::sqrt((hi[0] - lo[0]) * (hi[0] - lo[0]) + (hi[1] - lo[1]) * (hi[1] - lo[1]) + (hi[2] - lo[2]) * (hi[2] - lo[2])); }
	// Turned by `a` radians about a line through its root, along the body (the world's x).
	void turn(float a)
	{
		const float c = std::cos(a), s = std::sin(a);
		auto rot = [&](const Vec3& v) { return Vec3{ v.x, v.y * c - v.z * s, v.y * s + v.z * c }; };
		along = rot(along0); front = rot(front0); up = rot(up0);
	}

	// Tipped by `a` radians about a level line across the body (the world's z): its front edge up, for a tail's fins.
	void tip(float a)
	{
		const float c = std::cos(a), s = std::sin(a);
		auto rot = [&](const Vec3& v) { return Vec3{ v.x * c + v.y * s, v.y * c - v.x * s, v.z }; };
		along = rot(along0); front = rot(front0); up = rot(up0);
	}

	// Where a ray (r is unit) first meets it, if nearer than `most`; 0 = it doesn't.
	float hit(const Vec3& o, const Vec3& r, float most) const
	{
		const Vec3 p = in(o - root), d = in(r);
		const float P[3] = { p.x, p.y, p.z }, D[3] = { d.x, d.y, d.z };
		float t0 = 0, t1 = most;
		for (int k = 0; k < 3; k++) {
			if (std::fabs(D[k]) < 1e-7f) { if (P[k] < lo[k] || P[k] > hi[k]) return 0; continue; }
			float a = (lo[k] - P[k]) / D[k], b = (hi[k] - P[k]) / D[k]; if (a > b) std::swap(a, b);
			t0 = std::max(t0, a); t1 = std::min(t1, b);
		}
		if (t0 >= t1) return 0;
		float t = t0, was = t0;
		for (int step = 0; step < 48 && t < t1; step++) {
			float off;
			const float k = egg(cut(std::clamp((p.x + d.x * t) / L, 0.0f, 1.0f)), p.y + d.y * t, p.z + d.z * t, off);
			if (k < 1) {		// gone in: halve the last step till it's found
				float a = was, b = t;
				for (int i = 0; i < 7; i++) { const float m = (a + b) / 2; (solid(p + d * m) < 0 ? b : a) = m; }
				return b;
			}
			if (off < 0.03f) return t;
			was = t; t += std::clamp(off * 0.75f, 0.05f, 40.0f);
		}
		return 0;
	}
	// The way into it at w, a point on its surface: a unit vector.
	Vec3 inwards(const Vec3& w) const
	{
		const Vec3 q = in(w - root);		// which way egg() grows fastest: its slope along x, y and z
		const float x = std::clamp(q.x / L, 0.0f, 1.0f), f = x * CUTS; const int i = static_cast<int>(f); const float m = f - i;
		const Cut c = cut(x), & s0 = slopes[i], & s1 = slopes[i + 1];
		const float dmid = s0.mid + (s1.mid - s0.mid) * m, dhalf = s0.half + (s1.half - s0.half) * m, dthick = s0.thick + (s1.thick - s0.thick) * m, ddown = 2 * (droop + flex) * x;
		const float a = (q.y - c.mid) / c.half, fat = 0.62f + 0.38f * std::clamp(a, -1.0f, 1.0f), t = c.thick * fat, b = (q.z + c.down) / t;
		const float bend = std::fabs(a) < 1 ? 0.38f * c.thick : 0, ay = 1 / c.half, ax = -(dmid + a * dhalf) / c.half;
		const Vec3 g = { (a * ax + b * (ddown - b * (dthick * fat + bend * ax)) / t) / L, a * ay - b * b * bend * ay / t, b / t };
		return out(g).unitary() * -1;
	}
	// The same as uv() but for light: how far along, and how far round (0 to 1, from the front edge over the top); and back again.
	void where(const Vec3& w, float& x, float& round) const
	{
		const Vec3 q = in(w - root);
		x = std::clamp(q.x / L, 0.0f, 1.0f);
		const Cut c = cut(x);
		const float a = std::clamp((q.y - c.mid) / c.half, -1.0f, 1.0f), turn = std::atan2((q.z + c.down) / (c.thick * (0.62f + 0.38f * a)), a) / 6.2831853f;
		round = std::clamp(turn < 0 ? turn + 1 : turn, 0.0f, 0.9999f);
	}
	Vec3 point(float x, float round) const
	{
		const Cut c = cut(x); const float a = std::cos(round * 6.2831853f), b = std::sin(round * 6.2831853f);
		return root + out({ x * L, c.mid + c.half * a, c.thick * (0.62f + 0.38f * a) * b - c.down });
	}
	// Where on its picture w is: u along it, v across it, the top of the fin in the top half (front edge in the middle).
	void uv(const Vec3& w, float& u, float& v) const
	{
		const Vec3 q = in(w - root);
		u = std::clamp(q.x / L, 0.0f, 0.999f);
		const Cut c = cut(u);
		const float a = std::clamp((q.y - c.mid) / c.half, -1.0f, 1.0f) * 0.25f + 0.25f;		// 0 at the back edge, 0.5 at the front
		v = std::clamp(q.z + c.down > 0 ? a : 1 - a, 0.0f, 0.999f);
	}
};
