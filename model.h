#pragma once
// ---- Model files ---------------------------------------------------------------------------------------
// Reads a 3D model somebody made elsewhere, in Blender say: .glb (or .gltf), which is what Blender exports and most
// free models come as, or .obj with its .mtl. It gives plain triangles with their colours and pictures; engine.cpp's
// add_model() puts them in the world.
//
// The file may be broken, or far too big, or not a model at all. Whatever it is, load_model() returns false and says why.
#include <array>
#include <cstdint>
#include <string>
#include <vector>
#include "z_types.h"

struct ModelPicture { int w = 0, h = 0; std::vector<Colour<BYTE>> px; bool holes = false; };	// no pixels: it couldn't be read. holes: some of it is see-through

struct ModelFinish
{
	std::string name;
	float r = 0.8f, g = 0.8f, b = 0.8f;
	int picture = -1;			// which of Model::pictures, -1 = none
	float rough = 0.8f;			// 0 = polished, 1 = matt
	bool metal = false;
	float emit = 0;				// shines by itself
	bool holes = false;			// where the picture is see-through, there's nothing there (leaves)
};

struct Model
{
	struct Corner { Vec3 at, out; UV uv; };			// out = 0,0,0: the file doesn't say, so work it out
	std::vector<Corner> corners;
	std::vector<std::array<int, 3>> tris;			// going round a, b, c: (b - a) x (c - a) points out
	std::vector<int> finish;						// one for each triangle
	std::vector<ModelFinish> finishes;
	std::vector<ModelPicture> pictures;
	std::vector<std::string> left_out;				// what's in the file that zRay doesn't draw, in words
};

// y points down in it, as in zRay, and its front faces -z. `most`: more triangles than this and it's refused.
bool load_model(const std::string& file, size_t most, Model& out, std::string& why);
