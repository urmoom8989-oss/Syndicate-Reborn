#pragma once
// Live event countdown, Seasons 8 and later (launcher Settings > Match & bots > Live event). Back then a timer counted
// down to the event where it would happen: Season 9 over the sky platforms, Season X above the rocket at Dusty Depot
// and on the TVs, Chapter 2 Season 2 at the stage. Those timers are in the game files, but which class shows them and
// where it takes the event's time from is not known yet. So with a live event set for this build
// (TILTED_LIVE_EVENT_AT), the match server writes once per match what it finds to
// %LOCALAPPDATA%\ProjectTilted\event-countdown-scan-<build>.txt (and a second section once the event level is loaded):
//  - classes named like Countdown, Clock, Timer or Calendar, and every class from the season's event folder (Events.h):
//    path, parents, properties, functions, the texts in their blueprint code, and the values of the loaded ones;
//  - every "EventFlag..." text in the loaded blueprints' code and in their name and text properties;
//  - functions whose name has Calendar or EventFlag in it.
// Read-only: it changes nothing in the match. Called from SyndicateLiveEventTick (FortGameMode.cpp).
#include "../Plugins/CrashReporter/Public/CrashReporter.h"
#include "Events.h"
#include <cstdio>
#include <cstring>
#include <cctype>
#include <string>
#include <vector>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <algorithm>

namespace SyndicateCountdownScan
{
    inline FILE* OpenFile = nullptr; // closed by RunSafe if a bad read stops Run

    inline std::string Lower(std::string S)
    {
        for (auto& C : S)
            C = (char)std::tolower((unsigned char)C);
        return S;
    }
    inline bool NewFields() { return VersionInfo.FortniteVersion >= 12.10; }
    inline std::string NameOf(const UObject* Obj) { return Obj ? std::string(Obj->Name.ToString().c_str()) : std::string("none"); }
    inline std::string PathOf(const UObject* Obj)
    {
        std::string Out;
        for (int Depth = 0; Obj && Depth < 8; Obj = Obj->Outer, Depth++)
            Out = NameOf(Obj) + (Out.empty() ? std::string() : "." + Out);
        return Out;
    }
    inline const UObject* PackageOf(const UObject* Obj)
    {
        for (int Depth = 0; Obj && Obj->Outer && Depth < 16; Depth++)
            Obj = Obj->Outer;
        return Obj;
    }

