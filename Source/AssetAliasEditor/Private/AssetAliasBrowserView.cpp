#include "AssetAliasBrowserView.h"
#include "Framework/MultiBox/MultiBoxBuilder.h"
#include "Algo/AnyOf.h"
#include "Misc/Paths.h"
#include "Framework/Notifications/NotificationManager.h"
#include "Widgets/Notifications/SNotificationList.h"

#include "AssetAliasLibrary.h"
#include "AssetAliasSubsystem.h"
#include "Editor.h"
#include "AssetThumbnail.h"
#include "ThumbnailRendering/ThumbnailManager.h"
#include "SAssetView.h"
#include "Async/Async.h"
#include "AssetRegistry/AssetData.h"
#include "ContentBrowserItem.h"
#include "Experimental/ContentBrowserExtensionUtils.h"
#include "ContentBrowserDataDragDropOp.h"
#include "Framework/Application/SlateApplication.h"
#include "Types/ISlateMetaData.h"
#include "Styling/AppStyle.h"
#include "UObject/SoftObjectPath.h"
#include "Widgets/Images/SImage.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"
#include "Widgets/Text/SInlineEditableTextBlock.h"
#include "Misc/MessageDialog.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Views/STileView.h"
#include "Widgets/Views/SListView.h"
#include "Widgets/Views/STableRow.h"

void EditChineseName(FSoftObjectPath AssetPath);
void EditChineseFolder(FString FolderPath);

#define LOCTEXT_NAMESPACE "AssetAliasBrowserView"

namespace UE::AssetAlias::Private
{
    using FItemPtr = TSharedPtr<FAssetViewItem>;
    using FTileView = STileView<FItemPtr>;

    constexpr float DefaultTileSize = 128.f;
    constexpr float TileWidthPadding = 8.f;
    constexpr float TileHeightPadding = 9.f;
    constexpr float TileCaptionHeight = 67.f;

    static void ReportOperation(const FText& Operation, int32 Succeeded, int32 Failed)
    {
        FNotificationInfo Info(FText::Format(LOCTEXT("OperationResult", "{0}：成功 {1}，失败 {2}"), Operation, Succeeded, Failed));
        Info.ExpireDuration = Failed ? 6.f : 3.f;
        if (auto Notice = FSlateNotificationManager::Get().AddNotification(Info))
        {
            Notice->SetCompletionState(Failed ? SNotificationItem::CS_Fail : SNotificationItem::CS_Success);
        }
    }
    static TMap<FSoftObjectPath, TArray<TWeakPtr<SInlineEditableTextBlock>>> NameEditors;

    struct FNativeRenameRequest
    {
        using FMember = FSimpleDelegate FAssetViewItem::*;
        friend FMember GetNativeRenameRequest(FNativeRenameRequest);
    };
    template <FNativeRenameRequest::FMember Member>
    struct TNativeRenameRequestBinding
    {
        friend FNativeRenameRequest::FMember GetNativeRenameRequest(FNativeRenameRequest) { return Member; }
    };
    template struct TNativeRenameRequestBinding<&FAssetViewItem::RenameRequestedEvent>;

    struct FNativeThumbnailSize
    {
        using FMethod = float (SAssetView::*)() const;
        friend FMethod GetNativeThumbnailSize(FNativeThumbnailSize);
    };
    template <FNativeThumbnailSize::FMethod Method>
    struct TNativeThumbnailSizeBinding
    {
        friend FNativeThumbnailSize::FMethod GetNativeThumbnailSize(FNativeThumbnailSize) { return Method; }
    };
    template struct TNativeThumbnailSizeBinding<&SAssetView::GetThumbnailSizeValue>;

    struct FNativeThumbnailPreset
    {
        using FMethod = EThumbnailSize (SAssetView::*)() const;
        friend FMethod GetNativeThumbnailPreset(FNativeThumbnailPreset);
    };
    template <FNativeThumbnailPreset::FMethod Method>
    struct TNativeThumbnailPresetBinding
    {
        friend FNativeThumbnailPreset::FMethod GetNativeThumbnailPreset(FNativeThumbnailPreset) { return Method; }
    };
    template struct TNativeThumbnailPresetBinding<&SAssetView::GetThumbnailSize>;

    class SAliasTileView : public FTileView
    {
    public:
        float GetTileWidth() const { return GetItemWidth(); }

        FReply OnPreviewKeyDown(const FGeometry& Geometry, const FKeyEvent& Event) override
        {
            if (Event.GetKey() == EKeys::F2 && GetNumItemsSelected() == 1)
            {
                return OnKeyDown(Geometry, Event);
            }
            return FTileView::OnPreviewKeyDown(Geometry, Event);
        }

        virtual FReply OnKeyDown(const FGeometry& Geometry, const FKeyEvent& Event) override
        {
            const auto Selected = GetSelectedItems();
            if (Event.GetKey() == EKeys::D && Event.IsControlDown() && !Event.IsShiftDown() && !Event.IsAltDown())
            {
                int32 Succeeded = 0;
                int32 Failed = 0;
                for (const auto& SelectedItem : Selected)
                {
                    FAssetData Data;
                    if (SelectedItem && SelectedItem->GetItem().Legacy_TryGetAssetData(Data) && !Data.IsRedirector())
                    {
                        if (UAssetAliasLibrary::DuplicateWithAlias(Data.GetSoftObjectPath())) { ++Succeeded; }
                        else { ++Failed; }
                    }
                }
                if (Succeeded || Failed)
                {
                    ReportOperation(LOCTEXT("CopyResult", "复制资产"), Succeeded, Failed);
                    return FReply::Handled();
                }
            }
            if (Event.GetKey() == EKeys::F2 && Selected.Num() == 1)
            {
                if (Selected[0] && !Selected[0]->GetItem().IsTemporary())
                {
                    ((*Selected[0]).*GetNativeRenameRequest(FNativeRenameRequest{})).ExecuteIfBound();
                }
                return FReply::Handled();
            }
            return FTileView::OnKeyDown(Geometry, Event);
        }

