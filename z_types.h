#pragma once

#include <bit>
#include <cstdint>
#include <string>
#include <algorithm>
#include <type_traits>
#include <vector>
#include <SDL3/SDL.h>
#include "z_math.h"

#include "json.hpp"


typedef unsigned int z_size_t;
typedef unsigned int z_screen_t;	// used for x an y coordinates in to textures and the display
typedef unsigned char BYTE;


struct UV
{
	float u = 0.0f, v = 0.0f;

	void fromJSON(json::JSON& j)
	{
		if (j.at(0).JSONType() == json::JSON::Class::Integral)
			u = static_cast<float>(j.at(0).ToInt());
		else
			u = static_cast<float>(j.at(0).ToFloat());

		if (j.at(1).JSONType() == json::JSON::Class::Integral)
			v = static_cast<float>(j.at(1).ToInt());
		else
			v = static_cast<float>(j.at(1).ToFloat());
	}

};


// Vector struct and all related vector math.
struct Vec3 {

	float x, y, z;

	inline Vec3 operator-() const {
		return Vec3(-x, -y, -z);
	}
	//float operator[](int i) const { return e[i]; }
	//float& operator[](int i) { return e[i]; }


	inline Vec3 operator-(const Vec3& other) const {
		return { x - other.x, y - other.y, z - other.z };
	}

	inline void operator-=(Vec3& rhs) {
		x -= rhs.x;
		y -= rhs.y;
		z -= rhs.z;
	}


	inline Vec3 operator+(const Vec3& other) const {
		return { x + other.x, y + other.y, z + other.z };
	}

	inline void operator+=(Vec3& rhs) {
		x += rhs.x;
		y += rhs.y;
		z += rhs.z;
	}

	inline Vec3 operator*(float s) const { return { x * s, y * s, z * s }; }

	inline Vec3& operator*=(float t) {
		x *= t;
		y *= t;
		z *= t;
		return *this;
	}

	inline Vec3 operator/(float s) const { s = 1 / s;  return { x * s, y * s, z * s }; }

	inline Vec3& operator/=(float t) {
		return *this *= 1 / t;
	}

	inline void offset(Vec3 delta)
	{
		*this += delta;
	}

	inline float length() const {
		return std::sqrt(length_squared());
	}

	inline float length_squared() const {
		return x * x + y * y + z * z;
	}


	inline Vec3 unitary() const {
		float len = 1/length();
		return { x * len, y * len, z * len };
	}

	// Dot product
	inline float dot(const Vec3& other) const {
		return x * other.x + y * other.y + z * other.z;
	}



	// dot product, used to get cosine angle between two vectors.
	inline float cos_angle(const Vec3& other)
	{
		return dot(other) / (length() * other.length());
	}

	inline Vec3 cross_product(const Vec3& B) const
	{
		return { +(y * B.z - z * B.y),
				-(x * B.z - z * B.x),
				+(x * B.y - y * B.x) };
	}

	void inline roll360()
	{
		x = fmod(x, 360.0f);
		y = fmod(y, 360.0f);
		z = fmod(z, 360.0f);
	}
	/*
	inline void fromJSON(JSON& j)
	{
		x = static_cast<float>(j.at(0).ToFloat());
		y = static_cast<float>(j.at(1).ToFloat());
		z = static_cast<float>(j.at(2).ToFloat());
	}
	*/
	void fromJSON(json::JSON& j)
	{
		if (j.at(0).JSONType() == json::JSON::Class::Integral)
			x = static_cast<float>(j.at(0).ToInt());
		else
			x = static_cast<float>(j.at(0).ToFloat());

		if (j.at(1).JSONType() == json::JSON::Class::Integral)
			y = static_cast<float>(j.at(1).ToInt());
		else
			y = static_cast<float>(j.at(1).ToFloat());

		if (j.at(2).JSONType() == json::JSON::Class::Integral)
			z = static_cast<float>(j.at(2).ToInt());
		else
			z = static_cast<float>(j.at(2).ToFloat());
	}

};


struct Matrix44 {
	float m[4][4];

	Matrix44()
	{
		ident();
	}

