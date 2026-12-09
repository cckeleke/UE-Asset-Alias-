#include "AssetAliasSubsystem.h"
#include "ContentBrowserDataSubsystem.h"
#include "Misc/AutomationTest.h"
#include "Dialog/SCustomDialog.h"
#include "Widgets/Input/SMultiLineEditableTextBox.h"
#include "Widgets/Layout/SBox.h"

#include "AssetAliasBrowserView.h"
#include "Algo/AnyOf.h"
#include "Misc/MessageDialog.h"
#include "Misc/ScopeLock.h"
#include "ContentBrowserItem.h"
#include "AssetAliasArgos.h"
#include "Async/Async.h"
#include "AssetRegistry/AssetData.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetToolsModule.h"
#include "AssetRegistry/ARFilter.h"
#include "AssetTextFilter.h"
#include "Misc/ScopeRWLock.h"
#include "Editor.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Containers/StringConv.h"
#include "Containers/Ticker.h"
#include "Dom/JsonObject.h"
#include "HAL/FileManager.h"
#include "Interfaces/IPluginManager.h"
#include "InterchangeManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Guid.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "Misc/SecureHash.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "Subsystems/ImportSubsystem.h"
#include "Subsystems/SubsystemCollection.h"
#include "UObject/ObjectRedirector.h"
#include "UObject/Package.h"
#include "UObject/UObjectGlobals.h"

DEFINE_LOG_CATEGORY_STATIC(LogAssetAlias, Log, All);

namespace
{
FString AliasStorePath()
{
    return FPaths::ProjectSavedDir() / TEXT("AssetAlias/Aliases.json");
}

FString ProjectDictionaryPath()
{
    return FPaths::ProjectConfigDir() / TEXT("AssetAliasDictionary.json");
}

bool LoadStringMap(const FString& Path, TMap<FString, FString>& Out)
{
    FString Text;
    TSharedPtr<FJsonObject> Root;
    if (!FFileHelper::LoadFileToString(Text, *Path) ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Root) || !Root.IsValid())
    {
        return false;
    }

    TMap<FString, FString> Entries;
    for (const auto& Pair : Root->Values)
    {
        FString Value;
        if (Pair.Key.IsEmpty() || !Pair.Value.IsValid() || !Pair.Value->TryGetString(Value))
        {
            return false;
        }
        Entries.Add(FString(FStringView(Pair.Key)), MoveTemp(Value));
    }
    Out = MoveTemp(Entries);
    return true;
}

bool SaveStringMap(const FString& Path, const TMap<FString, FString>& Entries)
{
    IFileManager& Files = IFileManager::Get();
    Files.MakeDirectory(*FPaths::GetPath(Path), true);

    TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
    TArray<FString> Keys;
    Entries.GetKeys(Keys);
    Keys.Sort();
    for (const FString& Key : Keys)
    {
        Root->SetStringField(Key, Entries.FindChecked(Key));
    }

    FString Text;
    if (!FJsonSerializer::Serialize(Root, TJsonWriterFactory<>::Create(&Text)))
    {
        return false;
    }

    const FString Temp = Path + TEXT(".") + FGuid::NewGuid().ToString(EGuidFormats::Digits) + TEXT(".tmp");
    const bool bWrote = FFileHelper::SaveStringToFile(Text, *Temp, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
    if (bWrote && Files.Move(*Path, *Temp, true, false, false, true))
    {
        return true;
    }
    Files.Delete(*Temp, false, false, true);
    return false;
}

bool IsAsciiAlnum(TCHAR Ch)
{
    return (Ch >= TEXT('A') && Ch <= TEXT('Z')) || (Ch >= TEXT('a') && Ch <= TEXT('z')) ||
        (Ch >= TEXT('0') && Ch <= TEXT('9'));
}

bool ContainsHan(FStringView Text)
{
    for (int32 Index = 0; Index < Text.Len(); ++Index)
    {
        uint32 Ch = static_cast<uint32>(Text[Index]);
        if (Ch >= 0xD800 && Ch <= 0xDBFF && Index + 1 < Text.Len())
        {
            const uint32 Low = static_cast<uint32>(Text[Index + 1]);
            if (Low >= 0xDC00 && Low <= 0xDFFF)
            {
                Ch = 0x10000 + ((Ch - 0xD800) << 10) + (Low - 0xDC00);
                ++Index;
            }
        }
        if (Ch == 0x3007 || (Ch >= 0x3400 && Ch <= 0x9FFF) || (Ch >= 0xF900 && Ch <= 0xFAFF) ||
            (Ch >= 0x20000 && Ch <= 0x2FA1F) || (Ch >= 0x30000 && Ch <= 0x323AF))
        {
            return true;
        }
    }
    return false;
}

void AppendToken(FString& Out, FStringView Token)
{
    bool bPendingSeparator = !Out.IsEmpty();
    for (const TCHAR Ch : Token)
    {
        if (IsAsciiAlnum(Ch))
        {
            if (bPendingSeparator)
            {
                Out.AppendChar(TEXT('_'));
            }
            Out.AppendChar(Ch);
            bPendingSeparator = false;
        }
        else
        {
            bPendingSeparator = !Out.IsEmpty();
        }
    }
}

bool IsUsableDictionaryEntry(const FString& Chinese, const FString& English)
{
    if (!ContainsHan(Chinese))
    {
        return false;
    }
    bool bHasAsciiWord = false;
    for (const TCHAR Ch : English)
    {
        if (static_cast<uint32>(Ch) > 0x7F)
        {
            return false;
        }
        bHasAsciiWord |= IsAsciiAlnum(Ch);
    }
    return bHasAsciiWord;
}

bool IsTopLevelAsset(const UObject* Object)
{
    return IsValid(Object) && Object->GetOuter() == Object->GetOutermost() && Object->IsAsset() &&
        !Object->IsA<UObjectRedirector>() && !Object->HasAnyFlags(RF_Transient) &&
        !Object->GetOutermost()->HasAnyPackageFlags(PKG_PlayInEditor);
}

FString MakeEncodedName(const FString& Translation, const FString& Folder, const FString& Alias)
{
    const FString Seed = Folder.ToLower() + TEXT("|") + Alias;
    const FTCHARToUTF8 Bytes(*Seed);
    const FString Code = FSHA1::HashBuffer(Bytes.Get(), Bytes.Length()).ToString().Left(12);
    return Translation.Left(80) + TEXT("_") + Code;
}
}

namespace
{
class FAliasSearchHandler final : public IAssetTextFilterHandler
{
public:
    void Update(const TMap<FString, FString>& Assets, const TMap<FString, FString>& Folders)
    {
        FWriteScopeLock Guard(Lock);
        AssetAliases = Assets;
        FolderAliases = Folders;
    }

