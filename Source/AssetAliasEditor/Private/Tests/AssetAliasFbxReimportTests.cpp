#include "AssetAliasLibrary.h"
#if WITH_DEV_AUTOMATION_TESTS
#include "Engine/StaticMesh.h"
#include "InterchangeManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "Misc/App.h"
#include "UObject/StrongObjectPtr.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAssetAliasFbxReimport, "AssetAlias.Integration.FbxReimport", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FAssetAliasFbxReimport::RunTest(const FString& Parameters)
{
    if (FCString::Strcmp(FApp::GetProjectName(), TEXT("AssetAliasTest")) != 0) { return true; }
    auto& Manager = UInterchangeManager::GetInterchangeManager();
    const FString Folder = TEXT("/Game/ReimportProbe");
    TStrongObjectPtr<UInterchangeSourceData> Source(Manager.CreateSourceData(FPaths::ConvertRelativePathToFull(FPaths::ProjectDir() / TEXT("SM_\u91CD\u5BFC\u5165.fbx"))));
    FImportAssetParameters Options;
    Options.bIsAutomated = true;
    Options.bReplaceExisting = false;
    const auto Imported = Manager.ImportAssetAsync(Folder, Source.Get(), Options);
    Imported->WaitUntilDone(true);
    UStaticMesh* Mesh = nullptr;
    for (UObject* Object : Imported->GetImportedObjects())
    {
        if (auto* Candidate = Cast<UStaticMesh>(Object)) { Mesh = Candidate; break; }
    }
    if (!TestNotNull(TEXT("Imported FBX mesh"), Mesh)) { return false; }
    const FSoftObjectPath Path(Mesh);
    for (TCHAR C : Path.ToString()) { if (C > 127) { AddError(TEXT("Non-ASCII package path on import")); break; } }
    TestFalse(TEXT("Initial Chinese alias exists"), UAssetAliasLibrary::GetAlias(Path).IsEmpty());
    const FString ManualAlias = TEXT("\u624B\u52A8\u522B\u540D");
    UAssetAliasLibrary::SetAlias(Path, ManualAlias);
    Options.ReimportAsset = Mesh;
    const auto Reimported = Manager.ImportAssetAsync(Folder, Source.Get(), Options);
    Reimported->WaitUntilDone(true);
    TestTrue(TEXT("Reimport returned the existing mesh"), Reimported->GetImportedObjects().Contains(Mesh));
    TestEqual(TEXT("Reimport preserved the object path"), FSoftObjectPath(Mesh), Path);
    TestEqual(TEXT("Reimport preserved the manual alias"), UAssetAliasLibrary::GetAlias(Path), ManualAlias);
    return true;
}
#endif
