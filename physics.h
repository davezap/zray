#pragma once
// ---- Things you can push ------------------------------------------------------------------------------
// Balls that roll and knock each other about, and blocks that slide along the floor when you walk into them. Nearly
// all of it happens seen from above, in x and z: a ball is a circle and a block a rectangle (it keeps the angle it was
// set at), and the walls are lines. Each frame, a few small steps:
//   - everything moves by its speed, and slows down: a ball rolls a long way, a block stops almost at once;
//   - anything that has gone into a wall or into something else is pushed straight back out, the shortest way, and
//     loses the part of its speed that went into it (a ball bounces back with some of it);
//   - two balls that meet share their speed along the line between them, as billiard balls do.
// You're a circle too. Walking into something pushes it out of your way, never faster than you're walking. A ball
// keeps rolling after you stop; a block stops at once, as heavy things on a floor do. You can also take hold of
// something (drag) and pull it about.
//
// Outside there's a height as well: things sit on the land, and a ball on a slope is pulled down it (see Land). A slope
// too gentle to beat the grass holds a ball still. Indoors the floors are flat, and none of that is looked at.
#include <cmath>
#include <vector>
#include <functional>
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
	float lifted = 0;			// and how far up (less than 0) or down
	float mass = 1;
	// Asleep: it hasn't moved for a while. The renderer can then treat it as part of the room (its shadows kept, not
	// traced each frame), until something moves it again.
	bool asleep = true; float still = 0;
	bool held = false;			// you're holding it: it goes where it's pulled, and only there
	bool outside = false;		// on the land, not a floor
	float floor = 0;			// indoors: the y of the floor it stands on
	V2 stepped;					// how far it's moved since settle() last looked
	float stuck = 0;			// how long it's got nowhere, on a slope
	float fall = 0;				// outside: how fast it's going down
	bool air = false;			// and it's off the ground
	bool propped = false;		// asleep on a slope it would roll down, but for something in its way
	bool walled = false;		// and that's (partly) something that never moves
	V2 rest;					// where it was when it last seemed to stop
	bool fixed = false;			// a sliding door: only the program moves it; nothing pushes it, and it slides into walls
	void nudge(V2 m) { c = c + m; moved = moved + m; stepped = stepped + m; asleep = propped = false; still = 0; }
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

struct Wall { V2 a, b; float top, bottom; bool indoors = false; };		// something outside takes no notice of the walls under the hill

// A ball that never moves: something to bump into, from its own side of the hill.
struct Post { V2 c; float r, y; bool indoors; };

// A cylinder or a capsule, seen from above: everything within r of the line from a to b. Its ends are at heights ya and yb.
struct Rail { V2 a, b; float r, top, bottom, ya, yb; bool indoors; };

// The land outside. y points down, so uphill is a smaller y. The way in is a gap in the line z = mouth_z, between
// mouth_x0 and mouth_x1; everything past that line, unless it came through the gap, is up on the hill.
struct Land {
	std::function<float(float, float)> y;		// how high the ground is at x, z. Empty = there's no outside
	float mouth_x0 = 0, mouth_x1 = 0, mouth_z = 0, edge = 1e30f;
	float gravity = 440;		// a rolling ball is pulled down a slope by this times the slope's sine, a second (5/7 of falling: the rest goes into its spin)
	float grass = 40, drag = 0.4f;		// what it loses to the grass and the air, a second (indoors: ball_roll, ball_drag). On the flat it stops about as soon as indoors
	float hold = 50;			// a slope that pulls less than this (about 6 degrees) doesn't start a ball rolling, and stops a slow one

	bool on() const { return static_cast<bool>(y); }
	bool gap(float x) const { return x > mouth_x0 && x < mouth_x1; }
	// The hill ends in a cliff at the mouth. Something in front of it stands on what's in front of it.
	float under(V2 p, V2 from) const { return y(p.x, from.z <= mouth_z ? std::min(p.z, mouth_z) : std::max(p.z, mouth_z + 1)); }
	// Which way is up at c, and how steep: how much higher the ground gets for each unit that way. Taken across the
	// width of the thing, so that it changes smoothly.
	V2 up(V2 c, float wide) const
	{
		auto slope = [&](V2 d) { const V2 a = c + d, b = c - d; return (under(b, c) - under(a, c)) / (2 * wide); };
		return { slope({ wide, 0 }), slope({ 0, wide }) };
	}
	// The y of the bottom of a ball resting on the ground at c. On a slope it touches uphill of its middle.
	float seat(V2 c, float r, V2 up) const
	{
		float y = under(c, c);
		auto touch = [&](V2 d) { y = std::min(y, under(c + d, c) + r - std::sqrt(std::max(r * r - d.dot(d), 0.0f))); };
		const float s = up.len();
		if (s > 1e-4f) touch(up * (r / std::sqrt(1 + s * s)));
		for (int k = 0; k < 8; k++) { const float d = (k & 1 ? -0.6f : 0.6f) * r, e = 0.7071f * d; touch(k < 2 ? V2{ d, 0 } : k < 4 ? V2{ 0, d } : k < 6 ? V2{ e, e } : V2{ e, -e }); }		// and in a dip, or at the foot of a bank
		return y;
	}
};

