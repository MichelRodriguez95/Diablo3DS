#include "DiabloUI/manual.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <string>
#include <vector>

#ifdef USE_SDL3
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_timer.h>
#else
#include <SDL.h>
#endif

#include <zlib.h>

#include "DiabloUI/diabloui.h"
#include "controls/controller_motion.h"
#include "controls/input.h"
#include "controls/menu_controls.h"
#include "engine/assets.hpp"
#include "engine/load_cel.hpp"
#include "engine/load_file.hpp"
#include "engine/palette.h"
#include "engine/point.hpp"
#include "engine/render/clx_render.hpp"
#include "engine/surface.hpp"
#include "utils/log.hpp"
#include "utils/sdl_compat.h"
#include "utils/str_cat.hpp"
#include "utils/ui_fwd.h"

#ifdef __3DS__
#include "platform/ctr/display.hpp"
#endif

namespace devilution {
namespace {

// The strip is as wide as the top screen in its 800x240 mode.
constexpr int StripWidth = 800;
constexpr int ViewHeight = 240;
constexpr int ChunkRows = 80;
constexpr int PaperWidth = 400;
constexpr int PaperHeight = 480;
constexpr size_t ChunkBytes = static_cast<size_t>(StripWidth) * ChunkRows;

// Lower screen: preview at half size, then the list of chapters.
constexpr int BottomWidth = 320;
constexpr int PreviewWidth = 200;
constexpr int PreviewSpan = ViewHeight * 2;
constexpr int PreviewChunkRows = ChunkRows / 2;
constexpr int PanelX = PreviewWidth + 5;
constexpr int LabelWidth = 112;
constexpr int LabelHeight = 18;
constexpr int LabelTitle = 0;
constexpr int LabelShoulders = 1;
constexpr int LabelBack = 2;
constexpr int FixedLabels = 3;
constexpr int ListY = 26;
constexpr int ListRowHeight = 19;
constexpr int ListRows = 9;
constexpr int ShouldersY = 200;
constexpr int BackY = 220;

// Palette made by the typesetting script: 16 inks x 8 paper tones, then two text ramps and the cover colors.
constexpr uint8_t PanelRamp = 128;
constexpr uint8_t SelectedRamp = 144;
constexpr size_t FirstPictureColor = 160;
constexpr size_t NumPictureColors = 96;

// Pictures come from the player's own game files: the loading screens, 640x480.
constexpr int PictureWidth = 640;
constexpr int PictureHeight = 480;
/** The part without the frame of the loading bar. */
constexpr int PictureCrop = 400;
constexpr int PictureRows = PictureCrop / 2;
constexpr size_t MaxPictures = 16;

uint32_t ReadLE32(const uint8_t *data)
{
	return static_cast<uint32_t>(data[0]) | (static_cast<uint32_t>(data[1]) << 8) | (static_cast<uint32_t>(data[2]) << 16) | (static_cast<uint32_t>(data[3]) << 24);
}

uint16_t ReadLE16(const uint8_t *data)
{
	return static_cast<uint16_t>(data[0] | (data[1] << 8));
}

class ManualReader {
public:
	bool Load(std::string_view path, int position)
	{
		file_ = OpenAsset(path);
		if (!file_.ok())
			return false;
		std::array<uint8_t, 20> header;
		if (!file_.read(header.data(), header.size()) || (std::memcmp(header.data(), "MAN1", 4) != 0 && std::memcmp(header.data(), "MAN2", 4) != 0))
			return false;
		rows_ = static_cast<int>(ReadLE32(&header[4]));
		const size_t numChunks = ReadLE16(&header[8]);
		const size_t numChapters = ReadLE16(&header[10]);
		const uint32_t paperBytes = ReadLE32(&header[12]);
		const uint32_t labelBytes = ReadLE32(&header[16]);
		if (rows_ < PreviewSpan || static_cast<size_t>(rows_) != numChunks * ChunkRows || paperBytes > 1024 * 1024 || labelBytes > 1024 * 1024)
			return false;

		if (!file_.read(colors_.data(), colors_.size()))
			return false;
		std::vector<uint8_t> table((numChapters + numChunks) * 4);
		if (!file_.read(table.data(), table.size()))
			return false;
		for (size_t i = 0; i < numChapters; i++)
			chapters_.push_back(static_cast<int>(ReadLE32(&table[i * 4])));
		uint32_t offset = static_cast<uint32_t>(header.size() + colors_.size() + table.size()) + paperBytes + labelBytes;
		paper_.resize(static_cast<size_t>(PaperWidth) * PaperHeight);
		labels_.resize((numChapters + FixedLabels) * LabelWidth * LabelHeight);
		if (!Inflate(paperBytes, paper_.data(), paper_.size()) || !Inflate(labelBytes, labels_.data(), labels_.size()))
			return false;
		if (header[3] == '2' && !ReadPictures(offset))
			return false;
		offsets_.push_back(offset);
		for (size_t i = 0; i < numChunks; i++) {
			offset += ReadLE32(&table[(numChapters + i) * 4]);
			offsets_.push_back(offset);
		}
		LoadPictures();
		for (Chunk &chunk : cache_) {
			chunk.pixels.resize(ChunkBytes);
			chunk.preview.resize(static_cast<size_t>(PreviewWidth) * PreviewChunkRows);
		}
		view_.resize(static_cast<size_t>(StripWidth) * ViewHeight);
		scroll_ = ClampScroll(position);
		return true;
	}

