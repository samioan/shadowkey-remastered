#include "engine/credits_roll.h"
#include "simkin_bindings/menu_stack.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <sstream>

#include "assets/game_config.h"
#include "assets/save_archive.h"
#include "assets/save_records.h"
#include "assets/string_table.h"
#include "audio/audio_engine.h"
#include "engine/input_state.h"
#include "simkin_bindings/game_constants.h"
#include "simkin_bindings/item_executable.h"
#include "simkin_bindings/language.h"
#include "simkin_bindings/level_executable.h"
#include "simkin_bindings/menu_executable.h"
#include "simkin_bindings/player_executable.h"
#include "skInterpreter.h"
#include "skRValue.h"
#include "skRuntimeException.h"
#include "skString.h"

namespace sk_bindings {

std::string ResolveScriptPath(const std::string& scriptRoot, const std::string& simkinPath) {
    std::string normalized;
    for (char c : simkinPath) {
        char out = (c == '\\') ? '/' : c;
        if (out == '/' && !normalized.empty() && normalized.back() == '/') continue;
        normalized += out;
    }
    std::string path = scriptRoot;
    if (!path.empty() && path.back() != '/' && path.back() != '\\') path += '/';
    path += normalized + ".s";
    return path;
}

namespace {

std::string NormalizeKey(const std::string& simkinPath) {
    std::string key;
    for (char c : simkinPath) {
        char out = (c == '\\') ? '/' : static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (out == '/' && !key.empty() && key.back() == '/') continue;
        key += out;
    }
    return key;
}

bool FileExists(const std::string& path) {
    std::ifstream f(path);
    return f.good();
}

// M90: the screen's own name, which is the last component of the path it
// was opened by, with its case left alone. The engine keeps it at
// `menu+0xc` and `FUN_100768b4` -- the generic menu class's right-softkey
// handler -- sprintf's it through `"%sBack"` to get the script handler to
// call. The corpus is unanimous: `OpenMenu("Menus\\LockPickDoor")` is
// answered by `menus/lockpickdoor.s`'s `LockPickDoorBack`, and
// `menus/skeleton_key_menu.s` (opened by its own lowercase name) by
// `skeleton_key_menuBack`. The name, not the filename -- Symbian's FAT is
// case-insensitive, so the two need not agree and often don't.
std::string ScriptNameOf(const std::string& simkinPath) {
    size_t cut = simkinPath.find_last_of("\\/");
    return cut == std::string::npos ? simkinPath : simkinPath.substr(cut + 1);
}

}  // namespace

MenuStack::MenuStack(std::string scriptRoot, skInterpreter& interpreter,
                      sk::StringTable* strings, sk::SoundArchive* sounds, sk::AudioEngine* audio)
    : m_ScriptRoot(std::move(scriptRoot)),
      m_Interpreter(interpreter),
      m_Strings(strings),
      m_Sounds(sounds),
      m_Audio(audio),
      m_Player(new PlayerExecutable(strings, sounds, audio)),
      m_Level(new LevelExecutable(*this)) {
    // M56: see PlayerExecutable::AttachStack(). Done here rather than in
    // the initialiser list because `*this` is only usable once the members
    // above are built.
    m_Player->AttachStack(*this);
    // M59: the merchant product database. Every merchant creature stocks
    // itself out of this one catalogue -- see store.h.
    m_Products.Load(m_ScriptRoot);
    RegisterGameConstants(interpreter);
    // M18: `Level` is a bare global every real script can reach (docs/
    // SIMKIN_NATIVE_API.md's Zone/Level+Zone effects), never obtained via
    // a factory call -- registered the same way RegisterGameConstants()
    // registers scalar constants, just with an object reference instead.
    interpreter.addGlobalVariable(skString("Level"),
                                   skRValue(static_cast<skiExecutable*>(m_Level.get()), false));
}

MenuStack::~MenuStack() = default;

void MenuStack::ResetPlayerForNewSession() {
    m_Player.reset(new PlayerExecutable(m_Strings, m_Sounds, m_Audio));
    m_Player->AttachStack(*this);
}

bool MenuStack::HasGlobalVariable(const skString& name) const {
    // `skInterpreter::getGlobalVariables()` is the same table
    // `addGlobalVariable` writes into and `findValue` falls back to --
    // `Level` (registered above) plus every scalar game constant
    // `RegisterGameConstants` adds.
    // `value()` is only const-qualified on the untyped base, so the
    // typed lookup needs the cast; nothing is written.
    skRValueTable& globals = const_cast<skRValueTable&>(m_Interpreter.getGlobalVariables());
    return globals.value(name) != 0;
}

MenuExecutable* MenuStack::GetOrCreateMenu(const std::string& simkinPath, skiExecutable* opener,
                                           int screenMode) {
    std::string key = NormalizeKey(simkinPath);
    auto it = m_Menus.find(key);
    if (it != m_Menus.end()) {
        // M60: the mode is written onto the screen object on every visit,
        // not once at construction -- the same store screen serves the
        // buy page and the sell page.
        it->second->SetScreenMode(static_cast<MenuExecutable::ScreenMode>(screenMode));
        return it->second.get();
    }

    std::string filePath = ResolveScriptPath(m_ScriptRoot, simkinPath);
    if (!FileExists(filePath)) {
        std::printf("  [MenuStack] CreateMenu(\"%s\") -- file not found: %s\n",
                    simkinPath.c_str(), filePath.c_str());
        return nullptr;
    }

    skExecutableContext loadCtxt(&m_Interpreter);
    std::unique_ptr<MenuExecutable> menu;
    try {
        menu.reset(new MenuExecutable(skString(filePath.c_str()), loadCtxt, *this));
    } catch (...) {
        std::printf("  [MenuStack] CreateMenu(\"%s\") -- failed to parse: %s\n",
                    simkinPath.c_str(), filePath.c_str());
        throw;
    }
    MenuExecutable* raw = menu.get();
    if (opener) raw->SetOpener(opener);
    raw->SetScriptName(ScriptNameOf(simkinPath));  // M90, see ScriptNameOf()
    raw->SetScreenMode(static_cast<MenuExecutable::ScreenMode>(screenMode));
    m_Menus[key] = std::move(menu);
    // M56: a menu script's Init() can raise a *runtime* exception, not
    // just a parse one, and until now that exception escaped all the way
    // into the host and aborted the process. Real example, found the
    // moment GetPlayer().OpenMenu() started working: glcrcrwl/gate1.s
    // opens with `Gate = Level.GetEntity("box1"); if (Gate.saved_Gate =
    // 0)`, and when that entity isn't in the level the interpreter throws
    // "Cannot get field saved_Gate from a non-object" out of
    // extractValue(). Contained here, where the "file not found" path
    // above already decides what a failed open does: log it, discard the
    // half-built screen so a later attempt rebuilds it cleanly, and let
    // OpenMenu() stay on the current menu.
    try {
        raw->RunInit();
    } catch (skRuntimeException& e) {
        std::printf("  [MenuStack] CreateMenu(\"%s\") -- Init() failed: %s\n", simkinPath.c_str(),
                    e.toString().ptr());
        m_Menus.erase(key);
        return nullptr;
    }
    return raw;
}

MenuExecutable* MenuStack::CreateRootMenu(const std::string& key, const std::string& filePath) {
    skExecutableContext loadCtxt(&m_Interpreter);
    std::unique_ptr<MenuExecutable> menu(new MenuExecutable(skString(filePath.c_str()), loadCtxt, *this));
    MenuExecutable* raw = menu.get();
    raw->SetScriptName(ScriptNameOf(key));  // M90, see ScriptNameOf()
    m_Menus[NormalizeKey(key)] = std::move(menu);
    m_Current = raw;
    raw->RunInit();
    return raw;
}

void MenuStack::ForgetOpener(const skiExecutable* object) {
    if (!object) return;
    for (auto& entry : m_Menus) {
        if (entry.second && entry.second->opener() == object) entry.second->SetOpener(nullptr);
    }
}

void MenuStack::OpenMenu(const std::string& simkinPath, skiExecutable* opener) {
    // M60: stamp the pending screen mode before Init()/OnDisplay() runs,
    // since `buysell.s`'s OnDisplay() reads it back on its very first line
    // (`bBuyMode=IsBuyMode()`) and populates its whole page off it. The
    // pending value is consumed here and reset to Inventory, matching the
    // real setter's one-shot "set it, then hand the screen over" shape.
    const int pendingMode = m_PendingScreenMode;
    m_PendingScreenMode = 0;
    // M140: an open cancels any Quit() made before it, and it does so
    // *before* the new screen's Init() runs. That is the engine's order:
    // FUN_100779b8 parses the script, raises the open flag (`+0x48 = 1`)
    // and only then calls "Init" -- so `Quit(); OpenMenu(x)` ends on x, but
    // a Quit() from inside x's own Init() closes x. dstar_e's
    // pit_boss_battle.s is built on the second: its Init() is `Quit()` and
    // a teleport into the arena, and the port, which dropped any Quit
    // followed by a change of screen, left the empty battle screen up.
    // A failed open puts the earlier request back, as nothing was opened.
    const bool closeWasRequested = m_CloseMenuRequested;
    m_CloseMenuRequested = false;
    MenuExecutable* menu = GetOrCreateMenu(simkinPath, opener, pendingMode);
    if (!menu) {
        m_CloseMenuRequested = closeWasRequested;
        std::printf("  [MenuStack] OpenMenu(\"%s\") -- could not resolve, staying on current menu\n",
                    simkinPath.c_str());
        return;
    }
    // Covers the "already cached" case GetOrCreateMenu() can't set an
    // opener on itself (Init() doesn't rerun there, but the caller's
    // opener should still apply to a subsequent GetOpener() call).
    if (opener) menu->SetOpener(opener);
    // M133: Options always opens on its main page, whatever page the last
    // visit was left on.
    menu->ClosePortSettings();
    m_Current = menu;
    ++m_OpenSerial;       // M133, see openSerial()
    m_MenuActive = true;  // M95: FUN_100779b8's `mgr+0x48 = 1`
    // M56: same containment as Init() above -- OnDisplay() is script too.
    // The screen is already current and already drew its rows in Init(),
    // so a failure here logs and leaves it up rather than unwinding.
    try {
        menu->RunOnDisplay();
    } catch (skRuntimeException& e) {
        std::printf("  [MenuStack] OpenMenu(\"%s\") -- OnDisplay() failed: %s\n",
                    simkinPath.c_str(), e.toString().ptr());
    }
}

void MenuStack::ReopenMenu(const std::string& simkinPath, skiExecutable* opener) {
    // M17: drops the cached instance (if any) first, so GetOrCreateMenu()
    // rebuilds it from scratch and reruns its real Init() -- needed for
    // an NPC dialogue tree (monster_executable.h's OpenMenu handler)
    // whose Init() body is where the real quest-state branching happens
    // (e.g. snowline/tanyinconvo.s checks QuestSolved/QuestAssigned/
    // QuestCompleted there). Plain OpenMenu() only ever runs Init() once
    // per path (GetOrCreateMenu's own cache) and OnDisplay() on every
    // reopen -- correct for genuinely stateful screens navigated to and
    // from repeatedly (inventory/stats/options, whose Init() isn't meant
    // to redo its setup every visit), but wrong for a conversation that
    // needs to re-evaluate updated quest state each time it starts, so
    // this is used only for that narrower case, not a change to
    // OpenMenu()'s own general caching semantics.
    m_Menus.erase(NormalizeKey(simkinPath));
    OpenMenu(simkinPath, opener);
}

std::string MenuStack::SlotPath(int slot) const {
    // "game0%d.sav", the real format string -- the digit is appended to a
    // literal "game0", so slots above 9 would collide. There are four.
    char name[32];
    std::snprintf(name, sizeof(name), "game0%d.sav", slot);
    std::string path = m_SaveDir;
    if (!path.empty() && path.back() != '/' && path.back() != '\\') path += '/';
    return path + name;
}

bool MenuStack::GameAvailableForLoad(int slot) const {
    // The real GameAvailableForLoad probes the files themselves (with no
    // argument it walks 0..3), so this does too -- with the in-memory
    // flag as the fallback for a session that could not write any.
    auto probe = [this](int i) {
        if (m_SaveSlots[static_cast<size_t>(i)].used) return true;
        std::ifstream f(SlotPath(i), std::ios::binary);
        return f.good();
    };
    if (slot < 0) {
        for (int i = 0; i < kSaveSlotCount; ++i) {
            if (probe(i)) return true;
        }
        return false;
    }
    if (slot >= kSaveSlotCount) return false;
    return probe(slot);
}

namespace {
std::string LowerLevelName(std::string name) {
    std::transform(name.begin(), name.end(), name.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return name;
}
}  // namespace

void MenuStack::StoreLevelState(const std::string& levelName, std::vector<uint8_t> bytes) {
    if (levelName.empty()) return;
    m_LevelStates[LowerLevelName(levelName)] = std::move(bytes);
}

const std::vector<uint8_t>* MenuStack::FindLevelState(const std::string& levelName) const {
    auto it = m_LevelStates.find(LowerLevelName(levelName));
    return it != m_LevelStates.end() ? &it->second : nullptr;
}

bool MenuStack::ActuallySaveGame(int slot) {
    if (slot < 0 || slot >= kSaveSlotCount) return false;
    SaveSlot& s = m_SaveSlots[static_cast<size_t>(slot)];
    s.used = true;
    std::time_t now = std::time(nullptr);
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &now);
#else
    localtime_r(&now, &local);  // POSIX: same result, arguments swapped
#endif
    char buf[32];
    std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M", &local);
    s.timeStr = buf;

