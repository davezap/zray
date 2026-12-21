#pragma once
// ---- A video, for the planetarium's dome ---------------------------------------------------------------
// Plays a video file (and its sound) in the background, decoded by FFmpeg on a thread of its own. The picture is
// handed over a frame at a time: call video_frame() once per rendered frame, between frames, and read the frame it
// gives back during that frame. Built only where FFmpeg is found (C:\Libs\ffmpeg, see Ray_2025.vcxproj); elsewhere
// these do nothing and video_open() says no.
#include <cstdint>
#include <vector>

struct VideoFrame {
	int w = 0, h = 0;
	double t = 0;					// when it's shown, in seconds from the start
	std::vector<uint32_t> px;		// w x h, top row first, 0x00RRGGBB
};

bool video_open(const char* path, bool sound, double start = 0);	// false: no file, no FFmpeg, or it can't be read. start: seconds in
void video_close();
const VideoFrame* video_frame();				// the frame to show now (nullptr until there is one)
void video_set_volume(float v);					// 0 to 1. Below 0 it pauses, picture and all, and costs nothing
bool video_playing();
void video_stats(int& dry, int& dropped, int& made);	// for tests: times the sound ran out, frames dropped and made
