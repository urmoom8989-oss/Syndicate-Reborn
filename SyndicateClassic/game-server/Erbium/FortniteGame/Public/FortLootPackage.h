#pragma once
#include "../../pch.h"
#include "FortInventory.h"
#include "FortGameStateAthena.h"
#include "../../Engine/Public/DataTable.h"

struct FFortGameFeatureLootTableData
{
public:
    TSoftObjectPtr<UDataTable> LootTierData;
    TSoftObjectPtr<UDataTable> LootPackageData;
};

struct CountThresholdMap
{
public:
    uint8_t Padding[0x20];

    operator TSoftObjectPtr<UDataTable>()
    {
        return *(TSoftObjectPtr<UDataTable>*)this;
    }

    const UDataTable* Get()
    {
        return ((TSoftObjectPtr<UDataTable>*)this)->Get();
    }
};

struct FFortGameFeatureLootTableData_UE53
{
public:
    CountThresholdMap LootTierData;
    CountThresholdMap LootPackageData;
};


struct FFortLootPackageData
{
public:
    USCRIPTSTRUCT_COMMON_MEMBERS(FFortLootPackageData);

    DEFINE_STRUCT_PROP(LootPackageID, FName);
    DEFINE_STRUCT_PROP(Weight, float);
    DEFINE_STRUCT_PROP(LootPackageCall, FString);
    DEFINE_STRUCT_PROP(ItemDefinition, TSoftObjectPtr<UFortItemDefinition>);
    DEFINE_STRUCT_PROP(Count, int32);
    DEFINE_STRUCT_PROP(LootPackageCategory, int);
    DEFINE_STRUCT_PROP(MinWorldLevel, int);
    DEFINE_STRUCT_PROP(MaxWorldLevel, int);
};


struct FFortLootTierData
{
public:
    USCRIPTSTRUCT_COMMON_MEMBERS(FFortLootTierData);

    DEFINE_STRUCT_PROP(NumLootPackageDrops, float);
    DEFINE_STRUCT_PROP(TierGroup, FName);
    DEFINE_STRUCT_PROP(LootTier, int);
    DEFINE_STRUCT_PROP(Weight, float);
    DEFINE_STRUCT_PROP(LootPackage, FName);
    DEFINE_STRUCT_PROP(LootPackageCategoryWeightArray, TArray<int32>);
    DEFINE_STRUCT_PROP(LootPackageCategoryMinArray, TArray<int32>);
    DEFINE_STRUCT_PROP(LootPackageCategoryMaxArray, TArray<int32>);
};


//inline TArray<FFortLootTierData*> TierDataAllGroups;
//inline TArray<FFortLootPackageData*> LPGroupsAll;
inline std::map<int32, TArray<FFortLootTierData*>> TierDataMap;
inline std::map<int32, TArray<FFortLootPackageData*>> LootPackageMap;
// Chapter 2 (Fortnite 11.00+), FortLootPackage.cpp: is the item in the season's real loot pool (always true before 11)?
bool SyndicateInChapter2LootPool(const UObject* Item);
bool SyndicateVaultedThisSeason(const UObject* Item);
UObject* SyndicateBatmanGrapnel(); // Season X Grapnel Gun definition, or nullptr
// Chapter 2 with Settings > Modded "Chapter 1 AR and pump" on: the Chapter 1 AR/pump of the same rarity, else Item.
UObject* SyndicateClassicArPumpSwap(UObject* Item);
// Remade limited-time modes (FortLootPackage.cpp): a mode whose playlist this build does not have runs as Solo with
// the mode's rule. Set by SyndicatePlaylist() (FortGameMode.cpp) when it falls back to Solo.
enum class ESyndicateRemade : uint8_t { None, Snipers, SolidGold, Close, Blitz };
extern ESyndicateRemade SyndicateRemade;
void SyndicateSetRemadeFromPlaylist(const wchar_t* Playlist);
UObject* SyndicateRemadeSwap(UObject* Item); // the weapon a loot roll gives under the remade mode's rule, else Item
bool SyndicateRemadeAllows(const UObject* Gun); // whether a bot may use the gun under the remade mode's rule

template <typename T>
static T* PickWeighted(TArray<T*>& Map, float (*RandFunc)(float), bool bCheckZero = true)
    {
    float TotalWeight = std::accumulate(Map.begin(), Map.end(), 0.0f, [&](float acc, T*& p)
    { return acc + p->Weight; });
    float RandomNumber = RandFunc(TotalWeight);

    for (auto& Element : Map)
    {
        float Weight = Element->Weight;
        if (bCheckZero && Weight == 0)
            continue;

        if (RandomNumber <= Weight) return Element;

        RandomNumber -= Weight;
    }

    return nullptr;
}

template <typename T>
static T* PickWeighted(std::vector<T*>& Map, float (*RandFunc)(float), bool bCheckZero = true)
{
    float TotalWeight = std::accumulate(Map.begin(), Map.end(), 0.0f, [&](float acc, T*& p)
        { return acc + p->Weight; });
    float RandomNumber = RandFunc(TotalWeight);

    for (auto& Element : Map)
    {
        float Weight = Element->Weight;
        if (bCheckZero && Weight == 0)
            continue;

        if (RandomNumber <= Weight) return Element;

        RandomNumber -= Weight;
    }

    return nullptr;
}

class UBGAConsumableWrapperItemDefinition : public UFortItemDefinition
{
public:
    UCLASS_COMMON_MEMBERS(UBGAConsumableWrapperItemDefinition);

    DEFINE_PROP(ConsumableClass, TSoftClassPtr<UClass>);
};

class ABGAConsumableSpawner : public AActor
{
public:
    UCLASS_COMMON_MEMBERS(ABGAConsumableSpawner);

    DEFINE_PROP(SpawnLootTierGroup, FName);
};

class UFortLootPackage
{
public:
    static void SetupLDSForPackage(TArray<FFortItemEntry*>&, SDK::FName, int, FName, int WorldLevel = ((AFortGameStateAthena*)UWorld::GetWorld()->GameState)->WorldLevel, ABuildingContainer* = nullptr);
    static void ChooseLootForContainer(TArray<FFortItemEntry*>&, FName, int = -1, int = ((AFortGameStateAthena*)UWorld::GetWorld()->GameState)->WorldLevel, ABuildingContainer* = nullptr);
    static void SpawnFloorLootForContainer(const UClass*);
    static bool SpawnLootHook(ABuildingContainer*);
    static void SpawnLoot(FName&, FVector);
    static void SpawnConsumableActor(ABGAConsumableSpawner*);

    InitHooks;
};