	inline void ident()
	{
		m[0][0] = 1; m[0][1] = 0; m[0][2] = 0; m[0][3] = 0;
		m[1][0] = 0; m[1][1] = 1; m[1][2] = 0; m[1][3] = 0;
		m[2][0] = 0; m[2][1] = 0; m[2][2] = 1; m[2][3] = 0;
		m[3][0] = 0; m[3][1] = 0; m[3][2] = 0; m[3][3] = 1;
	}

	inline void multiply(float m2[4][4])
	{

		float temp[4][4] = { 0 };

		for (unsigned char i = 0; i < 4; i++)
			for (unsigned char j = 0; j < 4; j++)
				for (unsigned char k = 0; k < 4; k++)
					temp[i][j] += (m[i][k] * m2[k][j]);


		for (unsigned char i = 0; i < 4; i++)
		{
			m[i][0] = temp[i][0];
			m[i][1] = temp[i][1];
			m[i][2] = temp[i][2];
			m[i][3] = temp[i][3];
		}
	}

	inline void rotate(Vec3& Ang)
	{
		float rmat[4][4];

		// X
		rmat[0][0] = 1;		rmat[0][1] = 0;				rmat[0][2] = 0;				rmat[0][3] = 0;
		rmat[1][0] = 0;		rmat[1][1] = MyCos(Ang.x);	rmat[1][2] = MySin(Ang.x);	rmat[1][3] = 0;
		rmat[2][0] = 0;		rmat[2][1] = -MySin(Ang.x);	rmat[2][2] = MyCos(Ang.x);	rmat[2][3] = 0;
		rmat[3][0] = 0;		rmat[3][1] = 0;				rmat[3][2] = 0;				rmat[3][3] = 1;
		multiply(rmat);

		// Z
		rmat[0][0] = MyCos(Ang.z);	rmat[0][1] = MySin(Ang.z);	rmat[0][2] = 0;		rmat[0][3] = 0;
		rmat[1][0] = -MySin(Ang.z);	rmat[1][1] = MyCos(Ang.z);	rmat[1][2] = 0;		rmat[1][3] = 0;
		rmat[2][0] = 0;				rmat[2][1] = 0;				rmat[2][2] = 1;		rmat[2][3] = 0;
		rmat[3][0] = 0;				rmat[3][1] = 0;				rmat[3][2] = 0;		rmat[3][3] = 1;
		multiply(rmat);

		// Y
		rmat[0][0] = MyCos(Ang.y);	rmat[0][1] = 0;		rmat[0][2] = -MySin(Ang.y);	rmat[0][3] = 0;
		rmat[1][0] = 0;				rmat[1][1] = 1;		rmat[1][2] = 0;				rmat[1][3] = 0;
		rmat[2][0] = MySin(Ang.y);	rmat[2][1] = 0;		rmat[2][2] = MyCos(Ang.y);	rmat[2][3] = 0;
		rmat[3][0] = 0;				rmat[3][1] = 0;		rmat[3][2] = 0;				rmat[3][3] = 1;
		multiply(rmat);



	}

	inline void translate(Vec3& p)
	{
		float tmat[4][4];

		tmat[0][0] = 1; tmat[0][1] = 0; tmat[0][2] = 0; tmat[0][3] = 0;
		tmat[1][0] = 0; tmat[1][1] = 1; tmat[1][2] = 0; tmat[1][3] = 0;
		tmat[2][0] = 0; tmat[2][1] = 0; tmat[2][2] = 1; tmat[2][3] = 0;
		tmat[3][0] = p.x; tmat[3][1] = p.y; tmat[3][2] = p.z; tmat[3][3] = 1;
		multiply(tmat);
	}

	inline void transform(Vec3& p)
	{
		float outX = p.x * m[0][0] + p.y * m[1][0] + p.z * m[2][0] + m[3][0];
		float outY = p.x * m[0][1] + p.y * m[1][1] + p.z * m[2][1] + m[3][1];
		float outZ = p.x * m[0][2] + p.y * m[1][2] + p.z * m[2][2] + m[3][2];
		p.x = outX; p.y = outY; p.z = outZ;
	}
};

template <typename T>
struct Colour {
	union {
		struct {
			T a, b, g, r;
		};

		T val;
	};

	inline Colour<T> operator*(float s) const { return { r * s, g * s, b * s }; }

	inline Colour<T>& operator*=(float t) {
		r *= t;
		g *= t;
		b *= t;
		///a *= t;
		return *this;
	}