    // `character.dat`, the player's own record, and then -- post-M120 --
    // `<level>.dat` for the level being played, built from the live entity
    // list (FUN_100187d0) by main.cpp's snapshotter, plus every other level
    // `current.sav` already holds from earlier in the session.
    if (m_LevelSnapshotter && !m_CurrentLevel.empty()) {
        StoreLevelState(m_CurrentLevel, m_LevelSnapshotter());
    }
    sk::SaveStream stream;
    sk::SavedEntity record = m_Player->BuildSaveRecord(m_CurrentLevel);
    // M91: **where the player was standing.** The four fields are part of
    // the record's Entity layer (`+0x94`/`+0x9c`/`+0xa4`/`+0xb6`, see
    // SavedEntityBase) and the writer has always emitted them -- as
    // zeroes, because nothing filled them in, so every load put the
    // player back at the zone's own `.ent` start record instead of where
    // they saved. x/y/z come off the player's EntityBaseRef, which
    // main.cpp mirrors the camera onto each tick; the heading is
    // playerHeadingUnits(). LoadGameFromSlot() reads all four back.
    record.entity.x = m_Player->positionX();
    record.entity.y = m_Player->positionY();
    record.entity.z = static_cast<int16_t>(m_Player->positionZ());
    record.entity.yaw = static_cast<int16_t>(m_PlayerHeadingUnits);
    record.Write(stream);
    std::vector<sk::SaveArchive::Record> records;
    records.push_back({sk::kCharacterMemberName, stream.bytes()});
    for (const auto& level : m_LevelStates) {
        records.push_back({sk::LevelMemberName(level.first), level.second});
    }
    const std::vector<uint8_t> bytes = sk::SaveArchive::Serialize(records);

