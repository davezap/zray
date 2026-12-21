#define _CRT_SECURE_NO_WARNINGS
#include "video.h"
#include <algorithm>

#ifndef ZRAY_VIDEO
bool video_open(const char*, bool, double) { return false; }
void video_close() {}
const VideoFrame* video_frame() { return nullptr; }
void video_set_volume(float) {}
bool video_playing() { return false; }
void video_stats(int& dry, int& dropped, int& made) { dry = dropped = made = 0; }
#else

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>
#include <filesystem>
#define NOMINMAX
#include <windows.h>
#include <SDL3/SDL.h>
extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libswscale/swscale.h>
#include <libswresample/swresample.h>
#include <libavutil/imgutils.h>
#include <libavutil/channel_layout.h>
}

namespace {

constexpr int MAX_W = 3840;			// bigger videos are scaled down to this (a 360 degree video needs all of 4K)
constexpr int QUEUE = 6;			// frames decoded ahead
constexpr double AUDIO_AHEAD = 0.5;	// seconds of sound queued ahead
constexpr int RATE = 48000;

struct Player {
	AVFormatContext* fmt = nullptr;
	AVCodecContext* vdec = nullptr, * adec = nullptr;
	int vs = -1, as = -1;
	SwsContext* sws = nullptr;
	SwrContext* swr = nullptr;
	SDL_AudioStream* audio = nullptr;
	int W = 0, H = 0;

	// One thread reads the file and decodes the sound, which is quick; another decodes the picture, which isn't.
	// Between them, the picture's packets wait in a queue (with the loop they belong to), so the sound never has
	// to wait for a picture to be decoded and taken: when the renderer is busy, frames are late, not the music.
	std::thread worker, pictures;
	std::atomic<bool> stop{ false };
	std::mutex m;
	std::condition_variable cv, pcv;
	struct Packet { AVPacket* p; double base; };		// p nullptr: the end of one time through
	std::deque<Packet> packets;
	static constexpr size_t PACKETS = 600;			// at most this many waiting: 10 seconds at 60 a second
	std::deque<std::unique_ptr<VideoFrame>> ready, spare;
	std::unique_ptr<VideoFrame> shown;
	std::atomic<float> volume{ 1 };
	bool paused = false;

	double loop_base = 0;			// added to every time stamp: the length of the video times the loops so far
	double duration = 0;
	int64_t samples_queued = 0;		// sound put in, in frames of 2 floats
	std::atomic<int> dry{ 0 }, dropped{ 0 }, shown_n{ 0 };	// for tests: times the sound ran out, frames dropped and shown
	std::chrono::steady_clock::time_point started;
	double paused_for = 0; std::chrono::steady_clock::time_point paused_at;

	double clock()					// seconds of the video played so far
	{
		if (audio) {
			const int left = SDL_GetAudioStreamQueued(audio);
			return static_cast<double>(samples_queued - std::max(left, 0) / 8) / RATE;
		}
		const auto now = paused ? paused_at : std::chrono::steady_clock::now();
		return std::chrono::duration<double>(now - started).count() - paused_for;
	}

