#pragma once
// ---- Krill ----------------------------------------------------------------------------------------------------------
// A crowd of tiny shrimps let go in a tank of water. They burst in at one spot, slow down in the water, then drift
// down, each at its own speed, swirling a little and flicking backwards now and then, as krill do. They slide off
// solid balls in the tank (a whale is made of them), lie on the bottom for a while, and fade away.
// This only works out where they are. How they're drawn is in engine.cpp: draw_krill().
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace krill {

struct V3 { float x = 0, y = 0, z = 0; };		// y points down
struct Ball { V3 c; float r = 0; };

struct One {
	V3 p, v;					// where it is and how fast it's going
	float yaw = 0, pitch = 0;	// which way it points
	float size = 1, sink = 1;	// against the usual
	float phase = 0;			// so no two move alike
	float left = 1e9f;			// seconds until it's gone: counts down once it's on the bottom
	float age = 0;
	bool down = false;			// on the bottom
	float seen() const { return std::min(std::min(left / 3, age / 0.25f), 1.0f); }		// fades in quickly, and out over 3 seconds
};

struct Swarm {
	V3 at, spread;				// where they're let go: the middle, and how far either way
	V3 lo, hi;					// the water they stay in
	int count = 1500, most = 4500;	// how many each time, and at once. Over that, the oldest go early
	float over = 2.5f;			// seconds they take to come out
	float sink = 24;			// how fast they drift down
	float rest = 20;			// seconds they lie on the bottom
	std::vector<Ball> solid; V3 solid_lo, solid_hi;		// and a box round them all: see box_solid()
	std::vector<One> all;		// oldest first
	int to_come = 0;
	float due = 0, t = 0;
	uint32_t seed = 12345;

	float r01() { seed = seed * 1664525u + 1013904223u; return (seed >> 8) / 16777216.0f; }
	float r11() { return r01() * 2 - 1; }

	void box_solid()
	{
		solid_lo = { 1e30f, 1e30f, 1e30f }; solid_hi = { -1e30f, -1e30f, -1e30f };
		for (const Ball& b : solid) {
			const float R = b.r + 2;
			solid_lo = { std::min(solid_lo.x, b.c.x - R), std::min(solid_lo.y, b.c.y - R), std::min(solid_lo.z, b.c.z - R) };
			solid_hi = { std::max(solid_hi.x, b.c.x + R), std::max(solid_hi.y, b.c.y + R), std::max(solid_hi.z, b.c.z + R) };
		}
	}

	void release()
	{
		to_come = std::min(to_come + count, most);
		const int over_by = static_cast<int>(all.size()) + to_come - most;
		for (int i = 0; i < over_by && i < static_cast<int>(all.size()); i++) all[i].left = std::min(all[i].left, 2.0f);
	}

	void step(float dt)
	{
		if (all.empty() && !to_come) return;
		t += dt;
		due += to_come ? dt * count / std::max(over, 0.01f) * std::max(1.0f, static_cast<float>(to_come) / count) : 0;
		for (; to_come && due >= 1; due -= 1, to_come--) {
			One k;
			float x, y, z; do { x = r11(); y = r11(); z = r11(); } while (x * x + y * y + z * z > 1);		// anywhere in a ball
			k.p = { at.x + x * spread.x, at.y + y * spread.y, at.z + z * spread.z };
			k.v = { x * 45 + r11() * 20, 90 + 170 * r01(), z * 45 + r11() * 20 };
			k.yaw = r01() * 6.2831853f; k.phase = r01() * 6.2831853f;
			k.size = 0.75f + 0.5f * r01(); k.sink = 0.6f + 0.8f * r01();
			all.push_back(k);
		}
		const float slow = 1 - std::exp(-1.6f * dt);
		size_t kept = 0;
		for (size_t i = 0; i < all.size(); i++) {
			One k = all[i];
			k.age += dt;
			if (k.left < 1e8f && (k.left -= dt) <= 0) continue;
			if (!k.down) {
				// the water it's in: slow, wide swirls, the same for its neighbours, and a small wobble of its own
				const float a = t * 0.35f, w = t * 2.1f + k.phase;
				const V3 want = {
					8 * std::sin(k.p.y * 0.017f + a) + 6 * std::sin(k.p.z * 0.029f - a * 1.7f) + 4 * std::sin(w),
					sink * k.sink + 5 * std::sin(k.p.x * 0.031f + a * 1.3f) + 3 * std::sin(w * 1.3f),
					8 * std::cos(k.p.y * 0.015f - a * 0.8f) + 6 * std::sin(k.p.x * 0.027f + a) + 4 * std::cos(w * 0.9f) };
				k.v.x += (want.x - k.v.x) * slow; k.v.y += (want.y - k.v.y) * slow; k.v.z += (want.z - k.v.z) * slow;
				if (r01() < 0.12f * dt) {		// a flick of the tail: it shoots backwards
					k.v.x -= 55 * std::cos(k.yaw); k.v.z -= 55 * std::sin(k.yaw); k.v.y -= 25 * r01();
					k.yaw += r11() * 0.8f;
				}
				k.yaw += 0.5f * std::sin(w * 0.4f) * dt;
				k.pitch = 0.35f * std::sin(w * 0.6f + k.phase);
				k.p.x += k.v.x * dt; k.p.y += k.v.y * dt; k.p.z += k.v.z * dt;
				if (k.p.x > solid_lo.x && k.p.x < solid_hi.x && k.p.y > solid_lo.y && k.p.y < solid_hi.y && k.p.z > solid_lo.z && k.p.z < solid_hi.z) for (const Ball& b : solid) {
					const float R = b.r + 2, dx = k.p.x - b.c.x; if (dx > R || dx < -R) continue;
					const float dy = k.p.y - b.c.y, dz = k.p.z - b.c.z, d2 = dx * dx + dy * dy + dz * dz;
					if (d2 >= R * R || d2 < 1e-6f) continue;
					const float m = R / std::sqrt(d2);
					k.p = { b.c.x + dx * m, b.c.y + dy * m, b.c.z + dz * m };
				}
				k.p.x = std::clamp(k.p.x, lo.x, hi.x); k.p.z = std::clamp(k.p.z, lo.z, hi.z); k.p.y = std::max(k.p.y, lo.y);
				if (k.p.y >= hi.y) { k.p.y = hi.y; k.down = true; k.pitch = 0; k.left = std::min(k.left, rest * (0.7f + 0.6f * r01())); }
			}
			all[kept++] = k;
		}
		all.resize(kept);
	}
};

}	// namespace krill
