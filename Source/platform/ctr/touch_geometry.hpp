#pragma once

namespace devilution {

/**
 * @brief Converts the x position of an SDL touch event to the 640 wide canvas.
 *
 * In dual screen mode SDL centers the 320 touch columns in the 640 wide
 * surface (160..479) without stretching them, while the bottom half of the
 * canvas is squeezed to 320 columns for display. Without this conversion only
 * the center of the touch screen matches what the player touches.
 */
constexpr int CtrTouchToCanvasX(int x)
{
	const int column = x - 160;
	if (column <= 0) return 0;
	if (column >= 319) return 639;
	return column * 2;
}

} // namespace devilution
