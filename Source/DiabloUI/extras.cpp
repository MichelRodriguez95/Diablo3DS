#include "DiabloUI/extras.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#ifdef USE_SDL3
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_timer.h>
#else
#include <SDL.h>
#endif

#include "DiabloUI/diabloui.h"
#include "DiabloUI/manual.h"
#include "DiabloUI/ui_flags.hpp"
#include "DiabloUI/ui_item.h"
#include "controls/input.h"
#include "controls/menu_controls.h"
#include "engine/assets.hpp"
#include "engine/load_cl2.hpp"
#include "engine/load_file.hpp"
#include "engine/palette.h"
#include "engine/render/clx_render.hpp"
#include "engine/render/text_render.hpp"
#include "engine/sound.h"
#include "engine/surface.hpp"
#include "game_mode.hpp"
#include "movie.h"
#include "options.h"
#include "tables/monstdat.h"
#include "utils/format.hpp"
#include "utils/language.h"
#include "utils/log.hpp"
#include "utils/sdl_compat.h"
#include "utils/str_cat.hpp"
#include "utils/ui_fwd.h"

namespace devilution {
namespace {

/** The lower half of the 640x480 canvas is the touch screen. */
constexpr int BottomScreenY = 240;

std::vector<std::unique_ptr<UiItemBase>> ExtrasDialog;
std::vector<std::unique_ptr<UiListItem>> ExtrasItems;
std::array<SDL_Color, 256> ExtrasPalette;
std::optional<int> ExtrasChoice;

void ExtrasSelect(size_t value)
{
	ExtrasChoice = ExtrasItems[value]->m_value;
}

void ExtrasEsc()
{
	ExtrasChoice = -1;
}

/**
 * @brief Shows a list with a "Back" entry at the end.
 * @return Index of the chosen entry, or -1 to go back.
 */
int ShowList(std::string_view title, const std::vector<std::string> &entries, size_t selected = 0)
{
	// Cinematics and the bestiary replace the palette.
	logical_palette = ExtrasPalette;
	UpdateSystemPalette(logical_palette);

	const int x = GetUIRectangle().position.x;
	UiAddBackground(&ExtrasDialog);
	UiAddLogo(&ExtrasDialog);
	const std::string titleText { title };
	ExtrasDialog.push_back(std::make_unique<UiArtText>(titleText.c_str(), MakeSdlRect(x, BottomScreenY + 6, 640, 30), UiFlags::AlignCenter | UiFlags::FontSize24 | UiFlags::ColorUiSilver, 3));

	for (size_t i = 0; i < entries.size(); i++)
		ExtrasItems.push_back(std::make_unique<UiListItem>(std::string_view(entries[i]), static_cast<int>(i)));
	ExtrasItems.push_back(std::make_unique<UiListItem>(_("Back"), -1));

	constexpr int Top = 36;
	constexpr int Available = 200;
	const int count = static_cast<int>(ExtrasItems.size());
	const int itemHeight = std::min(36, Available / count);
	const int y = BottomScreenY + Top + (Available - count * itemHeight) / 2;
	ExtrasDialog.push_back(std::make_unique<UiList>(ExtrasItems, ExtrasItems.size(), x + 20, y, 600, itemHeight, UiFlags::FontSize24 | UiFlags::ColorUiGold | UiFlags::AlignCenter | UiFlags::VerticalCenter, 2));
	UiInitList(nullptr, ExtrasSelect, ExtrasEsc, ExtrasDialog, true, nullptr, nullptr, selected);

	ExtrasChoice = std::nullopt;
	while (!ExtrasChoice) {
		UiClearScreen();
		UiPollAndRender();
	}

	UiInitList_clear();
	ExtrasDialog.clear();
	ExtrasItems.clear();
	return *ExtrasChoice;
}

void ShowCinematics()
{
	struct Cinematic {
		const char *path;
		std::string name;
	};
	std::vector<Cinematic> cinematics;
	const auto add = [&cinematics](const char *path, std::string name) {
		if (FindAsset(path).ok())
			cinematics.push_back({ path, std::move(name) });
	};
	add("gendata\\diablo1.smk", std::string(_("Intro")));
	add("gendata\\Hellfire.smk", std::string(_("Hellfire Intro")));
	add("gendata\\fprst3.smk", std::string(_("The Monastery")));
	const std::string victory { _("Ending") };
	add("gendata\\diabvic2.smk", StrCat(victory, ": ", _("Warrior")));
	add("gendata\\diabvic3.smk", StrCat(victory, ": ", _("Rogue")));
	add("gendata\\diabvic1.smk", StrCat(victory, ": ", _("Sorcerer")));
	add("gendata\\diabend.smk", std::string(_("The Hooded One")));

	std::vector<std::string> names;
	for (const Cinematic &cinematic : cinematics)
		names.push_back(cinematic.name);

	int choice = 0;
	while ((choice = ShowList(_("Cinematics"), names, static_cast<size_t>(choice))) >= 0) {
		music_stop();
		play_movie(cinematics[static_cast<size_t>(choice)].path, true);
		music_start(TMUSIC_INTRO);
	}
}

void ShowSoundtrack()
{
	std::vector<_music_id> tracks { TMUSIC_INTRO, TMUSIC_TOWN, TMUSIC_CATHEDRAL, TMUSIC_CATACOMBS, TMUSIC_CAVES, TMUSIC_HELL };
	std::vector<std::string> names {
		std::string(_("Main Theme")), "Tristram", std::string(_("Cathedral")),
		std::string(_("Catacombs")), std::string(_("Caves")), std::string(_("Hell"))
	};
	if (gbIsHellfire) {
		tracks.insert(tracks.end(), { TMUSIC_NEST, TMUSIC_CRYPT });
		names.insert(names.end(), { std::string(_("Nest")), std::string(_("Crypt")) });
	}

	std::string title { _("Soundtrack") };
	int choice = 0;
	while ((choice = ShowList(title, names, static_cast<size_t>(choice))) >= 0) {
		music_start(tracks[static_cast<size_t>(choice)]);
		title = FormatRuntime(_("Playing: {:s}"), names[static_cast<size_t>(choice)]);
	}
	music_start(TMUSIC_INTRO);
}

void ShowManuals()
{
	struct Manual {
		const char *path;
		const char *name;
	};
	// Each manual opens where it was left.
	static std::array<int, 3> positions {};
	const bool spanish = GetLanguageCode().substr(0, 2) == "es";
	const std::array<Manual, 3> Manuals { {
		{ spanish ? "data\\guide.man" : "data\\guide_en.man", N_("Diablo3DS Guide") },
		// These two are only in Spanish.
		{ "data\\manual_diablo.man", N_("Diablo (Spanish)") },
		{ "data\\manual_hellfire.man", N_("Hellfire (Spanish)") },
	} };
	std::vector<std::string> names;
	std::vector<size_t> available;
	for (size_t i = 0; i < Manuals.size(); i++) {
		if (!HaveManual(Manuals[i].path))
			continue;
		names.emplace_back(_(Manuals[i].name));
		available.push_back(i);
	}
	int choice = 0;
	while ((choice = ShowList(_("Manuals"), names, static_cast<size_t>(choice))) >= 0) {
		const size_t manual = available[static_cast<size_t>(choice)];
		UiShowManual(Manuals[manual].path, positions[manual]);
	}
}

class Bestiary {
public:
	Bestiary()
	{
		std::vector<bool> usedByUnique(MonstersData.size(), false);
		for (const UniqueMonsterData &unique : UniqueMonstersData) {
			if (unique.mtype >= 0 && static_cast<size_t>(unique.mtype) < usedByUnique.size())
				usedByUnique[static_cast<size_t>(unique.mtype)] = true;
		}
		for (size_t i = 0; i < MonstersData.size(); i++) {
			const MonsterData &monster = MonstersData[i];
			if (monster.name.empty() || i == MT_GOLEM)
				continue;
			if (!gbIsHellfire && i > MT_DIABLO)
				continue;
			if (i != MT_DIABLO && !usedByUnique[i]) {
				if (monster.availability == MonsterAvailability::Never)
					continue;
				if (gbIsSpawn && monster.availability == MonsterAvailability::Retail)
					continue;
			}
			ids_.push_back(i);
		}
	}

