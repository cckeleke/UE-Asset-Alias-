#include "AssetAliasLibrary.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "AssetImportTask.h"
#include "Containers/ArrayView.h"
#include "Containers/Ticker.h"
#include "Editor.h"
#include "Engine/Texture2D.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformTime.h"
#include "IAssetTools.h"
#include "InterchangeAssetImportData.h"
#include "InterchangeManager.h"
#include "InterchangePipelineBase.h"
#include "InterchangeProjectSettings.h"
#include "Misc/App.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Guid.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "Misc/SecureHash.h"
#include "Subsystems/ImportSubsystem.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"
#include "UObject/StrongObjectPtr.h"

namespace AssetAliasInterchangeTests
{
	constexpr TCHAR SourceName[] = TEXT("\u5DE8\u578B\u77F3\u5934");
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
	constexpr double TimeoutSeconds = 60.0;

	class FImportTexture final : public IAutomationLatentCommand
	{
	public:
		explicit FImportTexture(FAutomationTestBase& InTest) : Test(InTest) {}

		~FImportTexture() override
		{
			if (UImportSubsystem* Subsystem = Imports.Get(); PostImportHandle.IsValid() && Subsystem)
			{
				Subsystem->OnAssetPostImport.Remove(PostImportHandle);
			}
			if (Task.Get() && !Task->IsAsyncImportComplete())
			{
				// AssetTools' completion callback holds a raw task pointer.
				FTSTicker::GetCoreTicker().AddTicker(TEXT("AssetAliasInterchangeKeepTaskAlive"), 0.0f,
					[Pending = MoveTemp(Task)](float) { return !Pending->IsAsyncImportComplete(); });
			}
		}

		bool Update() override
		{
			if (!Task.Get())
			{
				return !StartImport();
			}

			if (!Task->IsAsyncImportComplete())
			{
				if (FPlatformTime::Seconds() < Deadline)
				{
					return false;
				}
				Test.AddError(TEXT("Timed out waiting for the Interchange import result."));
				return true;
			}

			if (!Texture.Get())
			{
				// GetObjects waits internally, so call it only once completion is observed.
				const TArray<UObject*> Objects = Task->GetObjects();
				if (!Test.TestEqual(TEXT("Interchange imported one object"), Objects.Num(), 1))
				{
					return true;
				}
				Texture.Reset(Cast<UTexture2D>(Objects[0]));
				if (!Test.TestNotNull(TEXT("Interchange imported a Texture2D"), Texture.Get()))
				{
					return true;
				}
				Test.TestEqual(TEXT("Fixture received one native PostImport"), PostImportCount, 1);
				Test.TestTrue(TEXT("Native PostImport reported this texture"), PostImportObject.Get() == Texture.Get());
				Test.TestTrue(TEXT("Interchange PostImport supplied a null factory"), bNullFactory);
				const UInterchangeAssetImportData* Data = Cast<UInterchangeAssetImportData>(Texture->AssetImportData);
				if (Test.TestNotNull(TEXT("Texture has Interchange import data"), Data))
				{
					Test.TestEqual(TEXT("Import data retains the Chinese source basename"), FPaths::GetBaseFilename(Data->GetFirstFilename()), FString(SourceName));
					const TArray<UObject*> Pipelines = Data->GetPipelines();
					const UInterchangePipelineBase* Pipeline = Pipelines.Num() == 1 ? Cast<UInterchangePipelineBase>(Pipelines[0]) : nullptr;
					Test.TestEqual(TEXT("Actual pipeline template"), Pipeline ? Pipeline->OriginalPipelinePath.ToString() : FString(),
						FString(TEXT("/Interchange/Pipelines/DefaultTexturePipeline.DefaultTexturePipeline")));
				}
			}

			const FString Name = Texture->GetName();
			Test.TestEqual(TEXT("The name assigned before PostImport remains stable"), Name, PostImportName);
			const FString Code = Name.Right(12);
			bool bAscii = true;
			for (TCHAR C : Name) { bAscii &= C <= 127; }
			bool bHex = true;
			for (TCHAR C : Code) { bHex &= FChar::IsHexDigit(C); }
			Test.TestTrue(TEXT("PostImport already has an ASCII name with an encoded suffix"),
				bAscii && Name.Len() > 13 && Name[Name.Len() - 13] == TCHAR(95) && bHex);
			Test.TestEqual(TEXT("Final texture stayed in the isolated folder"), FPackageName::GetLongPackagePath(Texture->GetOutermost()->GetName()), Destination);
			Test.TestEqual(TEXT("Final texture has the original Chinese alias"), UAssetAliasLibrary::GetAlias(FSoftObjectPath(Texture.Get())), FString(SourceName));

			UPackage* Package = Texture->GetOutermost();
			FString PackageFilename;
			if (Test.TestTrue(TEXT("Resolve isolated final package filename"), FPackageName::TryConvertLongPackageNameToFilename(
				Package->GetName(), PackageFilename, FPackageName::GetAssetPackageExtension())))
			{
				IFileManager::Get().MakeDirectory(*FPaths::GetPath(PackageFilename), true);
				FSavePackageArgs SaveArgs;
				SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
				Test.TestTrue(TEXT("Save isolated final texture fixture"), UPackage::SavePackage(Package, Texture.Get(), *PackageFilename, SaveArgs));
			}
			return true;
		}