        virtual void Tick(const FGeometry& Geometry, const double Time, const float Delta) override
        {
            const auto Owner = FindAssetView();
            const float Size = Owner ? ((*Owner).*GetNativeThumbnailSize(FNativeThumbnailSize{}))() : DefaultTileSize;
            if (Size > 0.f && !FMath::IsNearlyEqual(Size, TileSize))
            {
                TileSize = Size;
                SetItemWidth(Size + TileWidthPadding);
                SetItemHeight(Size + TileCaptionHeight + TileHeightPadding);
            }
            FTileView::Tick(Geometry, Time, Delta);
        }

        virtual FReply OnMouseWheel(const FGeometry& Geometry, const FPointerEvent& Event) override
        {
            if (Event.IsControlDown() && !FMath::IsNearlyZero(Event.GetWheelDelta()))
            {
                if (const auto Owner = FindAssetView())
                {
                    const int32 Current = static_cast<int32>(((*Owner).*GetNativeThumbnailPreset(FNativeThumbnailPreset{}))());
                    const int32 Next = FMath::Clamp(Current + (Event.GetWheelDelta() > 0 ? 1 : -1),
                        static_cast<int32>(EThumbnailSize::Tiny), static_cast<int32>(EThumbnailSize::MAX) - 1);
                    Owner->SetCurrentThumbnailSize(static_cast<EThumbnailSize>(Next));
                    return FReply::Handled();
                }
            }
            return FTileView::OnMouseWheel(Geometry, Event);
        }

    private:
        TSharedPtr<SAssetView> FindAssetView() const
        {
            for (auto Parent = GetParentWidget(); Parent; Parent = Parent->GetParentWidget())
            {
                if (Parent->GetType() == FName(TEXT("SAssetView")))
                {
                    return StaticCastSharedPtr<SAssetView>(Parent);
                }
            }
            return nullptr;
        }

        float TileSize = DefaultTileSize;
    };

    // UE 5.8 exports the native commit method, but its experimental extender does not forward it.
    struct FNativeCommit
    {
        using FMethod = void (SAssetView::*)(const FItemPtr&, const FString&, const FSlateRect&, ETextCommit::Type);
        friend FMethod GetNativeCommit(FNativeCommit);
    };
    template <FNativeCommit::FMethod Method>
    struct TNativeCommitBinding
    {
        friend FNativeCommit::FMethod GetNativeCommit(FNativeCommit) { return Method; }
    };
    template struct TNativeCommitBinding<&SAssetView::AssetRenameCommit>;



    static FSimpleMulticastDelegate RefreshViews;


