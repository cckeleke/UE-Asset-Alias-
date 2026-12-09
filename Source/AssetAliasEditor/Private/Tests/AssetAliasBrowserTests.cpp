#include "AssetAliasLibrary.h"
#include "SAssetView.h"
#include "Widgets/Text/SInlineEditableTextBlock.h"

#if WITH_DEV_AUTOMATION_TESTS && !UE_BUILD_SHIPPING

#include "AssetRegistry/AssetData.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "ContentBrowserModule.h"
#include "Framework/Application/SlateApplication.h"
#include "Types/ISlateMetaData.h"
#include "HAL/PlatformTime.h"
#include "IContentBrowserSingleton.h"
#include "Layout/Children.h"
#include "Misc/App.h"
#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Modules/ModuleManager.h"
#include "UObject/SoftObjectPath.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/SWindow.h"
#include "Widgets/Text/STextBlock.h"

namespace AssetAliasBrowserTests
{
    TSharedPtr<SWidget> FindVisibleWidget(const TSharedRef<SWidget>& Root, FName Tag)
    {
        if (const auto Metadata = Root->GetMetaData<FTagMetaData>(); Metadata && Metadata->Tag == Tag)
        {
            return Root;
        }
        FChildren* Children = Root->GetChildren();
        for (int32 Index = 0; Children && Index < Children->Num(); ++Index)
        {
            if (TSharedPtr<SWidget> Match = FindVisibleWidget(Children->GetChildAt(Index), Tag))
            {
                return Match;
            }
        }
        return {};
    }

    void GatherTypes(const TSharedRef<SWidget>& Widget, TMap<FName, int32>& Counts)
    {
        ++Counts.FindOrAdd(Widget->GetType());
        FChildren* Children = Widget->GetChildren();
        for (int32 Index = 0; Children && Index < Children->Num(); ++Index)
        {
            GatherTypes(Children->GetChildAt(Index), Counts);
        }
    }

    class FVerifyBrowserLanguage final : public IAutomationLatentCommand
    {
    public:
        FVerifyBrowserLanguage(FAutomationTestBase& InTest, FSoftObjectPath InPath)
            : Test(InTest), AssetPath(MoveTemp(InPath)), Deadline(FPlatformTime::Seconds() + 30.0)
        {
        }

        ~FVerifyBrowserLanguage() override
        {
            if (Window.IsValid())
            {
                UAssetAliasLibrary::SetDisplayLanguage(PreviousLanguage);
                if (FSlateApplication::IsInitialized())
                {
                    FSlateApplication::Get().RequestDestroyWindow(Window.ToSharedRef());
                }
            }
        }

