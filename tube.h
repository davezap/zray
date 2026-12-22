#pragma once
// ---- Cylinders and capsules ------------------------------------------------------------------------------------------
// Pipes, rails and pillars, as exact shapes: everything within `r` of a line from a to b, at any angle. The ends are flat
// (a cylinder) or round (a capsule). A ray meets the side where a quadratic says, so it's round however near you are, and
// it costs about as much as one ball, where a mesh as smooth would be hundreds of triangles.
//
// u and v say where on it a spot is: v goes round it, and u from the middle of one end, out to its rim, along the side,
// and in to the middle of the other end. Both run from 0 to 1. The shadows kept on it use them, as its picture does.
#include <algorithm>
#include <cmath>
#include "z_types.h"

// Kept out of the loops that use them: most of what those meet is balls, and they're slower with all this in the middle.
#ifdef _MSC_VER
#define TUBE_APART __declspec(noinline)
#else
#define TUBE_APART __attribute__((noinline))
#endif

struct Tube {
	Vec3 a, b, axis, side, up;		// its two ends, the way from a to b, and two ways across it (all unit, at right angles)
	float L = 0, r = 1;
	bool round = false;				// round ends, past a and b by r
	float end = 1, all = 2;			// how far u goes over one end, and altogether, in units of length
	// Light that changes slowly along it, worked out at a few spots: ROUND of them round each of `rows` rings. Two rings for
	// each end, the rest along the side, so nothing blends round a cylinder's sharp rim.
	static constexpr int ROUND = 12;
	int along = 2; std::vector<float> open;		// per spot: 1 = open to light from all round
	size_t bounce = 0; bool bounced = false;	// where its spots start in g_bounce_sum

	void set_up()
	{
		const Vec3 d = b - a; L = d.length(); axis = L > 1e-6f ? d * (1 / L) : Vec3{ 0, 1, 0 };
		side = (std::fabs(axis.y) < 0.9f ? Vec3{ 0,1,0 } : Vec3{ 1,0,0 }).cross_product(axis).unitary(); up = axis.cross_product(side);
		end = round ? 1.5707963f * r : r; all = L + 2 * end;
		along = std::min(std::max(2, static_cast<int>(std::ceil(L / 40)) + 1), 64);
		open.assign(spots(), 1.0f);
	}
	Vec3 middle() const { return (a + b) * 0.5f; }
	float radius() const { return (round ? L / 2 + r : std::sqrt(L * L / 4 + r * r)) + 0.01f; }		// of the ball that holds it
	// The box that holds it.
	void box(Vec3& lo, Vec3& hi) const
	{
		auto wide = [&](float n) { return round ? r : r * std::sqrt(std::max(1 - n * n, 0.0f)); };
		const Vec3 w = { wide(axis.x), wide(axis.y), wide(axis.z) };
		lo = Vec3{ std::min(a.x, b.x), std::min(a.y, b.y), std::min(a.z, b.z) } - w; hi = Vec3{ std::max(a.x, b.x), std::max(a.y, b.y), std::max(a.z, b.z) } + w;
	}

