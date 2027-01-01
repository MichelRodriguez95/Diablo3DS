#include <cstddef>

#include "DiabloUI/support_lines.h"
#include "utils/language.h"

namespace devilution {

const char *const SupportLines[] = {
	"",
	N_("Diablo3DS is a modified version of Devil-3Ds by Myke950911. It would not exist without Devil-3Ds by Karolynaz (https://github.com/Karolynaz/devil-3ds) and DevilutionX (https://github.com/diasurgical/devilutionX)."),
	"",
	N_("The Forest and Butcher quests, and other ideas, come from Hellspawn by VanarTechlab. Please do not report problems of this version to those projects."),
	"",
	"",
	N_("Disclaimer:"),
	N_("	Diablo3DS is an independent fan project. Blizzard Entertainment and GOG.com do not support or certify it. You need your own copy of Diablo."),
	"",
	"",
	N_("	This port makes use of Charis SIL, New Athena Unicode, Unifont, and Noto which are licensed under the SIL Open Font License, as well as Twitmoji which is licensed under CC-BY 4.0. The port also makes use of SDL which is licensed under the zlib-license. See the ReadMe for further details."),
	"",
	"",
};

const std::size_t SupportLinesSize = sizeof(SupportLines) / sizeof(SupportLines[0]);

} // namespace devilution
