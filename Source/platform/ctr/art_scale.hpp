#pragma once

#include <cstdint>
#include <unordered_map>

#include <SDL.h>

#include "engine/surface.hpp"

namespace devilution {

/** The whole demon of the title picture, with the shape of the top screen. */
constexpr int TitleArtX = 53;
constexpr int TitleArtWidth = 534;
constexpr int TitleArtHeight = 320;

/** Fills `out` with an area of a picture, averaging four samples per pixel to keep thin lines. */
inline void ScaleCtrArt(const Surface &out, const Surface &art, SDL_Rect area, const SDL_Color *artPalette, const SDL_Color *outPalette)
{
	std::unordered_map<uint32_t, uint8_t> nearest;
	for (int y = 0; y < out.h(); ++y) {
		const uint8_t *rows[2] = {
			art.at(0, area.y + (4 * y + 1) * area.h / (4 * out.h())),
			art.at(0, area.y + (4 * y + 3) * area.h / (4 * out.h())),
		};
		for (int x = 0; x < out.w(); ++x) {
			const int columns[2] = {
				area.x + (4 * x + 1) * area.w / (4 * out.w()),
				area.x + (4 * x + 3) * area.w / (4 * out.w()),
			};
			int r = 2, g = 2, b = 2;
			for (const uint8_t *row : rows) {
				for (const int column : columns) {
					const SDL_Color &color = artPalette[row[column]];
					r += color.r;
					g += color.g;
					b += color.b;
				}
			}
			r /= 4;
			g /= 4;
			b /= 4;
			const auto [it, added] = nearest.try_emplace(static_cast<uint32_t>(r << 16 | g << 8 | b), 0);
			if (added) {
				int best = 3 * 256 * 256;
				for (int i = 0; i < 256; ++i) {
					const int dr = r - outPalette[i].r;
					const int dg = g - outPalette[i].g;
					const int db = b - outPalette[i].b;
					const int distance = dr * dr + dg * dg + db * db;
					if (distance < best) {
						best = distance;
						it->second = static_cast<uint8_t>(i);
					}
				}
			}
			*out.at(x, y) = it->second;
		}
	}
}

} // namespace devilution