	inline Colour<T>& operator*(float t) {
		r *= t;
		g *= t;
		b *= t;
		a *= t;
		return *this;
	}

	inline Colour<T> operator/(float s) const { s = 1 / s;  return *this * s; }

	inline Colour<T>& operator/=(float t) {
		return *this *= 1 / t;
	}

	inline void operator+=(Colour<T>& c) {
		r += c.r;
		g += c.g;
		b += c.b;
		a += c.a;
	}


	inline float luminance()
	{
		//return 0.299 * r + 0.587 * g + 0.114 * b;
		return std::max(r, std::max(b, g));
	}

	inline void fromFloatC(Colour<float> fcolour)
	{
		r = static_cast <BYTE>(fcolour.r * 255);
		g = static_cast <BYTE>(fcolour.g * 255);
		b = static_cast <BYTE>(fcolour.b * 255);
		a = static_cast <BYTE>(fcolour.a * 255);
	}

	inline bool is_saturated() {
		if constexpr (std::is_floating_point_v<T>) {
			return (r == 1 && g == 0 && b == 1);
		}
		else {
			return (r == 255 && g == 0 && b == 255);
		}
	}

	inline void limit_rgba() {
		if (r < 0) r = 0;
		if (g < 0) g = 0;
		if (b < 0) b = 0;
		if (a < 0) a = 0;
		if constexpr (std::is_floating_point_v<T>) {
			if (r > 1 || g > 1 || b > 1) {
				r = 1;
				g = 0;
				b = 1;
			}
			//if (g > 1) g = 0;
			//if (b > 1) b = 1;
			if (a > 1) a = 1;
		}
		else {
			if (r > 255 || g > 255 || b > 255) {
				r = 255;
				g = 0;
				b = 255;
			}
			if (a > 255) a = 255;
		}
	}


	void fromJSON(json::JSON& j)
	{
		if (j.at(0).JSONType() == json::JSON::Class::Integral)
			r = static_cast<float>(j.at(0).ToInt());
		else
			r = static_cast<float>(j.at(0).ToFloat());

		if (r == -1) {
			if(typeid(T) == typeid(BYTE))
			{
				*this = { 255, 178, 178, 178 };
			}
			else {
				*this = { 1, 0.7f , 0.7f , 0.7f };	// This is the default defuse colour.
			}
			
			return;
		}

		if (j.at(1).JSONType() == json::JSON::Class::Integral)
			g = static_cast<float>(j.at(1).ToInt());
		else
			g = static_cast<float>(j.at(1).ToFloat());

		if (j.at(2).JSONType() == json::JSON::Class::Integral)
			b = static_cast<float>(j.at(2).ToInt());
		else
			b = static_cast<float>(j.at(2).ToFloat());

		if (j.at(3).JSONType() == json::JSON::Class::Integral)
			a = static_cast<float>(j.at(3).ToInt());
		else
			a = static_cast<float>(j.at(3).ToFloat());
	}
};

// A finished pixel, in the byte order SDL calls BGRX32. Graphics drivers generally take it as it is;
// in the order Colour uses, SDL has to convert the whole picture every frame.
struct ScreenPixel {
	BYTE b, g, r, x;
	inline void fromFloatC(const Colour<float>& c)
	{
		r = static_cast<BYTE>(c.r * 255); g = static_cast<BYTE>(c.g * 255); b = static_cast<BYTE>(c.b * 255); x = 255;
	}
};



