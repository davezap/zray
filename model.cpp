// Reading model files: see model.h.
#define NOMINMAX
#define _CRT_SECURE_NO_WARNINGS
#include "model.h"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <string_view>
#ifdef _WIN32
#include <windows.h>
#include <objbase.h>
#include <wincodec.h>
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "windowscodecs.lib")
#endif

namespace {

namespace fs = std::filesystem;
struct Bad { std::string why; };		// thrown when a file can't be used; load_model() catches it
using Bytes = std::vector<uint8_t>;

const uintmax_t BIGGEST_FILE = 1ull << 30;		// 1 GB
const int BIGGEST_PICTURE = 16384;				// across or down
const int KEEP_PICTURE = 2048;					// bigger pictures are halved until they fit in this: they'd only slow things down

fs::path to_path(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }

Bytes read_file(const fs::path& p)
{
	std::error_code ec;
	if (!fs::is_regular_file(p, ec)) throw Bad{ "there's no such file" };
	const uintmax_t size = fs::file_size(p, ec);
	if (ec) throw Bad{ "the file can't be read" };
	if (size > BIGGEST_FILE) throw Bad{ "the file is over 1 GB" };
	Bytes b(static_cast<size_t>(size));
	std::ifstream f(p, std::ios::binary);
	if (!f || (size && !f.read(reinterpret_cast<char*>(b.data()), static_cast<std::streamsize>(size)))) throw Bad{ "the file can't be read" };
	return b;
}

// A file that a model names: a picture, say. It has to be in the model's own folder, or a folder in that.
fs::path beside(const fs::path& model, const std::string& name)
{
	std::string n = name; std::replace(n.begin(), n.end(), '\\', '/');
	const fs::path p = to_path(n);
	if (p.is_absolute() || p.has_root_name() || p.has_root_directory()) {		// somebody else's C:\...: try just its name
		return model.parent_path() / p.filename();
	}
	for (const auto& part : p) if (part == "..") return model.parent_path() / p.filename();
	return model.parent_path() / p;
}

[[noreturn]] void too_many(size_t most) { throw Bad{ "it has over " + std::to_string(most) + " triangles, the limit. Blender's Decimate can cut it down, or \"most\" in world.json raises the limit" }; }

// ---- Pictures ----

void note(Model& M, const std::string& what) { if (std::find(M.left_out.begin(), M.left_out.end(), what) == M.left_out.end()) M.left_out.push_back(what); }

// Halve it until it fits, and see if it has holes.
void tidy(ModelPicture& P)
{
	while (P.w > KEEP_PICTURE || P.h > KEEP_PICTURE) {
		const int w = std::max(P.w / 2, 1), h = std::max(P.h / 2, 1), sx = P.w > 1, sy = P.h > 1;
		std::vector<Colour<BYTE>> half(static_cast<size_t>(w) * h);
		for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
			const Colour<BYTE>* p = &P.px[static_cast<size_t>(y * (1 + sy)) * P.w + x * (1 + sx)], * q = p + (sy ? P.w : 0);
			auto avg = [](int a, int b, int c, int d) { return static_cast<BYTE>((a + b + c + d + 2) / 4); };
			Colour<BYTE>& c = half[static_cast<size_t>(y) * w + x];
			c.r = avg(p[0].r, p[sx].r, q[0].r, q[sx].r); c.g = avg(p[0].g, p[sx].g, q[0].g, q[sx].g); c.b = avg(p[0].b, p[sx].b, q[0].b, q[sx].b); c.a = avg(p[0].a, p[sx].a, q[0].a, q[sx].a);
		}
		P.w = w; P.h = h; P.px.swap(half);
	}
	for (const auto& c : P.px) if (c.a < 128) { P.holes = true; break; }
}

bool size_ok(int64_t w, int64_t h) { return w > 0 && h > 0 && w <= BIGGEST_PICTURE && h <= BIGGEST_PICTURE; }

bool from_surface(SDL_Surface* s, ModelPicture& P)
{
	if (!s) return false;
	SDL_Surface* c = size_ok(s->w, s->h) ? SDL_ConvertSurface(s, SDL_PIXELFORMAT_RGBA32) : nullptr;
	SDL_DestroySurface(s);
	if (!c) return false;
	P.w = c->w; P.h = c->h; P.px.resize(static_cast<size_t>(P.w) * P.h);
	for (int y = 0; y < P.h; y++) {
		const uint8_t* q = static_cast<const uint8_t*>(c->pixels) + static_cast<size_t>(y) * c->pitch;
		for (int x = 0; x < P.w; x++, q += 4) { Colour<BYTE>& t = P.px[static_cast<size_t>(y) * P.w + x]; t.r = q[0]; t.g = q[1]; t.b = q[2]; t.a = q[3]; }
	}
	SDL_DestroySurface(c);
	return true;
}

