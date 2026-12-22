#pragma once
// ---- Things you can push ------------------------------------------------------------------------------
// Balls that roll and knock each other about, and blocks that slide along the floor when you walk into them. All of
// it happens seen from above, in x and z: nothing here jumps or falls, so a ball is a circle and a block a rectangle
// (it keeps the angle it was set at), and the walls are lines. Each frame, a few small steps:
//   - everything moves by its speed, and slows down: a ball rolls a long way, a block stops almost at once;
//   - anything that has gone into a wall or into something else is pushed straight back out, the shortest way, and
//     loses the part of its speed that went into it (a ball bounces back with some of it);
//   - two balls that meet share their speed along the line between them, as billiard balls do.
// You're a circle too. Walking into something pushes it out of your way, never faster than you're walking. A ball
// keeps rolling after you stop; a block stops at once, as heavy things on a floor do. You can also take hold of
// something (drag) and pull it about.
#include <cmath>
#include <vector>
#include <algorithm>

namespace physics {

struct V2 {
	float x = 0, z = 0;
	V2 operator+(V2 b) const { return { x + b.x, z + b.z }; }
	V2 operator-(V2 b) const { return { x - b.x, z - b.z }; }
	V2 operator*(float k) const { return { x * k, z * k }; }
	float dot(V2 b) const { return x * b.x + z * b.z; }
	float len() const { return std::sqrt(x * x + z * z); }
};

// A convex shape seen from above: a circle (r > 0) or a polygon (corners, in order round it).
struct Shape { V2 c; float r = 0; std::vector<V2> corners; };

// How far, and which way, to move `a` so it no longer overlaps `b`. False if they don't overlap.
inline bool separate(const Shape& a, const Shape& b, V2& out)
{
	if (a.r > 0 && b.r > 0) {		// two circles
		const V2 d = a.c - b.c; const float L = d.len(), need = a.r + b.r;
		if (L >= need) return false;
		out = L > 1e-5f ? d * ((need - L) / L) : V2{ need, 0 };
		return true;
	}
	if (a.r > 0 || b.r > 0) {		// a circle and a polygon (or a line: a polygon of two corners)
		const Shape& C = a.r > 0 ? a : b, & P = a.r > 0 ? b : a;
		const size_t n = P.corners.size();
		float best = 1e30f; V2 q;
		for (size_t i = 0; i < (n == 2 ? 1 : n); i++) {		// the nearest point of its edges
			const V2 e0 = P.corners[i], e = P.corners[(i + 1) % n] - e0;
			const float t = std::min(std::max((C.c - e0).dot(e) / std::max(e.dot(e), 1e-9f), 0.0f), 1.0f);
			const V2 p = e0 + e * t; const float d = (C.c - p).dot(C.c - p);
			if (d < best) { best = d; q = p; }
		}
		bool inside = n > 2;
		for (size_t i = 0; i < n && inside; i++) { const V2 e = P.corners[(i + 1) % n] - P.corners[i]; inside = (C.c - P.corners[i]).x * e.z - (C.c - P.corners[i]).z * e.x <= 0; }
		const float d = std::sqrt(best);
		if (!inside && d >= C.r) return false;
		V2 away = d > 1e-5f ? (C.c - q) * (1 / d) : V2{ 1, 0 };
		if (inside) away = away * -1;
		const V2 m = away * (inside ? C.r + d : C.r - d);		// moves the circle
		out = a.r > 0 ? m : m * -1;
		return true;
	}
	// Two polygons: the separating axis test. The overlap is smallest along one of their edges' normals.
	float least = 1e30f; V2 axis;
	for (const Shape* s : { &a, &b }) {
		const size_t n = s->corners.size();
		for (size_t i = 0; i < (n == 2 ? 1 : n); i++) {
			const V2 e = s->corners[(i + 1) % n] - s->corners[i];
			V2 N = { -e.z, e.x }; const float L = N.len(); if (L < 1e-6f) continue; N = N * (1 / L);
			float a0 = 1e30f, a1 = -1e30f, b0 = 1e30f, b1 = -1e30f;
			for (const V2& p : a.corners) { const float d = p.dot(N); a0 = std::min(a0, d); a1 = std::max(a1, d); }
			for (const V2& p : b.corners) { const float d = p.dot(N); b0 = std::min(b0, d); b1 = std::max(b1, d); }
			const float o1 = b1 - a0, o2 = a1 - b0;		// push a along +N by o1, or along -N by o2
			if (o1 <= 0 || o2 <= 0) return false;
			if (o1 < least) { least = o1; axis = N; }
			if (o2 < least) { least = o2; axis = N * -1; }
		}
	}
	out = axis * least;
	return true;
}

struct Body {
	std::vector<int> parts;		// the objects that move with it
	bool ball = true;
	float r = 0;				// a ball's radius
	V2 half, u, v;				// a block's half sizes, along its two sides (unit)
	float top = 0, bottom = 0;	// y, up (smaller) and down
	V2 c, vel;					// where its middle is, and how fast it's going
	V2 moved;					// how far it's moved since its parts were last moved
	float mass = 1;
	// Asleep: it hasn't moved for a while. The renderer can then treat it as part of the room (its shadows kept, not
	// traced each frame), until something moves it again.
	bool asleep = true; float still = 0;
	bool held = false;			// you're holding it: it goes where it's pulled, and only there
	bool fixed = false;			// a sliding door: only the program moves it; nothing pushes it, and it slides into walls
	void nudge(V2 m) { c = c + m; moved = moved + m; asleep = false; still = 0; }
	Shape shape() const
	{
		Shape s; s.c = c;
		if (ball) { s.r = r; return s; }
		const V2 a = u * half.x, b = v * half.z;
		s.corners = { c - a - b, c + a - b, c + a + b, c - a + b };
		if ((s.corners[1] - s.corners[0]).x * (s.corners[2] - s.corners[1]).z - (s.corners[1] - s.corners[0]).z * (s.corners[2] - s.corners[1]).x < 0)
			std::reverse(s.corners.begin(), s.corners.end());		// anticlockwise, as the inside test above expects
		return s;
	}
};

struct Wall { V2 a, b; float top, bottom; };

struct World {
	std::vector<Body> bodies;
	std::vector<Wall> walls;
	float ball_drag = 0.8f, block_drag = 7, bounce = 0.55f;
	float ball_roll = 12;		// and a ball loses this much speed a second as well, so it comes to a stop rather than creeping