// How a surface finish responds to light, on top of its colour and texture. The defaults are plain matte.
// Set per object in world.json: "material": "name" (from the "materials" table) or an inline { ... }.
struct Material
{
	float specular = 0;		// highlight strength, 0 = none
	int shininess = 32;		// highlight size: higher is smaller and sharper
	float reflect = 0;		// 0 = none, 1 = perfect mirror
	float rough = 0;		// how blurred its reflection is: 0 = a mirror, 0.3 = satin, 0.5 = very soft (see rough.h)
	float bump = 0;			// surface relief from the texture's normal map, 0 = flat, negative = inside out
	float glass = 0;		// balls only: 0 = solid, else see-through. How strongly it bends light: 1.33 water, 1.5 glass, 2.4 diamond
	float dispersion = 0;	// how much more it bends blue than red: the difference in `glass`. 0.01 window glass, 0.03 heavy flint, more for show; 0 = no colours
	float edge = 0;			// a prism's edges are ground, and catch the light: how bright they look
	int screen = 0;			// 1 = a starship's screen: what's lit on it blinks (see starship.h); 2 = a window onto space at warp
	float upright = 0;		// 0 = a flat sheet, 1 = covered in upright blades, like grass: they catch a low sun that skims a flat sheet
	bool blend = false;		// smooth the texture where it's far away, so it doesn't sparkle
	float joints = 0;		// if the relief is worked out from the colours: how deep to sink thin pale lines (mortar)
	float emit = 0;			// shines by itself, in its own colours: how brightly, 0 = not at all
	float bloom = 1;		// how much it glows when it's brighter than white (see bloom.h): 0 = not at all, 1 = as everything does. Seen directly; in a mirror it glows as usual
	float cast = 0;			// and how brightly it lights the things in front of it (flat surfaces only)
	float reach = 300;		// how far that light goes
	bool metal = false;		// a metal: what it reflects takes on its colour (gold, copper), as do its highlights
	float backed = 0;		// glass with nothing to be seen behind it: 1 = only its reflection is traced
	float through[3] = { 0,0,0 };	// thin sheets of a model only (a leaf, a flag): how much of the light on the far side comes through, for red, green and blue, against how it looks lit from the front
	float scatter = 0;		// smooth meshes only: light soaks into it, as in marble (see scatter.h). 0 = no, 1 = as far as in the real thing, 5 = five times as far
	float scattering[3] = { 2.19f, 2.62f, 3.0f }, absorbing[3] = { 0.0021f, 0.0041f, 0.0071f };	// how much of the red, green and blue in it is turned aside, and lost, per millimetre: marble, as Jensen and others measured it
	float geodesic = 0;		// a ball made of flat panels on struts (see geodesic.h): how wide the struts are, 0 = a smooth ball

	void fromJSON(json::JSON& j)
	{
		auto num = [&](const char* key, float def) {
			if (!j.hasKey(key)) return def;
			json::JSON& v = j[key];		// ToFloat() returns 0 for a number written without a decimal point
			return v.JSONType() == json::JSON::Class::Integral ? static_cast<float>(v.ToInt()) : static_cast<float>(v.ToFloat());
		};
		specular = num("specular", specular);
		shininess = std::max(1, static_cast<int>(num("shininess", static_cast<float>(shininess))));
		reflect = std::min(std::max(num("reflect", reflect), 0.0f), 1.0f);
		rough = std::min(std::max(num("roughness", rough), 0.0f), 1.0f);
		bump = num("bump", bump);
		joints = num("joints", joints);
		glass = num("glass", glass);
		edge = std::max(num("edge", edge), 0.0f);
		dispersion = std::max(num("dispersion", dispersion), 0.0f);
		blend = num("blend", 0) != 0;
		metal = num("metal", 0) != 0;
		scatter = std::max(num("scatter", scatter), 0.0f);
		auto three = [&](const char* key, float* to) { if (j.hasKey(key) && j[key].length() >= 3) for (int k = 0; k < 3; k++) { json::JSON& v = j[key][k]; to[k] = std::max(v.JSONType() == json::JSON::Class::Integral ? static_cast<float>(v.ToInt()) : static_cast<float>(v.ToFloat()), 0.0f); } };
		three("through", through); three("scattering", scattering); three("absorbing", absorbing);
		geodesic = num("geodesic", geodesic);
		backed = num("backed", backed);
		emit = std::max(num("emit", emit), 0.0f);
		cast = std::max(num("cast", cast), 0.0f);
		bloom = std::max(num("bloom", bloom), 0.0f);
		reach = std::max(num("reach", reach), 1.0f);
		upright = num("upright", upright);
		screen = static_cast<int>(num("screen", static_cast<float>(screen)));
		if (glass != 0) glass = std::max(glass, 1.01f);
	}
};


// Our object structure defined either a plane or sphere. 
// A spot past the cut edge of a face (see `cut` below), moved to just inside it.
inline float keep_in_cut(float u, float v, float cut, float dA_len)
{
	if (cut <= 0) return u;
	const float end = 1 - cut * v;
	return std::min(u, end - std::min(0.5f * end, 1 / dA_len));
}