	void Run()
	{
		if (ids_.empty())
			return;
		LoadPalette();
		while (!done_) {
			if (loaded_ != selected_)
				LoadMonster();
			SDL_FillSurfaceRect(DiabloUiSurface(), nullptr, 0);
			const Surface out(DiabloUiSurface());
			DrawMonster(out);
			DrawList(out);
			UiFadeIn();
			HandleEvents();
			selected_ = std::clamp(selected_, 0, static_cast<int>(ids_.size()) - 1);
			top_ = std::clamp(top_, std::max(0, selected_ - Rows + 1), selected_);
		}
	}

private:
	static constexpr int Rows = 7;
	static constexpr int RowHeight = 26;
	static constexpr int ListY = BottomScreenY + 34;
	static constexpr int HintY = ListY + Rows * RowHeight + 3;
	static constexpr int FloorY = 196;
	static constexpr uint32_t AttackDelay = 10000;

	enum class Action : uint8_t {
		Stand = 0,
		Attack = 2,
		Death = 4,
	};

	[[nodiscard]] const MonsterData &Current() const { return MonstersData[ids_[static_cast<size_t>(selected_)]]; }

	static void LoadPalette()
	{
		std::array<uint8_t, 768> colors {};
		if (!LoadFileInMemWithStatus("levels\\l1data\\l1_1.pal", colors.data(), colors.size()).has_value())
			return;
		for (size_t i = 0; i < 256; i++) {
			logical_palette[i].r = colors[i * 3];
			logical_palette[i].g = colors[i * 3 + 1];
			logical_palette[i].b = colors[i * 3 + 2];
		}
		UpdateSystemPalette(logical_palette);
	}