    bool HandleTextFilterValue(const FContentBrowserItem& Item, const FTextFilterString& Value,
        ETextFilterTextComparisonMode Mode, bool& bMatch) override
    {
        if (Item.IsTemporary()) { return false; }
        FReadScopeLock Guard(Lock);
        const FString Path = Item.GetInternalPath().ToString();
        const FString* Alias = Item.IsFolder() ? FolderAliases.Find(Path.ToLower()) : AssetAliases.Find(Path);
        // Only claim positive alias matches. Native matching handles every other term.
        bMatch = Alias && !Alias->IsEmpty() && TextFilterUtils::TestBasicStringExpression(FTextFilterString(*Alias), Value, Mode);
        return bMatch;
    }

    bool HandleTextFilterKeyValue(const FContentBrowserItem&, const FName&, const FTextFilterString&,
        ETextFilterComparisonOperation, ETextFilterTextComparisonMode, bool&) override
    {
        return false;
    }

private:
    FRWLock Lock;
    TMap<FString, FString> AssetAliases;
    TMap<FString, FString> FolderAliases;
};

FAliasSearchHandler AliasSearch;
}

void UAssetAliasSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
    Super::Initialize(Collection);
    ImportNamingState = MakeShared<FImportNamingState, ESPMode::ThreadSafe>();
    LoadDictionary();
    LoadStringMap(FPaths::ProjectSavedDir() / TEXT("AssetAlias/FolderAliases.json"), FolderAliases);
    LoadStringMap(FPaths::ProjectSavedDir() / TEXT("AssetAlias/EnglishOverrides.json"), EnglishOverrides);

    const FString Path = AliasStorePath();
    if (FPaths::FileExists(Path) && !LoadStringMap(Path, Aliases))
    {
        UE_LOG(LogAssetAlias, Warning, TEXT("Could not read the alias file: %s"), *Path);
    }

    AliasSearch.Update(Aliases, FolderAliases);
    AliasSearch.RegisterHandler();

    IAssetRegistry& Registry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();
    AssetRenamedHandle = Registry.OnAssetRenamed().AddUObject(this, &UAssetAliasSubsystem::HandleAssetRenamed);
    AssetRemovedHandle = Registry.OnAssetRemoved().AddUObject(this, &UAssetAliasSubsystem::HandleAssetRemoved);

    if (!FParse::Param(FCommandLine::Get(), TEXT("AssetAliasSeedStartupScan")))
    {
        ImportNamingHandle = UInterchangeManager::GetInterchangeManager().OnSanitizeName.AddLambda(
            [State = ImportNamingState](FString& Name, ESanitizeNameTypeFlags Flags)
            {
                constexpr auto AssetFlags = ESanitizeNameTypeFlags::ObjectName | ESanitizeNameTypeFlags::ObjectPath | ESanitizeNameTypeFlags::LongPackage;
                if (Flags != AssetFlags || !ContainsHan(Name)) { return; }
                FScopeLock Lock(&State->Mutex);
                FString Stem;
                AppendToken(Stem, State->Dictionary.FindRef(Name));
                if (Stem.IsEmpty()) { AppendToken(Stem, Name); }
                if (Stem.IsEmpty()) { Stem = TEXT("Asset"); }
                const FString Encoded = MakeEncodedName(Stem, TEXT("Interchange"), Name);
                State->AliasesByName.Add(Encoded, Name);
                Name = Encoded;
            });
    }

    Imports = Collection.InitializeDependency<UImportSubsystem>();
    if (UImportSubsystem* ImportSubsystem = Imports.Get())
    {
        if (!FParse::Param(FCommandLine::Get(), TEXT("AssetAliasSeedStartupScan")))
        {
            CreatedHandle = Registry.OnInMemoryAssetCreated().AddWeakLambda(this, [this](UObject* Object)
            {
                if (IsInGameThread() && IsValid(Object) && Object->GetOutermost()->GetName().StartsWith(TEXT("/Game/")))
                {
                    HandlePostImport(nullptr, Object);
                }
            });
            PostImportHandle = ImportSubsystem->OnAssetPostImport.AddUObject(this, &UAssetAliasSubsystem::HandlePostImport);
        }
    }
    if (!IsRunningCommandlet() && !FParse::Param(FCommandLine::Get(), TEXT("AssetAliasSkipStartupScan")))
    {
        StartupTicker = FTSTicker::GetCoreTicker().AddTicker(
            FTickerDelegate::CreateUObject(this, &UAssetAliasSubsystem::ProcessStartupScan), 0.2f);
    }
}

bool UAssetAliasSubsystem::ProcessStartupScan(float)
{
    IAssetRegistry& Registry = FAssetRegistryModule::GetRegistry();
    if (!GEditor || GEditor->PlayWorld || Registry.IsLoadingAssets() || UInterchangeManager::IsImporting())
    {
        return true;
    }

    if (!bCollectedStartupAssets)
    {
        FARFilter Filter;
        Filter.PackagePaths.Add(FName(TEXT("/Game")));
        Filter.bRecursivePaths = true;
        Filter.bIncludeOnlyOnDiskAssets = true;
        TArray<FAssetData> Assets;
        Registry.GetAssets(Filter, Assets);
        for (const FAssetData& Data : Assets)
        {
            if (!Data.IsRedirector() && !FPackageName::IsLocalizedPackage(Data.PackageName.ToString()) &&
                ContainsHan(Data.AssetName.ToString()))
            {
                StartupAssets.Add(Data.GetSoftObjectPath());
            }
        }
        bCollectedStartupAssets = true;
        UE_LOG(LogAssetAlias, Display, TEXT("Startup scan queued %d existing assets."), StartupAssets.Num());
    }

    if (StartupAssets.IsEmpty())
    {
        StartupTicker.Reset();
        return false;
    }

    const FSoftObjectPath Path = StartupAssets.Pop(EAllowShrinking::No);
    if (RenameAsset(Path, Path.GetAssetName()))
    {
        UE_LOG(LogAssetAlias, Display, TEXT("Converted existing asset %s. Save the modified packages to keep the conversion."), *Path.ToString());
    }
    else
    {
        UE_LOG(LogAssetAlias, Warning, TEXT("Could not convert existing asset %s."), *Path.ToString());
    }
    return true;
}