	int Run()
	{
		for (size_t i = 0; i < 256; i++) {
			logical_palette[i].r = colors_[i * 3];
			logical_palette[i].g = colors_[i * 3 + 1];
			logical_palette[i].b = colors_[i * 3 + 2];
		}
		UpdateSystemPalette(logical_palette);
#ifdef __3DS__
		CTR_SetHudOverlay({});
#endif
		uint32_t last = SDL_GetTicks();
		while (!done_) {
			const uint32_t now = SDL_GetTicks();
			const float seconds = std::min<uint32_t>(now - last, 50) / 1000.0F;
			last = now;
			HandleEvents();
			Move(seconds);
			Draw();
			UiFadeIn();
		}
#ifdef __3DS__
		CTR_SetWorldFrame({});
#endif
		return static_cast<int>(scroll_);
	}

private:
	struct Chunk {
		int index = -1;
		uint32_t used = 0;
		std::vector<uint8_t> pixels;
		std::vector<uint8_t> preview;
	};

	struct Picture {
		int row;
		int x;
		/** First line of the part that is shown. */
		int top;
		std::string path;
		std::vector<uint8_t> pixels;
		std::array<uint8_t, 768> colors;
	};

	/** A group of similar colors, for MakePictureColors(). */
	struct ColorBox {
		size_t begin;
		size_t end;
		int channel;
		uint32_t weight;
	};

	bool ReadPictures(uint32_t &offset)
	{
		std::array<uint8_t, 4> count;
		if (!file_.read(count.data(), count.size()))
			return false;
		const size_t numPictures = ReadLE32(count.data());
		if (numPictures > MaxPictures)
			return false;
		std::vector<uint8_t> table(numPictures * 32);
		if (!table.empty() && !file_.read(table.data(), table.size()))
			return false;
		for (size_t i = 0; i < numPictures; i++) {
			const uint8_t *entry = &table[i * 32];
			const int row = static_cast<int>(ReadLE32(entry));
			const int x = ReadLE16(entry + 4);
			if (row < 0 || row + PictureRows > rows_ || x + PictureWidth > StripWidth || ReadLE16(entry + 6) != PictureRows || entry[29] != 0 || ReadLE16(entry + 30) > PictureHeight - PictureCrop)
				return false;
			pictures_.push_back({ row, x, ReadLE16(entry + 30), reinterpret_cast<const char *>(entry + 8), {}, {} });
		}
		offset += static_cast<uint32_t>(count.size() + table.size());
		return true;
	}

