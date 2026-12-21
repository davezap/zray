// ---- Sounds made as they play (see sound.h) ----------------------------------------------------------------
// The hum: a few low notes a little out of tune with each other, so they beat slowly, over a soft rumble of
// filtered noise that breathes in and out. A door: a rush of air (noise through a filter whose pitch slides),
// with a short soft thump when it shuts.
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

struct Synth {
	SDL_AudioStream* out = nullptr;
	bool tried = false, off = false;
	std::atomic<float> hum_want{ 0 };
	std::atomic<int> door_n{ 0 };				// doors started (the sound thread keeps up with this count)
	std::atomic<int> door_kind[8];				// and for each of the last 8: 1 = opening, 2 = shutting
	std::atomic<float> door_vol[8];
	int doors_heard = 0;
	// The sound thread's own
	float hum = 0, ph[5] = {}, lfo = 0, rumble[2] = {}, noise_lp = 0;
	uint32_t seed = 12345;
	std::vector<Whoosh> playing;
	float rnd() { seed = seed * 1664525u + 1013904223u; return static_cast<int32_t>(seed) * (1.0f / 2147483648.0f); }

	void make(float* buf, int frames)
	{
		const float want = hum_want.load(), ease = 1 - std::exp(-1.0f / (0.04f * RATE));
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
			float l = 0, r = 0;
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