void UAssetAliasSubsystem::Deinitialize()
{
    AliasSearch.UnregisterHandler();
    if (ImportNamingHandle.IsValid())
    {
        UInterchangeManager::GetInterchangeManager().OnSanitizeName.Remove(ImportNamingHandle);
    }
    ImportNamingState.Reset();
    bShuttingDown = true;
    FTSTicker::RemoveTicker(StartupTicker);
    StartupTicker.Reset();
    StartupAssets.Reset();
    if (UImportSubsystem* ImportSubsystem = Imports.Get())
    {
        ImportSubsystem->OnAssetPostImport.Remove(PostImportHandle);
    }
    if (ImportTickerHandle.IsValid())
    {
        FTSTicker::RemoveTicker(ImportTickerHandle);
        ImportTickerHandle.Reset();
    }
    PendingImports.Reset();
    if (FAssetRegistryModule* Module = FModuleManager::GetModulePtr<FAssetRegistryModule>(TEXT("AssetRegistry")))
    {
        if (IAssetRegistry* Registry = Module->TryGet())
        {
            Registry->OnInMemoryAssetCreated().Remove(CreatedHandle);
            Registry->OnAssetRenamed().Remove(AssetRenamedHandle);
            Registry->OnAssetRemoved().Remove(AssetRemovedHandle);
        }
    }
    SaveAliases();
    Super::Deinitialize();
}

bool UAssetAliasSubsystem::LoadDictionary()
{
    const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("AssetAlias"));
    TMap<FString, FString> Updated;
    const FString DefaultPath = Plugin.IsValid() ? Plugin->GetBaseDir() / TEXT("Config/AssetAliasDictionary.json") : FString();
    if (DefaultPath.IsEmpty() || !LoadStringMap(DefaultPath, Updated))
    {
        UE_LOG(LogAssetAlias, Warning, TEXT("Could not load the default dictionary: %s"), *DefaultPath);
        return false;
    }

    const FString OverridePath = ProjectDictionaryPath();
    if (FPaths::FileExists(OverridePath))
    {
        TMap<FString, FString> Overrides;
        if (!LoadStringMap(OverridePath, Overrides))
        {
            UE_LOG(LogAssetAlias, Warning, TEXT("Invalid dictionary JSON: %s"), *OverridePath);
            if (!Dictionary.IsEmpty())
            {
                return false;
            }
        }
        for (const auto& Pair : Overrides)
        {
            if (IsUsableDictionaryEntry(Pair.Key, Pair.Value))
            {
                Updated.Add(Pair.Key, Pair.Value);
            }
            else
            {
                UE_LOG(LogAssetAlias, Warning, TEXT("Ignoring invalid dictionary entry: %s"), *Pair.Key);
            }
        }
    }
    Dictionary = MoveTemp(Updated);
    UpdateDictionaryKeys();
    return true;
}

void UAssetAliasSubsystem::UpdateDictionaryKeys()
{
    if (ImportNamingState)
    {
        FScopeLock Lock(&ImportNamingState->Mutex);
        ImportNamingState->Dictionary = Dictionary;
    }
    Dictionary.GetKeys(DictionaryKeys);
    DictionaryKeys.Sort([](const FString& A, const FString& B)
    {
        return A.Len() == B.Len() ? A.Compare(B) < 0 : A.Len() > B.Len();
    });
}

void UAssetAliasSubsystem::AddWord(const FString& Chinese, const FString& English)
{
    if (!IsUsableDictionaryEntry(Chinese, English))
    {
        UE_LOG(LogAssetAlias, Warning, TEXT("A dictionary entry needs a Chinese key and an ASCII English value."));
        return;
    }

    const FString Path = ProjectDictionaryPath();
    TMap<FString, FString> Overrides;
    if (FPaths::FileExists(Path) && !LoadStringMap(Path, Overrides))
    {
        UE_LOG(LogAssetAlias, Warning, TEXT("Fix the dictionary JSON before adding words: %s"), *Path);
        return;
    }
    Overrides.Add(Chinese, English);
    if (!SaveStringMap(Path, Overrides))
    {
        UE_LOG(LogAssetAlias, Warning, TEXT("Could not save the dictionary: %s"), *Path);
        return;
    }
    Dictionary.Add(Chinese, English);
    UpdateDictionaryKeys();
}

FString UAssetAliasSubsystem::Translate(const FString& Text) const
{
    const FStringView Input(Text);
    FString Result;
    for (int32 Index = 0; Index < Input.Len();)
    {
        const FStringView Tail = Input.RightChop(Index);
        const FString* Match = DictionaryKeys.FindByPredicate([Tail](const FString& Key)
        {
            return Tail.StartsWith(FStringView(Key), ESearchCase::CaseSensitive);
        });
        if (Match)
        {
            AppendToken(Result, Dictionary.FindChecked(*Match));
            Index += Match->Len();
            continue;
        }

        const int32 Start = Index++;
        if (IsAsciiAlnum(Input[Start]))
        {
            while (Index < Input.Len() && IsAsciiAlnum(Input[Index]))
            {
                ++Index;
            }
            AppendToken(Result, Input.Mid(Start, Index - Start));
        }
    }
    return Result.IsEmpty() ? FString(TEXT("Asset")) : Result;
}

FString UAssetAliasSubsystem::FolderAlias(const FString& Path) const
{
    return FolderAliases.FindRef(Path.ToLower());
}

bool UAssetAliasSubsystem::SetFolderAlias(const FString& Path, const FString& Name)
{
    if (!Path.StartsWith(TEXT("/Game/")) || Name.IsEmpty()) { return false; }
    auto Updated = FolderAliases;
    Updated.Add(Path.ToLower(), Name);
    if (!SaveStringMap(FPaths::ProjectSavedDir() / TEXT("AssetAlias/FolderAliases.json"), Updated)) { return false; }
    FolderAliases = MoveTemp(Updated);
    AliasSearch.Update(Aliases, FolderAliases);
    FAssetAliasBrowserView::RefreshAll();
    return true;
}

bool UAssetAliasSubsystem::RenameFolder(const FContentBrowserItem& Item, const FString& Name)
{
    if (Name == Item.GetItemName().ToString()) { return true; }
    const FString Target = FPaths::GetPath(Item.GetInternalPath().ToString()) / Name;
    if (Algo::AnyOf(Target, [](TCHAR C) { return C > 127; }) || !Item.CanRename(&Name)) { return false; }
    const FString OldPath = Item.GetInternalPath().ToString().ToLower();
    FContentBrowserItem NewItem;
    if (!Item.Rename(Name, &NewItem)) { return false; }
    if (!NewItem.IsFolder() || NewItem.GetInternalPath().IsNone()) { return true; }
    const FString NewPath = NewItem.GetInternalPath().ToString().ToLower();
    auto Updated = FolderAliases;
    for (const auto& Pair : FolderAliases)
    {
        if (Pair.Key == OldPath || Pair.Key.StartsWith(OldPath + TEXT("/")))
        {
            Updated.Remove(Pair.Key);
            Updated.Add(NewPath + Pair.Key.Mid(OldPath.Len()), Pair.Value);
        }
    }
    FolderAliases = MoveTemp(Updated);
    AliasSearch.Update(Aliases, FolderAliases);
    if (!SaveStringMap(FPaths::ProjectSavedDir() / TEXT("AssetAlias/FolderAliases.json"), FolderAliases))
    {
        UE_LOG(LogAssetAlias, Warning, TEXT("Could not save folder aliases after rename."));
    }
    FAssetAliasBrowserView::RefreshAll();
    return true;
}