	/** Reads the pictures that this copy of the game has. The strip has a note in the place of the others. */
	void LoadPictures()
	{
		if (pictures_.empty())
			return;
		OwnedSurface canvas { PictureWidth, PictureHeight };
		for (Picture &picture : pictures_) {
			if (!LoadFileInMemWithStatus(StrCat(picture.path, ".pal").c_str(), picture.colors.data(), picture.colors.size()).has_value())
				continue;
			const std::expected<OwnedClxSpriteList, std::string> cel = LoadCelWithStatus(picture.path.c_str(), PictureWidth);
			if (!cel.has_value())
				continue;
			const ClxSprite sprite = (*cel)[0];
			if (sprite.width() != PictureWidth || sprite.height() != PictureHeight)
				continue;
			ClxDraw(canvas, { 0, PictureHeight - 1 }, sprite);
			picture.pixels.resize(static_cast<size_t>(PictureWidth) * PictureCrop);
			for (int y = 0; y < PictureCrop; y++)
				std::memcpy(&picture.pixels[static_cast<size_t>(y) * PictureWidth], canvas.at(0, picture.top + y), PictureWidth);
		}
		MakePictureColors();

		// The page has half the rows of the picture: each pixel is the average of two.
		constexpr uint16_t Unknown = 0xFFFF;
		std::vector<uint16_t> nearest(32768, Unknown);
		for (Picture &picture : pictures_) {
			if (picture.pixels.empty())
				continue;
			uint8_t *out = picture.pixels.data();
			for (int y = 0; y < PictureCrop; y += 2) {
				const uint8_t *in = &picture.pixels[static_cast<size_t>(y) * PictureWidth];
				for (int x = 0; x < PictureWidth; x++, in++) {
					const uint8_t *a = &picture.colors[*in * size_t { 3 }];
					const uint8_t *b = &picture.colors[in[PictureWidth] * size_t { 3 }];
					// Ordered dithering hides the steps between colors.
					const int dither = ((x ^ (y / 2)) & 1) * 4 + (x & 1) * 2 - 3;
					size_t key = 0;
					for (int c = 0; c < 3; c++)
						key = key << 5 | static_cast<size_t>(std::clamp((a[c] + b[c]) / 2 + dither, 0, 255) >> 3);
					if (nearest[key] == Unknown)
						nearest[key] = NearestPictureColor(key);
					*out++ = static_cast<uint8_t>(nearest[key]);
				}
			}
			picture.pixels.resize(static_cast<size_t>(PictureWidth) * PictureRows);
			picture.pixels.shrink_to_fit();
		}
	}

	/** Chooses the 96 colors that all the pictures share (median cut). */
	void MakePictureColors()
	{
		std::vector<std::array<uint32_t, 4>> colors;
		for (const Picture &picture : pictures_) {
			std::array<uint32_t, 256> counts {};
			for (const uint8_t pixel : picture.pixels)
				counts[pixel]++;
			for (size_t i = 0; i < 256; i++) {
				if (counts[i] != 0)
					colors.push_back({ picture.colors[i * 3], picture.colors[i * 3 + 1], picture.colors[i * 3 + 2], counts[i] });
			}
		}
		if (colors.empty())
			return;

		const auto makeBox = [&colors](size_t begin, size_t end) {
			ColorBox box { begin, end, 0, 0 };
			uint32_t widest = 0;
			for (int c = 0; c < 3; c++) {
				uint32_t low = 255;
				uint32_t high = 0;
				for (size_t i = begin; i < end; i++) {
					low = std::min(low, colors[i][c]);
					high = std::max(high, colors[i][c]);
				}
				if (high - low > widest) {
					widest = high - low;
					box.channel = c;
				}
			}
			uint32_t pixels = 0;
			for (size_t i = begin; i < end; i++)
				pixels += colors[i][3];
			box.weight = static_cast<uint32_t>(static_cast<float>(widest) * std::sqrt(static_cast<float>(pixels)));
			return box;
		};
		std::vector<ColorBox> boxes { makeBox(0, colors.size()) };
		while (boxes.size() < NumPictureColors) {
			const auto box = std::max_element(boxes.begin(), boxes.end(), [](const ColorBox &a, const ColorBox &b) { return a.weight < b.weight; });
			if (box->weight == 0)
				break;
			const auto [begin, end, channel, weight] = *box;
			const int by = channel;
			std::sort(colors.begin() + static_cast<std::ptrdiff_t>(begin), colors.begin() + static_cast<std::ptrdiff_t>(end), [by](const auto &a, const auto &b) { return a[by] < b[by]; });
			uint32_t total = 0;
			for (size_t i = begin; i < end; i++)
				total += colors[i][3];
			size_t middle = begin + 1;
			for (uint32_t sum = colors[begin][3]; middle < end - 1 && sum < total / 2; middle++)
				sum += colors[middle][3];
			*box = makeBox(begin, middle);
			boxes.push_back(makeBox(middle, end));
		}
		for (size_t n = 0; n < boxes.size(); n++) {
			for (int c = 0; c < 3; c++) {
				uint32_t sum = 0;
				uint32_t total = 0;
				for (size_t i = boxes[n].begin; i < boxes[n].end; i++) {
					sum += colors[i][c] * colors[i][3];
					total += colors[i][3];
				}
				colors_[(FirstPictureColor + n) * 3 + c] = static_cast<uint8_t>(sum / total);
			}
		}
		numPictureColors_ = boxes.size();
	}

