#pragma once

#ifdef __cplusplus
extern "C" {
#endif

// Swallows Hyrule into a black hole and wakes Link in his house; safe to call from any thread.
void Doom_Start(const char* summoner);
int Doom_IsActive(void);

#ifdef __cplusplus
}
#endif