struct World {
	std::vector<Body> bodies;
	std::vector<Wall> walls;
	std::vector<Post> posts;
	std::vector<Rail> rails;
	Land land;
	struct { V2 c; float r = 22, feet = 0; bool outside = false; } you;		// where you're standing: a ball that rolls down onto you stops
	float ball_drag = 0.8f, block_drag = 7, bounce = 0.55f;
	float ball_roll = 12;		// and a ball loses this much speed a second as well, so it comes to a stop rather than creeping

	static bool level(const Body& B, float top, float bottom) { return B.top < bottom && B.bottom > top; }

	// It's come out of the tunnel, or gone in, or moved over the land: put it at the right height.
	void settle(Body& B, float h = 0)
	{
		if (!land.on() || B.fixed) return;
		if (B.outside) {
			const float x = std::min(std::max(B.c.x, -land.edge), land.edge), z = std::min(std::max(B.c.z, -land.edge), land.edge);
			if (x != B.c.x || z != B.c.z) { B.nudge(V2{ x, z } - B.c); B.vel = { 0, 0 }; }
		}
		const float was = B.c.z - B.stepped.z;		// before this move
		B.stepped = { 0, 0 };
		if (!B.outside) { if (B.c.z <= land.mouth_z) B.outside = true; }
		else if (was <= land.mouth_z && B.c.z > land.mouth_z && land.gap(B.c.x) && B.bottom > B.floor - 60) B.outside = false;
		float to = B.floor;
		if (B.outside) {
			if (B.ball) to = land.seat(B.c, B.r, land.up(B.c, B.r * 0.5f));
			else {		// a block stays upright, dug in on the uphill side
				to = -1e30f;
				for (const V2& p : { B.c, B.c - B.u * B.half.x - B.v * B.half.z, B.c + B.u * B.half.x - B.v * B.half.z, B.c + B.u * B.half.x + B.v * B.half.z, B.c - B.u * B.half.x + B.v * B.half.z }) to = std::max(to, land.under(p, B.c));
			}
		}
		// Up at once; down no faster than it can fall, so a quick ball flies off the top of a bank.
		float down = to - B.bottom;
		if (B.outside && B.ball && h > 0) {
			B.fall += land.gravity * 1.4f * h;
			B.air = down > B.fall * h + 0.05f;
			if (B.air) down = B.fall * h; else B.fall = std::max(down / h, 0.0f);
		}
		else B.air = false;
		if (down != 0) { B.top += down; B.bottom += down; B.lifted += down; }
	}
	// Is it on the ground, on a slope steep enough to roll down? Then `pull` is how hard, a second.
	bool rolls(const Body& B, V2& pull) const
	{
		pull = { 0, 0 };
		if (!B.outside || !B.ball) return false;
		const V2 up = land.up(B.c, B.r * 0.5f);
		pull = up * (-land.gravity / (1 + up.dot(up)));		// seen from above
		return pull.len() > (B.vel.len() < 4 ? land.hold : land.grass);
	}
	// Two things outside are level if they're both on the ground near each other, however steep it is.
	static bool level(const Body& A, const Body& B) { return level(A, B.top, B.bottom) || (A.outside && B.outside && std::fabs(A.bottom - B.bottom) < 60); }
	bool near_you(const Body& B) const { return B.outside && you.outside && std::fabs(B.bottom - you.feet) < 60; }
	bool reaches(const Body& B, float head, float knees) const { return level(B, head, knees) || near_you(B); }

	// What it bumps into of `P`, seen from above: a ball touches a higher or lower one before their middles are level.
	static bool post_near(const Body& B, const Post& P, Shape& s)
	{
		if (P.indoors == B.outside) return false;
		if (!B.ball) { if (!level(B, P.y - P.r, P.y + P.r)) return false; s.c = P.c; s.r = P.r; return true; }
		const float dy = (B.top + B.bottom) / 2 - P.y, reach = B.r + P.r, w2 = reach * reach - dy * dy;
		if (w2 <= 0) return false;
		s.c = P.c; s.r = std::sqrt(w2) - B.r;
		return s.r > 0;
	}