	void run();
	void run_pictures();
	void on_video(AVFrame* f, double base);
	void on_audio(AVFrame* f);
};

Player* g = nullptr;

void Player::on_video(AVFrame* f, double base)
{
	const double t = base + (f->best_effort_timestamp == AV_NOPTS_VALUE ? 0 : f->best_effort_timestamp * av_q2d(fmt->streams[vs]->time_base));
	std::unique_ptr<VideoFrame> out;
	{
		std::unique_lock<std::mutex> lk(m);
		cv.wait(lk, [&] { return stop || ready.size() < QUEUE; });
		if (stop) return;
		if (!spare.empty()) { out = std::move(spare.front()); spare.pop_front(); }
	}
	if (!out) out = std::make_unique<VideoFrame>();
	out->w = W; out->h = H; out->t = t; out->px.resize(static_cast<size_t>(W) * H);
	sws = sws_getCachedContext(sws, f->width, f->height, static_cast<AVPixelFormat>(f->format), W, H, AV_PIX_FMT_BGRA, SWS_BILINEAR, nullptr, nullptr, nullptr);
	uint8_t* dst[1] = { reinterpret_cast<uint8_t*>(out->px.data()) };
	const int pitch[1] = { W * 4 };
	sws_scale(sws, f->data, f->linesize, 0, f->height, dst, pitch);
	std::lock_guard<std::mutex> lk(m);
	ready.push_back(std::move(out));
	shown_n++;
}

void Player::on_audio(AVFrame* f)
{
	if (!audio) return;
	if (samples_queued > RATE && SDL_GetAudioStreamQueued(audio) < 8 * RATE / 50 && !paused) dry++;
	while (!stop) {		// don't run too far ahead of what's been heard
		if (static_cast<double>(SDL_GetAudioStreamQueued(audio)) / (8.0 * RATE) < AUDIO_AHEAD) break;
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	}
	const int most = swr_get_out_samples(swr, f->nb_samples);
	std::vector<float> buf(static_cast<size_t>(most) * 2 + 16);
	uint8_t* out[1] = { reinterpret_cast<uint8_t*>(buf.data()) };
	const int n = swr_convert(swr, out, most, const_cast<const uint8_t**>(f->extended_data), f->nb_samples);
	if (n > 0) { SDL_PutAudioStreamData(audio, buf.data(), n * 8); samples_queued += n; }
}

void Player::run()
{
	AVPacket* pkt = av_packet_alloc();
	AVFrame* f = av_frame_alloc();
	auto picture = [&](AVPacket* p) {		// hand it to the other thread
		std::unique_lock<std::mutex> lk(m);
		pcv.wait(lk, [&] { return stop || packets.size() < PACKETS; });
		if (stop) { av_packet_free(&p); return; }
		packets.push_back({ p, loop_base });
		pcv.notify_all();
	};
	while (!stop) {
		const int r = av_read_frame(fmt, pkt);
		if (r < 0) {		// the end: start again
			if (adec) {
				avcodec_send_packet(adec, nullptr);
				while (avcodec_receive_frame(adec, f) == 0) { on_audio(f); av_frame_unref(f); }
				avcodec_flush_buffers(adec);
			}
			picture(nullptr);
			loop_base += duration;
			av_seek_frame(fmt, -1, 0, AVSEEK_FLAG_BACKWARD);
			continue;
		}
		if (pkt->stream_index == vs) { AVPacket* p = av_packet_alloc(); av_packet_move_ref(p, pkt); picture(p); continue; }
		if (pkt->stream_index == as && adec && avcodec_send_packet(adec, pkt) >= 0)
			while (!stop && avcodec_receive_frame(adec, f) == 0) { on_audio(f); av_frame_unref(f); }
		av_packet_unref(pkt);
	}
	av_frame_free(&f);
	av_packet_free(&pkt);
}

void Player::run_pictures()
{
	AVFrame* f = av_frame_alloc();
	while (!stop) {
		Packet P;
		{
			std::unique_lock<std::mutex> lk(m);
			pcv.wait(lk, [&] { return stop || !packets.empty(); });
			if (stop) break;
			P = packets.front(); packets.pop_front();
			pcv.notify_all();
		}
		if (avcodec_send_packet(vdec, P.p) >= 0)
			while (!stop && avcodec_receive_frame(vdec, f) == 0) { on_video(f, P.base); av_frame_unref(f); }
		if (!P.p) avcodec_flush_buffers(vdec);		// the end of a time through: start the next afresh
		av_packet_free(&P.p);
	}
	av_frame_free(&f);
}

AVCodecContext* open_decoder(AVFormatContext* fmt, int s)
{
	const AVCodec* c = avcodec_find_decoder(fmt->streams[s]->codecpar->codec_id);
	if (!c) return nullptr;
	AVCodecContext* d = avcodec_alloc_context3(c);
	avcodec_parameters_to_context(d, fmt->streams[s]->codecpar);
	d->thread_count = 4;		// the renderer wants the rest
	if (avcodec_open2(d, c, nullptr) < 0) { avcodec_free_context(&d); return nullptr; }
	return d;
}

// FFmpeg's DLLs are loaded only when first used (see the project's DelayLoadDLLs), so the program still runs where
// they aren't. Look for them next to the program, then in C:\Libs\ffmpeg\bin.
bool ffmpeg_found()
{
	if (LoadLibraryA("avformat-63.dll")) return true;
	SetDllDirectoryA("C:\\Libs\\ffmpeg\\bin");
	return LoadLibraryA("avformat-63.dll") != nullptr;
}

}	// namespace

