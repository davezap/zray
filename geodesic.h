#pragma once
// ---- A geodesic dome --------------------------------------------------------------------------------
// A ball whose material has "geodesic" set looks like a geodesic dome: flat triangular panels on a frame of struts.
// It's still a ball to every ray (so it costs no more to hit), but where a ray hits it, the normal is the flat
// panel's, so each panel catches the light and reflects the sky on its own, and near a panel's edge is a strut.
//
// The panels are an icosahedron with each triangle cut into 64 (1280 in all). Which one a direction falls in is
// looked up in a small cube of guesses made at start-up, then made exact by stepping to a neighbour while the point
// is outside the guess.
#include <vector>
#include <map>
#include <array>
#include <cmath>
#include <algorithm>
#include "z_types.h"

struct Geodesic {
	struct Tri { int v[3]; int next[3]; Vec3 n; Vec3 e[3]; };		// next[i]: the panel across the edge opposite v[i]; e[i]: that edge's plane
	std::vector<Vec3> verts;
	std::vector<Tri> tris;
	static constexpr int N = 48;		// the guesses: a cube of N x N on each face
	std::vector<uint16_t> guess;

	void build(int levels = 3)
	{
		verts.clear(); tris.clear();
		const float t = (1 + std::sqrt(5.0f)) / 2;
		const float V[12][3] = { {-1,t,0},{1,t,0},{-1,-t,0},{1,-t,0},{0,-1,t},{0,1,t},{0,-1,-t},{0,1,-t},{t,0,-1},{t,0,1},{-t,0,-1},{-t,0,1} };
		for (auto& p : V) verts.push_back(Vec3{ p[0], p[1], p[2] }.unitary());
		std::vector<std::array<int, 3>> F = { {0,11,5},{0,5,1},{0,1,7},{0,7,10},{0,10,11},{1,5,9},{5,11,4},{11,10,2},{10,7,6},{7,1,8},
			{3,9,4},{3,4,2},{3,2,6},{3,6,8},{3,8,9},{4,9,5},{2,4,11},{6,2,10},{8,6,7},{9,8,1} };
		for (int l = 0; l < levels; l++) {
			std::map<std::pair<int, int>, int> mid;
			auto half = [&](int a, int b) {
				const auto key = std::make_pair(std::min(a, b), std::max(a, b));
				auto it = mid.find(key); if (it != mid.end()) return it->second;
				verts.push_back((verts[a] + verts[b]).unitary());
				return mid[key] = static_cast<int>(verts.size()) - 1;
			};
			std::vector<std::array<int, 3>> G;
			for (auto& f : F) {
				const int a = half(f[0], f[1]), b = half(f[1], f[2]), c = half(f[2], f[0]);
				G.push_back({ f[0], a, c }); G.push_back({ f[1], b, a }); G.push_back({ f[2], c, b }); G.push_back({ a, b, c });
			}
			F.swap(G);
		}
		std::map<std::pair<int, int>, std::vector<int>> by_edge;
		for (size_t i = 0; i < F.size(); i++) {
			Tri T;
			for (int k = 0; k < 3; k++) T.v[k] = F[i][k];
			Vec3 A = verts[T.v[0]], B = verts[T.v[1]], C = verts[T.v[2]];
			Vec3 ab = B - A, ac = C - A;
			T.n = ab.cross_product(ac).unitary();
			if (T.n.dot(A) < 0) { std::swap(T.v[1], T.v[2]); T.n = T.n * -1; }
			for (int k = 0; k < 3; k++) {		// a plane through the centre and edge k: positive on the panel's side
				Vec3 P = verts[T.v[(k + 1) % 3]], Q = verts[T.v[(k + 2) % 3]];
				Vec3 e = P.cross_product(Q).unitary();
				if (e.dot(verts[T.v[k]]) < 0) e = e * -1;
				T.e[k] = e;
				by_edge[std::make_pair(std::min(T.v[(k + 1) % 3], T.v[(k + 2) % 3]), std::max(T.v[(k + 1) % 3], T.v[(k + 2) % 3]))].push_back(static_cast<int>(i));
			}
			tris.push_back(T);
		}
		for (size_t i = 0; i < tris.size(); i++) for (int k = 0; k < 3; k++) {
			const int a = tris[i].v[(k + 1) % 3], b = tris[i].v[(k + 2) % 3];
			const auto& two = by_edge[std::make_pair(std::min(a, b), std::max(a, b))];
			tris[i].next[k] = two[0] == static_cast<int>(i) ? two[1] : two[0];
		}
		std::vector<Vec3> mids;
		for (auto& T : tris) mids.push_back((verts[T.v[0]] + verts[T.v[1]] + verts[T.v[2]]).unitary());
		guess.assign(static_cast<size_t>(6) * N * N, 0);
		for (int f = 0; f < 6; f++) for (int y = 0; y < N; y++) for (int x = 0; x < N; x++) {
			const Vec3 d = from_face(f, (x + 0.5f) / N, (y + 0.5f) / N);
			int best = 0; float bd = -2;
			for (size_t i = 0; i < mids.size(); i++) { const float q = mids[i].dot(d); if (q > bd) { bd = q; best = static_cast<int>(i); } }
			guess[(static_cast<size_t>(f) * N + y) * N + x] = static_cast<uint16_t>(best);
		}
	}

	// The panel that direction d (unit, from the centre) falls in, and how far into it from its nearest edge
	// (as an angle, roughly: in units of the ball's radius).
	inline const Tri& find(const Vec3& d, float& in) const
	{
		int f; float u, v;
		to_face(d, f, u, v);
		const int x = std::min(static_cast<int>(u * N), N - 1), y = std::min(static_cast<int>(v * N), N - 1);
		int i = guess[(static_cast<size_t>(f) * N + y) * N + x];
		for (int step = 0; step < 8; step++) {
			const Tri& T = tris[i];
			int out = -1; float worst = 0;
			for (int k = 0; k < 3; k++) { const float s = T.e[k].dot(d); if (s < worst) { worst = s; out = k; } }
			if (out < 0) break;
			i = T.next[out];
		}
		const Tri& T = tris[i];
		in = std::min(T.e[0].dot(d), std::min(T.e[1].dot(d), T.e[2].dot(d)));
		return T;
	}

	static inline void to_face(const Vec3& d, int& f, float& u, float& v)
	{
		const float ax = std::fabs(d.x), ay = std::fabs(d.y), az = std::fabs(d.z);
		float m, a, b;
		if (ax >= ay && ax >= az) { f = d.x > 0 ? 0 : 1; m = ax; a = d.x > 0 ? -d.z : d.z; b = d.y; }
		else if (ay >= az) { f = d.y > 0 ? 2 : 3; m = ay; a = d.x; b = d.y > 0 ? d.z : -d.z; }
		else { f = d.z > 0 ? 4 : 5; m = az; a = d.z > 0 ? d.x : -d.x; b = d.y; }
		u = 0.5f * (a / m + 1); v = 0.5f * (b / m + 1);
	}
	static inline Vec3 from_face(int f, float u, float v)
	{
		const float a = 2 * u - 1, b = 2 * v - 1;
		Vec3 d;
		switch (f) {
		case 0: d = { 1, b, -a }; break;
		case 1: d = { -1, b, a }; break;
		case 2: d = { a, 1, b }; break;
		case 3: d = { a, -1, -b }; break;
		case 4: d = { a, b, 1 }; break;
		default: d = { -a, b, -1 }; break;
		}
		return d.unitary();
	}
};