	private:
		bool StartImport()
		{
			Imports = GEditor ? GEditor->GetEditorSubsystem<UImportSubsystem>() : nullptr;
			if (!Test.TestNotNull(TEXT("Editor import subsystem"), Imports.Get()) ||
				!Test.TestTrue(TEXT("Interchange import feature enabled"), UInterchangeManager::IsInterchangeImportEnabled()))
			{
				return false;
			}

			const FString Run = TEXT("Run_") + FGuid::NewGuid().ToString(EGuidFormats::Digits);
			Destination = TEXT("/Game/AssetAliasInterchange/") + Run;
			const FString SourceDir = FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("AssetAliasInterchange") / Run);
			const FString Filename = SourceDir / (FString(SourceName) + TEXT(".png"));
			IFileManager::Get().MakeDirectory(*SourceDir, true);
			if (!Test.TestTrue(TEXT("Write isolated Chinese-named PNG"), FFileHelper::SaveArrayToFile(MakeArrayView(TexturePng), *Filename)))
			{
				return false;
			}

			const UE::Interchange::FScopedSourceData Source(Filename);
			if (!Test.TestTrue(TEXT("Interchange recognizes the PNG"), UInterchangeManager::GetInterchangeManager().CanTranslateSourceData(Source.GetSourceData())) ||
				!Test.TestEqual(TEXT("Effective default content pipeline stack for PNG"),
					FInterchangeProjectSettingsUtils::GetDefaultPipelineStackName(false, *Source.GetSourceData()), FName(TEXT("Textures"))))
			{
				return false;
			}

			PostImportHandle = Imports->OnAssetPostImport.AddLambda([this](UFactory* Factory, UObject* Object)
			{
				if (IsValid(Object) && FPackageName::GetLongPackagePath(Object->GetOutermost()->GetName()) == Destination)
				{
					++PostImportCount;
					PostImportObject = Object;
					PostImportName = Object->GetName();
					bNullFactory = Factory == nullptr;
				}
			});

			Task.Reset(NewObject<UAssetImportTask>());
			Task->Filename = Filename;
			Task->DestinationPath = Destination;
			Task->Factory = nullptr;
			Task->Options = nullptr;
			Task->bAutomated = true;
			Task->bAsync = true;
			Task->bSave = false; // Save the final package after AssetAlias has renamed it.
			Task->bReplaceExisting = false;
			IAssetTools::Get().ImportAssetTasks({Task.Get()});
			Deadline = FPlatformTime::Seconds() + TimeoutSeconds;
			return Test.TestTrue(TEXT("AssetTools routed the factory-free task to Interchange"), Task->AsyncResults.IsValid());
		}

		FAutomationTestBase& Test;
		TWeakObjectPtr<UImportSubsystem> Imports;
		FDelegateHandle PostImportHandle;
		TStrongObjectPtr<UAssetImportTask> Task;
		TStrongObjectPtr<UTexture2D> Texture;
		TWeakObjectPtr<UObject> PostImportObject;
		FString PostImportName;
		FString Destination;
		double Deadline = 0.0;
		int32 PostImportCount = 0;
		bool bNullFactory = false;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAssetAliasChineseTextureImportInterchange,
	"AssetAlias.Integration.ChineseTextureImportInterchange",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAssetAliasChineseTextureImportInterchange::RunTest(const FString& Parameters)
{
	if (FCString::Strcmp(FApp::GetProjectName(), TEXT("AssetAliasTest")) != 0)
	{
		AddInfo(TEXT("Skipped outside the isolated AssetAliasTest project."));
		return true;
	}
	ADD_LATENT_AUTOMATION_COMMAND(AssetAliasInterchangeTests::FImportTexture(*this));
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