	// Where a ray (d is unit) from outside first meets it, if nearer than `most`; 0 = it doesn't.
	TUBE_APART float hit(const Vec3& o, const Vec3& d, float most) const
	{
		const Vec3 q = o - a;
		const float at = q.dot(axis), go = d.dot(axis);
		const Vec3 across = q - axis * at, e = d - axis * go;		// the same ray seen end on: the tube is a circle
		const float ee = e.dot(e), rr = r * r;
		float s;		// how far along the tube the ray meets its side, or would
		if (ee > 1e-10f) {
			const float mid = -across.dot(e) / ee; const Vec3 c = across + e * mid;
			const float h = rr - c.dot(c);
			if (h <= 0) return 0;
			const float t = mid - std::sqrt(h / ee);
			s = at + go * t;
			if (s >= 0 && s <= L) return t > 1e-3f && t < most ? t : 0;
		}
		else { if (across.dot(across) >= rr) return 0; s = go > 0 ? -1.0f : L + 1; }		// straight along it
		const bool far_ = s > L;		// past the side: by which end?
		if (round) {
			const Vec3 m = q - (far_ ? axis * L : Vec3{ 0,0,0 });
			const float mid = -m.dot(d); const Vec3 c = m + d * mid; const float h = rr - c.dot(c);
			if (h <= 0) return 0;
			const float t = mid - std::sqrt(h);
			return t > 1e-3f && t < most ? t : 0;
		}
		if (far_ ? go >= 0 : go <= 0) return 0;
		const float t = ((far_ ? L : 0) - at) / go;
		if (t <= 1e-3f || t >= most) return 0;
		const Vec3 c = across + e * t;
		return c.dot(c) <= rr ? t : 0;
	}
	// The way into it at w, a spot on its surface: a unit vector.
	Vec3 inwards(const Vec3& w) const
	{
		const Vec3 q = w - a; const float s = q.dot(axis);
		if (round) return (axis * std::min(std::max(s, 0.0f), L) - q).unitary();
		const Vec3 across = q - axis * s; const float c = across.length(), out = std::max(-s, s - L);		// how far past an end: about 0 on a flat end
		if (c - r < out) return s < L / 2 ? axis : axis * -1;
		return across * (-1 / std::max(c, 1e-6f));
	}
	void uv(const Vec3& w, float& u, float& v) const
	{
		const Vec3 q = w - a; const float s = q.dot(axis), x = q.dot(side), y = q.dot(up), c = std::sqrt(x * x + y * y);
		const float turn = std::atan2(y, x) / 6.2831853f;
		v = std::min(turn < 0 ? turn + 1 : turn, 0.99999f);
		float d;
		if (round) d = s < 0 ? end - r * std::asin(std::min(-s / r, 1.0f)) : s > L ? end + L + r * std::asin(std::min((s - L) / r, 1.0f)) : end + s;
		else d = c - r < std::max(-s, s - L) ? (s < L / 2 ? std::min(c, r) : all - std::min(c, r)) : end + std::min(std::max(s, 0.0f), L);
		u = std::min(std::max(d / all, 0.0f), 0.99999f);
	}
	Vec3 point(float u, float v, Vec3* out = nullptr) const
	{
		const float d = u * all, th = v * 6.2831853f; const Vec3 way = side * std::cos(th) + up * std::sin(th);
		if (d >= end && d <= end + L) { if (out) *out = way; return a + axis * (d - end) + way * r; }
		const bool far_ = d > end; const float k = far_ ? all - d : d; const Vec3 off = far_ ? axis : axis * -1, m = far_ ? b : a;		// k: from the middle of the end
		if (!round) { if (out) *out = off; return m + way * k; }
		const Vec3 n = off * std::cos(k / r) + way * std::sin(k / r);
		if (out) *out = n;
		return m + n * r;
	}
	// The way u goes at a spot where the way out is n.
	Vec3 along_at(const Vec3& n) const
	{
		const Vec3 t = axis - n * n.dot(axis); const float l = t.length();
		return l > 1e-3f ? t * (1 / l) : side;		// (on a flat end it goes out from the middle, which nobody will miss)
	}