struct ZRay_Object
{
	// Everything here starts at something. A ball never sets dA_len, say, and code that looks at any object would see whatever was in memory.
	z_size_t idx = 0;
	int pType = 0;
	Vec3 s = { 0,0,0 };
	Vec3 dA = { 0,0,0 };
	float dA_len = 0;
	Vec3 dB = { 0,0,0 };
	float dB_len = 0;
	Vec3 dAu = { 0,0,0 };
	Vec3 dBu = { 0,0,0 };
	// How far along dA and dB a spot is: (p - s).gA runs from 0 to dA_len, (p - s).gB from 0 to dB_len. For a rectangle
	// they're dAu and dBu. If the corners aren't square they lean, so each ignores the other's side.
	Vec3 gA = { 0,0,0 }, gB = { 0,0,0 };
	float gA2 = 1, gB2 = 1;		// their lengths, squared
	float cut = 0;				// how much of the far end of dA is missing at the far end of dB: 0 = nothing (a parallelogram), 1 = all (a triangle), between = a trapezium
	bool mesh = false;			// one face of a mesh (see add_mesh() in engine.cpp)
	bool skew = false;			// its corners aren't square
	int16_t smooth = -1;		// a ball that only marks out a smooth mesh: which one (g_smooth, see mesh.h)
	int16_t tube = -1;			// a ball that only marks out a cylinder or a capsule: which one (g_tubes, see tube.h). Next to `smooth`, as the shadow loops read both for every ball
	Colour<float> colour = { 0,0,0,0 };
	Vec3 n = { 0,0,0 };
	Vec3 nu = { 0,0,0 };
	int32_t SurfaceTexture = -1;
	float SurfaceMultW = 0;
	float SurfaceMultH = 0;
	float SurfaceStartW = 0, SurfaceStartH = 0;	// where in the texture the plane starts, to line it up with the one next to it
	float radius_squared = 0;
	bool casts_shadows = true;
	bool indoors = false;		// inside the hill
	z_size_t linked_light = 0;
	int32_t sign = -1;			// the neon sign on it, if any
	bool movable = false;		// can be pushed about (see physics.h)
	bool shades = true;			// blocks light from other things (flippers don't: see flap())
	bool moving = false;		// and is on the move: its shadows are traced live, not kept
	int16_t block = -1;			// and if it's part of a block, which one (g_mov_blocks)
	bool trim = false;			// a wall standing on the floor: a glowing strip along its foot (see g_trim), indoors
	int16_t fin = -1;			// a ball that only marks out a fin: the fin inside it (g_fins, see fin.h)
	int16_t optic = -1;			// a ball that only marks out a prism or a lens: which one (g_optics, see optic.h)
	int32_t tank = -1;			// the water tank it's part of, if any (see g_tanks)
	int8_t tank_part = 0;		// and which part: TANK_OUTSIDE etc.
	int8_t room = -1;			// the walled room it's in (see g_rooms), -1 = none
	Material material;

	inline void pre_compute() {
		dA_len = dA.length();
		dAu = dA.unitary();
		dB_len = dB.length();
		dBu = dB.unitary();
		n = dA.cross_product(dB);
		nu = n.unitary();
		gA = dAu; gB = dBu; gA2 = gB2 = 1;
		const float c = dAu.dot(dBu);
		skew = std::fabs(c) > 1e-4f;
		if (skew && std::fabs(c) < 1) {
			const float k = 1 / (1 - c * c);
			gA = (dAu - dBu * c) * k; gB = (dBu - dAu * c) * k; gA2 = gB2 = k;
		}
	}
	inline Vec3 square_to_dA() const { return skew ? nu.cross_product(dAu) : dBu; }		// in its plane, on dB's side
	inline float in_cut(float u, float v) const { return keep_in_cut(u, v, cut, dA_len); }

	inline float InterPlane(Vec3 &o, Vec3 &r, Vec3 &out_intersect, UV &uv)
	{
		float D = r.dot(n);

		if (D < 0) return 0;
		Vec3 sr = s-o;
		Vec3 tcross = sr.cross_product(r);  // scalar triple product
		float D2 = dB.dot(tcross);			
		if ((D2 < 0) || (D2 > D)) return 0;
		float D3 = -dA.dot(tcross);

		if (D3 >= 0 && D3 <= D) {
			uv.u = D2 / D;
			uv.v = D3 / D;
			float L = sr.dot(n) / D;
			out_intersect.x = o.x + r.x * L;
			out_intersect.y = o.y + r.y * L;
			out_intersect.z = o.z + r.z * L;
			return L;
		}

		//out_intersect = { 0,0,0 };
		return 0;
	}