    const std::string path = SlotPath(slot);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) {
        std::printf("  [MenuStack] slot %d: cannot write %s -- keeping it in memory only\n", slot,
                    path.c_str());
        return false;
    }
    out.write(reinterpret_cast<const char*>(bytes.data()),
              static_cast<std::streamsize>(bytes.size()));
    std::printf("  [MenuStack] saved to slot %d (%s) -- %s, %zu bytes\n", slot, s.timeStr.c_str(),
                path.c_str(), bytes.size());
    return true;
}

std::string MenuStack::LoadGameFromSlot(int slot) {
    if (slot < 0 || slot >= kSaveSlotCount) return "";
    const std::string path = SlotPath(slot);
    std::ifstream in(path, std::ios::binary);
    if (!in) return "";
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)),
                               std::istreambuf_iterator<char>());
    std::vector<sk::SaveArchive::Record> records;
    if (!sk::SaveArchive::Parse(bytes, records)) {
        // The real open path wipes an archive whose size field disagrees
        // with the file and starts over -- the "SaveCorrupted" case.
        std::printf("  [MenuStack] slot %d: %s is corrupt\n", slot, path.c_str());
        return "";
    }
    const sk::SaveArchive::Record* member = sk::SaveArchive::Find(records, sk::kCharacterMemberName);
    if (!member) {
        std::printf("  [MenuStack] slot %d: no %s member\n", slot, sk::kCharacterMemberName);
        return "";
    }
    sk::SaveStream stream;
    stream.Reset(member->data);
    sk::SavedEntity record;
    record.kind = sk::SavedEntityKind::Player;
    // Nothing on the wire says what class a nested record is -- the real
    // loader resolves it from the typeId through entities.txt. This port
    // writes every inventory child under one class, so it reads them back
    // under the same one. See player_save.cpp.
    record.Read(stream, [](int32_t) { return PlayerExecutable::kInventoryChildKind; });
    if (stream.failed()) {
        std::printf("  [MenuStack] slot %d: %s is truncated\n", slot, sk::kCharacterMemberName);
        return "";
    }
    m_Player->ApplySaveRecord(record, *this);
    m_CurrentLevel = record.character.levelName;
    // Post-M120: `FUN_1001a970` copies the slot over `current.sav`, so the
    // session's level members become exactly the slot's -- every
    // `<name>.dat` it carries, and nothing the session had before.
    m_LevelStates.clear();
    const std::string characterMember = LowerLevelName(sk::kCharacterMemberName);
    constexpr const char* kLevelSuffix = ".dat";
    for (const sk::SaveArchive::Record& r : records) {
        const std::string name = LowerLevelName(r.name);
        if (name == characterMember || name.size() <= 4 ||
            name.compare(name.size() - 4, 4, kLevelSuffix) != 0) {
            continue;
        }
        m_LevelStates[name.substr(0, name.size() - 4)] = r.data;
    }
    m_DiscardDepartingLevel = true;
    // M91: put the player back where the save found them. The engine has
    // one mechanism for "arrive somewhere other than the .ent start
    // record" -- the SetCameraStart override GameEngine_InitLevel's
    // entity pass consumes (see ArmCameraStart) -- and this is the second
    // thing that arms it. Roll is not a channel this port's camera has;
    // pitch is deliberately left level, because the engine's own auto-aim
    // recomputes it from the first frame of play anyway (M72).
    //
    // A save written before M91 carries zeroes here and would drop the
    // player at the world origin, so an all-zero placement falls back to
    // the zone's own start record rather than being trusted.
    if (record.entity.x != 0 || record.entity.y != 0) {
        ArmCameraStart(record.entity.x, record.entity.y, record.entity.z, 0, record.entity.yaw, 0);
    }
    std::printf("  [MenuStack] loaded slot %d -- \"%s\", level \"%s\", at (%d,%d,%d) heading %d\n",
                slot, record.player.characterName.c_str(), m_CurrentLevel.c_str(), record.entity.x,
                record.entity.y, record.entity.z, record.entity.yaw & 0xffff);
    return m_CurrentLevel;
}