	static bool level(const Body& B, float top, float bottom) { return B.top < bottom && B.bottom > top; }

	// Push B out of the walls, and stop it going into them.
	void off_walls(Body& B)
	{
		if (B.fixed) return;
		const float far_ = (B.ball ? B.r : B.half.len()) + 1;		// all of it is within this of its middle
		for (int pass = 0; pass < 3; pass++) {
			bool any = false;
			for (const Wall& w : walls) {
				if (!level(B, w.top, w.bottom)) continue;
				// Nowhere near it: most walls, for every ball, four times a frame, so this has to be quick
				if (std::min(w.a.x, w.b.x) > B.c.x + far_ || std::max(w.a.x, w.b.x) < B.c.x - far_ || std::min(w.a.z, w.b.z) > B.c.z + far_ || std::max(w.a.z, w.b.z) < B.c.z - far_) continue;
				Shape line; line.corners = { w.a, w.b }; line.c = (w.a + w.b) * 0.5f;
				V2 m; if (!separate(B.shape(), line, m)) continue;
				B.nudge(m); any = true;
				const float L = m.len(); const V2 n = m * (1 / std::max(L, 1e-6f)), vn = n * B.vel.dot(n);
				if (B.vel.dot(n) < 0) B.vel = B.vel - vn * (1 + (B.ball ? bounce : 0));
			}
			if (!any) break;
		}
	}

	void hit_each_other()
	{
		for (size_t i = 0; i < bodies.size(); i++) for (size_t j = i + 1; j < bodies.size(); j++) {
			Body& A = bodies[i]; Body& B = bodies[j];
			if (A.fixed || B.fixed || !level(A, B.top, B.bottom)) continue;
			if (std::fabs(A.c.x - B.c.x) > 300 || std::fabs(A.c.z - B.c.z) > 300) continue;
			V2 m; if (!separate(A.shape(), B.shape(), m)) continue;
			const float ka = B.mass / (A.mass + B.mass), kb = 1 - ka;
			A.nudge(m * ka); B.nudge(m * -kb);
			const V2 n = m * (1 / std::max(m.len(), 1e-6f));
			const float closing = (A.vel - B.vel).dot(n);
			if (closing < 0) {
				const float e = A.ball && B.ball ? 0.9f : 0.2f, J = -(1 + e) * closing / (1 / A.mass + 1 / B.mass);
				A.vel = A.vel + n * (J / A.mass); B.vel = B.vel - n * (J / B.mass);
			}
		}
	}

	// You, at p, a circle of radius `you` from `head` to `knees`, walking at `walk`: push whatever's in the way.
	// True if anything was pushed.
	bool push(V2 p, float you, float head, float knees, V2 walk)
	{
		bool any = false;
		Shape me; me.c = p; me.r = you;
		for (Body& B : bodies) {
			if (B.fixed || !level(B, head, knees)) continue;
			V2 m; if (!separate(B.shape(), me, m)) continue;
			B.nudge(m); any = true;
			const V2 n = m * (1 / std::max(m.len(), 1e-6f));
			if (B.ball) {		// it rolls on at your speed along the push, no faster
				const float along = walk.dot(n);
				if (B.vel.dot(n) < along) B.vel = B.vel + n * (along - B.vel.dot(n));
			}
			off_walls(B);
		}
		if (any) hit_each_other();
		return any;
	}

	// Pull B towards `to`, no faster than `most` a second, pushing whatever's in the way. When you let go, a ball
	// keeps the speed it was pulled at.
	void drag(Body& B, V2 to, float most, float dt)
	{
		V2 d = to - B.c;
		const float L = d.len(), far_ = most * dt;
		if (L < 0.01f || dt <= 0) { if (B.ball) B.vel = { 0, 0 }; return; }
		if (L > far_) d = d * (far_ / L);
		B.nudge(d);
		B.vel = B.ball ? d * (1 / dt) : V2{ 0, 0 };
		off_walls(B);
		hit_each_other();
	}

	void step(float dt)
	{
		const int N = 4;
		const float h = dt / N;
		for (int s = 0; s < N; s++) {
			for (Body& B : bodies) {
				if (B.held) continue;
				if (!B.ball) B.vel = { 0, 0 };		// a block moves only while it's pushed
				const float sp = B.vel.len();
				if (sp < 0.5f) { B.vel = { 0, 0 }; if (!B.asleep && (B.still += h) > 0.5f) B.asleep = true; continue; }
				B.nudge(B.vel * h);
				B.vel = B.vel * std::max(0.0f, 1 - (B.ball ? ball_drag : block_drag) * h);
				if (B.ball) B.vel = B.vel * std::max(0.0f, 1 - ball_roll * h / sp);
			}
			hit_each_other();
			for (Body& B : bodies) off_walls(B);
		}
	}
};

}	// namespace physics