    // Properties (FField from 12.10, UProperty before) and functions of one struct level.
    inline std::unordered_map<const void*, std::string> TypeNames; // a property's class -> its name ("FloatProperty")
    inline std::string FieldType(const UField* Field)
    {
        // From 12.10 a property's class is an FFieldClass (it starts with its FName); before, a UClass.
        const void* Key = NewFields() ? *(const void* const*)(__int64(Field) + 0x8) : (const void*)Field->Class;
        if (!Key)
            return "?";
        auto It = TypeNames.find(Key);
        if (It != TypeNames.end())
            return It->second;
        std::string Name = NewFields() ? std::string(((const FName*)Key)->ToString().c_str()) : NameOf((const UObject*)Key);
        TypeNames.emplace(Key, Name);
        return Name;
    }
    inline std::string FieldName(const UField* Field)
    {
        return std::string((NewFields() ? Field->FField_GetName() : Field->GetName()).ToString().c_str());
    }
    inline uint32 FieldOffset(const UField* Field) { return *(const uint32*)(__int64(Field) + Offsets::Offset_Internal); }
    inline uint32 FieldSize(const UField* Field) { return *(const uint32*)(__int64(Field) + Offsets::ElementSize); }
    inline std::vector<const UField*> OwnProperties(const UStruct* Struct)
    {
        std::vector<const UField*> Out;
        if (NewFields())
        {
            for (const UField* P = Struct->GetChildProperties(); P && Out.size() < 400; P = P->FField_GetNext())
                Out.push_back(P);
            return Out;
        }
        int Count = 0;
        for (const UField* P = Struct->GetChildren(); P && Count < 800; P = P->GetNext(), Count++)
            if (FieldType(P).find("Function") == std::string::npos)
                Out.push_back(P);
        return Out;
    }
    inline std::vector<const UField*> OwnFunctions(const UStruct* Struct)
    {
        std::vector<const UField*> Out;
        int Count = 0;
        for (const UField* P = Struct->GetChildren(); P && Count < 800; P = P->GetNext(), Count++)
            if (NewFields() || FieldType(P).find("Function") != std::string::npos)
                Out.push_back(P);
        return Out;
    }
    // A struct's blueprint code (UStruct::Script, the TArray<uint8> right after PropertiesSize and MinAlignment).
    // Only taken when it ends the way compiled blueprint code always does (EX_EndOfScript).
    inline bool ScriptOf(const UObject* Struct, const uint8*& Data, int32& Num)
    {
        const uint8* Base = (const uint8*)Struct + Offsets::PropertiesSize + 8;
        Data = *(const uint8* const*)Base;
        Num = *(const int32*)(Base + 8);
        const int32 Max = *(const int32*)(Base + 12);
        return Data && Num > 1 && Num <= Max && Max <= (32 << 20) && Data[Num - 1] == 0x53;
    }
    // Text constants in blueprint code: runs of at least 5 printable characters (ANSI or UTF-16).
    inline void ScriptTexts(const uint8* Data, int32 Num, std::vector<std::string>& Out, size_t Cap)
    {
        std::string Run;
        for (int32 i = 0; i <= Num && Out.size() < Cap; i++)
        {
            const uint8 C = i < Num ? Data[i] : 0;
            if (C >= 0x20 && C < 0x7F)
            {
                if (Run.size() < 200)
                    Run.push_back((char)C);
                continue;
            }
            if (C == 0 && i + 1 < Num && Run.size() == 1 && Data[i + 1] >= 0x20 && Data[i + 1] < 0x7F)
                continue; // UTF-16: a zero byte between the characters
            if (Run.size() >= 5 && std::find(Out.begin(), Out.end(), Run) == Out.end())
                Out.push_back(Run);
            Run.clear();
        }
    }
    inline std::string Utf16Run(const uint8* At, const uint8* End)
    {
        std::string S;
        for (; At + 1 < End && S.size() < 160; At += 2)
        {
            const uint8 C = At[0];
            if (At[1] != 0 || C < 0x20 || C >= 0x7F)
                break;
            S.push_back((char)C);
        }
        return S;
    }
    inline std::string AnsiRun(const uint8* At, const uint8* End)
    {
        std::string S;
        for (; At < End && S.size() < 160 && *At >= 0x20 && *At < 0x7F; At++)
            S.push_back((char)*At);
        return S;
    }
    // Every "EventFlag..." text in a piece of blueprint code.
    inline void FindEventFlags(const uint8* Data, int32 Num, std::vector<std::string>& Out)
    {
        static const char Ansi[] = "EventFlag";
        static const uint8 Wide[] = { 'E', 0, 'v', 0, 'e', 0, 'n', 0, 't', 0, 'F', 0, 'l', 0, 'a', 0, 'g', 0 };
        const uint8* End = Data + Num;
        for (const uint8* At = Data; At + 9 <= End; At++)
        {
            if (*At != 'E')
                continue;
            std::string Found;
            if (memcmp(At, Ansi, 9) == 0)
                Found = AnsiRun(At, End);
            else if (At + sizeof(Wide) <= End && memcmp(At, Wide, sizeof(Wide)) == 0)
                Found = Utf16Run(At, End);
            if (!Found.empty() && std::find(Out.begin(), Out.end(), Found) == Out.end())
                Out.push_back(Found);
        }
    }
    inline std::string ValueOf(const UObject* Obj, const UField* P)
    {
        const std::string Type = FieldType(P);
        const uint8* At = (const uint8*)Obj + FieldOffset(P);
        char Buf[200]{};
        if (Type == "FloatProperty")
            snprintf(Buf, sizeof(Buf), "%g", *(const float*)At);
        else if (Type == "DoubleProperty")
            snprintf(Buf, sizeof(Buf), "%.3f", *(const double*)At);
        else if (Type == "IntProperty" || Type == "UInt32Property")
            snprintf(Buf, sizeof(Buf), "%d", *(const int32*)At);
        else if (Type == "Int64Property" || Type == "UInt64Property")
            snprintf(Buf, sizeof(Buf), "%lld", *(const long long*)At);
        else if (Type == "ByteProperty" || Type == "EnumProperty" || Type == "Int8Property")
            snprintf(Buf, sizeof(Buf), "%u", (unsigned)*At);
        else if (Type == "BoolProperty")
        {
            const uint8 Mask = P->GetFieldMask() ? P->GetFieldMask() : 0xFF;
            snprintf(Buf, sizeof(Buf), "%s", (*At & Mask) ? "true" : "false");
        }
        else if (Type == "NameProperty")
            return std::string(((const FName*)At)->ToString().c_str());
        else if (Type == "StrProperty")
        {
            const wchar_t* Text = *(const wchar_t* const*)At;
            const int32 Len = *(const int32*)(At + 8);
            std::string S = "\"";
            for (int32 i = 0; Text && i < Len && i < 160 && Text[i]; i++)
                S.push_back(Text[i] < 0x80 ? (char)Text[i] : '?');
            return S + "\"";
        }
        else if (Type == "StructProperty" && FieldSize(P) == 8)
            snprintf(Buf, sizeof(Buf), "%lld (as int64: a DateTime or Timespan in ticks?)", *(const long long*)At);
        else if (Type == "StructProperty" && FieldSize(P) == 12)
            snprintf(Buf, sizeof(Buf), "(%g, %g, %g)", ((const float*)At)[0], ((const float*)At)[1], ((const float*)At)[2]);
        else if (Type == "ObjectProperty" || Type == "WeakObjectProperty" || Type == "ClassProperty")
        {
            if (Type == "WeakObjectProperty")
                return "(weak)";
            const UObject* Value = *(const UObject* const*)At;
            return Value ? NameOf(Value) + " (" + NameOf((const UObject*)Value->Class) + ")" : std::string("none");
        }
        else
            return std::string();
        return Buf;
    }

