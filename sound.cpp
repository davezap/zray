// ---- Sounds made as they play (see sound.h) ----------------------------------------------------------------
// The hum: a few low notes a little out of tune with each other, so they beat slowly, over a soft rumble of
// filtered noise that breathes in and out. A door: a rush of air (noise through a filter whose pitch slides),
// with a short soft thump when it shuts.
// Whale song: a humpback's calls, one after another in phrases with long rests between. Each call is a voice whose
// pitch glides (a slow sad moan that rises and falls, a whoop up, a thin high cry, a low rough groan), with a few
// harmonics and a little vibrato, dulled as sound is under water and given a long echo, as in a big steel tank.
#include "sound.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <vector>

namespace {

const int RATE = 48000;
const float TAU = 6.2831853f;

struct Whoosh { float t = 0; bool opening = true; float vol = 0, b1 = 0, b2 = 0; };	// b1, b2: its filter's state

struct Call { float t = 0, T = 0, f[3] = {}, bright = 1, rough = 0; };		// pitch from f[0] through f[1] to f[2] over T seconds

struct Synth {
	SDL_AudioStream* out = nullptr;
	bool tried = false, off = false;
	std::atomic<float> hum_want{ 0 }, song_want{ 0 };
	std::atomic<int> door_n{ 0 };				// doors started (the sound thread keeps up with this count)
	std::atomic<int> door_kind[8];				// and for each of the last 8: 1 = opening, 2 = shutting
	std::atomic<float> door_vol[8];
	int doors_heard = 0;
	// The sound thread's own
	float hum = 0, ph[5] = {}, lfo = 0, rumble[2] = {}, noise_lp = 0;
	uint32_t seed = 12345;
	std::vector<Whoosh> playing;
	float song = 0, rest = 1.5f, ph_song = 0, song_lp = 0, vib = 0;
	int in_phrase = 0;			// calls left in this phrase
	Call call;
	std::vector<float> echo_l = std::vector<float>(size_t(0.41f * RATE)), echo_r = std::vector<float>(size_t(0.53f * RATE));
	size_t echo_i = 0, echo_j = 0;
	float r01() { return 0.5f + 0.5f * rnd(); }
	void next_call()
	{
		Call c; const float k = r01();
		if (k < 0.45f) { c.T = 2.2f + 1.8f * r01(); const float b = 140 + 60 * r01(); c.f[0] = b; c.f[1] = b * (1.6f + 0.5f * r01()); c.f[2] = b * (0.8f + 0.2f * r01()); c.bright = 0.8f; }	// a moan
		else if (k < 0.65f) { c.T = 0.9f + 0.6f * r01(); c.f[0] = 110 + 30 * r01(); c.f[1] = c.f[0] * 2.5f; c.f[2] = c.f[0] * (4 + 1.5f * r01()); c.bright = 0.7f; }		// a whoop, up
		else if (k < 0.85f) { c.T = 1.6f + 1.2f * r01(); c.f[0] = 650 + 200 * r01(); c.f[1] = c.f[0] * 1.35f; c.f[2] = c.f[0] * 0.9f; c.bright = 0.25f; }		// a thin high cry
		else { c.T = 1.2f + 0.8f * r01(); c.f[0] = 55 + 15 * r01(); c.f[1] = c.f[0] * 1.25f; c.f[2] = c.f[0] * 0.85f; c.bright = 1.0f; c.rough = 1; }		// a low groan
		call = c;
	}
	// One sample of song: the call (if one's sounding), its rests worked out as it goes.
	float sing()
	{
		const float dt = 1.0f / RATE;
		if (call.T <= 0) {		// resting
			rest -= dt;
			if (rest <= 0) { if (in_phrase <= 0) in_phrase = 2 + static_cast<int>(3 * r01()); next_call(); in_phrase--; }
			return 0;
		}
		call.t += dt;
		const float x = call.t / call.T;
		if (x >= 1) { call.T = 0; rest = in_phrase > 0 ? 0.4f + 0.9f * r01() : 4 + 5 * r01(); return 0; }
		// pitch: a smooth glide through the three notes; a slow vibrato
		const float s = x < 0.5f ? x * 2 : (x - 0.5f) * 2, e = s * s * (3 - 2 * s);
		float f = x < 0.5f ? call.f[0] + (call.f[1] - call.f[0]) * e : call.f[1] + (call.f[2] - call.f[1]) * e;
		vib += 5.2f * dt; if (vib > 1) vib -= 1;
		f *= 1 + 0.012f * std::sin(TAU * vib);
		ph_song += f * dt; if (ph_song > 1) ph_song -= 1;
		const float p = TAU * ph_song;
		float v = std::sin(p) + call.bright * (0.45f * std::sin(2 * p) + 0.22f * std::sin(3 * p) + 0.1f * std::sin(4 * p));
		if (call.rough > 0) v *= 0.6f + 0.4f * std::sin(TAU * 17 * call.t);		// a groan rattles
		v += 0.08f * rnd() * call.bright;		// breath
		const float env = std::min(x / 0.18f, 1.0f) * std::min((1 - x) / 0.3f, 1.0f) * (0.75f + 0.25f * std::sin(3.14159265f * x));
		return v * env * env;
	}
	float rnd() { seed = seed * 1664525u + 1013904223u; return static_cast<int32_t>(seed) * (1.0f / 2147483648.0f); }