	void LoadMonster()
	{
		loaded_ = selected_;
		hasTrn_ = false;
		const std::string &trnFile = Current().trnFile;
		if (!trnFile.empty() && LoadFileInMemWithStatus(StrCat("monsters\\", trnFile, ".trn").c_str(), trn_.data(), trn_.size()).has_value()) {
			// Same fix as in the game: 255 is transparent in these tables.
			std::replace(trn_.begin(), trn_.end(), uint8_t { 255 }, uint8_t { 0 });
			hasTrn_ = true;
		}
		sound_ = nullptr;
		Start(Action::Stand);
	}

	void Start(Action action)
	{
		const MonsterData &monster = Current();
		constexpr std::string_view Letters = "nwahds";
		const std::string path = StrCat("monsters\\", monster.spritePath(), Letters.substr(static_cast<size_t>(action), 1));
		// Free the previous animation first: bosses are large.
		sprites_ = std::nullopt;
		action_ = action;
		actionStart_ = SDL_GetTicks();
		if (FindAsset(StrCat(path, ".cl2")).ok()) {
			auto result = LoadCl2ListOrSheetWithStatus(path.c_str(), PointerOrValue<uint16_t> { monster.width });
			if (result.has_value())
				sprites_.emplace(std::move(*result));
			else
				LogError("Bestiary: {}", result.error());
		}
		if (action == Action::Stand)
			return;
		sound_ = nullptr;
		const std::string soundPath = StrCat("monsters\\", monster.soundPath(), action == Action::Death ? "d1.wav" : "a1.wav");
		if (gbSndInited && FindAsset(soundPath).ok()) {
			sound_ = sound_file_load(soundPath.c_str());
			if (sound_ != nullptr)
				snd_play_snd(sound_.get(), 0, 0, *GetOptions().Audio.soundVolume);
		}
	}

	void Kill()
	{
		Start(action_ == Action::Death ? Action::Stand : Action::Death);
	}