// JPEG: Windows has a reader built in. Elsewhere there's none yet, so those models are plain coloured.
bool read_jpeg(const uint8_t* d, size_t n, ModelPicture& P)
{
#ifdef _WIN32
	if (n > 0x7fffffff) return false;
	const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
	IWICImagingFactory* make = nullptr; IWICStream* in = nullptr; IWICBitmapDecoder* dec = nullptr; IWICBitmapFrameDecode* frame = nullptr; IWICFormatConverter* conv = nullptr;
	UINT w = 0, h = 0;
	bool ok = SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&make))) && SUCCEEDED(make->CreateStream(&in))
		&& SUCCEEDED(in->InitializeFromMemory(const_cast<BYTE*>(d), static_cast<DWORD>(n))) && SUCCEEDED(make->CreateDecoderFromStream(in, nullptr, WICDecodeMetadataCacheOnDemand, &dec))
		&& SUCCEEDED(dec->GetFrame(0, &frame)) && SUCCEEDED(frame->GetSize(&w, &h)) && size_ok(w, h) && SUCCEEDED(make->CreateFormatConverter(&conv))
		&& SUCCEEDED(conv->Initialize(frame, GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom));
	if (ok) {
		Bytes row(static_cast<size_t>(w) * h * 4);
		ok = SUCCEEDED(conv->CopyPixels(nullptr, w * 4, static_cast<UINT>(row.size()), row.data()));
		if (ok) {
			P.w = static_cast<int>(w); P.h = static_cast<int>(h); P.px.resize(static_cast<size_t>(w) * h);
			for (size_t k = 0; k < P.px.size(); k++) { P.px[k].r = row[k * 4]; P.px[k].g = row[k * 4 + 1]; P.px[k].b = row[k * 4 + 2]; P.px[k].a = 255; }
		}
	}
	auto let_go = [](IUnknown* u) { if (u) u->Release(); };
	let_go(conv); let_go(frame); let_go(dec); let_go(in); let_go(make);
	if (SUCCEEDED(com)) CoUninitialize();
	return ok;
#else
	(void)d; (void)n; (void)P;
	return false;
#endif
}

// PNG, JPEG or BMP, told apart by how they start. False: it's none of those, or broken.
bool read_picture(const uint8_t* d, size_t n, ModelPicture& P)
{
	bool ok = false;
	try {
		if (n > 24 && !std::memcmp(d, "\x89PNG\r\n\x1a\n", 8)) {
			auto num = [&](int at) { return int64_t(d[at]) << 24 | d[at + 1] << 16 | d[at + 2] << 8 | d[at + 3]; };
			if (size_ok(num(16), num(20))) ok = from_surface(SDL_LoadPNG_IO(SDL_IOFromConstMem(d, n), true), P);		// its size is checked first: a small file can unpack to many GB
		}
		else if (n > 3 && d[0] == 0xFF && d[1] == 0xD8) ok = read_jpeg(d, n, P);
		else if (n > 26 && d[0] == 'B' && d[1] == 'M') {
			int32_t w, h; std::memcpy(&w, d + 18, 4); std::memcpy(&h, d + 22, 4);
			if (h != INT32_MIN && size_ok(w, std::abs(h))) ok = from_surface(SDL_LoadBMP_IO(SDL_IOFromConstMem(d, n), true), P);
		}
	}
	catch (const std::bad_alloc&) { ok = false; }
	if (ok) tidy(P); else P = ModelPicture();
	return ok;
}

// ---- JSON ----
// json.hpp is happy with world.json, but it trusts what it reads: a file cut short can send it past the end. This one doesn't.
struct J
{
	enum Kind { Null, Bool, Num, Str, Arr, Obj } kind = Null;
	double n = 0; std::string s; std::vector<J> a; std::vector<std::pair<std::string, J>> o;

	const J& operator[](std::string_view key) const { for (const auto& q : o) if (q.first == key) return q.second; return none(); }
	const J& operator[](size_t k) const { return k < a.size() ? a[k] : none(); }
	explicit operator bool() const { return kind != Null; }
	double num(double def) const { return kind == Num ? n : def; }
	float f(double def) const { const double v = num(def); return std::isfinite(v) ? static_cast<float>(v) : static_cast<float>(def); }
	int64_t whole(int64_t def) const { return kind == Num && n >= 0 && n < 9e15 ? static_cast<int64_t>(n) : def; }		// a count or a place: never negative
	static const J& none() { static const J z; return z; }
};

