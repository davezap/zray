#pragma once
// ---- Sounds made as they play ---------------------------------------------------------------------------------
// The starship's hum and its doors' whoosh aren't recordings: they're worked out sample by sample on SDL's sound
// thread, so there's nothing to load and nothing that isn't ours. Call from the main thread, between frames.

void sound_hum(float volume);				// 0 to 1, the hum of the ship's engines; it eases there over a few hundredths of a second
void sound_whoosh(bool opening, float volume);	// a sliding door, starting now
void sound_whale(float volume);				// 0 to 1, whale song (it carries on singing its own phrases while this is up)
void sound_off();							// for tests: no sound device at all
bool sound_test_wav(const char* path);		// for tests: what you'd hear walking in, written to a file
