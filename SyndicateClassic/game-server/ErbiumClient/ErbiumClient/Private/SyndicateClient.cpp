#include "pch.h"
#include <cmath>
#include <string>
#include <vector>
#include <unordered_map>
#include <cstdlib>
#include <cctype>
#include <cstdarg>
#include <cwctype>
#include <cstring>
#include "MouseCoalesce.h"
#include <shellapi.h>

// SyndicateClient.dll: client-side mods the launcher loads into Fortnite when one of them is turned on.
//   * Custom field of view, every season (below).
//   * Turbo build, every season (Pre-season to Season 2 have no turbo building): see TurboScan().
//   * Edit on release, every season: see EditTick().
// What it does is written to %LOCALAPPDATA%\ProjectTilted\syndicate-client.log (the folder keeps its old name:
// the prebuilt SyndicatePadAssist.dll reads it).
//
// Custom field of view (Pre-season 1.7.2 to Season X 10.31).
//
// The launcher writes the wanted FOV (degrees) to %LOCALAPPDATA%\ProjectTilted\fov.txt and loads this
// module into Fortnite when a value is set. The module reads that file once a second, so a new value
// from the launcher applies straight away.
//
// How it works: the engine draws the local player's view with APlayerCameraManager::GetFOVAngle(),
// which returns LockedFOV when it is above zero and the camera mode's FOV otherwise (that is how the
// engine's own "fov" console command works). LockedFOV is not a reflected property; it sits right
// after DefaultFOV, so its offset is DefaultFOV + 4. That is only trusted when DefaultOrthoWidth sits
// exactly 8 bytes after DefaultFOV (the layout DefaultFOV, LockedFOV, DefaultOrthoWidth); otherwise
// the module does nothing and says so in syndicate-client.log.
//
// Aiming down sights and scopes: the camera mode lowers its own FOV while you aim. When the camera's
// FOV drops below 92% of its normal (hip) value, the lock is released so the game's zoom works, and it
// is set again when you stop aiming.
//
// Everything that touches game objects runs on the game thread: a WH_GETMESSAGE hook on the game window
// runs Apply() when this module posts its message (about 60 times a second).
namespace {
    constexpr UINT ApplyMessage = WM_APP + 0x4F0;
    constexpr UINT ConsoleMessage = WM_APP + 0x4F1; // the in-game console tick (once a second), see ConsoleTick()
    constexpr UINT StwLobbyMessage = WM_APP + 0x4F2; // the Save the World lobby check (twice a second), see StwLobbyTick()
    constexpr UINT StoreTabMessage = WM_APP + 0x4F3; // keeps the lobby's STORE tab on (every 2 seconds), see StoreTabTick()
    constexpr UINT WidgetMessage = WM_APP + 0x4F4; // the shown widget list, only on Ctrl+Shift+F7, see WidgetListWrite()
    constexpr UINT RenameMessage = WM_APP + 0x4F5; // the lobby tiles' names (remade modes, live event; once a second), see RemadeNamesTick()
    HMODULE SelfModule = nullptr;
    HWND GameWindow = nullptr;
    HHOOK MessageHook = nullptr;

    // Dev input (fly, turbo, edit-on-release) is accepted when the game is the foreground window, OR when the game is
    // docked in Syndicate Studio and the Studio launcher that owns it is foreground. This makes the controls work while
    // the game is embedded in the Studio (previously they were dead because the launcher, not the game, had focus).
    // Any other app in front still blocks input, so our keys never fire while you are in a different program.
    bool GameHasInput() {
        if (!GameWindow) return false;
        const HWND Fg = GetForegroundWindow();
        if (Fg == GameWindow) return true;
        const HWND Owner = GetWindow(GameWindow, GW_OWNER); // the Studio launcher when docked; null otherwise
        return Owner != nullptr && Fg == Owner;
    }

    std::wstring DataFile(const wchar_t* Name) {
        wchar_t Base[MAX_PATH]{};
        if (!GetEnvironmentVariableW(L"LOCALAPPDATA", Base, MAX_PATH)) return L"";
        return std::wstring(Base) + L"\\ProjectTilted\\" + Name;
    }
    void LogLine(const char* Text) {
        FILE* Out = nullptr; auto File = DataFile(L"syndicate-client.log");
        if (!File.empty() && _wfopen_s(&Out, File.c_str(), L"a") == 0 && Out) {
            SYSTEMTIME T; GetLocalTime(&T);
            fprintf(Out, "%02d:%02d:%02d pid=%lu %s\n", T.wHour, T.wMinute, T.wSecond, GetCurrentProcessId(), Text); fclose(Out);
        }
    }
    void Log(const char* Text) {
        static int Lines = 0; if (++Lines > 400) return; // a few lines per launch is all that is needed
        LogLine(Text);
    }