    static FText GetAssetTypeLabel(const FAssetData& AssetData)
    {
        static const TMap<FName, FText> Labels =
        {
            { FName(TEXT("StaticMesh")), LOCTEXT("TypeStaticMesh", "静态网格体") },
            { FName(TEXT("SkeletalMesh")), LOCTEXT("TypeSkeletalMesh", "骨骼网格体") },
            { FName(TEXT("Material")), LOCTEXT("TypeMaterial", "材质") },
            { FName(TEXT("MaterialInstanceConstant")), LOCTEXT("TypeMaterialInstanceConstant", "材质实例") },
            { FName(TEXT("MaterialFunction")), LOCTEXT("TypeMaterialFunction", "材质函数") },
            { FName(TEXT("MaterialFunctionInstance")), LOCTEXT("TypeMaterialFunctionInstance", "材质函数实例") },
            { FName(TEXT("Texture2D")), LOCTEXT("TypeTexture2D", "纹理（图片）") },
            { FName(TEXT("TextureCube")), LOCTEXT("TypeTextureCube", "立方体纹理") },
            { FName(TEXT("TextureRenderTarget2D")), LOCTEXT("TypeTextureRenderTarget2D", "渲染目标") },
            { FName(TEXT("Blueprint")), LOCTEXT("TypeBlueprint", "蓝图类") },
            { FName(TEXT("DreamWidgetBlueprint")), LOCTEXT("TypeDreamWidgetBlueprint", "DreamGUI控件蓝图") },
            { FName(TEXT("WidgetBlueprint")), LOCTEXT("TypeWidgetBlueprint", "控件蓝图") },
            { FName(TEXT("AnimBlueprint")), LOCTEXT("TypeAnimBlueprint", "动画蓝图") },
            { FName(TEXT("AnimSequence")), LOCTEXT("TypeAnimSequence", "动画序列") },
            { FName(TEXT("AnimMontage")), LOCTEXT("TypeAnimMontage", "动画蒙太奇") },
            { FName(TEXT("Skeleton")), LOCTEXT("TypeSkeleton", "骨架") },
            { FName(TEXT("PhysicsAsset")), LOCTEXT("TypePhysicsAsset", "物理资产") },
            { FName(TEXT("SoundWave")), LOCTEXT("TypeSoundWave", "音频") },
            { FName(TEXT("SoundCue")), LOCTEXT("TypeSoundCue", "声音提示") },
            { FName(TEXT("World")), LOCTEXT("TypeWorld", "关卡") },
            { FName(TEXT("DataTable")), LOCTEXT("TypeDataTable", "数据表") },
            { FName(TEXT("DataAsset")), LOCTEXT("TypeDataAsset", "数据资产") },
            { FName(TEXT("NiagaraSystem")), LOCTEXT("TypeNiagaraSystem", "Niagara 系统") },
            { FName(TEXT("NiagaraEmitter")), LOCTEXT("TypeNiagaraEmitter", "Niagara 发射器") },
            { FName(TEXT("NiagaraScript")), LOCTEXT("TypeNiagaraScript", "Niagara 脚本") },
            { FName(TEXT("NiagaraParameterCollection")), LOCTEXT("TypeNiagaraParameterCollection", "Niagara 参数集合") },
            { FName(TEXT("NiagaraEffectType")), LOCTEXT("TypeNiagaraEffectType", "Niagara 特效类型") },
            { FName(TEXT("ParticleSystem")), LOCTEXT("TypeParticleSystem", "粒子系统（Cascade）") },
            { FName(TEXT("MaterialParameterCollection")), LOCTEXT("TypeMaterialParameterCollection", "材质参数集合") },
            { FName(TEXT("MaterialLayer")), LOCTEXT("TypeMaterialLayer", "材质层") },
            { FName(TEXT("MaterialLayerInstance")), LOCTEXT("TypeMaterialLayerInstance", "材质层实例") },
            { FName(TEXT("MaterialLayerBlend")), LOCTEXT("TypeMaterialLayerBlend", "材质层混合") },
            { FName(TEXT("MaterialLayerBlendInstance")), LOCTEXT("TypeMaterialLayerBlendInstance", "材质层混合实例") },
            { FName(TEXT("SubsurfaceProfile")), LOCTEXT("TypeSubsurfaceProfile", "次表面散射配置") },
            { FName(TEXT("LevelSequence")), LOCTEXT("TypeLevelSequence", "关卡序列") },
            { FName(TEXT("LevelVariantSets")), LOCTEXT("TypeLevelVariantSets", "关卡变体集") },
            { FName(TEXT("PhysicalMaterial")), LOCTEXT("TypePhysicalMaterial", "物理材质") },
            { FName(TEXT("GeometryCollection")), LOCTEXT("TypeGeometryCollection", "几何体集合") },
            { FName(TEXT("LandscapeLayerInfoObject")), LOCTEXT("TypeLandscapeLayerInfoObject", "地形层信息") },
            { FName(TEXT("ObjectRedirector")), LOCTEXT("TypeObjectRedirector", "重定向器") },
        };
        const FName ClassName = AssetData.AssetClassPath.GetAssetName();
        if (const FText* Label = Labels.Find(ClassName))
        {
            return *Label;
        }
        return FText::AsCultureInvariant(FName::NameToDisplayString(ClassName.ToString(), false));
    }

    static FText GetRowName(const FItemPtr& Item)
    {
        if (!Item.IsValid())
        {
            return FText::GetEmpty();
        }

        const FContentBrowserItem& BrowserItem = Item->GetItem();
        if (BrowserItem.IsFolder() && UAssetAliasLibrary::GetDisplayLanguage() == EAssetAliasDisplayLanguage::Chinese)
        {
            if (auto* Subsystem = GEditor ? GEditor->GetEditorSubsystem<UAssetAliasSubsystem>() : nullptr)
            {
                const FString Alias = Subsystem->FolderAlias(BrowserItem.GetInternalPath().ToString());
                if (!Alias.IsEmpty()) { return FText::AsCultureInvariant(Alias); }
            }
        }
        FAssetData AssetData;
        if (BrowserItem.IsFile() && !BrowserItem.IsTemporary() && BrowserItem.Legacy_TryGetAssetData(AssetData))
        {
            const FSoftObjectPath ObjectPath = AssetData.GetSoftObjectPath();
            if (!ObjectPath.IsNull())
            {
                FString DisplayName = UAssetAliasLibrary::GetDisplayName(ObjectPath);
                if (!DisplayName.IsEmpty())
                {
                    return FText::AsCultureInvariant(MoveTemp(DisplayName));
                }
            }
        }

        return BrowserItem.GetDisplayName();
    }

    static void CommitTemporary(TWeakPtr<SWidget> Grid, FItemPtr Item, const FString& Name, ETextCommit::Type Commit)
    {
        for (auto Parent = Grid.Pin(); Parent; Parent = Parent->GetParentWidget())
        {
            if (Parent->GetType() == FName(TEXT("SAssetView")))
            {
                auto Browser = StaticCastSharedPtr<SAssetView>(Parent);
                if (Browser->HasDeferredItemToCreate())
                {
                    FString RealName = Name;
                    FString ExpectedPath;
                    auto* Subsystem = GEditor ? GEditor->GetEditorSubsystem<UAssetAliasSubsystem>() : nullptr;
                    if (Commit == ETextCommit::OnEnter)
                    {
                        const FString FolderPath = FPaths::GetPath(Item->GetItem().GetInternalPath().ToString());
                        if (!(FolderPath == TEXT("/Game") || FolderPath.StartsWith(TEXT("/Game/"))) ||
                            Algo::AnyOf(FolderPath, [](TCHAR Character) { return Character > 127; }))
                        {
                            Commit = ETextCommit::OnCleared;
                            FMessageDialog::Open(EAppMsgType::Ok, LOCTEXT("InvalidFolderParent", "请在项目内容下的英文路径中创建文件夹。"));
                        }
                        else if (Algo::AnyOf(Name, [](TCHAR Character) { return Character > 127; }))
                        {
                            FString Stem = UAssetAliasLibrary::TranslateToEnglish(Name);
                            if (Stem == TEXT("Asset")) { Stem = Item->GetItem().IsFolder() ? TEXT("Folder") : TEXT("Asset"); }
                            RealName = Stem.Left(64) + TEXT("_") + FGuid::NewGuid().ToString(EGuidFormats::Digits).Left(12);
                            ExpectedPath = FolderPath / RealName;
                        }
                    }
                    ((*Browser).*GetNativeCommit(FNativeCommit{}))(Item, RealName, FSlateRect(), Commit);
                    if (Subsystem && !ExpectedPath.IsEmpty())
                    {
                        if (Item->GetItem().IsFolder())
                        {
                            if (FPaths::DirectoryExists(FPaths::ProjectContentDir() / ExpectedPath.Mid(6)))
                            {
                                Subsystem->SetFolderAlias(ExpectedPath, Name);
                            }
                        }
                        else if (UObject* Created = FSoftObjectPath(ExpectedPath + TEXT(".") + RealName).ResolveObject())
                        {
                            Subsystem->SetAliasValue(FSoftObjectPath(Created), Name);
                        }
                    }
                }
                return;
            }
        }
    }

