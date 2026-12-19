#pragma once

#include <array>
#include <cstdint>

#include "randomizerTypes.h"

namespace Rando {

struct SongNote {
    RandomizerGet note;
    RandomizerGet song;
    RandomizerInf noteFlag;
    RandomizerGet button;
    RandomizerInf buttonFlag;
    uint8_t questItem;
};

extern const std::array<SongNote, 39> SongNotes;

const SongNote* GetSongNote(RandomizerGet randoGet);
bool IsSongNote(RandomizerGet randoGet);

} // namespace Rando

bool Randomizer_OcarinaNotesPerSong();
bool Randomizer_HasNotesForSong(uint8_t questItem);