    // All actors of a class: the parameters are laid out by name and the game's own result array is copied out and
    // freed here, instead of going through the SDK's generic Call() with a pointer to our array.
    struct ActorList {
        std::vector<AActor*> Items;
        int Num() const { return int(Items.size()); }
        AActor* operator[](int i) const { return Items[size_t(i)]; }
    };
    // A function library's static UFUNCTION (GameplayStatics, AssetRegistryHelpers), run on the library's default
    // object. This module starts while the game is still loading, and the SDK's cached default object
    // (UGameplayStatics::GetDefaultObj) stays null for the whole session when it is first asked too early. That stopped
    // the in-game console, the Save the World locker and the Save the World lobby fallback on 4.5 to 9.40 ("reading
    // 0x10" faults). So the default object is looked up here, checked (it must be an object of that class) and, when
    // the SDK has none, found in the object list (at most once a second). Nothing is called while there is none: Call
    // says false and the caller tries again later. (Running the function on the class object instead made Season 5's
    // registry and SpawnObject answer nothing, and Season 5 crashed after it.)
    const UObject* LibDefaultRead(const UClass* Class) {
        __try { const UObject* Cdo = Class->GetDefaultObj(); return Cdo && Cdo->Class == Class ? Cdo : nullptr; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
    }
    struct LibFunction {
        const UClass* Class = nullptr; UFunction* Fn = nullptr;
        mutable const UObject* Cdo = nullptr; mutable ULONGLONG NextScan = 0;
        explicit operator bool() const { return Fn != nullptr; }
        const UObject* Object() const {
            if (Cdo || !Class) return Cdo;
            Cdo = LibDefaultRead(Class);
            if (!Cdo && GetTickCount64() >= NextScan) { NextScan = GetTickCount64() + 1000; Cdo = SDK::DefaultObjImpl(Class, ""); }
            return Cdo;
        }
        bool Call(void* Params) const {
            const UObject* O = Object();
            if (!O || !Fn) return false;
            O->ProcessEvent(Fn, Params);
            return true;
        }
    };
    LibFunction FindLibFunction(const char* ClassName, const char* Name) {
        LibFunction Out; Out.Class = FindClass(ClassName);
        if (!Out.Class) return Out;
        const std::wstring Wide(Name, Name + strlen(Name)); const FName Want(Wide.c_str());
        for (const UStruct* S = (const UStruct*)Out.Class; S && !Out.Fn; S = (const UStruct*)S->GetSuper())
            for (const UField* F = S->GetChildren(); F; F = F->GetNext())
                if ((F->Class->GetCastFlags() & 0x80000) && F->GetName() == Want) { Out.Fn = (UFunction*)F; break; }
        return Out;
    }
    // UGameplayStatics::SpawnObject(ObjectClass, Outer) through FindLibFunction. Null when it could not be called yet.
    UObject* LibSpawnObject(const UClass* ObjectClass, const UObject* Outer) {
        static LibFunction Fn; if (!Fn) Fn = FindLibFunction("GameplayStatics", "SpawnObject");
        if (!Fn || !ObjectClass) return nullptr;
        struct { const UClass* ObjectClass; const UObject* Outer; UObject* ReturnValue; } Params{ ObjectClass, Outer, nullptr };
        if (!Fn.Call(&Params)) return nullptr;
        return Params.ReturnValue;
    }
    // The game's world (the viewport's) has been the same one for Ms milliseconds. The game pumps window messages while
    // it loads a map, so the message ticks also run inside the engine's own LoadMap (at startup: frame 0). Creating
    // objects or calling game functions there broke Season 5: the Save the World locker failed part-way and the game
    // later crashed in garbage collection ("Unexpected concurency while adding new object", or faults the moment the
    // game mode screen opened, which stayed empty). Each caller keeps its own WorldSettle.
    struct WorldSettle { const UObject* Seen = nullptr; ULONGLONG Since = 0; };
    const UObject* ViewportWorld() {
        auto Engine = UEngine::GetEngine();
        auto Viewport = Engine ? Engine->GameViewport : nullptr;
        return Viewport ? (const UObject*)Viewport->World : nullptr;
    }
    bool WorldSettled(WorldSettle& S, ULONGLONG Ms) {
        const UObject* World = ViewportWorld();
        if (!World) { S.Seen = nullptr; return false; }
        if (World != S.Seen) { S.Seen = World; S.Since = GetTickCount64(); return false; }
        return GetTickCount64() - S.Since >= Ms;
    }
    // Whether LibSpawnObject can run yet (GameplayStatics has its default object).
    bool LibSpawnReady() {
        static LibFunction Fn; if (!Fn) Fn = FindLibFunction("GameplayStatics", "SpawnObject");
        return Fn && Fn.Object();
    }
    void SyndicateAllActors(UWorld* World, const UClass* Class, ActorList& Out) {
        Out.Items.clear();
        static UObject* Lib = nullptr; static UFunction* Fn = nullptr; static int32 WorldOff = -1, ClassOff = -1, OutOff = -1; static uint32 Size = 0; static bool Tried = false;
        if (!Tried) {
            Tried = true;
            Lib = (UObject*)UGameplayStatics::GetDefaultObj(); Fn = Lib ? Lib->GetFunction("GetAllActorsOfClass") : nullptr;
            if (Fn) { auto P = Fn->GetParamsNamed(); Size = uint32(P.Size);
                for (auto& M : P.NameOffsetMap) { if (M.Name == "WorldContextObject") WorldOff = int32(M.Offset); else if (M.Name == "ActorClass") ClassOff = int32(M.Offset); else if (M.Name == "OutActors") OutOff = int32(M.Offset); } }
            if (!Fn || WorldOff < 0 || ClassOff < 0 || OutOff < 0 || Size > 256) Log("actors: GetAllActorsOfClass parameters not found (markers, aim assist and squad bars skip this season)");
        }
        if (!Fn || !World || !Class || WorldOff < 0 || ClassOff < 0 || OutOff < 0 || Size > 256) return;
        alignas(16) uint8_t Buf[256]{};
        *(UWorld**)(Buf + WorldOff) = World; *(const UClass**)(Buf + ClassOff) = Class;
        Lib->ProcessEvent(Fn, Buf);
        auto& Arr = *(TArray<AActor*>*)(Buf + OutOff);
        Out.Items.reserve(size_t(Arr.Num() > 0 ? Arr.Num() : 0));
        for (int i = 0; i < Arr.Num(); ++i) Out.Items.push_back(Arr[i]);
        Arr.Free(); // the game's own allocation
    }
    // Wanted FOV, read by the background thread, used on the game thread. 0 = off (game default).
    volatile LONG WantedTimes100 = 0;
    void ReadSetting() {
        float Value = 0.f; FILE* In = nullptr; auto File = DataFile(L"fov.txt");
        if (!File.empty() && _wfopen_s(&In, File.c_str(), L"r") == 0 && In) { if (fscanf_s(In, "%f", &Value) != 1) Value = 0.f; fclose(In); }
        if (!(Value >= 60.f && Value <= 130.f)) Value = 0.f;
        const LONG Before = InterlockedExchange(&WantedTimes100, LONG(Value * 100.f));
        if (Before != LONG(Value * 100.f)) { char Line[80]; snprintf(Line, sizeof(Line), "setting: FOV %.0f%s", double(Value), Value > 0 ? "" : " (game default)"); Log(Line); }
    }

    // ---- Turbo build (every season) ---------------------------------------------------------------
    // Later seasons place a piece again and again while you hold the place button in build mode; Pre-season
    // to Season 2 place one per click (in later seasons this simply adds to the game's own turbo build). With turbo build on (%LOCALAPPDATA%\ProjectTilted\turbo-build-on.txt),
    // while a building piece (wall, floor, stairs, roof) is in your hands and the left mouse button is held,
    // the button is released and pressed again every TurboEveryMs. Only building pieces: never a gun (no
    // rapid fire) and never the edit tool.
    constexpr ULONGLONG TurboFirstMs = 150, TurboEveryMs = 60;
    volatile LONG TurboOn = 0, InBuildMode = 0;
    // The real left button, from a low-level hook that flags injected input. GetAsyncKeyState cannot tell our own
    // injected turbo clicks from a real press, so a race could latch the button "down" forever (stuck / spamming).
    volatile LONG PhysicalLDown = 0, MouseHookOk = 0;
    LRESULT CALLBACK MouseLLProc(int Code, WPARAM W, LPARAM L) {
        if (Code == HC_ACTION) {
            auto Info = (MSLLHOOKSTRUCT*)L;
            if (Info && !(Info->flags & LLMHF_INJECTED)) {
                if (W == WM_LBUTTONDOWN) InterlockedExchange(&PhysicalLDown, 1);
                else if (W == WM_LBUTTONUP) InterlockedExchange(&PhysicalLDown, 0);
            }
        }
        return CallNextHookEx(nullptr, Code, W, L);
    }
    // The low-level hook sits in front of every mouse event on the whole PC (8000 a second with a high polling
    // rate mouse), so it is only installed while turbo build is on, and taken off again when it is turned off.
    DWORD WINAPI MouseHookLoop(void*) {
        HHOOK Hook = nullptr; int Failed = 0;
        for (;;) {
            if (TurboOn && !Hook && Failed < 3) {
                Hook = SetWindowsHookExW(WH_MOUSE_LL, MouseLLProc, SelfModule, 0);
                if (!Hook) { if (++Failed == 3) Log("turbo: physical mouse hook not installed; falling back to key state"); }
                else { InterlockedExchange(&PhysicalLDown, (GetAsyncKeyState(VK_LBUTTON) & 0x8000) ? 1 : 0); InterlockedExchange(&MouseHookOk, 1); Log("turbo: physical mouse tracking on (no more stuck clicks)"); }
            } else if (!TurboOn && Hook) {
                UnhookWindowsHookEx(Hook); Hook = nullptr; InterlockedExchange(&MouseHookOk, 0); InterlockedExchange(&PhysicalLDown, 0);
            }
            // Hook callbacks are delivered while this thread waits for messages.
            MsgWaitForMultipleObjects(0, nullptr, FALSE, 500, QS_ALLINPUT);
            MSG Msg; while (PeekMessageW(&Msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&Msg); DispatchMessageW(&Msg); }
        }
    }
    void ReadTurbo() {
        auto File = DataFile(L"turbo-build-on.txt");
        const bool On = !File.empty() && GetFileAttributesW(File.c_str()) != INVALID_FILE_ATTRIBUTES;
        if (InterlockedExchange(&TurboOn, On ? 1 : 0) != (On ? 1 : 0)) Log(On ? "turbo build on" : "turbo build off");
    }
    int32 PcPawn = -2, PawnWeapon = -2, WeaponDataOff = -2;
    // Build mode is shared with SyndicatePadAssist.dll (controller turbo build) through a small named mapping (its
    // name stays as the prebuilt SyndicatePadAssist.dll opens it):
    // Local\TiltedClientState_<pid>: LONG 0 = 1 while a building piece is in hand and turbo build is on,
    // LONG 1 = 1 while the edit tool is in hand and edit on release is on (controller edit on release).
    volatile LONG* SharedBuildMode = nullptr;
    void PublishBuildMode(LONG Value, LONG Editing = 0) {
        if (!SharedBuildMode) {
            wchar_t Name[64]; swprintf_s(Name, L"Local\\TiltedClientState_%lu", GetCurrentProcessId());
            if (HANDLE Map = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, 64, Name))
                SharedBuildMode = (volatile LONG*)MapViewOfFile(Map, FILE_MAP_ALL_ACCESS, 0, 0, 64); // kept open for the process lifetime
        }
        if (SharedBuildMode) { InterlockedExchange(SharedBuildMode, Value); InterlockedExchange(SharedBuildMode + 1, Editing); }
    }
    // The local player's pawn (game thread), or null.
    UObject* LocalPawn() {
        auto World = UWorld::GetWorld();
        auto Instance = World ? World->OwningGameInstance : nullptr;
        if (Instance) for (auto Player : Instance->LocalPlayers) {
            auto PC = Player ? (UObject*)Player->PlayerController : nullptr;
            if (!PC) continue;
            if (PcPawn == -2) { PcPawn = int32(PC->GetOffset("AcknowledgedPawn")); if (PcPawn < 0) PcPawn = int32(PC->GetOffset("Pawn")); }
            return PcPawn >= 0 ? *(UObject**)(__int64(PC) + PcPawn) : nullptr;
        }
        return nullptr;
    }
    // Aiming down sights / scoped: the pawn's replicated bIsTargeting bit.
    class TargetingPawn : public UObject { public: DEFINE_BITFIELD_PROP(bIsTargeting); };
    // Game thread: is a building piece in the local player's hands?
    volatile LONG EditOn = 0, InEditTool = 0; // edit on release (see EditTick); InEditTool = the edit tool is in hand
    volatile LONG ResetOn = 0; // reset on release: let go of the edit key without picking tiles and the piece resets to a full wall
    // Counts finished TurboScan passes, so edit on release can tell a fresh InEditTool reading from a stale one
    // (the scan runs on the game thread; a hitch can leave InEditTool a few frames behind the real held item).
    volatile LONG ScanSeq = 0;
    void TurboScan() {
        if (!TurboOn && !EditOn && !ResetOn) { InBuildMode = 0; InEditTool = 0; PublishBuildMode(0); InterlockedIncrement(&ScanSeq); return; }
        bool Build = false, Edit = false;
        auto World = UWorld::GetWorld();
        auto Instance = World ? World->OwningGameInstance : nullptr;
        if (Instance) for (auto Player : Instance->LocalPlayers) {
            auto PC = Player ? (UObject*)Player->PlayerController : nullptr;
            if (!PC) continue;
            if (PcPawn == -2) { PcPawn = int32(PC->GetOffset("AcknowledgedPawn")); if (PcPawn < 0) PcPawn = int32(PC->GetOffset("Pawn")); }
            auto Pawn = PcPawn >= 0 ? *(UObject**)(__int64(PC) + PcPawn) : nullptr;
            if (Pawn) {
                if (PawnWeapon == -2) PawnWeapon = int32(Pawn->GetOffset("CurrentWeapon"));
                auto Weapon = PawnWeapon >= 0 ? *(UObject**)(__int64(Pawn) + PawnWeapon) : nullptr;
                if (Weapon) {
                    if (WeaponDataOff == -2) WeaponDataOff = int32(Weapon->GetOffset("WeaponData"));
                    auto Data = WeaponDataOff >= 0 ? *(UObject**)(__int64(Weapon) + WeaponDataOff) : nullptr;
                    // Building pieces are BuildingItemData_Wall / _Floor / _Stair_W / _RoofS; the edit tool is EditTool.
                    if (Data) {
                        const std::string Item = Data->Name.ToString().c_str();
                        // "contains", not "starts with": newer seasons (Season 4+) prefix the build-piece data name
                        // (e.g. Athena_BuildingItemData_Wall), so a starts-with check missed them and turbo build
                        // never engaged there. The edit tool is excluded below.
                        Build = Item.find("BuildingItemData") != std::string::npos;
                        Edit = Item.find("EditTool") != std::string::npos;
                        static std::string LastItem;
                        static int HoldLogs = 0; // only the first few: they used to fill the whole log (it stops at 200 lines)
                        if (Item != LastItem && HoldLogs < 15) { ++HoldLogs; LastItem = Item; char Line[160]; snprintf(Line, sizeof(Line), "holding %s (%s)", Item.c_str(), Build ? "building piece" : Edit ? "edit tool" : "not a building piece"); Log(Line); }
                    }
                }
            }
            break; // the first local player is the one on screen
        }
        Build = Build && TurboOn;
        InterlockedExchange(&InBuildMode, Build ? 1 : 0);
        InterlockedExchange(&InEditTool, Edit ? 1 : 0);
        PublishBuildMode(Build ? 1 : 0, Edit && (EditOn || ResetOn) ? 1 : 0);
        InterlockedIncrement(&ScanSeq);
    }
    // Background thread, every ~16 ms.
    ULONGLONG NextTurbo = 0;
    void TurboTick() {
        const ULONGLONG Now = GetTickCount64();
        // The physical button from the hook; only fall back to key state if the hook could not be installed. Using
        // GetAsyncKeyState here is what let a turbo-injected DOWN keep "holding" after you let go.
        const bool Down = MouseHookOk ? (PhysicalLDown != 0) : ((GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0);
        const bool Holding = TurboOn && InBuildMode && GameHasInput() && Down;
        if (!Holding) { NextTurbo = Now + TurboFirstMs; return; }
        if (Now < NextTurbo) return;
        NextTurbo = Now + TurboEveryMs;
        // Up and down in one batch: the button stays held as far as your hand is concerned, the game sees a new press.
        INPUT Click[2]{}; Click[0].type = Click[1].type = INPUT_MOUSE;
        Click[0].mi.dwFlags = MOUSEEVENTF_LEFTUP; Click[1].mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
        const UINT Sent = SendInput(2, Click, sizeof(INPUT));
        static int Logged = 0;
        if (Logged < 3) { ++Logged; char Line[80]; snprintf(Line, sizeof(Line), "turbo: re-pressed place (%u of 2 inputs sent)", Sent); Log(Line); }
    }


    bool FlagFile(const wchar_t* Name) { auto File = DataFile(Name); return !File.empty() && GetFileAttributesW(File.c_str()) != INVALID_FILE_ATTRIBUTES; }
    std::string ReadSmallFile(const wchar_t* Name) {
        char Text[64]{}; FILE* In = nullptr; auto File = DataFile(Name);
        if (!File.empty() && _wfopen_s(&In, File.c_str(), L"r") == 0 && In) { fgets(Text, sizeof(Text), In); fclose(In); }
        std::string Out = Text; while (!Out.empty() && (Out.back() == '\n' || Out.back() == '\r' || Out.back() == ' ')) Out.pop_back();
        return Out;
    }
    // Diagnostic switches, read once at start from the first line of %LOCALAPPDATA%\ProjectTilted\client-off.txt:
    // words naming the parts of this module not to start ("off" = all of it; see DllMain and Start). For finding which
    // part of it a problem in the game comes from. No file, or other words, change nothing.
    std::string ClientOffWords;
    bool PartOff(const char* Part) {
        const std::string Want = Part; size_t At = 0;
        while (At < ClientOffWords.size()) {
            size_t End = ClientOffWords.find_first_of(" ,;", At); if (End == std::string::npos) End = ClientOffWords.size();
            if (ClientOffWords.compare(At, End - At, Want) == 0) return true;
            At = End + 1;
        }
        return false;
    }

    // ---- Edit on release (every season) ----------------------------------------------------------
    // With edit-release-on.txt: hold your edit key, pick the tiles with the left mouse button, let go of the
    // edit key and the edit is confirmed (this module presses the edit key once more for you, the same way
    // you would confirm by hand). Only the press that OPENED edit mode confirms when it ends: a press made
    // while edit mode was already open is a confirm of its own and is left alone. Unless edit-release-any.txt
    // exists, nothing is confirmed when no tile was picked while the key was held (you stay in edit mode).
    // The key is the one in edit-key.txt ("key:<virtual key>" or "mouse:middle|x1|x2", default G) and must
    // match your edit key in Fortnite. Keyboard and mouse only.
    volatile LONG EditAnyTile = 0, EditKeyCode = 'G', EditSelectRelease = 1, NativeSelectBridge = 0;
    void ReadEdit() {
        const bool On = FlagFile(L"edit-release-on.txt");
        // Also confirm when you let go of select (the left mouse button that picks the tiles). On unless
        // edit-release-select-off.txt exists.
        const LONG Select = FlagFile(L"edit-release-select-off.txt") ? 0 : 1;
        if (InterlockedExchange(&EditSelectRelease, Select) != Select && On) Log(Select ? "edit on release: also confirms when select is let go" : "edit on release: select release does not confirm");
        InterlockedExchange(&EditAnyTile, FlagFile(L"edit-release-any.txt") ? 1 : 0);
        // Season X: SyndicateConsoleRecovery.dll confirms natively when select is let go (ClientEditRelease.h) and
        // signals that with this event. A second, key-press confirm from here on the same release reopened the edit
        // when it landed after the native one, so select release is left to the native bridge there.
        {
            wchar_t Name[64]; swprintf_s(Name, L"Local\\SyndicateEditBridge_%lu", GetCurrentProcessId());
            HANDLE Bridge = OpenEventW(SYNCHRONIZE, FALSE, Name);
            const LONG Native = Bridge ? 1 : 0;
            if (Bridge) CloseHandle(Bridge);
            if (InterlockedExchange(&NativeSelectBridge, Native) != Native && Native) Log("edit on release: Season X native select-release confirm is active; this module only handles the edit key");
        }
        LONG Vk = 'G'; // Fortnite's default edit key
        const std::string Key = ReadSmallFile(L"edit-key.txt");
        if (Key == "mouse:middle") Vk = VK_MBUTTON;
        else if (Key == "mouse:x1") Vk = VK_XBUTTON1;
        else if (Key == "mouse:x2") Vk = VK_XBUTTON2;
        else if (Key.rfind("key:", 0) == 0) { const int Code = atoi(Key.c_str() + 4); if (Code > 7 && Code < 255) Vk = Code; }
        const LONG BeforeKey = InterlockedExchange(&EditKeyCode, Vk);
        const LONG Before = InterlockedExchange(&EditOn, On ? 1 : 0);
        if (Before != (On ? 1 : 0) || (On && BeforeKey != Vk)) {
            char Line[96]; snprintf(Line, sizeof(Line), On ? "edit on release on (edit key vk %ld%s)" : "edit on release off", Vk, EditAnyTile ? ", confirms without a tile too" : ""); Log(Line);
        }
        // Reset on release: shares the same edit key as the trigger. When you let go of it without picking any tile,
        // Syndicate fires Fortnite's Reset Building Edit (right mouse) and then confirms, so the piece snaps back to a full
        // wall (an "edit peek" that always resets). On unless reset-release-on.txt is absent.
        const bool Reset = FlagFile(L"reset-release-on.txt");
        const LONG BeforeReset = InterlockedExchange(&ResetOn, Reset ? 1 : 0);
        if (BeforeReset != (Reset ? 1 : 0)) Log(Reset ? "reset on release on (piece resets to a full wall when you let go without editing)" : "reset on release off");
    }
    void SendEditPress(LONG Vk) {
        INPUT Press[2]{};
        if (Vk == VK_MBUTTON || Vk == VK_XBUTTON1 || Vk == VK_XBUTTON2) {
            Press[0].type = Press[1].type = INPUT_MOUSE;
            if (Vk == VK_MBUTTON) { Press[0].mi.dwFlags = MOUSEEVENTF_MIDDLEDOWN; Press[1].mi.dwFlags = MOUSEEVENTF_MIDDLEUP; }
            else {
                Press[0].mi.dwFlags = MOUSEEVENTF_XDOWN; Press[1].mi.dwFlags = MOUSEEVENTF_XUP;
                Press[0].mi.mouseData = Press[1].mi.mouseData = Vk == VK_XBUTTON1 ? XBUTTON1 : XBUTTON2;
            }
        } else {
            const UINT Scan = MapVirtualKeyW(UINT(Vk), MAPVK_VK_TO_VSC_EX);
            for (int i = 0; i < 2; ++i) {
                Press[i].type = INPUT_KEYBOARD; Press[i].ki.wVk = WORD(Vk); Press[i].ki.wScan = WORD(Scan & 0xFF);
                Press[i].ki.dwFlags = (Scan ? KEYEVENTF_SCANCODE : 0) | ((Scan & 0xFF00) ? KEYEVENTF_EXTENDEDKEY : 0) | (i == 1 ? KEYEVENTF_KEYUP : 0);
            }
        }
        // Held for a moment so the game sees it on a frame even at a low frame rate.
        SendInput(1, &Press[0], sizeof(INPUT)); Sleep(30); SendInput(1, &Press[1], sizeof(INPUT));
    }
    // Fortnite's default "Reset Building Edit" is the right mouse button: a quick click clears the tile selection
    // back to the original full piece while the edit tool stays in hand.
    void SendRightClick() {
        INPUT Click[2]{};
        Click[0].type = Click[1].type = INPUT_MOUSE;
        Click[0].mi.dwFlags = MOUSEEVENTF_RIGHTDOWN;
        Click[1].mi.dwFlags = MOUSEEVENTF_RIGHTUP;
        SendInput(1, &Click[0], sizeof(INPUT)); Sleep(20); SendInput(1, &Click[1], sizeof(INPUT));
    }
    // InEditTool comes from the game thread (TurboScan), a frame or more behind the real held item. Waits until the
    // scan has run Passes more times (or MaxMs passed), so a decision is made on a reading taken after the event.
    bool WaitForScans(LONG Passes, DWORD MaxMs) {
        const LONG Start = ScanSeq; const ULONGLONG Until = GetTickCount64() + MaxMs;
        while (ScanSeq - Start < Passes) { if (GetTickCount64() >= Until) return false; Sleep(2); }
        return true;
    }
    bool EditKeyHeld = false, EditOpenedByPress = false, EditPickedTile = false, SelectHeld = false, SelectInEdit = false;
    ULONGLONG EditIgnoreUntil = 0;
    static int EditLogs = 0; // edit lines in the log (shared cap, so a long session still shows what happened)
    void EditLog(const char* Text) { if (EditLogs < 40) { ++EditLogs; Log(Text); } }
    // Confirm the open edit with one press of the edit key, but only while the edit is really still open: if the game
    // (Fortnite's own confirm, the native Season X bridge, a broken piece) already closed it, the press would OPEN
    // edit mode again and leave you stuck in it. After the press, check that the edit closed; a press the game
    // dropped (a hitch, a low frame rate) is sent once more, so you are never left holding the edit tool.
    bool ConfirmEdit(LONG Vk, const char* Why) {
        WaitForScans(2, 120);
        if (!InEditTool) { EditLog("edit on release: the edit was already closed, no confirm sent"); return false; }
        SendEditPress(Vk);
        EditIgnoreUntil = GetTickCount64() + 150;
        EditLog(Why);
        for (int Try = 0; Try < 2; ++Try) {
            const ULONGLONG Until = GetTickCount64() + 500;
            while (InEditTool && GetTickCount64() < Until) Sleep(4);
            if (!InEditTool) return true;
            // Still in edit after half a second. Only trust that on fresh scans, and never press for you while you
            // are pressing the edit key or select yourself.
            if (!WaitForScans(4, 300) || !InEditTool) return true;
            if ((GetAsyncKeyState(int(Vk)) & 0x8000) || (GetAsyncKeyState(VK_LBUTTON) & 0x8000)) return true;
            if (Try == 1) { EditLog("edit on release: the edit stayed open after two confirms; left as it is"); return false; }
            SendEditPress(Vk);
            EditIgnoreUntil = GetTickCount64() + 150;
            EditLog("edit on release: the game missed the confirm, pressed the edit key again");
        }
        return true;
    }
    // Select release: in edit mode, press the left mouse button to pick tiles, let go and the edit is confirmed
    // (the edit key is pressed for you). While the edit key itself is still held, its own release confirms.
    void SelectTick(ULONGLONG Now, LONG Vk, bool EditKeyDown) {
        const bool Down = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
        if (!EditSelectRelease || NativeSelectBridge) { SelectHeld = Down; SelectInEdit = false; return; }
        if (Down && !SelectHeld) { SelectHeld = true; SelectInEdit = InEditTool != 0; }
        else if (Down) { if (InEditTool) SelectInEdit = true; } // edit mode opened while select was held
        else if (SelectHeld) {
            SelectHeld = false;
            const bool Confirm = SelectInEdit && InEditTool && !EditKeyDown;
            SelectInEdit = false;
            if (!Confirm) return;
            Sleep(40); // let the game take the tile stroke first
            ConfirmEdit(Vk, "edit on release: confirmed (select let go)");
        }
    }
    // Its own thread, every 4 ms (a key press is never shorter than that).
    void EditTick() {
        const ULONGLONG Now = GetTickCount64();
        if ((!EditOn && !ResetOn) || !GameHasInput()) { EditKeyHeld = false; SelectHeld = false; SelectInEdit = false; return; }
        if (Now < EditIgnoreUntil) return; // our own confirm press is going through
        const LONG Vk = EditKeyCode;
        const bool Down = (GetAsyncKeyState(int(Vk)) & 0x8000) != 0;
        if (EditOn) SelectTick(Now, Vk, Down); // select-release confirm is an edit-on-release behaviour only
        if (GetTickCount64() < EditIgnoreUntil) return; // select release just confirmed
        if (Down && !EditKeyHeld) {
            EditKeyHeld = true;
            EditOpenedByPress = InEditTool == 0; // edit mode not open yet: this press opens it
            EditPickedTile = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
            EditLog(EditOpenedByPress ? "edit on release: edit key down (opening edit mode)" : "edit on release: edit key down while editing (manual confirm)");
        } else if (Down) {
            if (GetAsyncKeyState(VK_LBUTTON) & 0x8000) EditPickedTile = true;
        } else if (EditKeyHeld) {
            EditKeyHeld = false;
            if (!EditOpenedByPress) return;
            if (!InEditTool) {
                // A quick tap can be let go before the game has put the edit tool in your hands. Waiting here (instead
                // of giving up) is what stops a fast edit from leaving you stuck in edit mode with nothing confirmed.
                const ULONGLONG Until = GetTickCount64() + 350;
                while (!InEditTool && GetTickCount64() < Until) {
                    if (GetAsyncKeyState(int(Vk)) & 0x8000) return; // pressed again: that press is handled on its own
                    if (GetAsyncKeyState(VK_LBUTTON) & 0x8000) EditPickedTile = true;
                    Sleep(4);
                }
                if (!InEditTool) { EditLog("edit on release: key let go but the edit tool never came up (not looking at your build, or a different edit key in Fortnite)"); return; }
            }
            if (ResetOn && !EditPickedTile) {
                // Peek let go without picking a tile: reset the edit back to the full piece, then confirm so it
                // closes as a full wall. Reset (right mouse) first, a short beat, then the edit key.
                WaitForScans(2, 120);
                if (!InEditTool) { EditLog("edit on release: the edit was already closed, no reset sent"); return; }
                EditIgnoreUntil = GetTickCount64() + 400;
                SendRightClick();
                Sleep(25);
                ConfirmEdit(Vk, "reset on release: piece reset to a full wall (let go without editing)");
            } else if (EditOn && (EditPickedTile || EditAnyTile)) {
                Sleep(40); // let the game handle your own release first
                ConfirmEdit(Vk, EditPickedTile ? "edit on release: confirmed" : "edit on release: confirmed (no tile picked)");
            }
        }
    }
    // ---- Dev: STORE tab reverse-engineering dump (read-only) -------------------------------------
    // The STORE (AthenaStore) tab shows "No Offers Available" because its offer list is built client-side and
    // the backend can't fill it. Step one of adding a tile there is to see the store's own objects. With the
    // dev console on (dev-console-on.txt), press Ctrl+Shift+F10 on the STORE tab to write every store/catalog/
    // offer object to %LOCALAPPDATA%\ProjectTilted\store-dump.log. Read-only: it only reads object names.
    void StoreDumpLine(const char* Text) {
        FILE* Out = nullptr; auto File = DataFile(L"store-dump.log");
        if (!File.empty() && _wfopen_s(&Out, File.c_str(), L"a") == 0 && Out) { fprintf(Out, "%s\n", Text); fclose(Out); }
    }
    // POD-only (no C++ objects, so __try is allowed): returns the class pointer only when it is safe to read.
    const UClass* StoreSafeClass(const UObject* Obj) {
        __try { return (Obj && Obj->Class) ? Obj->Class : nullptr; }
        __except (1) { return nullptr; }
    }
    bool StoreNameWanted(const char* Cls) {
        static const char* Keys[] = { "Store", "Catalog", "Offer", "Mtx", "Commerce", "Storefront",
            "Purchase", "CardPack", "VBuck", "Vbuck", "StarterKit", "Receipt" };
        for (auto K : Keys) if (strstr(Cls, K)) return true;
        return false;
    }
    // POD-only (__try-safe) pointer walks over the class hierarchy and its fields.
    const UStruct* StoreSafeSuper(const UStruct* S) { __try { return S ? S->GetSuper() : nullptr; } __except (1) { return nullptr; } }
    const UField* StoreSafeChildren(const UStruct* S) { __try { return S ? S->GetChildren() : nullptr; } __except (1) { return nullptr; } }
    const UField* StoreSafeNext(const UField* F) { __try { return F ? F->GetNext() : nullptr; } __except (1) { return nullptr; } }
    // Lay out a class: every base, and each base's properties/functions with offset and type, so we can see the
    // offer-array field and the populate function to inject into.
    bool StoreFuncInteresting(const char* N) {
        static const char* T[] = { "AddOffer", "OnMtxOfferGenerated", "OnOffersGenerated", "HandleMtxPackagesRead",
            "GetStoreOfferType", "AreOffersLoaded", "GetMtxBreakdown", "OnStartReadingOffers" };
        for (auto K : T) if (strcmp(N, K) == 0) return true;
        return false;
    }
    void StoreDumpClass(const UObject* Obj) {
        const UClass* Cls = StoreSafeClass(Obj);
        if (!Cls) return;
        { char H[256]; snprintf(H, sizeof(H), "---- CLASS: %s  (instance %s) ----", Cls->Name.ToString().c_str(), Obj->Name.ToString().c_str()); StoreDumpLine(H); }
        int Depth = 0;
        for (const UStruct* S = (const UStruct*)Cls; S && Depth < 24; S = StoreSafeSuper(S), ++Depth) {
            { std::string Sn = S->Name.ToString().c_str(); char H[160]; snprintf(H, sizeof(H), "  [%s]", Sn.c_str()); StoreDumpLine(H); }
            int Count = 0;
            for (const UField* F = StoreSafeChildren(S); F && Count < 2000; F = StoreSafeNext(F), ++Count) {
                const UClass* Fc = StoreSafeClass((const UObject*)F);
                std::string Fname = F->GetName().ToString().c_str();
                std::string Ftype = Fc ? Fc->Name.ToString().c_str() : "?";
                const unsigned Off = *(const unsigned*)((const unsigned char*)F + Offsets::Offset_Internal);
                char L[384]; snprintf(L, sizeof(L), "    %-46s %-22s off=0x%X", Fname.c_str(), Ftype.c_str(), Off);
                StoreDumpLine(L);
                // For the offer-loading functions, also list parameters (name, type, flags) so we know what AddOffer takes.
                if (Ftype == "Function" && StoreFuncInteresting(Fname.c_str())) {
                    const UStruct* Fn = (const UStruct*)F;
                    int Pc = 0;
                    for (const UField* P = StoreSafeChildren(Fn); P && Pc < 64; P = StoreSafeNext(P), ++Pc) {
                        const UClass* Pcl = StoreSafeClass((const UObject*)P);
                        std::string Pname = P->GetName().ToString().c_str();
                        std::string Ptype = Pcl ? Pcl->Name.ToString().c_str() : "?";
                        const unsigned long long Pflags = *(const unsigned long long*)((const unsigned char*)P + Offsets::PropertyFlags);
                        char PL[320]; snprintf(PL, sizeof(PL), "        param %-30s %-20s flags=0x%llX", Pname.c_str(), Ptype.c_str(), Pflags);
                        StoreDumpLine(PL);
                    }
                }
            }
        }
    }
    bool StoreClassTargeted(const char* Cls) {
        static const char* T[] = { "FortStoreContext", "StoreMain_Root_C", "FortStoreRootBase", "FortMtxStoreRootBase",
            "FortStorefront", "FortStoreSummary", "StoreMain_MTXOffer_C", "FortMtxOfferData", "FortMtxStoreOfferBase" };
        for (auto K : T) if (strcmp(Cls, K) == 0) return true;
        return false;
    }
    void StoreDumpOnce() {
        StoreDumpLine("=== store dump begin ===");
        const int N = SDK::TUObjectArray::Num();
        char Head[96]; snprintf(Head, sizeof(Head), "object count: %d", N); StoreDumpLine(Head);
        int Logged = 0;
        std::unordered_map<std::string, int> Dumped;   // target class -> times its layout was dumped (cap 1)
        for (int i = 0; i < N && Logged < 6000; ++i) {
            const UObject* Obj = SDK::TUObjectArray::GetObjectByIndex(i);
            if (!Obj) continue;
            const UClass* Cls = StoreSafeClass(Obj);
            if (!Cls) continue;
            const std::string ClsName = Cls->Name.ToString().c_str();
            if (!StoreNameWanted(ClsName.c_str())) continue;
            const std::string ObjName = Obj->Name.ToString().c_str();
            char Line[512]; snprintf(Line, sizeof(Line), "[%d] class=%s name=%s", i, ClsName.c_str(), ObjName.c_str());
            StoreDumpLine(Line);
            ++Logged;
            // The first real (non-archetype, non-CDO) instance of a target class gets its full layout dumped.
            if (StoreClassTargeted(ClsName.c_str()) && Dumped[ClsName] == 0
                && ObjName.find("Default__") == std::string::npos && ObjName.find("Archetype") == std::string::npos) {
                StoreDumpClass(Obj);
                Dumped[ClsName] = 1;
            }
        }
        char Tail[80]; snprintf(Tail, sizeof(Tail), "=== store dump end (%d matched) ===", Logged); StoreDumpLine(Tail);
        Log("dev store dump: written to store-dump.log");
    }
    void StoreDumpTick() {
        static bool Was = false;
        const bool On = FlagFile(L"dev-console-on.txt");
        const bool Key = On && GameHasInput()
            && (GetAsyncKeyState(VK_CONTROL) & 0x8000)
            && (GetAsyncKeyState(VK_SHIFT) & 0x8000)
            && (GetAsyncKeyState(VK_F10) & 0x8000);
        if (Key && !Was) StoreDumpOnce();
        Was = Key;
    }

    // ---- Which pictures the menus show (Ctrl+Shift+F8) -----------------------------------------------------------------
    // Writes %LOCALAPPDATA%\ProjectTilted\ui-images.log: every image widget that has a picture, the widgets it sits in,
    // and the asset it draws (for a material, the material and its texture parameters). For finding a menu picture's
    // texture to export it from the game files (8.50's Arena tile art is not named after Arena). Read-only.
    const UObject* UiSafeOuter(const UObject* O) { __try { return O ? O->Outer : nullptr; } __except (1) { return nullptr; } }
    const UObject* UiSafePtr(const UObject* O, uint32 Off) { __try { return O ? *(const UObject* const*)((const uint8*)O + Off) : nullptr; } __except (1) { return nullptr; } }
    int UiSafeInt(const UObject* O, uint32 Off) { __try { return O ? *(const int*)((const uint8*)O + Off) : 0; } __except (1) { return 0; } }
    std::string UiPath(const UObject* O) {
        std::string Path; int Depth = 0;
        for (auto At = O; At && Depth < 8; At = UiSafeOuter(At), ++Depth) {
            const UClass* Cls = StoreSafeClass(At); if (!Cls) break;
            std::string Name = At->Name.ToString().c_str();
            Path = Path.empty() ? Name : Name + (Depth == 1 ? ":" : ".") + Path;
        }
        return Path;
    }
    void UiImageLine(const char* Text) {
        FILE* Out = nullptr; auto File = DataFile(L"ui-images.log");
        if (!File.empty() && _wfopen_s(&Out, File.c_str(), L"a") == 0 && Out) { fprintf(Out, "%s\n", Text); fclose(Out); }
    }
    void UiImageDumpOnce() {
        { auto File = DataFile(L"ui-images.log"); if (!File.empty()) _wremove(File.c_str()); }
        UiImageLine("=== pictures in the menus (Ctrl+Shift+F8) ===");
        const int N = SDK::TUObjectArray::Num(); int Logged = 0;
        for (int i = 0; i < N && Logged < 20000; ++i) {
            const UObject* Obj = SDK::TUObjectArray::GetObjectByIndex(i);
            const UClass* Cls = Obj ? StoreSafeClass(Obj) : nullptr;
            if (!Cls) continue;
            std::string ClsName = Cls->Name.ToString().c_str();
            if (ClsName.find("Image") == std::string::npos) continue;
            std::string ObjName = Obj->Name.ToString().c_str();
            if (ObjName.rfind("Default__", 0) == 0) continue;
            const uint32 BrushOff = Obj->GetOffset("Brush");
            if (BrushOff == uint32(-1)) continue;
            const UObject* Res = UiSafePtr(Obj, BrushOff + 0x48); // FSlateBrush::ResourceObject
            const UClass* ResCls = Res ? StoreSafeClass(Res) : nullptr;
            if (!ResCls) continue;
            std::string Line = "[" + ClsName + "] " + UiPath(Obj) + "\n    -> " + std::string(ResCls->Name.ToString().c_str()) + " " + UiPath(Res);
            // A material: its parent and the textures it is given.
            const uint32 ParentOff = Res->GetOffset("Parent"), TexOff = Res->GetOffset("TextureParameterValues");
            if (ParentOff != uint32(-1)) if (auto Parent = UiSafePtr(Res, ParentOff)) Line += "\n       parent " + UiPath(Parent);
            if (TexOff != uint32(-1)) {
                const UObject* Data = UiSafePtr(Res, TexOff); const int Count = UiSafeInt(Res, TexOff + 8);
                for (int k = 0; Data && k < Count && k < 16; ++k) {
                    const UObject* Entry = (const UObject*)((const uint8*)Data + k * 0x28); // FTextureParameterValue
                    const UObject* Tex = UiSafePtr(Entry, 0x10);
                    std::string Param = ((const FName*)Entry)->ToString().c_str();
                    Line += "\n       texture " + Param + " = " + (Tex ? UiPath(Tex) : std::string("none"));
                }
            }
            UiImageLine(Line.c_str());
            ++Logged;
        }
        char Tail[96]; snprintf(Tail, sizeof(Tail), "=== end (%d pictures) ===", Logged); UiImageLine(Tail);
        Log("ui images: written to ui-images.log");
    }
    void UiImageDumpTick() {
        static bool Was = false;
        const bool Key = GameHasInput() && (GetAsyncKeyState(VK_CONTROL) & 0x8000) && (GetAsyncKeyState(VK_SHIFT) & 0x8000) && (GetAsyncKeyState(VK_F8) & 0x8000);
        if (Key && !Was) UiImageDumpOnce();
        Was = Key;
    }

    // ---- Dev: experimental STORE-tab placeholder tile ----------------------------------------------
    // Ctrl+Shift+F9 on the STORE tab asks for a placeholder: StoreMain_Root_C.AddOffer(FortMtxOfferData CDO),
    // which should create a Store_Main_MTXOffer tile and add it to the scroll box. AddOffer builds UMG widgets,
    // so it must run on the game thread; the key only sets a flag and OnMessage runs it. Experimental.
    volatile LONG StoreInjectActive = 0;   // persistent toggle: keep showing the injected tile while on
    const UObject* StoreFindLive(const char* ClassName) {
        const int N = SDK::TUObjectArray::Num();
        for (int i = 0; i < N; ++i) {
            const UObject* Obj = SDK::TUObjectArray::GetObjectByIndex(i);
            if (!Obj) continue;
            const UClass* Cls = StoreSafeClass(Obj);
            if (!Cls) continue;
            const std::string Cn = Cls->Name.ToString().c_str();
            if (Cn != ClassName) continue;
            const std::string On = Obj->Name.ToString().c_str();
            if (On.find("Default__") != std::string::npos || On.find("Archetype") != std::string::npos) continue;
            return Obj;
        }
        return nullptr;
    }
    void StoreSetVis(UObject* W, unsigned char Vis) {
        if (!W) return;
        UFunction* Fn = W->GetFunction("SetVisibility");
        if (!Fn) return;
        struct { unsigned char Vis; } A{}; A.Vis = Vis;   // ESlateVisibility
        W->ProcessEvent(Fn, &A);
    }
    // The store the tile was added to, and the tile, so we create it once per open store and re-assert it each frame.
    UObject* StoreInjectedRoot = nullptr;
    UObject* StoreInjectedTile = nullptr;
    // Create a tile widget and add it to the offers scroll box. Returns the tile (or null). Game thread only.
    UObject* StoreCreateTile(UObject* Root) {
        UObject* WidgetClass = *(UObject**)((unsigned char*)Root + 0x3C8);   // MtxOfferWidgetClass
        if (!WidgetClass) WidgetClass = (UObject*)SDK::FindClass("StoreMain_MTXOffer_C");
        if (!WidgetClass) { Log("store inject: no tile widget class (0x3C8 null and class not found)"); return nullptr; }
        const UClass* WblCls = SDK::FindClass("WidgetBlueprintLibrary");
        UObject* Wbl = WblCls ? WblCls->GetDefaultObj() : nullptr;
        UFunction* CreateFn = Wbl ? Wbl->GetFunction("Create") : nullptr;
        if (!CreateFn) { Log("store inject: WidgetBlueprintLibrary.Create not found"); return nullptr; }
        struct { UObject* WorldContext; UObject* WidgetType; UObject* OwningPlayer; UObject* ReturnValue; } C{};
        C.WorldContext = Root; C.WidgetType = WidgetClass;
        Wbl->ProcessEvent(CreateFn, &C);
        if (!C.ReturnValue) { Log("store inject: Create returned null"); return nullptr; }
        UObject* ScrollBox = *(UObject**)((unsigned char*)Root + 0x430);     // OffersHorizontalScrollBox
        if (ScrollBox) {
            UFunction* AddChildFn = ScrollBox->GetFunction("AddChild");
            if (AddChildFn) { struct { UObject* Content; UObject* Ret; } A{}; A.Content = C.ReturnValue; ScrollBox->ProcessEvent(AddChildFn, &A); }
            else Log("store inject: AddChild not found on the scroll box");
        } else Log("store inject: offers scroll box (0x430) is null");
        const UClass* Tc = StoreSafeClass(C.ReturnValue);
        std::string Tn = Tc ? Tc->Name.ToString().c_str() : "?";
        char H[160]; snprintf(H, sizeof(H), "store inject: created tile of class %s, added to scroll box", Tn.c_str());
        Log(H);
        return C.ReturnValue;
    }
    // Runs every frame while active (from OnMessage). Creates the tile once per open store, then keeps the store's
    // own "no offers" layout from hiding it again by re-asserting visibility. No-ops when the STORE tab is closed.
    void StoreInjectMaintain() {
        const UObject* RootC = StoreFindLive("StoreMain_Root_C");
        if (!RootC) { StoreInjectedRoot = nullptr; StoreInjectedTile = nullptr; return; } // store not open
        UObject* Root = (UObject*)RootC;
        if (Root != StoreInjectedRoot) { StoreInjectedRoot = Root; StoreInjectedTile = StoreCreateTile(Root); }
        StoreSetVis(*(UObject**)((unsigned char*)Root + 0x428), 1); // NoOffersText -> Collapsed
        StoreSetVis(*(UObject**)((unsigned char*)Root + 0x430), 0); // OffersHorizontalScrollBox -> Visible
        StoreSetVis(*(UObject**)((unsigned char*)Root + 0x450), 0); // VboxOffers -> Visible
        if (StoreInjectedTile) StoreSetVis(StoreInjectedTile, 0);   // the tile -> Visible
    }
    void StoreInjectTick() {
        static bool Was = false;
        const bool On = FlagFile(L"dev-console-on.txt");
        const bool Key = On && GameHasInput()
            && (GetAsyncKeyState(VK_CONTROL) & 0x8000)
            && (GetAsyncKeyState(VK_SHIFT) & 0x8000)
            && (GetAsyncKeyState(VK_F9) & 0x8000);
        if (Key && !Was) { InterlockedExchange(&StoreInjectActive, StoreInjectActive ? 0 : 1); } // toggle on/off
        Was = Key;
    }

    // ---- STORE tab in the lobby's top bar ----------------------------------------------------------------------------
    // The lobby's top bar (AthenaTopBar) shows a tab only while the game's UI feature for it is on: FortGlobalUIContext
    // keeps each feature's state in its Features map. The STORE tab is EFortUIFeature::ShowMainStore. On Syndicate the tab
    // bar ended at CAREER on 8.50 and Season X, where real Fortnite has STORE (the V-Bucks packs).
    // This never calls the game's feature functions: GetFeatureState crashed Season X twice (a fault at exe+0x15EE1FF, once
    // during start-up and once in the lobby). It reads the local player's Features map itself and, when the STORE feature is off, writes
    // that one entry the way ForceSetFeatureState would (current and forced state Enabled), so the top bar makes the STORE
    // tab the next time it is built. If the top bar made a STORE button but collapsed it, the button is shown at once
    // (UWidget.SetVisibility, the only game call made here).
    // It only runs once the lobby is up (the lobby's top bar exists, which is never during start-up, and is still the same
    // one 2 seconds later), once per lobby. It logs the top bar's tabs, the feature states and the tab buttons
    // ("store tab:" lines in syndicate-client.log). Game thread only (StoreTabMessage, every 2 seconds).
    // store-tab-off.txt leaves the STORE tab to the game.
    std::string StoreEnumName(const UEnum* E, int64 Value) {
        if (E) {
            const auto& Names = *(const TArray<TPair<FName, int64>>*)(__int64(E) + 0x40);
            for (int i = 0; i < Names.Num(); ++i) {
                const auto& Pair = Names[i];
                if (Pair.Value() != Value) continue;
                std::string S = Pair.Key().ToString().c_str();
                const size_t Cut = S.rfind(':');
                return Cut == std::string::npos ? S : S.substr(Cut + 1);
            }
        }
        return std::to_string(Value);
    }
    // A real object: not a class default object (0x10) and not a template (archetype, 0x20) such as a widget tree's.
    bool StoreLive(const UObject* Obj) { return Obj && (Obj->ObjectFlags & 0x30) == 0; }
    // The first live object of a class (IsA), or null. Scans every object: only called while in the lobby.
    const UObject* StoreFindLiveOf(const UClass* Cls) {
        if (!Cls) return nullptr;
        const int N = TUObjectArray::Num();
        for (int i = 0; i < N; ++i) {
            const UObject* Obj = TUObjectArray::GetObjectByIndex(i);
            if (StoreLive(Obj) && Obj->IsA(Cls)) return Obj;
        }
        return nullptr;
    }
    std::string StoreObjectName(const UObject* Obj) { return Obj ? std::string(Obj->Name.ToString().c_str()) : std::string("none"); }
    // The lobby's top bar once the lobby is up, or null: the world is the Frontend map, and a live AthenaTopBar exists
    // that was already there at the previous check (2 seconds ago). Read-only.
    const UObject* StoreLobbyTopBar() {
        static const UObject* Last = nullptr; static int32 LastIndex = -1;
        static const UClass* TopBarClass = nullptr;
        auto Engine = UEngine::GetEngine();
        auto Viewport = Engine ? Engine->GameViewport : nullptr;
        const UObject* World = Viewport ? (const UObject*)Viewport->World : nullptr;
        if (!World || StoreObjectName(World).find("Frontend") == std::string::npos) { Last = nullptr; return nullptr; }
        if (!TopBarClass) TopBarClass = FindClass("AthenaTopBar");
        if (!TopBarClass) return nullptr;
        if (Last && TUObjectArray::GetObjectByIndex(LastIndex) == Last && StoreLive(Last) && Last->IsA(TopBarClass)) return Last;
        Last = StoreFindLiveOf(TopBarClass); LastIndex = Last ? Last->Index : -1;
        return nullptr; // new (or no) top bar: look again at the next check
    }
    // FortGlobalUIContext.Features (TMap<EFortUIFeature, FFortUIFeatureStruct>), read in place. Each element is 0x28 bytes:
    // the 1-byte key, at +8 the value {CurrentState, ForcedState, ForcedStateReason, pad, ChangeDelegate (TArray) at +8},
    // then the hash links. Only elements whose allocation bit is set and that look like a feature entry are used.
    struct StoreFeatureMap { uint8* Data = nullptr; int32 Num = 0; const uint32* Bits = nullptr; };
    StoreFeatureMap StoreReadFeatures(const UObject* Ctx) {
        StoreFeatureMap M;
        const uint32 Off = Ctx->GetOffset("Features");
        if (Off == uint32(-1)) return M;
        const uint8* Map = (const uint8*)Ctx + Off;
        uint8* Data = *(uint8* const*)Map;
        const int32 Num = *(const int32*)(Map + 0x08);
        const uint32* Secondary = *(const uint32* const*)(Map + 0x20);
        const int32 NumBits = *(const int32*)(Map + 0x28);
        if (!Data || Num <= 0 || Num > 64 || NumBits < Num) return M;
        M.Data = Data; M.Num = Num; M.Bits = Secondary ? Secondary : (const uint32*)(Map + 0x10);
        return M;
    }
    // The value part of one element ({CurrentState, ForcedState, ForcedStateReason, ...}), or null.
    uint8* StoreFeatureAt(const StoreFeatureMap& M, int32 i, uint8* Key = nullptr) {
        if (!M.Data || i < 0 || i >= M.Num || !(M.Bits[i / 32] & (1u << (i % 32)))) return nullptr;
        uint8* Elem = M.Data + size_t(i) * 0x28;
        if (Elem[0] >= 64 || Elem[8] > 3 || Elem[9] > 3 || Elem[10] > 15) return nullptr; // not a feature entry
        if (Key) *Key = Elem[0];
        return Elem + 8;
    }
    uint8* StoreFeatureEntry(const StoreFeatureMap& M, uint8 Feature) {
        uint8 Key = 0;
        for (int32 i = 0; i < M.Num; ++i) if (uint8* V = StoreFeatureAt(M, i, &Key)) if (Key == Feature) return V;
        return nullptr;
    }
    std::string StoreFeatureText(const uint8* V, const UEnum* States, const UEnum* Reasons) {
        if (!V) return "not in the game's list";
        const int32 Bound = *(const int32*)(V + 0x10);
        return "current " + StoreEnumName(States, V[0]) + ", forced " + StoreEnumName(States, V[1]) + " ("
            + StoreEnumName(Reasons, V[2]) + "), " + std::to_string(Bound) + " listeners";
    }
    // A widget's Visibility (ESlateVisibility: 0 Visible, 1 Collapsed, 2 Hidden, 3 HitTestInvisible, 4 SelfHitTestInvisible).
    int StoreVisibility(const UObject* Widget) {
        if (!Widget) return -1;
        const uint32 Off = Widget->GetOffset("Visibility");
        return Off == uint32(-1) ? -1 : *((const uint8*)Widget + Off);
    }
    // The top bar's tabs in order: {TabId, feature}. Read in place from TabsInfo (FFortTopBarTabButtonInfo, sized at run time).
    struct StoreTopTab { std::string Id; uint8 Feature; };
    std::vector<StoreTopTab> StoreTopTabs(const UObject* TopBar) {
        std::vector<StoreTopTab> Out;
        const uint32 InfoOff = TopBar->GetOffset("TabsInfo");
        const UStruct* Info = FindStruct("FortTopBarTabButtonInfo");
        if (InfoOff == uint32(-1) || !Info) return Out;
        const int32 Size = Info->GetPropertiesSize();
        const uint32 IdOff = Info->GetOffset("TabId"), FeatureOff = Info->GetOffset("LinkedUIFeature");
        if (Size <= 0 || Size > 0x400 || IdOff == uint32(-1) || FeatureOff == uint32(-1)) return Out;
        const uint8* Data = *(const uint8* const*)((const uint8*)TopBar + InfoOff);
        const int32 Num = *(const int32*)((const uint8*)TopBar + InfoOff + 8);
        for (int32 i = 0; Data && i < Num && i < 24; ++i) {
            const uint8* E = Data + size_t(i) * size_t(Size);
            Out.push_back({ std::string(((const FName*)(E + IdOff))->ToString().c_str()), E[FeatureOff] });
        }
        return Out;
    }
    // The live top bar tab buttons, in object order (the order the top bar made them).
    std::vector<UObject*> StoreTopButtons() {
        std::vector<UObject*> Out;
        const UClass* ButtonClass = FindClass("FortTopBarTabButton");
        if (!ButtonClass) return Out;
        const int N = TUObjectArray::Num();
        for (int i = 0; i < N && Out.size() < 32; ++i) {
            const UObject* B = TUObjectArray::GetObjectByIndex(i);
            if (StoreLive(B) && B->IsA(ButtonClass)) Out.push_back((UObject*)B);
        }
        return Out;
    }
    // The FortGlobalUIContext of the local player playing (its outer is that LocalPlayer). Others (a context left over from
    // an earlier local player, or one being destroyed) hold stale data. Objects the game is freeing are skipped.
    const UObject* StoreTabFindContext() {
        static const UClass* ContextClass = nullptr;
        if (!ContextClass) ContextClass = FindClass("FortGlobalUIContext");
        if (!ContextClass) return nullptr;
        auto World = UWorld::GetWorld();
        auto Instance = World ? World->OwningGameInstance : nullptr;
        const UObject* Player = nullptr;
        if (Instance) for (auto LocalPlayer : Instance->LocalPlayers) { if (LocalPlayer) { Player = (const UObject*)LocalPlayer; break; } }
        if (!Player) return nullptr;
        const int N = TUObjectArray::Num();
        for (int i = 0; i < N; ++i) {
            const UObject* Obj = TUObjectArray::GetObjectByIndex(i);
            if (!StoreLive(Obj) || Obj->Class != ContextClass || Obj->Outer != Player) continue;
            const FUObjectItem* Item = TUObjectArray::GetItemByIndex(i);
            if (Item && (Item->Flags & ((1 << 29) | (1 << 28)))) continue; // PendingKill / Unreachable
            return Obj;
        }
        return nullptr;
    }
    // ---- Game code snapshot for the STORE tab (one time, only on request) ---------------------------------------------
    // Season X's exe is packed on disk, so the rule that hides the STORE tab can only be read from the running game. When
    // %LOCALAPPDATA%\ProjectTilted\dump-game-image.txt exists, the next lobby writes game-image.bin (the game module's
    // memory as loaded, at file offset = address - module base: readable pages only; guard and no-access pages are written
    // as zeros and never touched) and game-image.txt (the module base, and where the lobby top bar's, tab screen's and UI
    // context's code is). The flag file is deleted first, so it happens once. Read-only: nothing in the game is changed.
    struct StoreImageJob { uint8* Base; size_t Size; };
    bool StoreSafeCopy(void* Dst, const void* Src, size_t N) { __try { memcpy(Dst, Src, N); return true; } __except (1) { return false; } }
    DWORD WINAPI StoreImageWrite(void* Arg) {
        StoreImageJob Job = *(StoreImageJob*)Arg; delete (StoreImageJob*)Arg;
        FILE* Out = nullptr; auto File = DataFile(L"game-image.bin");
        if (File.empty() || _wfopen_s(&Out, File.c_str(), L"wb") != 0 || !Out) { Log("game image: could not create game-image.bin"); return 0; }
        static uint8 Chunk[1 << 16]; static const uint8 Zero[1 << 16] = {};
        size_t Done = 0, Skipped = 0;
        while (Done < Job.Size) {
            MEMORY_BASIC_INFORMATION Mbi{};
            if (!VirtualQuery(Job.Base + Done, &Mbi, sizeof(Mbi))) break;
            size_t Region = (uint8*)Mbi.BaseAddress + Mbi.RegionSize - (Job.Base + Done);
            if (Region > Job.Size - Done) Region = Job.Size - Done;
            const DWORD Prot = Mbi.Protect & 0xFF;
            const bool Readable = Mbi.State == MEM_COMMIT && !(Mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS))
                && (Prot == PAGE_READONLY || Prot == PAGE_READWRITE || Prot == PAGE_WRITECOPY || Prot == PAGE_EXECUTE_READ
                    || Prot == PAGE_EXECUTE_READWRITE || Prot == PAGE_EXECUTE_WRITECOPY);
            for (size_t At = 0; At < Region; At += sizeof(Chunk)) {
                const size_t N = Region - At < sizeof(Chunk) ? Region - At : sizeof(Chunk);
                if (Readable && StoreSafeCopy(Chunk, Job.Base + Done + At, N)) fwrite(Chunk, 1, N, Out);
                else { fwrite(Zero, 1, N, Out); Skipped += N; }
            }
            Done += Region;
        }
        fclose(Out);
        char Line[160]; snprintf(Line, sizeof(Line), "game image: wrote game-image.bin (%zu MB, %zu MB unreadable left as zeros)", Done >> 20, Skipped >> 20);
        Log(Line);
        return 0;
    }
    std::string StoreAddress(const void* P, const uint8* Base, size_t Size) {
        char T[48];
        if ((const uint8*)P >= Base && (const uint8*)P < Base + Size) snprintf(T, sizeof(T), "rva 0x%llX", (unsigned long long)((const uint8*)P - Base));
        else snprintf(T, sizeof(T), "abs 0x%llX", (unsigned long long)(uintptr_t)P);
        return T;
    }
    // An object's vtable and, for its class and each base class, every UFUNCTION with its native code address.
    void StoreDescribe(FILE* Out, const char* What, const UObject* Obj, const uint8* Base, size_t Size) {
        if (!Obj) { fprintf(Out, "%s: not found\n", What); return; }
        fprintf(Out, "%s: %s (%s) at %s, vtable %s\n", What, StoreObjectName(Obj).c_str(), StoreObjectName(Obj->Class).c_str(),
            StoreAddress(Obj, Base, Size).c_str(), StoreAddress(*(void* const*)Obj, Base, Size).c_str());
        int Depth = 0;
        for (const UStruct* S = (const UStruct*)Obj->Class; S && Depth < 12; S = S->GetSuper(), ++Depth) {
            const std::string Name = StoreObjectName(S);
            if (Name == "Object") break;
            fprintf(Out, "  class %s\n", Name.c_str());
            int Count = 0;
            for (const UField* F = S->GetChildren(); F && Count < 400; F = F->GetNext(), ++Count) {
                if (!(F->Class->GetCastFlags() & 0x80000)) continue;
                fprintf(Out, "    %s %s\n", StoreObjectName(F).c_str(), StoreAddress(((const UFunction*)F)->GetNativeFunc(), Base, Size).c_str());
            }
        }
    }
    void StoreImageDump(const UObject* TopBar, const UObject* Ctx) {
        _wremove(DataFile(L"dump-game-image.txt").c_str()); // once
        uint8* Base = (uint8*)GetModuleHandleW(nullptr);
        const auto* Dos = (const IMAGE_DOS_HEADER*)Base;
        const auto* Nt = (const IMAGE_NT_HEADERS64*)(Base + Dos->e_lfanew);
        const size_t Size = Nt->OptionalHeader.SizeOfImage;
        FILE* Out = nullptr; auto File = DataFile(L"game-image.txt");
        if (!File.empty() && _wfopen_s(&Out, File.c_str(), L"w") == 0 && Out) {
            fprintf(Out, "Fortnite %.2f, module base 0x%llX, image size 0x%zX\n", VersionInfo.FortniteVersion, (unsigned long long)(uintptr_t)Base, Size);
            StoreDescribe(Out, "lobby top bar", TopBar, Base, Size);
            StoreDescribe(Out, "UI context", Ctx, Base, Size);
            const UClass* TabsClass = FindClass("FortAthenaTabsScreenBase");
            StoreDescribe(Out, "tab screen", TabsClass ? StoreFindLiveOf(TabsClass) : nullptr, Base, Size);
            const UClass* ButtonClass = FindClass("FortTopBarTabButton");
            fprintf(Out, "FortTopBarTabButton class %s\n", ButtonClass ? "found" : "not found");
            if (ButtonClass) StoreDescribe(Out, "tab button default", ButtonClass->GetDefaultObj(), Base, Size);
            fclose(Out);
        }
        auto* Job = new StoreImageJob{ Base, Size };
        if (auto Thread = CreateThread(nullptr, 0, StoreImageWrite, Job, 0, nullptr)) CloseHandle(Thread); else delete Job;
        Log("game image: writing game-image.bin and game-image.txt (requested by dump-game-image.txt)");
    }
    void StoreTabTick() {
        static bool NoFeature = false;
        static const UObject* DoneTopBar = nullptr; static int32 DoneIndex = -1;
        if (NoFeature) return;
        const UObject* TopBar = StoreLobbyTopBar();
        if (!TopBar) return; // not in a lobby that is up yet
        if (DoneTopBar == TopBar && TUObjectArray::GetObjectByIndex(DoneIndex) == DoneTopBar) return; // this lobby is done
        DoneTopBar = TopBar; DoneIndex = TopBar->Index; // once per lobby, whatever happens below
        if (FlagFile(L"dump-game-image.txt")) StoreImageDump(TopBar, StoreTabFindContext());
        static const UEnum* Features = FindEnum("EFortUIFeature");
        static const UEnum* States = FindEnum("EFortUIFeatureState");
        static const UEnum* Reasons = FindEnum("EFortUIFeatureStateReason");
        const int64 Store = Features ? Features->GetValue("ShowMainStore") : -1;
        const int64 Enabled = States ? States->GetValue("Enabled") : -1;
        const int64 Default = Reasons ? Reasons->GetValue("Default") : -1;
        const int64 Invalid = States ? States->GetValue("Invalid") : -1; // "not forced"
        if (Store < 0 || Store > 63 || Enabled < 0 || Default < 0) {
            NoFeature = true; Log("store tab: this season has no STORE tab feature (EFortUIFeature::ShowMainStore); left as it is");
            return;
        }
        const UObject* Ctx = StoreTabFindContext();
        const StoreFeatureMap Map = Ctx ? StoreReadFeatures(Ctx) : StoreFeatureMap{};
        Log(("store tab: lobby top bar " + StoreObjectName(TopBar) + "; UI context " + StoreObjectName(Ctx) + " with " + std::to_string(Map.Num) + " features").c_str());
        // The top bar's tabs and their features' states.
        const std::vector<StoreTopTab> Tabs = StoreTopTabs(TopBar);
        int StoreTab = -1;
        for (size_t i = 0; i < Tabs.size(); ++i) {
            if (Tabs[i].Feature == (uint8)Store && StoreTab < 0) StoreTab = int(i);
            Log(("store tab:   tab " + std::to_string(i) + " " + Tabs[i].Id + ": " + StoreEnumName(Features, Tabs[i].Feature) + ", "
                + StoreFeatureText(StoreFeatureEntry(Map, Tabs[i].Feature), States, Reasons)).c_str());
        }
        uint8* StoreEntry = StoreFeatureEntry(Map, (uint8)Store);
        if (StoreTab < 0) Log(("store tab:   STORE (not a tab in this top bar): " + StoreFeatureText(StoreEntry, States, Reasons)).c_str());
        // The tab buttons the top bar made.
        const std::vector<UObject*> Buttons = StoreTopButtons();
        std::string Line = "store tab:   " + std::to_string(Buttons.size()) + " tab buttons:";
        for (UObject* B : Buttons) Line += " " + StoreObjectName(B) + "=" + std::to_string(StoreVisibility(B));
        Log(Line.c_str());
        // 1. The feature: on, written in place like ForceSetFeatureState does (the top bar reads it when it is built).
        if (!StoreEntry) Log("store tab: the STORE feature is not in the game's list; nothing to turn on");
        else if (StoreEntry[0] == (uint8)Enabled && (StoreEntry[1] == (uint8)Enabled || int64(StoreEntry[1]) == Invalid)) Log("store tab: the STORE feature is on");
        else {
            const std::string Was = StoreFeatureText(StoreEntry, States, Reasons);
            StoreEntry[0] = (uint8)Enabled; StoreEntry[1] = (uint8)Enabled; StoreEntry[2] = (uint8)Default;
            Log(("store tab: the STORE feature was " + Was + "; turned it on (the STORE tab comes with the next lobby if this one has no STORE button)").c_str());
        }
        // 2. The button: when the top bar made one button per tab and the STORE one is collapsed or hidden, show it. The
        // STORE button is the only collapsed one, or (when more are) the one at the STORE tab's place in the list.
        if (StoreTab < 0) return;
        if (Buttons.size() != Tabs.size()) { Log("store tab: the top bar made a different number of buttons than tabs; buttons left as they are"); return; }
        std::vector<UObject*> Off;
        for (UObject* B : Buttons) { const int Vis = StoreVisibility(B); if (Vis == 1 || Vis == 2) Off.push_back(B); }
        UObject* B = Off.size() == 1 ? Off[0] : Buttons[size_t(StoreTab)];
        const int Vis = StoreVisibility(B);
        if (Vis == 1 || Vis == 2) {
            StoreSetVis(B, 0);
            Log(("store tab: the STORE button " + StoreObjectName(B) + " was " + (Vis == 1 ? "collapsed" : "hidden") + "; shown -> " + std::to_string(StoreVisibility(B))).c_str());
        } else Log(("store tab: the STORE button " + StoreObjectName(B) + " has visibility " + std::to_string(Vis) + "; left as it is").c_str());
    }

