#include "platform/ctr/display.hpp"
#include "platform/ctr/pixel_geometry.hpp"
#include "platform/ctr/ui_geometry.hpp"
#include "platform/ctr/world_view.hpp"
#include <SDL.h>
#include <3ds.h>
#include <citro3d.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace devilution {

namespace {
struct CTRPaletteEntry {
	uint8_t r, g, b;
	uint16_t rgb565;
	uint16_t dimRgb565;
	uint32_t rgba8;
};

CTRPaletteEntry bottomPalette[256];
uint16_t paletteRgb565[256];
uint16_t paletteDimRgb565[256];
uint32_t paletteRedBlue[256];
uint32_t paletteGreen[256];
bool paletteInitialized = false;

template <int Width>
constexpr std::array<uint16_t, Width> MakeNativeColumnLut()
{
	std::array<uint16_t, Width> cols {};
	for (int x = 0; x < Width; ++x)
		cols[x] = static_cast<uint16_t>(CtrNativeColumn(x, Width));
	return cols;
}

constexpr auto TopNativeCols = MakeNativeColumnLut<400>();
constexpr auto BottomNativeCols = MakeNativeColumnLut<320>();

inline uint16_t PackRgb565(uint8_t r, uint8_t g, uint8_t b)
{
	return static_cast<uint16_t>(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
}
} // namespace

#ifndef SDL_FITWIDTH
#define SDL_FITWIDTH 0x00400000
#endif
#ifndef SDL_FITHEIGHT
#define SDL_FITHEIGHT 0x00800000
#endif

uint32_t Get3DSScalingFlag(bool fitToScreen, int width, int height)
{
	return SDL_FITWIDTH | SDL_FITHEIGHT;
}

namespace {
bool nativePresenterSynchronized = false;
bool nativeDualScreenMode = false;
bool screensConfigured = false;
int bottomDirtyBuffers = 2;

// The world and native bottom HUD for the next present (one-shot).
bool worldFramePending = false;
CtrWorldFrame worldFrame {};
bool bottomFramePending = false;
bool lastBottomFrameValid = false;
CtrBottomFrame bottomFrame {};
CtrHudOverlay hudOverlay {};
CtrHudOverlay lastPresentedHudOverlay {};
bool lastHudHasWorld = false;

void WaitTopIdle();
} // namespace

void CTR_UpdateBottomPalette(const SDL_Color *palette)
{
	if (palette == nullptr)
		return;

	// The frame being converted must keep the palette it was drawn with.
	WaitTopIdle();
	for (int i = 0; i < 256; ++i) {
		const SDL_Color &c = palette[i];
		bottomPalette[i].r = c.r;
		bottomPalette[i].g = c.g;
		bottomPalette[i].b = c.b;

		const uint16_t rgb565 = PackRgb565(c.r, c.g, c.b);
		const uint16_t dim565 = PackRgb565(static_cast<uint8_t>(c.r >> CtrDimShift),
		    static_cast<uint8_t>(c.g >> CtrDimShift),
		    static_cast<uint8_t>(c.b >> CtrDimShift));
		bottomPalette[i].rgb565 = rgb565;
		bottomPalette[i].dimRgb565 = dim565;
		paletteRgb565[i] = rgb565;
		paletteDimRgb565[i] = dim565;

		bottomPalette[i].rgba8 = (static_cast<uint32_t>(c.r) << 24) | (static_cast<uint32_t>(c.g) << 16)
		    | (static_cast<uint32_t>(c.b) << 8) | 0xFF;
		paletteRedBlue[i] = static_cast<uint32_t>(c.r) | (static_cast<uint32_t>(c.b) << 16);
		paletteGreen[i] = c.g;
	}
	paletteInitialized = true;
	bottomDirtyBuffers = 2;
}

void CTR_BlitBottomScreen(const uint8_t *srcPixels, int srcPitch, int srcX, int srcY, int width, int height)
{
	if (srcPixels == nullptr || !paletteInitialized)
		return;

	u16 fbW = 0, fbH = 0;
	u8 *fb = gfxGetFramebuffer(GFX_BOTTOM, GFX_LEFT, &fbW, &fbH);
	if (fb == nullptr)
		return;

	const GSPGPU_FramebufferFormat format = gfxGetScreenFormat(GFX_BOTTOM);
	const int blitW = std::min(width, 320);
	const int blitH = std::min(height, 240);

	if (format == GSP_RGB565_OES) {
		u16 *fb16 = reinterpret_cast<u16 *>(fb);
		for (int y = 0; y < blitH; ++y) {
			const uint8_t *srcRow = srcPixels + (srcY + y) * srcPitch + srcX;
			const int hw_x = 239 - y;
			for (int x = 0; x < blitW; ++x) {
				fb16[x * 240 + hw_x] = paletteRgb565[srcRow[x]];
			}
		}
	} else if (format == GSP_BGR8_OES) {
		for (int y = 0; y < blitH; ++y) {
			const uint8_t *srcRow = srcPixels + (srcY + y) * srcPitch + srcX;
			const int hw_x = 239 - y;
			for (int x = 0; x < blitW; ++x) {
				const size_t offset = (static_cast<size_t>(x) * 240 + hw_x) * 3;
				const CTRPaletteEntry &entry = bottomPalette[srcRow[x]];
				fb[offset + 0] = entry.b;
				fb[offset + 1] = entry.g;
				fb[offset + 2] = entry.r;
			}
		}
	} else {
		u32 *fb32 = reinterpret_cast<u32 *>(fb);
		for (int y = 0; y < blitH; ++y) {
			const uint8_t *srcRow = srcPixels + (srcY + y) * srcPitch + srcX;
			const int hw_x = 239 - y;
			for (int x = 0; x < blitW; ++x) {
				fb32[x * 240 + hw_x] = bottomPalette[srcRow[x]].rgba8;
			}
		}
	}
}

void CTR_PresentBottomScreen()
{
	gfxFlushBuffers();
}

void CTR_ClearBottomScreen()
{
	u16 fbW = 0, fbH = 0;
	u8 *fb = gfxGetFramebuffer(GFX_BOTTOM, GFX_LEFT, &fbW, &fbH);
	if (fb == nullptr)
		return;

	const GSPGPU_FramebufferFormat format = gfxGetScreenFormat(GFX_BOTTOM);
	const size_t bytesPerPixel = (format == GSP_RGB565_OES) ? 2 : ((format == GSP_BGR8_OES) ? 3 : 4);
	const size_t size = 320 * 240 * bytesPerPixel;
	memset(fb, 0, size);
	gfxFlushBuffers();
	bottomDirtyBuffers = 2;
}

namespace {

// Tiled 16x16 rotation keeps source cache lines hot in L1 across adjacent columns
// and writes 2 vertical pixels per 32-bit store in GSP_RGB565_OES.
template <int Width>
void BlitFramebufferRgb565Tiled(uint8_t *framebuffer, const uint8_t *source, int pitch, const uint16_t *cols)
{
	uint16_t tile[16][16];
	auto *fb32 = reinterpret_cast<uint32_t *>(framebuffer);
	for (int x0 = 0; x0 < Width; x0 += 16) {
		const int tileW = std::min(16, Width - x0);
		for (int y0 = 0; y0 < 240; y0 += 16) {
			const int yEnd = y0 + 16;
			for (int ty = 0; ty < 16; ++ty) {
				const uint8_t *row = source + (239 - (y0 + ty)) * pitch;
				for (int tx = 0; tx < tileW; ++tx)
					tile[tx][ty] = paletteRgb565[row[cols[x0 + tx]]];
			}
			for (int tx = 0; tx < tileW; ++tx) {
				uint32_t *dst32 = fb32 + (x0 + tx) * 120 + (y0 >> 1);
				const uint16_t *colTile = tile[tx];
				for (int ty = 0; ty < 16; ty += 2) {
					*dst32++ = static_cast<uint32_t>(colTile[ty]) | (static_cast<uint32_t>(colTile[ty + 1]) << 16);
				}
			}
			(void)yEnd;
		}
	}
}

void BlitNativeBottomRgb565Tiled(uint8_t *framebuffer, const uint8_t *source, int pitch)
{
	uint16_t tile[16][16];
	auto *fb32 = reinterpret_cast<uint32_t *>(framebuffer);
	for (int x0 = 0; x0 < 320; x0 += 16) {
		for (int y0 = 0; y0 < 240; y0 += 16) {
			for (int ty = 0; ty < 16; ++ty) {
				const uint8_t *row = source + (239 - (y0 + ty)) * pitch + x0;
				for (int tx = 0; tx < 16; ++tx)
					tile[tx][ty] = paletteRgb565[row[tx]];
			}
			for (int tx = 0; tx < 16; ++tx) {
				uint32_t *dst32 = fb32 + (x0 + tx) * 120 + (y0 >> 1);
				const uint16_t *colTile = tile[tx];
				for (int ty = 0; ty < 16; ty += 2) {
					*dst32++ = static_cast<uint32_t>(colTile[ty]) | (static_cast<uint32_t>(colTile[ty + 1]) << 16);
				}
			}
		}
	}
}

/** Averages each channel of two RGB565 pixels at once. */
constexpr uint32_t AverageRgb565x2(uint32_t a, uint32_t b)
{
	return (a & b) + (((a ^ b) & 0xF7DEF7DEU) >> 1);
}

constexpr int TopWideWidth = CtrScreenWidth * 2;

/**
 * @brief Top screen without a camera view: menus, movies and opaque 400x240 panels.
 *
 * These are drawn for 400 columns, so each one fills two columns of the wide screen.
 */
void BlitTopNative(uint16_t *framebuffer, const uint8_t *ui, int uiPitch, const uint8_t *panel, int panelPitch)
{
	uint16_t tile[16][16];
	auto *fb32 = reinterpret_cast<uint32_t *>(framebuffer);
	for (int x0 = 0; x0 < CtrScreenWidth; x0 += 16) {
		for (int y0 = 0; y0 < CtrScreenHeight; y0 += 16) {
			for (int ty = 0; ty < 16; ++ty) {
				const int srcY = CtrScreenHeight - 1 - (y0 + ty);
				const uint8_t *uiRow = ui + srcY * uiPitch;
				const uint8_t *panelRow = panel != nullptr ? panel + srcY * panelPitch + x0 : nullptr;
				for (int tx = 0; tx < 16; ++tx) {
					const uint8_t index = uiRow[TopNativeCols[x0 + tx]];
					if (panelRow != nullptr && index == CtrWorldKeyIndex)
						tile[tx][ty] = paletteRgb565[panelRow[tx]];
					else if (panelRow != nullptr && index == CtrWorldDimKeyIndex)
						tile[tx][ty] = paletteDimRgb565[panelRow[tx]];
					else
						tile[tx][ty] = paletteRgb565[index];
				}
			}
			for (int tx = 0; tx < 16; ++tx) {
				uint32_t *dst = fb32 + (x0 + tx) * CtrScreenHeight + (y0 >> 1);
				const uint16_t *colTile = tile[tx];
				for (int ty = 0; ty < 16; ty += 2, ++dst) {
					const uint32_t pixels = static_cast<uint32_t>(colTile[ty]) | (static_cast<uint32_t>(colTile[ty + 1]) << 16);
					dst[0] = pixels;
					dst[CtrScreenHeight / 2] = pixels; // next column
				}
			}
		}
	}
}

/**
 * @brief Top screen with the camera view: 534x320 world pixels on 800x240 screen pixels.
 *
 * 2 world columns cover 3 screen columns and 4 world rows cover 3 screen rows,
 * so each screen pixel is the exact average of the world area below it. No
 * world pixel is dropped or repeated, which is what makes sprites look jagged.
 * The UI layer goes on top at its native 400 columns.
 */
void BlitTopCamera(uint16_t *framebuffer, const uint8_t *ui, int uiPitch, const uint8_t *world, int worldPitch)
{
	constexpr int TileSize = 24;     // screen columns and rows
	constexpr int TileWorldRows = 32;
	static_assert(CtrWorldHeight() * TileSize == CtrScreenHeight * TileWorldRows);
	static_assert((TopWideWidth * 2 + 2) / 3 == CtrWorldWidth());
	uint32_t pairs[TileSize]; // two neighbouring world columns, 16 bits each
	for (int y0 = 0; y0 < CtrScreenHeight; y0 += TileSize) {
		const uint8_t *worldBand = world + (y0 / TileSize) * TileWorldRows * worldPitch;
		const int fbRow = CtrScreenHeight - TileSize - y0; // columns are stored bottom to top
		for (int x0 = 0; x0 < TopWideWidth; x0 += TileSize) {
			const int tileWidth = std::min(TileSize, TopWideWidth - x0);
			for (int x = 0; x < tileWidth; x += 3) {
				const uint8_t *src = worldBand + (x0 + x) / 3 * 2;
				for (int y = 0; y < TileSize; y += 3) {
					uint32_t rows[4];
					for (uint32_t &row : rows) {
						row = static_cast<uint32_t>(paletteRgb565[src[0]]) | (static_cast<uint32_t>(paletteRgb565[src[1]]) << 16);
						src += worldPitch;
					}
					pairs[y] = AverageRgb565x2(rows[0], AverageRgb565x2(rows[0], rows[1]));
					pairs[y + 1] = AverageRgb565x2(rows[1], rows[2]);
					pairs[y + 2] = AverageRgb565x2(rows[3], AverageRgb565x2(rows[3], rows[2]));
				}
				uint32_t *dst = reinterpret_cast<uint32_t *>(framebuffer + (x0 + x) * CtrScreenHeight + fbRow);
				const bool lastColumnVisible = x + 2 < tileWidth;
				for (int y = TileSize - 1; y > 0; y -= 2, ++dst) {
					const uint32_t left = (pairs[y] & 0xFFFF) | (pairs[y - 1] << 16);
					const uint32_t right = (pairs[y] >> 16) | (pairs[y - 1] & 0xFFFF0000U);
					dst[0] = left;
					dst[CtrScreenHeight / 2] = AverageRgb565x2(left, right);
					if (lastColumnVisible)
						dst[CtrScreenHeight] = right;
				}
			}
			for (int y = 0; y < TileSize; ++y) {
				const uint8_t *uiRow = ui + (y0 + y) * uiPitch;
				uint16_t *dst = framebuffer + x0 * CtrScreenHeight + (CtrScreenHeight - 1 - y0 - y);
				for (int x = 0; x < tileWidth; x += 2, dst += 2 * CtrScreenHeight) {
					const uint8_t index = uiRow[TopNativeCols[(x0 + x) / 2]];
					if (index == CtrWorldKeyIndex)
						continue;
					if (index == CtrWorldDimKeyIndex) {
						dst[0] = (dst[0] >> 1) & 0x7BEF;
						dst[CtrScreenHeight] = (dst[CtrScreenHeight] >> 1) & 0x7BEF;
					} else {
						dst[0] = dst[CtrScreenHeight] = paletteRgb565[index];
					}
				}
			}
		}
	}
}

/** @brief Top screen with an opaque page of 800x240 pixels. */
void BlitTopWide(uint16_t *framebuffer, const uint8_t *page, int pitch)
{
	constexpr int TileSize = 16;
	uint16_t tile[TileSize][TileSize];
	auto *fb32 = reinterpret_cast<uint32_t *>(framebuffer);
	for (int x0 = 0; x0 < TopWideWidth; x0 += TileSize) {
		for (int y0 = 0; y0 < CtrScreenHeight; y0 += TileSize) {
			for (int ty = 0; ty < TileSize; ++ty) {
				const uint8_t *row = page + (CtrScreenHeight - 1 - (y0 + ty)) * pitch + x0;
				for (int tx = 0; tx < TileSize; ++tx)
					tile[tx][ty] = paletteRgb565[row[tx]];
			}
			for (int tx = 0; tx < TileSize; ++tx) {
				uint32_t *dst = fb32 + (x0 + tx) * (CtrScreenHeight / 2) + (y0 >> 1);
				for (int ty = 0; ty < TileSize; ty += 2)
					*dst++ = static_cast<uint32_t>(tile[tx][ty]) | (static_cast<uint32_t>(tile[tx][ty + 1]) << 16);
			}
		}
	}
}

/** Waits until the last swapped frame is on the screen, so its old buffer is free to draw on. */
void WaitForFlip(gfxScreen_t screen)
{
	// Bounded: without GPU access (HOME Menu, sleep) no flip ever completes.
	for (int i = 0; i < 100 && gspIsPresentPending(screen == GFX_TOP ? GSP_SCREEN_TOP : GSP_SCREEN_BOTTOM); ++i)
		svcSleepThread(250 * 1000);
}

struct TopFrame {
	const uint8_t *ui;
	int uiPitch;
	const uint8_t *world; // null for a plain UI frame
	int worldPitch;
	bool worldIsPanel;
	bool worldIsWide;
};

void DrawTopFrame(const TopFrame &frame)
{
	WaitForFlip(GFX_TOP);
	auto *framebuffer = reinterpret_cast<uint16_t *>(gfxGetFramebuffer(GFX_TOP, GFX_LEFT, nullptr, nullptr));
	if (framebuffer == nullptr)
		return;
	if (frame.world != nullptr && frame.worldIsWide)
		BlitTopWide(framebuffer, frame.world, frame.worldPitch);
	else if (frame.world != nullptr && !frame.worldIsPanel)
		BlitTopCamera(framebuffer, frame.ui, frame.uiPitch, frame.world, frame.worldPitch);
	else
		BlitTopNative(framebuffer, frame.ui, frame.uiPitch, frame.world, frame.worldPitch);
	GSPGPU_FlushDataCache(framebuffer, static_cast<u32>(TopWideWidth * CtrScreenHeight * sizeof(uint16_t)));
	gfxScreenSwapBuffers(GFX_TOP, false);
}

// New 3DS: a worker on the third core converts a copy of the frame while the
// game draws the next one. Other models do the same work on the game thread.
enum class TopWorkerState : uint8_t { NotStarted, Running, Unavailable };
TopWorkerState topWorkerState = TopWorkerState::NotStarted;
bool topBusy = false; // game thread only
Thread topWorker = nullptr;
std::atomic_bool topWorkerStop { false };
LightEvent topStart;
LightEvent topDone;
TopFrame topFrame;
uint8_t topUiCopy[640 * CtrScreenHeight];
uint8_t topWorldCopy[std::max(CtrWorldWidth() * CtrWorldHeight(), TopWideWidth * CtrScreenHeight)];

void TopWorkerMain(void *)
{
	while (true) {
		LightEvent_Wait(&topStart);
		if (topWorkerStop.load(std::memory_order_acquire))
			return;
		DrawTopFrame(topFrame);
		LightEvent_Signal(&topDone);
	}
}

void WaitTopIdle()
{
	if (!topBusy)
		return;
	LightEvent_Wait(&topDone);
	topBusy = false;
}

bool StartTopWorker()
{
	if (topWorkerState == TopWorkerState::NotStarted) {
		topWorkerState = TopWorkerState::Unavailable;
		bool isNew3ds = false;
		if (R_SUCCEEDED(APT_CheckNew3DS(&isNew3ds)) && isNew3ds) {
			LightEvent_Init(&topStart, RESET_ONESHOT);
			LightEvent_Init(&topDone, RESET_ONESHOT);
			topWorkerStop.store(false, std::memory_order_release);
			topWorker = threadCreate(TopWorkerMain, nullptr, 16 * 1024, 0x18, 2, false);
			if (topWorker != nullptr) {
				topWorkerState = TopWorkerState::Running;
				static const int registered = atexit(CTR_StopFramePresenter);
				(void)registered;
			}
		}
	}
	return topWorkerState == TopWorkerState::Running;
}

void CopyRows(uint8_t *dst, const uint8_t *src, int pitch, int width, int height)
{
	if (pitch == width) {
		std::memcpy(dst, src, static_cast<size_t>(width) * height);
		return;
	}
	for (int y = 0; y < height; ++y)
		std::memcpy(dst + y * width, src + y * pitch, width);
}

void PresentTopFrame(const TopFrame &frame)
{
	WaitTopIdle();
	if (!StartTopWorker()) {
		DrawTopFrame(frame);
		return;
	}
	CopyRows(topUiCopy, frame.ui, frame.uiPitch, 640, CtrScreenHeight);
	topFrame = frame;
	topFrame.ui = topUiCopy;
	topFrame.uiPitch = 640;
	if (frame.world != nullptr) {
		const int width = frame.worldIsWide ? TopWideWidth : frame.worldIsPanel ? CtrScreenWidth : CtrWorldWidth();
		CopyRows(topWorldCopy, frame.world, frame.worldPitch, width, frame.worldIsPanel || frame.worldIsWide ? CtrScreenHeight : CtrWorldHeight());
		topFrame.world = topWorldCopy;
		topFrame.worldPitch = width;
	}
	topBusy = true;
	LightEvent_Signal(&topStart);
}

template <int Width, GSPGPU_FramebufferFormat Format>
void BlitFramebuffer(uint8_t *framebuffer, const uint8_t *source, int pitch)
{
	if constexpr (Format == GSP_RGB565_OES) {
		const uint16_t *cols = Width == 400 ? TopNativeCols.data() : BottomNativeCols.data();
		BlitFramebufferRgb565Tiled<Width>(framebuffer, source, pitch, cols);
		return;
	}
	constexpr int BytesPerPixel = Format == GSP_BGR8_OES ? 3 : 4;
	const uint16_t *cols = Width == 400 ? TopNativeCols.data() : BottomNativeCols.data();
	for (int x = 0; x < Width; ++x) {
		const uint8_t *src = source + cols[x] + 239 * pitch;
		uint8_t *dst = framebuffer + x * 240 * BytesPerPixel;
		for (int y = 0; y < 239; ++y, dst += BytesPerPixel, src -= pitch) {
			const CTRPaletteEntry &color = bottomPalette[*src];
			if constexpr (Format == GSP_BGR8_OES) {
				dst[0] = color.b;
				dst[1] = color.g;
				dst[2] = color.r;
			} else {
				*reinterpret_cast<uint32_t *>(dst) = color.rgba8;
			}
		}
		const CTRPaletteEntry &color = bottomPalette[*src];
		if constexpr (Format == GSP_BGR8_OES) {
			dst[0] = color.b;
			dst[1] = color.g;
			dst[2] = color.r;
		} else {
			*reinterpret_cast<uint32_t *>(dst) = color.rgba8;
		}
	}
}

template <int Width>
void BlitFramebuffer(uint8_t *framebuffer, GSPGPU_FramebufferFormat format, const uint8_t *source, int pitch)
{
	switch (format) {
	case GSP_RGB565_OES: BlitFramebuffer<Width, GSP_RGB565_OES>(framebuffer, source, pitch); break;
	case GSP_BGR8_OES: BlitFramebuffer<Width, GSP_BGR8_OES>(framebuffer, source, pitch); break;
	case GSP_RGBA8_OES: BlitFramebuffer<Width, GSP_RGBA8_OES>(framebuffer, source, pitch); break;
	default: break;
	}
}

template <GSPGPU_FramebufferFormat Format>
inline void StoreColor(uint8_t *dst, uint32_t r, uint32_t g, uint32_t b)
{
	if constexpr (Format == GSP_RGB565_OES) {
		*reinterpret_cast<uint16_t *>(dst) = static_cast<uint16_t>(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
	} else if constexpr (Format == GSP_BGR8_OES) {
		dst[0] = static_cast<uint8_t>(b);
		dst[1] = static_cast<uint8_t>(g);
		dst[2] = static_cast<uint8_t>(r);
	} else {
		*reinterpret_cast<uint32_t *>(dst) = (r << 24) | (g << 16) | (b << 8) | 0xFF;
	}
}

template <GSPGPU_FramebufferFormat Format>
inline void StorePaletteColor(uint8_t *dst, uint8_t index)
{
	if constexpr (Format == GSP_RGB565_OES) {
		*reinterpret_cast<uint16_t *>(dst) = paletteRgb565[index];
	} else if constexpr (Format == GSP_BGR8_OES) {
		const CTRPaletteEntry &color = bottomPalette[index];
		dst[0] = color.b;
		dst[1] = color.g;
		dst[2] = color.r;
	} else {
		*reinterpret_cast<uint32_t *>(dst) = bottomPalette[index].rgba8;
	}
}

// Column-major HUD overlay with fast paths for opaque pixels (e.g., XP bar).
template <GSPGPU_FramebufferFormat Format>
void BlitHudOverlay(uint8_t *framebuffer, const CtrHudOverlay &overlay)
{
	constexpr int BytesPerPixel = Format == GSP_BGR8_OES ? 3 : Format == GSP_RGB565_OES ? 2 : 4;
	const auto pixel = [&](int x, int y) { return framebuffer + (x * 240 + (239 - y)) * BytesPerPixel; };
	const auto blend = [&](uint8_t *dst, const uint8_t *rgba) {
		const uint32_t alpha = overlay.opacity == 255 ? rgba[3] : (rgba[3] * overlay.opacity / 255);
		if (alpha == 0) return;
		if (alpha == 255) {
			StoreColor<Format>(dst, rgba[0], rgba[1], rgba[2]);
			return;
		}
		uint32_t r, g, b;
		if constexpr (Format == GSP_RGB565_OES) {
			const auto color = *reinterpret_cast<uint16_t *>(dst);
			r = ((color >> 11) & 31) * 255 / 31;
			g = ((color >> 5) & 63) * 255 / 63;
			b = (color & 31) * 255 / 31;
		} else if constexpr (Format == GSP_BGR8_OES) {
			r = dst[2]; g = dst[1]; b = dst[0];
		} else {
			const auto color = *reinterpret_cast<uint32_t *>(dst);
			r = color >> 24; g = (color >> 16) & 255; b = (color >> 8) & 255;
		}
		const uint32_t a256 = alpha + (alpha >> 7);
		const uint32_t inv = 256 - a256;
		StoreColor<Format>(dst,
		    (rgba[0] * a256 + r * inv) >> 8,
		    (rgba[1] * a256 + g * inv) >> 8,
		    (rgba[2] * a256 + b * inv) >> 8);
	};
	const uint8_t experience[] = { 0xC1, 0x7A, 0x00, 255 };
	const int xpWidth = std::clamp(overlay.experiencePixels, 0, CtrBottomExperienceBar.size.width);
	const int xpStartY = CtrBottomExperienceBar.position.y;
	const int xpEndY = xpStartY + CtrBottomExperienceBar.size.height;
	for (int x = 0; x < xpWidth; ++x) {
		uint8_t *dst = pixel(CtrBottomExperienceBar.position.x + x, xpEndY - 1);
		for (int y = xpEndY - 1; y >= xpStartY; --y, dst += BytesPerPixel)
			blend(dst, experience);
	}
	for (int slot = 0; slot < 4; ++slot) {
		if (overlay.badges[slot] == nullptr) continue;
		const Point pos = CtrHudBadgePositions[slot];
		for (int x = 0; x < CtrHudBadgeSize; ++x) {
			uint8_t *dst = pixel(pos.x + x, pos.y + CtrHudBadgeSize - 1);
			for (int y = CtrHudBadgeSize - 1; y >= 0; --y, dst += BytesPerPixel) {
				blend(dst, overlay.badges[slot] + (y * CtrHudBadgeSize + x) * 4);
			}
		}
	}
}

bool HudOverlayDiffers(const CtrHudOverlay &a, const CtrHudOverlay &b)
{
	if (a.visible != b.visible || a.experiencePixels != b.experiencePixels || a.opacity != b.opacity)
		return true;
	for (int i = 0; i < 4; ++i) {
		if (a.badges[i] != b.badges[i])
			return true;
	}
	return false;
}

} // namespace

void CTR_SetWorldFrame(const CtrWorldFrame &frame)
{
	if (frame.pixels == nullptr) {
		worldFramePending = false;
		bottomFramePending = false;
		lastBottomFrameValid = false;
		return;
	}
	if (frame.pitch < (frame.isWide ? TopWideWidth : frame.isPanel ? CtrScreenWidth : CtrWorldWidth()))
		return;
	worldFrame = frame;
	worldFramePending = true;
}

void CTR_SetBottomFrame(const CtrBottomFrame &frame)
{
	if (frame.pixels == nullptr || frame.pitch < 320) {
		bottomFramePending = false;
		lastBottomFrameValid = false;
		return;
	}
	bottomFrame = frame;
	bottomFramePending = true;
	lastBottomFrameValid = true;
}

void CTR_RepeatBottomFrame()
{
	if (lastBottomFrameValid) {
		bottomFrame.dirty = false;
		bottomFramePending = true;
	}
}

void CTR_ConfigureFramePresenter(bool dualScreen)
{
	WaitTopIdle();
	// SDL_SetVideoMode has joined the old renderer thread and deleted its
	// targets. The new worker is idle until SDL_Flip signals it.
	nativeDualScreenMode = dualScreen;
	nativePresenterSynchronized = false;
	screensConfigured = false;
	bottomDirtyBuffers = 2;
	gfxSet3D(false);
	// Synchronize on the first present when GPU access is available. A failed
	// initial attempt must never hand the keyed UI canvas to SDL's GPU renderer.
	worldFramePending = false;
	bottomFramePending = false;
	lastBottomFrameValid = false;
}

void CTR_SetHudOverlay(const CtrHudOverlay &overlay)
{
	if (HudOverlayDiffers(hudOverlay, overlay))
		bottomDirtyBuffers = 2;
	hudOverlay = overlay;
}

void CTR_WaitFramePresenter()
{
	WaitTopIdle();
}

void CTR_StopFramePresenter()
{
	WaitTopIdle();
	if (topWorker == nullptr)
		return;
	topWorkerStop.store(true, std::memory_order_release);
	LightEvent_Signal(&topStart);
	threadJoin(topWorker, U64_MAX);
	threadFree(topWorker);
	topWorker = nullptr;
	topWorkerState = TopWorkerState::NotStarted;
}

void CTR_InvalidateFramePresenter()
{
	WaitTopIdle();
	nativePresenterSynchronized = false;
	screensConfigured = false;
	bottomDirtyBuffers = 2;
	worldFramePending = false;
	bottomFramePending = false;
	lastBottomFrameValid = false;
	worldFrame = {};
	bottomFrame = {};
}

bool CTR_PresentFrame(const SDL_Surface *surface)
{
	// The world and bottom frame are for this present only.
	const bool hasWorld = worldFramePending;
	worldFramePending = false;
	const bool hasBottom = bottomFramePending;
	bottomFramePending = false;

	if (!gspHasGpuRight())
		return true;
	// Initial palette setup can precede the first UI frame. Keep SDL
	// inactive until it is ready, rather than waking its GPU worker.
	if (nativeDualScreenMode && !paletteInitialized)
		return true;
	if (!nativeDualScreenMode || surface == nullptr || surface->pixels == nullptr || surface->format == nullptr
	    || surface->format->BitsPerPixel != 8 || surface->w != 640 || surface->h != 480
	    || surface->pitch < surface->w || !paletteInitialized) {
		// Citro3D's regular SDL path presents a flat frame in this case.
		WaitTopIdle();
		if (screensConfigured) {
			gfxSetScreenFormat(GFX_TOP, GSP_BGR8_OES);
			gfxSetScreenFormat(GFX_BOTTOM, GSP_BGR8_OES);
			screensConfigured = false;
		}
		gfxSetWide(false);
		gfxSet3D(false);
		nativePresenterSynchronized = false;
		return false;
	}
	if (!nativePresenterSynchronized) {
		if (!C3D_FrameBegin(C3D_FRAME_NONBLOCK))
			return true; // Keep SDL idle and retry when GPU access is restored.
		C3D_FrameEnd(GX_CMDLIST_FLUSH);
		nativePresenterSynchronized = true;
	}
	if (!screensConfigured) {
		WaitTopIdle();
		gfxSet3D(false); // also leaves wide mode, so it goes first
		gfxSetWide(true);
		if (gfxGetScreenFormat(GFX_TOP) != GSP_RGB565_OES)
			gfxSetScreenFormat(GFX_TOP, GSP_RGB565_OES);
		if (gfxGetScreenFormat(GFX_BOTTOM) != GSP_RGB565_OES)
			gfxSetScreenFormat(GFX_BOTTOM, GSP_RGB565_OES);
		screensConfigured = true;
		bottomDirtyBuffers = 2;
	}

	const GSPGPU_FramebufferFormat bottomFormat = gfxGetScreenFormat(GFX_BOTTOM);
	if (bottomFormat != GSP_BGR8_OES && bottomFormat != GSP_RGB565_OES && bottomFormat != GSP_RGBA8_OES)
		return false;

	const uint8_t *srcPixels = static_cast<const uint8_t *>(surface->pixels);
	const int srcPitch = surface->pitch;
	PresentTopFrame({ srcPixels, srcPitch, hasWorld ? worldFrame.pixels : nullptr, worldFrame.pitch, worldFrame.isPanel, worldFrame.isWide });

	if (!hasBottom || bottomFrame.dirty || hasWorld != lastHudHasWorld || HudOverlayDiffers(hudOverlay, lastPresentedHudOverlay)) {
		bottomDirtyBuffers = 2;
		lastHudHasWorld = hasWorld;
		lastPresentedHudOverlay = hudOverlay;
	}

	const bool updateBottom = bottomDirtyBuffers > 0;
	if (updateBottom) {
		WaitForFlip(GFX_BOTTOM);
		u8 *fbBottom = gfxGetFramebuffer(GFX_BOTTOM, GFX_LEFT, nullptr, nullptr);
		if (fbBottom == nullptr)
			return false;
		if (hasBottom && bottomFormat == GSP_RGB565_OES) {
			BlitNativeBottomRgb565Tiled(fbBottom, bottomFrame.pixels, bottomFrame.pitch);
		} else if (hasBottom) {
			CTR_BlitBottomScreen(bottomFrame.pixels, bottomFrame.pitch, 0, 0, 320, 240);
		} else {
			BlitFramebuffer<320>(fbBottom, bottomFormat, srcPixels + 240 * srcPitch, srcPitch);
		}
		if (hasWorld && hudOverlay.visible) {
			switch (bottomFormat) {
			case GSP_RGB565_OES: BlitHudOverlay<GSP_RGB565_OES>(fbBottom, hudOverlay); break;
			case GSP_BGR8_OES: BlitHudOverlay<GSP_BGR8_OES>(fbBottom, hudOverlay); break;
			case GSP_RGBA8_OES: BlitHudOverlay<GSP_RGBA8_OES>(fbBottom, hudOverlay); break;
			default: break;
			}
		}
		const size_t botBpp = bottomFormat == GSP_RGB565_OES ? 2 : (bottomFormat == GSP_BGR8_OES ? 3 : 4);
		GSPGPU_FlushDataCache(fbBottom, static_cast<u32>(320 * 240 * botBpp));
		--bottomDirtyBuffers;
	}

	// A swap only takes effect at the next VBlank. WaitForFlip keeps the next
	// frame from drawing on the buffer that is still being displayed.
	if (updateBottom)
		gfxScreenSwapBuffers(GFX_BOTTOM, false);
	return true;
}

} // namespace devilution