	/** @param key Color with 5 bits per channel */
	[[nodiscard]] uint16_t NearestPictureColor(size_t key) const
	{
		const std::array<int, 3> color { static_cast<int>(key >> 10 << 3 | 4), static_cast<int>((key >> 5 & 31) << 3 | 4), static_cast<int>((key & 31) << 3 | 4) };
		size_t best = FirstPictureColor;
		int bestDistance = 3 * 256 * 256;
		for (size_t i = FirstPictureColor; i < FirstPictureColor + numPictureColors_; i++) {
			int distance = 0;
			for (size_t c = 0; c < 3; c++) {
				const int difference = color[c] - colors_[i * 3 + c];
				distance += difference * difference;
			}
			if (distance < bestDistance) {
				bestDistance = distance;
				best = i;
			}
		}
		return static_cast<uint16_t>(best);
	}

	void DrawPictures(Chunk &chunk) const
	{
		const int top = chunk.index * ChunkRows;
		for (const Picture &picture : pictures_) {
			if (picture.pixels.empty())
				continue;
			for (int y = std::max(top, picture.row); y < std::min(top + ChunkRows, picture.row + PictureRows); y++)
				std::memcpy(&chunk.pixels[static_cast<size_t>(y - top) * StripWidth + picture.x], &picture.pixels[static_cast<size_t>(y - picture.row) * PictureWidth], PictureWidth);
		}
	}

	bool Inflate(uint32_t compressedSize, uint8_t *output, size_t size)
	{
		compressed_.resize(compressedSize);
		if (!file_.read(compressed_.data(), compressedSize))
			return false;
		uLongf written = static_cast<uLongf>(size);
		return uncompress(output, &written, compressed_.data(), static_cast<uLong>(compressedSize)) == Z_OK && written == size;
	}

	const Chunk &GetChunk(int index)
	{
		Chunk *oldest = &cache_[0];
		for (Chunk &chunk : cache_) {
			if (chunk.index == index) {
				chunk.used = ++uses_;
				return chunk;
			}
			if (chunk.used < oldest->used)
				oldest = &chunk;
		}
		Chunk &chunk = *oldest;
		chunk.index = index;
		chunk.used = ++uses_;
		const uint32_t start = offsets_[static_cast<size_t>(index)];
		if (!file_.seek(static_cast<long>(start)) || !Inflate(offsets_[static_cast<size_t>(index) + 1] - start, chunk.pixels.data(), ChunkBytes)) {
			LogError("Manual: unreadable page {}", index);
			std::fill(chunk.pixels.begin(), chunk.pixels.end(), uint8_t { 0 });
		}
		DrawPictures(chunk);
		MakePreview(chunk);
		return chunk;
	}

	/** Each preview pixel is the average ink of 4x2 pixels of the page. */
	static void MakePreview(Chunk &chunk)
	{
		uint8_t *out = chunk.preview.data();
		for (int y = 0; y < PreviewChunkRows; y++) {
			const uint8_t *a = &chunk.pixels[static_cast<size_t>(y) * 2 * StripWidth];
			const uint8_t *b = a + StripWidth;
			for (int x = 0; x < PreviewWidth; x++, a += 4, b += 4) {
				if (a[0] >= 128) {
					*out++ = a[0];
					continue;
				}
				int ink = 0;
				for (int i = 0; i < 4; i++)
					ink += (a[i] < 128 ? a[i] : 0) + (b[i] < 128 ? b[i] : 0);
				*out++ = static_cast<uint8_t>((ink >> 3) & 0x78);
			}
		}
	}

