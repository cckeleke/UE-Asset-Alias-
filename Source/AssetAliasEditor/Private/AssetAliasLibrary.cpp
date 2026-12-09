#include "AssetAliasLibrary.h"
#include "AssetAliasSubsystem.h"
#include "Editor.h"
#include "Algo/AnyOf.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetToolsModule.h"
#include "Misc/PackageName.h"

bool UAssetAliasLibrary::DuplicateWithAlias(const FSoftObjectPath& Asset)
{
    const FAssetData Data = FAssetRegistryModule::GetRegistry().GetAssetByObjectPath(Asset);
    if (Algo::AnyOf(Data.PackageName.ToString(), [](TCHAR C) { return C > 127; }))
    {
        return false;
    }
    UObject* Source = Data.IsValid() && !Data.IsRedirector() ? Data.GetAsset() : nullptr;
    if (!Source)
    {
        return false;
    }
    IAssetTools& Tools = FAssetToolsModule::GetModule().Get();
    FString PackageName;
    FString AssetName;
    Tools.CreateUniqueAssetName(Data.PackageName.ToString(), TEXT("_Copy"), PackageName, AssetName);
    if (UObject* Copy = Tools.DuplicateAsset(AssetName, FPackageName::GetLongPackagePath(PackageName), Source))
    {
        const FString Base = GetAlias(Asset);
        if (!Base.IsEmpty())
        {
            const FAssetData CopyData(Copy);
            TArray<FAssetData> Siblings;
            FAssetRegistryModule::GetRegistry().GetAssetsByPath(CopyData.PackagePath, Siblings);
            TSet<FString> Occupied;
            for (const FAssetData& Sibling : Siblings)
            {
                const FString Existing = GetAlias(Sibling.GetSoftObjectPath());
                if (!Sibling.IsRedirector() && Sibling.GetSoftObjectPath() != CopyData.GetSoftObjectPath())
                {
                    Occupied.Add((Existing.IsEmpty() ? Sibling.AssetName.ToString() : Existing).ToLower());
                }
            }
            FString Candidate = Base;
            for (int32 Suffix = 2; Occupied.Contains(Candidate.ToLower()); ++Suffix)
            {
                Candidate = FString::Printf(TEXT("%s_%d"), *Base, Suffix);
            }
            SetAlias(CopyData.GetSoftObjectPath(), Candidate);
        }
        return true;
    }
    return false;
}
static UAssetAliasSubsystem* S(){return GEditor?GEditor->GetEditorSubsystem<UAssetAliasSubsystem>():nullptr;}
FString UAssetAliasLibrary::TranslateToEnglish(const FString& T){return S()?S()->Translate(T):T;}
FString UAssetAliasLibrary::GetAlias(const FSoftObjectPath& A){return S()?S()->Alias(A):FString();}
void UAssetAliasLibrary::SetAlias(const FSoftObjectPath& A,const FString& N){if(S())S()->SetAliasValue(A,N);}
FString UAssetAliasLibrary::GetDisplayName(const FSoftObjectPath& A){return S()?S()->DisplayName(A):A.GetAssetName();}
void UAssetAliasLibrary::SetDisplayLanguage(EAssetAliasDisplayLanguage L){if(S())S()->SetLanguage(L==EAssetAliasDisplayLanguage::Chinese);}
EAssetAliasDisplayLanguage UAssetAliasLibrary::GetDisplayLanguage(){return S()&&S()->IsChinese()?EAssetAliasDisplayLanguage::Chinese:EAssetAliasDisplayLanguage::English;}
bool UAssetAliasLibrary::RenameEnglish(const FSoftObjectPath& Asset, const FString& EnglishName)
{
    return S() && S()->RenameEnglish(Asset, EnglishName);
}
bool UAssetAliasLibrary::RenameWithAlias(const FSoftObjectPath& A,const FString& N){return S()&&S()->RenameAsset(A,N);}
void UAssetAliasLibrary::AddDictionaryEntry(const FString& C,const FString& E){if(S())S()->AddWord(C,E);}
bool UAssetAliasLibrary::ReloadDictionary(){return S()&&S()->LoadDictionary();}