	// The same for a cylinder: the part of it as high as B, and of that the spot nearest to B.
	static bool rail_near(const Body& B, const Rail& R, Shape& s)
	{
		if (R.indoors == B.outside || !level(B, R.top, R.bottom)) return false;
		const V2 d = R.b - R.a; const float dy = R.yb - R.ya, len = std::sqrt(d.dot(d) + dy * dy), w = R.r * d.len() / std::max(len, 1e-6f);
		float k0 = 0, k1 = 1;
		if (std::fabs(dy) > 1e-3f) { float p = (B.top - w - R.ya) / dy, q = (B.bottom + w - R.ya) / dy; if (p > q) std::swap(p, q); k0 = std::max(k0, std::min(p, 1.0f)); k1 = std::max(std::min(k1, q), k0); }
		if (!B.ball && d.len() * (k1 - k0) > 1) {		// a block against a rail: all of that part, as wide as it is
			const V2 n = V2{ -d.z, d.x } * (R.r / d.len()), a = R.a + d * k0, b = R.a + d * k1;
			s.c = (a + b) * 0.5f; s.r = 0; s.corners = { a - n, b - n, b + n, a + n };
			return true;
		}
		const float k = std::min(std::max((B.c - R.a).dot(d) / std::max(d.dot(d), 1e-9f), k0), k1);
		s.c = R.a + d * k; s.r = R.r;
		return true;
	}

	// A step of B's got it into something, `m` is the way out: take it, and lose the speed that went in.
	void bounce_off(Body& B, V2 m)
	{
		B.nudge(m);
		const float L = m.len(); const V2 n = m * (1 / std::max(L, 1e-6f)), vn = n * B.vel.dot(n);
		if (B.vel.dot(n) < 0) B.vel = B.vel - vn * (1 + (B.ball ? bounce : 0));
	}

	// Push B out of the walls, and stop it going into them.
	void off_walls(Body& B)
	{
		if (B.fixed) return;
		const float far_ = (B.ball ? B.r : B.half.len()) + 1;		// all of it is within this of its middle
		for (int pass = 0; pass < 3; pass++) {
			bool any = false;
			for (const Wall& w : walls) {
				if ((B.outside && w.indoors) || !level(B, w.top, w.bottom)) continue;
				// Nowhere near it: most walls, for every ball, four times a frame, so this has to be quick
				if (std::min(w.a.x, w.b.x) > B.c.x + far_ || std::max(w.a.x, w.b.x) < B.c.x - far_ || std::min(w.a.z, w.b.z) > B.c.z + far_ || std::max(w.a.z, w.b.z) < B.c.z - far_) continue;
				Shape line; line.corners = { w.a, w.b }; line.c = (w.a + w.b) * 0.5f;
				V2 m; if (!separate(B.shape(), line, m)) continue;
				bounce_off(B, m); any = true;
			}
			for (const Post& P : posts) {
				if (std::fabs(P.c.x - B.c.x) > far_ + P.r || std::fabs(P.c.z - B.c.z) > far_ + P.r) continue;
				Shape s; V2 m; if (!post_near(B, P, s) || !separate(B.shape(), s, m)) continue;
				bounce_off(B, m); any = true;
			}
			for (const Rail& R : rails) {
				const float w = far_ + R.r;
				if (std::min(R.a.x, R.b.x) > B.c.x + w || std::max(R.a.x, R.b.x) < B.c.x - w || std::min(R.a.z, R.b.z) > B.c.z + w || std::max(R.a.z, R.b.z) < B.c.z - w) continue;
				Shape s; V2 m; if (!rail_near(B, R, s) || !separate(B.shape(), s, m)) continue;
				bounce_off(B, m); any = true;
			}
			if (!any) break;
		}
	}

	void hit_each_other()
	{
		for (size_t i = 0; i < bodies.size(); i++) for (size_t j = i + 1; j < bodies.size(); j++) {
			Body& A = bodies[i]; Body& B = bodies[j];
			if (A.fixed || B.fixed || (A.asleep && B.asleep) || !level(A, B)) continue;
			if (std::fabs(A.c.x - B.c.x) > 300 || std::fabs(A.c.z - B.c.z) > 300) continue;
			V2 m; if (!separate(A.shape(), B.shape(), m)) continue;
			const V2 n = m * (1 / std::max(m.len(), 1e-6f));
			const float closing = (A.vel - B.vel).dot(n);
			if (m.len() < 0.01f && closing > -1) continue;		// only touching: rounding would keep them both awake for ever
			// One leaning on another that's asleep on a slope: that needn't wake it
			if ((A.propped || B.propped) && m.len() < 0.5f && closing > -10) { Body& C = A.propped ? B : A; C.nudge(A.propped ? m * -1 : m); C.vel = C.vel - n * C.vel.dot(n); continue; }
			const float ka = B.mass / (A.mass + B.mass), kb = 1 - ka;
			A.nudge(m * ka); B.nudge(m * -kb);
			if (closing < 0) {
				const float e = A.ball && B.ball ? 0.9f : 0.2f, J = -(1 + e) * closing / (1 / A.mass + 1 / B.mass);
				A.vel = A.vel + n * (J / A.mass); B.vel = B.vel - n * (J / B.mass);
			}
		}
	}