	inline float InterTriangle(Vec3& o, Vec3& r, Vec3& out_intersect, UV& uv)
	{
		// Compute two edges sharing vertex v0
		Vec3 edge1 = dA ;
		Vec3 edge2 = dB ;

		// Begin calculating determinant - also used to calculate u parameter.
		Vec3 h = r.cross_product(edge2);
		float a = edge1.dot(h);

		//If a is close to 0, ray is parallel to the triangle.
		if (a == 0.0f)
			return  0.0f;;


		float f = 1.0f / a;
		Vec3 sr = s - o;
		float u = f * s.dot(h);
		if (u < 0.0f || u > 1.0f) return 0.0f;


		Vec3 q = s.cross_product(edge1);
		float v = f * r.dot(q);
		if (v < 0.0f || u + v > 1.0) return 0.0f;


		//At this stage, we can compute t to find out where the intersection point is on the line.
		float t = f * edge2.dot(q);
		if (t > 0.0f) {	// ray intersection
			out_intersect.x = o.x + r.x * t;
			out_intersect.y = o.y + r.y * t;
			out_intersect.z = o.z + r.z * t;
			return t;
		}
		
		return 0;
	}

	inline float InterSphere(const Vec3& origin, const Vec3& dir, const float& an_Y, Vec3& out_intersect, UV& uv)
	{
		static bool first_hit = false;
		Vec3 intercept;

		Vec3 L = s - origin;

		Vec3 ndir = dir.unitary();

		// Assuming 'dir' is normalized, a can be 1.
		float a = ndir.dot(ndir);
		float b = 2.0 * ndir.dot(L);
		float c = L.dot(L) - radius_squared;

		float discriminant = b * b - 4 * a * c;

		if (discriminant < 0) // No real roots: the ray misses the sphere.
			return 0;

		float sqrtDiscriminant = std::sqrt(discriminant);

		// Two possible solutions for t.
		float t0 = (b - sqrtDiscriminant) / (2 * a);
		float t1 = (b + sqrtDiscriminant) / (2 * a);

		// Ensure t0 is the smaller value.
		if (t0 > t1)
			std::swap(t0, t1);

		if (t0 < 0) {
			if (t1 < 0) // Both intersections are behind the ray.
				return 0;
			t0 = t1;
		}

		// Compute the intersection point: origin + t * direction.
		intercept = origin + ndir * t0;

		out_intersect = intercept;

		intercept = (intercept - s).unitary();

		//intercept = unit_vector(intercept);
		float qx = intercept.x, qy = intercept.y, qz = intercept.z;
		worldToLocal(intercept.x, intercept.y, intercept.z, 0.5*an_Y * 0.0174533, qx, qy, qz);



		uv.u = (std::atan2(qz, qx) + Pi) / (2.0f * Pi);
		uv.v = std::acos(qy) / Pi;

		return t0;

	}

};

struct Camera
{
	ZRay_Object screen;// a plane representing the screen surface.
	Vec3 fp;	// focal point behind the screen where you are sitting.
};


struct Light
{
	int Type;
	bool Enabled;
	Vec3 s;
	Colour<float> colour;
	Vec3 direction;
	float Cone;	// This is the cosine angle that light will spread away
	// from Dx, value 0-1
	float FuzFactor;// As percentage 0-1
	float size = 5;	// Radius of the lamp. Bigger means softer shadows.

	bool stays_in = false;	// a lamp inside the hill whose light can't get out through the tunnel mouth
	int8_t room = -1;		// the walled room it's in (see g_rooms), -1 = none
	bool keep = false; int8_t kept_in = -1;	// world.json "stays in room": none of its light gets out of that room (a spotlight aimed away from the door), so nothing outside looks for it