    static TSharedRef<ITableRow> GenerateTile(FItemPtr Item, const TSharedRef<STableViewBase>& OwnerTable,
        TSharedPtr<FAssetThumbnailPool> Pool)
    {
        FAssetData AssetData;
        const bool bHasAsset = Item && Item->GetItem().IsFile() && !Item->GetItem().IsTemporary()
            && Item->GetItem().Legacy_TryGetAssetData(AssetData) && AssetData.IsValid();
        const bool bFolder = Item && Item->GetItem().IsFolder();
        const FText TypeLabel = bHasAsset ? GetAssetTypeLabel(AssetData) : FText::GetEmpty();
        const FText ClassLabel = bHasAsset ? FText::AsCultureInvariant(AssetData.AssetClassPath.GetAssetName().ToString()) : FText::GetEmpty();
        const TWeakPtr<SAliasTileView> WeakTable = StaticCastSharedRef<SAliasTileView>(OwnerTable);
        TSharedRef<SWidget> Preview = SNew(SImage)
            .Image(FAppStyle::GetBrush(bFolder ? TEXT("ContentBrowser.ListViewFolderIcon") : TEXT("ContentBrowser.ColumnViewAssetIcon")))
            .ColorAndOpacity_Lambda([Item, bFolder]() -> FSlateColor
            {
                if (bFolder)
                {
                    const auto Color = UE::Editor::ContentBrowser::ExtensionUtils::GetFolderColor(Item->GetItem());
                    return Color.IsSet() ? FSlateColor(Color.GetValue()) : FAppStyle::GetSlateColor("ContentBrowser.DefaultFolderColor");
                }
                return FSlateColor::UseForeground();
            });
        if (bHasAsset)
        {
            const auto Thumbnail = MakeShared<FAssetThumbnail>(FAssetData(), 256, 256, Pool);
            if (!Item->GetItem().UpdateThumbnail(*Thumbnail))
            {
                Thumbnail->SetAsset(AssetData);
            }
            FAssetThumbnailConfig Config;
            Config.ShowAssetBorder = true;
            Config.bAllowRealTimeOnHovered = false;
            Preview = Thumbnail->MakeThumbnailWidget(Config);
        }
        const FSoftObjectPath Path = AssetData.GetSoftObjectPath();
        const bool bTemporary = Item && Item->GetItem().IsTemporary();
        TSharedRef<SInlineEditableTextBlock> NameEditor = SNew(SInlineEditableTextBlock)
            .AddMetaData<FTagMetaData>(FTagMetaData(TEXT("AssetAlias.Input")))
            .Font(FAppStyle::GetFontStyle("ContentBrowser.AssetTileViewNameFont"))
            .ToolTipText_Lambda([Item, Path, bFolder]
            {
                const FString RealPath = Path.IsValid() ? Path.ToString() : Item->GetItem().GetInternalPath().ToString();
                const auto* Subsystem = GEditor ? GEditor->GetEditorSubsystem<UAssetAliasSubsystem>() : nullptr;
                const FString Alias = bFolder && Subsystem ? Subsystem->FolderAlias(RealPath) : UAssetAliasLibrary::GetAlias(Path);
                return FText::Format(LOCTEXT("NameDetails", "中文别名：{0}\n真实名称：{1}\n真实路径：{2}"),
                    FText::AsCultureInvariant(Alias.IsEmpty() ? TEXT("—") : Alias), Item->GetItem().GetDisplayName(), FText::AsCultureInvariant(RealPath));
            })
            .Text_Lambda([Item] { return GetRowName(Item); })
            .IsReadOnly(!bTemporary && !bFolder && (!bHasAsset || AssetData.IsRedirector()))
            .IsSelected_Lambda([Grid = TWeakPtr<FTileView>(StaticCastSharedRef<FTileView>(OwnerTable)), Item]
            {
                const auto View = Grid.Pin();
                return View && View->GetNumItemsSelected() == 1 && View->GetSelectedItems().Contains(Item);
            })
            .DelayedLeftClickEntersEditMode(true)
            .OverflowPolicy(ETextOverflowPolicy::Ellipsis)
            .OnTextCommitted_Lambda([Path, Item, bFolder, bTemporary, Grid = TWeakPtr<SWidget>(OwnerTable)](const FText& Text, ETextCommit::Type Commit)
            {
                const FString Name = Text.ToString().TrimStartAndEnd();
                const bool bSubmit = Commit == ETextCommit::OnEnter || Commit == ETextCommit::OnUserMovedFocus || Commit == ETextCommit::Default;
                if (bSubmit && UAssetAliasLibrary::GetDisplayLanguage() == EAssetAliasDisplayLanguage::English &&
                    Algo::AnyOf(Name, [](TCHAR Character) { return Character > 127; }))
                {
                    AsyncTask(ENamedThreads::GameThread, [Grid, Item, bTemporary]
                    {
                        if (bTemporary)
                        {
                            CommitTemporary(Grid, Item, FString(), ETextCommit::OnCleared);
                        }
                        FMessageDialog::Open(EAppMsgType::Ok, LOCTEXT("EnglishModeNameRejected", "英文模式只允许 ASCII 字符。本次输入已取消。请切换到中文模式后输入中文名称。"));
                    });
                    return;
                }
                if (bTemporary)
                {
                    const bool bConfirm = (Commit == ETextCommit::OnEnter || Commit == ETextCommit::OnUserMovedFocus || Commit == ETextCommit::Default) && !Name.IsEmpty();
                    AsyncTask(ENamedThreads::GameThread, [Grid, Item, Name, bConfirm]
                    {
                        CommitTemporary(Grid, Item, Name, bConfirm ? ETextCommit::OnEnter : ETextCommit::OnCleared);
                    });
                    return;
                }
                if (bFolder && (Commit == ETextCommit::OnEnter || Commit == ETextCommit::OnUserMovedFocus || Commit == ETextCommit::Default) && !Name.IsEmpty())
                {
                    const FItemPtr FolderItem = Item;
                    const bool bChinese = UAssetAliasLibrary::GetDisplayLanguage() == EAssetAliasDisplayLanguage::Chinese;
                    AsyncTask(ENamedThreads::GameThread, [FolderItem, Name, bChinese]
                    {
                        auto* Subsystem = GEditor ? GEditor->GetEditorSubsystem<UAssetAliasSubsystem>() : nullptr;
                        if (!FolderItem || !Subsystem || !(bChinese
                            ? Subsystem->SetFolderAlias(FolderItem->GetItem().GetInternalPath().ToString(), Name)
                            : Subsystem->RenameFolder(FolderItem->GetItem(), Name)))
                        {
                            FMessageDialog::Open(EAppMsgType::Ok, LOCTEXT("FolderRenameFailed", "文件夹改名失败，请检查输出日志。"));
                        }
                    });
                    return;
                }
                if (Path.IsValid() && (Commit == ETextCommit::OnEnter || Commit == ETextCommit::OnUserMovedFocus || Commit == ETextCommit::Default) && !Name.IsEmpty())
                {
                    const bool bEnglish = UAssetAliasLibrary::GetDisplayLanguage() == EAssetAliasDisplayLanguage::English;
                    AsyncTask(ENamedThreads::GameThread, [Path, Name, bEnglish]
                    {
                        if (!bEnglish)
                        {
                            UAssetAliasLibrary::SetAlias(Path, Name);
                            return;
                        }
                        if (!UAssetAliasLibrary::RenameEnglish(Path, Name))
                        {
                            FMessageDialog::Open(EAppMsgType::Ok, LOCTEXT("InlineRenameFailed", "资产改名失败，请检查输出日志。"));
                        }
                    });
                }
            });
        TSharedRef<SWidget> NameWidget = NameEditor;
        if (bHasAsset && !AssetData.IsRedirector())
        {
            for (auto It = NameEditors.CreateIterator(); It; ++It)
            {
                It.Value().RemoveAll([](const auto& Entry) { return !Entry.IsValid(); });
                if (It.Value().IsEmpty()) { It.RemoveCurrent(); }
            }
            NameEditors.FindOrAdd(Path).Add(NameEditor);
            ((*Item).*GetNativeRenameRequest(FNativeRenameRequest{})).BindLambda([Path]
            {
                FAssetAliasBrowserView::BeginInlineRename(Path);
            });
        }
        if (bFolder && !bTemporary)
        {
            ((*Item).*GetNativeRenameRequest(FNativeRenameRequest{})).BindLambda([Weak = TWeakPtr<SInlineEditableTextBlock>(NameEditor)]
            {
                if (auto Editor = Weak.Pin()) { Editor->EnterEditingMode(); }
            });
        }
        const auto bDropHighlighted = MakeShared<bool>(false);
        const auto CanTransfer = [Item](const FContentBrowserItem& File, bool bCopy)
        {
            const auto& Folder = Item->GetItem();
            const FString InternalPath = Folder.GetInternalPath().ToString();
            return InternalPath.StartsWith(TEXT("/")) &&
                !Algo::AnyOf(InternalPath / File.GetItemName().ToString(), [](TCHAR C) { return C > 127; }) &&
                (bCopy ? File.CanCopy(Folder.GetVirtualPath()) : File.CanMove(Folder.GetVirtualPath()));
        };
        const auto Row = SNew(STableRow<FItemPtr>, OwnerTable)
            .OnDragEnter_Lambda([Item, bFolder, CanTransfer, bDropHighlighted](const FDragDropEvent& Event)
            {
                const auto Operation = Event.GetOperationAs<FContentBrowserDataDragDropOp>();
                if (!bFolder || Item->GetItem().IsTemporary() || !Operation || Operation->GetDraggedFiles().IsEmpty()) { return; }
                bool bCanCopy = false;
                bool bCanMove = false;
                for (const FContentBrowserItem& File : Operation->GetDraggedFiles())
                {
                    bCanCopy |= CanTransfer(File, true);
                    bCanMove |= CanTransfer(File, false);
                }
                *bDropHighlighted = bCanCopy || bCanMove;
                const FText Action = bCanCopy && bCanMove ? LOCTEXT("HoverCopyMove", "复制或移动到 {0}")
                    : bCanCopy ? LOCTEXT("HoverCopy", "复制到 {0}")
                    : bCanMove ? LOCTEXT("HoverMove", "移动到 {0}") : LOCTEXT("HoverRejected", "无法复制或移动到 {0}");
                Operation->SetToolTip(FText::Format(Action, GetRowName(Item)), FAppStyle::GetBrush(
                    *bDropHighlighted ? TEXT("Graph.ConnectorFeedback.OK") : TEXT("Graph.ConnectorFeedback.Error")));
            })
            .OnDragLeave_Lambda([bFolder, bDropHighlighted](const FDragDropEvent& Event)
            {
                *bDropHighlighted = false;
                if (const auto Operation = Event.GetOperationAs<FContentBrowserDataDragDropOp>(); bFolder && Operation)
                {
                    Operation->ResetToDefaultToolTip();
                }
            })
            .OnDrop_Lambda([Item, bFolder, CanTransfer, bDropHighlighted, Parent = TWeakPtr<STableViewBase>(OwnerTable)](const FDragDropEvent& Event)
            {
                const auto Operation = Event.GetOperationAs<FContentBrowserDataDragDropOp>();
                *bDropHighlighted = false;
                if (Operation && bFolder) { Operation->ResetToDefaultToolTip(); }
                const auto Widget = Parent.Pin();
                if (!bFolder || Item->GetItem().IsTemporary() || !Widget || !Operation || Operation->GetDraggedFiles().IsEmpty())
                {
                    return FReply::Unhandled();
                }
                const FContentBrowserItem Folder = Item->GetItem();
                const FName Destination = Folder.GetVirtualPath();
                const TArray<FContentBrowserItem> Files = Operation->GetDraggedFiles();
                const auto Transfer = [Files, Destination, CanTransfer](bool bCopy)
                {
                    int32 Succeeded = 0;
                    for (const FContentBrowserItem& File : Files)
                    {
                        if (CanTransfer(File, bCopy) && (bCopy ? File.Copy(Destination) : File.Move(Destination)))
                        {
                            ++Succeeded;
                        }
                    }
                    ReportOperation(bCopy ? LOCTEXT("DropCopyResult", "复制资产") : LOCTEXT("MoveResult", "移动资产"),
                        Succeeded, Files.Num() - Succeeded);
                };
                if (!Algo::AnyOf(Files, [&CanTransfer](const FContentBrowserItem& File)
                    { return CanTransfer(File, true) || CanTransfer(File, false); }))
                {
                    ReportOperation(LOCTEXT("DropUnavailable", "目标路径或资产不允许复制或移动"), 0, Files.Num());
                    return FReply::Handled();
                }
                FMenuBuilder Menu(true, nullptr);
                const auto AddAction = [&](const FText& Label, bool bCopy)
                {
                    const bool bAllowed = Algo::AnyOf(Files, [&](const FContentBrowserItem& File) { return CanTransfer(File, bCopy); });
                    Menu.AddMenuEntry(Label, FText::GetEmpty(), FSlateIcon(), FUIAction(
                        FExecuteAction::CreateLambda([Transfer, bCopy] { Transfer(bCopy); }),
                        FCanExecuteAction::CreateLambda([bAllowed] { return bAllowed; })));
                };
                AddAction(LOCTEXT("DropMoveHere", "移动到此处"), false);
                AddAction(LOCTEXT("DropCopyHere", "复制到此处"), true);
                FSlateApplication::Get().PushMenu(Widget.ToSharedRef(), FWidgetPath(), Menu.MakeWidget(),
                    Event.GetScreenSpacePosition(), FPopupTransitionEffect(FPopupTransitionEffect::ContextMenu));
                return FReply::Handled();
            })
            .OnDragDetected_Lambda([Grid = TWeakPtr<FTileView>(StaticCastSharedRef<FTileView>(OwnerTable))](const FGeometry&, const FPointerEvent& Event)
            {
                const auto View = Grid.Pin();
                if (!View || !Event.IsMouseButtonDown(EKeys::LeftMouseButton))
                {
                    return FReply::Unhandled();
                }
                TArray<FContentBrowserItem> Items;
                for (const auto& Selected : View->GetSelectedItems())
                {
                    if (Selected && !Selected->GetItem().IsTemporary())
                    {
                        Items.Add(Selected->GetItem());
                    }
                }
                return Items.IsEmpty() ? FReply::Unhandled()
                    : FReply::Handled().BeginDragDrop(FContentBrowserDataDragDropOp::New(Items));
            })
            .Padding(FMargin(4.f, 4.f, 4.f, 5.f))
            [
                SNew(SVerticalBox)
                + SVerticalBox::Slot().FillHeight(1.f)
                [
                    SNew(SBorder)
                    .BorderImage_Lambda([bFolder, bDropHighlighted]
                    {
                        if (*bDropHighlighted) { return FAppStyle::GetBrush("Menu.Background"); }
                        return bFolder ? FAppStyle::GetNoBrush() : FAppStyle::GetBrush("ContentBrowser.AssetTileItem.ThumbnailAreaBackground");
                    })
                    .Padding(bFolder ? 2.f : 0.f)
                    .Visibility(EVisibility::HitTestInvisible)
                    .AddMetaData<FTagMetaData>(FTagMetaData(bHasAsset ? TEXT("AssetAlias.Thumbnail") : TEXT("AssetAlias.Icon")))
                    [Preview]
                ]
                + SVerticalBox::Slot().AutoHeight().Padding(2.f, 4.f)
                [
                    SNew(STextBlock)
                    .Visibility(EVisibility::Collapsed)
                    .AddMetaData<FTagMetaData>(FTagMetaData(TEXT("AssetAlias.AssetName")))
                    .Text_Lambda([Item] { return GetRowName(Item); })
                    .ToolTipText_Lambda([Item] { return GetRowName(Item); })
                    .Font(FAppStyle::GetFontStyle("NormalFont"))
                    .Justification(ETextJustify::Left)
                    .OverflowPolicy(ETextOverflowPolicy::Ellipsis)
                ]
                + SVerticalBox::Slot().AutoHeight()
                [
                    SNew(SBox).HeightOverride(TileCaptionHeight)
                    [
                        SNew(SBorder)
                        .BorderImage(bFolder ? FAppStyle::GetNoBrush() : FAppStyle::GetBrush("ContentBrowser.AssetTileItem.NameAreaBackground"))
                        .Padding(FMargin(4.f, 6.f, 4.f, 4.f))
                        [
                            SNew(SVerticalBox)
                            + SVerticalBox::Slot().FillHeight(1.f).VAlign(VAlign_Top)
                            [NameWidget]
                            + SVerticalBox::Slot().AutoHeight()
                            [
                                SNew(SBox).HeightOverride(14.f).VAlign(VAlign_Bottom)
                                [
                                    SNew(STextBlock)
                                    .Visibility(bHasAsset ? EVisibility::Visible : EVisibility::Collapsed)
                                    .Text_Lambda([WeakTable, TypeLabel]
                                    {
                                        const auto Table = WeakTable.Pin();
                                        if (Table && Table->GetTileWidth() < 110.f && TypeLabel.ToString().Len() > 4)
                                        {
                                            return FText::AsCultureInvariant(TypeLabel.ToString().Left(3) + TEXT("…"));
                                        }
                                        return TypeLabel;
                                    })
                                    .ToolTipText(FText::Format(LOCTEXT("TypeBadgeTooltip", "{0} ({1})"), TypeLabel, ClassLabel))
                                    .Font(FAppStyle::GetFontStyle("ContentBrowser.AssetTileViewClassNameFont"))
                                    .ColorAndOpacity(FSlateColor::UseSubduedForeground())
                                    .OverflowPolicy(ETextOverflowPolicy::Ellipsis)
                                ]
                            ]
                        ]
                    ]
                ]
            ];
        if (bTemporary)
        {
            NameEditor->RegisterActiveTimer(0.f, FWidgetActiveTimerDelegate::CreateLambda(
                [Weak = TWeakPtr<SInlineEditableTextBlock>(NameEditor)](double, float)
                {
                    if (auto Editor = Weak.Pin()) { Editor->EnterEditingMode(); }
                    return EActiveTimerReturnType::Stop;
                }));
        }
        return Row;
    }
}