void MenuStack::DeleteGame(int slot) {
    if (slot < 0 || slot >= kSaveSlotCount) return;
    m_SaveSlots[static_cast<size_t>(slot)] = SaveSlot{};
    std::remove(SlotPath(slot).c_str());
}

void MenuStack::DeleteAllGames() {
    for (int i = 0; i < kSaveSlotCount; ++i) DeleteGame(i);
    // M99: the same case goes on to unlink its seven named files
    // (game_config.h lists them), of which this build only ever writes
    // `dragonstar.set`, and then raises `engine+0x14a78` so nothing writes
    // it back this session.
    if (!m_ConfigPath.empty()) std::remove(m_ConfigPath.c_str());
    m_ConfigSaveDisabled = true;
}

bool MenuStack::SetLanguage(int language) {
    const int previous = m_Language;
    m_Language = language;
    if (!m_Strings) return true;
    sk::StringTable loaded;
    if (!loaded.Load(m_ScriptRoot + "/stringtable." + LanguageFileSuffix(language))) {
        m_Language = previous;
        return false;
    }
    *m_Strings = std::move(loaded);
    return true;
}

bool MenuStack::SaveConfig() {
    if (m_ConfigSaveDisabled) return true;
    // No settings file attached -- every headless test. Nothing to keep, so
    // nothing failed; reporting failure would turn each QuitGame() into the
    // SaveConfigFailed screen.
    if (m_ConfigPath.empty()) return true;
    sk::GameConfig config;
    if (m_Input) {
        config.CaptureBindings(*m_Input);
    } else {
        config.CaptureBindings(sk::InputState());
    }
    config.language = m_Language;
    if (m_Audio) {
        config.soundVolume = m_Audio->sfxVolumePercent();
        config.musicVolume = m_Audio->musicVolumePercent();
    }
    config.muteOnCall = m_MuteOnCall;
    return config.Save(m_ConfigPath);
}