	// Is there still something downhill of it, holding it there?
	bool still_propped(const Body& B, V2 pull) const
	{
		if (B.walled) return true;
		Shape s = B.shape(); s.c = s.c + pull * (2 / std::max(pull.len(), 1e-6f)); V2 m;
		for (const Body& A : bodies) if (&A != &B && !A.fixed && level(A, B) && std::fabs(A.c.x - B.c.x) < 300 && std::fabs(A.c.z - B.c.z) < 300 && separate(s, A.shape(), m)) return true;
		Shape me; me.c = you.c; me.r = you.r;
		return near_you(B) && separate(s, me, m);
	}
	// It's stopping: does something that never moves hold it?
	bool against_wall(const Body& B, V2 pull) const
	{
		World probe; probe.walls = walls; probe.posts = posts; probe.rails = rails; Body C = B;
		C.c = C.c + pull * (2 / std::max(pull.len(), 1e-6f)); C.moved = { 0, 0 };
		probe.off_walls(C);
		return C.moved.len() > 0;
	}

	// You, at p, a circle of radius `you` from `head` to `knees`, walking at `walk`: push whatever's in the way.
	// True if anything was pushed.
	bool push(V2 p, float you, float head, float knees, V2 walk)
	{
		bool any = false;
		Shape me; me.c = p; me.r = you;
		for (Body& B : bodies) {
			if (B.fixed || !reaches(B, head, knees)) continue;
			V2 m; if (!separate(B.shape(), me, m)) continue;
			B.nudge(m); any = true;
			const V2 n = m * (1 / std::max(m.len(), 1e-6f));
			if (B.ball) {		// it rolls on at your speed along the push, no faster
				const float along = walk.dot(n);
				if (B.vel.dot(n) < along) B.vel = B.vel + n * (along - B.vel.dot(n));
			}
			off_walls(B);
			settle(B);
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
		settle(B);
	}

	void step(float dt)
	{
		const int N = 4;
		const float h = dt / N;
		for (int s = 0; s < N; s++) {
			for (Body& B : bodies) {
				if (B.held) continue;
				if (!B.ball) B.vel = { 0, 0 };		// a block moves only while it's pushed
				V2 pull; bool slope = false;
				if (B.outside && B.ball && !(B.asleep && !B.propped)) {
					slope = rolls(B, pull);
					if (B.asleep) {
						if (!slope || still_propped(B, pull)) continue;
						B.nudge({ 0, 0 });		// what held it has gone
					}
					if (B.air) { B.nudge(B.vel * h); continue; }
					// Held by something, it never quite stops, so what counts is that it's got nowhere for half a second.
					if (slope) {
						if ((B.c - B.rest).len() > 1) { B.rest = B.c; B.still = 0; B.stuck = 0; }
						else if ((B.stuck += h) > 0.5f) {		// or it's only just started rolling
							B.stuck = 0; B.walled = against_wall(B, pull);
							if (still_propped(B, pull)) { B.vel = { 0, 0 }; B.asleep = B.propped = true; continue; }
						}
						B.vel = B.vel + pull * h;
					}
				}
				const float sp = B.vel.len();
				if (!slope && sp < (B.outside ? 4 : 0.5f)) { B.vel = { 0, 0 };
					if (B.outside && !B.asleep) { if ((B.c - B.rest).len() > 1) { B.rest = B.c; B.stuck = 0; } else B.still = std::max(B.still, B.stuck += h); }		// it may be leaning on something, which nudges it
					if (!B.asleep && (B.still += h) > 0.5f) { B.asleep = true; B.propped = false; B.stuck = 0; }
					continue;
				}
				B.nudge(B.vel * h);
				B.vel = B.vel * std::max(0.0f, 1 - (!B.ball ? block_drag : B.outside ? land.drag : ball_drag) * h);
				if (B.ball) B.vel = B.vel * std::max(0.0f, 1 - (B.outside ? land.grass : ball_roll) * h / std::max(sp, 1e-3f));
			}
			hit_each_other();
			for (Body& B : bodies) {
				off_walls(B);
				if (!B.held && !B.asleep && near_you(B)) {
					Shape me; me.c = you.c; me.r = you.r;
					V2 m; if (separate(B.shape(), me, m)) { const float b = bounce; bounce = 0.2f; bounce_off(B, m); bounce = b; }
				}
				if (!B.asleep) settle(B, h);
			}
		}
	}
};

}	// namespace physics