    // ---- On-screen widget list (diagnostic) -----------------------------------------------------------------------------
    // Ctrl+Shift+F7 writes %LOCALAPPDATA%\ProjectTilted\widgets.log: every user widget that is shown (it and every widget
    // it sits in are visible and not fully see-through), with the user widget it sits in and the outermost widget above
    // it. For finding which game widget draws something that should not be on the HUD (Floor Is Lava and tournaments
    // showed a blue panel and placeholder kill-feed lines over the left side). Only on that key, never by itself, and it
    // only reads memory: no game function is called. (A version that asked every widget for its cached geometry
    // through ProcessEvent, once per match, made Seasons 4 to X crash a few seconds later with "Pure virtual function
    // being called".) Game thread (WidgetMessage).
    float UiSafeFloat(const UObject* O, uint32 Off) { __try { return O ? *(const float*)((const uint8*)O + Off) : 1.f; } __except (1) { return 1.f; } }
    uint8 UiSafeByte(const UObject* O, uint32 Off) { __try { return O ? *((const uint8*)O + Off) : 0; } __except (1) { return 0; } }
    struct WidgetOffsets { uint32 Vis = uint32(-1), Opacity = uint32(-1), Slot = uint32(-1), Parent = uint32(-1); };
    std::string UiClassName(const UObject* O) { const UClass* C = O ? StoreSafeClass(O) : nullptr; return C ? std::string(C->Name.ToString().c_str()) : std::string("none"); }
    // What a widget sits in: its slot's parent panel or, for the root of a widget tree, the user widget that owns the tree.
    const UObject* WidgetParent(const UObject* W, WidgetOffsets& Off, const UClass* UserWidget) {
        if (Off.Slot != uint32(-1)) if (const UObject* Slot = UiSafePtr(W, Off.Slot)) {
            if (Off.Parent == uint32(-1) && StoreSafeClass(Slot)) Off.Parent = Slot->GetOffset("Parent");
            if (Off.Parent != uint32(-1)) if (const UObject* Panel = UiSafePtr(Slot, Off.Parent)) if (StoreSafeClass(Panel)) return Panel;
        }
        const UObject* Tree = UiSafeOuter(W);
        if (Tree && UiClassName(Tree) == "WidgetTree") { const UObject* Owner = UiSafeOuter(Tree); if (Owner && StoreSafeClass(Owner) && Owner->IsA(UserWidget)) return Owner; }
        return nullptr;
    }
    // Shown as far as the widgets can tell: it and everything it sits in are not Collapsed (1) or Hidden (2) and not
    // fully see-through. In: the first user widget above it. Top: the outermost widget reached.
    bool WidgetShown(const UObject* W, WidgetOffsets& Off, const UClass* UserWidget, const UObject*& In, const UObject*& Top) {
        In = nullptr; Top = W;
        const UObject* At = W;
        for (int Depth = 0; At && Depth < 128; ++Depth) { // a real widget tree is far less deep; the cap only stops a loop
            const uint8 Vis = UiSafeByte(At, Off.Vis);
            if (Vis == 1 || Vis == 2) return false;
            if (Off.Opacity != uint32(-1) && UiSafeFloat(At, Off.Opacity) <= 0.01f) return false;
            Top = At;
            const UObject* Up = WidgetParent(At, Off, UserWidget);
            if (!Up) break;
            if (!In && Up->IsA(UserWidget)) In = Up;
            At = Up;
        }
        return true;
    }
    void WidgetListWrite() {
        static const UClass* UserWidget = FindClass("UserWidget");
        if (!UserWidget) return;
        const auto File = DataFile(L"widgets.log");
        if (File.empty()) return;
        WIN32_FILE_ATTRIBUTE_DATA Attr{};
        if (GetFileAttributesExW(File.c_str(), GetFileExInfoStandard, &Attr) && (Attr.nFileSizeHigh || Attr.nFileSizeLow > 4u * 1024 * 1024)) _wremove(File.c_str());
        FILE* Out = nullptr;
        if (_wfopen_s(&Out, File.c_str(), L"a") != 0 || !Out) return;
        auto Engine = UEngine::GetEngine();
        auto Viewport = Engine ? Engine->GameViewport : nullptr;
        const UObject* World = Viewport ? (const UObject*)Viewport->World : nullptr;
        SYSTEMTIME T; GetLocalTime(&T);
        fprintf(Out, "=== %02d:%02d:%02d pid=%lu Ctrl+Shift+F7, world %s ===\n", T.wHour, T.wMinute, T.wSecond, GetCurrentProcessId(), StoreObjectName(World).c_str());
        fprintf(Out, "user widgets shown (class name | in | top)\n");
        WidgetOffsets Off;
        int Shown = 0;
        const int N = TUObjectArray::Num();
        for (int i = 0; i < N; ++i) {
            const UObject* Obj = TUObjectArray::GetObjectByIndex(i);
            if (!StoreLive(Obj) || !StoreSafeClass(Obj) || !Obj->IsA(UserWidget)) continue;
            if (Off.Vis == uint32(-1)) {
                Off.Vis = Obj->GetOffset("Visibility"); Off.Opacity = Obj->GetOffset("RenderOpacity"); Off.Slot = Obj->GetOffset("Slot");
                if (Off.Vis == uint32(-1)) { fprintf(Out, "(no Visibility property on Widget)\n"); break; }
            }
            const UObject* In = nullptr; const UObject* Top = nullptr;
            if (!WidgetShown(Obj, Off, UserWidget, In, Top)) continue;
            if (!StoreLive(Top)) continue; // part of a widget class's template (WidgetArchetype), never drawn
            if (++Shown > 3000) break;
            fprintf(Out, "  %s %s | %s | %s %s\n", UiClassName(Obj).c_str(), StoreObjectName(Obj).c_str(),
                In ? UiClassName(In).c_str() : "-", UiClassName(Top).c_str(), StoreObjectName(Top).c_str());
        }
        fprintf(Out, "=== %d user widgets shown ===\n", Shown);
        fclose(Out);
        Log(("widgets: " + std::to_string(Shown) + " user widgets shown, written to widgets.log (Ctrl+Shift+F7)").c_str());
    }

    // ---- The lobby's game mode screen, as this season builds it (Ctrl+Shift+F7, read-only) --------------------------
    // Writes %LOCALAPPDATA%\ProjectTilted\lobby-modes-<season>-<lobby|match>.txt (lobby-modes-5.10-lobby.txt, ...) next to widgets.log, for finding why the launcher's tile rows
    // and pictures do not show on Seasons 4 and 5, whose mode screens are older than Season X's:
    //   A. the game instance's playlist lists as the game holds them after the backend's DefaultGame.ini
    //      (FrontEndPlaylistData / PlaylistOverrides), every field with its value;
    //   B. the playlist, matchmaking and content page types this build has, with their fields;
    //   C. the mode screen's widgets that exist now (open the game mode screen first) and what each one holds;
    //   D. live content page objects (the backend's playlistinformation) and the loaded playlists' display fields;
    //   E. sound: the hearing settings, sound mixes and sound class volumes (Visualize Sound Effects mutes Season 5).
    // Nothing is called or changed: it only reads the game's own reflection data and values. Builds from 12.10 on
    // keep their fields elsewhere (FField) and only get the header.
    bool LmRead(const void* At, void* Out, size_t Size) { __try { memcpy(Out, At, Size); return true; } __except (1) { return false; } }
    uint32 LmU32(const void* At) { uint32 V = 0; LmRead(At, &V, 4); return V; }
    const UObject* LmPtr(const void* At) { const UObject* V = nullptr; LmRead(At, &V, 8); return V; }
    // A property's own data (ArrayProperty.Inner, StructProperty.Struct, BoolProperty's byte and mask, ByteProperty.Enum,
    // EnumProperty's underlying property then Enum) starts right after UProperty: Offset_Internal + 0x2C (0x70 on 4.20).
    uint32 LmTail() { return Offsets::Offset_Internal + 0x2C; }
    FILE* LmOut = nullptr;
    int LmLines = 0;
    void LmLine(const char* Fmt, ...) {
        if (!LmOut || ++LmLines > 60000) return;
        va_list A; va_start(A, Fmt); vfprintf(LmOut, Fmt, A); va_end(A); fputc('\n', LmOut);
    }
    // A pointer read from game memory names a live object only if the object table has it at its own index. Anything
    // else (a list of numbers read as pointers, a freed object) is never followed: reading its name faulted Season 5.
    bool LmIsObject(const UObject* O) {
        if (!O || (uintptr_t(O) & 7)) return false;
        int32 Index = -1; if (!LmRead(&O->Index, &Index, 4)) return false;
        return Index >= 0 && Index < TUObjectArray::Num() && TUObjectArray::GetObjectByIndex(Index) == O;
    }
    std::string LmName(const UObject* O) { return LmIsObject(O) ? std::string(O->Name.ToString().c_str()) : std::string(O ? "?" : "none"); }
    bool LmHas(const std::string& S, const char* const* Keys) {
        std::string L = S; for (auto& C : L) C = char(tolower((unsigned char)C));
        for (; *Keys; ++Keys) { std::string K = *Keys; for (auto& C : K) C = char(tolower((unsigned char)C)); if (L.find(K) != std::string::npos) return true; }
        return false;
    }
    bool LmIsProperty(const UObject* F) { if (!LmIsObject(F)) return false; const std::string T = UiClassName(F); return T.size() > 8 && T.compare(T.size() - 8, 8, "Property") == 0; }
    // Property types whose own data starts with a pointer to a type (struct, class, enum, inner property).
    bool LmTailIsPointer(const std::string& T) {
        return T == "StructProperty" || T == "ObjectProperty" || T == "ClassProperty" || T == "SoftObjectProperty" || T == "SoftClassProperty"
            || T == "WeakObjectProperty" || T == "LazyObjectProperty" || T == "InterfaceProperty" || T == "ByteProperty" || T == "ArrayProperty" || T == "SetProperty";
    }
    std::string LmFString(const uint8* At) {
        const wchar_t* Data = nullptr; int32 Num = 0;
        if (!LmRead(At, &Data, 8) || !LmRead(At + 8, &Num, 4) || !Data || Num <= 0) return "\"\"";
        if (Num > 300) Num = 300;
        std::wstring W(size_t(Num), L'\0');
        if (!LmRead(Data, W.data(), size_t(Num) * 2)) return "?";
        std::string S = "\""; for (wchar_t C : W) { if (!C) break; S += (C < 128 ? char(C) : '?'); } return S + "\"";
    }
    std::string LmFName(const uint8* At) { alignas(8) uint8 Raw[8]{}; if (!LmRead(At, Raw, 8)) return "?"; return ((const FName*)Raw)->ToString().c_str(); }
    std::string LmObjectText(const UObject* O) { return !O ? std::string("null") : LmIsObject(O) ? UiClassName(O) + " " + UiPath(O) : std::string("(not an object)"); }
    void LmFields(const UStruct* S, const uint8* Base, int Depth, const std::string& Indent, const char* const* Only, bool Supers);
    // One field: its name, type, offset and (with Base) its value. Structs and arrays of structs open up to Depth.
    void LmField(const UField* F, const uint8* Base, int Depth, const std::string& Indent) {
        const std::string Name = LmName((const UObject*)F), Type = UiClassName((const UObject*)F);
        const uint32 Off = LmU32((const uint8*)F + Offsets::Offset_Internal);
        const uint32 Size = LmU32((const uint8*)F + Offsets::ElementSize);
        const UObject* Extra = LmTailIsPointer(Type) ? LmPtr((const uint8*)F + LmTail()) : nullptr;
        if (!LmIsObject(Extra)) Extra = nullptr;
        std::string Note;
        if (Type == "StructProperty" || Type == "ByteProperty" || Type == "ObjectProperty" || Type == "SoftObjectProperty" || Type == "ClassProperty" || Type == "WeakObjectProperty")
            Note = Extra ? " <" + LmName(Extra) + ">" : "";
        if (Type == "ArrayProperty" && Extra && LmIsProperty(Extra)) {
            const UObject* In = LmTailIsPointer(UiClassName(Extra)) ? LmPtr((const uint8*)Extra + LmTail()) : nullptr;
            Note = " <" + UiClassName(Extra) + (LmIsObject(In) ? " " + LmName(In) : std::string()) + ">";
        }
        if (Type == "EnumProperty") { const UObject* E = LmPtr((const uint8*)F + LmTail() + 8); Note = LmIsObject(E) ? " <" + LmName(E) + ">" : ""; }
        if (Type == "Function") return;
        if (!Base) { LmLine("%s%s %s%s off=0x%X size=0x%X", Indent.c_str(), Name.c_str(), Type.c_str(), Note.c_str(), Off, Size); return; }
        const uint8* At = Base + Off;
        std::string Value = "(" + Type + ")";
        if (Type == "BoolProperty") { uint8 ByteOff = 0, Mask = 0, V = 0; LmRead((const uint8*)F + LmTail() + 1, &ByteOff, 1); LmRead((const uint8*)F + LmTail() + 2, &Mask, 1); LmRead(At + ByteOff, &V, 1); Value = (V & Mask) ? "true" : "false"; }
        else if (Type == "IntProperty" || Type == "UInt32Property") { int32 V = 0; LmRead(At, &V, 4); Value = std::to_string(V); }
        else if (Type == "FloatProperty") { float V = 0; LmRead(At, &V, 4); char B[48]; snprintf(B, sizeof(B), "%g", double(V)); Value = B; }
        else if (Type == "ByteProperty") { uint8 V = 0; LmRead(At, &V, 1); Value = std::to_string(V) + (Extra ? " " + StoreEnumName((const UEnum*)Extra, V) : std::string()); }
        else if (Type == "EnumProperty") { uint8 V = 0; LmRead(At, &V, 1); const UObject* E = LmPtr((const uint8*)F + LmTail() + 8); Value = std::to_string(V) + (LmIsObject(E) ? " " + StoreEnumName((const UEnum*)E, V) : std::string()); }
        else if (Type == "NameProperty") Value = LmFName(At);
        else if (Type == "StrProperty") Value = LmFString(At);
        else if (Type == "ObjectProperty" || Type == "ClassProperty") Value = LmObjectText(LmPtr(At));
        else if (Type == "SoftObjectProperty" || Type == "SoftClassProperty") Value = "soft " + LmFName(At + 0x10) + " " + LmFString(At + 0x18);
        LmLine("%s%s = %s   [%s%s off=0x%X]", Indent.c_str(), Name.c_str(), Value.c_str(), Type.c_str(), Note.c_str(), Off);
        if (Depth <= 0) return;
        if (Type == "StructProperty" && Extra) LmFields((const UStruct*)Extra, At, Depth - 1, Indent + "    ", nullptr, true);
        if (Type == "ArrayProperty" && Extra && LmIsProperty(Extra)) {
            const uint8* Data = (const uint8*)LmPtr(At); int32 Num = 0; LmRead(At + 8, &Num, 4);
            const uint32 Stride = LmU32((const uint8*)Extra + Offsets::ElementSize);
            const std::string InType = UiClassName(Extra);
            if (Num > 80) Num = 80;
            for (int32 i = 0; Data && i < Num && Stride && Stride < 0x1000; ++i) {
                const uint8* Elem = Data + size_t(i) * Stride;
                if (InType == "StructProperty") {
                    LmLine("%s  [%d]", Indent.c_str(), i);
                    if (const UObject* St = LmPtr((const uint8*)Extra + LmTail()); LmIsObject(St)) LmFields((const UStruct*)St, Elem, Depth - 1, Indent + "    ", nullptr, true);
                } else if (InType == "ObjectProperty" || InType == "ClassProperty") LmLine("%s  [%d] %s", Indent.c_str(), i, LmObjectText(LmPtr(Elem)).c_str());
                else if (InType == "NameProperty") LmLine("%s  [%d] %s", Indent.c_str(), i, LmFName(Elem).c_str());
                else if (InType == "StrProperty") LmLine("%s  [%d] %s", Indent.c_str(), i, LmFString(Elem).c_str());
                else { LmLine("%s  (%d %s elements)", Indent.c_str(), Num, InType.c_str()); break; }
            }
        }
    }
    // A struct's or class's fields (with Supers, its bases' too, nearest first). Only: keep fields whose name has one of these words.
    void LmFields(const UStruct* S, const uint8* Base, int Depth, const std::string& Indent, const char* const* Only, bool Supers) {
        int Levels = 0;
        for (; S && Levels < 24; S = Supers ? StoreSafeSuper(S) : nullptr, ++Levels) {
            const std::string Sn = LmName((const UObject*)S);
            if (Sn == "Object") break;
            int Count = 0;
            for (const UField* F = StoreSafeChildren(S); F && Count < 1500; F = StoreSafeNext(F), ++Count) {
                if (!LmIsProperty((const UObject*)F)) continue;
                if (Only && !LmHas(LmName((const UObject*)F), Only)) continue;
                LmField(F, Base, Depth, Indent);
            }
        }
    }
    // A field of an object's class (or its bases) by name, or null.
    const UField* LmFindField(const UObject* Obj, const char* Name) {
        int Levels = 0;
        for (const UStruct* S = (const UStruct*)StoreSafeClass(Obj); S && Levels < 24; S = StoreSafeSuper(S), ++Levels)
            for (const UField* F = StoreSafeChildren(S); F; F = StoreSafeNext(F))
                if (LmName((const UObject*)F) == Name) return F;
        return nullptr;
    }
    // A panel (row) the mode screen fills: each child in order, and the playlist a tile shows.
    void LmPanel(const std::string& Field, const UObject* Panel) {
        const uint32 SlotsOff = Panel->GetOffset("Slots");
        if (SlotsOff == uint32(-1)) return;
        const uint8* Data = (const uint8*)LmPtr((const uint8*)Panel + SlotsOff); int32 Num = 0; LmRead((const uint8*)Panel + SlotsOff + 8, &Num, 4);
        LmLine("      %s holds %d:", Field.c_str(), Num);
        for (int32 i = 0; Data && i < Num && i < 40; ++i) {
            const UObject* Slot = LmPtr(Data + size_t(i) * 8);
            if (!LmIsObject(Slot)) continue;
            const uint32 ContentOff = Slot->GetOffset("Content");
            const UObject* Content = ContentOff == uint32(-1) ? nullptr : LmPtr((const uint8*)Slot + ContentOff);
            if (!LmIsObject(Content)) { LmLine("        [%d] (empty)", i); continue; }
            LmLine("        [%d] %s %s", i, UiClassName(Content).c_str(), LmName(Content).c_str());
            if (const UField* Data = LmFindField(Content, "TilePlaylistData")) LmField(Data, (const uint8*)Content, 1, "            ");
        }
    }
    // A picture widget: what its brush draws now, and whether it is still downloading.
    void LmPicture(const std::string& Field, const UObject* Image) {
        const uint32 BrushOff = Image->GetOffset("Brush");
        if (BrushOff == uint32(-1)) return;
        const UObject* Res = LmPtr((const uint8*)Image + BrushOff + 0x48); // FSlateBrush::ResourceObject
        const uint32 DlOff = Image->GetOffset("bDownloadingExternalMedia");
        uint8 Dl = 0; if (DlOff != uint32(-1)) LmRead((const uint8*)Image + DlOff, &Dl, 1);
        LmLine("      %s picture: %s%s", Field.c_str(), LmObjectText(Res).c_str(), DlOff == uint32(-1) ? "" : (Dl & 1) ? " (downloading)" : " (not downloading)");
    }
    void LobbyModesWrite() {
        auto Engine = UEngine::GetEngine();
        auto Viewport = Engine ? Engine->GameViewport : nullptr;
        const UObject* World = Viewport ? (const UObject*)Viewport->World : nullptr;
        const bool InLobby = StoreObjectName(World).find("Frontend") != std::string::npos;
        wchar_t FileName[64]; swprintf_s(FileName, L"lobby-modes-%.2f-%s.txt", double(VersionInfo.FortniteVersion), InLobby ? L"lobby" : L"match");
        const auto File = DataFile(FileName);
        if (File.empty() || _wfopen_s(&LmOut, File.c_str(), L"w") != 0 || !LmOut) { LmOut = nullptr; return; }
        LmLines = 0;
        SYSTEMTIME T; GetLocalTime(&T);
        LmLine("=== %02d:%02d:%02d pid=%lu Fortnite %.2f, world %s: the game mode screen (Ctrl+Shift+F7) ===", T.wHour, T.wMinute, T.wSecond,
            GetCurrentProcessId(), double(VersionInfo.FortniteVersion), StoreObjectName(World).c_str());
        if (VersionInfo.FortniteVersion >= 12.10 || !Offsets::Offset_Internal || !Offsets::ElementSize) {
            LmLine("this build keeps its fields elsewhere (FField); nothing more is read");
            fclose(LmOut); LmOut = nullptr; return;
        }
        static const char* const PlaylistWords[] = { "Playlist", nullptr };
        auto W = UWorld::GetWorld();
        const UObject* Instance = W ? (const UObject*)W->OwningGameInstance : nullptr;
        LmLine("");
        LmLine("== A. game instance %s: playlist fields and their values ==", LmObjectText(Instance).c_str());
        if (Instance) LmFields((const UStruct*)StoreSafeClass(Instance), (const uint8*)Instance, 3, "  ", PlaylistWords, true);

        static const char* const TypeWords[] = { "Playlist", "Matchmaking", "Subgame", "ModeSelect", "GameModeTile", "CMS", "HearingAccess", "SoundIndicator", "SoundVisual", nullptr };
        static const char* const WidgetWords[] = { "Playlist", "Matchmaking", "GameMode", "Subgame", "ModeSelect", "Tile", nullptr };
        static const char* const InfoWords[] = { "PlaylistInfo", "CMS", "Subgame", "ContentPage", nullptr };
        static const char* const PlaylistFieldWords[] = { "Image", "Category", "Display", "Priority", "Default", "Visible", "Limited",
            "Tile", "Advert", "Enabled", "Hidden", "Rating", "Front", "UI", "Name", "Icon", "Texture", "Brush", nullptr };
        const UClass* UserWidget = FindClass("UserWidget");
        const int N = TUObjectArray::Num();
        LmLine("");
        LmLine("== B. playlist, matchmaking and content page types in this build ==");
        int Types = 0;
        for (int i = 0; i < N && Types < 250; ++i) {
            const UObject* Obj = TUObjectArray::GetObjectByIndex(i);
            const std::string Meta = Obj ? UiClassName(Obj) : std::string();
            if (Meta != "Class" && Meta != "ScriptStruct" && Meta != "BlueprintGeneratedClass" && Meta != "WidgetBlueprintGeneratedClass") continue;
            const std::string Name = LmName(Obj);
            if (!LmHas(Name, TypeWords)) continue;
            ++Types;
            const UStruct* Super = StoreSafeSuper((const UStruct*)Obj);
            LmLine("%s %s : %s", Meta.c_str(), Name.c_str(), Super ? LmName((const UObject*)Super).c_str() : "-");
            LmFields((const UStruct*)Obj, nullptr, 0, "    ", nullptr, false);
        }
        LmLine("");
        LmLine("== C. mode screen widgets that exist now (class, path, then what each holds) ==");
        int Widgets = 0;
        for (int i = 0; UserWidget && i < N && Widgets < 150; ++i) {
            const UObject* Obj = TUObjectArray::GetObjectByIndex(i);
            if (!StoreLive(Obj) || !StoreSafeClass(Obj) || !Obj->IsA(UserWidget)) continue;
            const std::string Cls = UiClassName(Obj);
            if (!LmHas(Cls, WidgetWords)) continue;
            ++Widgets;
            LmLine("%s  %s", Cls.c_str(), UiPath(Obj).c_str());
            // The widget's own fields down to its common base: its child widgets, playlist data and pictures.
            int Levels = 0;
            for (const UStruct* S = (const UStruct*)StoreSafeClass(Obj); S && Levels < 8; S = StoreSafeSuper(S), ++Levels) {
                const std::string Sn = LmName((const UObject*)S);
                if (Sn == "UserWidget" || Sn == "Widget" || Sn == "Object" || Sn == "CommonButton" || Sn == "CommonUserWidget" || Sn == "CommonActivatablePanel" || Sn == "FortActivatablePanel") break;
                LmLine("    [%s]", Sn.c_str());
                LmFields(S, (const uint8*)Obj, 1, "      ", nullptr, false);
                for (const UField* F = StoreSafeChildren(S); F; F = StoreSafeNext(F)) {
                    if (UiClassName((const UObject*)F) != "ObjectProperty") continue;
                    const UObject* Child = LmPtr((const uint8*)Obj + LmU32((const uint8*)F + Offsets::Offset_Internal));
                    if (!LmIsObject(Child) || !StoreLive(Child)) continue;
                    LmPanel(LmName((const UObject*)F), Child);
                    LmPicture(LmName((const UObject*)F), Child);
                }
            }
        }
        LmLine("");
        LmLine("== D1. content page objects (playlist information and the like) ==");
        int Infos = 0;
        for (int i = 0; i < N && Infos < 40; ++i) {
            const UObject* Obj = TUObjectArray::GetObjectByIndex(i);
            if (!StoreLive(Obj) || !StoreSafeClass(Obj) || (UserWidget && Obj->IsA(UserWidget))) continue;
            const std::string Cls = UiClassName(Obj);
            if (Cls == "Class" || Cls == "ScriptStruct" || Cls == "Function" || LmIsProperty(Obj) || !LmHas(Cls, InfoWords)) continue;
            ++Infos;
            LmLine("%s  %s", Cls.c_str(), UiPath(Obj).c_str());
            LmFields((const UStruct*)StoreSafeClass(Obj), (const uint8*)Obj, 3, "    ", nullptr, true);
        }
        LmLine("");
        LmLine("== D2. loaded playlists: display fields ==");
        int Lists = 0;
        for (int i = 0; i < N && Lists < 60; ++i) {
            const UObject* Obj = TUObjectArray::GetObjectByIndex(i);
            if (!Obj || !StoreSafeClass(Obj) || (Obj->ObjectFlags & 0x10)) continue; // not the class default object
            const std::string Cls = UiClassName(Obj);
            if (Cls.rfind("FortPlaylist", 0) != 0 || Cls.find("Info") != std::string::npos) continue;
            ++Lists;
            LmLine("%s  %s", Cls.c_str(), UiPath(Obj).c_str());
            LmFields((const UStruct*)StoreSafeClass(Obj), (const uint8*)Obj, 1, "    ", PlaylistFieldWords, true);
        }
        // E. Sound with Visualize Sound Effects on: seasons whose FortRuntimeOptions has no mute-instead flag (Season 5)
        // mute the game some other way. The sound mixes and sound classes the game has now, and its hearing settings.
        static const char* const HearingWords[] = { "Hearing", "Visualiz", "SoundIndicator", "Sound", "Audio", "Volume", "Mute", "Spatial", nullptr };
        LmLine("");
        LmLine("== E. sound: hearing settings, sound mixes and sound class volumes ==");
        for (const char* Name : { "FortGameUserSettings", "FortRuntimeOptions", "FortClientSettingsRecord", "FortLocalPlayer" }) {
            const UClass* C = FindClass(Name);
            if (!C) { LmLine("%s: not in this build", Name); continue; }
            const UObject* Live = StoreFindLiveOf(C);
            const UObject* Obj = Live ? Live : LibDefaultRead(C);
            LmLine("%s %s", Live ? "live" : "default object of", LmObjectText(Obj).c_str());
            if (Obj) LmFields((const UStruct*)C, (const uint8*)Obj, 1, "    ", HearingWords, true);
        }
        int Mixes = 0, Classes = 0;
        for (int i = 0; i < N && (Mixes < 60 || Classes < 120); ++i) {
            const UObject* Obj = TUObjectArray::GetObjectByIndex(i);
            if (!Obj || !StoreSafeClass(Obj) || (Obj->ObjectFlags & 0x10)) continue;
            const std::string Cls = UiClassName(Obj);
            if (Cls == "SoundMix" && Mixes < 60) { ++Mixes; LmLine("SoundMix %s", UiPath(Obj).c_str()); LmFields((const UStruct*)StoreSafeClass(Obj), (const uint8*)Obj, 2, "    ", nullptr, false); }
            else if (Cls == "SoundClass" && Classes < 120) {
                ++Classes;
                const uint32 PropsOff = Obj->GetOffset("Properties");
                float Volume = -1.f; if (PropsOff != uint32(-1)) LmRead((const uint8*)Obj + PropsOff, &Volume, 4); // FSoundClassProperties.Volume is first
                LmLine("SoundClass %s volume=%g", UiPath(Obj).c_str(), double(Volume));
            }
        }
        LmLine("");
        LmLine("=== end: %d types, %d widgets, %d content objects, %d playlists, %d sound mixes, %d sound classes ===", Types, Widgets, Infos, Lists, Mixes, Classes);
        fclose(LmOut); LmOut = nullptr;
        char Done[160]; snprintf(Done, sizeof(Done), "lobby modes: written to lobby-modes-%.2f-%s.txt (%d mode screen widgets)", double(VersionInfo.FortniteVersion), InLobby ? "lobby" : "match", Widgets);
        Log(Done);
    }
    void WidgetKeyTick() {
        static bool Was = false;
        const bool Key = GameHasInput() && (GetAsyncKeyState(VK_CONTROL) & 0x8000) && (GetAsyncKeyState(VK_SHIFT) & 0x8000) && (GetAsyncKeyState(VK_F7) & 0x8000);
        if (Key && !Was && MessageHook && GameWindow) PostMessageW(GameWindow, WidgetMessage, 1, 0);
        Was = Key;
    }

    DWORD WINAPI EditLoop(void*) { for (;;) { EditTick(); StoreDumpTick(); UiImageDumpTick(); WidgetKeyTick(); StoreInjectTick(); Sleep(4); } }

