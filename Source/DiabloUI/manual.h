#pragma once

#include <string_view>

namespace devilution {

/** @brief True if the typeset manual is among the game's assets. */
bool HaveManual(std::string_view path);

/**
 * @brief Shows a manual: the page on the top screen, a preview to slide and the chapters on the lower one.
 * @param path Optional asset (.man) with the typeset manual
 * @param position Row to start at. Receives the row where the reader was closed.
 */
void UiShowManual(std::string_view path, int &position);

} // namespace devilution
