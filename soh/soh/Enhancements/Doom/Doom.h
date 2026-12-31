#pragma once

#ifdef __cplusplus
extern "C" {
#endif

// Runs on the game thread once the final text has faded, in place of waking Link in his house.
typedef void (*DoomEndFunc)(void);

// "DOOM: the end of Hyrule". Test version: plays the whole cinematic and wakes Link in his house; nothing is erased.
// Safe to call from any thread; ignored while another DOOM is pending or playing.
void Doom_Start(const char* summoner);
// Same cinematic, but onEnd runs at the end instead of the wake-up (used to erase the save file).
void Doom_StartWithEnding(const char* summoner, DoomEndFunc onEnd);
int Doom_IsActive(void);

#ifdef __cplusplus
}
#endif
