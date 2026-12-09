#include "AssetAliasLibrary.h"
#if WITH_DEV_AUTOMATION_TESTS
#include "Factories/BlueprintFactory.h"
#include "Factories/MaterialFactoryNew.h"
#include "Engine/Blueprint.h"
#include "Materials/Material.h"
#include "GameFramework/Actor.h"
#include "IAssetTools.h"
#include "Algo/AllOf.h"
#include "Misc/AutomationTest.h"
#include "Misc/App.h"
#include "HAL/PlatformTime.h"
#include "UObject/StrongObjectPtr.h"

class FCheckAssetAliasCreation final : public IAutomationLatentCommand
{
public:
    explicit FCheckAssetAliasCreation(FAutomationTestBase& InTest) : Test(InTest) {}
    bool Update() override
    {
        if (Assets.IsEmpty())
        {
            const FString Folder = TEXT("/Game/AssetAliasCreation/Run_") + FGuid::NewGuid().ToString(EGuidFormats::Digits);
            auto* BlueprintFactory = NewObject<UBlueprintFactory>();
            BlueprintFactory->ParentClass = AActor::StaticClass();
            Assets.Emplace(IAssetTools::Get().CreateAsset(TEXT("测试蓝图"), Folder, UBlueprint::StaticClass(), BlueprintFactory));
            Assets.Emplace(IAssetTools::Get().CreateAsset(TEXT("测试材质"), Folder, UMaterial::StaticClass(), NewObject<UMaterialFactoryNew>()));
            if (!Test.TestNotNull(TEXT("Blueprint created"), Assets[0].Get()) || !Test.TestNotNull(TEXT("Material created"), Assets[1].Get())) return true;
            Deadline = FPlatformTime::Seconds() + 30;
            return false;
        }
        const FString BlueprintAlias = UAssetAliasLibrary::GetAlias(FSoftObjectPath(Assets[0].Get()));
        const FString MaterialAlias = UAssetAliasLibrary::GetAlias(FSoftObjectPath(Assets[1].Get()));
        if ((BlueprintAlias.IsEmpty() || MaterialAlias.IsEmpty()) && FPlatformTime::Seconds() < Deadline) return false;
        Test.TestEqual(TEXT("Blueprint alias"), BlueprintAlias, FString(TEXT("测试蓝图")));
        Test.TestEqual(TEXT("Material alias"), MaterialAlias, FString(TEXT("测试材质")));
        for (const auto& Asset : Assets)
        {
            const FString Name = Asset->GetName();
            Test.TestTrue(TEXT("Encoded ASCII name"), Name.Len() > 13 && Name[Name.Len()-13] == TEXT('_') && Algo::AllOf(Name, [](TCHAR C){return C < 128;}) && Algo::AllOf(Name.Right(12), [](TCHAR C){return FChar::IsHexDigit(C);}));
        }
        const TCHAR* NewAliases[] = { TEXT("旧蓝图改名"), TEXT("旧材质改名") };
        for (int32 Index = 0; Index < Assets.Num(); ++Index)
        {
            UObject* Asset = Assets[Index].Get();
            const FSoftObjectPath OldPath(Asset);
            UAssetAliasLibrary::SetAlias(OldPath, NewAliases[Index]);
            Test.TestEqual(TEXT("Alias-only edit preserves real path"), FSoftObjectPath(Asset).ToString(), OldPath.ToString());
            Test.TestEqual(TEXT("Alias-only edit updates Chinese name"), UAssetAliasLibrary::GetAlias(OldPath), FString(NewAliases[Index]));
            Test.TestTrue(TEXT("Explicit sync renames the existing asset"), UAssetAliasLibrary::RenameWithAlias(OldPath, UAssetAliasLibrary::GetAlias(OldPath)));
            const FSoftObjectPath NewPath(Asset);
            Test.TestTrue(TEXT("Real asset path updated"), NewPath != OldPath);
            Test.TestEqual(TEXT("Updated Chinese alias"), UAssetAliasLibrary::GetAlias(NewPath), FString(NewAliases[Index]));
            Test.TestTrue(TEXT("Rename English independently"), UAssetAliasLibrary::RenameEnglish(NewPath, TEXT("Manual English")));
            const FSoftObjectPath EnglishPath(Asset);
            Test.TestTrue(TEXT("Real name uses English stem"), Asset->GetName().StartsWith(TEXT("Manual_English_")));
            UAssetAliasLibrary::SetDisplayLanguage(EAssetAliasDisplayLanguage::English);
            Test.TestEqual(TEXT("English display matches real asset name"), UAssetAliasLibrary::GetDisplayName(EnglishPath), Asset->GetName());
            UAssetAliasLibrary::SetDisplayLanguage(EAssetAliasDisplayLanguage::Chinese);
            Test.TestEqual(TEXT("Chinese display survives English rename"), UAssetAliasLibrary::GetDisplayName(EnglishPath), FString(NewAliases[Index]));
        }
        return true;
    }
private:
    FAutomationTestBase& Test;
    TArray<TStrongObjectPtr<UObject>> Assets;
    double Deadline = 0;
};
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAssetAliasCreationTest, "AssetAlias.Integration.ChineseCreation", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FAssetAliasCreationTest::RunTest(const FString&)
{
    if (FString(FApp::GetProjectName()) == TEXT("AssetAliasTest"))
        FAutomationTestFramework::Get().EnqueueLatentCommand(MakeShared<FCheckAssetAliasCreation>(*this));
    return true;
}
#endif