	void make(float* buf, int frames)
	{
		const float want = hum_want.load(), ease = 1 - std::exp(-1.0f / (0.04f * RATE)), song_want_now = song_want.load();
		for (int n = door_n.load(); doors_heard < n; doors_heard++) {
			const int k = doors_heard & 7;
			Whoosh w; w.opening = door_kind[k].load() == 1; w.vol = door_vol[k].load();
			if (playing.size() < 6) playing.push_back(w);
		}
		// the doors that have finished go (an opening one ends at 0.55 s, a shutting one at 0.6 s)
		playing.erase(std::remove_if(playing.begin(), playing.end(), [](const Whoosh& d) { return d.t >= (d.opening ? 0.55f : 0.6f); }), playing.end());
		static const float NOTE[5] = { 41.2f, 41.45f, 82.4f, 123.5f, 164.9f }, LOUD[5] = { 0.30f, 0.26f, 0.16f, 0.07f, 0.035f };
		for (int i = 0; i < frames; i++) {
			hum += (want - hum) * ease;
			song += (song_want_now - song) * ease;
			float l = 0, r = 0;
			if (song > 1e-4f || call.T > 0) {
				const float v = sing();
				song_lp += (v - song_lp) * 0.18f;					// dulled, as under water
				const float dry = song_lp * song * 0.32f;
				const float el = echo_l[echo_i], er = echo_r[echo_j];	// two long echoes, one in each ear
				echo_l[echo_i] = dry + er * 0.42f; echo_r[echo_j] = dry + el * 0.42f;
				echo_i = (echo_i + 1) % echo_l.size(); echo_j = (echo_j + 1) % echo_r.size();
				l += dry + 0.55f * el; r += dry + 0.55f * er;
			}
			if (hum > 1e-4f) {
				lfo += 0.11f / RATE; if (lfo > 1) lfo -= 1;
				const float breathe = 0.85f + 0.15f * std::sin(TAU * lfo);
				float tone = 0;
				for (int k = 0; k < 5; k++) { ph[k] += NOTE[k] / RATE; if (ph[k] > 1) ph[k] -= 1; tone += LOUD[k] * std::sin(TAU * ph[k]); }
				// brown-ish rumble: white noise through two gentle low-pass steps, a little different in each ear
				const float w = rnd();
				rumble[0] += (w - rumble[0]) * 0.012f; rumble[1] += (rumble[0] - rumble[1]) * 0.03f;
				noise_lp += (rnd() - noise_lp) * 0.02f;
				const float s = hum * breathe * (tone + 2.2f * rumble[1]);
				l += s + hum * 0.9f * noise_lp * 0.15f; r += s - hum * 0.9f * noise_lp * 0.15f;
			}
			for (Whoosh& d : playing) {
				const float T = d.opening ? 0.55f : 0.6f;
				if (d.t >= T) continue;
				const float x = d.t / T;
				// a quick swell, then a long fall; the filter's note slides down as the door runs
				const float env = std::min(d.t / 0.035f, 1.0f) * std::pow(1 - x, 1.6f);
				const float f = (d.opening ? 2600 : 1900) * std::pow(0.28f, x), q = 0.5f;
				d.t += 1.0f / RATE;
				const float g = 2 * std::sin(3.14159265f * std::min(f, 8000.0f) / RATE);		// a state-variable band-pass
				d.b1 += g * d.b2; const float hp = rnd() - d.b1 - q * d.b2; d.b2 += g * hp;
				float s = d.b2 * env * 1.6f * d.vol;
				if (!d.opening && d.t > 0.42f && d.t < 0.5f) {		// the leaves meet
					const float k = (d.t - 0.42f) / 0.08f;
					s += 0.6f * d.vol * std::sin(TAU * 70 * (d.t - 0.42f)) * (1 - k) * (1 - k);
				}
				l += s; r += s;
			}
			buf[2 * i] = std::max(-1.0f, std::min(1.0f, l * 0.6f));
			buf[2 * i + 1] = std::max(-1.0f, std::min(1.0f, r * 0.6f));
		}
	}