FString UAssetAliasSubsystem::Alias(const FSoftObjectPath& Asset) const
{
    const FString* Name = Aliases.Find(Asset.GetWithoutSubPath().ToString());
    return Name ? *Name : FString();
}

void UAssetAliasSubsystem::SetAliasValue(const FSoftObjectPath& Asset, const FString& Name)
{
    if (!Asset.IsValid())
    {
        return;
    }

    const FString Key = Asset.GetWithoutSubPath().ToString();
    if (Name.IsEmpty())
    {
        bAliasesDirty |= Aliases.Remove(Key) > 0;
    }
    else
    {
        const FString* Previous = Aliases.Find(Key);
        if (!Previous || !Previous->Equals(Name, ESearchCase::CaseSensitive))
        {
            Aliases.Add(Key, Name);
            bAliasesDirty = true;
        }
    }
    if (bAliasesDirty)
    {
        SaveAliases();
        FAssetAliasBrowserView::RefreshAll();
    }
}

void UAssetAliasSubsystem::SaveAliases()
{
    if (bAliasesDirty)
    {
        AliasSearch.Update(Aliases, FolderAliases);
        const FString Path = AliasStorePath();
        if (SaveStringMap(Path, Aliases))
        {
            bAliasesDirty = false;
        }
        else
        {
            UE_LOG(LogAssetAlias, Warning, TEXT("Could not save the alias file: %s"), *Path);
        }
    }
}

FString UAssetAliasSubsystem::DisplayName(const FSoftObjectPath& Asset) const
{
    if (bChineseDisplay)
    {
        const FString Name = Alias(Asset);
        if (!Name.IsEmpty())
        {
            return Name;
        }
    }
    return Asset.GetAssetName();
}

void UAssetAliasSubsystem::SetLanguage(bool bChinese)
{
    if (bChineseDisplay != bChinese)
    {
        bChineseDisplay = bChinese;
        FAssetAliasBrowserView::RefreshAll();
    }
}

void UAssetAliasSubsystem::HandlePostImport(UFactory* Factory, UObject* CreatedObject)
{
    if (!IsValid(CreatedObject) || CreatedObject->HasAnyFlags(RF_Transient))
    {
        return;
    }
    const FString ChineseName = CreatedObject->GetName();
    if (!ContainsHan(ChineseName))
    {
        if (!Factory && ImportNamingState && IsTopLevelAsset(CreatedObject))
        {
            FString Original;
            {
                FScopeLock Lock(&ImportNamingState->Mutex);
                Original = ImportNamingState->AliasesByName.FindRef(ChineseName);
            }
            const FSoftObjectPath AssetPath(CreatedObject);
            // Import callbacks can also report an existing object. Preserve its edited alias.
            if (!Original.IsEmpty() && Alias(AssetPath).IsEmpty())
            {
                SetAliasValue(AssetPath, Original);
            }
        }
        return;
    }

    // Legacy factories can broadcast before AssetCreated. Interchange also finalizes a batch after individual events.
    PendingImports.Add(TWeakObjectPtr<UObject>(CreatedObject), ChineseName);
    if (!ImportTickerHandle.IsValid())
    {
        ImportTickerHandle = FTSTicker::GetCoreTicker().AddTicker(
            FTickerDelegate::CreateUObject(this, &UAssetAliasSubsystem::ProcessPendingImports));
    }
}

bool UAssetAliasSubsystem::ProcessPendingImports(float)
{
    IAssetRegistry& Registry = FAssetRegistryModule::GetRegistry();
    if (Registry.IsLoadingAssets() || UInterchangeManager::IsImporting())
    {
        return true;
    }

    TMap<TWeakObjectPtr<UObject>, FString> Batch = MoveTemp(PendingImports);
    PendingImports.Reset();
    for (const auto& Pair : Batch)
    {
        UObject* Object = Pair.Key.Get();
        if (IsTopLevelAsset(Object) && Object->GetName() == Pair.Value && !RenameObject(Object, Pair.Value))
        {
            UE_LOG(LogAssetAlias, Warning, TEXT("Could not assign an English asset name to %s"), *Object->GetPathName());
        }
    }

    if (!PendingImports.IsEmpty())
    {
        return true;
    }
    ImportTickerHandle.Reset();
    return false;
}

bool UAssetAliasSubsystem::RenameAsset(const FSoftObjectPath& Asset, const FString& ChineseName, bool bConfirm)
{
    if (!Asset.IsValid() || !Asset.GetSubPathString().IsEmpty() || ChineseName.IsEmpty())
    {
        return false;
    }
    const FAssetData Data = FAssetRegistryModule::GetRegistry().GetAssetByObjectPath(Asset);
    return Data.IsValid() && !Data.IsRedirector() && RenameObject(Data.GetAsset(), ChineseName, FString(), bConfirm);
}

bool UAssetAliasSubsystem::RenameEnglish(const FSoftObjectPath& Asset, const FString& EnglishName)
{
    const FString Name = EnglishName.TrimStartAndEnd();
    if (Name.IsEmpty() || Algo::AnyOf(Name, [](TCHAR C) { return C > 127; }) || !Asset.IsValid() || !Asset.GetSubPathString().IsEmpty())
    {
        return false;
    }
    const FAssetData Data = FAssetRegistryModule::GetRegistry().GetAssetByObjectPath(Asset);
    return Data.IsValid() && !Data.IsRedirector() && RenameObject(Data.GetAsset(), Alias(Asset), Name);
}

bool UAssetAliasSubsystem::PreviewRename(const FSoftObjectPath& Asset, const FString& ChineseName,
    FSoftObjectPath& Target, FText& Error) const
{
    return BuildRenamePlan(FAssetRegistryModule::GetRegistry().GetAssetByObjectPath(Asset), ChineseName, FString(), Target, Error);
}

