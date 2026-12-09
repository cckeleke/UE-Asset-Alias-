#include "AssetAliasLibrary.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "AssetImportTask.h"
#include "AssetRegistry/AssetData.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "Containers/ArrayView.h"
#include "Editor.h"
#include "EditorFramework/AssetImportData.h"
#include "Engine/Texture2D.h"
#include "Factories/TextureFactory.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformTime.h"
#include "IAssetTools.h"
#include "Misc/App.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Guid.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "Subsystems/ImportSubsystem.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"
#include "UObject/SoftObjectPath.h"
#include "UObject/StrongObjectPtr.h"
#include "UObject/UObjectGlobals.h"

namespace AssetAliasIntegrationTests
{
	constexpr TCHAR SourceName[] = TEXT("\u5DE8\u578B\u77F3\u5934");
	constexpr TCHAR EnglishStem[] = TEXT("Large_Stone");
	constexpr TCHAR SmokeRoot[] = TEXT("/Game/AssetAliasSmoke");
	constexpr double TimeoutSeconds = 30.0;

	// A 4x4 RGB checkerboard PNG. Keeping it here makes the smoke test self-contained.
	constexpr uint8 TexturePng[] = {
		0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D,
		0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x04, 0x00, 0x00, 0x00, 0x04,
		0x08, 0x02, 0x00, 0x00, 0x00, 0x26, 0x93, 0x09, 0x29, 0x00, 0x00, 0x00,
		0x19, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9C, 0x63, 0x90, 0x73, 0xC8, 0xFB,
		0xBA, 0xC1, 0x06, 0x42, 0x32, 0xC0, 0x59, 0x72, 0x0E, 0x79, 0x0C, 0x38,
		0x65, 0x00, 0x30, 0x2A, 0x15, 0x69, 0x34, 0x2B, 0x93, 0x8D, 0x00, 0x00,
		0x00, 0x00, 0x49, 0x45, 0x4E, 0x44, 0xAE, 0x42, 0x60, 0x82,
	};

	bool IsEncodedAssetName(const FString& Name)
	{
		const FString Prefix = FString(EnglishStem) + TEXT("_");
		constexpr int32 CodeLength = 12;
		if (!Name.StartsWith(Prefix, ESearchCase::CaseSensitive) || Name.Len() != Prefix.Len() + CodeLength)
		{
			return false;
		}
		for (int32 Index = Prefix.Len(); Index < Name.Len(); ++Index)
		{
			const TCHAR Digit = Name[Index];
			if (!((Digit >= TEXT('0') && Digit <= TEXT('9')) ||
				  (Digit >= TEXT('A') && Digit <= TEXT('F')) ||
				  (Digit >= TEXT('a') && Digit <= TEXT('f'))))
			{
				return false;
			}
		}
		return true;
	}

	class FImportAndSaveCommand final : public IAutomationLatentCommand
	{
	public:
		explicit FImportAndSaveCommand(FAutomationTestBase& InTest)
			: Test(InTest), Deadline(FPlatformTime::Seconds() + TimeoutSeconds)
		{
		}

		bool Update() override
		{
			IAssetRegistry& Registry = IAssetRegistry::GetChecked();
			if (!Texture.IsValid())
			{
				// Asset Tools refuses non-interactive renames during initial asset discovery.
				if (Registry.IsLoadingAssets())
				{
					if (FPlatformTime::Seconds() < Deadline)
					{
						return false;
					}
					Test.AddError(TEXT("Asset Registry discovery did not finish before the import timeout."));
					return true;
				}
				if (!ImportTexture()) { return true; }
                if (FParse::Param(FCommandLine::Get(), TEXT("AssetAliasSeedStartupScan")))
                {
                    UPackage* Package = Texture->GetOutermost();
                    const FString Filename = FPackageName::LongPackageNameToFilename(Package->GetName(), TEXT(".uasset"));
                    IFileManager::Get().MakeDirectory(*FPaths::GetPath(Filename), true);
                    FSavePackageArgs Args;
                    Args.TopLevelFlags = RF_Public | RF_Standalone;
                    Test.TestTrue(TEXT("Saved Chinese fixture before editor restart"), UPackage::SavePackage(Package, Texture.Get(), *Filename, Args));
                    return true;
                }
                return false;
			}

			// ImportedObjectPaths is a snapshot. Read the live object after the import handler has ticked.
			const FSoftObjectPath AssetPath(Texture.Get());
			const FString RealName = Texture->GetName();
			const FString Alias = UAssetAliasLibrary::GetAlias(AssetPath);
			if (RealName == SourceName || Alias.IsEmpty())
			{
				if (FPlatformTime::Seconds() < Deadline)
				{
					return false;
				}
				Test.AddError(FString::Printf(TEXT("Timed out waiting for import-driven rename and alias. Object: %s. Alias: '%s'."),
					*AssetPath.ToString(), *Alias));
				return true;
			}

			VerifyAndSave(Registry, AssetPath, RealName, Alias);
			return true;
		}