TSharedPtr<IContentBrowserViewExtender> FAssetAliasBrowserView::Create()
{
    TSharedRef<FAssetAliasBrowserView> View = MakeShared<FAssetAliasBrowserView>();
    View->RefreshHandle = UE::AssetAlias::Private::RefreshViews.AddSP(View, &FAssetAliasBrowserView::RefreshNames);
    return View;
}

FAssetAliasBrowserView::~FAssetAliasBrowserView()
{
    UE::AssetAlias::Private::RefreshViews.Remove(RefreshHandle);
}

bool FAssetAliasBrowserView::BeginInlineRename(const FSoftObjectPath& Path)
{
    if (auto* Editors = UE::AssetAlias::Private::NameEditors.Find(Path))
    {
        for (const auto& Entry : *Editors)
        {
            if (auto Editor = Entry.Pin(); Editor && FSlateApplication::Get().FindWidgetWindow(Editor.ToSharedRef()))
            {
                // Let the context menu finish restoring focus before opening the editor.
                Editor->RegisterActiveTimer(0.03f, FWidgetActiveTimerDelegate::CreateLambda(
                    [Weak = Entry, Deadline = FPlatformTime::Seconds() + 1.0](double, float)
                    {
                        const auto Target = Weak.Pin();
                        if (!Target || Target->IsInEditMode() || FPlatformTime::Seconds() >= Deadline)
                        {
                            return EActiveTimerReturnType::Stop;
                        }
                        auto& Slate = FSlateApplication::Get();
                        if (Slate.HasAnyMouseCaptor() || !Slate.FindWidgetWindow(Target.ToSharedRef()))
                        {
                            return EActiveTimerReturnType::Continue;
                        }
                        Target->EnterEditingMode();
                        return Target->IsInEditMode() ? EActiveTimerReturnType::Stop : EActiveTimerReturnType::Continue;
                    }));
                return true;
            }
        }
    }
    return false;
}

