#pragma once

#include "CoreMinimal.h"
#include "Containers/Ticker.h"
#include "EditorSubsystem.h"
#include "UObject/SoftObjectPath.h"
#include "AssetAliasSubsystem.generated.h"

class UFactory;
class UImportSubsystem;
struct FAssetData;

UCLASS()
class ASSETALIASEDITOR_API UAssetAliasSubsystem : public UEditorSubsystem
{
    GENERATED_BODY()

public:
    virtual void Initialize(FSubsystemCollectionBase& Collection) override;
    virtual void Deinitialize() override;

    FString FolderAlias(const FString& Path) const;
    bool SetFolderAlias(const FString& Path, const FString& Name);
    bool RenameFolder(const struct FContentBrowserItem& Item, const FString& Name);
    void SyncPinyin(const TArray<FSoftObjectPath>& Paths, bool bFolders = false);
    FString Translate(const FString& Text) const;
    FString Alias(const FSoftObjectPath& Asset) const;
    void SetAliasValue(const FSoftObjectPath& Asset, const FString& Name);
    FString DisplayName(const FSoftObjectPath& Asset) const;
    void SetLanguage(bool bChinese);
    bool IsChinese() const { return bChineseDisplay; }
    bool RenameEnglish(const FSoftObjectPath& Asset, const FString& EnglishName);
    void GenerateChineseAliases(const TArray<FSoftObjectPath>& Paths, bool bFolders = false);
    void GenerateChineseAlias(const FSoftObjectPath& Path);
    bool RenameAsset(const FSoftObjectPath& Asset, const FString& ChineseName, bool bConfirm = false);
    bool PreviewRename(const FSoftObjectPath& Asset, const FString& ChineseName, FSoftObjectPath& Target, FText& Error) const;
    bool ScanNaming(TArray<FString>& Issues, int32& AssetCount) const;
    void AddWord(const FString& Chinese, const FString& English);
    bool LoadDictionary();

private:
    bool ProcessStartupScan(float DeltaTime);
    FTSTicker::FDelegateHandle StartupTicker;
    TArray<FSoftObjectPath> StartupAssets;
    bool bCollectedStartupAssets = false;
    void UpdateDictionaryKeys();
    void SaveAliases();
    void HandlePostImport(UFactory* Factory, UObject* CreatedObject);
    bool ProcessPendingImports(float DeltaTime);
    bool RenameObject(UObject* Asset, const FString& ChineseName, const FString& EnglishName = FString(), bool bConfirm = false);
    bool BuildRenamePlan(const FAssetData& Data, const FString& ChineseName, const FString& EnglishName, FSoftObjectPath& Target, FText& Error, bool bExactTarget = false) const;
    void HandleAssetRenamed(const FAssetData& AssetData, const FString& OldObjectPath);
    void HandleAssetRemoved(const FAssetData& AssetData);

    TMap<FString, FString> EnglishOverrides;
    mutable TMap<FString, FString> ArgosTranslations;
    bool bChineseAliasBatchActive = false;
    bool bShuttingDown = false;
    TMap<FString, FString> Dictionary;
    TArray<FString> DictionaryKeys;
    TMap<FString, FString> Aliases;
    TMap<FString, FString> FolderAliases;
    TMap<TWeakObjectPtr<UObject>, FString> PendingImports;
    TWeakObjectPtr<UImportSubsystem> Imports;
    struct FImportNamingState
    {
        FCriticalSection Mutex;
        TMap<FString, FString> Dictionary;
        TMap<FString, FString> AliasesByName;
    };
    TSharedPtr<FImportNamingState, ESPMode::ThreadSafe> ImportNamingState;
    FDelegateHandle ImportNamingHandle;
    FDelegateHandle PostImportHandle;
    FDelegateHandle CreatedHandle;
    FTSTicker::FDelegateHandle ImportTickerHandle;
    FDelegateHandle AssetRenamedHandle;
    FDelegateHandle AssetRemovedHandle;
    bool bChineseDisplay = true;
    bool bAliasesDirty = false;
};