	void DrawMonster(const Surface &out)
	{
		const MonsterData &monster = Current();
		const uint32_t now = SDL_GetTicks();
		if (action_ == Action::Stand && now - actionStart_ >= AttackDelay)
			Start(Action::Attack);

		if (sprites_) {
			const ClxSpriteList list = sprites_->isSheet() ? sprites_->sheet()[0] : sprites_->list();
			const size_t index = static_cast<size_t>(action_);
			const int frames = std::clamp<int>(monster.frames[index], 1, static_cast<int>(list.numSprites()));
			const int step = std::max<int>(1, monster.rate[index]) * 50;
			int frame = static_cast<int>((SDL_GetTicks() - actionStart_) / static_cast<uint32_t>(step));
			if (action_ == Action::Stand) {
				frame %= frames;
			} else if (frame >= frames) {
				frame = frames - 1;
				if (action_ == Action::Attack) {
					Start(Action::Stand);
					return DrawMonster(out);
				}
			}
			DrawSprite(out, list[static_cast<size_t>(frame)]);
		}

		const int x = GetUIRectangle().position.x;
		DrawString(out, pgettext("monster", monster.name), { { x, 2 }, { 640, 30 } }, { .flags = UiFlags::FontSize30 | UiFlags::ColorWhitegold | UiFlags::AlignCenter });
		// Single player halves hit points, as in InitMonster.
		const std::string stats = FormatRuntime(_("Level: {:d}   Life: {:d}-{:d}   Damage: {:d}-{:d}"),
		    static_cast<int>(monster.level), std::max(monster.hitPointsMinimum / 2, 1), std::max(monster.hitPointsMaximum / 2, 1),
		    static_cast<int>(monster.minDamage), static_cast<int>(monster.maxDamage));
		DrawString(out, stats, { { x, 210 }, { 640, 26 } }, { .flags = UiFlags::FontSize24 | UiFlags::ColorGold | UiFlags::AlignCenter });
	}

	void DrawSprite(const Surface &out, ClxSprite sprite)
	{
		const int width = std::min<int>(sprite.width(), Scratch);
		const int height = std::min<int>(sprite.height(), Scratch);
		SDL_FillSurfaceRect(scratch_.surface, nullptr, 0);
		if (hasTrn_)
			ClxDrawTRN(scratch_, { 0, Scratch - 1 }, sprite, trn_.data());
		else
			ClxDraw(scratch_, { 0, Scratch - 1 }, sprite);

		// The top screen shows 640 columns in the width of 400, so widen by 8/5 to keep the proportions.
		const int zoom = height <= 130 ? 3 : 2; // halves
		const int drawnWidth = width * zoom * 4 / 5;
		const int drawnHeight = height * zoom / 2;
		const int left = (out.w() - drawnWidth) / 2;
		for (int y = 0; y < drawnHeight; y++) {
			const int destination = FloorY - drawnHeight + y;
			if (destination < 0)
				continue;
			const uint8_t *source = scratch_.at(0, Scratch - height + y * 2 / zoom);
			uint8_t *row = out.at(0, destination);
			for (int x = std::max(0, -left); x < drawnWidth && left + x < out.w(); x++) {
				const uint8_t color = source[x * 5 / (zoom * 4)];
				if (color != 0)
					row[left + x] = color;
			}
		}
	}

	void DrawList(const Surface &out) const
	{
		const int x = GetUIRectangle().position.x;
		DrawString(out, "<", { { x + 24, BottomScreenY + 4 }, { 80, 28 } }, { .flags = UiFlags::FontSize24 | UiFlags::ColorWhitegold });
		DrawString(out, StrCat(_("Bestiary"), "  ", selected_ + 1, "/", ids_.size()), { { x + 80, BottomScreenY + 4 }, { 480, 28 } }, { .flags = UiFlags::FontSize24 | UiFlags::ColorWhitegold | UiFlags::AlignCenter });
		DrawString(out, ">", { { x + 536, BottomScreenY + 4 }, { 80, 28 } }, { .flags = UiFlags::FontSize24 | UiFlags::ColorWhitegold | UiFlags::AlignRight });
		for (int row = 0; row < Rows && top_ + row < static_cast<int>(ids_.size()); row++) {
			const int index = top_ + row;
			DrawString(out, pgettext("monster", MonstersData[ids_[static_cast<size_t>(index)]].name), { { x + 40, ListY + row * RowHeight }, { 560, RowHeight } },
			    { .flags = UiFlags::FontSize24 | UiFlags::AlignCenter | (index == selected_ ? UiFlags::ColorWhite : UiFlags::ColorGold) });
		}
		DrawString(out, _("(A): Kill   (L)/(R): Page   (B): Back"), { { x, HintY }, { 640, 18 } }, { .flags = UiFlags::FontSize12 | UiFlags::ColorWhitegold | UiFlags::AlignCenter });
	}