bool UAssetAliasSubsystem::BuildRenamePlan(const FAssetData& Data, const FString& ChineseName,
    const FString& EnglishName, FSoftObjectPath& Target, FText& Error, bool bExactTarget) const
{
    Target.Reset();
    Error = FText::GetEmpty();
    const auto Fail = [&Error](const FText& Reason) { Error = Reason; return false; };
    if (!Data.IsValid() || Data.IsRedirector())
    {
        return Fail(NSLOCTEXT("AssetAlias", "InvalidRenameSource", "资产不存在或是重定向器。"));
    }
    const FString OldPackage = Data.PackageName.ToString();
    const FString Folder = FPackageName::GetLongPackagePath(OldPackage);
    if (Algo::AnyOf(Folder, [](TCHAR C) { return C > 127; }) || !FPackageName::IsValidLongPackageName(OldPackage) || FPackageName::IsLocalizedPackage(OldPackage))
    {
        return Fail(NSLOCTEXT("AssetAlias", "InvalidRenameFolder", "资产所在文件夹不支持英文同步。"));
    }
    FString Stem;
    if (!EnglishName.IsEmpty())
    {
        AppendToken(Stem, EnglishName);
        if (Stem.IsEmpty()) { return Fail(NSLOCTEXT("AssetAlias", "InvalidStem", "英文名没有可用字符。")); }
    }
    else
    {
        if (!Dictionary.Contains(ChineseName) && ContainsHan(ChineseName) && AssetAliasArgos::HasModel(TEXT("zh"), TEXT("en")))
        {
            if (const FString* Cached = ArgosTranslations.Find(ChineseName))
            {
                Stem = *Cached;
            }
            else
            {
                TArray<FString> Results;
                FString TranslationError;
                if (AssetAliasArgos::Translate(TEXT("zh"), TEXT("en"), {ChineseName}, Results, TranslationError) &&
                    !ContainsHan(Results[0]))
                {
                    AppendToken(Stem, Results[0]);
                    if (!Stem.IsEmpty()) { ArgosTranslations.Add(ChineseName, Stem); }
                }
                if (!TranslationError.IsEmpty()) { UE_LOG(LogAssetAlias, Warning, TEXT("Argos: %s"), *TranslationError); }
            }
        }
        if (Stem.IsEmpty()) { Stem = Translate(ChineseName); }
    }
    const FString Base = MakeEncodedName(Stem, Folder, ChineseName);
    const FString CurrentName = Data.AssetName.ToString();
    const FString Prefix = Base + TEXT("_");
    if (CurrentName.Equals(Base, ESearchCase::CaseSensitive) ||
        (!bExactTarget && CurrentName.StartsWith(Prefix, ESearchCase::CaseSensitive) && CurrentName.Mid(Prefix.Len()).IsNumeric()))
    {
        Target = Data.GetSoftObjectPath();
        return true;
    }
    if (FAssetToolsModule::GetModule().Get().IsAssetReadOnly(Data))
    {
        return Fail(NSLOCTEXT("AssetAlias", "ReadOnlyRename", "资产是只读的。"));
    }
    IAssetRegistry& Registry = FAssetRegistryModule::GetRegistry();
    for (int32 Number = 1; Number <= (bExactTarget ? 1 : 1024); ++Number)
    {
        const FString Name = Number == 1 ? Base : FString::Printf(TEXT("%s_%d"), *Base, Number);
        const FString Package = Folder / Name;
        const FString Path = Package + TEXT(".") + Name;
        if (!FPackageName::IsValidObjectPath(Path, &Error)) { return false; }
        const FSoftObjectPath Candidate(Path);
        if (bExactTarget) { Target = Candidate; }
        if (!Registry.GetAssetByObjectPath(Candidate).IsValid() && !FindPackage(nullptr, *Package) &&
            !FPackageName::DoesPackageExist(Package) && (!bExactTarget || !Registry.PathExists(FName(*Package))))
        {
            Target = Candidate;
            return true;
        }
    }
    return Fail(NSLOCTEXT("AssetAlias", "RenameCollision", "没有可用的目标名称。"));
}


namespace
{
FString PinyinStem(const FString& Name)
{
    static const TMap<uint32, FString> Readings = []
    {
        TMap<uint32, FString> Result;
        const auto Plugin = IPluginManager::Get().FindPlugin(TEXT("AssetAlias"));
        TArray<FString> Lines;
        if (Plugin && FFileHelper::LoadFileToStringArray(Lines, *(Plugin->GetBaseDir() / TEXT("Resources/Pinyin/pinyin.txt"))))
        {
            Result.Reserve(Lines.Num());
            for (const FString& Line : Lines)
            {
                FString Hex, Reading;
                if (!Line.StartsWith(TEXT("#")) && Line.Split(TEXT(" "), &Hex, &Reading))
                {
                    Result.Add(static_cast<uint32>(FCString::Strtoui64(*Hex, nullptr, 16)), MoveTemp(Reading));
                }
            }
        }
        return Result;
    }();
    FString Result;
    for (int32 Index = 0; Index < Name.Len(); ++Index)
    {
        uint32 CodePoint = static_cast<uint32>(Name[Index]);
        if (CodePoint <= 127)
        {
            Result.AppendChar(IsAsciiAlnum(Name[Index]) ? Name[Index] : TEXT('_'));
            continue;
        }
        if (CodePoint >= 0xD800 && CodePoint <= 0xDBFF && Index + 1 < Name.Len())
        {
            const uint32 Low = static_cast<uint32>(Name[Index + 1]);
            if (Low >= 0xDC00 && Low <= 0xDFFF)
            {
                CodePoint = 0x10000 + ((CodePoint - 0xD800) << 10) + (Low - 0xDC00);
                ++Index;
            }
        }
        const FString* Reading = Readings.Find(CodePoint);
        if (!Reading) { return {}; }
        Result += *Reading;
    }
    return Result;
}

bool IsChildPath(const FString& Child, const FString& Parent)
{
    return Child.StartsWith(Parent + TEXT("/"), ESearchCase::IgnoreCase);
}
}

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAssetAliasPinyinStemTest, "AssetAlias.Pinyin.Stem", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAssetAliasPinyinStemTest::RunTest(const FString& Parameters)
{
    TestEqual(TEXT("Preserve prefix, separators and numeric suffix"), PinyinStem(TEXT("T_木门_法线_01")), FString(TEXT("T_MuMen_FaXian_01")));
    TestTrue(TEXT("Detect case-insensitive parent/child overlap"), IsChildPath(TEXT("/Game/Test/Child"), TEXT("/game/test")));
    TestFalse(TEXT("Sibling prefix is not a child"), IsChildPath(TEXT("/Game/Testing"), TEXT("/Game/Test")));
    return true;
}
#endif