	private:
		bool ImportTexture()
		{
			UImportSubsystem* Imports = GEditor ? GEditor->GetEditorSubsystem<UImportSubsystem>() : nullptr;
			if (!Test.TestNotNull(TEXT("Editor import subsystem"), Imports))
			{
				return false;
			}
			Test.TestEqual(TEXT("Default dictionary translation"), UAssetAliasLibrary::TranslateToEnglish(SourceName), FString(EnglishStem));

			// A new folder on every run avoids overwrites and leaves successful .uassets available for Cook.
			const FString RunFolder = TEXT("Run_") + FGuid::NewGuid().ToString(EGuidFormats::Digits);
			DestinationPath = FString(SmokeRoot) / RunFolder;
			const FString SourceDirectory = FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("AssetAliasSmoke") / RunFolder);
			const FString Filename = SourceDirectory / (FString(SourceName) + TEXT(".png"));
			if (!Test.TestTrue(TEXT("Create the smoke test's source directory"), IFileManager::Get().MakeDirectory(*SourceDirectory, true)) ||
				!Test.TestTrue(TEXT("Write the Chinese-named PNG fixture"),
					FFileHelper::SaveArrayToFile(MakeArrayView64(TexturePng, UE_ARRAY_COUNT(TexturePng)), *Filename)))
			{
				return false;
			}

			TStrongObjectPtr<UAssetImportTask> Task(NewObject<UAssetImportTask>());
			Task->Filename = Filename;
			Task->DestinationPath = DestinationPath;
			Task->bAutomated = true;
			Task->bAsync = false;
			Task->bReplaceExisting = false;
			Task->bSave = false;
			// Select the standard texture factory so this task exercises the legacy post-import event consistently.
			UTextureFactory* Factory = NewObject<UTextureFactory>(Task.Get());
			Task->Factory = Factory;
			TWeakObjectPtr<UTexture2D> PostImportTexture;
			FString PostImportName;
			const FDelegateHandle PostImportHandle = Imports->OnAssetPostImport.AddLambda(
				[&PostImportTexture, &PostImportName, Factory](UFactory* EventFactory, UObject* Object)
				{
					if (EventFactory == Factory && Object)
					{
						PostImportTexture = Cast<UTexture2D>(Object);
						PostImportName = Object->GetName();
					}
				});
			IAssetTools::Get().ImportAssetTasks({ Task.Get() });
			Imports->OnAssetPostImport.Remove(PostImportHandle);

			const TArray<UObject*>& Objects = Task->GetObjects();
			if (!Test.TestEqual(TEXT("Import task produces exactly one object"), Objects.Num(), 1))
			{
				return false;
			}
			UTexture2D* ImportedTexture = Cast<UTexture2D>(Objects[0]);
			if (!Test.TestNotNull(TEXT("Import result is a UTexture2D"), ImportedTexture))
			{
				return false;
			}
			Test.TestTrue(TEXT("Factory post-import event delivered the same texture"), PostImportTexture.Get() == ImportedTexture);
			Test.TestEqual(TEXT("Post-import event still reports the original Chinese name"), PostImportName, FString(SourceName));
			Test.TestTrue(TEXT("Imported PNG dimensions are 4x4"), ImportedTexture->GetImportedSize() == FIntPoint(4, 4));
			if (Test.TestNotNull(TEXT("Texture has source import metadata"), ImportedTexture->AssetImportData.Get()))
			{
				Test.TestEqual(TEXT("Source metadata preserves the Chinese PNG basename"),
					FPaths::GetCleanFilename(ImportedTexture->AssetImportData->GetFirstFilename()), FPaths::GetCleanFilename(Filename));
			}
			Texture.Reset(ImportedTexture);
			Deadline = FPlatformTime::Seconds() + TimeoutSeconds;
			return true;
		}

