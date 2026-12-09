#include "AssetAliasMaterialPicker.h"

#include "AssetAliasSubsystem.h"
#include "AssetRegistry/AssetData.h"
#include "ContentBrowserModule.h"
#include "Editor.h"
#include "Materials/MaterialInterface.h"
#include "Modules/ModuleManager.h"
#include "Widgets/SNullWidget.h"
#include "Widgets/Text/STextBlock.h"

namespace UE::AssetAlias::Private
{
    namespace
    {
        FDelegateHandle MaterialAliasGenerator;

        TSharedRef<SWidget> MakeMaterialAlias(const FAssetData& Asset)
        {
            const UClass* Class = Asset.GetClass();
            if (!Class || !Class->IsChildOf(UMaterialInterface::StaticClass()))
            {
                return SNullWidget::NullWidget;
            }

            const FSoftObjectPath Path = Asset.GetSoftObjectPath();
            return SNew(STextBlock)
                .Visibility_Lambda([Path]
                {
                    const auto* Subsystem = GEditor ? GEditor->GetEditorSubsystem<UAssetAliasSubsystem>() : nullptr;
                    return Subsystem && Subsystem->IsChinese() && !Subsystem->Alias(Path).IsEmpty()
                        ? EVisibility::HitTestInvisible : EVisibility::Collapsed;
                })
                .Text_Lambda([Path]
                {
                    const auto* Subsystem = GEditor ? GEditor->GetEditorSubsystem<UAssetAliasSubsystem>() : nullptr;
                    return Subsystem && Subsystem->IsChinese() ? FText::FromString(Subsystem->Alias(Path)) : FText::GetEmpty();
                });
        }
    }

    void RegisterMaterialPickerAliases()
    {
        if (!MaterialAliasGenerator.IsValid())
        {
            auto& Browser = FModuleManager::LoadModuleChecked<FContentBrowserModule>(TEXT("ContentBrowser"));
            const auto Generator = FOnGenerateAssetViewExtraStateIndicators::CreateStatic(&MakeMaterialAlias);
            MaterialAliasGenerator = Browser.AddAssetViewExtraStateGenerator(FAssetViewExtraStateGenerator(Generator, Generator));
        }
    }

    void UnregisterMaterialPickerAliases()
    {
        if (MaterialAliasGenerator.IsValid())
        {
            if (auto* Browser = FModuleManager::GetModulePtr<FContentBrowserModule>(TEXT("ContentBrowser")))
            {
                Browser->RemoveAssetViewExtraStateGenerator(MaterialAliasGenerator);
            }
            MaterialAliasGenerator.Reset();
        }
    }
}