void UAssetAliasSubsystem::SyncPinyin(const TArray<FSoftObjectPath>& Paths, bool bFolders)
{
    struct FRow
    {
        FSoftObjectPath AssetTarget;
        FContentBrowserItem Folder;
        FString Source, Target, Alias, Name, Error;
    };
    auto& Registry = FAssetRegistryModule::GetRegistry();
    auto& AssetTools = FAssetToolsModule::GetModule().Get();
    auto* BrowserData = GEditor ? GEditor->GetEditorSubsystem<UContentBrowserDataSubsystem>() : nullptr;
    const auto Plan = [&]()
    {
        TArray<FRow> Rows;
        TSet<FSoftObjectPath> Seen;
        for (const FSoftObjectPath& Path : Paths)
        {
            if (Seen.Contains(Path)) { continue; }
            Seen.Add(Path);
            FRow& Row = Rows.AddDefaulted_GetRef();
            Row.Source = bFolders ? Path.GetLongPackageName() : Path.ToString();
            const FString Leaf = Path.GetAssetName();
            Row.Alias = bFolders ? FolderAlias(Row.Source) : Alias(Path);
            const bool bPhysicalHan = ContainsHan(Leaf);
            if (!ContainsHan(Row.Alias) && bPhysicalHan) { Row.Alias = Leaf; }
            if (!ContainsHan(Row.Alias))
            {
                Row.Error = TEXT("没有可同步的中文名称。");
                continue;
            }
            const FString Stem = PinyinStem(bPhysicalHan ? Leaf : Row.Alias);
            if (Stem.IsEmpty()) { Row.Error = TEXT("离线拼音转换失败。"); continue; }
            if (!bFolders)
            {
                FText Reason;
                if (!BuildRenamePlan(Registry.GetAssetByObjectPath(Path), Row.Alias, Stem, Row.AssetTarget, Reason, true))
                {
                    Row.Error = Reason.ToString();
                }
                Row.Target = Row.AssetTarget.ToString();
                continue;
            }
            const FString Parent = FPaths::GetPath(Row.Source);
            Row.Name = MakeEncodedName(Stem, Parent, Row.Alias);
            Row.Target = Parent / Row.Name;
            if (Row.Source == Row.Target) { continue; }
            FString Filename;
            if (Registry.PathExists(FName(*Row.Target)) || FindPackage(nullptr, *Row.Target) || FPackageName::DoesPackageExist(Row.Target) ||
                (FPackageName::TryConvertLongPackageNameToFilename(Row.Target, Filename) && IFileManager::Get().DirectoryExists(*Filename)))
            {
                Row.Error = TEXT("目标路径已存在。");
                continue;
            }
            FText Reason;
            if (BrowserData && Row.Source.StartsWith(TEXT("/Game/")))
            {
                for (const auto& Item : BrowserData->GetItemsAtUserProvidedPath(Row.Source, EContentBrowserItemTypeFilter::IncludeFolders))
                {
                    if (Item.GetInternalPath() == FName(*Row.Source)) { Row.Folder = Item; break; }
                }
            }
            if (!Row.Folder.IsValid() || !Row.Folder.CanRename(&Row.Name, &Reason))
            {
                Row.Error = Reason.IsEmpty() ? TEXT("文件夹不可重命名或为只读。") : Reason.ToString();
                continue;
            }
            TArray<FAssetData> Children;
            Registry.GetAssetsByPath(FName(*Row.Source), Children, true);
            for (const FAssetData& Child : Children)
            {
                const FString ChildTarget = Row.Target + Child.GetObjectPathString().Mid(Row.Source.Len());
                if (AssetTools.IsAssetReadOnly(Child) || !FPackageName::IsValidObjectPath(ChildTarget))
                {
                    Row.Error = TEXT("下级资产只读或目标不可用：") + Child.GetObjectPathString();
                    break;
                }
            }
        }
        for (int32 Index = 0; Index < Rows.Num(); ++Index)
        {
            for (int32 Previous = 0; Previous < Index; ++Previous)
            {
                FRow& A = Rows[Index];
                FRow& B = Rows[Previous];
                const TCHAR* Conflict = nullptr;
                if (bFolders && (IsChildPath(A.Source, B.Source) || IsChildPath(B.Source, A.Source)))
                {
                    Conflict = TEXT("同时选中了父文件夹和子文件夹。");
                }
                else if (!A.Target.IsEmpty() && A.Target.Equals(B.Target, ESearchCase::IgnoreCase))
                {
                    Conflict = TEXT("多个选中项使用同一目标路径。");
                }
                if (Conflict)
                {
                    A.Error += FString(TEXT(" ")) + Conflict + TEXT(" ") + B.Source;
                    B.Error += FString(TEXT(" ")) + Conflict + TEXT(" ") + A.Source;
                }
            }
        }
        return Rows;
    };
    const auto Rows = Plan();
    if (Rows.IsEmpty()) { return; }
    bool bBlocked = Registry.IsLoadingAssets();
    FString Preview = bBlocked ? TEXT("资产注册表正在扫描，请稍后重试。\n\n") : FString();
    if (bFolders) { Preview += TEXT("子项的路径也将随文件夹移动。\n\n"); }
    bool bChanges = false;
    for (const FRow& Row : Rows)
    {
        Preview += Row.Source + TEXT("\n→ ") + (Row.Target.IsEmpty() ? TEXT("—") : *Row.Target) + TEXT("\n");
        if (!Row.Error.IsEmpty()) { Preview += Row.Error + TEXT("\n"); bBlocked = true; }
        else if (Row.Source == Row.Target) { Preview += TEXT("已同步。\n"); }
        else { bChanges = true; }
        Preview += TEXT("\n");
    }
    TArray<SCustomDialog::FButton> Buttons;
    if (!bBlocked && bChanges)
    {
        Buttons.Emplace(FText::FromString(TEXT("确认重命名")), FSimpleDelegate(), SCustomDialog::EButtonRole::Confirm);
    }
    Buttons.Emplace(FText::FromString(TEXT("关闭")), FSimpleDelegate(), SCustomDialog::EButtonRole::Cancel);
    const TSharedRef<SCustomDialog> Dialog = SNew(SCustomDialog)
        .Title(FText::FromString(TEXT("Asset Alias · 离线拼音同步预览")))
        .Buttons(Buttons)
        .Content()[SNew(SBox).WidthOverride(760).HeightOverride(360)
            [SNew(SMultiLineEditableTextBox).Text(FText::FromString(Preview)).IsReadOnly(true).AutoWrapText(true)]];
    const int32 Choice = Dialog->ShowModal();
    if (bBlocked || !bChanges || Choice != 0) { return; }

    const auto Verified = Plan();
    for (int32 Index = 0; Index < Rows.Num(); ++Index)
    {
        if (Registry.IsLoadingAssets() || !Verified[Index].Error.IsEmpty() || Verified[Index].Target != Rows[Index].Target || Verified[Index].Alias != Rows[Index].Alias)
        {
            FMessageDialog::Open(EAppMsgType::Ok, FText::FromString(TEXT("预览状态已变化，请重新生成预览。")));
            return;
        }
    }
    int32 Renamed = 0;
    for (const FRow& Row : Verified)
    {
        if (Row.Source == Row.Target) { continue; }
        if (bFolders)
        {
            if (!RenameFolder(Row.Folder, Row.Name) || !SetFolderAlias(Row.Target, Row.Alias)) { break; }
        }
        else
        {
            UObject* Asset = Registry.GetAssetByObjectPath(FSoftObjectPath(Row.Source)).GetAsset();
            if (!IsTopLevelAsset(Asset)) { break; }
            TArray<FAssetRenameData> Requests;
            Requests.Emplace(TWeakObjectPtr<UObject>(Asset), FPackageName::GetLongPackagePath(Row.AssetTarget.GetLongPackageName()), Row.AssetTarget.GetAssetName());
            const bool bSuccess = AssetTools.RenameAssets(Requests);
            if (FSoftObjectPath(Asset) != Row.AssetTarget) { break; }
            SetAliasValue(Row.AssetTarget, Row.Alias);
            if (!bSuccess || bAliasesDirty) { break; }
        }
        ++Renamed;
    }
    const int32 Planned = Rows.FilterByPredicate([](const FRow& Row) { return Row.Source != Row.Target; }).Num();
    if (Renamed != Planned)
    {
        FMessageDialog::Open(EAppMsgType::Ok, FText::FromString(FString::Printf(
            TEXT("已完成 %d/%d 项。重命名或别名保存失败，批处理已停止。请检查实际路径。"), Renamed, Planned)));
    }
}