    // Struct levels worth listing for a class: its own and its parents', up to the engine's base classes.
    inline std::vector<const UStruct*> Levels(const UClass* Class)
    {
        static const std::set<std::string> Stop = { "Object", "Actor", "ActorComponent", "SceneComponent", "PrimitiveComponent",
            "MeshComponent", "StaticMeshComponent", "Widget", "UserWidget", "Info", "Pawn", "Character" };
        std::vector<const UStruct*> Out;
        for (const UStruct* S = (const UStruct*)Class; S && Out.size() < 6; S = S->GetSuper())
        {
            if (Stop.count(NameOf((const UObject*)S)))
                break;
            Out.push_back(S);
        }
        return Out;
    }

    inline void DumpClass(FILE* Out, const UClass* Class, const std::vector<const UObject*>& Instances)
    {
        fprintf(Out, "\nclass %s\n  path %s\n  parents", NameOf((const UObject*)Class).c_str(), PathOf((const UObject*)Class).c_str());
        int Depth = 0;
        for (const UStruct* S = ((const UStruct*)Class)->GetSuper(); S && Depth < 12; S = S->GetSuper(), Depth++)
            fprintf(Out, " > %s", NameOf((const UObject*)S).c_str());
        fprintf(Out, "\n");
        const auto Chain = Levels(Class);
        for (const UStruct* S : Chain)
        {
            fprintf(Out, "  [%s] properties:\n", NameOf((const UObject*)S).c_str());
            for (const UField* P : OwnProperties(S))
                fprintf(Out, "    %s : %s @0x%X (%u bytes)\n", FieldName(P).c_str(), FieldType(P).c_str(), FieldOffset(P), FieldSize(P));
            fprintf(Out, "  [%s] functions:\n", NameOf((const UObject*)S).c_str());
            for (const UField* F : OwnFunctions(S))
            {
                fprintf(Out, "    %s()", FieldName(F).c_str());
                const uint8* Data = nullptr;
                int32 Num = 0;
                if (ScriptOf((const UObject*)F, Data, Num))
                {
                    std::vector<std::string> Texts;
                    ScriptTexts(Data, Num, Texts, 24);
                    if (!Texts.empty())
                    {
                        fprintf(Out, " texts:");
                        for (auto& T : Texts)
                            fprintf(Out, " [%s]", T.c_str());
                    }
                }
                fprintf(Out, "\n");
            }
        }
        // The class's own blueprint code (the event graph) can be on the class itself.
        const uint8* Data = nullptr;
        int32 Num = 0;
        if (ScriptOf((const UObject*)Class, Data, Num))
        {
            std::vector<std::string> Texts;
            ScriptTexts(Data, Num, Texts, 60);
            fprintf(Out, "  class code texts:");
            for (auto& T : Texts)
                fprintf(Out, " [%s]", T.c_str());
            fprintf(Out, "\n");
        }
        fprintf(Out, "  loaded: %zu\n", Instances.size());
        for (const UObject* Obj : Instances)
        {
            fprintf(Out, "  instance %s\n", PathOf(Obj).c_str());
            for (const UStruct* S : Chain)
                for (const UField* P : OwnProperties(S))
                {
                    const std::string Value = ValueOf(Obj, P);
                    if (!Value.empty())
                        fprintf(Out, "    %s = %s\n", FieldName(P).c_str(), Value.c_str());
                }
        }
        fflush(Out);
    }