	// The light of a glowing panel or sign: a lamp just in front of it that shines one way and fades out. 0 = an ordinary lamp.
	float reach = 0;
	Vec3 faces = { 0, 0, 0 };	// the way a panel's light goes; 0 = all round (a lamp with a reach)
	bool panel = false;		// it's a glowing panel's or sign's light, so F2 switches it
	bool warp = false;		// light from space at warp, through a starship's window: it flickers with the view (see starship.h)
	Colour<float> base = { 0,0,0,0 };	// and its colour when steady

	long LastPolyHit;	// This is for an optimization that was not used, it is being recorded.

	Light()
	{

	}

};

struct Vertex
{
	Vec3 l = { 0, 0, 0 };
	Vec3 w = { 0,0,0 };
};



struct Poly
{
	Vec3 n = { 0,0,0 };
	float D = 0.0f;
	z_size_t SurfaceTexture = 0;

	Vertex* vertex[3] = {};
	UV uv[3] = {};

	int visable = 0;

	inline void compute_normal()
	{
		float dAx = (vertex[1]->w.x - vertex[0]->w.x);
		float dAy = (vertex[1]->w.y - vertex[0]->w.y);
		float dAz = (vertex[1]->w.z - vertex[0]->w.z);

		float dBx = (vertex[2]->w.x - vertex[0]->w.x);
		float dBy = (vertex[2]->w.y - vertex[0]->w.y);
		float dBz = (vertex[2]->w.z - vertex[0]->w.z);

		n.x = (dAy * dBz - dAz * dBy);
		n.y = (dAz * dBx - dAx * dBz);
		n.z = (dAx * dBy - dAy * dBx);

		D = n.cos_angle(vertex[0]->w);
		//n = g_objects_shadowers[b].dA.cross_product(g_objects_shadowers[b].dB);
	}

};


// A surface normal packed into 4 bytes (-127..127 = -1..1): x along u, y along v, z out of the surface.
// A third of the size of a Vec3, so three times as many fit in the CPU cache.
struct PackedNormal { int8_t x = 0, y = 0, z = 127, pad = 0; };

struct NormalMip { int W, H; std::vector<PackedNormal> n; };

// log2 to within 0.01, for picking the size of a texture.
inline float rough_log2(float x)
{
	const uint32_t b = std::bit_cast<uint32_t>(x);
	const float m = std::bit_cast<float>((b & 0x7FFFFF) | 0x3F800000);		// 1..2
	return static_cast<float>(static_cast<int>(b >> 23) - 127) + (m * (2 - m * (1.0f / 3)) - 5.0f / 3);
}

struct Texture
{
	std::string filename;
	PackedNormal* pixels_normal = NULL;		// only while loading: build_normal_mips() moves it into normal_mips
	std::vector<NormalMip> normal_mips;		// [0] is full size, each one after it is half as big

	struct ColourMip { int W, H; std::vector<Colour<BYTE>> c; };
	std::vector<ColourMip> colour_mips;		// the colours: [0] is the picture itself, at full size. The smaller ones are only made
											// for the textures that need them: on walls, or for materials that ask ("blend").
	Colour<BYTE>* pixels() { return colour_mips.empty() ? nullptr : colour_mips[0].c.data(); }
	const Colour<BYTE>* pixels() const { return colour_mips.empty() ? nullptr : colour_mips[0].c.data(); }

	unsigned char bmBitsPixel = 0;
	unsigned char bmBytesPixel = 0;
	uint16_t bmHeight = 0;
	long bmType = 0;
	uint16_t bmWidth = 0;
	uint16_t bmWidthBytes = 0;
	Colour<BYTE> mat_diffuse = { 0,0,0 };
	bool hasAlpha = 0;
	bool blinks = false;		// a starship screen: its alpha says which parts blink (see starship.h), so the small copies keep it

	inline Colour<BYTE> get_pixel(z_screen_t x, z_screen_t y)
	{
		x %= bmWidth;
		y %= bmHeight;
		return colour_mips[0].c[x + y * bmWidth];
	}

	// One texel at u, v, from the copy whose texels are nearest to a pixel in size without being bigger. Far away that's a
	// small copy that fits in the CPU cache, where the full-size picture means a wait for main memory nearly every time.
	inline Colour<BYTE> get_sized(float u, float v, float texels) const { return *find_sized(u - std::floor(u), v - std::floor(v), texels); }
	inline const Colour<BYTE>* find_sized(float u, float v, float texels) const	// u and v 0..1
	{
		int l = texels >= 2 ? static_cast<int>(std::bit_cast<uint32_t>(texels) >> 23) - 127 : 0;	// the float's exponent = log2, rounded down
		l = std::min(l, static_cast<int>(colour_mips.size()) - 1);
		const ColourMip& M = colour_mips[l];
		return &M.c[static_cast<size_t>(std::min(static_cast<int>(v * M.H), M.H - 1)) * M.W + std::min(static_cast<int>(u * M.W), M.W - 1)];
	}