	void HandleEvents()
	{
		SDL_Event event;
		while (PollEvent(&event)) {
			if (!SDLC_ConvertEventToRenderCoordinates(renderer, &event))
				SDL_ClearError();
			for (const MenuAction action : GetMenuActions(event))
				HandleAction(action);
			if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN)
				HandleTouch({ static_cast<int>(event.button.x), static_cast<int>(event.button.y) });
			UiHandleEvents(&event);
		}
		HandleAction(GetMenuHeldUpDownAction());
	}

	void HandleAction(MenuAction action)
	{
		switch (action) {
		case MenuAction_BACK:
			done_ = true;
			break;
		case MenuAction_SELECT:
			if (loaded_ == selected_)
				Kill();
			break;
		case MenuAction_UP:
			selected_ = selected_ > 0 ? selected_ - 1 : static_cast<int>(ids_.size()) - 1;
			break;
		case MenuAction_DOWN:
			selected_ = selected_ + 1 < static_cast<int>(ids_.size()) ? selected_ + 1 : 0;
			break;
		case MenuAction_LEFT:
		case MenuAction_PAGE_UP:
			selected_ = std::max(0, selected_ - Rows);
			break;
		case MenuAction_RIGHT:
		case MenuAction_PAGE_DOWN:
			selected_ = std::min(static_cast<int>(ids_.size()) - 1, selected_ + Rows);
			break;
		default:
			break;
		}
	}

	void HandleTouch(Point point)
	{
		if (point.y < BottomScreenY)
			return;
		if (point.y < ListY) {
			HandleAction(point.x < GetUIRectangle().position.x + 320 ? MenuAction_PAGE_UP : MenuAction_PAGE_DOWN);
			return;
		}
		const int row = (point.y - ListY) / RowHeight;
		if (row >= Rows) {
			done_ = true;
			return;
		}
		const int index = top_ + row;
		if (index >= static_cast<int>(ids_.size()))
			return;
		if (index == selected_)
			HandleAction(MenuAction_SELECT);
		else
			selected_ = index;
	}

	static constexpr int Scratch = 256;

	std::vector<size_t> ids_;
	int selected_ = 0;
	int top_ = 0;
	int loaded_ = -1;
	bool done_ = false;
	Action action_ = Action::Stand;
	uint32_t actionStart_ = 0;
	bool hasTrn_ = false;
	std::array<uint8_t, 256> trn_ {};
	OptionalOwnedClxSpriteListOrSheet sprites_;
	std::unique_ptr<TSnd> sound_;
	OwnedSurface scratch_ { Scratch, Scratch };
};

} // namespace

void UiExtrasMenu()
{
#ifdef __3DS__
	gb3DSUseBottomBoxBackground = true;
#endif
	LoadBackgroundArt(gbIsSpawn && !gbIsHellfire ? "ui_art\\swmmenu" : "ui_art\\mainmenu");
	ExtrasPalette = logical_palette;
#ifdef __3DS__
	// Gives access to Hellfire's cinematic, music and monsters. The main menu loop switches back.
	if (HaveHellfire())
		SetCtrHeroGameMode(true);
#endif

	int choice = 0;
	std::vector<std::string> entries { std::string(_("Cinematics")), std::string(_("Soundtrack")), std::string(_("Bestiary")) };
	if (HaveManual("data\\guide.man"))
		entries.emplace_back(_("Manuals"));
	while ((choice = ShowList(_("Extras"), entries, static_cast<size_t>(choice))) >= 0) {
		switch (choice) {
		case 0:
			ShowCinematics();
			break;
		case 1:
			ShowSoundtrack();
			break;
		case 2:
			Bestiary().Run();
			break;
		case 3:
			ShowManuals();
			break;
		}
	}

	ArtBackground = std::nullopt;
#ifdef __3DS__
	gb3DSUseBottomBoxBackground = false;
#endif
}

} // namespace devilution