    // ---- Dev Kit camera share (Dev Console on-screen markers) ------------------------------------
    // Only while dev-camera-on.txt exists, which only the Dev Kit launcher's Dev Console creates: the camera's
    // position, angles and field of view go to a small shared memory block (Local\TiltedDevCamera_<pid>) so the
    // launcher can place player markers over the game. Nothing is sent anywhere else.
    volatile LONG DevCameraOn = 0;
    struct DevCamera { LONG Seq; float X, Y, Z, Pitch, Yaw, Roll, Fov; };
    DevCamera* DevCameraView = nullptr;
    // Player positions as this game shows them (same frame as the camera), so the Dev Console markers and radar
    // sit exactly on the players instead of trailing behind the match server's numbers. Only while a Dev Kit
    // match server runs on this same PC (it creates Local\SyndicateDevLive; see PublishDevLive in SpectraBots).
    volatile LONG DevPawnsOn = 0, DevAimLevel = 0, DevDrawMarkers = 0, DevDrawRadar = 0;
    // Dev Console cheats (Dev Kit only, only with a Dev Kit match server on this PC): fly, no recoil, no
    // bullet drop. The match server does its own part (see DevApplyCheats in SpectraBots).
    volatile LONG DevLocalServer = 0, DevFlyOn = 0, DevNoRecoil = 0, DevNoDrop = 0, DevFlyKey = VK_F8, DevFreeCamOn = 0, DevFlySpeed = 8000;
    void DevReadCheats() {
        const bool Console = FlagFile(L"dev-console-on.txt");
        InterlockedExchange(&DevFlyOn, Console && FlagFile(L"dev-fly-on.txt") ? 1 : 0);
        InterlockedExchange(&DevNoRecoil, Console && FlagFile(L"dev-no-recoil.txt") ? 1 : 0);
        InterlockedExchange(&DevNoDrop, Console && FlagFile(L"dev-no-drop.txt") ? 1 : 0);
        { const int Speed = atoi(ReadSmallFile(L"dev-fly-speed.txt").c_str()); InterlockedExchange(&DevFlySpeed, Speed >= 1000 && Speed <= 120000 ? Speed : 8000); }
        const std::string Key = ReadSmallFile(L"dev-fly-key.txt");
        LONG Vk = VK_F8;
        if (Key.rfind("key:", 0) == 0) { const int Code = atoi(Key.c_str() + 4); if (Code > 7 && Code < 255) Vk = Code; }
        else if (Key == "mouse:middle") Vk = VK_MBUTTON; else if (Key == "mouse:x1") Vk = VK_XBUTTON1; else if (Key == "mouse:x2") Vk = VK_XBUTTON2;
        InterlockedExchange(&DevFlyKey, Vk);
    }
    // Head and Foot are where the game itself draws that point on screen (its own ProjectWorldLocationToScreen,
    // in viewport pixels, ViewW x ViewH): no camera maths outside the game, so the markers land exactly on players.
    struct DevPawn { char Name[48]; float X, Y, Z; LONG Team; float HeadX, HeadY, FootX, FootY; LONG OnScreen, Local; };
    struct DevPawns { LONG Seq, Count, ViewW, ViewH; DevPawn Items[160]; };
    DevPawns* DevPawnsView = nullptr;
    void ReadDevCamera() {
        // Everything from the Dev Console (markers, aim assist, fly, no recoil, no drop) only while the Dev Console
        // itself is switched on in Settings > Modded. Its own switches used to stay in effect after the Dev Console
        // was turned off (aim assist kept running and Season 8 crashed whenever the player aimed).
        const bool Console = FlagFile(L"dev-console-on.txt");
        // Bot markers on is enough: the separate camera switch was sometimes missing (no markers, nothing shared).
        const bool On = Console && (FlagFile(L"dev-camera-on.txt") || FlagFile(L"dev-markers-on.txt"));
        if (InterlockedExchange(&DevCameraOn, On ? 1 : 0) != (On ? 1 : 0)) Log(On ? "dev camera share on (Dev Console markers)" : "dev camera share off");
        // Dev aim assist (Dev Kit only): dev-aim-assist.txt holds the strength, 1 (light) to 3 (strong).
        const std::string Aim = ReadSmallFile(L"dev-aim-assist.txt");
        const LONG AimLevel = Console && FlagFile(L"dev-aim-assist.txt") ? (Aim == "3" ? 3 : Aim == "1" ? 1 : 2) : 0;
        bool LocalDevServer = false;
        if (Console) if (HANDLE Live = OpenFileMappingW(FILE_MAP_READ, FALSE, L"Local\\TiltedDevLive")) { LocalDevServer = true; CloseHandle(Live); }
        // Season 8 and later: no player share (bot markers). Turning Bot markers on crashed Season 8 every time, even
        // with the in-game drawing off; the markers need the game's screen projection for every player every frame.
        const bool ShareOk = VersionInfo.FortniteVersion < 8.f;
        if (On && LocalDevServer && !ShareOk) { static bool Told = false; if (!Told) { Told = true; Log("dev markers: off in Season 8 and later (turning them on crashed the game)"); } }
        if (InterlockedExchange(&DevPawnsOn, (LocalDevServer && On && ShareOk) ? 1 : 0) != ((LocalDevServer && On && ShareOk) ? 1 : 0)) Log(LocalDevServer && On && ShareOk ? "dev player share on (local Dev Kit match server)" : "dev player share off");
        InterlockedExchange(&DevLocalServer, LocalDevServer ? 1 : 0);
        // Free cam (Level Editor): a detached debug camera. Gated only on a local Dev Kit server being present (the
        // SyndicateDevLive mapping), NOT on the Dev Console toggle, so the Level Editor can switch it on by itself.
        bool FreeCamServer = false;
        if (HANDLE Live = OpenFileMappingW(FILE_MAP_READ, FALSE, L"Local\\TiltedDevLive")) { FreeCamServer = true; CloseHandle(Live); }
        const LONG FreeCam = (FreeCamServer && FlagFile(L"free-cam-on.txt")) ? 1 : 0;
        if (InterlockedExchange(&DevFreeCamOn, FreeCam) != FreeCam) Log(FreeCam ? "free cam: requested (debug camera)" : "free cam: off");
        DevReadCheats();
        const LONG Markers = LocalDevServer && FlagFile(L"dev-markers-on.txt") ? 1 : 0, Radar = 0; // the radar was removed
        InterlockedExchange(&DevDrawMarkers, Markers); InterlockedExchange(&DevDrawRadar, Radar);
        const LONG AimNow = LocalDevServer ? AimLevel : 0;
        if (InterlockedExchange(&DevAimLevel, AimNow) != AimNow) { char Line[96]; snprintf(Line, sizeof(Line), AimNow ? "dev aim assist on (strength %ld, bots only)" : "dev aim assist off", AimNow); Log(Line); }
    }
    // ProjectWorldLocationToScreen(WorldLocation, ScreenLocation&, bPlayerViewportRelative) -> bool, called with
    // a raw parameter block (offsets found once) so ~300 calls a frame stay cheap.
    UFunction* DevProjectFn = nullptr; UFunction* DevViewportFn = nullptr;
    int32 DevPjWorld = -1, DevPjScreen = -1, DevPjRelative = -1, DevPjReturn = -1, DevPjSize = 0, DevVpX = -1, DevVpY = -1, DevVpSize = 0;
    bool DevProjectReady(UObject* PC) {
        if (DevProjectFn && DevViewportFn) return DevPjWorld >= 0 && DevPjScreen >= 0 && DevPjReturn >= 0 && DevVpX >= 0 && DevVpY >= 0;
        DevProjectFn = PC->GetFunction("ProjectWorldLocationToScreen");
        DevViewportFn = PC->GetFunction("GetViewportSize");
        if (!DevProjectFn || !DevViewportFn) { Log("dev markers: ProjectWorldLocationToScreen or GetViewportSize not found"); DevProjectFn = DevViewportFn = (UFunction*)1; return false; }
        auto P = DevProjectFn->GetParamsNamed(); DevPjSize = int32(P.Size);
        for (auto& Pm : P.NameOffsetMap) {
            if (Pm.Name == "WorldLocation") DevPjWorld = int32(Pm.Offset);
            else if (Pm.Name == "ScreenLocation") DevPjScreen = int32(Pm.Offset);
            else if (Pm.Name == "bPlayerViewportRelative") DevPjRelative = int32(Pm.Offset);
            else if (Pm.Name == "ReturnValue") DevPjReturn = int32(Pm.Offset);
        }
        auto V = DevViewportFn->GetParamsNamed(); DevVpSize = int32(V.Size);
        for (auto& Pm : V.NameOffsetMap) { if (Pm.Name == "SizeX") DevVpX = int32(Pm.Offset); else if (Pm.Name == "SizeY") DevVpY = int32(Pm.Offset); }
        char Line[200]; snprintf(Line, sizeof(Line), "dev markers: projection params world %d screen %d relative %d return %d (size %d), viewport %d/%d", DevPjWorld, DevPjScreen, DevPjRelative, DevPjReturn, DevPjSize, DevVpX, DevVpY); Log(Line);
        return DevPjWorld >= 0 && DevPjScreen >= 0 && DevPjReturn >= 0 && DevVpX >= 0 && DevVpY >= 0 && DevPjSize <= 64 && DevVpSize <= 32;
    }
    bool DevProject(UObject* PC, float X, float Y, float Z, float& SX, float& SY) {
        alignas(16) uint8_t Buf[64]{};
        float W[3] = { X, Y, Z }; memcpy(Buf + DevPjWorld, W, 12);
        PC->ProcessEvent(DevProjectFn, Buf);
        const float* S = (const float*)(Buf + DevPjScreen); SX = S[0]; SY = S[1];
        return Buf[DevPjReturn] != 0;
    }
    int32 DevPawnPs = -2, DevPsTeam = -2;
    const UClass* DevPawnClass = nullptr;
    struct DevNameCache { UObject* State = nullptr; std::string Name; };
    std::unordered_map<UObject*, DevNameCache> DevNames;
    // A player's name: GetPlayerName where the season has it, else the PlayerName property (Season 1 has no
    // callable GetPlayerName, which left the markers without names).
    std::string DevPlayerName(UObject* State) {
        std::string Out;
        if (auto Fn = State->GetFunction("GetPlayerName")) { auto N = State->Call<FString>(Fn); Out = N.ToString().c_str(); N.Free(); }
        if (Out.empty()) {
            static int32 Off = -2; if (Off == -2) Off = int32(State->GetOffset("PlayerName"));
            if (Off >= 0) { auto& S = *(FString*)(__int64(State) + Off); if (S.Num() > 1) Out = S.ToString().c_str(); }
        }
        return Out;
    }
    // The team, or -1. The property is looked up again (once a second) until it is found.
    LONG DevTeamOf(UObject* State) {
        if (!State) return -1;
        if (DevPsTeam < 0) {
            static ULONGLONG Retry = 0; const ULONGLONG Now = GetTickCount64();
            if (Now < Retry) return -1;
            Retry = Now + 1000;
            DevPsTeam = int32(State->GetOffset("TeamIndex"));
            static int Logged = 0;
            if (Logged < 2) { ++Logged; char Line[96]; snprintf(Line, sizeof(Line), "dev draw: TeamIndex at %d", DevPsTeam); Log(Line); }
            if (DevPsTeam < 0) return -1;
        }
        return LONG(*(uint8_t*)(__int64(State) + DevPsTeam));
    }
    // Dev markers and aim assist only look at bots within 100 m.
    constexpr float DevMaxMetres = 100.f;
    void DevPawnsExport(UWorld* World, UObject* PC, UObject* LocalPawn) {
        if (!DevPawnsOn) return;
        if (!DevPawnsView) {
            wchar_t Name[64]; swprintf_s(Name, L"Local\\TiltedDevPawns_%lu", GetCurrentProcessId());
            if (HANDLE Map = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(DevPawns), Name))
                DevPawnsView = (DevPawns*)MapViewOfFile(Map, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(DevPawns)); // kept for the process lifetime
            if (!DevPawnsView) return;
        }
        if (!DevPawnClass) { DevPawnClass = FindClass("FortPlayerPawnAthena"); if (!DevPawnClass) return; }
        const bool CanProject = DevProjectReady(PC);
        LONG ViewW = 0, ViewH = 0;
        if (CanProject) { alignas(16) uint8_t Vp[32]{}; PC->ProcessEvent(DevViewportFn, Vp); ViewW = *(int32*)(Vp + DevVpX); ViewH = *(int32*)(Vp + DevVpY); }
        static ActorList Found;
        SyndicateAllActors(World, DevPawnClass, Found);
        InterlockedIncrement(&DevPawnsView->Seq); // odd: being written
        DevPawnsView->ViewW = ViewW; DevPawnsView->ViewH = ViewH;
        LONG Count = 0;
        for (int i = 0; i < Found.Num() && Count < 160; ++i) {
            auto Pawn = Found[i];
            if (!Pawn) continue;
            if (LocalPawn && (UObject*)Pawn != LocalPawn) {
                const auto A = Pawn->K2_GetActorLocation(), B = ((AActor*)LocalPawn)->K2_GetActorLocation();
                const double Dx = A.X - B.X, Dy = A.Y - B.Y, Dz = A.Z - B.Z;
                if (Dx * Dx + Dy * Dy + Dz * Dz > double(DevMaxMetres) * DevMaxMetres * 10000.0) continue;
            }
            if (DevPawnPs == -2) DevPawnPs = int32(((UObject*)Pawn)->GetOffset("PlayerState"));
            auto State = DevPawnPs >= 0 ? *(UObject**)(__int64(Pawn) + DevPawnPs) : nullptr;
            auto& Item = DevPawnsView->Items[Count];
            auto& Cached = DevNames[(UObject*)Pawn];
            if (State && Cached.State != State) {
                Cached.State = State; Cached.Name.clear();
                Cached.Name = DevPlayerName(State);
            }
            Item.Team = DevTeamOf(State);
            strncpy_s(Item.Name, Cached.Name.c_str(), _TRUNCATE);
            auto L = Pawn->K2_GetActorLocation(); Item.X = L.X; Item.Y = L.Y; Item.Z = L.Z;
            Item.Local = (UObject*)Pawn == LocalPawn ? 1 : 0;
            // The actor location is the middle of the body: feet about 90 below, top of the head about 90 above.
            Item.OnScreen = CanProject && !Item.Local
                && DevProject(PC, L.X, L.Y, L.Z + 90.f, Item.HeadX, Item.HeadY)
                && DevProject(PC, L.X, L.Y, L.Z - 90.f, Item.FootX, Item.FootY) ? 1 : 0;
            ++Count;
        }
        DevPawnsView->Count = Count;
        InterlockedIncrement(&DevPawnsView->Seq); // even: complete
        if (DevNames.size() > 512) DevNames.clear(); // pawns come and go; names are looked up again
        static int Logged = 0;
        if (Logged < 3 && Count > 0) { ++Logged; char Line[160]; snprintf(Line, sizeof(Line), "dev markers: %ld players loaded, viewport %ldx%ld, projection %s", Count, ViewW, ViewH, CanProject ? "on" : "off"); Log(Line); }
    }
    // ---- Dev aim assist (Dev Kit only, keyboard and mouse) -----------------------------------------
    // For testing. Only while a Dev Kit match server runs on this PC and dev-aim-assist.txt exists, and it only
    // ever pulls toward BOTS (never toward a real player). While you aim down sights or shoot, when a bot
    // (also behind walls and builds, for testing) is within a few degrees of your crosshair, your aim is eased toward its chest, like a
    // controller's aim assist. Your own mouse movement always still counts; nothing is locked.
    class DevAimPC : public UObject { public: DEFINE_FUNC(GetControlRotation, FRotator); DEFINE_FUNC(SetControlRotation, void); DEFINE_FUNC(LineOfSightTo, bool); };
    class DevAimCamera : public UObject { public: DEFINE_FUNC(GetCameraLocation, FVector); DEFINE_FUNC(GetCameraRotation, FRotator); DEFINE_FUNC(GetFOVAngle, float); };
    class DevAimState : public UObject { public: DEFINE_BITFIELD_PROP(bIsABot); };
    int32 DevAimPs = -2, DevAimCam = -2;
    const UClass* DevAimClass = nullptr;
    ULONGLONG DevAimLast = 0;
    static float DevAngle(float A) { while (A > 180.f) A -= 360.f; while (A < -180.f) A += 360.f; return A; }
    void DevAimTick() {
        const LONG Level = DevAimLevel;
        const ULONGLONG Now = GetTickCount64();
        const float Dt = DevAimLast ? float(Now - DevAimLast) / 1000.f : 0.f; DevAimLast = Now;
        if (!Level || Dt <= 0.f || Dt > .1f || !GameHasInput()) return;
        // Season 8 and later: off. Season 8 crashed every time you aimed with it on.
        if (VersionInfo.FortniteVersion >= 8.f) { static bool Told = false; if (!Told) { Told = true; Log("dev aim assist: off in Season 8 and later (aiming crashed the game)"); } return; }
        auto Pawn = (TargetingPawn*)LocalPawn();
        if (!Pawn) return;
        // Aiming down sights (right mouse) or shooting (left mouse).
        const bool Aiming = (Pawn->HasbIsTargeting() && Pawn->GetbIsTargeting()) || (GetAsyncKeyState(VK_RBUTTON) & 0x8000) || (GetAsyncKeyState(VK_LBUTTON) & 0x8000);
        if (!Aiming) return;
        auto World = UWorld::GetWorld();
        auto Instance = World ? World->OwningGameInstance : nullptr;
        if (!Instance) return;
        for (auto Player : Instance->LocalPlayers) {
            auto PC = Player ? (DevAimPC*)(UObject*)Player->PlayerController : nullptr;
            if (!PC) continue;
            if (DevAimCam == -2) DevAimCam = int32(PC->GetOffset("PlayerCameraManager"));
            auto Camera = DevAimCam >= 0 ? *(DevAimCamera**)(__int64(PC) + DevAimCam) : nullptr;
            if (!Camera) return;
            const FVector Eye = Camera->GetCameraLocation();
            FRotator Aim = PC->GetControlRotation();
            if (!DevAimClass) { DevAimClass = FindClass("FortPlayerPawnAthena"); if (!DevAimClass) return; }
            static ActorList Found;
        SyndicateAllActors(World, DevAimClass, Found);
            // Strength: how far (degrees) from the crosshair a bot is picked up, and how fast the aim eases in.
            const float Cone = Level == 1 ? 3.5f : Level == 3 ? 8.f : 5.5f, Pull = Level == 1 ? 4.f : Level == 3 ? 13.f : 8.f;
            float BestScore = 1e9f, BestYaw = 0.f, BestPitch = 0.f;
            for (int i = 0; i < Found.Num(); ++i) {
                auto Other = Found[i];
                if (!Other || (UObject*)Other == (UObject*)Pawn) continue;
                if (DevAimPs == -2) DevAimPs = int32(((UObject*)Other)->GetOffset("PlayerState"));
                auto State = DevAimPs >= 0 ? *(DevAimState**)(__int64(Other) + DevAimPs) : nullptr;
                if (!State || !State->HasbIsABot() || !State->GetbIsABot()) continue; // bots only
                auto L = Other->K2_GetActorLocation();
                const float Dx = L.X - Eye.X, Dy = L.Y - Eye.Y, Dz = (L.Z + 35.f) - Eye.Z; // chest
                const float Flat = sqrtf(Dx * Dx + Dy * Dy);
                if (Flat < 50.f || Flat > DevMaxMetres * 100.f) continue; // 100 m
                const float Yaw = atan2f(Dy, Dx) * 57.29578f, Pitch = atan2f(Dz, Flat) * 57.29578f;
                const float DYaw = DevAngle(Yaw - float(Aim.Yaw)), DPitch = DevAngle(Pitch - float(Aim.Pitch));
                const float Off = sqrtf(DYaw * DYaw + DPitch * DPitch);
                if (Off > Cone || Off >= BestScore) continue;
                BestScore = Off; BestYaw = DYaw; BestPitch = DPitch;
            }
            if (BestScore > 1e8f) return;
            const float K = 1.f - expf(-Pull * Dt); // the same feel at any frame rate
            Aim.Yaw = float(Aim.Yaw) + BestYaw * K;
            Aim.Pitch = float(Aim.Pitch) + BestPitch * K;
            PC->SetControlRotation(Aim);
            static int Logged = 0;
            if (Logged < 3) { ++Logged; Log("dev aim assist: easing toward a bot"); }
            return; // the first local player is the one on screen
        }
    }
    // ---- Dev cheats on the game side ---------------------------------------------------------------------
    // The fly key (Dev Console > Cheats, default F8) switches dev-fly-on.txt; the match server picks it up within
    // a quarter of a second and switches flying on for you (Unreal's own ghost cheat: no collision).
    void DevFlyKeyTick() {
        static bool Held = false;
        const bool Down = DevLocalServer && GameHasInput() && (GetAsyncKeyState(int(DevFlyKey)) & 0x8000);
        if (Down && !Held) {
            const auto File = DataFile(L"dev-fly-on.txt");
            if (!File.empty()) {
                if (DevFlyOn) DeleteFileW(File.c_str());
                else if (HANDLE H = CreateFileW(File.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr); H != INVALID_HANDLE_VALUE) CloseHandle(H);
                InterlockedExchange(&DevFlyOn, DevFlyOn ? 0 : 1);
                Log(DevFlyOn ? "dev fly: on (fly key)" : "dev fly: off (fly key)");
            }
        }
        Held = Down;
    }
    class DevMovePawn : public UObject { public: DEFINE_FUNC(AddMovementInput, void); };
    // Game thread: while flying, Space goes up and Ctrl goes down (flying ignores jump and crouch); fly speed
    // matches the server's so the game does not pull you back.
    int32 DevCmcOff = -2, DevFlySpeedOff = -2;
    void DevFlyTick() {
        if (!DevLocalServer || !DevFlyOn || !GameHasInput()) return;
        auto Pawn = (DevMovePawn*)LocalPawn();
        if (!Pawn) return;
        if (DevCmcOff == -2) DevCmcOff = int32(Pawn->GetOffset("CharacterMovement"));
        if (auto Move = DevCmcOff >= 0 ? *(UObject**)(__int64(Pawn) + DevCmcOff) : nullptr) {
            if (DevFlySpeedOff == -2) DevFlySpeedOff = int32(Move->GetOffset("MaxFlySpeed"));
            if (DevFlySpeedOff >= 0) *(float*)(__int64(Move) + DevFlySpeedOff) = float(DevFlySpeed);
        }
        const float Up = (GetAsyncKeyState(VK_SPACE) & 0x8000) ? 1.f : 0.f, Down = (GetAsyncKeyState(VK_LCONTROL) & 0x8000) || (GetAsyncKeyState('C') & 0x8000) ? 1.f : 0.f;
        if (Up - Down != 0.f) Pawn->AddMovementInput(FVector(0, 0, 1), Up - Down, false);
    }
    // Free cam (ToggleDebugCamera) was removed: in these shipping builds it calls a pure virtual function and
    // Fortnite closes with "Pure virtual function being called". Fly (dev-fly-on.txt) is the editing camera.
    void DevFreeCamTick() {}
    // No recoil: the recoil numbers of the gun in your hands are set to zero in your game (your game applies
    // recoil to your own aim). The original numbers come back when the switch is turned off.
    struct DevRecoilSave { uint8_t* Row; std::vector<std::pair<int32, float>> Values; };
    std::vector<DevRecoilSave> DevRecoilSaved;
    std::vector<int32> DevRecoilFields;
    int32 DevWeaponOff = -2, DevWeaponDataOff = -2, DevStatHandleOff = -2;
    void DevRecoilTick() {
        const bool Want = DevLocalServer && DevNoRecoil;
        if (!Want) {
            if (!DevRecoilSaved.empty()) { for (auto& S : DevRecoilSaved) for (auto& [Off, V] : S.Values) *(float*)(S.Row + Off) = V; DevRecoilSaved.clear(); Log("dev no recoil: off, recoil restored"); }
            return;
        }
        auto Pawn = LocalPawn();
        if (!Pawn) return;
        if (DevWeaponOff == -2) DevWeaponOff = int32(Pawn->GetOffset("CurrentWeapon"));
        auto Weapon = DevWeaponOff >= 0 ? *(UObject**)(__int64(Pawn) + DevWeaponOff) : nullptr;
        if (!Weapon) return;
        if (DevWeaponDataOff == -2) DevWeaponDataOff = int32(Weapon->GetOffset("WeaponData"));
        auto Def = DevWeaponDataOff >= 0 ? *(UObject**)(__int64(Weapon) + DevWeaponDataOff) : nullptr;
        if (!Def) return;
        if (DevStatHandleOff == -2) DevStatHandleOff = int32(Def->GetOffset("WeaponStatHandle"));
        if (DevStatHandleOff < 0) return;
        struct Handle { UObject* Table; FName Row; };
        auto& H = *(Handle*)(__int64(Def) + DevStatHandleOff);
        if (!H.Table) return;
        if (DevRecoilFields.empty()) {
            static bool Tried = false; if (Tried) return; Tried = true;
            auto Stats = FindStruct("FortRangedWeaponStats");
            if (!Stats) { Log("dev no recoil: FortRangedWeaponStats not found"); return; }
            for (const char* Name : { "RecoilVert", "RecoilHoriz", "RecoilVertScale", "RecoilHorizScale", "RecoilVertScaleGamepad", "RecoilHorizScaleGamepad", "RecoilDownsightsMultiplier" }) {
                const int32 Off = int32(Stats->GetOffset(Name)); if (Off >= 0) DevRecoilFields.push_back(Off);
            }
            char Line[96]; snprintf(Line, sizeof(Line), "dev no recoil: %d recoil fields found", int(DevRecoilFields.size())); Log(Line);
            if (DevRecoilFields.empty()) return;
        }
        // Only a table of ranged weapon stats: the pickaxe's table holds melee stats, a smaller row, and writing
        // the ranged recoil fields into it wrote past the row and corrupted memory (crash in garbage collection).
        static const UStruct* RangedStats = FindStruct("FortRangedWeaponStats");
        bool Ranged = false;
        for (auto T = *(const UStruct**)(__int64(H.Table) + 0x28); T; T = T->GetSuper()) if (T == RangedStats) { Ranged = true; break; } // UDataTable::RowStruct
        if (!Ranged) return;
        auto& Rows = *(TMap<FName, uint8_t*>*)(__int64(H.Table) + 0x30); // UDataTable::RowMap
        auto Found = Rows.Search([&](FName& Key, uint8_t* Value) { return Key == H.Row && Value; });
        uint8_t* Row = Found ? *Found : nullptr;
        if (!Row) return;
        for (auto& S : DevRecoilSaved) if (S.Row == Row) return; // already zeroed
        DevRecoilSave Save{ Row, {} };
        for (auto Off : DevRecoilFields) { Save.Values.push_back({ Off, *(float*)(Row + Off) }); *(float*)(Row + Off) = 0.f; }
        DevRecoilSaved.push_back(std::move(Save));
        static int Logged = 0; if (Logged < 3) { ++Logged; Log("dev no recoil: recoil removed from the gun in your hands"); }
    }
    // No bullet drop on your side too (the server does the same), so what you see matches the hit.
    void DevNoDropTick(UWorld* World) {
        if (!DevLocalServer || !DevNoDrop || !World) return;
        auto Me = LocalPawn(); if (!Me) return;
        static const UClass* ProjectileClass = FindClass("FortProjectileBase");
        if (!ProjectileClass) return;
        static ActorList Found;
        SyndicateAllActors(World, ProjectileClass, Found);
        static int32 InstigatorOff = -2, MoveOff = -2, GravityOff = -2;
        for (int i = 0; i < Found.Num(); i++) {
            auto P = (UObject*)Found[i]; if (!P) continue;
            if (InstigatorOff == -2) { InstigatorOff = int32(P->GetOffset("Instigator")); MoveOff = int32(P->GetOffset("ProjectileMovement")); }
            if (InstigatorOff < 0 || MoveOff < 0 || *(UObject**)(__int64(P) + InstigatorOff) != Me) continue;
            auto Move = *(UObject**)(__int64(P) + MoveOff); if (!Move) continue;
            if (GravityOff == -2) GravityOff = int32(Move->GetOffset("ProjectileGravityScale"));
            if (GravityOff >= 0) *(float*)(__int64(Move) + GravityOff) = 0.f;
        }
    }
    // Bot health from the match server (Local\SyndicateDevLive): what the server says is the truth, the game's
    // own copy of a bot's health can lag or never update. Name -> health, shield, knocked.
    struct DevServerHealth { float Hp, Sh; bool Knocked; LONG Team; };
    std::unordered_map<std::string, DevServerHealth> DevHealth;
    void DevReadServerHealth() {
        static ULONGLONG Next = 0; const ULONGLONG Now = GetTickCount64(); if (Now < Next) return; Next = Now + 100;
        static volatile LONG* View = nullptr;
        if (!View) { if (HANDLE Map = OpenFileMappingW(FILE_MAP_READ, FALSE, L"Local\\TiltedDevLive")) View = (volatile LONG*)MapViewOfFile(Map, FILE_MAP_READ, 0, 0, 0); if (!View) return; }
        std::string J;
        for (int Try = 0; Try < 3; ++Try) {
            const LONG Seq = View[0]; if (Seq & 1) continue;
            const LONG Len = View[1]; if (Len <= 0 || Len > 500 * 1024) return;
            J.assign((const char*)(View + 2), size_t(Len));
            if (View[0] == Seq) break; J.clear();
        }
        if (J.empty()) return;
        DevHealth.clear();
        auto Num = [&](size_t From, size_t End, const char* Key) -> float { const size_t K = J.find(Key, From); return K != std::string::npos && K < End ? float(atof(J.c_str() + K + strlen(Key))) : 0.f; };
        size_t At = 0;
        while ((At = J.find("{\"n\":\"", At)) != std::string::npos) {
            const size_t NameStart = At + 6, NameEnd = J.find('"', NameStart), End = J.find('}', NameStart);
            if (NameEnd == std::string::npos || End == std::string::npos) break;
            DevHealth[J.substr(NameStart, NameEnd - NameStart)] = { Num(NameEnd, End, "\"hp\":"), Num(NameEnd, End, "\"sh\":"), Num(NameEnd, End, "\"k\":") > 0.f, LONG(Num(NameEnd, End, "\"t\":")) };
            At = End;
        }
    }
    int32 DevPcCamera = -2, DevPcPawn = -2;
    // ---- Dev in-game drawing (Dev Kit only) -------------------------------------------------------
    // The markers and the radar are drawn by the game itself, inside its own HUD pass, with the game's canvas
    // and its own projection: they are part of the frame (no separate window, no lag behind the camera).
    // How: the HUD's ProcessEvent is hooked; right after the game runs AHUD's ReceiveDrawHUD for the frame,
    // DevDrawHud() draws with UCanvas K2_DrawLine / K2_DrawText / K2_Project. BOTS ONLY, never a real player,
    // and only while a Dev Kit match server runs on this PC (DevPawnsOn).
    volatile LONG* DevDrawFrames = nullptr; // Local\TiltedDevDrawing_<pid>: counts frames drawn in game
    struct DevFn { UFunction* Fn = nullptr; int32 Size = 0; bool Ok = false; std::unordered_map<std::string, int32> Off; };
    bool DevPrep(DevFn& C, UObject* Obj, const char* Name) {
        if (C.Fn) return C.Ok;
        C.Fn = Obj->GetFunction(Name);
        if (!C.Fn) { C.Fn = (UFunction*)1; char Line[96]; snprintf(Line, sizeof(Line), "dev draw: %s not found", Name); Log(Line); return false; }
        auto P = C.Fn->GetParamsNamed(); C.Size = int32(P.Size);
        for (auto& Pm : P.NameOffsetMap) C.Off[std::string(Pm.Name.c_str())] = int32(Pm.Offset);
        C.Ok = C.Size <= 512;
        return C.Ok;
    }
    int32 DevOff(const DevFn& C, const char* Name) { auto It = C.Off.find(Name); return It == C.Off.end() ? -1 : It->second; }
    template <typename T> void DevPut(uint8_t* B, const DevFn& C, const char* Name, const T& V) { const int32 O = DevOff(C, Name); if (O >= 0) memcpy(B + O, &V, sizeof(T)); }
    struct DevV2 { float X, Y; };
    struct DevColor { float R, G, B, A; };
    DevFn DevLineFn, DevTextFn, DevProjectCanvasFn;
    UObject* DevFont = nullptr;
    int32 DevHudCanvas = -2, DevCanvasClipX = -2, DevCanvasClipY = -2;

    void DevLine(UObject* Canvas, float X1, float Y1, float X2, float Y2, float Thick, DevColor C) {
        if (!DevPrep(DevLineFn, Canvas, "K2_DrawLine")) return;
        alignas(16) uint8_t B[512]{};
        DevPut(B, DevLineFn, "ScreenPositionA", DevV2{ X1, Y1 }); DevPut(B, DevLineFn, "ScreenPositionB", DevV2{ X2, Y2 });
        DevPut(B, DevLineFn, "Thickness", Thick); DevPut(B, DevLineFn, "RenderColor", C);
        Canvas->ProcessEvent(DevLineFn.Fn, B);
    }
    void DevText(UObject* Canvas, const wchar_t* Text, float X, float Y, DevColor C, float Scale) {
        if (!DevFont || !DevPrep(DevTextFn, Canvas, "K2_DrawText")) return;
        alignas(16) uint8_t B[512]{};
        struct { const wchar_t* Data; int32 Num, Max; } Str{ Text, int32(wcslen(Text) + 1), int32(wcslen(Text) + 1) }; // FString over our own buffer: the game only reads it
        DevPut(B, DevTextFn, "RenderFont", DevFont); DevPut(B, DevTextFn, "RenderText", Str);
        DevPut(B, DevTextFn, "ScreenPosition", DevV2{ X, Y }); DevPut(B, DevTextFn, "Scale", DevV2{ Scale, Scale });
        DevPut(B, DevTextFn, "RenderColor", C); DevPut(B, DevTextFn, "ShadowColor", DevColor{ 0, 0, 0, 0 });
        DevPut(B, DevTextFn, "bCentreX", true); DevPut(B, DevTextFn, "bOutlined", true); DevPut(B, DevTextFn, "OutlineColor", DevColor{ 0, 0, 0, .85f });
        Canvas->ProcessEvent(DevTextFn.Fn, B);
    }
    // Screen position of a world point (the game's own projection for this frame); false when behind you.
    bool DevToScreen(UObject* Canvas, float X, float Y, float Z, float& SX, float& SY) {
        if (!DevPrep(DevProjectCanvasFn, Canvas, "K2_Project")) return false;
        alignas(16) uint8_t B[64]{};
        float W[3] = { X, Y, Z }; const int32 In = DevOff(DevProjectCanvasFn, "WorldLocation"), Out = DevOff(DevProjectCanvasFn, "ReturnValue");
        if (In < 0 || Out < 0) return false;
        memcpy(B + In, W, 12);
        Canvas->ProcessEvent(DevProjectCanvasFn.Fn, B);
        const float* R = (const float*)(B + Out); SX = R[0]; SY = R[1];
        return R[2] > 0.f; // the game sets depth to 0 for points behind the camera
    }
    void DevFindFont() {
        if (DevFont) return;
        static bool Tried = false; if (Tried) return; Tried = true;
        auto FontClass = FindClass("Font");
        if (!FontClass) { Log("dev draw: no Font class"); return; }
        for (const char* Name : { "Roboto", "RobotoDistanceField", "SmallFont" })
            if (auto F = TUObjectArray::FindObject(Name, 0, FontClass)) { DevFont = (UObject*)F; break; }
        if (!DevFont) for (int i = 0; i < TUObjectArray::Num(); i++) { auto O = TUObjectArray::GetObjectByIndex(i); if (O && O->IsA(FontClass) && !O->IsDefaultObject()) { DevFont = (UObject*)O; break; } }
        char Line[128]; snprintf(Line, sizeof(Line), "dev draw: font %s", DevFont ? DevFont->Name.ToString().c_str() : "not found (names are not drawn)"); Log(Line);
    }
    class DevFortPawn : public UObject { public: DEFINE_FUNC(GetHealth, float); DEFINE_FUNC(GetShield, float); DEFINE_FUNC(IsDBNO, bool); };
    DevColor DevTeamColor(LONG Team, LONG MyTeam) {
        static const DevColor Palette[] = { {1.f,.35f,.42f,1}, {.3f,.76f,1.f,1}, {1.f,.69f,.23f,1}, {.73f,.65f,1.f,1}, {1.f,.48f,.85f,1}, {.37f,.9f,.84f,1}, {.95f,.9f,.36f,1}, {1.f,.55f,.35f,1} };
        if (Team == MyTeam) return { .23f, .89f, .55f, 1 };
        return Palette[(Team < 0 ? -Team : Team) % 8];
    }
    void DevDrawHud(UObject* Hud) {
        if (!DevPawnsOn || (!DevDrawMarkers && !DevDrawRadar)) return;
        if (DevHudCanvas == -2) DevHudCanvas = int32(Hud->GetOffset("Canvas"));
        auto Canvas = DevHudCanvas >= 0 ? *(UObject**)(__int64(Hud) + DevHudCanvas) : nullptr;
        if (!Canvas) return;
        if (DevCanvasClipX == -2) { DevCanvasClipX = int32(Canvas->GetOffset("ClipX")); DevCanvasClipY = int32(Canvas->GetOffset("ClipY")); }
        if (DevCanvasClipX < 0 || DevCanvasClipY < 0) return;
        const float ClipX = *(float*)(__int64(Canvas) + DevCanvasClipX), ClipY = *(float*)(__int64(Canvas) + DevCanvasClipY);
        if (ClipX < 200.f || ClipY < 200.f) return;
        DevFindFont();
        DevReadServerHealth();
        auto World = UWorld::GetWorld();
        auto Instance = World ? World->OwningGameInstance : nullptr;
        if (!Instance || !Instance->LocalPlayers.Num()) return;
        auto Player = Instance->LocalPlayers[0];
        auto PC = Player ? (UObject*)Player->PlayerController : nullptr;
        if (!PC) return;
        if (DevPcCamera == -2) DevPcCamera = int32(PC->GetOffset("PlayerCameraManager"));
        auto Camera = DevPcCamera >= 0 ? *(DevAimCamera**)(__int64(PC) + DevPcCamera) : nullptr;
        if (DevPcPawn == -2) { DevPcPawn = int32(PC->GetOffset("AcknowledgedPawn")); if (DevPcPawn < 0) DevPcPawn = int32(PC->GetOffset("Pawn")); }
        UObject* Me = DevPcPawn >= 0 ? *(UObject**)(__int64(PC) + DevPcPawn) : nullptr;
        if (!Camera) return;
        const FVector Eye = Camera->GetCameraLocation();
        const float EyeYaw = float(Camera->GetCameraRotation().Yaw) * .0174533f;
        if (!DevAimClass) { DevAimClass = FindClass("FortPlayerPawnAthena"); if (!DevAimClass) return; }
        static ActorList Found;
        SyndicateAllActors(World, DevAimClass, Found);
        if (DevAimPs == -2 && Found.Num() > 0 && Found[0]) DevAimPs = int32(((UObject*)Found[0])->GetOffset("PlayerState"));
        LONG MyTeam = -1;
        if (Me && DevAimPs >= 0) if (auto MyState = *(UObject**)(__int64(Me) + DevAimPs)) {
            MyTeam = DevTeamOf(MyState);
            // The server's team when the game's own copy cannot be read (Season 4 showed every bot as T-1).
            static std::string MyName; if (MyName.empty()) MyName = DevPlayerName(MyState);
            if (auto It = DevHealth.find(MyName); It != DevHealth.end()) MyTeam = It->second.Team;
        }

        // Radar: top left, turned the way your camera faces, 250 m to the edge.
        const float RSize = ClipY * .23f, RX = ClipY * .025f + RSize / 2, RY = ClipY * .30f + RSize / 2, RR = RSize / 2, Range = 25000.f;
        if (DevDrawRadar) {
            const DevColor Ring{ .55f, .42f, 1.f, .95f }, Faint{ 1, 1, 1, .16f }, Back{ .03f, .04f, .09f, .62f };
            // Filled disc: one thin line per row.
            for (float Yo = -RR + 1.f; Yo < RR; Yo += 2.f) { const float Half = sqrtf(RR * RR - Yo * Yo); DevLine(Canvas, RX - Half, RY + Yo, RX + Half, RY + Yo, 2.4f, Back); }
            for (float Ring2 : { .333f, .666f }) for (int k = 0; k < 40; ++k) { const float A = k * 6.2831853f / 40, B2 = (k + 1) * 6.2831853f / 40; DevLine(Canvas, RX + cosf(A) * RR * Ring2, RY + sinf(A) * RR * Ring2, RX + cosf(B2) * RR * Ring2, RY + sinf(B2) * RR * Ring2, 1.f, Faint); }
            for (int k = 0; k < 64; ++k) { const float A = k * 6.2831853f / 64, B2 = (k + 1) * 6.2831853f / 64; DevLine(Canvas, RX + cosf(A) * RR, RY + sinf(A) * RR, RX + cosf(B2) * RR, RY + sinf(B2) * RR, 2.5f, Ring); }
            DevLine(Canvas, RX - RR, RY, RX + RR, RY, 1.f, Faint); DevLine(Canvas, RX, RY - RR, RX, RY + RR, 1.f, Faint);
            // Your view: a soft wedge ahead.
            DevLine(Canvas, RX, RY, RX - RR * .62f, RY - RR * .78f, 1.f, { 1, 1, 1, .28f }); DevLine(Canvas, RX, RY, RX + RR * .62f, RY - RR * .78f, 1.f, { 1, 1, 1, .28f });
            DevText(Canvas, L"250 m", RX, RY + RR + 4.f, { .75f, .78f, .9f, .9f }, .8f);
        }
        int Drawn = 0;
        for (int i = 0; i < Found.Num(); ++i) {
            auto Other = (DevFortPawn*)(UObject*)Found[i];
            if (!Other || (UObject*)Other == Me) continue;
            auto State = DevAimPs >= 0 ? *(DevAimState**)(__int64(Other) + DevAimPs) : nullptr;
            if (!State || !State->HasbIsABot() || !State->GetbIsABot()) continue; // bots only
            float Hp = Other->GetHealth(), Sh = Other->GetShield(); LONG ServerTeam = -1;
            bool Knocked = Other->IsDBNO();
            // The server's numbers when it has them (the game's own copy of a bot's health may not update).
            auto& Cached = DevNames[(UObject*)Other];
            if (Cached.State != (UObject*)State) { Cached.State = (UObject*)State; Cached.Name = DevPlayerName((UObject*)State); }
            if (auto It = DevHealth.find(Cached.Name); It != DevHealth.end()) {
                static int Compared = 0;
                if (Compared < 6 && (fabsf(It->second.Hp - Hp) > 1.f || fabsf(It->second.Sh - Sh) > 1.f)) { ++Compared; char Line[160]; snprintf(Line, sizeof(Line), "dev health: %s game %.0f/%.0f, server %.0f/%.0f (server used)", Cached.Name.c_str(), double(Hp), double(Sh), double(It->second.Hp), double(It->second.Sh)); Log(Line); }
                // Squad HUD check: what this game actually received for a bot teammate (its health set, and the
                // health number copied onto its player state). The squad list top left draws from these.
                static int Probed = 0;
                if (Probed < 4 && MyTeam >= 0 && It->second.Team == MyTeam) {
                    ++Probed;
                    static int32 HsOff = -2; if (HsOff == -2) HsOff = int32(((UObject*)Other)->GetOffset("HealthSet"));
                    static int32 PsHp = -2; if (PsHp == -2) PsHp = int32(((UObject*)State)->GetOffset("CurrentHealth"));
                    void* Set = HsOff >= 0 ? *(void**)(__int64(Other) + HsOff) : nullptr;
                    const float StateHp = PsHp >= 0 ? *(float*)(__int64(State) + PsHp) : -1.f;
                    char Line[200]; snprintf(Line, sizeof(Line), "squad check: teammate %s: health set %s, game health %.0f, player state health %.0f, server %.0f",
                        Cached.Name.c_str(), Set ? "received" : "missing", double(Hp), double(StateHp), double(It->second.Hp)); Log(Line);
                }
                Hp = It->second.Hp; Sh = It->second.Sh; Knocked = It->second.Knocked; ServerTeam = It->second.Team;
            }
            if (Hp <= 0.f && !Knocked) continue;
            const LONG Team = ServerTeam >= 0 ? ServerTeam : DevTeamOf((UObject*)State);
            const DevColor Col = DevTeamColor(Team, MyTeam);
            auto L = ((AActor*)(UObject*)Other)->K2_GetActorLocation();
            const float X = float(L.X), Y = float(L.Y), Z = float(L.Z);
            const float Dx = X - float(Eye.X), Dy = Y - float(Eye.Y), Dz = Z - float(Eye.Z);
            const float Metres = sqrtf(Dx * Dx + Dy * Dy + Dz * Dz) / 100.f;
            if (DevDrawRadar) {
                const float Fwd = Dx * cosf(EyeYaw) + Dy * sinf(EyeYaw), Right = -Dx * sinf(EyeYaw) + Dy * cosf(EyeYaw);
                float PX = Right / Range * RR, PY = -Fwd / Range * RR; const float Len = sqrtf(PX * PX + PY * PY);
                const bool Edge = Len > RR - 6.f;
                if (Edge) { PX *= (RR - 6.f) / Len; PY *= (RR - 6.f) / Len; }
                const float DX = RX + PX, DY = RY + PY, Rd = Edge ? 2.f : 3.5f;
                const DevColor Dot = Knocked || Edge ? DevColor{ Col.R, Col.G, Col.B, .55f } : Col;
                DevLine(Canvas, DX - Rd - 1.f, DY, DX + Rd + 1.f, DY, Rd * 2.f + 2.f, { 0, 0, 0, .55f }); // outline
                DevLine(Canvas, DX - Rd, DY, DX + Rd, DY, Rd * 2.f, Dot);
                // Higher (tick above) or lower (tick below) than you by more than 4 m.
                if (!Edge && fabsf(Dz) > 400.f) { const float T = Dz > 0 ? DY - Rd - 3.f : DY + Rd + 3.f; DevLine(Canvas, DX - 3.f, T, DX + 3.f, T, 1.5f, Dot); }
            }
            if (!DevDrawMarkers || Metres > DevMaxMetres) continue; // bots within 100 m only
            float HX, HY, FX, FY;
            if (!DevToScreen(Canvas, X, Y, Z + 88.f, HX, HY) || !DevToScreen(Canvas, X, Y, Z - 90.f, FX, FY)) continue;
            const float Tall = (FY - HY) > 8.f ? FY - HY : 8.f, Wide = Tall * .5f, CX = (HX + FX) / 2;
            if (CX < -100 || CX > ClipX + 100 || HY > ClipY + 100 || FY < -100) continue;
            const float L1 = CX - Wide / 2, R1 = CX + Wide / 2, Corner = Wide * .3f;
            const DevColor Dark{ 0, 0, 0, .65f };
            // Corner box: four corners, dark outline under a team-colour line.
            for (int Pass = 0; Pass < 2; ++Pass) {
                const float T = Pass == 0 ? 3.5f : 1.6f; const DevColor C = Pass == 0 ? Dark : Col;
                DevLine(Canvas, L1, HY, L1 + Corner, HY, T, C); DevLine(Canvas, L1, HY, L1, HY + Corner, T, C);
                DevLine(Canvas, R1, HY, R1 - Corner, HY, T, C); DevLine(Canvas, R1, HY, R1, HY + Corner, T, C);
                DevLine(Canvas, L1, FY, L1 + Corner, FY, T, C); DevLine(Canvas, L1, FY, L1, FY - Corner, T, C);
                DevLine(Canvas, R1, FY, R1 - Corner, FY, T, C); DevLine(Canvas, R1, FY, R1, FY - Corner, T, C);
            }
            // Health (green) and shield (blue) bars at the left.
            const float HpK = Hp / 100.f > 1.f ? 1.f : Hp / 100.f, ShK = Sh / 100.f > 1.f ? 1.f : Sh / 100.f;
            DevLine(Canvas, L1 - 6, FY + 1, L1 - 6, HY - 1, 5.f, Dark);
            DevLine(Canvas, L1 - 6, FY, L1 - 6, FY - Tall * HpK, 3.f, Knocked ? DevColor{ 1.f, .35f, .42f, 1 } : DevColor{ .23f, .89f, .55f, 1 });
            if (ShK > 0.f) { DevLine(Canvas, L1 - 11, FY + 1, L1 - 11, HY - 1, 5.f, Dark); DevLine(Canvas, L1 - 11, FY, L1 - 11, FY - Tall * ShK, 3.f, { .3f, .76f, 1.f, 1 }); }
            const float Scale = Metres < 50.f ? 1.15f : Metres < 120.f ? 1.f : .85f;
            if (Metres < 200.f) {
                wchar_t Label[128];
                swprintf_s(Label, L"%S%s", Cached.Name.empty() ? "bot" : Cached.Name.c_str(), Knocked ? L"  ·  KNOCKED" : L"");
                DevText(Canvas, Label, CX, HY - 20.f * Scale - 6.f, Col, Scale);
            }
            wchar_t Info[64];
            swprintf_s(Info, L"%.0f HP  %.0f SH  ·  %.0f m", double(Hp), double(Sh), double(Metres));
            DevText(Canvas, Info, CX, FY + 3.f, { .92f, .94f, 1.f, .9f }, Scale * .85f);
            ++Drawn;
        }
        if (DevDrawFrames) InterlockedIncrement(DevDrawFrames);
        static int Logged = 0;
        if (Logged < 2) { ++Logged; char Line[128]; snprintf(Line, sizeof(Line), "dev draw: drawing in game (%d bots on screen, canvas %.0fx%.0f)", Drawn, double(ClipX), double(ClipY)); Log(Line); }
    }
    using DevProcessEventFn = void (*)(UObject*, UFunction*, void*);
    DevProcessEventFn DevPEOriginal = nullptr;
    UFunction* DevDrawHudFn = nullptr;
    void DevPEDetour(UObject* Object, UFunction* Function, void* Params) {
        DevPEOriginal(Object, Function, Params);
        if (!DevPawnsOn) return;
        if (Function && Function == DevDrawHudFn) { __try { DevDrawHud(Object); } __except (EXCEPTION_EXECUTE_HANDLER) {} }
    }
    // Game thread: hook ProcessEvent for the HUD object only, by giving that one HUD a copy of its vtable
    // with the ProcessEvent slot pointing at DevPEDetour. Nothing in the game's code is patched.
    // (It used to be a MinHook inline hook on the engine's shared ProcessEvent: turning the Dev Console
    // boxes on crashed 6.20 and 7.40 at once, then on every launch at the main menu.)
    // A new HUD (main menu -> match) gets its own copy; old copies are kept, since a HUD being destroyed
    // still calls through its vtable.
    void DevDrawInstall(UObject* PC) {
        static UObject* HookedHud = nullptr; static void** HookedVft = nullptr; static bool Failed = false;
        if (Failed) return;
        const int32 HudOff = int32(PC->GetOffset("MyHUD"));
        auto Hud = HudOff >= 0 ? *(UObject**)(__int64(PC) + HudOff) : nullptr;
        if (!Hud) return; // not spawned yet: try again next tick
        if (Hud == HookedHud && Hud->Vft == HookedVft) return;
        if (!DevDrawHudFn) DevDrawHudFn = Hud->GetFunction("ReceiveDrawHUD");
        if (!DevDrawHudFn) { Failed = true; Log("dev draw: ReceiveDrawHUD not found (markers are not drawn)"); return; }
        const int32 Slot = int32(Offsets::ProcessEventVft);
        void** Source = Hud->Vft;
        if (Slot <= 0 || !Source) { Failed = true; Log("dev draw: ProcessEvent slot unknown (markers are not drawn)"); return; }
        // Copy as many entries as are readable (vtables sit in read-only data; stop at the end of the region).
        int32 Count = 0;
        MEMORY_BASIC_INFORMATION Info{};
        if (VirtualQuery(Source, &Info, sizeof(Info))) {
            const auto End = __int64(Info.BaseAddress) + __int64(Info.RegionSize);
            while (Count < 1024 && __int64(Source + Count + 1) <= End) ++Count;
        }
        if (Count <= Slot) { Failed = true; Log("dev draw: HUD vtable not readable (markers are not drawn)"); return; }
        // One entry more in front: MSVC keeps the type information pointer just before the vtable (Vft[-1]);
        // without it a type check or cast on the HUD read garbage and crashed the game.
        auto Block = (void**)VirtualAlloc(nullptr, sizeof(void*) * (Count + 1), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!Block) { Failed = true; Log("dev draw: no memory for the HUD hook"); return; }
        Block[0] = Source[-1];
        auto Copy = Block + 1;
        memcpy(Copy, Source, sizeof(void*) * Count);
        if (Copy[Slot] != (void*)DevPEDetour) DevPEOriginal = (DevProcessEventFn)Copy[Slot];
        Copy[Slot] = (void*)DevPEDetour;
        DWORD Old = 0; VirtualProtect(Block, sizeof(void*) * (Count + 1), PAGE_READONLY, &Old);
        Hud->Vft = Copy; HookedHud = Hud; HookedVft = Copy;
        if (!DevDrawFrames) {
            wchar_t Name[64]; swprintf_s(Name, L"Local\\TiltedDevDrawing_%lu", GetCurrentProcessId());
            if (HANDLE Map = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, 64, Name))
                DevDrawFrames = (volatile LONG*)MapViewOfFile(Map, FILE_MAP_ALL_ACCESS, 0, 0, 64); // kept for the process lifetime
        }
        char Line[160]; snprintf(Line, sizeof(Line), "dev draw: HUD hook on (%s, vtable copy of %d entries)", Hud->Class ? Hud->Class->Name.ToString().c_str() : "?", int(Count)); Log(Line);
    }
    void DevReadCamera(DevAimCamera* Camera) {
        const FVector L = Camera->GetCameraLocation();
        const FRotator R = Camera->GetCameraRotation();
        DevCameraView->X = float(L.X); DevCameraView->Y = float(L.Y); DevCameraView->Z = float(L.Z);
        DevCameraView->Pitch = float(R.Pitch); DevCameraView->Yaw = float(R.Yaw); DevCameraView->Roll = float(R.Roll);
        DevCameraView->Fov = Camera->GetFOVAngle();
        InterlockedIncrement(&DevCameraView->Seq);
        static int Logged = 0;
        if (Logged < 2) { ++Logged; char Line[160]; snprintf(Line, sizeof(Line), "dev camera: at %.0f, %.0f, %.0f yaw %.0f pitch %.0f fov %.0f", double(DevCameraView->X), double(DevCameraView->Y), double(DevCameraView->Z), double(DevCameraView->Yaw), double(DevCameraView->Pitch), double(DevCameraView->Fov)); Log(Line); }
    }
    // CameraCache.POV (Location, Rotation, FOV), straight from the camera manager's memory: no game function calls.
    void DevReadCameraMemory(UObject* Camera) {
        static int32 Loc = -2, Rot = -1, Fov = -1;
        if (Loc == -2) {
            Loc = -1;
            int32 Cache = int32(Camera->GetOffset("CameraCachePrivate")); if (Cache < 0) Cache = int32(Camera->GetOffset("CameraCache"));
            auto Entry = FindStruct("CameraCacheEntry"), View = FindStruct("MinimalViewInfo");
            const int32 Pov = Entry ? int32(Entry->GetOffset("POV")) : -1;
            const int32 L = View ? int32(View->GetOffset("Location")) : -1, R = View ? int32(View->GetOffset("Rotation")) : -1, F = View ? int32(View->GetOffset("FOV")) : -1;
            if (Cache >= 0 && Pov >= 0 && L >= 0 && R >= 0 && F >= 0) { Loc = Cache + Pov + L; Rot = Cache + Pov + R; Fov = Cache + Pov + F; }
            char Line[160]; snprintf(Line, sizeof(Line), "dev camera: read from memory (Season 8+), location@%d rotation@%d fov@%d", Loc, Rot, Fov); Log(Line);
        }
        if (Loc < 0) return;
        // Season 8 is single precision: three floats each (pitch, yaw, roll for the rotation).
        const float* L = (const float*)(__int64(Camera) + Loc);
        const float* R = (const float*)(__int64(Camera) + Rot);
        DevCameraView->X = L[0]; DevCameraView->Y = L[1]; DevCameraView->Z = L[2];
        DevCameraView->Pitch = R[0]; DevCameraView->Yaw = R[1]; DevCameraView->Roll = R[2];
        DevCameraView->Fov = *(float*)(__int64(Camera) + Fov);
        InterlockedIncrement(&DevCameraView->Seq);
        static int Logged = 0;
        if (Logged < 2) { ++Logged; char Line[160]; snprintf(Line, sizeof(Line), "dev camera: at %.0f, %.0f, %.0f yaw %.0f pitch %.0f fov %.0f", double(DevCameraView->X), double(DevCameraView->Y), double(DevCameraView->Z), double(DevCameraView->Yaw), double(DevCameraView->Pitch), double(DevCameraView->Fov)); Log(Line); }
    }
    void DevCameraExport() {
        if (!DevCameraOn) return;
        if (!DevCameraView) {
            wchar_t Name[64]; swprintf_s(Name, L"Local\\TiltedDevCamera_%lu", GetCurrentProcessId());
            if (HANDLE Map = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(DevCamera), Name))
                DevCameraView = (DevCamera*)MapViewOfFile(Map, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(DevCamera)); // kept for the process lifetime
            if (!DevCameraView) return;
        }
        auto World = UWorld::GetWorld();
        auto Instance = World ? World->OwningGameInstance : nullptr;
        if (!Instance) return;
        for (auto Player : Instance->LocalPlayers) {
            auto PC = Player ? (UObject*)Player->PlayerController : nullptr;
            if (!PC) continue;
            if (DevPcCamera == -2) DevPcCamera = int32(PC->GetOffset("PlayerCameraManager"));
            auto Camera = DevPcCamera >= 0 ? *(UObject**)(__int64(PC) + DevPcCamera) : nullptr;
            if (!Camera) return;
            // The camera manager's own functions (reading its CameraCache gave zeros in some seasons). Season 8 and
            // later: read from memory only. Calling these functions there crashed the game within a second of Bot
            // markers going on (and every time you aimed with Dev aim assist, which calls the same ones).
            if (VersionInfo.FortniteVersion >= 8.f) DevReadCameraMemory(Camera);
            else DevReadCamera((DevAimCamera*)Camera);
            if (DevPcPawn == -2) { DevPcPawn = int32(PC->GetOffset("AcknowledgedPawn")); if (DevPcPawn < 0) DevPcPawn = int32(PC->GetOffset("Pawn")); }
            UObject* LocalPawn = DevPcPawn >= 0 ? *(UObject**)(__int64(PC) + DevPcPawn) : nullptr;
            // Season 8 and later: no HUD hook (the Dev Console's own overlay draws the markers instead). Every Season 8
            // squads crash came 20-35 s into the match, when the hook goes on, with the Dev markers switched on.
            if (DevPawnsOn && VersionInfo.FortniteVersion < 8.f) DevDrawInstall(PC);
            else if (DevPawnsOn) { static bool Told = false; if (!Told) { Told = true; Log("dev draw: in-game drawing off in Season 8 and later (Dev Console overlay draws the markers)"); } }
            __try { DevPawnsExport(World, PC, LocalPawn); } __except (EXCEPTION_EXECUTE_HANDLER) { if (DevPawnsView && (DevPawnsView->Seq & 1)) { DevPawnsView->Count = 0; InterlockedIncrement(&DevPawnsView->Seq); } }
            return; // the first local player is the one on screen
        }
    }

    // Offsets, found once by reflection on the game thread.
    int32 PcCameraManager = -2, CamDefaultFov = -1, CamLockedFov = -1, CamCacheFov = -1;
    bool Broken = false;
    bool FindOffsets(UObject* PC, UObject* Camera) {
        if (PcCameraManager == -2) PcCameraManager = int32(PC->GetOffset("PlayerCameraManager"));
        if (CamLockedFov >= 0 || Broken) return !Broken;
        const int32 DefaultFov = int32(Camera->GetOffset("DefaultFOV")), Ortho = int32(Camera->GetOffset("DefaultOrthoWidth"));
        const int32 Cache = int32(Camera->GetOffset("CameraCache"));
        char Line[220];
        if (DefaultFov < 0 || Ortho != DefaultFov + 8) {
            snprintf(Line, sizeof(Line), "camera layout not recognised (DefaultFOV=%d DefaultOrthoWidth=%d): custom FOV is off for this season", DefaultFov, Ortho); Log(Line);
            Broken = true; return false;
        }
        CamDefaultFov = DefaultFov; CamLockedFov = DefaultFov + 4;
        // CameraCache.POV.FOV: the camera mode's own FOV (hip fire / aiming), used to spot aiming down sights.
        auto Entry = FindStruct("CameraCacheEntry"), View = FindStruct("MinimalViewInfo");
        const int32 Pov = Entry ? int32(Entry->GetOffset("POV")) : -1, Fov = View ? int32(View->GetOffset("FOV")) : -1;
        if (Cache >= 0 && Pov >= 0 && Fov >= 0) CamCacheFov = Cache + Pov + Fov;
        snprintf(Line, sizeof(Line), "offsets: PlayerCameraManager=%d DefaultFOV=%d LockedFOV=%d CameraCache.POV.FOV=%d (Fortnite %.2f)",
            PcCameraManager, CamDefaultFov, CamLockedFov, CamCacheFov, double(VersionInfo.FortniteVersion)); Log(Line);
        return true;
    }

    float HipFov = 0.f;      // the camera mode's normal FOV, learned while not aiming
    float PrevModeFov = 0.f; // last tick's camera mode FOV
    int AimTicks = 0;        // ticks in a row counted as aiming
    float LastSet = -1.f;    // what this module last wrote into LockedFOV
    float StretchFov(float Base); // stretched picture FOV (True stretched section below)
    void Apply() {
        const float Custom = float(WantedTimes100) / 100.f;
        const float Stretched = StretchFov(Custom > 0.f ? Custom : 80.f);
        const float Wanted = Stretched > 0.f ? Stretched : Custom;
        auto World = UWorld::GetWorld();
        auto Instance = World ? World->OwningGameInstance : nullptr;
        if (!Instance) return;
        for (auto Player : Instance->LocalPlayers) {
            auto PC = Player ? (UObject*)Player->PlayerController : nullptr;
            if (!PC) continue;
            if (PcCameraManager == -2) PcCameraManager = int32(PC->GetOffset("PlayerCameraManager"));
            if (PcCameraManager < 0) return;
            auto Camera = *(UObject**)(__int64(PC) + PcCameraManager);
            if (!Camera || !FindOffsets(PC, Camera)) return;
            float& Locked = *(float*)(__int64(Camera) + CamLockedFov);
            if (Wanted <= 0.f) {
                // Turned off: give the camera back, once.
                if (LastSet > 0.f && Locked == LastSet) Locked = 0.f;
                LastSet = -1.f; return;
            }
            bool Aiming = false;
            auto Pawn = (TargetingPawn*)LocalPawn();
            if (Pawn && Pawn->HasbIsTargeting()) Aiming = Pawn->GetbIsTargeting();
            else if (CamCacheFov >= 0) {
                const float ModeFov = *(float*)(__int64(Camera) + CamCacheFov);
                if (ModeFov > 20.f && ModeFov < 170.f) {
                    // Aiming zooms in fast (a big drop within a few frames); other camera changes are slower.
                    // The normal FOV follows slow changes and any rise, and stays put during a fast drop.
                    const bool Slow = PrevModeFov > 0.f && fabsf(ModeFov - PrevModeFov) < .5f;
                    if (HipFov <= 0.f || ModeFov > HipFov || (Slow && AimTicks == 0)) HipFov = ModeFov;
                    Aiming = ModeFov < HipFov * .92f;
                    AimTicks = Aiming ? AimTicks + 1 : 0;
                    // A lower FOV that lasts 10 s is a new normal (landing after the skydive), not aiming.
                    if (AimTicks > 600) { HipFov = ModeFov; Aiming = false; AimTicks = 0; }
                    PrevModeFov = ModeFov;
                }
            }
            const float Target = Aiming ? 0.f : Wanted;
            if (Locked != Target) Locked = Target;
            if (LastSet != Target) {
                char Line[120]; snprintf(Line, sizeof(Line), Target > 0 ? "FOV set to %.0f" : "aiming: game zoom (FOV %.0f after)", double(Wanted)); Log(Line);
            }
            LastSet = Target;
            return; // the first local player is the one on screen
        }
    }

    // ---- True stretched (Season 8-X) ------------------------------------------------------------------
    // With the launcher's stretched resolution on (stretched-on.txt), Season 7 and earlier show the stretched
    // view players know: the field of view a 16:9 screen gets, drawn into the narrower picture and stretched.
    // From Season 8 the game locks the other screen axis instead, so a stretched picture showed the plain
    // widescreen view. While stretched is on, the local player's aspect-ratio axis rule is switched to the
    // other axis (logged, so the value each season uses is on record); it is put back when stretched is off.
    volatile LONG StretchOn = 0;
    // Stretched picture: the game's render size (GameUserSettings ResolutionSizeX/Y) and the screen's size, x1000.
    volatile LONG StretchRenderAspect1000 = 0, StretchScreenAspect1000 = 0;
    void ReadStretch() {
        // Stretched = the launcher's switch, or simply a game resolution narrower than the screen (set in game,
        // by hand in GameUserSettings.ini or with another tool): the FOV then follows automatically either way.
        const bool Flag = FlagFile(L"stretched-on.txt");
        {
            wchar_t Base[MAX_PATH]{}; LONG Render = 0;
            if (GetEnvironmentVariableW(L"LOCALAPPDATA", Base, MAX_PATH)) {
                std::wstring File = std::wstring(Base) + L"\\FortniteGame\\Saved\\Config\\WindowsClient\\GameUserSettings.ini";
                FILE* F = nullptr; int W = 0, H = 0;
                if (_wfopen_s(&F, File.c_str(), L"rb") == 0 && F) {
                    char Line[256];
                    while (fgets(Line, sizeof(Line), F)) { if (!strncmp(Line, "ResolutionSizeX=", 16)) W = atoi(Line + 16); else if (!strncmp(Line, "ResolutionSizeY=", 16)) H = atoi(Line + 16); }
                    fclose(F);
                }
                if (W >= 640 && H >= 480) Render = LONG(1000.0 * W / H);
            }
            // What the game really draws: its window's client area. In windowed fullscreen the game ignores
            // ResolutionSizeX/Y and draws at the desktop size, so nothing is stretched and the FOV must not change
            // (it used to be raised anyway, giving a fish-eye 16:9 picture). In exclusive fullscreen at 1440x1080,
            // or with a 4:3 desktop resolution, the window is 1440x1080 and the screen stretches it.
            if (HWND Game = GameWindow) { RECT R{}; if (GetClientRect(Game, &R) && R.right - R.left >= 640 && R.bottom - R.top >= 480) Render = LONG(1000.0 * (R.right - R.left) / (R.bottom - R.top)); }
            // The monitor's real shape: its largest (native) mode, not the current desktop mode. With a custom
            // stretched desktop resolution (NVIDIA/AMD custom resolution, e.g. 1440x1080 on a 16:9 panel) the
            // desktop itself is 4:3 and the graphics card stretches everything; the panel is still 16:9.
            int SW = 0, SH = 0;
            { DEVMODEW Mode{}; Mode.dmSize = sizeof(Mode);
              for (DWORD I = 0; EnumDisplaySettingsW(nullptr, I, &Mode); ++I)
                  if (double(Mode.dmPelsWidth) * Mode.dmPelsHeight > double(SW) * SH) { SW = int(Mode.dmPelsWidth); SH = int(Mode.dmPelsHeight); } }
            if (SW <= 0 || SH <= 0) { SW = GetSystemMetrics(SM_CXSCREEN); SH = GetSystemMetrics(SM_CYSCREEN); }
            const LONG Screen = SW > 0 && SH > 0 ? LONG(1000.0 * SW / SH) : 1778;
            const bool RenderChanged = InterlockedExchange(&StretchRenderAspect1000, Render) != Render;
            const bool ScreenChanged = InterlockedExchange(&StretchScreenAspect1000, Screen) != Screen;
            if (RenderChanged || ScreenChanged) {
                char Line[160]; snprintf(Line, sizeof(Line), "stretched: picture %.3f wide, screen %.3f wide", Render / 1000.0, Screen / 1000.0); Log(Line);
            }
            // Stretched only when the picture really is narrower than the screen (the launcher switch alone is not enough).
            const bool On = Render > 0 && Render < Screen - 10; (void)Flag;
            if (InterlockedExchange(&StretchOn, On ? 1 : 0) != (On ? 1 : 0)) Log(On ? (Flag ? "stretched: on (launcher setting)" : "stretched: on (game resolution narrower than the screen)") : "stretched: off");
        }
    }
    // From Season 7/8 the game keeps the vertical field of view (MaintainYFOV), so a narrower stretched picture
    // only showed a cropped, zoomed-in middle of the widescreen view. Instead of changing the game's axis rule
    // (which left the camera's own aspect ratio fighting it), the FOV is raised so the narrow picture holds the
    // same horizontal view a widescreen one does; the screen then stretches it, which is the OG stretched look:
    //   FOV = 2 * atan( tan(base / 2) * camera aspect / picture aspect )
    // e.g. base 80 at 1440x1080 (1.333) with a 16:9 camera: 96.4. Seasons that keep the horizontal view
    // (MaintainXFOV, Season 7 and earlier on most builds) already stretch correctly and get no change.
    int32 StretchAxisOff = -2; int StretchSaved = -1, StretchWant = -1;
    volatile LONG StretchKeepsY = 0; // 1 = the game keeps the vertical FOV: compensate in Apply()
    void StretchTick() {
        auto World = UWorld::GetWorld();
        auto Instance = World ? World->OwningGameInstance : nullptr;
        if (!Instance || !Instance->LocalPlayers.Num()) return;
        auto LP = (UObject*)Instance->LocalPlayers[0];
        if (!LP) return;
        if (StretchAxisOff == -2) StretchAxisOff = int32(LP->GetOffset("AspectRatioAxisConstraint"));
        if (StretchAxisOff < 0) return;
        auto& Axis = *(uint8_t*)(__int64(LP) + StretchAxisOff);
        static int X = -2, Y = -2;
        if (X == -2) { auto E = SDK::FindEnum("EAspectRatioAxisConstraint"); X = E ? int(E->GetValue("AspectRatio_MaintainXFOV")) : -1; Y = E ? int(E->GetValue("AspectRatio_MaintainYFOV")) : -1; }
        // An axis rule changed by an older build of this module is put back.
        if (StretchSaved >= 0) { Axis = uint8_t(StretchSaved); StretchSaved = -1; }
        const LONG KeepsY = (Y >= 0 && Axis == uint8_t(Y)) ? 1 : 0;
        if (InterlockedExchange(&StretchKeepsY, KeepsY) != KeepsY || StretchWant != int(Axis)) {
            StretchWant = int(Axis);
            char Line[160]; snprintf(Line, sizeof(Line), "stretched: game aspect rule %d (MaintainXFOV=%d, MaintainYFOV=%d, Fortnite %.2f) -> %s", int(Axis), X, Y, double(VersionInfo.FortniteVersion), KeepsY ? "FOV compensated" : "no FOV change needed"); Log(Line);
        }
    }
    // The FOV to use while stretched (0 = no change), from the player's base FOV (their custom FOV, else 80).
    float StretchFov(float Base) {
        if (!StretchOn || !StretchKeepsY) return 0.f;
        const double Picture = StretchRenderAspect1000 / 1000.0, Camera = StretchScreenAspect1000 > 0 ? StretchScreenAspect1000 / 1000.0 : 16.0 / 9.0;
        if (Picture < 0.5 || Picture >= Camera - .01) return 0.f; // not narrower than the screen: nothing to stretch
        const double Rad = 3.14159265358979 / 180.0, B = (Base > 20.f && Base < 170.f ? Base : 80.f) * Rad;
        const double Fov = 2.0 * atan(tan(B / 2.0) * Camera / Picture) / Rad;
        return float(Fov > 150.0 ? 150.0 : Fov);
    }

    // Dev Console features call into the game (camera, players, HUD). Turned on at the main menu or while a
    // map was loading they crashed 6.20 / 7.40 ("Unexpected concurency while adding new object"): the game
    // pumps window messages in the middle of loading, and this hook ran engine calls right then. They now run
    // only in a match world (never the main menu), and only once that world has been up for 8 seconds.
    bool MatchSettled();
    // A match world (not the main menu) loaded at least 15 s ago. No body needed (spawn island, bus).
    bool SquadWorldReady() {
        static UWorld* Last = nullptr; static ULONGLONG ReadyAt = 0; static bool Menu = true;
        auto World = UWorld::GetWorld();
        if (!World) { Last = nullptr; return false; }
        if (World != Last) {
            Last = World; ReadyAt = GetTickCount64() + 15000;
            const std::string Name = World->Name.ToString().c_str();
            Menu = Name.find("Frontend") != std::string::npos || Name.find("FrontEnd") != std::string::npos;
        }
        return !Menu && GetTickCount64() >= ReadyAt;
    }
    bool DevWorldSettled() {
        if (!DevCameraOn && !DevAimLevel && !DevFlyOn && !DevNoRecoil && !DevNoDrop && DevRecoilSaved.empty()) return false;
        return MatchSettled();
    }
    // A match world (not the main menu) that has been up 20 s, with your body for 3 s: engine calls made earlier
    // (while the game is still loading and creating players) crashed some seasons.
    bool MatchSettled() {
        static UWorld* Last = nullptr; static ULONGLONG ReadyAt = 0; static bool Menu = true;
        auto World = UWorld::GetWorld();
        if (!World) { Last = nullptr; return false; }
        if (World != Last) {
            Last = World; ReadyAt = GetTickCount64() + 20000;
            const std::string Name = World->Name.ToString().c_str();
            Menu = Name.find("Frontend") != std::string::npos || Name.find("FrontEnd") != std::string::npos;
            char Line[128]; snprintf(Line, sizeof(Line), "world %s (%s)", Name.c_str(), Menu ? "main menu: match features wait for a match" : "match: match features start 20 s after you have a body"); Log(Line);
        }
        if (Menu || GetTickCount64() < ReadyAt) return false;
        // Also wait until you have a body: before that (bus, loading) the game is still creating the players'
        // characters and outfits, and engine calls made then crashed it ("Unexpected concurency while adding
        // new object", 4.5, exactly when the features started 8 s after the island loaded).
        static ULONGLONG BodySince = 0;
        if (!LocalPawn()) { BodySince = 0; return false; }
        if (!BodySince) BodySince = GetTickCount64();
        return GetTickCount64() - BodySince >= 3000;
    }
    // ---- Squad list health of bot teammates (every player, not only the Dev Kit) -------------------------------
    // Fortnite never sends a bot's health to players: every game saw 1 for every bot (0 on its player info), so the
    // bot teammates' bars in the squad list top left stayed empty. The match server on this PC shares its bot
    // teammates' health (Local\SyndicateSquadHealth, teammates only); it is put on those bots in this game: their
    // health set (what the game shows for a character) and the copy on their player info.
    struct SquadHealthItem { char Name[64]; float Hp, Sh; LONG Alive; };
    struct SquadHealthShare { volatile LONG Seq; LONG Count; SquadHealthItem Items[16]; };
    volatile LONG SquadShared = 0; // set by the background thread when the server shares something
    SquadHealthShare* SquadView() {
        static SquadHealthShare* View = nullptr; static ULONGLONG Retry = 0;
        if (!View && GetTickCount64() >= Retry) {
            Retry = GetTickCount64() + 2000;
            if (HANDLE Map = OpenFileMappingW(FILE_MAP_READ, FALSE, L"Local\\TiltedSquadHealth")) {
                // The handle stays open: it keeps the name alive, so the next match server (a new process each match)
                // opens this same shared memory instead of creating a new one this game never sees. Closing it here
                // made every match after the first one share nothing ("server shares 0").
                View = (SquadHealthShare*)MapViewOfFile(Map, FILE_MAP_READ, 0, 0, sizeof(SquadHealthShare));
                if (!View) CloseHandle(Map);
            }
        }
        return View;
    }
    void SquadSetAttribute(UObject* Set, const char* Name, float Value) {
        const int32 Off = int32(Set->GetOffset(Name)); if (Off < 0) return;
        float* Data = (float*)(__int64(Set) + Off);
        Data[2] = Value; Data[3] = Value; // FortGameplayAttributeData: BaseValue at 8, CurrentValue at 12
    }
    // One-time look at the squad list widgets: their class, and every field with its value (numbers, and which
    // object a reference points to), to find what the bars are drawn from. Written to syndicate-client.log.
    void SquadHudDumpObject(const UObject* Obj) {
        char Line[300];
        snprintf(Line, sizeof(Line), "squad hud: object %s (%s)", Obj->Name.ToString().c_str(), Obj->Class->Name.ToString().c_str()); Log(Line);
        int Lines = 0;
        for (auto T = (const UStruct*)Obj->Class; T && Lines < 120; T = T->GetSuper()) {
            const std::string TName = T->Name.ToString().c_str();
            if (TName == "UserWidget" || TName == "Widget" || TName == "Object" || TName == "Actor" || TName == "Info") break;
            for (auto F = T->GetChildren(); F && Lines < 120; F = F->GetNext()) {
                const std::string Kind = F->Class->Name.ToString().c_str(), Name = F->Name.ToString().c_str();
                if (Kind == "Function") {
                    if (Name.find("ealth") != std::string::npos || Name.find("hield") != std::string::npos || Name.find("Update") != std::string::npos || Name.find("OnRep") != std::string::npos) {
                        snprintf(Line, sizeof(Line), "squad hud:   [%s] fn %s", TName.c_str(), Name.c_str()); Log(Line); ++Lines;
                    }
                    continue;
                }
                const int32 Off = int32(GetFromOffset<uint32>(F, Offsets::Offset_Internal));
                std::string Value;
                if (Kind == "FloatProperty") { char B[32]; snprintf(B, sizeof(B), "%.2f", double(*(float*)(__int64(Obj) + Off))); Value = B; }
                else if (Kind == "IntProperty") Value = std::to_string(*(int32*)(__int64(Obj) + Off));
                else if (Kind == "ByteProperty" || Kind == "EnumProperty") Value = std::to_string(int(*(uint8_t*)(__int64(Obj) + Off)));
                else if (Kind == "ObjectProperty" || Kind == "ClassProperty") {
                    auto O = *(UObject**)(__int64(Obj) + Off);
                    Value = O ? std::string(O->Name.ToString().c_str()) + " (" + O->Class->Name.ToString().c_str() + ")" : "null";
                }
                snprintf(Line, sizeof(Line), "squad hud:   [%s] %s %s @%d = %s", TName.c_str(), Kind.c_str(), Name.c_str(), Off, Value.c_str()); Log(Line); ++Lines;
            }
        }
    }
    bool SquadHudDumpSafe(const UObject* Obj) { __try { SquadHudDumpObject(Obj); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
    void SquadHudDump() {
        Log("squad hud: looking for the squad list widgets");
        auto Match = [](const std::string& N) {
            for (const char* K : { "TeamMember", "Teammate", "SquadMember", "MemberHealth", "PlayerHealth", "HealthBar", "TeamInfo", "PartyMember", "TeamStatus", "SquadStatus", "MemberStatus" })
                if (N.find(K) != std::string::npos) return true;
            return false;
        };
        // Classes the game knows with those names (native and blueprint), once each.
        std::vector<std::string> Classes;
        for (int i = 0; i < TUObjectArray::Num() && Classes.size() < 80; ++i) {
            auto Obj = TUObjectArray::GetObjectByIndex(i); if (!Obj || !Obj->Class) continue;
            const std::string Meta = Obj->Class->Name.ToString().c_str();
            if (Meta != "Class" && Meta != "WidgetBlueprintGeneratedClass" && Meta != "BlueprintGeneratedClass") continue;
            const std::string Name = Obj->Name.ToString().c_str();
            if (Match(Name)) Classes.push_back(Name);
        }
        for (auto& C : Classes) { std::string L = "squad hud: class " + C; Log(L.c_str()); }
        // Live instances (not templates) of those classes, with their fields.
        int Found = 0;
        for (int i = 0; i < TUObjectArray::Num() && Found < 8; ++i) {
            auto Obj = TUObjectArray::GetObjectByIndex(i); if (!Obj || !Obj->Class) continue;
            const std::string Name = Obj->Name.ToString().c_str();
            if (Name.rfind("Default__", 0) == 0 || Name == "WidgetArchetype") continue;
            const std::string Class = Obj->Class->Name.ToString().c_str();
            if (!Match(Class)) continue;
            if (!SquadHudDumpSafe(Obj)) Log("squad hud: (object could not be read)");
            ++Found;
        }
        char Line[96]; snprintf(Line, sizeof(Line), "squad hud: %d live objects listed", Found); Log(Line);
    }
    void SquadHudDumpTick() {
        static ULONGLONG DumpAt = 0; static bool Dumped = false;
        if (Dumped) return;
        if (!DumpAt) { DumpAt = GetTickCount64() + 30000; return; }
        if (GetTickCount64() >= DumpAt) { Dumped = true; SquadHudDump(); }
    }
    // The squad list top left: one HUD-TeamMemberInfo widget per teammate. Its bars come from its MemberInfo
    // (filled by the game from attribute-change events, which never fire for bots). Put the bot teammates'
    // health/shield into that MemberInfo and ask the widget to redraw (UpdateHealthData).
    // The squad list top left: one HUD-TeamMemberInfo widget per teammate. Its bar is drawn by the widget's own
    // SetHealth(Value) / UpdateHealthData(Healths, Shields), which the game calls from attribute-change events that
    // never fire for bots. Its MemberInfo (FortTeamMemberInfo) holds the teammate's name (PlayerName, text) but no
    // health. So: read the name, find that bot's health from the match server, and call those two functions.
    std::vector<UObject*> SquadWidgets; std::vector<int32> SquadWidgetIndex;
    struct SquadRow { UObject* Widget; int32 Index; std::string Name; };
    std::vector<SquadRow> SquadMatched;           // visible rows and the bot each one shows
    SquadHealthItem SquadLastItems[16]; LONG SquadLastCount = 0; // the latest health from the match server
    struct SquadCall { int32 HealthsOff = -1, ShieldsOff = -1, ValueOff = -1; uint32 UpdateSize = 0, SetSize = 0; bool Logged = false; };
    SquadCall SquadCalls;
    int32 SquadMemberOff = -2;
    void SquadDescribeFunction(UObject* Widget, const char* Name) {
        auto Fn = Widget->GetFunction(Name); if (!Fn) { std::string L = std::string("squad hud: fn ") + Name + " not found"; Log(L.c_str()); return; }
        std::string L = std::string("squad hud: fn ") + Name + " params:";
        for (auto F = ((const UStruct*)Fn)->GetChildren(); F; F = F->GetNext()) {
            if (!(GetFromOffset<uint64>(F, Offsets::PropertyFlags) & 0x80)) continue; // parameters only
            L += " "; L += F->Name.ToString().c_str(); L += "("; L += F->Class->Name.ToString().c_str();
            if (std::string(F->Class->Name.ToString().c_str()) == "ArrayProperty") if (auto In = GetFromOffset<const UObject*>(F, 0x70)) { L += " of "; L += In->Class->Name.ToString().c_str(); }
            L += "@" + std::to_string(GetFromOffset<uint32>(F, Offsets::Offset_Internal)) + ")";
        }
        Log(L.c_str());
    }
    std::string SquadTextToString(FText& Text) {
        auto Str = UKismetTextLibrary::Conv_TextToString(Text); // (FText::ToString is private in the SDK)
        std::string Out = Str.ToString().c_str(); Str.Free();
        return Out;
    }
    // The name shown on the widget (its TextPlayerName text block): the game fills the widget's MemberInfo only for
    // real players, so for bots that one is empty, but the name on screen is right.
    std::string SquadWidgetName(UObject* W) {
        static int32 TextOff = -2; if (TextOff == -2) TextOff = int32(W->GetOffset("TextPlayerName"));
        static int32 InfoOff = -2; if (InfoOff == -2) InfoOff = int32(W->GetOffset("PlayerInfo"));
        std::string Out, Kind;
        // The player the row belongs to (a weak pointer: object index + serial). Its name is the real one; the text
        // block only holds the designer's "Player" because the shown name comes from a binding.
        if (InfoOff >= 0) {
            const int32 Index = *(int32*)((uint8_t*)W + InfoOff);
            if (Index > 0 && Index < TUObjectArray::Num()) if (auto Obj = (UObject*)TUObjectArray::GetObjectByIndex(Index)) if (Obj->Class) {
                Kind = Obj->Class->Name.ToString().c_str();
                UObject* State = nullptr;
                if (int32(Obj->GetOffset("PlayerName")) >= 0 || Obj->GetFunction("GetPlayerName")) State = Obj;
                else if (const int32 Off = int32(Obj->GetOffset("PlayerState")); Off >= 0) State = *(UObject**)((uint8_t*)Obj + Off);
                if (State) Out = DevPlayerName(State);
            }
        }
        if (!Out.empty()) { static int Logged = 0; if (Logged < 8) { ++Logged; std::string L = "squad hud: row belongs to \"" + Out + "\" (" + Kind + ")"; Log(L.c_str()); } return Out; }
        if (!Kind.empty()) { static int Logged = 0; if (Logged < 4) { ++Logged; std::string L = "squad hud: row points at a " + Kind + " with no name"; Log(L.c_str()); } }
        if (TextOff >= 0) if (auto Block = *(UObject**)((uint8_t*)W + TextOff)) if (auto Fn = Block->GetFunction("GetText")) {
            alignas(16) uint8_t Buf[64]{};
            Block->ProcessEvent(Fn, Buf);
            Out = SquadTextToString(*(FText*)Buf);
        }
        if (Out.empty()) {
            if (SquadMemberOff == -2) SquadMemberOff = int32(W->GetOffset("MemberInfo"));
            if (SquadMemberOff >= 0) Out = SquadTextToString(*(FText*)((uint8_t*)W + SquadMemberOff + 136)); // FortTeamMemberInfo.PlayerName
        }
        if (Out == "Player") Out.clear(); // the designer's placeholder, not a name
        return Out;
    }
    // Names match ignoring case and surrounding spaces (the widget may also show the name in upper case).
    static bool SquadSameName(const std::string& A, const char* B) {
        auto Trim = [](std::string X) { while (!X.empty() && (unsigned char)X.back() <= ' ') X.pop_back(); size_t i = 0; while (i < X.size() && (unsigned char)X[i] <= ' ') ++i; X.erase(0, i); for (auto& c : X) c = char(tolower((unsigned char)c)); return X; };
        auto L = Trim(A), R = Trim(B); return !L.empty() && L == R;
    }
    static std::string SquadFnParams(UFunction* Fn) {
        std::string L;
        for (auto F = ((const UStruct*)Fn)->GetChildren(); F; F = F->GetNext()) {
            if (!(GetFromOffset<uint64>(F, Offsets::PropertyFlags) & 0x80)) continue;
            L += " "; L += F->Name.ToString().c_str(); L += "("; L += F->Class->Name.ToString().c_str();
            L += "@" + std::to_string(GetFromOffset<uint32>(F, Offsets::Offset_Internal)) + ")";
        }
        return L;
    }
    // Every function and widget field of the class, once per class, so the next fix never has to guess.
    void SquadDescribeClass(UObject* Obj) {
        static std::vector<std::string> Done;
        const std::string Cls = Obj->Class->Name.ToString().c_str();
        for (auto& D : Done) if (D == Cls) return;
        Done.push_back(Cls); if (Done.size() > 24) return;
        std::string Chain; for (auto T = (const UStruct*)Obj->Class; T; T = T->GetSuper()) { if (!Chain.empty()) Chain += " < "; Chain += T->Name.ToString().c_str(); }
        Log(("squad row class: " + Chain).c_str());
        int Lines = 0;
        for (auto T = (const UStruct*)Obj->Class; T && Lines < 80; T = T->GetSuper()) {
            const std::string TName = T->Name.ToString().c_str();
            if (TName == "UserWidget" || TName == "Widget" || TName == "Object") break;
            for (auto F = T->GetChildren(); F && Lines < 80; F = F->GetNext()) {
                const std::string Kind = F->Class->Name.ToString().c_str(), Name = F->Name.ToString().c_str();
                std::string L;
                if (Kind == "Function") L = "  [" + TName + "] fn " + Name + SquadFnParams((UFunction*)F);
                else if (Kind == "ObjectProperty") {
                    auto O = *(UObject**)((uint8_t*)Obj + GetFromOffset<uint32>(F, Offsets::Offset_Internal));
                    L = "  [" + TName + "] " + Name + " = " + (O ? std::string(O->Class->Name.ToString().c_str()) : std::string("null"));
                } else L = "  [" + TName + "] " + Kind + " " + Name + " @" + std::to_string(GetFromOffset<uint32>(F, Offsets::Offset_Internal));
                Log(("squad row:" + L).c_str()); ++Lines;
            }
        }
    }
    std::string SquadBlockText(UObject* Block) {
        std::string Out;
        if (auto Fn = Block->GetFunction("GetText")) { alignas(16) uint8_t Buf[64]{}; Block->ProcessEvent(Fn, Buf); Out = SquadTextToString(*(FText*)Buf); }
        return Out;
    }
    // Calls Fn(Value) when it takes exactly one float.
    static bool SquadCallFloat(UObject* Obj, UFunction* Fn, float Value) {
        int Params = 0; int32 Off = -1; bool Float = false;
        for (auto F = ((const UStruct*)Fn)->GetChildren(); F; F = F->GetNext()) {
            if (!(GetFromOffset<uint64>(F, Offsets::PropertyFlags) & 0x80)) continue;
            ++Params; Off = int32(GetFromOffset<uint32>(F, Offsets::Offset_Internal)); Float = std::string(F->Class->Name.ToString().c_str()) == "FloatProperty";
        }
        if (Params != 1 || !Float || Off < 0 || Off > 56) return false;
        alignas(16) uint8_t Buf[64]{}; *(float*)(Buf + Off) = Value; Obj->ProcessEvent(Fn, Buf);
        return true;
    }
    // Which bot a row is for: the name in one of its text blocks (the on-screen name), or the player it points at.
    const SquadHealthItem* SquadRowBot(UObject* W, const SquadHealthItem* Items, LONG Count, std::string& Seen) {
        auto Pick = [&](const std::string& N) -> const SquadHealthItem* { for (LONG k = 0; k < Count; ++k) if (SquadSameName(N, Items[k].Name)) return &Items[k]; return nullptr; };
        for (auto T = (const UStruct*)W->Class; T; T = T->GetSuper()) {
            const std::string TName = T->Name.ToString().c_str();
            if (TName == "UserWidget" || TName == "Object") break;
            for (auto F = T->GetChildren(); F; F = F->GetNext()) {
                if (std::string(F->Class->Name.ToString().c_str()) != "ObjectProperty") continue;
                auto O = *(UObject**)((uint8_t*)W + GetFromOffset<uint32>(F, Offsets::Offset_Internal)); if (!O || !O->Class) continue;
                const std::string C = O->Class->Name.ToString().c_str();
                std::string N;
                if (C.find("TextBlock") != std::string::npos) N = SquadBlockText(O);
                else if (O->GetFunction("GetPlayerName")) N = DevPlayerName(O);
                if (N.empty()) continue;
                if (Seen.size() < 120) { if (!Seen.empty()) Seen += ", "; Seen += N; }
                if (auto Hit = Pick(N)) return Hit;
            }
        }
        return nullptr;
    }
    // Fills one row's bars: the row's own health functions, and any health/shield progress bar or bar widget in it.
    void SquadFillRow(UObject* W, const SquadHealthItem* Mine, std::string& Done) {
        const float H = Mine->Hp / 100.f, Sh = Mine->Sh / 100.f;
        // The row's knocked icon (the circle next to the bar): the game set it when the bot was knocked and, with a bot
        // revived by the server, never cleared it. Only when it changes.
        if (Mine->Alive == 1 || Mine->Alive == 2) if (auto Fn = W->GetFunction("SetDBNO")) {
            static std::unordered_map<UObject*, LONG> Shown;
            auto& Last = Shown[W];
            if (Last != Mine->Alive) {
                int Params = 0; int32 Off = -1;
                for (auto F = ((const UStruct*)Fn)->GetChildren(); F; F = F->GetNext()) if (GetFromOffset<uint64>(F, Offsets::PropertyFlags) & 0x80) { ++Params; Off = int32(GetFromOffset<uint32>(F, Offsets::Offset_Internal)); }
                if (Params == 1 && Off >= 0 && Off < 56) { alignas(16) uint8_t Buf[64]{}; Buf[Off] = Mine->Alive == 2 ? 1 : 0; W->ProcessEvent(Fn, Buf); Done += Mine->Alive == 2 ? " SetDBNO(on)" : " SetDBNO(off)"; }
                Last = Mine->Alive;
            }
        }
        if (const int32 ShowOff = int32(W->GetOffset("ShowingHealth")); ShowOff >= 0) *((uint8_t*)W + ShowOff) = 1;
        if (auto Update = W->GetFunction("UpdateHealthData")) {
            int32 HOff = -1, SOff = -1; const auto Size = Update->GetParamsNamed().Size;
            for (auto& P : Update->GetParamsNamed().NameOffsetMap) { if (P.Name == "Healths") HOff = int32(P.Offset); if (P.Name == "Shields") SOff = int32(P.Offset); }
            if (HOff >= 0 && SOff >= 0 && Size <= 256) {
                alignas(16) uint8_t Buf[256]{}; TArray<float> Hs, Ss; Hs.Add(H); Ss.Add(Sh);
                memcpy(Buf + HOff, &Hs, sizeof(Hs)); memcpy(Buf + SOff, &Ss, sizeof(Ss));
                W->ProcessEvent(Update, Buf); Hs.Free(); Ss.Free(); Done += " UpdateHealthData";
            }
        }
        for (const char* Name : { "SetHealth", "SetHealthPercent", "UpdateHealth", "SetHealthPct" }) if (auto Fn = W->GetFunction(Name)) if (SquadCallFloat(W, Fn, H)) { Done += " "; Done += Name; }
        for (const char* Name : { "SetShield", "SetShieldPercent", "UpdateShield", "SetShieldPct" }) if (auto Fn = W->GetFunction(Name)) if (SquadCallFloat(W, Fn, Sh)) { Done += " "; Done += Name; }
        // Child bars (progress bars or bar widgets) whose field name says health or shield.
        for (auto T = (const UStruct*)W->Class; T; T = T->GetSuper()) {
            const std::string TName = T->Name.ToString().c_str();
            if (TName == "UserWidget" || TName == "Object") break;
            for (auto F = T->GetChildren(); F; F = F->GetNext()) {
                if (std::string(F->Class->Name.ToString().c_str()) != "ObjectProperty") continue;
                std::string Field = F->Name.ToString().c_str(); for (auto& c : Field) c = char(tolower((unsigned char)c));
                const bool IsHp = Field.find("health") != std::string::npos, IsSh = Field.find("shield") != std::string::npos;
                if (!IsHp && !IsSh) continue;
                auto O = *(UObject**)((uint8_t*)W + GetFromOffset<uint32>(F, Offsets::Offset_Internal)); if (!O || !O->Class) continue;
                const float V = IsSh ? Sh : H;
                for (const char* Name : { "SetPercent", "SetHealth", "SetShield", "SetValue", "SetFillPercent" })
                    if (auto Fn = O->GetFunction(Name)) if (SquadCallFloat(O, Fn, V)) { Done += " "; Done += F->Name.ToString().c_str(); Done += "."; Done += Name; break; }
            }
        }
    }
    void SquadWidgetsTick(const SquadHealthItem* Items, LONG Count) {
        static ULONGLONG NextFind = 0; static bool AnyMatched = false;
        if (GetTickCount64() >= NextFind) {
            // Looking through every object is the costly part: every 2 s until the rows are found, then every 10 s.
            NextFind = GetTickCount64() + (AnyMatched ? 10000 : 2000); SquadWidgets.clear(); SquadWidgetIndex.clear();
            // The match's squad list rows are AthenaTeamMemberInfo widgets; HUD-TeamMemberInfo is the older one
            // (Save the World / hidden rows that only show the placeholder "Player").
            for (int i = 0; i < TUObjectArray::Num(); ++i) {
                auto Obj = TUObjectArray::GetObjectByIndex(i); if (!Obj || !Obj->Class) continue;
                const std::string Cls = Obj->Class->Name.ToString().c_str();
                if (Cls.find("TeamMemberInfo") == std::string::npos && Cls.find("SquadMember") == std::string::npos && Cls.find("TeamMemberHealth") == std::string::npos) continue;
                const std::string Name = Obj->Name.ToString().c_str();
                if (Name.rfind("Default__", 0) == 0 || Name == "WidgetArchetype") continue;
                if (!((UObject*)Obj)->GetFunction("IsVisible")) continue; // widgets only
                SquadWidgets.push_back((UObject*)Obj);
                SquadWidgetIndex.push_back(Obj->Index);
            }
        }
        static int Told = 0;
        int Visible = 0, Matched = 0; std::string Report;
        SquadMatched.clear();
        for (size_t i = 0; i < SquadWidgets.size(); ++i) {
            auto W = SquadWidgets[i];
            // A row removed since the last look (the game reuses its slot): skip it, never touch freed memory.
            if (TUObjectArray::GetObjectByIndex(SquadWidgetIndex[i]) != W) { NextFind = 0; continue; }
            // Visible rows are counted for the log, but every row is tried: Season 8 reported its squad list rows as
            // not visible, and a row only gets health when the name it shows is one of the bot teammates.
            if (auto Fn = W->GetFunction("IsVisible")) { struct { bool Ret; } P{}; W->ProcessEvent(Fn, &P); if (P.Ret) ++Visible; }
            std::string Seen;
            auto Mine = SquadRowBot(W, Items, Count, Seen);
            if (Told < 3 && Report.size() < 400) Report += std::string(" | ") + W->Class->Name.ToString().c_str() + " [" + Seen + "]";
            if (!Mine) continue;
            ++Matched;
            SquadMatched.push_back({ W, SquadWidgetIndex[i], std::string(Mine->Name) });
        }
        AnyMatched = Matched > 0;
        if (Told < 3) { ++Told; char Line[600]; snprintf(Line, sizeof(Line), "squad hud: %d rows, %d visible, %d matched a bot:%s", int(SquadWidgets.size()), Visible, Matched, Report.c_str()); Log(Line); }
    }
    // Every time the game thread comes by (about every 6-16 ms): the matched rows get their bot's health again.
    // The game redraws a bot's bar from its own (empty) data now and then; filling it only once a second made
    // the bar flicker between full and empty. Rows are matched to bots in SquadWidgetsTick (every 150 ms).
    void SquadFillRowMinimal(UObject* W, const SquadHealthItem* Mine); // defined below
    void SquadRowsFastTick() {
        static int Filled = 0;
        // Season 7 and later: only the row's SetHealth / SetShield setters, never UpdateHealthData or the child
        // progress-bar calls. Those crashed Season 7 and Season 8 squads (the game's own script recursed). Season 6
        // and earlier keep the full fill they are confirmed working with.
        const bool Full = VersionInfo.FortniteVersion < 7.f;
        for (auto& R : SquadMatched) {
            if (TUObjectArray::GetObjectByIndex(R.Index) != R.Widget) continue; // gone since it was matched
            const SquadHealthItem* Mine = nullptr;
            for (LONG k = 0; k < SquadLastCount; ++k) if (R.Name == SquadLastItems[k].Name) { Mine = &SquadLastItems[k]; break; }
            if (!Mine) continue;
            std::string Done;
            if (Full) SquadFillRow(R.Widget, Mine, Done); else { SquadFillRowMinimal(R.Widget, Mine); Done = " SetHealth/SetShield only"; }
            if (Filled < 6) { ++Filled; char Line[300]; snprintf(Line, sizeof(Line), "squad hud: %s (%s) health %.0f shield %.0f via%s", Mine->Name, R.Widget->Class->Name.ToString().c_str(), double(Mine->Hp), double(Mine->Sh), Done.empty() ? " nothing (no health function found)" : Done.c_str()); Log(Line); }
        }
    }
    void SquadHealthTick() {
        static ULONGLONG Next = 0; if (GetTickCount64() < Next) return; Next = GetTickCount64() + 150;
        auto View = SquadView(); if (!View) return;
        SquadHealthItem Items[16]; LONG Count = 0;
        for (int Try = 0; Try < 3; ++Try) {
            const LONG Seq = View->Seq; if (Seq & 1) { Count = 0; continue; }
            Count = View->Count; if (Count < 0 || Count > 16) return;
            memcpy(Items, View->Items, sizeof(SquadHealthItem) * size_t(Count));
            if (View->Seq == Seq) break; Count = 0;
        }
        if (Count <= 0) return;
        // Season 8 and later: only the squad list rows are filled; the bots' own health in this game and their
        // player info are left alone (those run the game's update code; Season 8 was crashing).
        if (VersionInfo.FortniteVersion >= 8.f) {
            memcpy(SquadLastItems, Items, sizeof(SquadHealthItem) * size_t(Count)); SquadLastCount = Count;
            SquadWidgetsTick(Items, Count);
            return;
        }
        auto World = UWorld::GetWorld(); if (!World) return;
        static const UClass* PawnClass = FindClass("FortPlayerPawnAthena"); if (!PawnClass) return;
        static ActorList Found;
        SyndicateAllActors(World, PawnClass, Found);
        static int32 PsOff = -2, SetOff = -2;
        static int Logged = 0;
        for (int i = 0; i < Found.Num(); ++i) {
            auto Pawn = (UObject*)Found[i]; if (!Pawn) continue;
            if (PsOff == -2) { PsOff = int32(Pawn->GetOffset("PlayerState")); SetOff = int32(Pawn->GetOffset("HealthSet")); }
            auto State = PsOff >= 0 ? *(DevAimState**)(__int64(Pawn) + PsOff) : nullptr;
            if (!State || !State->HasbIsABot() || !State->GetbIsABot()) continue; // bots only
            auto& Cached = DevNames[Pawn];
            if (Cached.State != (UObject*)State) { Cached.State = (UObject*)State; Cached.Name = DevPlayerName((UObject*)State); }
            const SquadHealthItem* Mine = nullptr;
            for (int Pass = 0; Pass < 2 && !Mine; ++Pass) {
                if (Pass == 1) Cached.Name = DevPlayerName((UObject*)State); // bots are renamed when they join your squad
                for (LONG k = 0; k < Count; ++k) if (Cached.Name == Items[k].Name) { Mine = &Items[k]; break; }
            }
            if (!Mine) continue;
            if (auto Set = SetOff >= 0 ? *(UObject**)(__int64(Pawn) + SetOff) : nullptr) {
                SquadSetAttribute(Set, "Health", Mine->Hp); SquadSetAttribute(Set, "MaxHealth", 100.f);
                SquadSetAttribute(Set, "CurrentShield", Mine->Sh); SquadSetAttribute(Set, "MaxShield", 100.f); // ("Shield" is the maximum in early seasons)
            }
            static int32 Hp = -2, MaxHp = -2, Sh = -2, MaxSh = -2;
            if (Hp == -2) { Hp = int32(State->GetOffset("CurrentHealth")); MaxHp = int32(State->GetOffset("MaxHealth")); Sh = int32(State->GetOffset("CurrentShield")); MaxSh = int32(State->GetOffset("MaxShield")); }
            bool Changed = false;
            auto Put = [&](int32 Off, float V) { if (Off < 0) return; float& F = *(float*)(__int64(State) + Off); if (F != V) { F = V; Changed = true; } };
            Put(Hp, Mine->Hp); Put(MaxHp, 100.f); Put(Sh, Mine->Sh); Put(MaxSh, 100.f);
            if (Changed) for (const char* Rep : { "OnRep_CurrentHealth", "OnRep_MaxHealth", "OnRep_CurrentShield", "OnRep_MaxShield" })
                if (auto Fn = State->GetFunction(Rep)) if (Fn->GetParamsNamed().Size == 0) State->ProcessEvent(Fn, nullptr);
            if (Logged < 4) { ++Logged; char Line[160]; snprintf(Line, sizeof(Line), "squad bars: %s health %.0f shield %.0f put on the bot in this game", Cached.Name.c_str(), double(Mine->Hp), double(Mine->Sh)); Log(Line); }
        }
        memcpy(SquadLastItems, Items, sizeof(SquadHealthItem) * size_t(Count)); SquadLastCount = Count;
        SquadWidgetsTick(Items, Count);
    }
    // Season 8 and later: the squad list (top left) draws each teammate's bars natively from the player state's
    // CurrentHealth / MaxHealth / CurrentShield / MaxShield in YOUR game. Fortnite fills those for real players
    // from the team's private data, which is keyed by account id; bots have none, so their bars stayed empty.
    // Here the bots' numbers from the match server are written straight into those fields (memory only: no game
    // functions, no widgets; calling the row widget's own functions is what crashed Season 8 duos/squads).
    void SquadPlayerStateTick(bool CallOnRep = false) {
        static ULONGLONG Next = 0; if (GetTickCount64() < Next) return; Next = GetTickCount64() + 100;
        auto View = SquadView(); if (!View) return;
        SquadHealthItem Items[16]; LONG Count = 0;
        for (int Try = 0; Try < 3; ++Try) {
            const LONG Seq = View->Seq; if (Seq & 1) { Count = 0; continue; }
            Count = View->Count; if (Count < 0 || Count > 16) return;
            memcpy(Items, View->Items, sizeof(SquadHealthItem) * size_t(Count));
            if (View->Seq == Seq) break; Count = 0;
        }
        if (Count <= 0) return;
        auto World = UWorld::GetWorld(); if (!World) return;
        auto GS = (UObject*)World->GameState; if (!GS) return;
        static int32 ArrOff = -2; if (ArrOff == -2) ArrOff = int32(GS->GetOffset("PlayerArray"));
        if (ArrOff < 0) return;
        auto& Players = *(TArray<UObject*>*)(__int64(GS) + ArrOff);
        if (Players.Num() <= 0 || Players.Num() > 200) return;
        static int32 NameOff = -2, Hp = -2, MaxHp = -2, Sh = -2, MaxSh = -2;
        static int Logged = 0;
        for (int i = 0; i < Players.Num(); ++i) {
            auto State = Players[i]; if (!State || !State->Class) continue;
            if (NameOff == -2) {
                NameOff = int32(State->GetOffset("PlayerNamePrivate")); if (NameOff < 0) NameOff = int32(State->GetOffset("PlayerName"));
                Hp = int32(State->GetOffset("CurrentHealth")); MaxHp = int32(State->GetOffset("MaxHealth"));
                Sh = int32(State->GetOffset("CurrentShield")); MaxSh = int32(State->GetOffset("MaxShield"));
                char Line[200]; snprintf(Line, sizeof(Line), "squad bars: player state name@%d CurrentHealth@%d MaxHealth@%d CurrentShield@%d MaxShield@%d", NameOff, Hp, MaxHp, Sh, MaxSh); Log(Line);
            }
            if (NameOff < 0 || Hp < 0) return;
            // The name, one byte per character (the same way the match server shares it). Matched by name only: the
            // shared list holds only your bot teammates (the bot flag is not always sent to your game).
            auto& Text = *(TArray<wchar_t>*)(__int64(State) + NameOff);
            std::string Name;
            if (Text.Data && Text.Num() > 1 && Text.Num() <= 64) for (int c = 0; c < Text.Num() && Text.Data[c]; ++c) Name += char(Text.Data[c]);
            const SquadHealthItem* Mine = nullptr;
            if (!Name.empty()) for (LONG k = 0; k < Count; ++k) if (SquadSameName(Name, Items[k].Name)) { Mine = &Items[k]; break; }
            static int Listed = 0;
            if (!Mine) {
                // What the squad list reads for a real player: shows whether these fields are the ones it draws from.
                if (Listed < 12) { ++Listed; char Line[200]; snprintf(Line, sizeof(Line), "squad bars: player state %d '%s' (name length %d) health %.0f/%.0f shield %.0f/%.0f, not a shared bot teammate", i, Name.c_str(), Text.Num(), double(*(float*)(__int64(State) + Hp)), double(MaxHp >= 0 ? *(float*)(__int64(State) + MaxHp) : -1.f), double(Sh >= 0 ? *(float*)(__int64(State) + Sh) : -1.f), double(MaxSh >= 0 ? *(float*)(__int64(State) + MaxSh) : -1.f)); Log(Line); }
                continue;
            }
            auto Put = [&](int32 Off, float V) { if (Off >= 0) *(float*)(__int64(State) + Off) = V; };
            const float Before = *(float*)(__int64(State) + Hp), ShBefore = Sh >= 0 ? *(float*)(__int64(State) + Sh) : 0.f;
            Put(Hp, Mine->Hp); Put(MaxHp, 100.f); Put(Sh, Mine->Sh); Put(MaxSh, 100.f);
            // Season 4: the squad list updates when the values replicate (OnRep), so tell it - only on a change.
            if (CallOnRep && (Before != Mine->Hp || ShBefore != Mine->Sh))
                for (const char* Rep : { "OnRep_CurrentHealth", "OnRep_MaxHealth", "OnRep_CurrentShield", "OnRep_MaxShield" })
                    if (auto Fn = State->GetFunction(Rep)) if (Fn->GetParamsNamed().Size == 0) State->ProcessEvent(Fn, nullptr);
            if (Logged < 4) { ++Logged; char Line[200]; snprintf(Line, sizeof(Line), "squad bars: %s health %.0f shield %.0f put on its player state (was %.0f)", Name.c_str(), double(Mine->Hp), double(Mine->Sh), double(Before)); Log(Line); }
        }
    }
    // Season 8 squad bars, the safe version. The full SquadFillRow crashed duos/squads (the BP recursion came from
    // UpdateHealthData and the child progress-bar functions). This fills the bars with ONLY the row's own SetHealth /
    // SetShield float setters, which were seen to fill the bars without crashing, plus the knocked icon. Nothing else.
    void SquadFillRowMinimal(UObject* W, const SquadHealthItem* Mine) {
        const float H = Mine->Hp / 100.f, Sh = Mine->Sh / 100.f;
        if (const int32 ShowOff = int32(W->GetOffset("ShowingHealth")); ShowOff >= 0) *((uint8_t*)W + ShowOff) = 1;
        for (const char* Name : { "SetHealth", "SetHealthPercent", "SetHealthPct" }) if (auto Fn = W->GetFunction(Name)) if (SquadCallFloat(W, Fn, H)) break;
        for (const char* Name : { "SetShield", "SetShieldPercent", "SetShieldPct" }) if (auto Fn = W->GetFunction(Name)) if (SquadCallFloat(W, Fn, Sh)) break;
        // Knocked circle next to the name: on when knocked (2), off when up (1); only when it changes.
        if (Mine->Alive == 1 || Mine->Alive == 2) if (auto Fn = W->GetFunction("SetDBNO")) {
            static std::unordered_map<UObject*, LONG> Shown; auto& Last = Shown[W];
            if (Last != Mine->Alive) {
                int Params = 0; int32 Off = -1;
                for (auto F = ((const UStruct*)Fn)->GetChildren(); F; F = F->GetNext()) if (GetFromOffset<uint64>(F, Offsets::PropertyFlags) & 0x80) { ++Params; Off = int32(GetFromOffset<uint32>(F, Offsets::Offset_Internal)); }
                if (Params == 1 && Off >= 0 && Off < 56) { alignas(16) uint8_t Buf[64]{}; Buf[Off] = Mine->Alive == 2 ? 1 : 0; W->ProcessEvent(Fn, Buf); }
                Last = Mine->Alive;
            }
        }
    }
    void SquadRowsMinimalTick() {
        static ULONGLONG Next = 0; if (GetTickCount64() < Next) return; Next = GetTickCount64() + 150;
        auto View = SquadView(); if (!View) return;
        SquadHealthItem Items[16]; LONG Count = 0;
        for (int Try = 0; Try < 3; ++Try) {
            const LONG Seq = View->Seq; if (Seq & 1) { Count = 0; continue; }
            Count = View->Count; if (Count < 0 || Count > 16) return;
            memcpy(Items, View->Items, sizeof(SquadHealthItem) * size_t(Count));
            if (View->Seq == Seq) break; Count = 0;
        }
        if (Count <= 0) return;
        memcpy(SquadLastItems, Items, sizeof(SquadHealthItem) * size_t(Count)); SquadLastCount = Count;
        SquadWidgetsTick(Items, Count); // match the rows to the shared bot teammates (throttled inside)
        static int Logged = 0;
        for (auto& R : SquadMatched) {
            if (TUObjectArray::GetObjectByIndex(R.Index) != R.Widget) continue;
            const SquadHealthItem* Mine = nullptr;
            for (LONG k = 0; k < SquadLastCount; ++k) if (R.Name == SquadLastItems[k].Name) { Mine = &SquadLastItems[k]; break; }
            if (!Mine) continue;
            SquadFillRowMinimal(R.Widget, Mine);
            if (Logged < 6) { ++Logged; char Line[200]; snprintf(Line, sizeof(Line), "squad bars (Season 8+): filled %s row health %.0f shield %.0f (SetHealth/SetShield only)", Mine->Name, double(Mine->Hp), double(Mine->Sh)); Log(Line); }
        }
    }
    // Season 4: the squad bars are filled the safe way (SquadPlayerStateTick: the game state's player list, the bots'
    // player state numbers, no actor search) and only once the battle bus has left (every player has joined): the
    // old code crashed 4.5 while squads were still joining. 4.5 could not find GetAllActorsOfClass either.
    bool Season4Squads() { return VersionInfo.FortniteVersion >= 4.f && VersionInfo.FortniteVersion < 5.f; }
    bool Season4SquadsReady() {
        auto World = UWorld::GetWorld(); auto GS = World ? (UObject*)World->GameState : nullptr; if (!GS) return false;
        static int32 PhaseOff = -2; if (PhaseOff == -2) PhaseOff = int32(GS->GetOffset("GamePhase"));
        if (PhaseOff < 0) return false;
        const uint8_t Phase = *(uint8_t*)(__int64(GS) + PhaseOff); // 3 = battle bus, 4 = safe zones
        static bool Told = false; if (Phase >= 3 && !Told) { Told = true; char L[96]; snprintf(L, sizeof(L), "squad bars (Season 4): game phase %d, filling the squad list", int(Phase)); Log(L); }
        return Phase >= 3 && Phase < 6;
    }
    bool SquadSeasonOk() {
        // Season 8 and later: off. Filling the Season 8 squad list rows (calling the row widget's own health
        // functions every frame) is the only Syndicate code that runs only when you have teammates, and Season 8
        // duos/squads crashed in the game's script (endless recursion) as soon as teammates were listed.
        // Season 7 and later: off. Filling the squad list rows crashed Season 7 and Season 8 duos/squads (the game's
        // own script recursed / corrupted during match load). Every variant tried crashed, so those seasons keep the
        // game's own (empty for bots) squad bars rather than risk the match. Season 6 and earlier are confirmed safe.
        // Season 4 (4.5) too: the client crashed ("Unexpected concurency while adding new object") the moment this code
        // first ran, 15 s after the server started sharing a bot teammate, while the other squads were still joining.
        const bool Season4 = VersionInfo.FortniteVersion >= 4.f && VersionInfo.FortniteVersion < 5.f;
        const bool Ok = VersionInfo.FortniteVersion < 7.f && !Season4;
        static bool Told = false; if (!Ok && !Told) { Told = true; Log(Season4 ? "squad bars: off in Season 4 (crashed the client as squads joined)" : "squad bars: off in Season 7 and later (filling the rows crashed duos/squads)"); }
        return Ok;
    }
    // Pre-season (1.7.2): Purple Stuff is shown as "Lean" (its effect is the match server's, SyndicateLeanTick). The item
    // definition's DisplayName is replaced once it is loaded; the new text is kept alive for the whole session.
    int LeanStage = 0; // 0 trying, 1 done, -1 off
    void LeanRename() {
        if (VersionInfo.FortniteVersion != 1.72) { LeanStage = -1; return; }
        static ULONGLONG Next = 0; static int Tries = 0; if (GetTickCount64() < Next) return; Next = GetTickCount64() + 2000;
        if (++Tries > 300) { LeanStage = -1; Log("lean: Purple Stuff never loaded; name unchanged"); return; }
        auto Class = FindClass("FortItemDefinition"); if (!Class) return;
        auto Item = (UObject*)FindObject(L"/Game/Athena/Items/Consumables/PurpleStuff/Athena_PurpleStuff.Athena_PurpleStuff", Class); if (!Item) return;
        auto Off = Item->GetOffset("DisplayName"); if (Off == uint32(-1)) { LeanStage = -1; Log("lean: no DisplayName on the item"); return; }
        alignas(16) static uint8_t Keep[64]{}; static bool Made = false; static_assert(sizeof(FText) <= sizeof(Keep), "FText size");
        if (!Made) { FText Text = UKismetTextLibrary::Conv_StringToText(FString(L"Lean")); memcpy(Keep, &Text, sizeof(FText)); memset((void*)&Text, 0, sizeof(FText)); Made = true; }
        memcpy((uint8_t*)Item + Off, Keep, sizeof(FText)); // the old text is left as it was (never freed twice)
        LeanStage = 1; Log("lean: Purple Stuff is now called Lean");
    }
#include "SyndicateStwLocker.inl"
    // ---- Save the World lobby (Season 4 to Chapter 2 Season 1) -------------------------------------------------------
    // The match server is this same client build, which has no engine replication, so the lobby beacon's state never
    // reaches this game when the server's beacon has no replication graph: Fortnite then sits on "traveling to lobby"
    // with "Attempting JoinFromLobby before the lobby beacon says the server world record is loaded" (8.50). Erbium
    // hosts a single zone and has its world loaded before it takes the lobby, so when the lobby beacon client has
    // been connected for 8 seconds with no state, this gives it a local state that says the world record is loaded
    // (MissionGeneratorDetailsRequirement NotRequired, run through its own OnRep). The server's next ClientJoinGame
    // then goes ahead. A state that does arrive from the server replaces it (the property is replicated).
    bool StwLobbyBuild() { const float V = VersionInfo.FortniteVersion; return V > 3.9f && V < 12.f; }
    UObject* StwSpawnLocal(UWorld* World, const UClass* Class) {
        static LibFunction BeginLib, FinishLib; static UFunction* Begin = nullptr; static UFunction* Finish = nullptr;
        static int32 BWorld = -1, BClass = -1, BTransform = -1, BCollision = -1, BReturn = -1, FActor = -1, FTransform = -1, FReturn = -1;
        static uint32 BSize = 0, FSize = 0; static bool Tried = false;
        if (!Tried) {
            // Found on the library's class, not its default object (FindLibFunction): looked up again next time when
            // the class is not loaded yet.
            BeginLib = FindLibFunction("GameplayStatics", "BeginDeferredActorSpawnFromClass");
            FinishLib = FindLibFunction("GameplayStatics", "FinishSpawningActor");
            Begin = BeginLib.Fn; Finish = FinishLib.Fn; Tried = BeginLib.Class != nullptr;
            if (Begin) { auto P = Begin->GetParamsNamed(); BSize = uint32(P.Size);
                for (auto& M : P.NameOffsetMap) { if (M.Name == "WorldContextObject") BWorld = int32(M.Offset); else if (M.Name == "ActorClass") BClass = int32(M.Offset);
                    else if (M.Name == "SpawnTransform") BTransform = int32(M.Offset); else if (M.Name == "CollisionHandlingOverride") BCollision = int32(M.Offset); else if (M.Name == "ReturnValue") BReturn = int32(M.Offset); } }
            if (Finish) { auto P = Finish->GetParamsNamed(); FSize = uint32(P.Size);
                for (auto& M : P.NameOffsetMap) { if (M.Name == "Actor") FActor = int32(M.Offset); else if (M.Name == "SpawnTransform") FTransform = int32(M.Offset); else if (M.Name == "ReturnValue") FReturn = int32(M.Offset); } }
            // The parameters by name are not found on 8.50 (as for GetAllActorsOfClass): Chapter 1 uses the engine's
            // layout, the same on every UE4 build of these seasons (FTransform is 16-byte aligned).
            if (Begin && Finish && (VersionInfo.FortniteVersion < 11.f || BWorld < 0 || BClass < 0 || BTransform < 0 || BReturn < 0 || FActor < 0 || FTransform < 0)) {
                BWorld = 0; BClass = 0x8; BTransform = 0x10; BCollision = 0x40; BReturn = 0x50; FActor = 0; FTransform = 0x10; FReturn = 0x40;
                Log("stw lobby: spawning with the engine's parameter layout");
            }
            if (!Begin || !Finish) Log("stw lobby: BeginDeferredActorSpawnFromClass or FinishSpawningActor not found");
        }
        if (!Begin || !Finish || BWorld < 0 || BClass < 0 || BTransform < 0 || BReturn < 0 || FActor < 0 || FTransform < 0) return nullptr;
        // FTransform: rotation (quaternion, W last) at 0, translation at 16, scale at 32.
        alignas(16) float Transform[12]{ 0, 0, 0, 1,  0, 0, -100000.f, 0,  1, 1, 1, 0 };
        alignas(16) uint8_t B[256]{};
        *(UWorld**)(B + BWorld) = World; *(const UClass**)(B + BClass) = Class; memcpy(B + BTransform, Transform, sizeof(Transform));
        if (BCollision >= 0) B[BCollision] = 1; // AlwaysSpawn
        if (!BeginLib.Call(B)) return nullptr; // GameplayStatics has no default object yet: the next check tries again
        auto Actor = *(UObject**)(B + BReturn);
        if (!Actor) { Log("stw lobby: the game did not spawn the lobby state"); return nullptr; }
        alignas(16) uint8_t F[256]{};
        *(UObject**)(F + FActor) = Actor; memcpy(F + FTransform, Transform, sizeof(Transform));
        FinishLib.Call(F);
        return FReturn >= 0 && *(UObject**)(F + FReturn) ? *(UObject**)(F + FReturn) : Actor;
    }
    // An object of a class that lives for the whole game (the matchmaking objects), found by a scan of the object list
    // (GetAllActorsOfClass's parameters are not found on 8.50, and the beacon is reached through these anyway) at
    // most every 15 seconds, then kept while it is still in the list.
    UObject* StwLiveObject(UObject*& Cached, const char* ClassName, ULONGLONG& NextScan) {
        if (Cached && Cached->Index >= 0 && TUObjectArray::GetObjectByIndex(Cached->Index) == Cached) return Cached;
        Cached = nullptr;
        if (GetTickCount64() < NextScan) return nullptr;
        NextScan = GetTickCount64() + 15000;
        Cached = (UObject*)TUObjectArray::FindFirstObject(ClassName);
        return Cached;
    }
    void StwLobbyTick() {
        static UObject* Matchmaking = nullptr; static UObject* Context = nullptr; static ULONGLONG NextScan = 0, NextContextScan = 0;
        static ULONGLONG Since = 0; static int Made = 0; static bool Told = false;
        const ULONGLONG Now = GetTickCount64();
        static const UClass* StateClass = FindClass("FortLobbyBeaconStatePvE");
        if (!StateClass) return;
        // UFortMatchmaking::LobbyBeaconClient: the lobby beacon this game is connected to, or none.
        auto Mm = StwLiveObject(Matchmaking, "FortMatchmaking", NextScan);
        if (!Mm) return;
        static int32 ClientOff = -2; if (ClientOff == -2) ClientOff = int32(Mm->GetOffset("LobbyBeaconClient"));
        if (ClientOff < 0) { if (!Told) { Told = true; Log("stw lobby: FortMatchmaking has no LobbyBeaconClient on this build"); } return; }
        auto Client = *(UObject**)((uint8*)Mm + ClientOff);
        if (!Client) { Since = 0; Made = 0; return; }
        static int32 StateOff = -2; if (StateOff == -2) StateOff = int32(Client->GetOffset("LobbyState"));
        if (StateOff < 0) return;
        auto& Current = *(UObject**)((uint8*)Client + StateOff);
        if (Current) { Since = 0; return; } // the server's state (or the one made here) is in place
        if (!Since) { Since = Now; Log("stw lobby: connected to the lobby; waiting for its state"); return; }
        if (Now - Since < 8000 || Made >= 3) return;
        Since = Now; ++Made; // tried again 8 seconds later if it did not take
        auto World = UWorld::GetWorld();
        auto State = World ? StwSpawnLocal(World, StateClass) : nullptr;
        if (!State) { Log("stw lobby: the server's lobby state never arrived, and a local one could not be made"); return; }
        if (auto O = int32(State->GetOffset("MissionGeneratorDetailsRequirement")); O >= 0) *((uint8*)State + O) = 1; // NotRequired
        if (auto O = int32(State->GetOffset("bWorldRecordLoaded")); O >= 0) *((uint8*)State + O) = 1;
        if (auto O = int32(State->GetOffset("MaxPlayers")); O >= 0) *(int32*)((uint8*)State + O) = 4;
        Current = State;
        if (auto OnRep = State->GetFunction("OnRep_MissionGeneratorDetailsRequirement")) { alignas(16) uint8_t None[16]{}; State->ProcessEvent(OnRep, None); }
        if (auto O = int32(State->GetOffset("bWorldRecordLoaded")); O >= 0) *((uint8*)State + O) = 1;
        Log("stw lobby: the server's lobby state never arrived; using a local one that says the world record is loaded");
        // Join now if the game already gave up on an earlier "join" from the server (it repeats it anyway).
        if (auto Ctx = StwLiveObject(Context, "FortMatchmakingContext", NextContextScan))
            if (auto Join = Ctx->GetFunction("JoinFromLobby")) { alignas(16) uint8_t R[16]{}; Ctx->ProcessEvent(Join, R); Log(R[0] ? "stw lobby: joining the game" : "stw lobby: the game did not join yet; waiting for the server's next join"); }
    }

    // ---- Two players on one PC: split the input between the two Fortnite clients ---------------------------------
    // The launcher's "Launch 2nd player" writes input-role-<pid>.txt for each client: "kbm" or "controller". Without
    // it both clients read every device (raw mouse input and XInput both reach a background window), so:
    //   kbm        - the controller is invisible here: XInput reports no pad, raw HID pad input is dropped
    //   controller - keyboard and mouse messages are dropped here
    // No file (normal play): nothing is filtered and the XInput hooks are never installed.
    volatile LONG InputRole = 0; // 0 all devices, 1 keyboard/mouse only, 2 controller only
    void ReadInputRole() {
        wchar_t Name[64]; swprintf_s(Name, L"input-role-%lu.txt", GetCurrentProcessId());
        std::string Role = ReadSmallFile(Name);
        while (!Role.empty() && (Role.back() == '\r' || Role.back() == '\n' || Role.back() == ' ')) Role.pop_back();
        const LONG Now = Role == "kbm" ? 1 : Role == "controller" ? 2 : 0;
        if (InterlockedExchange(&InputRole, Now) != Now) Log(Now == 1 ? "input split: keyboard/mouse only (controller ignored)" : Now == 2 ? "input split: controller only (keyboard/mouse ignored)" : "input split: off (all devices)");
    }
    typedef DWORD (WINAPI* XInputGetStateFn)(DWORD, void*);
    typedef DWORD (WINAPI* XInputGetCapsFn)(DWORD, DWORD, void*);
    constexpr int XInputSlots = 5;
    XInputGetStateFn XGetStateOrig[XInputSlots]{}, XGetStateExOrig[XInputSlots]{};
    XInputGetCapsFn XGetCapsOrig[XInputSlots]{};
    bool XInputHooked[XInputSlots]{};
    template <int N> DWORD WINAPI XGetStateDetour(DWORD User, void* State) { return InputRole == 1 ? ERROR_DEVICE_NOT_CONNECTED : XGetStateOrig[N](User, State); }
    template <int N> DWORD WINAPI XGetStateExDetour(DWORD User, void* State) { return InputRole == 1 ? ERROR_DEVICE_NOT_CONNECTED : XGetStateExOrig[N](User, State); }
    template <int N> DWORD WINAPI XGetCapsDetour(DWORD User, DWORD Flags, void* Caps) { return InputRole == 1 ? ERROR_DEVICE_NOT_CONNECTED : XGetCapsOrig[N](User, Flags, Caps); }
    void XInputHook(void* Target, void* Detour, void** Original) {
        if (Target && MH_CreateHook(Target, Detour, Original) == MH_OK) MH_EnableHook(Target);
    }
    template <int N> void HookXInputModule(const wchar_t* Dll, bool HasGetStateEx) {
        if (XInputHooked[N]) return;
        const HMODULE M = GetModuleHandleW(Dll); if (!M) return; // not loaded (yet)
        XInputHooked[N] = true;
        MH_Initialize(); // already initialized by the redirect guard is fine
        XInputHook((void*)GetProcAddress(M, "XInputGetState"), (void*)&XGetStateDetour<N>, (void**)&XGetStateOrig[N]);
        if (HasGetStateEx) XInputHook((void*)GetProcAddress(M, MAKEINTRESOURCEA(100)), (void*)&XGetStateExDetour<N>, (void**)&XGetStateExOrig[N]); // XInputGetStateEx (Guide button)
        XInputHook((void*)GetProcAddress(M, "XInputGetCapabilities"), (void*)&XGetCapsDetour<N>, (void**)&XGetCapsOrig[N]);
        char Line[96]; snprintf(Line, sizeof(Line), "input split: controller hooks on %ls", Dll); Log(Line);
    }
    void HookXInput() {
        HookXInputModule<0>(L"xinput1_4.dll", true);
        HookXInputModule<1>(L"xinput1_3.dll", true);
        HookXInputModule<2>(L"xinput9_1_0.dll", false);
        HookXInputModule<3>(L"xinput1_2.dll", false);
        HookXInputModule<4>(L"xinput1_1.dll", false);
    }
    // Runs on every message the game takes from its queue: a dropped message becomes WM_NULL.
    void FilterInput(MSG* M) {
        const LONG Role = InputRole; if (!Role || !M) return;
        const UINT Msg = M->message;
        if (Msg == WM_INPUT) {
            RAWINPUTHEADER Header{}; UINT Size = sizeof(Header);
            if (GetRawInputData((HRAWINPUT)M->lParam, RID_HEADER, &Header, &Size, sizeof(RAWINPUTHEADER)) == (UINT)-1) return;
            const bool Pad = Header.dwType == RIM_TYPEHID;
            if ((Role == 1 && Pad) || (Role == 2 && !Pad)) M->message = WM_NULL;
            return;
        }
        if (Role == 2 && ((Msg >= WM_KEYFIRST && Msg <= WM_KEYLAST) || (Msg >= WM_MOUSEFIRST && Msg <= WM_MOUSELAST))) M->message = WM_NULL;
    }

    // ---- Sound stays on with "Visualize Sound Effects" (every season) ------------------------------------
    // The game's hearing-accessibility code mutes all game audio while Visualize Sound Effects is on, unless
    // FortRuntimeOptions.bDisableSpatializationInsteadOfMutingWhenHearingAccessibilityEnabled is set (Epic turned
    // that on later by hotfix; then the option only drops 3D positioning and sound keeps playing). The flag is a
    // Config property on the runtime options default object, which the game reads each time it applies the
    // setting, so it is set here and set again every few seconds (a hotfix reload could clear it). The backend's
    // DefaultRuntimeOptions hotfix sets it too. Seasons without the property are logged with the related
    // property names found on FortRuntimeOptions, so the next step for them can be chosen from the log.
    volatile LONG AudioKeepDue = 1;
    void AudioKeepTick() {
        static int Stage = 0; // 0 = not looked yet, 1 = flag found, -1 = this season has no such flag
        static UObject* Options = nullptr; static int32 Off = -1; static uint8 Mask = 0;
        if (Stage < 0) return;
        if (Stage == 0) {
            auto Class = FindClass("FortRuntimeOptions");
            Options = Class ? Class->GetDefaultObj() : nullptr;
            if (!Options) return; // not loaded yet: try again on the next round
            auto Prop = Options->GetProperty("bDisableSpatializationInsteadOfMutingWhenHearingAccessibilityEnabled", 0x20000);
            if (!Prop) {
                Stage = -1;
                std::string Line = "sound: FortRuntimeOptions has no mute-instead flag in this season; related options:";
                if (VersionInfo.FortniteVersion < 12.10f)
                    for (const UStruct* S = (const UStruct*)Class; S; S = S->GetSuper()) {
                        int Count = 0;
                        for (const UField* F = S->GetChildren(); F && Count < 2000; F = F->GetNext(), ++Count) {
                            auto N = F->GetName().ToString(); std::string Low(N.c_str());
                            for (auto& C : Low) C = char(tolower((unsigned char)C));
                            if (Low.find("hearing") != std::string::npos || Low.find("sound") != std::string::npos || Low.find("audio") != std::string::npos
                                || Low.find("mute") != std::string::npos || Low.find("spatial") != std::string::npos) { Line += " "; Line += N.c_str(); }
                        }
                    }
                Log(Line.c_str());
                return;
            }
            Off = int32(*(const uint32*)((const uint8*)Prop + Offsets::Offset_Internal)); Mask = Prop->GetFieldMask();
            if (Off <= 0 || !Mask) { Stage = -1; Log("sound: mute-instead flag has no usable offset; left alone"); return; }
            Stage = 1;
        }
        auto& Byte = *((uint8*)Options + Off);
        if ((Byte & Mask) != Mask) {
            static int Told = 0;
            Byte |= Mask;
            if (Told++ < 3) { char Line[160]; snprintf(Line, sizeof(Line), "sound: Visualize Sound Effects keeps game audio on (runtime option set, Fortnite %.2f)", double(VersionInfo.FortniteVersion)); Log(Line); }
        }
    }

    // ---- In-game console, every season ------------------------------------------------------------------------
    // Season X gets its console from console.dll + SyndicateConsoleRecovery.dll (10.40 only). Every other season gets
    // the same thing here: the engine's own UConsole is created on the game viewport (shipping Fortnite never makes
    // one) and pointed at the local player, and Tilde is added to the console keys if the game's input settings
    // lack it. Press ~ (the key left of 1) once for the command line, twice for the full console. Nothing here hooks
    // the game; it only sets objects the engine already uses. console-off.txt in the ProjectTilted folder turns it off.
    volatile LONG ConsoleDue = 0; // 1 = run on the next ConsoleMessage (posted once a second), 0 = done, -1 = stopped
    bool SeasonXConsoleLoaded() {
        return std::fabs(VersionInfo.FortniteVersion - 10.40) < 0.001 // the launcher loads the 10.40 modules ~30 s after this one
            || GetModuleHandleW(L"SyndicateConsoleRecovery.dll") || GetModuleHandleW(L"console.dll");
    }
    // The lobby itself, not sign-in: a live AthenaTopBar that was already there at the previous check (a second ago).
    // Read-only. Each user keeps its own watch, so the STORE tab's check (StoreLobbyTopBar) keeps its own timing too.
    struct LobbyWatch {
        const UObject* Last = nullptr; int32 LastIndex = -1;
        bool Up() {
            // Season 6 and later: the native AthenaTopBar. Seasons 4 and 5 have no such class; their lobby's top bar is
            // the TopBar_C widget (5.10 widget list), so the renamed tiles and the console waited for ever there.
            static const UClass* TopBar = nullptr;
            if (!TopBar) TopBar = FindClass("AthenaTopBar");
            if (!TopBar) TopBar = FindClass("TopBar_C");
            if (!TopBar) return false;
            if (Last && TUObjectArray::GetObjectByIndex(LastIndex) == Last && StoreLive(Last) && Last->IsA(TopBar)) return true;
            Last = StoreFindLiveOf(TopBar); LastIndex = Last ? Last->Index : -1;
            return false;
        }
    };
    bool ConsoleLobbyUp() { static LobbyWatch Watch; return Watch.Up(); }
    // Past sign-in in this run of the game, for 5 seconds. The lobby map and its top bar are already there on the
    // sign-in screen, so they cannot tell sign-in from the lobby: on 8.50 the console was created a second before
    // sign-in finished, and the game stopped on an empty "Text Block" screen with no game mode screen. The game asks
    // for its athena profile only once it is in the lobby, and the backend then writes lobby-signed-in.txt in the
    // ProjectTilted folder (Utils/syndicateLobbySignal.js); it counts when it is newer than this process. No file (a
    // backend on another PC): never, so the console waits for the first match and the tiles keep their names.
    bool SignedInLobby() {
        static ULONGLONG SignedAt = 0, NextCheck = 0;
        const ULONGLONG Now = GetTickCount64();
        if (SignedAt) return Now - SignedAt >= 5000;
        if (Now < NextCheck) return false;
        NextCheck = Now + 1000;
        auto File = DataFile(L"lobby-signed-in.txt");
        WIN32_FILE_ATTRIBUTE_DATA Data{};
        if (File.empty() || !GetFileAttributesExW(File.c_str(), GetFileExInfoStandard, &Data)) return false;
        FILETIME Created{}, Exited{}, Kernel{}, User{};
        if (!GetProcessTimes(GetCurrentProcess(), &Created, &Exited, &Kernel, &User)) return false;
        if (CompareFileTime(&Data.ftLastWriteTime, &Created) <= 0) return false;
        SignedAt = Now;
        Log("lobby: signed in (the game asked for its athena profile)");
        return false;
    }
    struct ConsoleKey { FName KeyName; void* Details[2]; }; // FKey: FName + TSharedPtr<FKeyDetails>, 0x18 bytes on every UE4 build
    void ConsoleTick() {
        static int State = 0; // 0 = working, -1 = stopped (logged why)
        if (State < 0) return;
        if (SeasonXConsoleLoaded()) { State = -1; Log("console: Season X has its own console (console.dll + SyndicateConsoleRecovery.dll); not touching it"); return; }
        auto Engine = UEngine::GetEngine();
        auto View = Engine ? Engine->GameViewport : nullptr;
        if (!View) return; // engine still starting
        auto World = UWorld::GetWorld();
        auto Instance = World ? World->OwningGameInstance : nullptr;
        ULocalPlayer* Player = Instance && Instance->LocalPlayers.Num() > 0 ? Instance->LocalPlayers[0] : nullptr;
        if (!Player) return;
        static bool Told = false;
        auto Console = View->ViewportConsole;
        if (!Console) {
            static WorldSettle Settle; if (!WorldSettled(Settle, 3000)) return; // not while a map is still loading
            // Never during sign-in. Creating the console on the sign-in screen (the lobby map is already loaded there)
            // stopped Seasons 1 to 9 after sign-in on an empty "Text Block" screen: the game never moved on to the game
            // mode screen. The top bar is already there during sign-in too (8.50 broke that way), so in the lobby map it
            // also waits until the backend saw the game ask for its athena profile (SignedInLobby); without that it gets
            // its console in the first match instead.
            if (StoreObjectName(ViewportWorld()).find("Frontend") != std::string::npos && (!SignedInLobby() || !ConsoleLobbyUp())) return;
            const UClass* Class = Engine->ConsoleClass;
            if (!Class) Class = FindClass("Console");
            if (!Class || !FindLibFunction("GameplayStatics", "SpawnObject")) { State = -1; Log("console: this build has no console class or SpawnObject; console off"); return; }
            // GameplayStatics' default object may not be there yet this early: try again next second (two minutes at most).
            static int Waits = 0;
            if (!LibSpawnReady()) { if (++Waits == 1) Log("console: waiting for the game to finish loading"); if (Waits > 120) { State = -1; Log("console: the game never got ready; console off"); } return; }
            Console = LibSpawnObject(Class, View);
            if (!Console) { State = -1; Log("console: could not create the console; console off"); return; }
            View->ViewportConsole = Console;
        }
        static int32 TargetOff = -2;
        if (TargetOff == -2) TargetOff = int32(Console->GetOffset("ConsoleTargetPlayer"));
        if (TargetOff >= 0 && *(ULocalPlayer**)((uint8*)Console + TargetOff) != Player) *(ULocalPlayer**)((uint8*)Console + TargetOff) = Player;
        static bool KeysDone = false;
        if (!KeysDone) {
            KeysDone = true;
            const UClass* InputClass = FindClass("InputSettings");
            UObject* Input = InputClass ? InputClass->GetDefaultObj() : nullptr;
            const int32 KeysOff = Input ? int32(Input->GetOffset("ConsoleKeys")) : -1;
            if (KeysOff < 0) Log("console: no ConsoleKeys in this build's input settings; using the game's own keys");
            else {
                auto& Keys = *(TArray<ConsoleKey>*)((uint8*)Input + KeysOff);
                bool HasTilde = false;
                for (int32 i = 0; i < Keys.Num(); ++i) if (Keys[i].KeyName.ToString() == "Tilde") { HasTilde = true; break; }
                if (HasTilde) Log("console: Tilde is already a console key");
                else if (!Offsets::FNameConstructor || !Offsets::Realloc) Log("console: cannot add Tilde on this build (name or memory function not found)");
                else { ConsoleKey Key{}; Key.KeyName = FName(L"Tilde"); Keys.Add(Key); Log("console: added Tilde to the console keys"); }
            }
        }
        if (!Told) { Told = true; char Line[128]; snprintf(Line, sizeof(Line), "console: in-game console ready (Fortnite %.2f); press ~ to open it", double(VersionInfo.FortniteVersion)); Log(Line); }
    }

    // ---- Lobby tile names: the remade modes (Seasons 4 and 5) and the live event (every season) ----------------
    // Sniper Shootout, Solid Gold, Blitz and Close Encounters are not in the 4.5 and 5.10 game files. Their lobby tiles
    // borrow a playlist the season has but Syndicate does not otherwise use (backend STAND_IN in
    // Utils/syndicateSeasonModes.js), and the match server remakes the mode (Erbium SyndicateRemade). Once the lobby is
    // up, this renames the borrowed playlists, so their tiles, the mode screen and the lobby's mode button read the
    // mode's own name: UIDisplayName and UIDescription get new texts made by KismetTextLibrary.Conv_StringToText (the
    // only game call). Once per game.
    // A live event's tile (launcher Settings > Match & bots > Live event): while its lobby is open, lobby-names.txt in
    // the ProjectTilted folder (backend writeLobbyNames, Utils/syndicateLiveEvent.js) has "Playlist_X=Name|About"
    // lines, so the event's tile reads "The End" instead of "Solo"; otherwise the file is empty. Read again whenever
    // it changes and on every return to the lobby. A playlist the file stops naming gets its own texts back (kept
    // from before its first rename). remade-names-off.txt in the ProjectTilted folder turns all of this off.
    volatile LONG RenameDue = 0; // 1 = run on the next RenameMessage, 0 = waiting, -1 = stopped (an error)
    struct RemadeName { const char* Playlist; const wchar_t* Name; const wchar_t* About; };
    const std::vector<RemadeName>& RemadeNames() {
        static const std::vector<RemadeName> Season4 = {
            { "Playlist_HighExplosives_Solo", L"Sniper Shootout", L"Sniper rifles only." },
            { "Playlist_Taxes_Solo", L"Solid Gold", L"Every weapon is the best version there is." },
            { "Playlist_FlyExplosives_Solo", L"Blitz", L"A fast storm and short matches." },
            { "Playlist_FlyExplosives_Duos", L"Close Encounters", L"Shotguns only. Get up close." } };
        static const std::vector<RemadeName> Season5 = {
            { "Playlist_Fortnite_B_Solo", L"Sniper Shootout", L"Sniper rifles only." },
            { "Playlist_Comp_Solo", L"Solid Gold", L"Every weapon is the best version there is." },
            { "Playlist_FlyExplosives_Solo", L"Blitz", L"A fast storm and short matches." },
            { "Playlist_FlyExplosives_Duos", L"Close Encounters", L"Shotguns only. Get up close." } };
        static const std::vector<RemadeName> None;
        const double V = VersionInfo.FortniteVersion;
        return V > 4.4 && V < 4.6 ? Season4 : V > 5.0 && V < 5.2 ? Season5 : None;
    }
    // A new FText for Text, in Out (0x18 bytes, FText's size on these builds). The text belongs to whoever gets Out.
    // RemadeTextWhy says why the last one could not be made (for the log).
    const char* RemadeTextWhy = "";
    bool RemadeText(const wchar_t* Text, uint8* Out) {
        static LibFunction Fn; if (!Fn) Fn = FindLibFunction("KismetTextLibrary", "Conv_StringToText");
        if (!Fn) { RemadeTextWhy = "KismetTextLibrary.Conv_StringToText not found"; return false; }
        static int32 InOff = -2, RetOff = -1; static uint32 Size = 0;
        if (InOff == -2) {
            InOff = -1; auto P = Fn.Fn->GetParamsNamed(); Size = uint32(P.Size);
            for (auto& M : P.NameOffsetMap) { if (M.Name == "InString") InOff = int32(M.Offset); else if (M.Name == "ReturnValue") RetOff = int32(M.Offset); }
            char Line[160]; snprintf(Line, sizeof(Line), "lobby tiles: Conv_StringToText InString @%d, ReturnValue @%d, %u bytes", InOff, RetOff, Size); Log(Line);
        }
        if (InOff < 0 || RetOff < 0 || Size > 128 || uint32(RetOff) + 0x18 > Size) { RemadeTextWhy = "unexpected Conv_StringToText parameters"; return false; }
        alignas(16) uint8 Buf[128]{};
        struct RawString { const wchar_t* Data; int32 Num; int32 Max; } Str{ Text, int32(wcslen(Text) + 1), int32(wcslen(Text) + 1) };
        memcpy(Buf + InOff, &Str, sizeof(Str));
        if (!Fn.Call(Buf)) { RemadeTextWhy = "KismetTextLibrary's default object not found"; return false; }
        memcpy(Out, Buf + RetOff, 0x18);
        if (*(void**)Out == nullptr) { RemadeTextWhy = "Conv_StringToText gave an empty text"; return false; }
        RemadeTextWhy = "";
        return true;
    }
    // Season 4's second lobby row: its PlaylistOverrides have no row, so the mode screen puts a playlist in the
    // limited-time row by the playlist's own bLimitedTimeMode. lobby-rows-4.5.txt in the ProjectTilted folder (the
    // backend writes it from the launcher's lobby layout, syndicateLegacy111Lobby.js) has "Playlist_X=1" for the
    // second row and "Playlist_X=0" for the first.
    std::vector<std::pair<std::string, bool>> LobbyRowsFile() {
        std::vector<std::pair<std::string, bool>> Out;
        const double V = VersionInfo.FortniteVersion;
        if (!(V > 4.4 && V < 4.6)) return Out;
        auto File = DataFile(L"lobby-rows-4.5.txt"); FILE* In = nullptr;
        if (File.empty() || _wfopen_s(&In, File.c_str(), L"r") != 0 || !In) return Out;
        char Line[160];
        while (fgets(Line, sizeof(Line), In)) {
            std::string S = Line; while (!S.empty() && (S.back() == '\n' || S.back() == '\r' || S.back() == ' ')) S.pop_back();
            const size_t Eq = S.find('='); if (Eq == std::string::npos || Eq == 0) continue;
            Out.emplace_back(S.substr(0, Eq), S.substr(Eq + 1) == "1");
        }
        fclose(In);
        return Out;
    }
    // lobby-names.txt's write time and size (0: no file), so a change is seen without reading it.
    ULONGLONG LobbyNamesStamp() {
        auto File = DataFile(L"lobby-names.txt");
        WIN32_FILE_ATTRIBUTE_DATA Data{};
        if (File.empty() || !GetFileAttributesExW(File.c_str(), GetFileExInfoStandard, &Data)) return 0;
        return ((ULONGLONG(Data.ftLastWriteTime.dwHighDateTime) << 32) | Data.ftLastWriteTime.dwLowDateTime) + Data.nFileSizeLow + 1;
    }
    struct LobbyName { std::string Playlist; std::wstring Name, About; };
    std::wstring LobbyNameText(const std::string& Utf8) {
        if (Utf8.empty()) return std::wstring();
        const int Size = MultiByteToWideChar(CP_UTF8, 0, Utf8.data(), int(Utf8.size()), nullptr, 0);
        std::wstring Out(size_t(Size > 0 ? Size : 0), L'\0');
        if (Size > 0) MultiByteToWideChar(CP_UTF8, 0, Utf8.data(), int(Utf8.size()), &Out[0], Size);
        return Out;
    }
    std::vector<LobbyName> LobbyNamesFile() {
        std::vector<LobbyName> Out;
        auto File = DataFile(L"lobby-names.txt"); FILE* In = nullptr;
        if (File.empty() || _wfopen_s(&In, File.c_str(), L"rb") != 0 || !In) return Out;
        char Line[512];
        while (fgets(Line, sizeof(Line), In) && Out.size() < 16) {
            std::string S = Line; while (!S.empty() && (S.back() == '\n' || S.back() == '\r' || S.back() == ' ')) S.pop_back();
            if (S.size() >= 3 && (unsigned char)S[0] == 0xEF && (unsigned char)S[1] == 0xBB && (unsigned char)S[2] == 0xBF) S.erase(0, 3);
            const size_t Eq = S.find('='); if (Eq == std::string::npos || Eq == 0) continue;
            const size_t Bar = S.find('|', Eq + 1);
            LobbyName N; N.Playlist = S.substr(0, Eq);
            N.Name = LobbyNameText(S.substr(Eq + 1, Bar == std::string::npos ? std::string::npos : Bar - Eq - 1));
            if (Bar != std::string::npos) N.About = LobbyNameText(S.substr(Bar + 1));
            if (N.Name.empty() || N.Playlist.find_first_of(" \t") != std::string::npos) continue;
            Out.push_back(std::move(N));
        }
        fclose(In);
        return Out;
    }
    // A playlist lobby-names.txt renamed, with its own texts (FText, 0x18 bytes) from before, to put back.
    struct LobbyRenamed { const UObject* Obj = nullptr; int32 Index = -1; uint32 NameOff = uint32(-1), AboutOff = uint32(-1); uint8 Name[0x18]{}, About[0x18]{}; };
    std::unordered_map<std::string, LobbyRenamed> LobbyRenames;
    bool LobbyRenamedLive(const LobbyRenamed& R) {
        return R.Obj && R.Index >= 0 && TUObjectArray::GetObjectByIndex(R.Index) == R.Obj && StoreSafeClass((UObject*)R.Obj);
    }
    void RemadeNamesTick() {
        static bool RemadeDone = false; // the remade modes and Season 4's rows: once per game
        static ULONGLONG NamesStamp = ~0ull; static const UObject* NamesWorld = nullptr; static bool NamesListed = false;
        const auto& Names = RemadeNames();
        if (Names.empty()) RemadeDone = true;
        const ULONGLONG Stamp = LobbyNamesStamp();
        const UObject* World = ViewportWorld();
        const bool NamesDue = Stamp != NamesStamp || (World != NamesWorld && (NamesListed || !LobbyRenames.empty()));
        if (RemadeDone && !NamesDue) return; // nothing new: a file check once a second
        static WorldSettle Settle; if (!WorldSettled(Settle, 3000)) return; // not while a map is still loading
        static LobbyWatch Lobby;
        if (StoreObjectName(World).find("Frontend") == std::string::npos || !SignedInLobby() || !Lobby.Up()) return; // the lobby, not sign-in
        std::vector<LobbyName> Listed;
        if (NamesDue) {
            NamesStamp = Stamp; NamesWorld = World;
            if (Stamp) Listed = LobbyNamesFile();
            NamesListed = !Listed.empty();
            if (Listed.empty() && LobbyRenames.empty() && RemadeDone) return; // no file, or an empty one, and nothing to put back
        }
        const UClass* PlaylistClass = FindClass("FortPlaylistAthena");
        if (!PlaylistClass) { RemadeDone = true; LobbyRenames.clear(); Log("lobby tiles: no playlist class in this build; tiles keep their own names"); return; }
        const auto Rows = RemadeDone ? std::vector<std::pair<std::string, bool>>() : LobbyRowsFile();
        std::unordered_map<std::string, UObject*> Found; // the playlists wanted (nullptr until found)
        if (!RemadeDone) { for (auto& R : Names) Found[R.Playlist] = nullptr; for (auto& R : Rows) Found[R.first] = nullptr; }
        for (auto& L : Listed) Found[L.Playlist] = nullptr;
        const int N = TUObjectArray::Num();
        for (int i = 0; i < N; ++i) {
            UObject* Obj = (UObject*)TUObjectArray::GetObjectByIndex(i);
            if (!Obj || (Obj->ObjectFlags & 0x10) || !StoreSafeClass(Obj) || !Obj->IsA(PlaylistClass)) continue;
            auto It = Found.find(Obj->Name.ToString().c_str());
            if (It != Found.end()) It->second = Obj;
        }
        const auto Get = [&](const std::string& Name) -> UObject* { auto It = Found.find(Name); return It == Found.end() ? nullptr : It->second; };
        if (!RemadeDone) {
            RemadeDone = true;
            if (!Rows.empty()) {
                int Set = 0, Missing = 0;
                for (auto& R : Rows) {
                    UObject* Playlist = Get(R.first);
                    if (!Playlist) { ++Missing; continue; }
                    const uint32 Off = Playlist->GetOffset("bLimitedTimeMode");
                    auto Prop = Playlist->GetProperty("bLimitedTimeMode");
                    if (Off == uint32(-1) || !Prop) continue;
                    const uint8 Mask = Prop->GetFieldMask() ? Prop->GetFieldMask() : 0xFF;
                    uint8& Byte = *((uint8*)Playlist + Off);
                    Byte = R.second ? uint8(Byte | Mask) : uint8(Byte & ~Mask);
                    ++Set;
                }
                char Line[160]; snprintf(Line, sizeof(Line), "lobby rows: %d Season 4 playlists placed (second row = limited time), %d not loaded", Set, Missing); Log(Line);
            }
            for (auto& R : Names) {
                UObject* Playlist = Get(R.Playlist);
                char Line[200];
                if (!Playlist) { snprintf(Line, sizeof(Line), "remade modes: %s is not loaded; its tile keeps its own name", R.Playlist); Log(Line); continue; }
                const uint32 NameOff = Playlist->GetOffset("UIDisplayName"), AboutOff = Playlist->GetOffset("UIDescription");
                uint8 Text[0x18];
                const bool Named = NameOff != uint32(-1) && RemadeText(R.Name, Text);
                if (Named) memcpy((uint8*)Playlist + NameOff, Text, sizeof(Text));
                if (AboutOff != uint32(-1) && RemadeText(R.About, Text)) memcpy((uint8*)Playlist + AboutOff, Text, sizeof(Text));
                snprintf(Line, sizeof(Line), "remade modes: %s %s %ls%s%s", R.Playlist, Named ? "now reads" : "could not be renamed to", R.Name,
                Named ? "" : " - ", Named ? "" : (NameOff == uint32(-1) ? "the playlist has no UIDisplayName" : RemadeTextWhy));
                Log(Line);
            }
        }
        if (!NamesDue) return;
        // Playlists the file no longer names (or that are gone) get their own texts back.
        for (auto It = LobbyRenames.begin(); It != LobbyRenames.end();) {
            bool Still = false; for (auto& L : Listed) if (L.Playlist == It->first) Still = true;
            const bool Live = LobbyRenamedLive(It->second);
            if (Still && Live) { ++It; continue; }
            if (Live) {
                uint8* Base = (uint8*)It->second.Obj;
                if (It->second.NameOff != uint32(-1)) memcpy(Base + It->second.NameOff, It->second.Name, 0x18);
                if (It->second.AboutOff != uint32(-1)) memcpy(Base + It->second.AboutOff, It->second.About, 0x18);
                char Line[160]; snprintf(Line, sizeof(Line), "lobby tiles: %s has its own name again", It->first.c_str()); Log(Line);
            }
            It = LobbyRenames.erase(It);
        }
        for (auto& L : Listed) {
            UObject* Playlist = Get(L.Playlist);
            char Line[240];
            if (!Playlist) { snprintf(Line, sizeof(Line), "lobby tiles: %s is not loaded; its tile keeps its own name", L.Playlist.c_str()); Log(Line); continue; }
            auto& Saved = LobbyRenames[L.Playlist];
            if (Saved.Obj != Playlist) { // the first rename of this playlist: keep its own texts
                Saved = LobbyRenamed{}; Saved.Obj = Playlist; Saved.Index = Playlist->Index;
                Saved.NameOff = Playlist->GetOffset("UIDisplayName"); Saved.AboutOff = Playlist->GetOffset("UIDescription");
                if (Saved.NameOff != uint32(-1)) memcpy(Saved.Name, (uint8*)Playlist + Saved.NameOff, 0x18);
                if (Saved.AboutOff != uint32(-1)) memcpy(Saved.About, (uint8*)Playlist + Saved.AboutOff, 0x18);
            }
            uint8 Text[0x18];
            const bool Named = Saved.NameOff != uint32(-1) && RemadeText(L.Name.c_str(), Text);
            if (Named) memcpy((uint8*)Playlist + Saved.NameOff, Text, sizeof(Text));
            if (!L.About.empty() && Saved.AboutOff != uint32(-1) && RemadeText(L.About.c_str(), Text)) memcpy((uint8*)Playlist + Saved.AboutOff, Text, sizeof(Text));
            snprintf(Line, sizeof(Line), "lobby tiles: %s %s %ls%s%s", L.Playlist.c_str(), Named ? "now reads" : "could not be renamed to", L.Name.c_str(),
                Named ? "" : " - ", Named ? "" : (Saved.NameOff == uint32(-1) ? "the playlist has no UIDisplayName" : RemadeTextWhy));
            Log(Line);
        }
    }

    // ---- V-Bucks checkout (every season) -------------------------------------------------------------------------
    // The STORE tab sells V-Bucks packs (backend: syndicateVbucksStore.js). Buying one makes the game open Epic's
    // checkout in its in-game browser (the PurchaseFlow plugin, Chromium Embedded Framework in libcef.dll). Epic's
    // real store must never open, so that browser is pointed at Syndicate's own checkout page instead
    // (http://127.0.0.1:3551/syndicate/checkout, backend Routes/syndicateCheckout.js): nothing to fill in, nothing
    // is paid, Confirm adds the V-Bucks and hands the game its receipt through the page's purchase bridge.
    // The game creates the browser with libcef's cef_browser_host_create_browser_sync (libcef.dll is delay-loaded,
    // so the hook goes in once it is loaded). A page that names an offer ("offers=", a Syndicate V-Bucks pack) or an
    // Epic store purchase is replaced; nothing else is touched. A build that sends the purchase to an outside browser
    // or the Epic Games Launcher (ShellExecute) gets the same page in the default browser. The first pages are written
    // to syndicate-client.log. checkout-hook-off.txt turns this off.
    struct CefStringUtf16 { wchar_t* Str; size_t Length; void (*Dtor)(wchar_t*); }; // cef_string_t on Windows
    using CefCreateBrowserFn = void* (*)(const void*, void*, const CefStringUtf16*, const void*, void*, void*); // url is the 3rd argument in every CEF 3 version
    CefCreateBrowserFn CefCreateSyncOriginal = nullptr, CefCreateAsyncOriginal = nullptr;
    using ShellExecuteWFn = HINSTANCE (WINAPI*)(HWND, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR, INT);
    using ShellExecuteExWFn = BOOL (WINAPI*)(SHELLEXECUTEINFOW*);
    ShellExecuteWFn ShellExecuteWOriginal = nullptr;
    ShellExecuteExWFn ShellExecuteExWOriginal = nullptr;
    volatile LONG CheckoutLines = 0;

    std::string CheckoutUtf8(const wchar_t* Text, size_t Length) {
        if (!Text || !Length) return std::string();
        const int Size = WideCharToMultiByte(CP_UTF8, 0, Text, int(Length), nullptr, 0, nullptr, nullptr);
        std::string Out(size_t(Size > 0 ? Size : 0), '\0');
        if (Size > 0) WideCharToMultiByte(CP_UTF8, 0, Text, int(Length), &Out[0], Size, nullptr, nullptr);
        return Out;
    }
    bool CheckoutIsPurchase(const std::wstring& Url) {
        std::wstring Low = Url; for (auto& C : Low) C = wchar_t(towlower(C));
        const auto Has = [&](const wchar_t* Part) { return Low.find(Part) != std::wstring::npos; };
        if (Has(L"/syndicate/checkout")) return false;
        return Has(L"offers=") || Has(L"offers%3d") || Has(L"app-syndicatevbucks") || Has(L"app-syndicatebundle") || Has(L"com.epicgames.launcher://store")
            || (Has(L"purchase") && (Has(L"epicgames.com") || Has(L"unrealengine.com")));
    }
    std::wstring CheckoutUrlFor(const std::wstring& Original) {
        static const char Hex[] = "0123456789ABCDEF";
        std::wstring Out = L"http://127.0.0.1:3551/syndicate/checkout?from=";
        for (unsigned char C : CheckoutUtf8(Original.c_str(), Original.size())) {
            if (isalnum(C) || C == '-' || C == '_' || C == '.' || C == '~') Out += wchar_t(C);
            else { Out += L'%'; Out += wchar_t(Hex[C >> 4]); Out += wchar_t(Hex[C & 15]); }
        }
        return Out;
    }
    void CheckoutLog(const char* Where, const std::wstring& Url, bool Replaced) {
        if (InterlockedIncrement(&CheckoutLines) > 30) return;
        std::string Line = std::string("checkout: ") + Where + (Replaced ? " purchase page sent to the Syndicate checkout: " : " opens ") + CheckoutUtf8(Url.c_str(), Url.size()).substr(0, 300);
        LogLine(Line.c_str()); // not counted against Log's limit: a purchase comes late in a session
    }
    // The URL the game wants, or a replacement when it is a purchase page. False: leave the call alone.
    bool CheckoutReplace(const char* Where, const wchar_t* Text, size_t Length, std::wstring& Out) {
        if (!Text || !Length || Length > 16384) return false;
        std::wstring Url(Text, Length);
        const bool Purchase = CheckoutIsPurchase(Url);
        CheckoutLog(Where, Url, Purchase);
        if (Purchase) Out = CheckoutUrlFor(Url);
        return Purchase;
    }
    void* CefCreateBrowser(CefCreateBrowserFn Original, const void* Info, void* Client, const CefStringUtf16* Url, const void* Settings, void* A5, void* A6) {
        std::wstring New;
        if (Url && CheckoutReplace("in-game browser", Url->Str, Url->Length, New)) {
            CefStringUtf16 Replacement{ &New[0], New.size(), nullptr }; // CEF copies the string
            return Original(Info, Client, &Replacement, Settings, A5, A6);
        }
        return Original(Info, Client, Url, Settings, A5, A6);
    }
    void* CefCreateSyncDetour(const void* Info, void* Client, const CefStringUtf16* Url, const void* Settings, void* A5, void* A6) { return CefCreateBrowser(CefCreateSyncOriginal, Info, Client, Url, Settings, A5, A6); }
    void* CefCreateAsyncDetour(const void* Info, void* Client, const CefStringUtf16* Url, const void* Settings, void* A5, void* A6) { return CefCreateBrowser(CefCreateAsyncOriginal, Info, Client, Url, Settings, A5, A6); }
    HINSTANCE WINAPI ShellExecuteWDetour(HWND Window, LPCWSTR Verb, LPCWSTR File, LPCWSTR Params, LPCWSTR Dir, INT Show) {
        std::wstring New;
        if ((File && CheckoutReplace("ShellExecute", File, wcslen(File), New)) || (Params && CheckoutReplace("ShellExecute (arguments)", Params, wcslen(Params), New)))
            return ShellExecuteWOriginal(Window, L"open", New.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        return ShellExecuteWOriginal(Window, Verb, File, Params, Dir, Show);
    }
    BOOL WINAPI ShellExecuteExWDetour(SHELLEXECUTEINFOW* Info) {
        std::wstring New;
        if (Info && ((Info->lpFile && CheckoutReplace("ShellExecuteEx", Info->lpFile, wcslen(Info->lpFile), New))
            || (Info->lpParameters && CheckoutReplace("ShellExecuteEx (arguments)", Info->lpParameters, wcslen(Info->lpParameters), New)))) {
            SHELLEXECUTEINFOW Copy = *Info;
            Copy.lpVerb = L"open"; Copy.lpFile = New.c_str(); Copy.lpParameters = nullptr; Copy.lpDirectory = nullptr; Copy.nShow = SW_SHOWNORMAL;
            Copy.fMask &= ~(SEE_MASK_INVOKEIDLIST | SEE_MASK_IDLIST | SEE_MASK_CLASSNAME | SEE_MASK_CLASSKEY);
            const BOOL Result = ShellExecuteExWOriginal(&Copy);
            Info->hInstApp = Copy.hInstApp; if (Info->fMask & SEE_MASK_NOCLOSEPROCESS) Info->hProcess = Copy.hProcess;
            return Result;
        }
        return ShellExecuteExWOriginal(Info);
    }
    bool CheckoutHook(const wchar_t* Module, const char* Name, void* Detour, void** Original) {
        void* Target = nullptr;
        const MH_STATUS Made = MH_CreateHookApiEx(Module, Name, Detour, Original, &Target);
        const MH_STATUS On = Made == MH_OK ? MH_EnableHook(Target) : Made;
        char Line[160]; snprintf(Line, sizeof(Line), "checkout: %s hook %s (create %d, enable %d)", Name, On == MH_OK ? "on" : "not set", int(Made), int(On)); Log(Line);
        return On == MH_OK;
    }
    // Background thread, once a second: the shell hooks at once, the browser hooks when libcef.dll is loaded.
    void CheckoutHooksTick() {
        static bool ShellDone = false, CefDone = false, Off = false;
        if (Off || (ShellDone && CefDone)) return;
        if (FlagFile(L"checkout-hook-off.txt")) { Off = true; Log("checkout: off (checkout-hook-off.txt)"); return; }
        MH_Initialize(); // already initialized by the redirect guard is fine
        if (!ShellDone) {
            ShellDone = true;
            CheckoutHook(L"shell32.dll", "ShellExecuteW", (void*)&ShellExecuteWDetour, (void**)&ShellExecuteWOriginal);
            CheckoutHook(L"shell32.dll", "ShellExecuteExW", (void*)&ShellExecuteExWDetour, (void**)&ShellExecuteExWOriginal);
        }
        if (!CefDone && GetModuleHandleW(L"libcef.dll")) {
            CefDone = true;
            const bool Sync = CheckoutHook(L"libcef.dll", "cef_browser_host_create_browser_sync", (void*)&CefCreateSyncDetour, (void**)&CefCreateSyncOriginal);
            const bool Async = CheckoutHook(L"libcef.dll", "cef_browser_host_create_browser", (void*)&CefCreateAsyncDetour, (void**)&CefCreateAsyncOriginal);
            if (!Sync && !Async) Log("checkout: the in-game browser could not be redirected; V-Bucks packs cannot be bought in this session");
        }
    }

    // Separate from OnMessage: that function uses __try, which cannot share a function with a std::wstring.
    void CleanExit() {
        if (GetFileAttributesW(DataFile(L"clean-exit-off.txt").c_str()) != INVALID_FILE_ATTRIBUTES) return;
        Log("exit: game is closing; ending the process before the engine shutdown (avoids the exit crash)");
        TerminateProcess(GetCurrentProcess(), 0);
    }
    LRESULT CALLBACK OnMessage(int Code, WPARAM W, LPARAM L) {
        // Clean exit. Closing the game (Alt+F4, the window's X or the in-game Quit button) makes the engine post
        // WM_QUIT and then run its full shutdown, which crashed some old seasons (3.5: a call through a null
        // function pointer during teardown) and left the "Application Crash Detected" window behind. Settings
        // are saved when they are applied, not at exit, so the process ends here before that shutdown runs.
        // clean-exit-off.txt keeps the game's own shutdown.
        if (Code >= 0 && W == PM_REMOVE && reinterpret_cast<MSG*>(L)->message == WM_QUIT) CleanExit();
        if (Code >= 0 && !PartOff("input")) FilterInput(reinterpret_cast<MSG*>(L));
        if (Code >= 0 && W == PM_REMOVE && !PartOff("mouse")) MouseCoalesce::Filter(reinterpret_cast<MSG*>(L));
        // The console has its own message so the other mods' ticks keep running only while they are switched on.
        if (Code >= 0 && W == PM_REMOVE && reinterpret_cast<MSG*>(L)->message == RenameMessage && InterlockedCompareExchange(&RenameDue, 0, 1) == 1)
            { __try { RemadeNamesTick(); } __except (EXCEPTION_EXECUTE_HANDLER) { InterlockedExchange(&RenameDue, -1); Log("lobby tiles: stopped after an error; tiles keep the names they have"); } }
        if (Code >= 0 && W == PM_REMOVE && reinterpret_cast<MSG*>(L)->message == ConsoleMessage && InterlockedCompareExchange(&ConsoleDue, 0, 1) == 1)
            { __try { ConsoleTick(); } __except (EXCEPTION_EXECUTE_HANDLER) { InterlockedExchange(&ConsoleDue, -1); Log("console: stopped after an error"); } }
        if (Code >= 0 && W == PM_REMOVE && reinterpret_cast<MSG*>(L)->message == StoreTabMessage)
            { static bool Failed = false; if (!Failed) { __try { StoreTabTick(); } __except (EXCEPTION_EXECUTE_HANDLER) { Failed = true; Log("store tab: stopped after an error"); } } }
        if (Code >= 0 && W == PM_REMOVE && reinterpret_cast<MSG*>(L)->message == WidgetMessage)
            { static bool Failed = false; if (!Failed) { __try { WidgetListWrite(); } __except (EXCEPTION_EXECUTE_HANDLER) { Failed = true; Log("widgets: stopped after an error"); } }
              static bool ModesFailed = false;
              if (!ModesFailed) { __try { LobbyModesWrite(); } __except (EXCEPTION_EXECUTE_HANDLER) { ModesFailed = true; if (LmOut) { fclose(LmOut); LmOut = nullptr; } Log("lobby modes: stopped after an error (lobby-modes-<season>.txt has what was read before it)"); } } }
        if (Code >= 0 && W == PM_REMOVE && reinterpret_cast<MSG*>(L)->message == StwLobbyMessage)
            { static bool Failed = false; if (!Failed) { __try { StwLobbyTick(); } __except (EXCEPTION_EXECUTE_HANDLER) { Failed = true; Log("stw lobby: stopped after an error"); } } }
        if (Code >= 0 && W == PM_REMOVE && reinterpret_cast<MSG*>(L)->message == ApplyMessage) {
            if (StwWanted()) { __try { StwLockerTick(); } __except (EXCEPTION_EXECUTE_HANDLER) { StwLockerFailed(); } }
            if (LeanStage == 0) { __try { LeanRename(); } __except (EXCEPTION_EXECUTE_HANDLER) { LeanStage = -1; Log("lean: stopped after an error"); } }
            __try { Apply(); } __except (EXCEPTION_EXECUTE_HANDLER) {}
            if (InterlockedExchange(&AudioKeepDue, 0)) { __try { AudioKeepTick(); } __except (EXCEPTION_EXECUTE_HANDLER) {} }
            __try { TurboScan(); } __except (EXCEPTION_EXECUTE_HANDLER) { InBuildMode = 0; InEditTool = 0; }
            bool DevOk = false;
            __try { DevOk = DevWorldSettled(); } __except (EXCEPTION_EXECUTE_HANDLER) { DevOk = false; }
            if (SquadShared || DevOk) {
                // The squad list shows from the spawn island on (also in the bus, with no body): it only needs the
                // match world to have finished loading, not your character.
                bool Settled = DevOk; if (!Settled) { __try { Settled = SquadWorldReady(); } __except (EXCEPTION_EXECUTE_HANDLER) {} }
                if (Settled) {
                    // Season 8 and later: off. Season 8 crashed right after the squad bar code started touching the
                    // squad list and the bots' health (twice, as all squads were joining the match). Until it is shown
                    // to be safe there, those seasons keep the game's own squad bars.
                    if (SquadShared && SquadSeasonOk()) { __try { SquadHealthTick(); } __except (EXCEPTION_EXECUTE_HANDLER) {} }
                    if (SquadShared && SquadSeasonOk()) { __try { SquadRowsFastTick(); } __except (EXCEPTION_EXECUTE_HANDLER) {} }
                    if (SquadShared && Season4Squads()) { bool Ready = false; __try { Ready = Season4SquadsReady(); } __except (EXCEPTION_EXECUTE_HANDLER) {}
                        if (Ready) { __try { SquadPlayerStateTick(true); } __except (EXCEPTION_EXECUTE_HANDLER) {} } }
                    // Season 7 and later: no Syndicate squad-bar code touches the rows or player states (it crashed duos).
                }
            }
            __try { StretchTick(); } __except (EXCEPTION_EXECUTE_HANDLER) {}
            if (DevOk) {
                __try { DevCameraExport(); } __except (EXCEPTION_EXECUTE_HANDLER) {}
                __try { DevAimTick(); } __except (EXCEPTION_EXECUTE_HANDLER) {}
                __try { DevFlyTick(); } __except (EXCEPTION_EXECUTE_HANDLER) {}
                __try { DevFreeCamTick(); } __except (EXCEPTION_EXECUTE_HANDLER) {}
                __try { DevRecoilTick(); } __except (EXCEPTION_EXECUTE_HANDLER) {}
                __try { DevNoDropTick(UWorld::GetWorld()); } __except (EXCEPTION_EXECUTE_HANDLER) {}
            }
            if (StoreInjectActive) {
                __try { StoreInjectMaintain(); } __except (EXCEPTION_EXECUTE_HANDLER) { Log("store inject: crashed (caught)"); }
            }
        }
        return CallNextHookEx(MessageHook, Code, W, L);
    }
    BOOL CALLBACK FindGameWindow(HWND Window, LPARAM) {
        DWORD Pid = 0; GetWindowThreadProcessId(Window, &Pid);
        wchar_t Class[128]{}; GetClassNameW(Window, Class, 128);
        if (Pid == GetCurrentProcessId() && IsWindowVisible(Window) && wcsstr(Class, L"UnrealWindow")) { GameWindow = Window; return FALSE; }
        return TRUE;
    }
    DWORD WINAPI Start(void*) {
        Log("attached, waiting for the game window");
        for (int Attempt = 0; Attempt < 240 && !GameWindow; ++Attempt) { EnumWindows(FindGameWindow, 0); if (!GameWindow) Sleep(500); }
        if (!GameWindow) { Log("game window not found"); return 0; }
        if (!ClientOffWords.empty()) Log(("client-off.txt: not starting [" + ClientOffWords + "]").c_str());
        if (PartOff("sdk")) { Log("client-off.txt: sdk off, nothing else started"); return 0; }
        SDK::Init();
        Log("loaded (built " __DATE__ " " __TIME__ ")");
        if (!PartOff("edit")) if (auto Thread = CreateThread(nullptr, 0, EditLoop, nullptr, 0, nullptr)) CloseHandle(Thread);
        if (!PartOff("mousehook")) if (auto Thread = CreateThread(nullptr, 0, MouseHookLoop, nullptr, 0, nullptr)) CloseHandle(Thread); // physical left-button tracking for turbo build
        ULONGLONG NextRead = 0;
        for (;;) {
            if (!IsWindow(GameWindow)) {
                StwReleaseForExitSafe();
                if (MessageHook) { UnhookWindowsHookEx(MessageHook); MessageHook = nullptr; }
                GameWindow = nullptr; EnumWindows(FindGameWindow, 0);
                // No new game window: the game is closing. End it now, before the engine's shutdown (crashed 3.5 on
                // Alt+F4 with "Application Crash Detected"); 3.5 does not post WM_QUIT through the hook first. A game
                // that only recreated its window (display change) has a new one by the second look.
                if (!GameWindow) { Sleep(400); EnumWindows(FindGameWindow, 0); if (!GameWindow) CleanExit(); }
                if (!GameWindow) { Sleep(1000); continue; }
            }
            if (GetTickCount64() >= NextRead) { NextRead = GetTickCount64() + 1000; if (!PartOff("settings")) { ReadSetting(); ReadStretch(); ReadTurbo(); ReadEdit(); ReadDevCamera(); ReadInputRole(); }
                if (InputRole && !PartOff("xinput")) HookXInput(); if (!PartOff("checkout")) CheckoutHooksTick();
                static int AudioRound = 0; if (++AudioRound % 3 == 1) InterlockedExchange(&AudioKeepDue, 1);
                if (MessageHook && ConsoleDue >= 0 && !FlagFile(L"console-off.txt") && !PartOff("console")) { InterlockedExchange(&ConsoleDue, 1); PostMessageW(GameWindow, ConsoleMessage, 0, 0); }
                if (MessageHook && RenameDue >= 0 && !FlagFile(L"remade-names-off.txt") && !PartOff("rename")) { InterlockedExchange(&RenameDue, 1); PostMessageW(GameWindow, RenameMessage, 0, 0); } }
            if (!MessageHook && !PartOff("hook")) MessageHook = SetWindowsHookExW(WH_GETMESSAGE, OnMessage, nullptr, GetWindowThreadProcessId(GameWindow, nullptr));
            if (MessageHook && !MouseCoalesce::Active && !PartOff("mouse")) { static bool Tried = false; if (!Tried) { Tried = true; Log(MouseCoalesce::Install(GetWindowThreadProcessId(GameWindow, nullptr)) ? "mouse: polling-rate merge ready (only 2000-8000 Hz mice are merged)" : "mouse: polling-rate merge off"); } }
            { static ULONGLONG NextSquad = 0, NextReport = 0; static int Reports = 0;
              if (!PartOff("squad") && GetTickCount64() >= NextSquad) {
                  NextSquad = GetTickCount64() + 1000; auto V = SquadView();
                  const LONG Now = V && V->Count > 0 ? 1 : 0;
                  if (Now != SquadShared) { Reports = 0; NextReport = 0; } // report again when sharing starts or stops
                  InterlockedExchange(&SquadShared, Now);
                  if (Reports < 6 && GetTickCount64() >= NextReport) {
                      NextReport = GetTickCount64() + 20000; ++Reports;
                      std::string L = V ? "squad bars: server shares " + std::to_string(V->Count) + " bot teammates:" : std::string("squad bars: no shared squad health from a server on this PC");
                      if (V) for (LONG k = 0; k < V->Count && k < 16; ++k) { L += " "; L += std::string(V->Items[k].Name, strnlen(V->Items[k].Name, 63)); }
                      Log(L.c_str());
                  }
              } }
            if (MessageHook && !PartOff("apply") && (AudioKeepDue || StwWanted() || SquadShared || WantedTimes100 > 0 || LastSet > 0.f || StretchOn || StretchSaved >= 0 || TurboOn || EditOn || ResetOn || DevCameraOn || DevAimLevel || DevFlyOn || DevFreeCamOn || DevNoRecoil || DevNoDrop || StoreInjectActive || !DevRecoilSaved.empty())) PostMessageW(GameWindow, ApplyMessage, 0, 0);
            { static ULONGLONG NextStore = 0; if (MessageHook && GetTickCount64() >= NextStore) { NextStore = GetTickCount64() + 2000; if (!FlagFile(L"store-tab-off.txt") && !PartOff("store")) PostMessageW(GameWindow, StoreTabMessage, 0, 0); } }
            { static ULONGLONG NextLobby = 0; if (MessageHook && StwLobbyBuild() && !PartOff("stwlobby") && GetTickCount64() >= NextLobby) { NextLobby = GetTickCount64() + 500; PostMessageW(GameWindow, StwLobbyMessage, 0, 0); } }
            if (!PartOff("turbo")) { TurboTick(); DevFlyKeyTick(); }
            Sleep(DevCameraOn || DevAimLevel || DevFlyOn ? 6 : 16); // Dev Console markers: sample the game more often so they keep up
        }
    }
}

// Backend redirect guard: Chapter 2 (11.00 and later) does the redirect here; Chapter 1 gets a backstop behind cobalt.
// cobalt.dll sends the game's web requests to Syndicate's backend (127.0.0.1:3551) by hooking curl_easy_setopt
// with a page-guard (VEH) hook. That kind of hook is one-shot per page: while one thread trips it, another
// thread calling curl_easy_setopt runs unhooked. 11.00 sends several requests at once during login, so one
// (tryPlayOnPlatform) went to Epic's real server, failed its certificate check, and the game logged out to
// the email/password screen. For Chapter 2 the launcher therefore loads this module instead of cobalt.dll, right
// after starting the game, and this ordinary inline hook (MinHook) does the redirect: every call goes through it.
namespace {
    using CurlEasySetOptFn = int (*)(void*, int, ...);
    CurlEasySetOptFn CurlEasySetOptOriginal = nullptr;
    constexpr int CurlOptSslVerifyPeer = 64, CurlOptSslVerifyHost = 81, CurlOptUrl = 10002;

    bool RedirectHost(const std::string& Host) {
        auto Ends = [&](const char* Tail) { size_t N = strlen(Tail); return Host.size() >= N && Host.compare(Host.size() - N, N, Tail) == 0; };
        return Ends("ol.epicgames.com") || Ends("epicgames.dev") || Ends("ol.epicgames.net") || Ends(".akamaized.net")
            || Ends("on.epicgames.com") || Ends("game-social.epicgames.com") || Host.find("superawesome.com") != std::string::npos
            || Host.find("ak.epicgames.com") != std::string::npos;
    }

    // https://host[:port]/path?query -> http://127.0.0.1:3551/path?query, for the hosts cobalt redirects.
    bool RedirectUrl(const char* Url, std::string& Out) {
        if (!Url) return false;
        std::string Text = Url;
        size_t Scheme = Text.find("://");
        if (Scheme == std::string::npos) return false;
        size_t HostStart = Scheme + 3, PathStart = Text.find_first_of("/?", HostStart);
        std::string Host = Text.substr(HostStart, PathStart == std::string::npos ? std::string::npos : PathStart - HostStart);
        if (size_t Port = Host.find(':'); Port != std::string::npos) Host.resize(Port);
        for (auto& C : Host) C = (char)tolower((unsigned char)C);
        if (Host == "127.0.0.1" || !RedirectHost(Host)) return false;
        Out = "http://127.0.0.1:3551" + (PathStart == std::string::npos ? std::string("/") : (Text[PathStart] == '?' ? "/" + Text.substr(PathStart) : Text.substr(PathStart)));
        return true;
    }

    // Every curl option takes exactly one argument, passed in one 8-byte slot on x64.
    int CurlEasySetOptDetour(void* Handle, int Option, ...) {
        va_list Args; va_start(Args, Option); void* Value = va_arg(Args, void*); va_end(Args);
        if (Handle && (Option == CurlOptSslVerifyPeer || Option == CurlOptSslVerifyHost)) return CurlEasySetOptOriginal(Handle, Option, (long)0);
        if (Handle && Option == CurlOptUrl) {
            std::string Redirected;
            if (RedirectUrl((const char*)Value, Redirected)) return CurlEasySetOptOriginal(Handle, Option, Redirected.c_str()); // curl copies the string
        }
        return CurlEasySetOptOriginal(Handle, Option, Value);
    }

    // Chapter 1 backstop. cobalt.dll stays (the menu and the rest expect it). It hooks curl_easy_setopt with a page-guard
    // (its exception handler sends execution at that address to its own function), and its function hands the option
    // straight to Curl_setopt, which it finds by Curl_setopt's first bytes. With several requests at once (opening Save
    // the World sends eight profile queries together) one call can run curl_easy_setopt's own code instead, go to
    // Epic, fail its certificate check and log the player out ("Connection to the server failed"). That code ends in
    // "call Curl_setopt": only that call is pointed at this function, so calls cobalt caught never come here, and
    // neither curl_easy_setopt's first bytes nor Curl_setopt (both of which cobalt looks for) change. (Hooking
    // Curl_setopt itself hid it from cobalt, which then called a null pointer: 8.50 crashed at login.)
    using CurlSetoptFn = int (*)(void*, int, va_list);
    CurlSetoptFn CurlSetoptOriginal = nullptr;
    volatile LONG BackstopCaught = 0;
    int CurlSetoptDetour(void* Handle, int Option, va_list Param) {
        if (Handle && (Option == CurlOptSslVerifyPeer || Option == CurlOptSslVerifyHost)) {
            void* Slot[2] = { nullptr, nullptr };
            return CurlSetoptOriginal(Handle, Option, (va_list)Slot);
        }
        if (Handle && Option == CurlOptUrl && Param) {
            std::string Redirected;
            if (RedirectUrl(*(const char* const*)Param, Redirected)) {
                if (InterlockedIncrement(&BackstopCaught) <= 5) {
                    std::string Line = "redirect backstop: caught a request cobalt missed: " + Redirected.substr(0, 160);
                    Log(Line.c_str());
                }
                const char* Slot[2] = { Redirected.c_str(), nullptr };
                return CurlSetoptOriginal(Handle, Option, (va_list)Slot); // curl copies the string
            }
        }
        return CurlSetoptOriginal(Handle, Option, Param);
    }
    // Executable memory within 2 GB of the game's code, for a jump to CurlSetoptDetour (a call's target is 32-bit).
    uint8_t* AllocNear(uint8_t* Target) {
        SYSTEM_INFO Info{}; GetSystemInfo(&Info);
        const uintptr_t Step = Info.dwAllocationGranularity ? Info.dwAllocationGranularity : 0x10000;
        const uintptr_t Base = (uintptr_t)Target & ~(Step - 1);
        for (uintptr_t Distance = Step; Distance < 0x70000000; Distance += Step) {
            if (Base > Distance) if (auto P = VirtualAlloc((void*)(Base - Distance), Step, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE)) return (uint8_t*)P;
            if (auto P = VirtualAlloc((void*)(Base + Distance), Step, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE)) return (uint8_t*)P;
        }
        return nullptr;
    }
    // Repoints the call at Easy + 36 (E8 rel32). The four bytes are changed in one aligned 8-byte write so a thread
    // running that code never sees half of them; the page's protection (cobalt's guard included) is put back after.
    bool PatchSetoptCall(uint8_t* Easy) {
        uint8_t* Call = Easy + 36;
        uint8_t* Real = Call + 5 + *(int32_t*)(Call + 1);
        uint8_t* Stub = AllocNear(Call);
        if (!Stub) { Log("redirect backstop: no memory near the game's code"); return false; }
        const intptr_t Rel = (intptr_t)Stub - (intptr_t)(Call + 5);
        if (Rel != (intptr_t)(int32_t)Rel) { Log("redirect backstop: jump too far"); return false; }
        static const uint8_t Jump[6] = { 0xFF, 0x25, 0, 0, 0, 0 }; // jmp [rip+0]
        memcpy(Stub, Jump, sizeof(Jump)); *(void**)(Stub + 6) = (void*)CurlSetoptDetour;
        FlushInstructionCache(GetCurrentProcess(), Stub, 14);
        CurlSetoptOriginal = (CurlSetoptFn)Real;
        uint8_t* Field = Call + 1;
        uint8_t* Word = (uint8_t*)((uintptr_t)Field & ~(uintptr_t)7);
        if (Field + 4 > Word + 8) { Log("redirect backstop: the call's target is not in one 8-byte word; left to cobalt"); return false; }
        DWORD Old = 0;
        if (!VirtualProtect(Word, 8, PAGE_EXECUTE_READWRITE, &Old)) { Log("redirect backstop: could not unprotect the call"); return false; }
        LONG64 Before = *(volatile LONG64*)Word, After = Before;
        const int32_t NewRel = (int32_t)Rel;
        memcpy((uint8_t*)&After + (Field - Word), &NewRel, 4);
        InterlockedCompareExchange64((volatile LONG64*)Word, After, Before);
        DWORD Ignored = 0; VirtualProtect(Word, 8, Old, &Ignored);
        FlushInstructionCache(GetCurrentProcess(), Word, 8);
        return *(int32_t*)Field == NewRel;
    }

    // Fortnite's major version from the build string in the game exe (L"++Fortnite+Release-11.00"), or -1.
    int GameMajorVersion() {
        auto Base = (uint8_t*)GetModuleHandleW(nullptr);
        if (!Base) return -1;
        auto Dos = (IMAGE_DOS_HEADER*)Base; auto Nt = (IMAGE_NT_HEADERS*)(Base + Dos->e_lfanew);
        static const wchar_t Marker[] = L"++Fortnite+Release-";
        const auto MarkerBytes = (const uint8_t*)Marker; const size_t MarkerSize = (sizeof(Marker) - sizeof(wchar_t));
        auto Section = IMAGE_FIRST_SECTION(Nt);
        for (WORD I = 0; I < Nt->FileHeader.NumberOfSections; ++I, ++Section) {
            if ((Section->Characteristics & IMAGE_SCN_MEM_EXECUTE) || !(Section->Characteristics & IMAGE_SCN_MEM_READ)) continue;
            uint8_t* Start = Base + Section->VirtualAddress; uint8_t* End = Start + Section->Misc.VirtualSize;
            for (uint8_t* At = std::search(Start, End, MarkerBytes, MarkerBytes + MarkerSize); At != End; At = std::search(At + 2, End, MarkerBytes, MarkerBytes + MarkerSize)) {
                auto Digits = (const wchar_t*)(At + MarkerSize);
                if ((uint8_t*)(Digits + 3) > End || !iswdigit(Digits[0])) continue;
                int Major = 0;
                for (int D = 0; D < 3 && iswdigit(Digits[D]); ++D) Major = Major * 10 + (Digits[D] - L'0');
                return Major;
            }
        }
        return -1;
    }

    DWORD WINAPI RedirectGuard(void*) {
        const int Major = GameMajorVersion();
        if (Major < 11) {
            // Chapter 1: cobalt does the redirect; this only backs it up (see CurlSetoptDetour).
            if (Major < 1 || !GetModuleHandleW(L"cobalt.dll") || GetFileAttributesW(DataFile(L"redirect-backstop-off.txt").c_str()) != INVALID_FILE_ATTRIBUTES) return 0;
            uint8_t* Easy = nullptr;
            for (int Attempt = 0; Attempt < 50 && !Easy; ++Attempt) {
                Easy = (uint8_t*)Memcury::Scanner::FindPattern("89 54 24 10 4C 89 44 24 18 4C 89 4C 24 20 48 83 EC 28 48 85 C9 75 08 8D 41 2B 48 83 C4 28 C3 4C", false).Get();
                if (!Easy) Sleep(200);
            }
            // curl_easy_setopt: ... ret; lea r8,[rsp+40h]; call Curl_setopt
            static const uint8_t Lea[] = { 0x4C, 0x8D, 0x44, 0x24, 0x40 };
            if (!Easy || memcmp(Easy + 31, Lea, sizeof(Lea)) != 0 || Easy[36] != 0xE8) { Log("redirect backstop: Curl_setopt not found (cobalt only)"); return 0; }
            const bool On = PatchSetoptCall(Easy);
            char Line[160]; snprintf(Line, sizeof(Line), "redirect backstop (Fortnite %d): %s (curl_easy_setopt at exe+0x%llX)", Major, On ? "on" : "off",
                (unsigned long long)(Easy - (uint8_t*)GetModuleHandleW(nullptr))); Log(Line);
            return 0;
        }
        // The launcher no longer loads cobalt.dll for Chapter 2: this hook is the only redirect there. With cobalt.dll
        // in the process as well (its page-guard hook on the same function) the game closed shortly after launch, so
        // then it stays off unless redirect-guard-on.txt asks for it.
        if (GetModuleHandleW(L"cobalt.dll") && GetFileAttributesW(DataFile(L"redirect-guard-on.txt").c_str()) == INVALID_FILE_ATTRIBUTES) { Log("redirect guard: off (cobalt.dll is loaded)"); return 0; }
        uint8_t* Target = nullptr;
        for (int Attempt = 0; Attempt < 100 && !Target; ++Attempt) { // same signature cobalt uses for curl_easy_setopt
            Target = (uint8_t*)Memcury::Scanner::FindPattern("89 54 24 10 4C 89 44 24 18 4C 89 4C 24 20 48 83 EC 28 48 85 C9 75 08 8D 41 2B 48 83 C4 28 C3 4C", false).Get();
            if (!Target) Sleep(200);
        }
        if (!Target) { Log("redirect guard: curl_easy_setopt not found, cobalt only"); return 0; }
        const MH_STATUS Init = MH_Initialize();
        const MH_STATUS Made = MH_CreateHook(Target, (void*)CurlEasySetOptDetour, (void**)&CurlEasySetOptOriginal);
        const MH_STATUS On = Made == MH_OK ? MH_EnableHook(Target) : Made;
        char Line[160]; snprintf(Line, sizeof(Line), "redirect guard (Fortnite %d): %s (init %d, create %d, enable %d)", Major, On == MH_OK ? "on" : "FAILED", int(Init), int(Made), int(On)); Log(Line);
        return 0;
    }
}

// Crash breadcrumbs. Some client crashes (Pre-Season, leaving the bus) end the process without the engine's crash
// reporter running, so nothing says where it died. The first 20 access violations of a session are written to
// syndicate-client.log with the module and offset they happened in, and the first 6 with the calls that led there
// ("fault stack"). Most are harmless (guarded memory reads in the menu); the last lines before a silent crash show
// where it was.
namespace {
    volatile LONG FaultLines = 0;
    // "module+offset" of a code address, for the fault lines.
    void FaultWhere(DWORD64 Address, char* Out, size_t Size) {
        HMODULE Mod = nullptr; wchar_t Path[MAX_PATH] = L"?";
        if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)Address, &Mod) && Mod) GetModuleFileNameW(Mod, Path, MAX_PATH);
        const wchar_t* Name = wcsrchr(Path, L'\\'); Name = Name ? Name + 1 : Path;
        snprintf(Out, Size, " %ls+0x%llX", Name, (unsigned long long)(Address - (DWORD64)(uintptr_t)Mod));
    }
    // The calls that led to a fault (up to 12 frames), walked from the fault's own registers with the modules' unwind
    // data, so a crash that is not in this module still says which code called into it. Only for the first few faults.
    void FaultStackWalk(const CONTEXT* From, char* Out, size_t Size) {
        CONTEXT C = *From; size_t Used = strlen(Out);
        for (int Frame = 0; Frame < 12 && C.Rip && Used + 64 < Size; ++Frame) {
            FaultWhere(C.Rip, Out + Used, Size - Used); Used = strlen(Out);
            DWORD64 Base = 0; PRUNTIME_FUNCTION Fn = RtlLookupFunctionEntry(C.Rip, &Base, nullptr);
            if (!Fn) { C.Rip = *(const DWORD64*)C.Rsp; C.Rsp += 8; continue; } // a leaf function: the return address is on top
            void* Handler = nullptr; DWORD64 Establisher = 0;
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, Base, C.Rip, Fn, &C, &Handler, &Establisher, nullptr);
        }
    }
    volatile DWORD FaultWalkThread = 0; // the thread walking a stack: a fault inside the walk is not logged again
    void FaultStack(const CONTEXT* From) {
        if (!From) return;
        char Line[900] = "fault stack:";
        FaultWalkThread = GetCurrentThreadId();
        __try { FaultStackWalk(From, Line, sizeof(Line)); } __except (EXCEPTION_EXECUTE_HANDLER) {} // a stack that cannot be read ends the walk
        FaultWalkThread = 0;
        Log(Line);
    }
    LONG CALLBACK FaultBreadcrumb(EXCEPTION_POINTERS* Info) {
        if (!Info || !Info->ExceptionRecord) return EXCEPTION_CONTINUE_SEARCH;
        const DWORD Code = Info->ExceptionRecord->ExceptionCode;
        if (Code != EXCEPTION_ACCESS_VIOLATION && Code != EXCEPTION_STACK_OVERFLOW && Code != EXCEPTION_ILLEGAL_INSTRUCTION) return EXCEPTION_CONTINUE_SEARCH;
        if (FaultWalkThread == GetCurrentThreadId()) return EXCEPTION_CONTINUE_SEARCH;
        if (InterlockedIncrement(&FaultLines) > 20) return EXCEPTION_CONTINUE_SEARCH;
        void* At = Info->ExceptionRecord->ExceptionAddress; HMODULE Mod = nullptr; wchar_t Path[MAX_PATH] = L"?";
        if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)At, &Mod) && Mod) GetModuleFileNameW(Mod, Path, MAX_PATH);
        const wchar_t* Name = wcsrchr(Path, L'\\'); Name = Name ? Name + 1 : Path;
        char Line[256]; snprintf(Line, sizeof(Line), "fault: code %08lX in %ls+0x%llX (reading %p, thread %lu)", Code, Name,
            (unsigned long long)((uintptr_t)At - (uintptr_t)Mod), Info->ExceptionRecord->NumberParameters > 1 ? (void*)Info->ExceptionRecord->ExceptionInformation[1] : nullptr, GetCurrentThreadId());
        Log(Line);
        if (FaultLines <= 6) FaultStack(Info->ContextRecord);
        return EXCEPTION_CONTINUE_SEARCH;
    }
}