	[[nodiscard]] float ClampScroll(float row) const
	{
		return std::clamp(row, 0.0F, static_cast<float>(rows_ - ViewHeight));
	}

	[[nodiscard]] int PreviewTop() const
	{
		return std::clamp(static_cast<int>(scroll_) - (PreviewSpan - ViewHeight) / 2, 0, rows_ - PreviewSpan) & ~1;
	}

	[[nodiscard]] int CurrentChapter() const
	{
		int current = -1;
		for (size_t i = 0; i < chapters_.size(); i++) {
			if (chapters_[i] <= static_cast<int>(scroll_) + ViewHeight / 3)
				current = static_cast<int>(i);
		}
		return current;
	}

	[[nodiscard]] int FirstListedChapter() const
	{
		const int hidden = static_cast<int>(chapters_.size()) - ListRows;
		return std::clamp(CurrentChapter() - ListRows / 2, 0, std::max(hidden, 0));
	}

	void GoTo(float row)
	{
		target_ = ClampScroll(row);
		speed_ = 0;
	}

	void GoToChapter(int chapter)
	{
		if (chapter < 0)
			GoTo(0);
		else if (chapter < static_cast<int>(chapters_.size()))
			GoTo(static_cast<float>(chapters_[static_cast<size_t>(chapter)]));
	}

	void Move(float seconds)
	{
		float held = 0;
		const AxisDirection direction = GetLeftStickOrDpadDirection(false);
		if (direction.y != AxisDirectionY_NONE) {
			heldTime_ += seconds;
			held = std::min(140.0F + heldTime_ * 260.0F, 620.0F);
			const float stick = std::abs(leftStickY);
			if (stick > 0.1F)
				held = 40.0F + 620.0F * stick * stick;
			if (direction.y == AxisDirectionY_UP)
				held = -held;
		} else {
			heldTime_ = 0;
		}

		if (held != 0) {
			target_ = std::nullopt;
			speed_ = 0;
			scroll_ = ClampScroll(scroll_ + held * seconds);
		} else if (target_) {
			scroll_ += (*target_ - scroll_) * (1.0F - std::exp(-seconds * 11.0F));
			if (std::abs(*target_ - scroll_) < 0.6F) {
				scroll_ = *target_;
				target_ = std::nullopt;
			}
		} else if (!sliding_ && speed_ != 0) {
			scroll_ = ClampScroll(scroll_ + speed_ * seconds);
			speed_ *= std::exp(-seconds * 3.2F);
			if (std::abs(speed_) < 12.0F)
				speed_ = 0;
		}
	}

	void Draw()
	{
		const int top = static_cast<int>(scroll_);
		DrawPage(top);
		const Surface out(DiabloUiSurface());
#ifdef __3DS__
		CTR_SetWorldFrame({ view_.data(), StripWidth, false, true });
#else
		for (int y = 0; y < ViewHeight && y < out.h(); y++) {
			for (int x = 0; x < out.w(); x++)
				*out.at(x, y) = view_[static_cast<size_t>(y) * StripWidth + static_cast<size_t>(x * StripWidth / out.w())];
		}
#endif
		const bool changed = top != drawnTop_;
		if (changed)
			DrawBottom();
		drawnTop_ = top;
#ifdef __3DS__
		CTR_SetBottomFrame({ bottom_.at(0, 0), bottom_.pitch(), changed });
#else
		for (int y = 0; y < ViewHeight && ViewHeight + y < out.h(); y++) {
			for (int x = 0; x < out.w(); x++)
				*out.at(x, ViewHeight + y) = *bottom_.at(x * BottomWidth / out.w(), y);
		}
#endif
	}

	void DrawPage(int top)
	{
		if (top == drawnTop_)
			return;
		uint8_t *out = view_.data();
		for (int y = top; y < top + ViewHeight; y++) {
			const uint8_t *ink = &GetChunk(y / ChunkRows).pixels[static_cast<size_t>(y % ChunkRows) * StripWidth];
			const uint8_t *paper = &paper_[static_cast<size_t>(y % PaperHeight) * PaperWidth];
			for (int x = 0; x < PaperWidth; x++, ink += 2, out += 2) {
				out[0] = ink[0] < 128 ? ink[0] | paper[x] : ink[0];
				out[1] = ink[1] < 128 ? ink[1] | paper[x] : ink[1];
			}
		}
	}