void FAssetAliasBrowserView::RefreshAll()
{
    UE::AssetAlias::Private::RefreshViews.Broadcast();
}

TSharedRef<SWidget> FAssetAliasBrowserView::CreateView(TArray<TSharedPtr<FAssetViewItem>>* InItemsSource)
{
    using namespace UE::AssetAlias::Private;

    // SAssetView owns the source array and binds these delegates before creating the widget.
    const auto Pool = UThumbnailManager::Get().GetSharedThumbnailPool();
    TSharedRef<FTileView> View = SNew(SAliasTileView)
        .AddMetaData<FTagMetaData>(FTagMetaData(TEXT("AssetAlias.Grid")))
        .ItemWidth(DefaultTileSize + TileWidthPadding)
        .ItemHeight(DefaultTileSize + TileCaptionHeight + TileHeightPadding)
        .ItemAlignment(EListItemAlignment::LeftAligned)
        .ListItemsSource(InItemsSource)
        .SelectionMode(ESelectionMode::Multi)
        .OnGenerateTile_Static(&GenerateTile, TSharedPtr<FAssetThumbnailPool>(Pool))
        .OnSelectionChanged(SelectionChanged)
        .OnItemScrolledIntoView_Lambda([Scrolled = ItemScrolledIntoView](FItemPtr Item, const TSharedPtr<ITableRow>& Row)
        {
            if (!Item || !Item->GetItem().IsTemporary())
            {
                Scrolled.ExecuteIfBound(Item, Row);
            }
        })
        .OnMouseButtonDoubleClick(ItemDoubleClicked)
        .OnContextMenuOpening(ContextMenuOpening);

    ListView = View;
    return SNew(SVerticalBox)
        + SVerticalBox::Slot()
        .AutoHeight()
        .HAlign(HAlign_Right)
        .Padding(4.0f)
        [
            SNew(SButton)
            .ButtonStyle(&FAppStyle::Get().GetWidgetStyle<FButtonStyle>("SimpleButton"))
            .AddMetaData<FTagMetaData>(FTagMetaData(TEXT("AssetAlias.LanguageToggle")))
            .Text_Lambda([]
            {
                return UAssetAliasLibrary::GetDisplayLanguage() == EAssetAliasDisplayLanguage::Chinese
                    ? LOCTEXT("ShowEnglish", "当前：中文 · 切换到 English")
                    : LOCTEXT("ShowChinese", "当前：English · 切换到中文");
            })
            .ToolTipText(LOCTEXT("SwitchLanguageTooltip", "切换缩略图下方的资产名称。按住 Ctrl 滚动鼠标滚轮可调整缩略图大小。"))
            .OnClicked_Lambda([]
            {
                const bool bChinese = UAssetAliasLibrary::GetDisplayLanguage() == EAssetAliasDisplayLanguage::Chinese;
                UAssetAliasLibrary::SetDisplayLanguage(bChinese ? EAssetAliasDisplayLanguage::English : EAssetAliasDisplayLanguage::Chinese);
                return FReply::Handled();
            })
        ]
        + SVerticalBox::Slot()
        .FillHeight(1.0f)
        [
            View
        ];
}