        bool Update() override
        {
            IAssetRegistry& Registry = IAssetRegistry::GetChecked();
            if (FPlatformTime::Seconds() >= Deadline)
            {
                Test.AddError(FString::Printf(TEXT("Timed out waiting for Content Browser stage %d. Last asset row: '%s'."),
                    Stage, *LastRowText));
                Test.AddInfo(FString::Printf(TEXT("Toggle found: %d, row found: %d"), bSawToggle, bSawRow));
                if (Browser)
                {
                    TMap<FName, int32> Counts;
                    GatherTypes(Browser.ToSharedRef(), Counts);
                    TArray<FString> Types;
                    for (const auto& Pair : Counts)
                    {
                        Types.Add(FString::Printf(TEXT("%s=%d"), *Pair.Key.ToString(), Pair.Value));
                    }
                    Test.AddInfo(FString::Join(Types, TEXT(", ")));
                }
                return true;
            }
            if (!Window.IsValid())
            {
                if (Registry.IsLoadingAssets())
                {
                    return false;
                }

                const FAssetData Data = Registry.GetAssetByObjectPath(AssetPath, /* bIncludeOnlyOnDiskAssets */ true);
                if (!Test.TestTrue(TEXT("The saved smoke asset exists before the browser test"), Data.IsValid()))
                {
                    return true;
                }
                if (!Test.TestEqual(TEXT("Chinese alias persisted across editor restarts"), UAssetAliasLibrary::GetAlias(AssetPath),
                        FString(TEXT("\u5DE8\u578B\u77F3\u5934"))))
                {
                    return true;
                }

                FContentBrowserModule& Module = FModuleManager::GetModuleChecked<FContentBrowserModule>(TEXT("ContentBrowser"));
                if (!Test.TestTrue(TEXT("The editor registered a Content Browser view provider"), Module.GetContentBrowserViewExtender().IsBound()))
                {
                    return true;
                }
                PreviousLanguage = UAssetAliasLibrary::GetDisplayLanguage();
                UAssetAliasLibrary::SetDisplayLanguage(EAssetAliasDisplayLanguage::Chinese);

                FContentBrowserConfig Config;
                Config.InitialAssetViewType = EAssetViewType::Custom;
                Config.bCanSetAsPrimaryBrowser = false;
                const FName InstanceName(*FString::Printf(TEXT("AssetAliasAutomationBrowser_%s"), *FGuid::NewGuid().ToString(EGuidFormats::Digits)));
                IContentBrowserSingleton& BrowserSingleton = Module.Get();
                Browser = BrowserSingleton.CreateContentBrowser(InstanceName, nullptr, &Config);
                Window = SNew(SWindow)
                    .Title(FText::FromString(TEXT("Asset Alias Automation")))
                    .ClientSize(FVector2D(940.0, 540.0))
                    .SupportsMaximize(false)
                    .SupportsMinimize(false)
                    [Browser.ToSharedRef()];
                FSlateApplication::Get().AddWindow(Window.ToSharedRef());
                BrowserSingleton.SyncBrowserToAssets({ Data }, /* bAllowLockedBrowsers */ true, /* bFocusContentBrowser */ false, InstanceName);
                return false;
            }

            const TSharedRef<SWidget> BrowserWidget = Browser.ToSharedRef();
            const auto Toggle = StaticCastSharedPtr<SButton>(FindVisibleWidget(BrowserWidget,
                FName(TEXT("AssetAlias.LanguageToggle"))));
            const auto Row = StaticCastSharedPtr<STextBlock>(FindVisibleWidget(BrowserWidget,
                FName(TEXT("AssetAlias.AssetName"))));
            bSawToggle |= Toggle.IsValid();
            bSawRow |= Row.IsValid();
            if (Row) { LastRowText = Row->GetText().ToString(); }
            const auto Thumbnail = FindVisibleWidget(BrowserWidget, FName(TEXT("AssetAlias.Thumbnail")));
            if (!Toggle || !Row || !Thumbnail)
            {
                return false;
            }

            LastRowText = Row->GetText().ToString();
            const FString Expected = Stage == 1 ? AssetPath.GetAssetName() : FString(TEXT("\u5DE8\u578B\u77F3\u5934"));
            if (LastRowText != Expected)
            {
                return false;
            }
            Test.AddInfo(FString::Printf(TEXT("Content Browser row after %d language clicks: %s"), Stage, *LastRowText));
            if (Stage == 2)
            {
                const FAssetData Data = Registry.GetAssetByObjectPath(AssetPath, /* bIncludeOnlyOnDiskAssets */ true);
                Test.TestTrue(TEXT("Both button clicks leave the saved object path intact"), Data.IsValid() && Data.GetSoftObjectPath() == AssetPath);
                const auto Grid = FindVisibleWidget(BrowserWidget, TEXT("AssetAlias.Grid"));
                if (!bSentF2)
                {
                    if (!Grid) { return false; }
                    bSentF2 = true;
                    const FKeyEvent Event(EKeys::F2, FModifierKeysState(), 0, false, 0, 0);
                    Test.TestTrue(TEXT("Grid handles F2 for the synced asset"), Grid->OnPreviewKeyDown(Grid->GetCachedGeometry(), Event).IsEventHandled());
                }
                const auto Editor = StaticCastSharedPtr<SInlineEditableTextBlock>(FindVisibleWidget(BrowserWidget, TEXT("AssetAlias.Input")));
                if (!Editor) { return false; }
                if (!bSentSlowClick)
                {
                    if (!Editor->IsInEditMode()) { return false; }
                    Editor->ExitEditingMode();
                    bSentSlowClick = true;
                    TSet<FKey> Buttons{EKeys::LeftMouseButton};
                    const FPointerEvent Click(0, FVector2D::ZeroVector, FVector2D::ZeroVector, Buttons,
                        EKeys::LeftMouseButton, 0.f, FModifierKeysState());
                    Editor->OnMouseButtonDown(Editor->GetCachedGeometry(), Click);
                    return false;
                }
                if (!bSentNativeRename)
                {
                    if (!Editor->IsInEditMode()) { return false; }
                    Editor->ExitEditingMode();
                    for (auto Parent = Grid; Parent; Parent = Parent->GetParentWidget())
                    {
                        if (Parent->GetType() == FName(TEXT("SAssetView")))
                        {
                            const auto View = StaticCastSharedPtr<SAssetView>(Parent);
                            const auto Selected = View->GetSelectedItems();
                            if (Selected.Num() != 1) { return false; }
                            View->RenameItem(Selected[0]);
                            bSentNativeRename = true;
                            break;
                        }
                    }
                    return false;
                }
                return Editor->IsInEditMode();
            }

            Toggle->SimulateClick();
            ++Stage;
            const EAssetAliasDisplayLanguage ExpectedLanguage = Stage == 1 ? EAssetAliasDisplayLanguage::English : EAssetAliasDisplayLanguage::Chinese;
            Test.TestTrue(TEXT("One Slate button click switches the display language"), UAssetAliasLibrary::GetDisplayLanguage() == ExpectedLanguage);
            return false;
        }

    private:
        FAutomationTestBase& Test;
        FSoftObjectPath AssetPath;
        double Deadline;
        int32 Stage = 0;
        bool bSentSlowClick = false;
        bool bSentNativeRename = false;
        bool bSentF2 = false;
        bool bSawToggle = false;
        bool bSawRow = false;
        FString LastRowText;
        EAssetAliasDisplayLanguage PreviousLanguage = EAssetAliasDisplayLanguage::Chinese;
        TSharedPtr<SWidget> Browser;
        TSharedPtr<SWindow> Window;
    };
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAssetAliasBrowserLanguageTest,
    "AssetAlias.UI.ContentBrowserLanguageToggle", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAssetAliasBrowserLanguageTest::RunTest(const FString& /* Parameters */)
{
    if (FCString::Strcmp(FApp::GetProjectName(), TEXT("AssetAliasTest")) != 0)
    {
        AddInfo(TEXT("This Slate test is scoped to the isolated AssetAliasTest project."));
        return true;
    }
    FString Package;
    if (!TestTrue(TEXT("Pass -AssetAliasSmokePackage with the previously saved smoke package"),
            FParse::Value(FCommandLine::Get(), TEXT("AssetAliasSmokePackage="), Package) &&
            Package.StartsWith(TEXT("/Game/AssetAliasSmoke/Run_"))))
    {
        return false;
    }
    const FString Name = FPaths::GetCleanFilename(Package);
    FAutomationTestFramework::Get().EnqueueLatentCommand(
        MakeShared<AssetAliasBrowserTests::FVerifyBrowserLanguage>(*this, FSoftObjectPath(Package + TEXT(".") + Name)));
    return true;
}

#endif