    inline std::string EventFolder(const wchar_t* Path)
    {
        if (!Path)
            return std::string();
        std::string S;
        for (const wchar_t* C = Path; *C; C++)
            S.push_back(*C < 0x80 ? (char)*C : '?');
        const size_t Slash = S.rfind('/');
        return Slash == std::string::npos ? std::string() : S.substr(0, Slash + 1);
    }

    __declspec(noinline) inline void Run(bool EventLevel, long long EventAt, long long Now)
    {
        wchar_t Base[MAX_PATH]{};
        if (!GetEnvironmentVariableW(L"LOCALAPPDATA", Base, MAX_PATH))
            return;
        char Version[16]{};
        snprintf(Version, sizeof(Version), "%.2f", VersionInfo.FortniteVersion);
        std::wstring Dir = std::wstring(Base) + L"\\ProjectTilted";
        CreateDirectoryW(Dir.c_str(), nullptr);
        std::wstring File = Dir + L"\\event-countdown-scan-" + std::wstring(Version, Version + strlen(Version)) + L".txt";
        FILE* Out = nullptr;
        if (_wfopen_s(&Out, File.c_str(), EventLevel ? L"a" : L"w") != 0 || !Out)
            return;
        OpenFile = Out;

        const FEvent* Event = Events::Current();
        std::vector<std::string> Folders;
        if (Event)
            for (const wchar_t* P : { Event->LoaderClass, Event->ScriptingClass })
            {
                const std::string F = EventFolder(P);
                if (!F.empty() && std::find(Folders.begin(), Folders.end(), F) == Folders.end())
                    Folders.push_back(F);
            }
        fprintf(Out, "==== Fortnite %s, %s, live event at %lld (in %lld s), %d objects, event %.2f ====\n", Version,
            EventLevel ? "event level loaded" : "match start", EventAt, EventAt - Now, TUObjectArray::Num(),
            Event ? Event->EventVersion : 0.0);
        for (auto& F : Folders)
            fprintf(Out, "event folder %s\n", F.c_str());

        // One pass over every object: classes by name or folder, functions by name and code, name/text values.
        enum { Other = 0, ClassKind = 1, FunctionKind = 2 };
        std::unordered_map<const UObject*, int> Meta;                 // an object's class -> what kind of object it is
        std::unordered_map<const UObject*, std::vector<std::pair<uint32, bool>>> NameFields; // blueprint class -> its FName/FString fields
        std::unordered_map<const UStruct*, std::vector<std::pair<uint32, bool>>> LevelFields; // one struct level's FName/FString fields
        std::vector<std::pair<int, const UClass*>> Matched;           // (priority, class)
        std::vector<std::string> CalendarFunctions, Flags;
        std::unordered_map<std::string, std::string> FlagWhere;
        int Scripts = 0;
        const int Num = TUObjectArray::Num();
        for (int i = 0; i < Num; i++)
        {
            const UObject* Obj = TUObjectArray::GetObjectByIndex(i);
            if (!Obj || !Obj->Class)
                continue;
            const UObject* MetaClass = (const UObject*)Obj->Class;
            auto Kind = Meta.find(MetaClass);
            if (Kind == Meta.end())
            {
                const std::string M = NameOf(MetaClass);
                const int K = M == "Function" ? FunctionKind
                    : (M.size() >= 5 && M.compare(M.size() - 5, 5, "Class") == 0 && M.find("Property") == std::string::npos) ? ClassKind : Other;
                Kind = Meta.emplace(MetaClass, K).first;
            }
            if (Kind->second == ClassKind)
            {
                const std::string L = Lower(NameOf(Obj));
                int Priority = L.find("countdown") != std::string::npos ? 0
                    : L.find("calendar") != std::string::npos ? 2
                    : L.find("clock") != std::string::npos ? 3
                    : L.find("timer") != std::string::npos ? 4 : -1;
                if (Priority != 1 && !Folders.empty())
                {
                    const std::string Package = NameOf(PackageOf(Obj));
                    for (auto& F : Folders)
                        if (Package.compare(0, F.size(), F) == 0 && (Priority < 0 || Priority > 1))
                            Priority = 1;
                }
                if (Priority >= 0)
                    Matched.push_back({ Priority, (const UClass*)Obj });
                continue;
            }
            if (Kind->second == FunctionKind)
            {
                const std::string FName_ = NameOf(Obj);
                const std::string L = Lower(FName_);
                if ((L.find("calendar") != std::string::npos || L.find("eventflag") != std::string::npos) && CalendarFunctions.size() < 300)
                    CalendarFunctions.push_back(NameOf(Obj->Outer) + "." + FName_);
                const uint8* Data = nullptr;
                int32 Size = 0;
                if (ScriptOf(Obj, Data, Size))
                {
                    Scripts++;
                    std::vector<std::string> Found;
                    FindEventFlags(Data, Size, Found);
                    for (auto& F : Found)
                        if (!FlagWhere.count(F))
                        {
                            Flags.push_back(F);
                            FlagWhere[F] = "code of " + NameOf(Obj->Outer) + "." + FName_;
                        }
                }
                continue;
            }
            // Blueprint objects (and their defaults): FName and FString values that name an event flag.
            auto Fields = NameFields.find(MetaClass);
            if (Fields == NameFields.end())
            {
                std::vector<std::pair<uint32, bool>> List;
                const std::string M = NameOf(MetaClass);
                if (M.size() > 2 && M.compare(M.size() - 2, 2, "_C") == 0)
                    for (const UStruct* S = (const UStruct*)MetaClass; S; S = S->GetSuper())
                    {
                        auto Level = LevelFields.find(S);
                        if (Level == LevelFields.end())
                        {
                            std::vector<std::pair<uint32, bool>> Own;
                            for (const UField* P : OwnProperties(S))
                            {
                                const std::string T = FieldType(P);
                                if ((T == "NameProperty" && FieldSize(P) == 8) || (T == "StrProperty" && FieldSize(P) == 16))
                                    Own.push_back({ FieldOffset(P), T == "NameProperty" });
                            }
                            Level = LevelFields.emplace(S, std::move(Own)).first;
                        }
                        List.insert(List.end(), Level->second.begin(), Level->second.end());
                    }
                Fields = NameFields.emplace(MetaClass, std::move(List)).first;
            }
            for (auto& [Offset, IsName] : Fields->second)
            {
                const uint8* At = (const uint8*)Obj + Offset;
                std::string Value;
                if (IsName)
                {
                    if (!((const FName*)At)->IsValid())
                        continue;
                    Value = ((const FName*)At)->ToString().c_str();
                }
                else
                {
                    const wchar_t* Text = *(const wchar_t* const*)At;
                    const int32 Len = *(const int32*)(At + 8);
                    for (int32 c = 0; Text && c < Len && c < 160 && Text[c]; c++)
                        Value.push_back(Text[c] < 0x80 ? (char)Text[c] : '?');
                }
                if (Value.compare(0, 9, "EventFlag") == 0 && !FlagWhere.count(Value))
                {
                    Flags.push_back(Value);
                    FlagWhere[Value] = "value in " + PathOf(Obj);
                }
            }
        }

        fprintf(Out, "\nblueprint functions with code: %d%s\n", Scripts, Scripts ? "" : " (none: the code offset is wrong on this build, so no texts below)");
        fprintf(Out, "\nevent flag texts (%zu):\n", Flags.size());
        for (auto& F : Flags)
            fprintf(Out, "  %s   <- %s\n", F.c_str(), FlagWhere[F].c_str());
        fprintf(Out, "\nfunctions named like Calendar/EventFlag (%zu):\n", CalendarFunctions.size());
        for (auto& F : CalendarFunctions)
            fprintf(Out, "  %s\n", F.c_str());
        std::stable_sort(Matched.begin(), Matched.end(), [](const auto& A, const auto& B) { return A.first < B.first; });
        fprintf(Out, "\nclasses found (%zu; 0 countdown, 1 event folder, 2 calendar, 3 clock, 4 timer):\n", Matched.size());
        for (size_t i = 0; i < Matched.size() && i < 400; i++)
            fprintf(Out, "  %d %s\n", Matched[i].first, PathOf((const UObject*)Matched[i].second).c_str());
        fflush(Out);

        // The loaded objects of the classes looked at in detail (the first 80 by priority), then the details.
        const size_t Detail = std::min<size_t>(Matched.size(), 80);
        std::unordered_map<const UObject*, std::vector<const UObject*>> Instances;
        for (size_t i = 0; i < Detail; i++)
            Instances[(const UObject*)Matched[i].second];
        for (int i = 0; i < Num; i++)
        {
            const UObject* Obj = TUObjectArray::GetObjectByIndex(i);
            if (!Obj || !Obj->Class || Obj->IsDefaultObject())
                continue;
            auto It = Instances.find((const UObject*)Obj->Class);
            if (It != Instances.end() && It->second.size() < 3)
                It->second.push_back(Obj);
        }
        for (size_t i = 0; i < Detail; i++)
            DumpClass(Out, Matched[i].second, Instances[(const UObject*)Matched[i].second]);
        fprintf(Out, "\n==== end ====\n\n");
        fclose(Out);
        OpenFile = nullptr;
        printf("[Syndicate] Countdown scan (%s): %zu classes, %zu event flag texts -> event-countdown-scan-%s.txt\n",
            EventLevel ? "event level" : "match start", Matched.size(), Flags.size(), Version);
    }