	void DrawBottom()
	{
		const int first = PreviewTop();
		const int viewTop = (static_cast<int>(scroll_) - first) / 2;
		const int viewBottom = viewTop + ViewHeight / 2;
		for (int y = 0; y < ViewHeight; y++) {
			const int row = first + y * 2;
			const uint8_t *ink = &GetChunk(row / ChunkRows).preview[static_cast<size_t>(row % ChunkRows) / 2 * PreviewWidth];
			const uint8_t *paper = &paper_[static_cast<size_t>(row % PaperHeight) * PaperWidth];
			uint8_t *out = bottom_.at(0, y);
			const bool inView = y >= viewTop && y < viewBottom;
			for (int x = 0; x < PreviewWidth; x++) {
				uint8_t color = ink[x];
				if (color < 128) {
					// What is not on the top screen looks shaded.
					if (!inView)
						color = static_cast<uint8_t>(std::min(color + 4 * 8, 15 * 8));
					color |= paper[x * 2];
				}
				out[x] = color;
			}
			if (y == viewTop || y == viewBottom - 1)
				std::memset(out, SelectedRamp, PreviewWidth);
			else if (inView)
				out[0] = out[1] = out[PreviewWidth - 2] = out[PreviewWidth - 1] = SelectedRamp;
			std::memset(out + PreviewWidth, PanelRamp, BottomWidth - PreviewWidth);
		}

		// Position in the whole manual.
		const int barHeight = std::max(8, ViewHeight * ViewHeight / rows_);
		const int barY = static_cast<int>(scroll_ * static_cast<float>(ViewHeight - barHeight) / static_cast<float>(rows_ - ViewHeight));
		for (int y = 0; y < ViewHeight; y++) {
			const bool bar = y >= barY && y < barY + barHeight;
			std::memset(bottom_.at(PreviewWidth, y), bar ? PanelRamp + 12 : PanelRamp + 3, 3);
		}

		DrawLabel(LabelTitle, 4, PanelRamp);
		const int current = CurrentChapter();
		const int firstChapter = FirstListedChapter();
		for (int i = 0; i < ListRows && firstChapter + i < static_cast<int>(chapters_.size()); i++)
			DrawLabel(FixedLabels + firstChapter + i, ListY + i * ListRowHeight, firstChapter + i == current ? SelectedRamp : PanelRamp);
		DrawLabel(LabelShoulders, ShouldersY, PanelRamp);
		DrawLabel(LabelBack, BackY, PanelRamp);
	}

	void DrawLabel(int label, int y, uint8_t ramp)
	{
		const uint8_t *in = &labels_[static_cast<size_t>(label) * LabelWidth * LabelHeight];
		for (int row = 0; row < LabelHeight; row++) {
			uint8_t *out = bottom_.at(PanelX, y + row);
			for (int x = 0; x < LabelWidth; x++)
				*out++ = static_cast<uint8_t>(ramp + *in++);
		}
	}

	void HandleEvents()
	{
		SDL_Event event;
		while (PollEvent(&event)) {
			if (!SDLC_ConvertEventToRenderCoordinates(renderer, &event))
				SDL_ClearError();
			if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
				TouchDown({ static_cast<int>(event.button.x), static_cast<int>(event.button.y) });
			} else if (event.type == SDL_EVENT_MOUSE_MOTION) {
				TouchMove({ static_cast<int>(event.motion.x), static_cast<int>(event.motion.y) });
			} else if (event.type == SDL_EVENT_MOUSE_BUTTON_UP) {
				TouchUp();
			} else {
				for (const MenuAction action : GetMenuActions(event))
					HandleAction(action);
			}
			UiHandleEvents(&event);
		}
	}