std::string MenuStack::GetSavedTimeStr(int slot) const {
    if (slot < 0 || slot >= kSaveSlotCount) return "";
    return m_SaveSlots[static_cast<size_t>(slot)].timeStr;
}

void MenuStack::RequestGameStart(std::string zoneName) {
    // M107: a New Game grants **no** inventory. This used to call
    // PlayerExecutable::LoadStartingInventory here, which handed every new
    // character a club, a chain coif and a loaf of bread -- a real-data
    // fixture from M10 that was never the game's own starting kit and had
    // been visible to the player ever since. See player_executable.h for
    // the four independent places that show the original grants nothing,
    // and where the dagger and Blaze actually come from (world pickups
    // placed in azra.ent).
    m_GameStartRequested = true;
    m_RequestedZone = std::move(zoneName);
}

void MenuStack::ShowCredits() {
    // M127: `FUN_1006b168` (engine/credits_roll.h). Re-read on every visit
    // -- the close frees the list -- one `fgets(buf, 0x100)` at a time, with
    // '\r' and '\n' kept as spaces. No file, no screen: the engine waits
    // 10ms and leaves the screen mode alone.
    m_CreditsLines.clear();
    std::ifstream f(m_ScriptRoot + "/credits.txt", std::ios::binary);
    if (!f) return;
    std::string raw;
    char ch = 0;
    while (f.get(ch)) {
        raw.push_back(ch);
        if (ch == '\n' || raw.size() == 0xff) {
            m_CreditsLines.push_back(sk::CreditsLineFromRaw(std::move(raw)));
            raw.clear();
        }
    }
    if (!raw.empty()) m_CreditsLines.push_back(sk::CreditsLineFromRaw(std::move(raw)));
    m_CreditsActive = true;
}

}  // namespace sk_bindings