    inline bool RunSafe(bool EventLevel, long long EventAt, long long Now)
    {
        bool Ok = true;
        ++ErbiumProbing;
        __try
        {
            Run(EventLevel, EventAt, Now);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            Ok = false;
        }
        --ErbiumProbing;
        if (!Ok)
        {
            if (OpenFile)
            {
                fprintf(OpenFile, "\n(stopped after a bad read)\n");
                fclose(OpenFile);
                OpenFile = nullptr;
            }
            printf("[Syndicate] Countdown scan: stopped after a bad read; the file has what was found before it\n");
        }
        return Ok;
    }

    // From the live event tick: 15 seconds after the world is ready, and again 15 seconds after the event level
    // is loaded in an event match. Seasons 8 and later only; once each per match.
    inline void Tick(bool WorldReady, bool EventLevelLoaded, long long EventAt, long long Now)
    {
        static int Done = 0;
        static ULONGLONG ReadyAt = 0, LoadedAt = 0;
        if (Done >= 2 || VersionInfo.FortniteVersion < 8.0 || EventAt <= 0 || !WorldReady)
            return;
        const ULONGLONG NowMs = GetTickCount64();
        if (!ReadyAt)
            ReadyAt = NowMs;
        if (Done == 0 && NowMs - ReadyAt >= 15000)
        {
            Done = 1;
            RunSafe(false, EventAt, Now);
        }
        if (Done == 1 && EventLevelLoaded)
        {
            if (!LoadedAt)
                LoadedAt = NowMs;
            if (NowMs - LoadedAt >= 15000)
            {
                Done = 2;
                RunSafe(true, EventAt, Now);
            }
        }
    }
}