bool UAssetAliasSubsystem::ScanNaming(TArray<FString>& Issues, int32& AssetCount) const
{
    Issues.Reset();
    AssetCount = 0;
    IAssetRegistry& Registry = FAssetRegistryModule::GetRegistry();
    if (Registry.IsLoadingAssets()) { return false; }
    FARFilter Filter;
    Filter.PackagePaths.Add(FName(TEXT("/Game")));
    Filter.bRecursivePaths = true;
    TArray<FAssetData> Assets;
    Registry.GetAssets(Filter, Assets);
    AssetCount = Assets.Num();
    for (const FAssetData& Data : Assets)
    {
        const FString Path = Data.GetObjectPathString();
        if (Data.IsRedirector()) { Issues.Add(FString(TEXT("Redirector: ")) + Path); }
        else if (Algo::AnyOf(Path, [](TCHAR C) { return C > 127; }) || !FPackageName::IsValidObjectPath(Path))
        {
            Issues.Add(FString(TEXT("Naming: ")) + Path);
        }
    }
    Issues.Sort();
    return true;
}

void UAssetAliasSubsystem::GenerateChineseAlias(const FSoftObjectPath& Path)
{
    GenerateChineseAliases({Path});
}

void UAssetAliasSubsystem::GenerateChineseAliases(const TArray<FSoftObjectPath>& Paths, bool bFolders)
{
    if (bChineseAliasBatchActive) { return; }
    struct FEntry { FSoftObjectPath Path; FString PreviousAlias; FString Translation; };
    const auto Entries = MakeShared<TArray<FEntry>>();
    for (const FSoftObjectPath& Path : Paths)
    {
        if (bFolders)
        {
            const FString Folder = Path.GetLongPackageName();
            if (Folder.StartsWith(TEXT("/Game/")) && FPackageName::DoesPackageExist(Folder) == false && FPaths::DirectoryExists(FPaths::ProjectContentDir() / Folder.Mid(6)))
            {
                Entries->Add({Path, FolderAlias(Folder), FString()});
            }
            continue;
        }
        const auto Data = FAssetRegistryModule::GetRegistry().GetAssetByObjectPath(Path);
        if (Data.IsValid() && !Data.IsRedirector() && !ContainsHan(Path.GetAssetName()))
        {
            Entries->Add({Path, Alias(Path), FString()});
        }
    }
    if (Entries->IsEmpty()) { return; }
    TArray<FString> Texts;
    for (const FEntry& Entry : *Entries)
    {
        FString Name = Entry.Path.GetAssetName();
        if (bFolders) { Name = FPaths::GetCleanFilename(Entry.Path.GetLongPackageName()); }
        Texts.Add(Name.Replace(TEXT("_"), TEXT(" ")));
    }
    bChineseAliasBatchActive = true;
    Async(EAsyncExecution::ThreadPool, [WeakThis = TWeakObjectPtr<UAssetAliasSubsystem>(this), Entries, Texts = MoveTemp(Texts), bFolders]
    {
        TArray<FString> Translations;
        FString Error;
        AssetAliasArgos::Translate(TEXT("en"), TEXT("zh"), Texts, Translations, Error);
        AsyncTask(ENamedThreads::GameThread, [WeakThis, Entries, Translations = MoveTemp(Translations), Error = MoveTemp(Error), bFolders]
        {
            UAssetAliasSubsystem* Subsystem = WeakThis.Get();
            if (!Subsystem || Subsystem->bShuttingDown) { return; }
            if (!Error.IsEmpty())
            {
                FMessageDialog::Open(EAppMsgType::Ok, FText::FromString(Error));
                Subsystem->bChineseAliasBatchActive = false;
                return;
            }
            TArray<FString> Lines;
            for (int32 Index = 0; Index < Translations.Num(); ++Index)
            {
                if (!ContainsHan(Translations[Index])) { continue; }
                FEntry& Entry = (*Entries)[Index];
                Entry.Translation = Translations[Index];
                Lines.Add(Entry.Path.ToString() + TEXT(" → ") + Entry.Translation);
            }
            const FText Summary = FText::Format(NSLOCTEXT("AssetAlias", "OfflineBatchAliasSummary", "译出 {0} 项，失败 {1} 项。"),
                Lines.Num(), Entries->Num() - Lines.Num());
            if (Lines.IsEmpty()) { FMessageDialog::Open(EAppMsgType::Ok, Summary); }
            else if (FMessageDialog::Open(EAppMsgType::YesNo, FText::FromString(Summary.ToString() + TEXT("\n\n") +
                FString::Join(Lines, TEXT("\n")) + TEXT("\n\n保存这些中文显示别名吗？"))) == EAppReturnType::Yes)
            {
                for (const FEntry& Entry : *Entries)
                {
                    if (Entry.Translation.IsEmpty()) { continue; }
                    if (bFolders)
                    {
                        const FString Folder = Entry.Path.GetLongPackageName();
                        if (Subsystem->FolderAlias(Folder) == Entry.PreviousAlias && FPaths::DirectoryExists(FPaths::ProjectContentDir() / Folder.Mid(6)))
                        {
                            Subsystem->SetFolderAlias(Folder, Entry.Translation);
                        }
                        continue;
                    }
                    const auto Data = FAssetRegistryModule::GetRegistry().GetAssetByObjectPath(Entry.Path);
                    if (Data.IsValid() && !Data.IsRedirector() && Subsystem->Alias(Entry.Path) == Entry.PreviousAlias)
                    {
                        Subsystem->SetAliasValue(Entry.Path, Entry.Translation);
                    }
                }
            }
            Subsystem->bChineseAliasBatchActive = false;
        });
    });
}

