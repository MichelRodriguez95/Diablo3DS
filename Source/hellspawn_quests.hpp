/**
 * @file hellspawn_quests.hpp
 *
 * Single player quests from Hellspawn (https://github.com/VanarTechlab/Hellspawn-Diablo-3DS):
 * the Butcher's lair and "Forest Lights", the succubus forest west of town.
 */
#pragma once

#include <cstdint>
#include <expected>
#include <string>

#include "engine/point.hpp"
#include "levels/gendung_defs.hpp"
#include "monster.h"
#include "player.h"
#include "tables/textdat.h"
#include "towners.h"

namespace devilution {

constexpr int ForestMinLevel = 18;
/** The red portal that leads out of the Butcher's lair. */
constexpr Point ButcherLairPortal { 21, 32 };

/** @brief Loads the forest, a dungeon level made of town tiles. */
std::expected<void, std::string> LoadForest();

/** @brief Whether the town tile belongs to the bridge that leads to the forest. */
bool IsForestEntrance(Point position);
/** @brief Whether the forest tile leads back to town. */
bool IsForestExit(Point position);
Point GetForestExit();

/** @brief Where the hero appears in the Butcher's level after leaving his lair. */
Point GetButcherLairReturnPosition();
/** @brief Whether the "Forest Lights" quest has been finished. */
bool IsForestQuestDone();

/** @brief Runs portals, level changes and the Andariel encounter. Called on each game tick. */
void CheckHellspawnQuests();

/** @brief Turns a town portal cast in the Butcher's room into the red portal to his lair. */
bool OpenButcherLair(const Player &caster, Point portalPosition);

/** @brief Rewards the player if the dead monster is Andariel. */
void CheckAndarielKill(const Monster &monster);

/** @brief The "Forest Lights" speech of a towner, or TEXT_NONE. */
_speech_id GetForestSpeech(_talker_id towner);
/** @brief Starts the quest when the towner who gives it is asked about it. */
void AcceptForestQuest(_talker_id towner);
/** @brief Replaces the gossip of the quest giver once, after the quest is done. */
_speech_id TakeForestThanks(_talker_id towner, _speech_id gossip);
/** @brief Alternates the Butcher speech of some towners with the ones restored by Hellspawn. */
_speech_id GetButcherSpeech(_talker_id towner, _speech_id original);

/** @brief Whether the towner has a quest to give, shown as "!" above them. */
bool TownerHasNewQuest(_talker_id towner);

} // namespace devilution