void FAssetAliasBrowserView::OnItemListChanged(TArray<TSharedPtr<FAssetViewItem>>* InItemsSource)
{
    if (const auto View = ListView.Pin())
    {
        View->SetItemsSource(InItemsSource);
        View->RequestListRefresh();
    }
}

void FAssetAliasBrowserView::RefreshNames()
{
    if (const auto View = ListView.Pin())
    {
        View->Invalidate(EInvalidateWidgetReason::Layout);
    }
}

IContentBrowserViewExtender::FOnSelectionChanged& FAssetAliasBrowserView::OnSelectionChanged()
{
    return SelectionChanged;
}

IContentBrowserViewExtender::FOnItemScrolledIntoView& FAssetAliasBrowserView::OnItemScrolledIntoView()
{
    return ItemScrolledIntoView;
}

IContentBrowserViewExtender::FOnMouseButtonClick& FAssetAliasBrowserView::OnItemDoubleClicked()
{
    return ItemDoubleClicked;
}

FOnContextMenuOpening& FAssetAliasBrowserView::OnContextMenuOpened()
{
    return ContextMenuOpening;
}

TArray<TSharedPtr<FAssetViewItem>> FAssetAliasBrowserView::GetSelectedItems()
{
    if (const auto View = ListView.Pin())
    {
        return View->GetSelectedItems();
    }
    return {};
}