	// Colour at u, v, 0..255, averaged over about `texels` texels.
	inline Colour<float> get_blended(float u, float v, float texels) const
	{
		const int last = static_cast<int>(colour_mips.size()) - 1;
		const float level = std::min(texels > 1 ? std::log2(texels) : 0.0f, static_cast<float>(last));
		const int l = std::min(static_cast<int>(level), last); const float f = level - l;
		u -= std::floor(u); v -= std::floor(v);
		auto read = [&](int k) { const ColourMip& M = colour_mips[k]; return M.c[static_cast<size_t>(std::min(static_cast<int>(v * M.H), M.H - 1)) * M.W + std::min(static_cast<int>(u * M.W), M.W - 1)]; };
		const Colour<BYTE> a = read(l), b = f > 0 ? read(l + 1) : a;
		return { 0, a.b + (b.b - a.b) * f, a.g + (b.g - a.g) * f, a.r + (b.r - a.r) * f };
	}

	// Lean of the surface at u, v (in repeats of the texture). `texels` is how many texels of the full-size map
	// one screen pixel covers; it picks the copy to read, and blends between two so no edge shows.
	inline Vec3 get_normal(float u, float v, float texels) const { return find_normal(u - std::floor(u), v - std::floor(v), texels); }
	inline Vec3 find_normal(float u, float v, float texels) const	// u and v 0..1
	{
		float level = texels > 1 ? rough_log2(texels) : 0.0f;
		const int last = static_cast<int>(normal_mips.size()) - 1;
		int l = std::min(static_cast<int>(level), last);
		auto read = [&](int k) {
			const NormalMip& M = normal_mips[k];
			const PackedNormal& n = M.n[static_cast<size_t>(std::min(static_cast<int>(v * M.H), M.H - 1)) * M.W + std::min(static_cast<int>(u * M.W), M.W - 1)];
			return Vec3{ n.x / 127.0f, n.y / 127.0f, n.z / 127.0f };
		};
		Vec3 a = read(l);
		float f = level - l;
		if (f <= 0 || l == last) return a;
		return a * (1 - f) + read(l + 1) * f;
	}
};


struct Sprite
{
	Vec3 position = { 0,0,0 };
	Vec3 l = { 0,0,0 };
	Vec3 v = { 0,0,0 };
	bool p = false;
	bool visable = false;
	int liveTime = 0;
	bool distance_infinity = false;
	bool zbuffer = false;
	bool scale = false;
	float oscale = 1;
	int animation_start = 0;
	int animation_len = 0;
	float alpha = 0.0f;
	z_size_t boTexture = 0;
};



struct ZSpace_Object
{
	z_size_t vertcount = 0;
	z_size_t polycount = 0;
	float scale = 0;
	Vec3 position = { 0,0,0 };	// Object 3d world position.
	Vec3 wposition = { 0,0,0 }; // temp position?
	Vec3 angle = { 0,0,0 };	// Object orientation around position.
	Vec3 van = { 0,0,0 };
	Vec3 va = { 0,0,0 }; // Angular velocity in degrees per frame..
	float thrust = 0.0f;
	float turnpitch = 0.0f;
	Vec3 v = { 0,0,0 }; // ??
	float mass = 1;
	float bounds = 1;
	bool shoot = false;
	Poly* polygon = nullptr;
	Vertex* vertex = nullptr;

	bool hidden = false;
};




struct ZSpace_World
{
	std::vector<std::unique_ptr<ZSpace_Object>> obj;
};





struct Clip
{
	Vec3 position = { 0,0,0 };
	float x1 = 0.0f, y1 = 0.0f, z1 = 0.0f;
	float u = 0.0f, v = 0.0f;
	float u1 = 0.0f, v1 = 0.0f;
};

struct Clipped_Poly
{
	unsigned int vertcount = 0;
	Clip vertex[8] = {};
};