	// Share of a lamp of this size, `len` away in the direction w (unit) from p, that it hides. As for a ball: the lamp is a
	// disc, slid back to where the tube is, and what's in the way is the tube's outline seen from p. inside(x, h) is the share
	// of a disc of radius h on the inner side of a straight edge its middle is x inside.
	template<class F> TUBE_APART float cover(const Vec3& p, const Vec3& w, float len, float lamp, F inside) const
	{
		const Vec3 q = a - p;
		const float dw = w.dot(axis), qw = q.dot(w), qa = q.dot(axis), sin2 = 1 - dw * dw;
		const float m = sin2 > 1e-6f ? std::min(std::max((qw * dw - qa) / sin2, 0.0f), L) : (dw > 0 ? 0 : L), s = qw + m * dw;		// where the line to the lamp passes nearest
		if (s <= 0 || s >= len) return 0;
		const float h = lamp * s / len;
		const Vec3 flat = q - w * qw;		// a as seen from p
		float y, x = 0, half = 0;			// how far the line passes to one side of the axis, and from its middle along it
		if (sin2 > 1e-6f) {
			const float sn = std::sqrt(sin2), x0 = (qa - qw * dw) / sn;
			y = std::sqrt(std::max(flat.dot(flat) - x0 * x0, 0.0f));
			half = 0.5f * L * sn; x = std::fabs(x0 + half);
		}
		else y = flat.length();
		if (y >= r + h || x >= half + r + h) return 0;
		if (round) {
			const float past = std::max(x - half, 0.0f), d = std::sqrt(past * past + y * y);
			const float c = inside(r - d, h) + inside(r + d, h) - 1;
			return std::max(0.0f, std::min(c, (4 * half * r + 3.1415927f * r * r) / std::max(3.1415927f * h * h, 1e-9f)));
		}
		const float in = std::max(y - 0.5f * h, 0.0f), reach = half + std::fabs(dw) * std::sqrt(std::max(r * r - in * in, 0.0f));		// a flat end shows as an ellipse
		return std::max(0.0f, inside(r - y, h) + inside(r + y, h) - 1) * std::max(0.0f, inside(reach - x, h) + inside(reach + x, h) - 1);
	}

	// ---- The spots for slow light ----
	int rows() const { return along + 4; }
	size_t spots() const { return static_cast<size_t>(rows()) * ROUND; }
	void spot(size_t n, Vec3& at, Vec3& out) const
	{
		const int row = static_cast<int>(n / ROUND); const float v = (n % ROUND) / static_cast<float>(ROUND);
		const float d = row < 2 ? end * (row ? 0.9f : 0.1f) : row >= along + 2 ? end + L + end * (row == along + 2 ? 0.1f : 0.9f) : end + L * std::min(std::max((row - 2) / (along - 1.0f), 0.002f), 0.998f);
		at = point(d / all, v, &out);
	}
	struct Blend { size_t at[4]; float w[4]; };
	Blend blend(float u, float v) const
	{
		const float d = u * all; int row; float k;
		if (d < end) { row = 0; k = (d / end - 0.1f) / 0.8f; }
		else if (d > end + L) { row = along + 2; k = ((d - end - L) / end - 0.1f) / 0.8f; }
		else { const float f = (d - end) / std::max(L, 1e-6f) * (along - 1); const int i = std::min(static_cast<int>(f), along - 2); row = 2 + i; k = f - i; }
		k = std::min(std::max(k, 0.0f), 1.0f);
		const float f = v * ROUND; const int j = std::min(static_cast<int>(f), ROUND - 1), j1 = (j + 1) % ROUND; const float g = f - j;
		const size_t A = static_cast<size_t>(row) * ROUND, B = A + ROUND;
		return { { A + j, A + j1, B + j, B + j1 }, { (1 - k) * (1 - g), (1 - k) * g, k * (1 - g), k * g } };
	}
	float openness(float u, float v) const { const Blend s = blend(u, v); float o = 0; for (int k = 0; k < 4; k++) o += open[s.at[k]] * s.w[k]; return o; }

	// Walking into it, seen from above: the spot of its axis nearest to (x, z), counting only the part of it between heights
	// `top` and `bottom` (y points down). It reaches r further than that all round. False if none of it is that high.
	bool near_spot(float& x, float& z, float top, float bottom) const
	{
		const float w = round ? r : r * std::sqrt(std::max(1 - axis.y * axis.y, 0.0f));
		float s0 = 0, s1 = L; const float lo = top - w - a.y, hi = bottom + w - a.y;		// s * axis.y must be between these
		if (std::fabs(axis.y) < 1e-5f) { if (lo > 0 || hi < 0) return false; }
		else { float p = lo / axis.y, q = hi / axis.y; if (p > q) std::swap(p, q); s0 = std::max(s0, p); s1 = std::min(s1, q); if (s0 > s1) return false; }
		const float f2 = axis.x * axis.x + axis.z * axis.z, s = f2 > 1e-9f ? std::min(std::max(((x - a.x) * axis.x + (z - a.z) * axis.z) / f2, s0), s1) : s0;
		x = a.x + axis.x * s; z = a.z + axis.z * s;
		return true;
	}
};
