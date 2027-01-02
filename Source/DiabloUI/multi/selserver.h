#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace devilution {

/**
 * @brief Lets the player manage the online servers and connect to one.
 * @return false if the player went back without connecting.
 */
bool UiSelectOnlineServer();

/**
 * @brief Full screen menu with a text. "Back" is added at the end.
 * @return Index of the chosen entry, or -1 to go back.
 */
int UiOnlineMenu(const std::string &title, std::string_view text, const std::vector<std::string> &entries);

} // namespace devilution