bool video_open(const char* path, bool sound, double start)
{
	video_close();
	std::error_code ec;
	if (!std::filesystem::exists(path, ec)) return false;
	if (!ffmpeg_found()) { printf("video: FFmpeg's DLLs not found\n"); return false; }
	auto* P = new Player;
	if (avformat_open_input(&P->fmt, path, nullptr, nullptr) < 0 || avformat_find_stream_info(P->fmt, nullptr) < 0) { printf("video: can't read %s\n", path); delete P; return false; }
	P->vs = av_find_best_stream(P->fmt, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
	P->as = sound ? av_find_best_stream(P->fmt, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0) : -1;
	if (P->vs < 0 || !(P->vdec = open_decoder(P->fmt, P->vs))) { avformat_close_input(&P->fmt); delete P; return false; }
	if (P->as >= 0) P->adec = open_decoder(P->fmt, P->as);
	P->duration = P->fmt->duration > 0 ? P->fmt->duration / static_cast<double>(AV_TIME_BASE) : 0;
	P->W = std::min(P->vdec->width, MAX_W);
	P->H = P->vdec->height * P->W / P->vdec->width;
	if (P->adec) {
		AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
		swr_alloc_set_opts2(&P->swr, &stereo, AV_SAMPLE_FMT_FLT, RATE, &P->adec->ch_layout, P->adec->sample_fmt, P->adec->sample_rate, 0, nullptr);
		if (P->swr && swr_init(P->swr) >= 0 && SDL_InitSubSystem(SDL_INIT_AUDIO)) {
			SDL_AudioSpec spec = { SDL_AUDIO_F32, 2, RATE };
			P->audio = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
			if (P->audio) SDL_ResumeAudioStreamDevice(P->audio);
		}
	}
	if (start > 0 && start < P->duration) {		// begin part way in: its time stamps then count from there
		av_seek_frame(P->fmt, -1, static_cast<int64_t>(start * AV_TIME_BASE), AVSEEK_FLAG_BACKWARD);
		P->loop_base = -start;
	}
	P->started = std::chrono::steady_clock::now();
	printf("video: %s, %dx%d shown at %dx%d, %.0f s, %s\n", path, P->vdec->width, P->vdec->height, P->W, P->H, P->duration, P->audio ? "with sound" : "no sound");
	g = P;
	P->worker = std::thread([P] { P->run(); });
	P->pictures = std::thread([P] { P->run_pictures(); });
	return true;
}

void video_close()
{
	if (!g) return;
	{ std::lock_guard<std::mutex> lk(g->m); g->stop = true; }
	g->cv.notify_all(); g->pcv.notify_all();
	if (g->worker.joinable()) g->worker.join();
	if (g->pictures.joinable()) g->pictures.join();
	for (auto& P : g->packets) av_packet_free(&P.p);
	if (g->audio) SDL_DestroyAudioStream(g->audio);
	sws_freeContext(g->sws);
	swr_free(&g->swr);
	avcodec_free_context(&g->vdec);
	avcodec_free_context(&g->adec);
	avformat_close_input(&g->fmt);
	delete g; g = nullptr;
}

const VideoFrame* video_frame()
{
	if (!g) return nullptr;
	if (g->paused) return g->shown.get();
	const double now = g->clock();
	std::lock_guard<std::mutex> lk(g->m);
	while (!g->ready.empty() && g->ready.front()->t <= now) {		// the latest one that's due
		if (g->shown) g->spare.push_back(std::move(g->shown));
		g->shown = std::move(g->ready.front()); g->ready.pop_front();
	}
	if (!g->shown && !g->ready.empty()) { g->shown = std::move(g->ready.front()); g->ready.pop_front(); }
	g->cv.notify_all();
	return g->shown.get();
}

void video_set_volume(float v)
{
	if (!g) return;
	const bool pause = v < 0;
	v = std::min(std::max(v, 0.0f), 1.0f);
	if (pause != g->paused) {
		g->paused = pause;
		if (g->audio) { if (pause) SDL_PauseAudioStreamDevice(g->audio); else SDL_ResumeAudioStreamDevice(g->audio); }
		const auto now = std::chrono::steady_clock::now();
		if (pause) g->paused_at = now; else g->paused_for += std::chrono::duration<double>(now - g->paused_at).count();
	}
	if (g->audio && v != g->volume) SDL_SetAudioStreamGain(g->audio, v);
	g->volume = v;
}

bool video_playing() { return g && !g->paused; }
void video_stats(int& dry, int& dropped, int& shown) { dry = g ? g->dry.load() : 0; dropped = g ? g->dropped.load() : 0; shown = g ? g->shown_n.load() : 0; }

#endif
