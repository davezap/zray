#pragma once
// ---- Prisms and lenses ----------------------------------------------------------------------------------------------
// A solid piece of glass with an exact shape: whatever is inside all of its flat faces, all of its balls and its cylinder.
// A prism is five flat faces. A lens is what two big balls have in common, with a cylinder for its edge. No triangles, so
// light bends by the real slope of the surface and a lens has a true focus.
#include <algorithm>
#include <cmath>
#include "z_types.h"

struct Optic {
	struct Flat { Vec3 n; float d; };	// inside is n.p < d (n points out)
	struct Ball { Vec3 c; float R2; };
	Vec3 middle;						// everything else is measured from here
	Flat flats[6]; int n_flats = 0;
	Ball balls[2]; int n_balls = 0;
	Vec3 axis; float edge2 = 0;			// a cylinder through the middle: its direction, and its radius squared. 0 = none
	float around = 0;					// the radius of a ball that holds all of it

	// Where a line from p (measured from the middle) along r goes in and comes out, and the normals there, pointing out of the glass.
	bool cross(const Vec3& p, const Vec3& r, float& in, float& out, Vec3& n_in, Vec3& n_out, int* leaves = nullptr) const
	{
		in = -1e30f; out = 1e30f;
		int a = -1, b = -1;
		for (int k = 0; k < n_flats; k++) {
			const float s = flats[k].n.dot(r), gap = flats[k].d - flats[k].n.dot(p);
			if (std::fabs(s) < 1e-9f) { if (gap < 0) return false; continue; }
			const float t = gap / s;
			if (s < 0) { if (t > in) { in = t; a = k; } } else if (t < out) { out = t; b = k; }
		}
		for (int k = 0; k < n_balls; k++) {
			const Vec3 q = p - balls[k].c;
			const float m = q.dot(r), disc = m * m - (q.dot(q) - balls[k].R2);
			if (disc <= 0) return false;
			const float h = std::sqrt(disc);
			if (-m - h > in) { in = -m - h; a = 10 + k; }
			if (-m + h < out) { out = -m + h; b = 10 + k; }
		}
		if (edge2 > 0) {
			const Vec3 u = r - axis * r.dot(axis), q = p - axis * p.dot(axis);
			const float A = u.dot(u), m = q.dot(u), c = q.dot(q) - edge2;
			if (A < 1e-9f) { if (c > 0) return false; }
			else {
				const float disc = m * m - A * c;
				if (disc <= 0) return false;
				const float h = std::sqrt(disc);
				if ((-m - h) / A > in) { in = (-m - h) / A; a = 20; }
				if ((-m + h) / A < out) { out = (-m + h) / A; b = 20; }
			}
		}
		if (in >= out || a < 0 || b < 0) return false;
		auto normal = [&](int k, const Vec3& at) {
			if (k < 10) return flats[k].n;
			if (k < 20) return (at - balls[k - 10].c).unitary();
			return (at - axis * at.dot(axis)).unitary();
		};
		if (leaves) *leaves = b; else n_in = normal(a, p + r * in);
		n_out = normal(b, p + r * out);
		return true;
	}
	// How far along the ray it goes in; 0 = it doesn't, or not before R.
	float hit(const Vec3& o, const Vec3& r, float R) const
	{
		float in, out; Vec3 a, b;
		return cross(o - middle, r, in, out, a, b) && in > 0 && in < R ? in : 0;
	}
	Vec3 outwards(const Vec3& at) const		// the normal at a point on it
	{
		const Vec3 p = at - middle; float best = 1e30f; Vec3 n = { 0, -1, 0 };
		for (int k = 0; k < n_flats; k++) if (const float g = std::fabs(flats[k].d - flats[k].n.dot(p)); g < best) { best = g; n = flats[k].n; }
		for (int k = 0; k < n_balls; k++) { const Vec3 q = p - balls[k].c; if (const float g = std::fabs(q.length() - std::sqrt(balls[k].R2)); g < best) { best = g; n = q.unitary(); } }
		if (edge2 > 0) { const Vec3 q = p - axis * p.dot(axis); if (const float g = std::fabs(q.length() - std::sqrt(edge2)); g < best) n = q.unitary(); }
		return n;
	}
	// The narrow ground strip along each edge between two flat faces: 1 in the middle of it, 0 from `wide` away
	float bevel(const Vec3& at, float wide) const
	{
		const Vec3 p = at - middle; float a = 1e30f, b = 1e30f;
		for (int k = 0; k < n_flats; k++) { const float g = std::fabs(flats[k].d - flats[k].n.dot(p)); if (g < a) { b = a; a = g; } else if (g < b) b = g; }
		return std::max(1 - b / wide, 0.0f);
	}
	static bool bend(const Vec3& I, const Vec3& N, float eta, Vec3& T)		// Snell's law. N against I; false = it's all reflected
	{
		const float c = -I.dot(N), k = 1 - eta * eta * (1 - c * c);
		if (k < 0) return false;
		T = (I * eta + N * (eta * c - std::sqrt(k))).unitary();
		return true;
	}
	// Follow a ray that lands at `at` (where the normal is `n`) through the glass, whose index is g. Meeting a face too
	// slantwise, it bounces back in. Gives where it leaves and which way it goes then, and returns a number for the path it
	// took: two rays with the same one met the same faces.
	int through(const Vec3& r, const Vec3& at, const Vec3& n, float g, Vec3& out_p, Vec3& out_r) const
	{
		Vec3 t, p = at - middle; int path = 0;
		if (!bend(r, n, 1 / g, t)) t = r;
		for (int bounce = 0; bounce < 6; bounce++) {
			float in, out; Vec3 a, b, o; int face;
			if (!cross(p, t, in, out, a, b, &face) || out <= 0) break;
			path = path * 32 + face + 1;
			p = p + t * out;
			if (bend(t, b * -1, g, o)) { out_r = o; out_p = p + middle + o * 0.01f; return path; }
			t = (t - b * (2 * t.dot(b))).unitary();
		}
		out_r = t; out_p = p + middle + t * 0.01f;
		return -1;
	}

	// Standing upright: three sides, each `side` wide, and `tall`. `turn` = which way one of its edges points, in degrees from north
	void prism(const Vec3& s, float side, float tall, float turn)
	{
		middle = s; n_flats = 0;
		const float in = side * 0.28867513f;		// from the middle to each side
		for (int k = 0; k < 3; k++) { const float a = (turn + 180 + 120.0f * k) * 0.0174532925f; flats[n_flats++] = { { std::sin(a), 0, std::cos(a) }, in }; }
		flats[n_flats++] = { { 0, -1, 0 }, tall / 2 }; flats[n_flats++] = { { 0, 1, 0 }, tall / 2 };
		around = std::sqrt(4 * in * in + tall * tall / 4);
	}
	// Facing `turn`, r across from the middle to the edge, with sides that are parts of balls of radius R1 and R2
	void lens(const Vec3& s, float r, float R1, float R2, float turn)
	{
		middle = s; edge2 = r * r; R1 = std::max(R1, r * 1.001f); R2 = std::max(R2, r * 1.001f);
		const float a = turn * 0.0174532925f, thin = r * 0.03f;		// its edge is a little thick, not a knife's
		axis = { std::sin(a), 0, std::cos(a) };
		balls[0] = { axis * (thin - std::sqrt(R1 * R1 - r * r)), R1 * R1 };
		balls[1] = { axis * (std::sqrt(R2 * R2 - r * r) - thin), R2 * R2 };
		n_balls = 2; around = r * 1.5f;
	}
};