// Fortnite 2.5 runs without the client mods (the launcher's legacy loading). The launcher still loads this module
// there, with client-checkout-only-<pid>.txt, for the STORE tab's V-Bucks checkout: then only the checkout hooks
// start (no SDK, no message hook, no redirect guard, no fault breadcrumbs).
namespace {
    // Diagnostic switch: %LOCALAPPDATA%\ProjectTilted\client-off.txt whose first line is "off" loads this module with
    // nothing started (no hooks, no threads but the one that writes this line), to tell whether a problem in the game
    // comes from this module. Any other text, or no file, leaves it working as usual.
    DWORD WINAPI ClientOffNote(void*) { Log("client-off.txt says off: nothing started in this game"); return 0; }
    DWORD WINAPI CheckoutOnly(void*) {
        Log("checkout-only mode (Fortnite 2.5): only the V-Bucks checkout hooks");
        for (;;) { CheckoutHooksTick(); Sleep(1000); }
    }
}

BOOL APIENTRY DllMain(HMODULE Module, DWORD Reason, LPVOID) {
    if (Reason == DLL_PROCESS_ATTACH) {
        SelfModule = Module;
        DisableThreadLibraryCalls(Module);
        wchar_t CheckoutFlag[64]; swprintf_s(CheckoutFlag, L"client-checkout-only-%lu.txt", GetCurrentProcessId());
        if (FlagFile(CheckoutFlag)) {
            if (auto Thread = CreateThread(nullptr, 0, CheckoutOnly, nullptr, 0, nullptr)) CloseHandle(Thread);
            return TRUE;
        }
        ClientOffWords = ReadSmallFile(L"client-off.txt");
        if (PartOff("off")) {
            if (auto Thread = CreateThread(nullptr, 0, ClientOffNote, nullptr, 0, nullptr)) CloseHandle(Thread);
            return TRUE;
        }
        if (!PartOff("veh")) AddVectoredExceptionHandler(1, FaultBreadcrumb);
        if (!PartOff("redirect")) if (auto Thread = CreateThread(nullptr, 0, RedirectGuard, nullptr, 0, nullptr)) CloseHandle(Thread); // first: login starts soon after launch
        if (auto Thread = CreateThread(nullptr, 0, Start, nullptr, 0, nullptr)) CloseHandle(Thread);
    }
    return TRUE;
}
