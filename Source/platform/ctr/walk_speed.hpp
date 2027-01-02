#pragma once
#include <cstdint>
#include "engine/direction.hpp"

namespace devilution {
/**
 * @brief Walking frames to skip so that the hero crosses the screen at a similar speed in every direction.
 *
 * A step takes 8 game ticks (4 when running in town). Sideways it covers 64 pixels, but only 32 up or
 * down and about 36 diagonally, so those steps are shortened. Every player's game works out the steps
 * of all the heroes, so games that a PC can join (`originalTiming`) keep the original timing.
 */
constexpr int8_t CtrEvenWalkSkippedFrames(Direction dir, bool running, bool originalTiming)
{
	if (originalTiming || dir == Direction::East || dir == Direction::West)
		return 0;
	if (running)
		return 2;
	return dir == Direction::North || dir == Direction::South ? 4 : 3;
}
} // namespace devilution