void FAssetAliasBrowserView::SetSelection(const TSharedPtr<FAssetViewItem>& Item, bool bSelected, ESelectInfo::Type SelectInfo)
{
    if (const auto View = ListView.Pin())
    {
        View->SetItemSelection(Item, bSelected, SelectInfo);
    }
}

void FAssetAliasBrowserView::ClearSelection()
{
    if (const auto View = ListView.Pin())
    {
        View->ClearSelection();
    }
}

void FAssetAliasBrowserView::FocusList()
{
    if (const auto View = ListView.Pin(); View && FSlateApplication::IsInitialized())
    {
        FSlateApplication::Get().SetKeyboardFocus(View, EFocusCause::SetDirectly);
    }
}

void FAssetAliasBrowserView::RequestScrollIntoView(const TSharedPtr<FAssetViewItem>& Item)
{
    if (const auto View = ListView.Pin())
    {
        View->RequestListRefresh();
        View->RequestScrollIntoView(Item);
    }
}

bool FAssetAliasBrowserView::IsRightClickScrolling()
{
    const auto View = ListView.Pin();
    return View.IsValid() && View->IsRightClickScrolling();
}

FText FAssetAliasBrowserView::GetViewDisplayName()
{
    return LOCTEXT("ViewName", "Asset Alias");
}

FText FAssetAliasBrowserView::GetViewTooltipText()
{
    return LOCTEXT("ViewTooltip", "Display asset thumbnails with Chinese or English names.");
}

#undef LOCTEXT_NAMESPACE