		void VerifyAndSave(IAssetRegistry& Registry, const FSoftObjectPath& AssetPath, const FString& RealName, const FString& Alias)
		{
			UPackage* Package = Texture->GetOutermost();
			const FString PackageName = Package->GetName();
			const FString ObjectPath = AssetPath.ToString();
			// The run folder is unique, so the exact 12-digit code is expected without a collision suffix.
			const bool bNameValid = Test.TestTrue(FString::Printf(TEXT("ASCII name matches Large_Stone_<12 hex digits>: %s"), *RealName),
				IsEncodedAssetName(RealName));
			const bool bPackageValid = Test.TestEqual(TEXT("ASCII package is in the smoke run folder and is named after the texture"),
				PackageName, DestinationPath / RealName);
			const bool bObjectPathValid = Test.TestEqual(TEXT("Object path points at the renamed texture inside the final package"),
				ObjectPath, PackageName + TEXT(".") + RealName);
			if (!bNameValid || !bPackageValid || !bObjectPathValid ||
				!Test.TestTrue(TEXT("UE accepts the final package and object paths"),
					FPackageName::IsValidLongPackageName(PackageName) && FPackageName::IsValidObjectPath(ObjectPath)))
			{
				return;
			}

			FString Filename;
			if (!Test.TestTrue(TEXT("Final package maps to a .uasset filename"),
				FPackageName::TryConvertLongPackageNameToFilename(PackageName, Filename, FPackageName::GetAssetPackageExtension())))
			{
				return;
			}
			Filename = FPaths::ConvertRelativePathToFull(Filename);
			const FString AssetDirectory = FPaths::GetPath(Filename);
			if (!Test.TestTrue(TEXT("Create the smoke test's content directory"), IFileManager::Get().MakeDirectory(*AssetDirectory, true)))
			{
				return;
			}
			FSavePackageArgs SaveArgs;
			SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
			SaveArgs.bSlowTask = false;
			if (!Test.TestTrue(TEXT("Save the final UE package"), UPackage::SavePackage(Package, Texture.Get(), *Filename, SaveArgs)) ||
				!Test.TestTrue(TEXT("A non-empty .uasset exists on disk"), IFileManager::Get().FileSize(*Filename) > 0))
			{
				return;
			}
			Test.AddInfo(FString::Printf(TEXT("Saved package %s at %s"), *PackageName, *Filename));

			TArray<FString> SavedNames;
			IFileManager::Get().FindFiles(SavedNames, *(AssetDirectory / TEXT("*.uasset")), true, false);
			if (Test.TestEqual(TEXT("Only the encoded package was saved in this run folder"), SavedNames.Num(), 1))
			{
				Test.TestEqual(TEXT("Saved package filename is the encoded ASCII name"), SavedNames[0], RealName + TEXT(".uasset"));
			}
			Registry.ScanFilesSynchronous({ Filename }, /* bForceRescan */ true);
			const FAssetData SavedAsset = Registry.GetAssetByObjectPath(AssetPath, /* bIncludeOnlyOnDiskAssets */ true);
			if (Test.TestTrue(TEXT("The saved texture is discoverable by its final path on disk"), SavedAsset.IsValid()))
			{
				Test.TestTrue(TEXT("The saved asset is the same texture, never a redirector"),
					SavedAsset.GetSoftObjectPath() == AssetPath && SavedAsset.AssetClassPath == UTexture2D::StaticClass()->GetClassPathName());
			}

			const EAssetAliasDisplayLanguage PreviousLanguage = UAssetAliasLibrary::GetDisplayLanguage();
			ON_SCOPE_EXIT { UAssetAliasLibrary::SetDisplayLanguage(PreviousLanguage); };
			Test.TestEqual(TEXT("Import recorded the exact Chinese alias at the final path"), Alias, FString(SourceName));
			UAssetAliasLibrary::SetDisplayLanguage(EAssetAliasDisplayLanguage::Chinese);
			Test.TestTrue(TEXT("Chinese mode is active"), UAssetAliasLibrary::GetDisplayLanguage() == EAssetAliasDisplayLanguage::Chinese);
			Test.TestEqual(TEXT("Chinese display uses the alias"), UAssetAliasLibrary::GetDisplayName(AssetPath), FString(SourceName));
			UAssetAliasLibrary::SetDisplayLanguage(EAssetAliasDisplayLanguage::English);
			Test.TestTrue(TEXT("English mode is active"), UAssetAliasLibrary::GetDisplayLanguage() == EAssetAliasDisplayLanguage::English);
			Test.TestEqual(TEXT("English display uses the real encoded name"), UAssetAliasLibrary::GetDisplayName(AssetPath), RealName);
			Test.TestEqual(TEXT("English mode preserves the stored Chinese alias"), UAssetAliasLibrary::GetAlias(AssetPath), FString(SourceName));
			UAssetAliasLibrary::SetDisplayLanguage(EAssetAliasDisplayLanguage::Chinese);
			Test.TestEqual(TEXT("Switching back restores the Chinese display"), UAssetAliasLibrary::GetDisplayName(AssetPath), FString(SourceName));
			Test.TestEqual(TEXT("Language switches do not change the real object path"), Texture->GetPathName(), ObjectPath);
		}

		FAutomationTestBase& Test;
		double Deadline;
		FString DestinationPath;
		TStrongObjectPtr<UTexture2D> Texture;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAssetAliasChineseTextureSmokeTest,
	"AssetAlias.Integration.ChineseTextureImportAndSave", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAssetAliasChineseTextureSmokeTest::RunTest(const FString& /* Parameters */)
{
	if (FCString::Strcmp(FApp::GetProjectName(), TEXT("AssetAliasTest")) != 0)
	{
		AddInfo(TEXT("Skipping filesystem and asset changes outside the isolated AssetAliasTest project."));
		return true;
	}

	FAutomationTestFramework::Get().EnqueueLatentCommand(MakeShared<AssetAliasIntegrationTests::FImportAndSaveCommand>(*this));
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
