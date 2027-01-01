#pragma once

namespace devilution {

// Game data, settings and saves live together, in the folder used by every
// DevilutionX build for the 3DS, so one copy of DIABDAT.MPQ serves them all.
inline const char *CtrDataPath()
{
	return "sdmc:/3ds/devilutionx/";
}

} // namespace devilution
