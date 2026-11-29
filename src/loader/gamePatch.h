#ifndef KYTY_LOADER_GAME_PATCH_H_
#define KYTY_LOADER_GAME_PATCH_H_

#include "common/common.h"

#include <filesystem>
#include <vector>

namespace Loader {

struct Program;

namespace GamePatch {

bool Apply(const std::filesystem::path& plan_path, Program* main_program,
           const std::vector<Program*>& programs);
bool ApplyPending(Program* program);
// Lets the guest-memory peek / scan commands and runtime chains read the main program's segments.
void RegisterGuestRanges(Program* main_program);

// KYTY_GAME_SPEED=1: finds the game's frame-rate block in the main program by its initial values
// (any build) and applies the paired cloth clamp. Safe to call for any game: a miss only logs.
bool LocateGameStep(Program* main_program);
// Guest address of the frame-rate block, 0 when there is none (or real-time speed is off).
uint64_t GameStepAddress();
void Clear();

} // namespace GamePatch

} // namespace Loader

#endif // KYTY_LOADER_GAME_PATCH_H_