struct JsonReader
{
	const char* p, * end;
	[[noreturn]] static void bad() { throw Bad{ "the file is damaged (its description of the model can't be read)" }; }
	void space() { while (p < end && (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t')) p++; }
	char next() { space(); if (p >= end) bad(); return *p; }
	std::string string()
	{
		std::string s; p++;
		for (;;) {
			if (p >= end) bad();
			const char c = *p++;
			if (c == '"') return s;
			if (c != '\\') { s += c; continue; }
			if (p >= end) bad();
			const char e = *p++;
			if (e == 'u') {
				unsigned v = 0;
				if (end - p < 4 || std::from_chars(p, p + 4, v, 16).ptr != p + 4) bad();
				p += 4;
				if (v < 0x80) s += static_cast<char>(v);
				else if (v < 0x800) { s += static_cast<char>(0xC0 | v >> 6); s += static_cast<char>(0x80 | (v & 63)); }
				else { s += static_cast<char>(0xE0 | v >> 12); s += static_cast<char>(0x80 | (v >> 6 & 63)); s += static_cast<char>(0x80 | (v & 63)); }
			}
			else s += e == 'n' ? '\n' : e == 't' ? '\t' : e == 'r' ? '\r' : e == 'b' ? '\b' : e == 'f' ? '\f' : e;
		}
	}
	J value(int deep = 0)
	{
		if (deep > 64) bad();
		J v; const char c = next();
		if (c == '{') {
			v.kind = J::Obj; p++;
			if (next() == '}') { p++; return v; }
			for (;;) {
				if (next() != '"') bad();
				std::string key = string();
				if (next() != ':') bad();
				p++;
				v.o.emplace_back(std::move(key), value(deep + 1));
				const char q = next(); p++;
				if (q == '}') return v;
				if (q != ',') bad();
			}
		}
		if (c == '[') {
			v.kind = J::Arr; p++;
			if (next() == ']') { p++; return v; }
			for (;;) {
				v.a.push_back(value(deep + 1));
				const char q = next(); p++;
				if (q == ']') return v;
				if (q != ',') bad();
			}
		}
		if (c == '"') { v.kind = J::Str; v.s = string(); return v; }
		auto word = [&](const char* w) { const size_t n = std::strlen(w); if (static_cast<size_t>(end - p) < n || std::memcmp(p, w, n)) return false; p += n; return true; };
		if (word("true")) { v.kind = J::Bool; v.n = 1; return v; }
		if (word("false")) { v.kind = J::Bool; return v; }
		if (word("null")) return v;
		const auto got = std::from_chars(p, end, v.n);
		if (got.ec == std::errc::invalid_argument || got.ptr == p) bad();
		p = got.ptr; v.kind = J::Num;
		return v;
	}
};

// ---- glTF: .glb and .gltf ----

struct Place		// where a part of the model goes: a 3 x 3 matrix, by columns, and a shift
{
	double m[9] = { 1,0,0, 0,1,0, 0,0,1 }, t[3] = { 0,0,0 };
	Vec3 dir(const Vec3& v) const { return { static_cast<float>(m[0] * v.x + m[3] * v.y + m[6] * v.z), static_cast<float>(m[1] * v.x + m[4] * v.y + m[7] * v.z), static_cast<float>(m[2] * v.x + m[5] * v.y + m[8] * v.z) }; }
	Vec3 point(const Vec3& v) const { const Vec3 d = dir(v); return { d.x + static_cast<float>(t[0]), d.y + static_cast<float>(t[1]), d.z + static_cast<float>(t[2]) }; }
	double det() const { return m[0] * (m[4] * m[8] - m[7] * m[5]) - m[3] * (m[1] * m[8] - m[7] * m[2]) + m[6] * (m[1] * m[5] - m[4] * m[2]); }
	Vec3 normal(const Vec3& v) const		// by the matrix of cofactors, so a squashed part's still points straight out
	{
		const double c[9] = { m[4] * m[8] - m[5] * m[7], m[5] * m[6] - m[3] * m[8], m[3] * m[7] - m[4] * m[6], m[2] * m[7] - m[1] * m[8], m[0] * m[8] - m[2] * m[6], m[1] * m[6] - m[0] * m[7], m[1] * m[5] - m[2] * m[4], m[2] * m[3] - m[0] * m[5], m[0] * m[4] - m[1] * m[3] };
		const double s = det() < 0 ? -1 : 1, x = s * (c[0] * v.x + c[1] * v.y + c[2] * v.z), y = s * (c[3] * v.x + c[4] * v.y + c[5] * v.z), z = s * (c[6] * v.x + c[7] * v.y + c[8] * v.z), len = std::sqrt(x * x + y * y + z * z);
		if (!(len > 1e-30)) return { 0,0,0 };
		return { static_cast<float>(x / len), static_cast<float>(y / len), static_cast<float>(z / len) };
	}
	Place then(const Place& in) const		// `in` is within this
	{
		Place r;
		for (int c = 0; c < 3; c++) for (int k = 0; k < 3; k++) r.m[c * 3 + k] = m[k] * in.m[c * 3] + m[3 + k] * in.m[c * 3 + 1] + m[6 + k] * in.m[c * 3 + 2];
		for (int k = 0; k < 3; k++) r.t[k] = m[k] * in.t[0] + m[3 + k] * in.t[1] + m[6 + k] * in.t[2] + t[k];
		return r;
	}
};

struct Gltf
{
	const fs::path& file; const size_t most; Model& M;
	J top; std::vector<Bytes> buffers;

	static Bytes unpack64(std::string_view s)
	{
		Bytes b; b.reserve(s.size() * 3 / 4); uint32_t v = 0; int bits = 0;
		for (char c : s) {
			const int q = c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26 : c >= '0' && c <= '9' ? c - '0' + 52 : c == '+' ? 62 : c == '/' ? 63 : -1;
			if (q < 0) continue;
			v = v << 6 | q; bits += 6;
			if (bits >= 8) { bits -= 8; b.push_back(static_cast<uint8_t>(v >> bits)); }
		}
		return b;
	}
	Bytes from_uri(const std::string& uri)		// a file beside this one, or the data itself
	{
		if (uri.rfind("data:", 0) == 0) { const size_t c = uri.find(','); return c == std::string::npos ? Bytes() : unpack64(std::string_view(uri).substr(c + 1)); }
		std::string name;
		for (size_t k = 0; k < uri.size(); k++) {		// "my%20wood.png"
			unsigned v;
			if (uri[k] == '%' && k + 2 < uri.size() && std::from_chars(&uri[k + 1], &uri[k + 1] + 2, v, 16).ptr == &uri[k + 1] + 2) { name += static_cast<char>(v); k += 2; }
			else name += uri[k];
		}
		return read_file(beside(file, name));
	}
	std::pair<const uint8_t*, size_t> view(const J& at)		// a stretch of one of the buffers
	{
		const J& V = top["bufferViews"][static_cast<size_t>(at.whole(1ll << 40))];
		const size_t b = static_cast<size_t>(V["buffer"].whole(1ll << 40)), from = static_cast<size_t>(V["byteOffset"].whole(0)), n = static_cast<size_t>(V["byteLength"].whole(0));
		if (b >= buffers.size() || from > buffers[b].size() || n > buffers[b].size() - from) throw Bad{ "the file is damaged, or cut short" };
		return { buffers[b].data() + from, n };
	}

	// A list of numbers, `wide` to an entry, as floats.
	std::vector<float> numbers(const J& at, int wide, size_t* count = nullptr)
	{
		const J& A = top["accessors"][static_cast<size_t>(at.whole(1ll << 40))];
		if (!A || A["sparse"]) throw Bad{ "the file is damaged, or stores its shape in a way zRay can't read" };
		const std::string& type = A["type"].s; const int has = type == "SCALAR" ? 1 : type == "VEC2" ? 2 : type == "VEC3" ? 3 : type == "VEC4" ? 4 : 0;
		const int kind = static_cast<int>(A["componentType"].whole(0)), size = kind == 5120 || kind == 5121 ? 1 : kind == 5122 || kind == 5123 ? 2 : kind == 5125 || kind == 5126 ? 4 : 0;
		if (has < wide || !size) throw Bad{ "the file is damaged (a list of the wrong kind)" };
		const size_t n = static_cast<size_t>(A["count"].whole(0)), skip = static_cast<size_t>(A["byteOffset"].whole(0));
		const auto [p, len] = view(A["bufferView"]);
		const size_t each = static_cast<size_t>(size) * has, step = static_cast<size_t>(top["bufferViews"][static_cast<size_t>(A["bufferView"].whole(0))]["byteStride"].whole(static_cast<int64_t>(each)));
		if (n && (step < each || step > 4096 || skip > len || len - skip < each || (n - 1) > (len - skip - each) / step)) throw Bad{ "the file is damaged, or cut short" };
		const bool share = A["normalized"].n != 0;
		std::vector<float> v(n * wide);
		for (size_t k = 0; k < n; k++) for (int c = 0; c < wide; c++) {
			const uint8_t* q = p + skip + k * step + static_cast<size_t>(c) * size; float& to = v[k * wide + c];
			auto as = [&](auto x, float full) { std::memcpy(&x, q, sizeof x); to = static_cast<float>(x) / (share ? full : 1); };
			switch (kind) { case 5120: as(int8_t(), 127); break; case 5121: as(uint8_t(), 255); break; case 5122: as(int16_t(), 32767); break; case 5123: as(uint16_t(), 65535); break; case 5125: as(uint32_t(), 1); break; default: as(float(), 1); }
		}
		if (count) *count = n;
		return v;
	}
	// The same for whole numbers, which a float can't always hold.
	std::vector<uint32_t> places(const J& at)
	{
		const J& A = top["accessors"][static_cast<size_t>(at.whole(1ll << 40))];
		const int kind = static_cast<int>(A["componentType"].whole(0)), size = kind == 5121 ? 1 : kind == 5123 ? 2 : kind == 5125 ? 4 : 0;
		const size_t n = static_cast<size_t>(A["count"].whole(0)), skip = static_cast<size_t>(A["byteOffset"].whole(0));
		if (!size || A["sparse"]) throw Bad{ "the file is damaged (a list of the wrong kind)" };
		const auto [p, len] = view(A["bufferView"]);
		if (skip > len || n > (len - skip) / size) throw Bad{ "the file is damaged, or cut short" };
		std::vector<uint32_t> v(n);
		for (size_t k = 0; k < n; k++) std::memcpy(&v[k], p + skip + k * size, size);
		return v;
	}

	int picture(const J& texture)		// -1 = none
	{
		if (!texture) return -1;
		if (texture["texCoord"].whole(0) != 0) note(M, "a picture laid on by a second set of coordinates");
		const J& T = top["textures"][static_cast<size_t>(texture["index"].whole(1ll << 40))];
		if (!T["source"]) { note(M, "pictures in a format zRay can't read (it reads PNG and JPEG)"); return -1; }
		const size_t k = static_cast<size_t>(T["source"].whole(1ll << 40));
		return k < M.pictures.size() ? static_cast<int>(k) : -1;
	}

	void finishes()
	{
		const auto& images = top["images"].a;
		M.pictures.resize(images.size());
		for (const J& m : top["materials"].a) {
			ModelFinish F; const J& P = m["pbrMetallicRoughness"], & C = P["baseColorFactor"];
			F.name = m["name"].s;
			// Its colours are amounts of light; zRay's, like a picture's, are as they look on screen.
			auto look = [](float x) { x = std::min(std::max(x, 0.0f), 1.0f); return x <= 0.0031308f ? 12.92f * x : 1.055f * std::pow(x, 1 / 2.4f) - 0.055f; };
			F.r = look(C[0].f(1)); F.g = look(C[1].f(1)); F.b = look(C[2].f(1));
			F.picture = picture(P["baseColorTexture"]);
			F.metal = P["metallicFactor"].f(1) > 0.5f && !P["metallicRoughnessTexture"];		// the factor's 1 when a picture says which parts are metal
			F.rough = P["roughnessFactor"].f(1);
			if (P["metallicRoughnessTexture"]) { F.rough = std::min(F.rough, 0.6f); note(M, "the picture that says which parts are shiny"); }
			const J& E = m["emissiveFactor"]; const float e[3] = { E[0].f(0), E[1].f(0), E[2].f(0) }, top_e = std::max(e[0], std::max(e[1], e[2]));
			if (m["emissiveTexture"]) note(M, "the picture that says which parts glow");
			else if (top_e > 0) { F.emit = std::min(top_e * m["extensions"]["KHR_materials_emissive_strength"]["emissiveStrength"].f(1), 1.0f); F.r = look(e[0] / top_e); F.g = look(e[1] / top_e); F.b = look(e[2] / top_e); F.picture = -1; }
			const std::string& alpha = m["alphaMode"].s;
			F.holes = alpha == "MASK" || alpha == "BLEND";
			if ((alpha == "BLEND" && C[3].f(1) < 0.9f) || m["extensions"]["KHR_materials_transmission"]) note(M, "see-through glass (it's drawn solid)");
			if (m["normalTexture"]) note(M, "bump pictures");
			M.finishes.push_back(F);
		}
		M.finishes.push_back(ModelFinish());		// for the parts that don't say
		std::vector<bool> used(images.size());
		for (const ModelFinish& F : M.finishes) if (F.picture >= 0) used[F.picture] = true;
		for (size_t k = 0; k < images.size(); k++) {
			if (!used[k]) continue;
			const J& I = images[k]; bool ok = false;
			try {
				if (I["bufferView"]) { const auto [p, n] = view(I["bufferView"]); ok = read_picture(p, n, M.pictures[k]); }
				else { const Bytes b = from_uri(I["uri"].s); ok = read_picture(b.data(), b.size(), M.pictures[k]); }
			}
			catch (const Bad&) {}
			if (!ok) note(M, "a picture that's missing or can't be read" + (I["uri"] && I["uri"].s.size() < 200 ? " (" + I["uri"].s + ")" : I["name"] ? " (" + I["name"].s + ")" : std::string()));
		}
	}

	void add_mesh(const J& mesh, const Place& at)
	{
		for (const J& part : mesh["primitives"].a) {
			const int mode = static_cast<int>(part["mode"].whole(4));
			if (mode < 4 || mode > 6) { note(M, "loose lines or points"); continue; }
			const J& has = part["attributes"];
			size_t n = 0, n2 = 0;
			// How many, before anything is unpacked: too many is found out at once.
			const size_t uses = static_cast<size_t>(top["accessors"][static_cast<size_t>((part["indices"] ? part["indices"] : has["POSITION"]).whole(1ll << 40))]["count"].whole(0));
			const size_t faces = mode == 4 ? uses / 3 : uses < 3 ? 0 : uses - 2;
			if (M.tris.size() + faces > most) too_many(most);
			const std::vector<float> p = numbers(has["POSITION"], 3, &n);
			std::vector<float> out, uv;
			if (has["NORMAL"]) { out = numbers(has["NORMAL"], 3, &n2); if (n2 != n) out.clear(); }
			if (has["TEXCOORD_0"]) { uv = numbers(has["TEXCOORD_0"], 2, &n2); if (n2 != n) uv.clear(); }
			if (has["COLOR_0"]) note(M, "colours painted straight onto the shape");
			const size_t first = M.corners.size();
			if (first + n > 0x7fffffff) too_many(most);
			for (size_t k = 0; k < n; k++) {
				Model::Corner c = { at.point({ p[k * 3], p[k * 3 + 1], p[k * 3 + 2] }), { 0,0,0 }, {} };
				if (!out.empty()) c.out = at.normal({ out[k * 3], out[k * 3 + 1], out[k * 3 + 2] });
				if (!uv.empty()) { c.uv.u = uv[k * 2]; c.uv.v = uv[k * 2 + 1]; }
				M.corners.push_back(c);
			}
			std::vector<uint32_t> order;
			if (part["indices"]) order = places(part["indices"]);
			else { order.resize(n); for (size_t k = 0; k < n; k++) order[k] = static_cast<uint32_t>(k); }
			const size_t f = static_cast<size_t>(part["material"].whole(1ll << 40));
			const int finish = static_cast<int>(std::min(f, M.finishes.size() - 1));
			const bool inside_out = at.det() < 0;		// a mirrored part
			auto tri = [&](uint32_t a, uint32_t b, uint32_t c) {
				if (a >= n || b >= n || c >= n) throw Bad{ "the file is damaged (a triangle uses a corner that isn't there)" };
				if (inside_out) std::swap(b, c);
				M.tris.push_back({ static_cast<int>(first + a), static_cast<int>(first + b), static_cast<int>(first + c) }); M.finish.push_back(finish);
			};
			if (mode == 4) for (size_t k = 0; k + 2 < order.size(); k += 3) tri(order[k], order[k + 1], order[k + 2]);
			else for (size_t k = 0; k + 2 < order.size(); k++) mode == 6 ? tri(order[0], order[k + 1], order[k + 2]) : k & 1 ? tri(order[k + 1], order[k], order[k + 2]) : tri(order[k], order[k + 1], order[k + 2]);
		}
	}

	int nodes_left = 200000;
	void add_node(const J& which, const Place& in, int deep)
	{
		if (deep > 128 || --nodes_left < 0) throw Bad{ "its parts are nested without end" };
		const J& N = top["nodes"][static_cast<size_t>(which.whole(1ll << 40))];
		if (!N) return;
		Place me;
		if (const J& m = N["matrix"]; m) { for (int c = 0; c < 3; c++) for (int k = 0; k < 3; k++) me.m[c * 3 + k] = m[static_cast<size_t>(c) * 4 + k].num(c == k); for (int k = 0; k < 3; k++) me.t[k] = m[12 + static_cast<size_t>(k)].num(0); }
		else {
			const J& T = N["translation"], & Q = N["rotation"], & S = N["scale"];
			const double x = Q[0].num(0), y = Q[1].num(0), z = Q[2].num(0), w = Q[3].num(1);
			const double r[9] = { 1 - 2 * (y * y + z * z), 2 * (x * y + z * w), 2 * (x * z - y * w), 2 * (x * y - z * w), 1 - 2 * (x * x + z * z), 2 * (y * z + x * w), 2 * (x * z + y * w), 2 * (y * z - x * w), 1 - 2 * (x * x + y * y) };
			for (int c = 0; c < 3; c++) { for (int k = 0; k < 3; k++) me.m[c * 3 + k] = r[c * 3 + k] * S[static_cast<size_t>(c)].num(1); me.t[c] = T[static_cast<size_t>(c)].num(0); }
		}
		const Place at = in.then(me);
		if (N["mesh"]) add_mesh(top["meshes"][static_cast<size_t>(N["mesh"].whole(1ll << 40))], at);
		for (const J& k : N["children"].a) add_node(k, at, deep + 1);
	}

	void read(const Bytes& b)
	{
		std::string_view text(reinterpret_cast<const char*>(b.data()), b.size()); Bytes packed;
		if (b.size() >= 4 && !std::memcmp(b.data(), "glTF", 4)) {		// .glb: the description, then the data, in one file
			auto num = [&](size_t at) { uint32_t v; if (at + 4 > b.size()) throw Bad{ "the file is cut short" }; std::memcpy(&v, b.data() + at, 4); return static_cast<size_t>(v); };
			if (num(4) != 2) throw Bad{ "it's an old kind of .glb. Open it in Blender and export it again" };
			const size_t n = num(12);
			if (num(16) != 0x4E4F534A || n > b.size() - 20) throw Bad{ "the file is cut short" };
			text = text.substr(20, n);
			const size_t at = 20 + n;
			if (at + 8 <= b.size() && num(at + 4) == 0x004E4942) { const size_t m = num(at); if (m > b.size() - at - 8) throw Bad{ "the file is cut short" }; packed.assign(b.begin() + at + 8, b.begin() + at + 8 + m); }
		}
		if (text.size() > (64u << 20)) throw Bad{ "its description of the model is too long. Export it as .glb" };
		JsonReader R{ text.data(), text.data() + text.size() };
		top = R.value();
		if (!top["asset"]) throw Bad{ "it isn't a glTF model" };
		for (const J& e : top["extensionsRequired"].a) {
			if (e.s.find("draco") != std::string::npos || e.s.find("meshopt") != std::string::npos) throw Bad{ "its shape is compressed. Export it again with compression off" };
			if (e.s.find("KHR_materials_") != 0 && e.s != "KHR_mesh_quantization" && e.s != "KHR_lights_punctual") note(M, "something it calls " + e.s.substr(0, 60));
		}
		bool first = true;
		for (const J& B : top["buffers"].a) { buffers.push_back(B["uri"] ? from_uri(B["uri"].s) : first ? std::move(packed) : Bytes()); first = false; }
		finishes();
		if (top["animations"].a.size() || top["skins"].a.size()) note(M, "movement (it's drawn standing still)");
		const J& scene = top["scenes"][static_cast<size_t>(top["scene"].whole(0))];
		if (scene["nodes"]) for (const J& k : scene["nodes"].a) add_node(k, Place(), 0);
		else for (const J& mesh : top["meshes"].a) add_mesh(mesh, Place());
	}
};

// ---- Wavefront: .obj and .mtl ----

struct Words		// a line's words
{
	const char* p, * end;
	std::string_view next()
	{
		while (p < end && (*p == ' ' || *p == '\t')) p++;
		const char* a = p; while (p < end && *p != ' ' && *p != '\t') p++;
		return { a, static_cast<size_t>(p - a) };
	}
	std::string rest() { while (p < end && (*p == ' ' || *p == '\t')) p++; const char* e = end; while (e > p && (e[-1] == ' ' || e[-1] == '\t')) e--; return { p, e }; }
	float num(float def) { std::string_view w = next(); if (!w.empty() && w[0] == '+') w.remove_prefix(1); float v; return std::from_chars(w.data(), w.data() + w.size(), v).ec == std::errc() ? v : def; }
};

template<class F> void each_line(const Bytes& b, F f)
{
	const char* p = reinterpret_cast<const char*>(b.data()), * end = p + b.size();
	while (p < end) {
		const char* e = static_cast<const char*>(std::memchr(p, '\n', end - p)); if (!e) e = end;
		f(Words{ p, e > p && e[-1] == '\r' ? e - 1 : e });
		p = e + 1;
	}
}

void read_mtl(const fs::path& model, const std::string& name, Model& M, std::map<std::string, int>& known)
{
	Bytes b;
	try { b = read_file(beside(model, name)); } catch (const Bad&) { note(M, "its colours: " + name.substr(0, 200) + " isn't beside it"); return; }
	std::map<std::string, int> pictures; ModelFinish* F = nullptr;
	each_line(b, [&](Words w) {
		const std::string_view k = w.next();
		if (k == "newmtl") { const std::string n = w.rest(); known[n] = static_cast<int>(M.finishes.size()); M.finishes.emplace_back(); F = &M.finishes.back(); F->name = n; }
		else if (!F) return;
		else if (k == "Kd") { F->r = std::clamp(w.num(0.8f), 0.0f, 1.0f); F->g = std::clamp(w.num(F->r), 0.0f, 1.0f); F->b = std::clamp(w.num(F->r), 0.0f, 1.0f); }
		else if (k == "Ns") F->rough = std::sqrt(std::sqrt(2 / (std::clamp(w.num(10), 0.0f, 1000.0f) + 2)));
		else if (k == "Pr") F->rough = w.num(F->rough);
		else if (k == "Pm") F->metal = w.num(0) > 0.5f;
		else if (k == "Ke") { const float r = w.num(0), g = w.num(0), e = w.num(0), top = std::max(r, std::max(g, e)); if (top > 0) { F->emit = std::min(top, 1.0f); F->r = std::max(r, 0.0f) / top; F->g = std::max(g, 0.0f) / top; F->b = std::max(e, 0.0f) / top; } }
		else if (k == "d") { if (w.num(1) < 0.9f) note(M, "see-through glass (it's drawn solid)"); }
		else if (k == "map_d") F->holes = true;
		else if (k == "map_Bump" || k == "map_bump" || k == "bump" || k == "norm") note(M, "bump pictures");
		else if (k == "map_Kd") {
			std::string file = w.rest();
			if (!file.empty() && file[0] == '-') { const size_t s = file.find_last_of(" \t"); file = file.substr(s + 1); }		// options come first; then its name can't have spaces
			const auto it = pictures.find(file);
			if (it != pictures.end()) { F->picture = it->second; return; }
			ModelPicture P; bool ok = false;
			try { const Bytes q = read_file(beside(model, file)); ok = read_picture(q.data(), q.size(), P); } catch (const Bad&) {}
			if (!ok) note(M, "a picture that's missing or can't be read (" + file.substr(0, 200) + ")");
			F->picture = pictures[file] = static_cast<int>(M.pictures.size());
			M.pictures.push_back(std::move(P));
		}
	});
}

// A flat shape with more than three corners, as triangles: keep cutting off a corner that has nothing else in it.
void cut_up(const std::vector<Vec3>& p, std::vector<std::array<int, 3>>& out)
{
	const int n = static_cast<int>(p.size());
	Vec3 N = { 0,0,0 };
	for (int k = 1; k + 1 < n; k++) N = N + Vec3(p[k] - p[0]).cross_product(p[k + 1] - p[0]);
	if (n > 1000) { for (int k = 1; k + 1 < n; k++) out.push_back({ 0, k, k + 1 }); return; }		// this gets slow
	std::vector<int> left(n); for (int k = 0; k < n; k++) left[k] = k;
	while (left.size() > 3) {
		const int m = static_cast<int>(left.size()); int cut = -1;
		for (int k = 0; k < m && cut < 0; k++) {
			const Vec3& a = p[left[(k + m - 1) % m]], & b = p[left[k]], & c = p[left[(k + 1) % m]];
			if (Vec3(b - a).cross_product(c - b).dot(N) <= 0) continue;		// it goes in here
			bool empty = true;
			for (int q = 0; q < m && empty; q++) {
				if (q == k || q == (k + 1) % m || q == (k + m - 1) % m) continue;
				const Vec3& v = p[left[q]];
				empty = !(Vec3(b - a).cross_product(v - a).dot(N) >= 0 && Vec3(c - b).cross_product(v - b).dot(N) >= 0 && Vec3(a - c).cross_product(v - c).dot(N) >= 0);
			}
			if (empty) cut = k;
		}
		if (cut < 0) cut = 0;		// it crosses itself: anything will do
		out.push_back({ left[(cut + m - 1) % m], left[cut], left[(cut + 1) % m] });
		left.erase(left.begin() + cut);
	}
	out.push_back({ left[0], left[1], left[2] });
}

void read_obj(const Bytes& b, const fs::path& file, size_t most, Model& M)
{
	std::vector<Vec3> at, out; std::vector<UV> uv;
	std::map<std::string, int> known;
	M.finishes.emplace_back(); int finish = 0;
	struct Key { int p, t, n; bool operator<(const Key& o) const { return p != o.p ? p < o.p : t != o.t ? t < o.t : n < o.n; } };
	std::vector<std::vector<std::pair<std::pair<int, int>, int>>> made;		// for each point: the corners already made there, by uv and normal
	std::vector<int> face; std::vector<Vec3> shape; std::vector<std::array<int, 3>> pieces;
	each_line(b, [&](Words w) {
		const std::string_view k = w.next();
		if (k == "v") { const float x = w.num(0), y = w.num(0), z = w.num(0); at.push_back({ x, y, z }); }
		else if (k == "vn") { const float x = w.num(0), y = w.num(0), z = w.num(0); out.push_back({ x, y, z }); }
		else if (k == "vt") { UV t; t.u = w.num(0); t.v = 1 - w.num(0); uv.push_back(t); }		// its pictures start at the bottom
		else if (k == "usemtl") { const auto it = known.find(w.rest()); finish = it == known.end() ? 0 : it->second; }
		else if (k == "mtllib") read_mtl(file, w.rest(), M, known);
		else if (k == "f") {
			face.clear(); shape.clear(); pieces.clear();
			for (std::string_view q = w.next(); !q.empty(); q = w.next()) {		// point/picture/normal, counting from 1, or back from the last one
				int v[3] = { 0,0,0 }; const char* p = q.data(), * e = p + q.size();
				for (int c = 0; c < 3 && p < e; c++) { p = std::from_chars(p, e, v[c]).ptr; if (p < e && *p == '/') p++; else break; }
				auto pick = [](int i, size_t n) { const int64_t k = i > 0 ? int64_t(i) - 1 : i < 0 ? int64_t(n) + i : -1; return k >= 0 && k < static_cast<int64_t>(n) ? static_cast<int>(k) : -1; };
				const int a = pick(v[0], at.size()), t = pick(v[1], uv.size()), n = pick(v[2], out.size());
				if (a < 0) throw Bad{ "the file is damaged (a face uses a corner that isn't there)" };
				if (made.size() < at.size()) made.resize(at.size());
				int id = -1;
				for (const auto& m : made[a]) if (m.first == std::pair(t, n)) id = m.second;
				if (id < 0) {
					id = static_cast<int>(M.corners.size()); made[a].push_back({ { t, n }, id });
					M.corners.push_back({ at[a], n >= 0 ? out[n] : Vec3{ 0,0,0 }, t >= 0 ? uv[t] : UV() });
				}
				face.push_back(id); shape.push_back(at[a]);
				if (face.size() > 10000) throw Bad{ "a face has over 10,000 corners" };
			}
			if (face.size() < 3) return;
			if (M.tris.size() + face.size() - 2 > most) too_many(most);
			cut_up(shape, pieces);
			for (const auto& t : pieces) { M.tris.push_back({ face[t[0]], face[t[1]], face[t[2]] }); M.finish.push_back(finish); }
		}
	});
}

}

bool load_model(const std::string& name, size_t most, Model& M, std::string& why)
{
	try {
		M = Model();
		const fs::path file = to_path(name);
		std::string kind = file.extension().string(); for (char& c : kind) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
		if (kind != ".glb" && kind != ".gltf" && kind != ".obj") throw Bad{ "zRay reads .glb, .gltf and .obj models. Blender can export .glb" };
		const Bytes b = read_file(file);
		if (kind == ".obj") read_obj(b, file, most, M);
		else Gltf{ file, most, M }.read(b);
		if (M.tris.empty()) throw Bad{ "there are no surfaces in it" };
		for (auto& c : M.corners) {		// y up, front to +z, becomes y down, front to -z: half a turn, so nothing is mirrored
			for (float v : { c.at.x, c.at.y, c.at.z }) if (!(std::fabs(v) < 1e12f)) throw Bad{ "the file is damaged (a corner is nowhere)" };
			c.at = { c.at.x, -c.at.y, -c.at.z }; c.out = { c.out.x, -c.out.y, -c.out.z };
			const float len = c.out.length(); c.out = len > 1e-6f && len < 1e6f ? c.out * (1 / len) : Vec3{ 0,0,0 };
			if (!(std::fabs(c.uv.u) < 1e6f && std::fabs(c.uv.v) < 1e6f)) c.uv = UV();
		}
		return true;
	}
	catch (const Bad& e) { why = e.why; }
	catch (const std::bad_alloc&) { why = "there isn't enough memory for it"; }
	catch (const std::exception&) { why = "the file can't be read"; }
	M = Model();
	return false;
}