	void HandleAction(MenuAction action)
	{
		const float from = target_.value_or(scroll_);
		switch (action) {
		case MenuAction_BACK:
			done_ = true;
			break;
		case MenuAction_SELECT:
			GoTo(from + ViewHeight - 30);
			break;
		case MenuAction_UP:
		case MenuAction_DOWN:
			// Move() follows the directional pad and the stick while they are held. This is for keyboards.
			if (GetLeftStickOrDpadDirection(false).y == AxisDirectionY_NONE)
				GoTo(from + (action == MenuAction_UP ? -60 : 60));
			break;
		case MenuAction_LEFT:
		case MenuAction_PAGE_UP: {
			const int chapter = CurrentChapter();
			// First to the start of this chapter, then to the previous one.
			const bool atStart = chapter < 0 || from <= static_cast<float>(chapters_[static_cast<size_t>(chapter)] + 20);
			GoToChapter(atStart ? chapter - 1 : chapter);
		} break;
		case MenuAction_RIGHT:
		case MenuAction_PAGE_DOWN:
			GoToChapter(CurrentChapter() + 1);
			break;
		default:
			break;
		}
	}

	/** Canvas position to lower screen pixels. */
	static Point ToBottom(Point point)
	{
		return { (point.x - GetUIRectangle().position.x) / 2, point.y - ViewHeight };
	}

	void TouchDown(Point canvas)
	{
		const Point p = ToBottom(canvas);
		if (p.y < 0)
			return;
		target_ = std::nullopt;
		speed_ = 0;
		touching_ = true;
		sliding_ = false;
		touchStart_ = lastTouch_ = p;
		lastTouchTime_ = SDL_GetTicks();
	}

	void TouchMove(Point canvas)
	{
		if (!touching_)
			return;
		const Point p = ToBottom(canvas);
		if (!sliding_) {
			if (touchStart_.x >= PreviewWidth || std::abs(p.y - touchStart_.y) < 4)
				return;
			sliding_ = true;
		}
		// The preview has half the rows of the page, so the page follows the stylus exactly.
		const auto moved = static_cast<float>((lastTouch_.y - p.y) * 2);
		const uint32_t now = SDL_GetTicks();
		const float seconds = std::max<uint32_t>(now - lastTouchTime_, 8) / 1000.0F;
		scroll_ = ClampScroll(scroll_ + moved);
		speed_ = std::clamp(speed_ * 0.6F + moved / seconds * 0.4F, -2600.0F, 2600.0F);
		lastTouch_ = p;
		lastTouchTime_ = now;
	}

	void TouchUp()
	{
		if (!touching_)
			return;
		touching_ = false;
		if (sliding_) {
			sliding_ = false;
			// The stylus stopped before leaving the screen.
			if (SDL_GetTicks() - lastTouchTime_ > 90)
				speed_ = 0;
			return;
		}
		const Point p = touchStart_;
		if (p.x < PreviewWidth) {
			GoTo(static_cast<float>(PreviewTop() + p.y * 2 - ViewHeight / 2));
		} else if (p.y >= BackY) {
			done_ = true;
		} else if (p.y >= ListY && p.y < ListY + ListRows * ListRowHeight) {
			GoToChapter(FirstListedChapter() + (p.y - ListY) / ListRowHeight);
		} else if (p.y < ListY) {
			GoTo(0);
		}
	}

	AssetHandle file_;
	int rows_ = 0;
	std::array<uint8_t, 768> colors_ {};
	std::vector<int> chapters_;
	std::vector<Picture> pictures_;
	size_t numPictureColors_ = 0;
	std::vector<uint32_t> offsets_;
	std::vector<uint8_t> paper_;
	std::vector<uint8_t> labels_;
	std::vector<uint8_t> compressed_;
	std::vector<uint8_t> view_;
	std::array<Chunk, 12> cache_;
	uint32_t uses_ = 0;
	OwnedSurface bottom_ { BottomWidth, ViewHeight };

	float scroll_ = 0;
	float speed_ = 0;
	float heldTime_ = 0;
	std::optional<float> target_;
	int drawnTop_ = -1;
	bool done_ = false;

	bool touching_ = false;
	bool sliding_ = false;
	Point touchStart_ {};
	Point lastTouch_ {};
	uint32_t lastTouchTime_ = 0;
};

} // namespace

bool HaveManual(std::string_view path)
{
	return FindAsset(path).ok();
}

void UiShowManual(std::string_view path, int &position)
{
	ManualReader reader;
	if (!reader.Load(path, position)) {
		LogError("Manual: could not open {}", path);
		return;
	}
	position = reader.Run();
}

} // namespace devilution