bool UAssetAliasSubsystem::RenameObject(UObject* Asset, const FString& ChineseName, const FString& EnglishName, bool bConfirm)
{
    if (!IsTopLevelAsset(Asset))
    {
        return false;
    }
    UPackage* Package = Asset->GetOutermost();
    const FString OldPackage = Package->GetName();
    const FString Folder = FPackageName::GetLongPackagePath(OldPackage);
    if (Algo::AnyOf(Folder, [](TCHAR C) { return C > 127; }) || !FPackageName::IsValidLongPackageName(OldPackage) || FPackageName::IsLocalizedPackage(OldPackage))
    {
        return false;
    }

    const FSoftObjectPath OldPath(Asset);
    FSoftObjectPath NewPath;
    FText Error;
    if (!BuildRenamePlan(FAssetData(Asset), ChineseName, EnglishName, NewPath, Error))
    {
        UE_LOG(LogAssetAlias, Warning, TEXT("Rename preflight: %s"), *Error.ToString());
        return false;
    }
    const auto SaveNames = [this, &ChineseName, &EnglishName](const FSoftObjectPath& Path)
    {
        if (!ChineseName.IsEmpty()) { SetAliasValue(Path, ChineseName); }
        if (!EnglishName.IsEmpty())
        {
            EnglishOverrides.Add(Path.ToString(), EnglishName);
        }
        else if (EnglishOverrides.Remove(Path.ToString()) == 0)
        {
            return;
        }
        SaveStringMap(FPaths::ProjectSavedDir() / TEXT("AssetAlias/EnglishOverrides.json"), EnglishOverrides);
    };
    if (NewPath == OldPath)
    {
        SaveNames(OldPath);
        return true;
    }

    if (bConfirm && FMessageDialog::Open(EAppMsgType::YesNo, FText::Format(
        NSLOCTEXT("AssetAlias", "ConfirmAssetPath", "当前路径\n{0}\n\n目标路径\n{1}\n\n确认修改真实资产路径？"),
        FText::AsCultureInvariant(OldPath.ToString()), FText::AsCultureInvariant(NewPath.ToString()))) != EAppReturnType::Yes)
    {
        return true;
    }

    TArray<FAssetRenameData> Requests;
    Requests.Emplace(TWeakObjectPtr<UObject>(Asset), Folder, NewPath.GetAssetName());
    IAssetTools& AssetTools = FAssetToolsModule::GetModule().Get();
    if (!AssetTools.RenameAssets(Requests) || FSoftObjectPath(Asset) != NewPath)
    {
        return false;
    }

    SaveNames(NewPath);
    return true;
}

void UAssetAliasSubsystem::HandleAssetRenamed(const FAssetData& AssetData, const FString& OldObjectPath)
{
    if (AssetData.IsRedirector() || AssetData.GetObjectPathString().Equals(OldObjectPath, ESearchCase::IgnoreCase))
    {
        return;
    }
    FString OldEnglish;
    if (EnglishOverrides.RemoveAndCopyValue(OldObjectPath, OldEnglish))
    {
        EnglishOverrides.Add(AssetData.GetObjectPathString(), MoveTemp(OldEnglish));
        SaveStringMap(FPaths::ProjectSavedDir() / TEXT("AssetAlias/EnglishOverrides.json"), EnglishOverrides);
    }
    FString OldAlias;
    if (Aliases.RemoveAndCopyValue(OldObjectPath, OldAlias))
    {
        bAliasesDirty = true;
        SetAliasValue(AssetData.GetSoftObjectPath(), OldAlias);
    }
}

void UAssetAliasSubsystem::HandleAssetRemoved(const FAssetData& AssetData)
{
    if (!AssetData.IsRedirector() && EnglishOverrides.Remove(AssetData.GetObjectPathString()) > 0)
    {
        SaveStringMap(FPaths::ProjectSavedDir() / TEXT("AssetAlias/EnglishOverrides.json"), EnglishOverrides);
    }
    if (!AssetData.IsRedirector() && Aliases.Remove(AssetData.GetObjectPathString()) > 0)
    {
        bAliasesDirty = true;
        SaveAliases();
    }
}

#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "Editor.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAssetAliasOptimizationTest, "AssetAlias.Optimizations.SearchAndPreflight",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAssetAliasOptimizationTest::RunTest(const FString&)
{
    FAliasSearchHandler Search;
    const FName Path(TEXT("/Game/Example/Rock.Rock"));
    Search.Update({{Path.ToString(), TEXT("巨型石头")}}, {});
    const FContentBrowserItem Item(FContentBrowserItemData(nullptr, EContentBrowserItemFlags::Type_File,
        Path, FName(TEXT("Rock")), FText::GetEmpty(), nullptr, Path));
    bool bMatch = false;
    TestTrue(TEXT("Chinese substring is added to native search"), Search.HandleTextFilterValue(Item,
        FTextFilterString(FString(TEXT("石头"))), ETextFilterTextComparisonMode::Partial, bMatch) && bMatch);
    TestFalse(TEXT("English term falls through to native matching"), Search.HandleTextFilterValue(Item,
        FTextFilterString(FString(TEXT("Rock"))), ETextFilterTextComparisonMode::Partial, bMatch));
    TestFalse(TEXT("Native class filter remains untouched"), Search.HandleTextFilterKeyValue(Item,
        FName(TEXT("Class")), FTextFilterString(FString(TEXT("Texture2D"))), ETextFilterComparisonOperation::Equal,
        ETextFilterTextComparisonMode::Exact, bMatch));

    auto* Subsystem = GEditor->GetEditorSubsystem<UAssetAliasSubsystem>();
    FSoftObjectPath Target;
    FText Error;
    TestFalse(TEXT("Missing asset cannot be renamed"), Subsystem->PreviewRename(FSoftObjectPath(Path.ToString()),
        TEXT("石头"), Target, Error));
    TestTrue(TEXT("Rejection explains the reason and yields no target"), !Error.IsEmpty() && Target.IsNull());
    FAssetRegistryModule::GetRegistry().WaitForCompletion();
    TArray<FString> First, Second;
    int32 FirstCount = 0, SecondCount = 0;
    TestTrue(TEXT("Naming scan succeeds"), Subsystem->ScanNaming(First, FirstCount));
    TestTrue(TEXT("Repeated scan leaves registry results unchanged"), Subsystem->ScanNaming(Second, SecondCount) &&
        First == Second && FirstCount == SecondCount);
    return true;
}
#endif