	static void SDLCALL feed(void* me, SDL_AudioStream* s, int more, int)
	{
		Synth& S = *static_cast<Synth*>(me);
		float buf[2 * 512];
		while (more > 0) {
			const int frames = std::min(more / 8 + 1, 512);
			S.make(buf, frames);
			SDL_PutAudioStreamData(s, buf, frames * 8);
			more -= frames * 8;
		}
	}

	bool ready()
	{
		if (off) return false;
		if (!tried) {
			tried = true;
			for (auto& k : door_kind) k.store(0);
			for (auto& v : door_vol) v.store(0);
			if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) return false;
			SDL_AudioSpec spec = { SDL_AUDIO_F32, 2, RATE };
			out = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, feed, this);
			if (out) SDL_ResumeAudioStreamDevice(out);
		}
		return out != nullptr;
	}
} g_synth;

}	// namespace

void sound_hum(float volume)
{
	if (volume <= 0 && !g_synth.tried) return;		// no need to open the device for silence
	if (!g_synth.ready()) return;
	g_synth.hum_want.store(std::max(0.0f, std::min(volume, 1.0f)));
}

void sound_whoosh(bool opening, float volume)
{
	if (volume <= 0.01f || !g_synth.ready()) return;
	const int n = g_synth.door_n.load(), k = n & 7;
	g_synth.door_kind[k].store(opening ? 1 : 2);
	g_synth.door_vol[k].store(std::min(volume, 1.0f));
	g_synth.door_n.store(n + 1);
}

void sound_whale(float volume)
{
	if (volume <= 0 && !g_synth.tried) return;
	if (!g_synth.ready()) return;
	g_synth.song_want.store(std::max(0.0f, std::min(volume, 1.0f)));
}

void sound_off() { g_synth.off = true; }

// For tests: what you'd hear walking in, with no sound device: two seconds of the door opening and the hum coming up,
// a second of the door shutting, then the hum alone. 48 kHz stereo floats, as a .wav file.
bool sound_test_wav(const char* path)
{
	Synth S; S.tried = true;		// no device: make() is called here
	for (auto& k : S.door_kind) k.store(0);
	for (auto& v : S.door_vol) v.store(0);
	std::vector<float> all;
	auto run = [&](float seconds) { std::vector<float> b(size_t(seconds * RATE) * 2); S.make(b.data(), int(b.size() / 2)); all.insert(all.end(), b.begin(), b.end()); };
	auto door = [&](bool opening) { const int n = S.door_n.load(); S.door_kind[n & 7].store(opening ? 1 : 2); S.door_vol[n & 7].store(0.9f); S.door_n.store(n + 1); };
	run(0.3f); door(true); run(0.4f); S.hum_want.store(0.55f); run(1.3f); door(false); run(1.0f); run(3.0f);
	S.hum_want.store(0); run(0.5f);
	for (int k = 0; k < 10; k++) { door(k % 2 == 0); run(0.8f); }		// back and forth past a door: a whoosh every time
	S.hum_want.store(0.55f); S.song_want.store(1); S.rest = 0.5f; run(40.0f);		// in the whale bay
	SDL_IOStream* f = SDL_IOFromFile(path, "wb");
	if (!f) return false;
	const uint32_t bytes = static_cast<uint32_t>(all.size() * 4);
	auto u32 = [&](uint32_t v) { SDL_WriteIO(f, &v, 4); }; auto u16 = [&](uint16_t v) { SDL_WriteIO(f, &v, 2); };
	SDL_WriteIO(f, "RIFF", 4); u32(36 + bytes); SDL_WriteIO(f, "WAVEfmt ", 8); u32(16); u16(3); u16(2); u32(RATE); u32(RATE * 8); u16(8); u16(32);
	SDL_WriteIO(f, "data", 4); u32(bytes); SDL_WriteIO(f, all.data(), bytes);
	SDL_CloseIO(f);
	float peak = 0; double sum = 0; int bad = 0;
	for (float v : all) { if (!std::isfinite(v)) bad++; peak = std::max(peak, std::fabs(v)); sum += v * v; }
	SDL_Log("sound test: %.1f s, peak %.2f, loudness (rms) %.3f, %d bad samples", all.size() / 2.0 / RATE, peak, std::sqrt(sum / all.size()), bad);
	return true;
}
