#include "AssetAliasOutliner.h"
#include "Widgets/Input/SButton.h"

#include "ActorTreeItem.h"
#include "Engine/Level.h"
#include "GameFramework/Actor.h"
#include "ISceneOutliner.h"
#include "ISceneOutlinerColumn.h"
#include "Misc/ConfigCacheIni.h"
#include "Modules/ModuleManager.h"
#include "SceneOutlinerModule.h"
#include "UObject/Package.h"
#include "Widgets/Input/SEditableText.h"
#include "Widgets/SNullWidget.h"

#define LOCTEXT_NAMESPACE "AssetAliasOutliner"

namespace
{
    constexpr TCHAR AliasSection[] = TEXT("AssetAlias.ActorAliases");
    FDelegateHandle ColumnRegistration;
    bool bShowChinese = true;

    FString ActorKey(const AActor* Actor)
    {
        const ULevel* Level = Actor ? Actor->GetLevel() : nullptr;
        if (!Level || !Actor->GetActorGuid().IsValid())
        {
            return {};
        }
        const UPackage* Package = Level->GetOutermost();
        if (Package == GetTransientPackage() || Package->HasAnyPackageFlags(PKG_PlayInEditor))
        {
            return {};
        }
        const FString Map = Package->GetName();
        return Map.StartsWith(TEXT("/Temp/")) ? FString() : Map + TEXT(":") + Actor->GetActorGuid().ToString(EGuidFormats::Digits);
    }

    FString ReadAlias(const FString& Key)
    {
        FString Value;
        if (GConfig && !Key.IsEmpty())
        {
            GConfig->GetString(AliasSection, *Key, Value, GEditorPerProjectIni);
        }
        return Value;
    }

    class FActorAliasColumn final : public ISceneOutlinerColumn
    {
    public:
        explicit FActorAliasColumn(ISceneOutliner& InOutliner) : Outliner(InOutliner) {}

        static FName GetID() { return TEXT("AssetAlias.ActorAlias"); }
        FName GetColumnID() override { return GetID(); }

        SHeaderRow::FColumn::FArguments ConstructHeaderRowColumn() override
        {
            return SHeaderRow::Column(GetID())
                .HeaderContent()
                [
                    SNew(SButton)
                    .Text_Lambda([] { return bShowChinese ? LOCTEXT("ModeChinese", "别名 · 中文") : LOCTEXT("ModeEnglish", "名称 · English"); })
                    .OnClicked_Lambda([] { bShowChinese = !bShowChinese; return FReply::Handled(); })
                ]
                .FillWidth(0.35f);
        }

        const TSharedRef<SWidget> ConstructRowWidget(FSceneOutlinerTreeItemRef Item, const STableRow<FSceneOutlinerTreeItemPtr>&) override
        {
            const FActorTreeItem* ActorItem = Item->CastTo<FActorTreeItem>();
            if (!ActorItem || ActorKey(ActorItem->Actor.Get()).IsEmpty())
            {
                return SNullWidget::NullWidget;
            }
            const TWeakObjectPtr<AActor> Actor = ActorItem->Actor;
            return SNew(SEditableText)
                .IsReadOnly_Lambda([] { return !bShowChinese; })
                .Text_Lambda([Actor]
                {
                    if (!bShowChinese)
                    {
                        const AActor* Object = Actor.Get();
                        return Object ? FText::FromString(Object->GetActorLabel()) : FText::GetEmpty();
                    }
                    return FText::FromString(ReadAlias(ActorKey(Actor.Get())));
                })
                .HintText(LOCTEXT("AliasHint", "Add alias / 添加别名"))
                .ToolTipText(LOCTEXT("AliasTooltip", "Edit the alias without renaming the actor. Clear the text to remove the alias."))
                .SelectAllTextWhenFocused(true)
                .OnTextCommitted_Lambda([this, Actor](const FText& Text, ETextCommit::Type Commit)
                {
                    if (!bShowChinese || !GConfig || (Commit != ETextCommit::OnEnter && Commit != ETextCommit::OnUserMovedFocus))
                    {
                        return;
                    }
                    const FString Key = ActorKey(Actor.Get());
                    const FString Value = Text.ToString().TrimStartAndEnd();
                    if (Key.IsEmpty() || Value.Equals(ReadAlias(Key), ESearchCase::CaseSensitive))
                    {
                        return;
                    }
                    if (Value.IsEmpty())
                    {
                        GConfig->RemoveKey(AliasSection, *Key, GEditorPerProjectIni);
                    }
                    else
                    {
                        GConfig->SetString(AliasSection, *Key, *Value, GEditorPerProjectIni);
                    }
                    GConfig->Flush(false, GEditorPerProjectIni);
                    Outliner.FullRefresh();
                });
        }

        void PopulateSearchStrings(const ISceneOutlinerTreeItem& Item, TArray<FString>& Strings) const override
        {
            if (const FActorTreeItem* ActorItem = Item.CastTo<FActorTreeItem>())
            {
                FString Alias = ReadAlias(ActorKey(ActorItem->Actor.Get()));
                if (!Alias.IsEmpty())
                {
                    Strings.Add(MoveTemp(Alias));
                }
            }
        }

    private:
        ISceneOutliner& Outliner;
    };
}

void AssetAliasOutliner::Register()
{
    if (!ColumnRegistration.IsValid())
    {
        FSceneOutlinerModule& Module = FModuleManager::LoadModuleChecked<FSceneOutlinerModule>("SceneOutliner");
        ColumnRegistration = Module.OnCreateActorBrowserColumns().AddLambda([](FSceneOutlinerInitializationOptions& Options, UWorld*)
        {
            Options.ColumnMap.Add(FActorAliasColumn::GetID(), FSceneOutlinerColumnInfo(
                ESceneOutlinerColumnVisibility::Visible, 50,
                FCreateSceneOutlinerColumn::CreateLambda([](ISceneOutliner& Outliner) -> TSharedRef<ISceneOutlinerColumn>
                {
                    return MakeShared<FActorAliasColumn>(Outliner);
                })));
        });
    }
}

void AssetAliasOutliner::Unregister()
{
    if (FSceneOutlinerModule* Module = FModuleManager::GetModulePtr<FSceneOutlinerModule>("SceneOutliner"))
    {
        Module->OnCreateActorBrowserColumns().Remove(ColumnRegistration);
    }
    ColumnRegistration.Reset();
}

#undef LOCTEXT_NAMESPACE
