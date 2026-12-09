#include "AssetAliasBrowserView.h"
#include "AssetAliasArgos.h"
#include "DesktopPlatformModule.h"
#include "AssetAliasMaterialPicker.h"
#include "AssetAliasOutliner.h"
#include "AssetAliasLibrary.h"
#include "AssetAliasSubsystem.h"

#include "AssetRegistry/AssetData.h"
#include "ContentBrowserDataFilter.h"
#include "ContentBrowserDataSubsystem.h"
#include "ContentBrowserItem.h"
#include "ContentBrowserMenuContexts.h"
#include "ContentBrowserModule.h"
#include "Dialog/SCustomDialog.h"
#include "Editor.h"
#include "HAL/PlatformApplicationMisc.h"
#include "Framework/Application/SlateApplication.h"
#include "Misc/MessageDialog.h"
#include "Misc/Paths.h"
#include "Modules/ModuleManager.h"
#include "ToolMenus.h"
#include "SAssetView.h"
#include "Widgets/Input/SEditableTextBox.h"
#include "Widgets/Layout/SBox.h"

#define LOCTEXT_NAMESPACE "AssetAliasEditor"

DEFINE_LOG_CATEGORY_STATIC(LogAssetAliasEditor, Log, All);

void EditChineseName(FSoftObjectPath AssetPath)
{
    if (!FSlateApplication::IsInitialized())
    {
        return;
    }

    if (UAssetAliasLibrary::GetDisplayLanguage() == EAssetAliasDisplayLanguage::Chinese &&
        FAssetAliasBrowserView::BeginInlineRename(AssetPath))
    {
        return;
    }

    const TSharedRef<SEditableTextBox> NameBox = SNew(SEditableTextBox)
        .Text(FText::AsCultureInvariant(UAssetAliasLibrary::GetAlias(AssetPath)))
        .HintText(LOCTEXT("ChineseNameHint", "输入资产的中文名称"))
        .SelectAllTextWhenFocused(true);

    const TSharedRef<SCustomDialog> Dialog = SNew(SCustomDialog)
        .Title(LOCTEXT("RenameDialogTitle", "Asset Alias · 中文改名"))
        .Content()
        [
            SNew(SBox)
            .WidthOverride(360.0f)
            [
                NameBox
            ]
        ]
        .Buttons({
            SCustomDialog::FButton(LOCTEXT("RenameConfirm", "改名"), FSimpleDelegate(), SCustomDialog::EButtonRole::Confirm)
                .SetIsEnabled(TAttribute<bool>::CreateLambda([NameBox]
                {
                    return !NameBox->GetText().ToString().TrimStartAndEnd().IsEmpty();
                })),
            SCustomDialog::FButton(LOCTEXT("RenameCancel", "取消"), FSimpleDelegate(), SCustomDialog::EButtonRole::Cancel)
        });

    if (Dialog->ShowModal() == 0)
    {
        const FString ChineseName = NameBox->GetText().ToString().TrimStartAndEnd();
        UAssetAliasLibrary::SetAlias(AssetPath, ChineseName);
    }
}

static UAssetAliasSubsystem* GetAliasSubsystem()
{
    return GEditor ? GEditor->GetEditorSubsystem<UAssetAliasSubsystem>() : nullptr;
}

void EditChineseFolder(const FString FolderPath)
{
    if (!FSlateApplication::IsInitialized() || FolderPath.IsEmpty() || !GetAliasSubsystem())
    {
        return;
    }

    const TSharedRef<SEditableTextBox> NameBox = SNew(SEditableTextBox)
        .Text(FText::AsCultureInvariant(GetAliasSubsystem()->FolderAlias(FolderPath)))
        .HintText(LOCTEXT("ChineseFolderNameHint", "输入文件夹的中文名称"))
        .SelectAllTextWhenFocused(true);

    const TSharedRef<SCustomDialog> Dialog = SNew(SCustomDialog)
        .Title(LOCTEXT("RenameFolderDialogTitle", "Asset Alias · 文件夹中文改名"))
        .Content()[SNew(SBox).WidthOverride(360.0f)[NameBox]]
        .Buttons({
            SCustomDialog::FButton(LOCTEXT("RenameFolderConfirm", "保存别名"), FSimpleDelegate(), SCustomDialog::EButtonRole::Confirm)
                .SetIsEnabled(TAttribute<bool>::CreateLambda([NameBox]
                { return !NameBox->GetText().ToString().TrimStartAndEnd().IsEmpty(); })),
            SCustomDialog::FButton(LOCTEXT("RenameFolderCancel", "取消"), FSimpleDelegate(), SCustomDialog::EButtonRole::Cancel)
        });

    if (Dialog->ShowModal() != 0)
    {
        return;
    }

    const FString ChineseName = NameBox->GetText().ToString().TrimStartAndEnd();
    if (!GetAliasSubsystem()->SetFolderAlias(FolderPath, ChineseName))
    {
        FMessageDialog::Open(EAppMsgType::Ok, LOCTEXT("FolderRenameFailed", "文件夹改名失败，请检查输出日志。"));
    }
}

namespace
{
struct FAssetViewTypeAccess
{
    using FMethod = EAssetViewType::Type (SAssetView::*)() const;
    friend FMethod GetAssetViewTypeMethod(FAssetViewTypeAccess);
};
template <FAssetViewTypeAccess::FMethod Method>
struct TAssetViewTypeBinding
{
    friend FAssetViewTypeAccess::FMethod GetAssetViewTypeMethod(FAssetViewTypeAccess) { return Method; }
};
template struct TAssetViewTypeBinding<&SAssetView::GetCurrentViewType>;

void AddRenameAction(FToolMenuSection& Section)
{
    const UContentBrowserAssetContextMenuContext* Context = Section.FindContext<UContentBrowserAssetContextMenuContext>();
    const auto AddPinyin = [&Section, Context]
    {
        if (!Context || Context->SelectedAssets.IsEmpty()) { return; }
        TArray<FSoftObjectPath> Paths;
        for (const FAssetData& Asset : Context->SelectedAssets) { Paths.AddUnique(Asset.GetSoftObjectPath()); }
        Section.AddMenuEntry("AssetAliasPinyin", Paths.Num() > 1 ? LOCTEXT("BatchPinyin", "批量同步离线拼音…") : LOCTEXT("Pinyin", "同步离线拼音…"),
            LOCTEXT("PinyinTip", "预览拼音资产路径，确认后重命名并保留中文别名。"), FSlateIcon(),
            FUIAction(FExecuteAction::CreateLambda([Paths]
            {
                if (auto* Subsystem = GetAliasSubsystem()) { Subsystem->SyncPinyin(Paths); }
            })));
    };
    if (Context && Context->bCanBeModified && Context->SelectedAssets.Num() > 1)
    {
        TArray<FSoftObjectPath> Paths;
        for (const FAssetData& Asset : Context->SelectedAssets)
        {
            if (!Asset.IsRedirector()) { Paths.AddUnique(Asset.GetSoftObjectPath()); }
        }
        Section.AddMenuEntry("AssetAliasBatchChinese", LOCTEXT("BatchChinese", "批量生成中文别名…"),
            LOCTEXT("BatchChineseTip", "翻译所选英文资产名，预览后统一保存中文别名。"), FSlateIcon(),
            FUIAction(FExecuteAction::CreateLambda([Paths]
            {
                if (auto* Subsystem = GetAliasSubsystem()) { Subsystem->GenerateChineseAliases(Paths); }
            })));
        AddPinyin();
        return;
    }
    if (!Context || !Context->bCanBeModified || Context->SelectedAssets.Num() != 1 || Context->SelectedAssets[0].IsRedirector())
    {
        return;
    }


    const FSoftObjectPath Path = Context->SelectedAssets[0].GetSoftObjectPath();
    Section.AddMenuEntry("AssetAliasGenerateChinese", LOCTEXT("GenerateChinese", "生成中文别名…"),
        LOCTEXT("GenerateChineseTip", "通过离线 Argos 模型翻译英文资产名，预览并确认后保存中文显示别名。"),
        FSlateIcon(), FUIAction(FExecuteAction::CreateLambda([Path]
        {
            if (auto* Subsystem = GetAliasSubsystem()) { Subsystem->GenerateChineseAlias(Path); }
        })));
    AddPinyin();
    if (!UAssetAliasLibrary::GetAlias(Path).IsEmpty())
    {
        Section.AddMenuEntry("AssetAliasSyncRename", LOCTEXT("SyncRename", "同步英文名（修改真实路径）…"),
            LOCTEXT("SyncRenameTip", "根据当前中文别名翻译并更新英文资产名。"), FSlateIcon(),
            FUIAction(FExecuteAction::CreateLambda([Path]
            {
                auto* Subsystem = GetAliasSubsystem();
                if (!Subsystem) { return; }
                const FString Alias = Subsystem->Alias(Path);
                FSoftObjectPath Target;
                FText Error;
                if (!Subsystem->PreviewRename(Path, Alias, Target, Error))
                {
                    FMessageDialog::Open(EAppMsgType::Ok, Error);
                    return;
                }
                if (Target == Path)
                {
                    FMessageDialog::Open(EAppMsgType::Ok, LOCTEXT("RenameAlreadySynced", "当前资产已同步。"));
                    return;
                }
                if (!Subsystem->RenameAsset(Path, Alias, true))
                {
                    FMessageDialog::Open(EAppMsgType::Ok, LOCTEXT("SyncRenameFailed", "无法同步英文名，请检查输出日志。"));
                }
            })));
    }
    Section.AddMenuEntry("AssetAliasDuplicate", LOCTEXT("DuplicateAlias", "复制资产（保留中文名）"),
        LOCTEXT("DuplicateAliasTip", "使用唯一英文名创建副本，并复制中文别名。"), FSlateIcon(),
        FUIAction(FExecuteAction::CreateLambda([Path]
        {
            if (!UAssetAliasLibrary::DuplicateWithAlias(Path))
            {
                FMessageDialog::Open(EAppMsgType::Ok, LOCTEXT("DuplicateFailed", "资产复制失败。"));
            }
        })));
}

void AddFolderRenameAction(FToolMenuSection& Section)
{
    const UContentBrowserFolderContext* Context = Section.FindContext<UContentBrowserFolderContext>();
    if (!Context || Context->GetSelectedPackagePaths().IsEmpty())
    {
        return;
    }

    TArray<FSoftObjectPath> FolderPaths;
    for (const FString& Path : Context->GetSelectedPackagePaths())
    {
        if (Path.StartsWith(TEXT("/Game/"))) { FolderPaths.AddUnique(FSoftObjectPath(Path + TEXT(".") + FPaths::GetCleanFilename(Path))); }
    }
    if (FolderPaths.IsEmpty()) { return; }
    if (Context->bCanBeModified)
    {
        Section.AddMenuEntry("AssetAliasFolderGenerateChinese", FolderPaths.Num() > 1
            ? LOCTEXT("FolderBatchChinese", "批量生成中文别名…") : LOCTEXT("FolderChinese", "生成中文别名…"),
            LOCTEXT("FolderChineseTip", "翻译文件夹名称，确认后仅保存显示别名。"), FSlateIcon(),
            FUIAction(FExecuteAction::CreateLambda([FolderPaths]
            {
                if (auto* Subsystem = GetAliasSubsystem()) { Subsystem->GenerateChineseAliases(FolderPaths, true); }
            })));
    }
    Section.AddMenuEntry("AssetAliasFolderPinyin", FolderPaths.Num() > 1
        ? LOCTEXT("FolderBatchPinyin", "批量同步离线拼音…") : LOCTEXT("FolderPinyin", "同步离线拼音…"),
        LOCTEXT("FolderPinyinTip", "预览拼音文件夹路径，确认后重命名并保留中文别名。"), FSlateIcon(),
        FUIAction(FExecuteAction::CreateLambda([FolderPaths]
        {
            if (auto* Subsystem = GetAliasSubsystem()) { Subsystem->SyncPinyin(FolderPaths, true); }
        })));
    if (!Context->bCanBeModified) { return; }
    if (FolderPaths.Num() != 1) { return; }
    const FString FolderPath = FolderPaths[0].GetLongPackageName();
    if (!FolderPath.StartsWith(TEXT("/Game/"))) { return; }
    if (auto* Alias = GetAliasSubsystem(); Alias && !Alias->FolderAlias(FolderPath).IsEmpty())
    {
        Section.AddMenuEntry("AssetAliasFolderSync", LOCTEXT("FolderSync", "同步文件夹英文名"),
            LOCTEXT("FolderSyncTip", "用离线词典翻译中文别名并更新文件夹路径。"), FSlateIcon(),
            FUIAction(FExecuteAction::CreateLambda([FolderPath]
            {
                auto* Subsystem = GetAliasSubsystem();
                auto* Data = GEditor ? GEditor->GetEditorSubsystem<UContentBrowserDataSubsystem>() : nullptr;
                if (!Subsystem || !Data) { return; }
                const FString Name = Subsystem->Translate(Subsystem->FolderAlias(FolderPath));
                for (const FContentBrowserItem& Folder : Data->GetItemsAtUserProvidedPath(FolderPath, EContentBrowserItemTypeFilter::IncludeFolders))
                {
                    if (Name == TEXT("Asset") || Folder.GetInternalPath() != FName(*FolderPath) || !Folder.CanRename(&Name)) { continue; }
                    const FString Target = FPaths::GetPath(FolderPath) / Name;
                    if (Target == FolderPath) { return; }
                    if (FMessageDialog::Open(EAppMsgType::YesNo, FText::Format(
                        LOCTEXT("ConfirmFolderPath", "当前路径\n{0}\n\n目标路径\n{1}\n\n下级资产的包路径也会改变。确认同步？"),
                        FText::AsCultureInvariant(FolderPath), FText::AsCultureInvariant(Target))) != EAppReturnType::Yes) { return; }
                    if (Subsystem->RenameFolder(Folder, Name)) { return; }
                }
                FMessageDialog::Open(EAppMsgType::Ok, LOCTEXT("FolderSyncFailed", "同步失败。请检查离线词典、文件夹权限和目标名称。"));
            })));
    }
}
}

class FAssetAliasEditorModule final : public IModuleInterface
{
public:
    void StartupModule() override
    {
        FContentBrowserModule& ContentBrowser = FModuleManager::LoadModuleChecked<FContentBrowserModule>(TEXT("ContentBrowser"));
        if (ContentBrowser.GetContentBrowserViewExtender().IsBound())
        {
            UE_LOG(LogAssetAliasEditor, Warning, TEXT("The Content Browser custom view is already registered by another module."));
        }
        else
        {
            const auto Factory = FContentBrowserModule::FCreateViewExtender::CreateStatic(&FAssetAliasBrowserView::Create);
            ContentBrowser.SetContentBrowserViewExtender(Factory);
            ViewFactoryHandle = Factory.GetHandle();
        }

        UE::AssetAlias::Private::RegisterMaterialPickerAliases();
        AssetAliasOutliner::Register();
        MenuHandle = UToolMenus::RegisterStartupCallback(
            FSimpleMulticastDelegate::FDelegate::CreateRaw(this, &FAssetAliasEditorModule::RegisterMenus));
    }

    void ShutdownModule() override
    {
        AssetAliasOutliner::Unregister();
        UE::AssetAlias::Private::UnregisterMaterialPickerAliases();
        UToolMenus::UnRegisterStartupCallback(MenuHandle);
        UToolMenus::UnregisterOwner(this);
        if (FContentBrowserModule* ContentBrowser = FModuleManager::GetModulePtr<FContentBrowserModule>(TEXT("ContentBrowser")))
        {
            if (ViewFactoryHandle.IsValid() && ContentBrowser->GetContentBrowserViewExtender().GetHandle() == ViewFactoryHandle)
            {
                ContentBrowser->SetContentBrowserViewExtender(FContentBrowserModule::FCreateViewExtender());
            }
        }
    }

    bool SupportsDynamicReloading() override
    {
        // Open Content Browser widgets retain instances of the custom view.
        return false;
    }

private:
    void RegisterMenus()
    {
        FToolMenuOwnerScoped Owner(this);
        UToolMenus* Menus = UToolMenus::Get();
        FToolMenuSection& AssetMenu = Menus->ExtendMenu("ContentBrowser.AssetContextMenu")
            ->FindOrAddSection("AssetAlias", LOCTEXT("AssetMenuLabel", "Asset Alias"));
        AssetMenu.AddDynamicEntry("AssetAliasRenameEntry", FNewToolMenuSectionDelegate::CreateStatic(&AddRenameAction));

        FToolMenuSection& FolderMenu = Menus->ExtendMenu("ContentBrowser.FolderContextMenu")
            ->FindOrAddSection("AssetAlias", LOCTEXT("FolderMenuLabel", "Asset Alias"));
        FolderMenu.AddDynamicEntry("AssetAliasFolderRenameEntry", FNewToolMenuSectionDelegate::CreateStatic(&AddFolderRenameAction));

        Menus->ExtendMenu("ContentBrowser.AssetViewOptions")->AddDynamicSection("AssetAliasThumbnailSettings",
            FNewToolMenuDelegate::CreateLambda([](UToolMenu* Menu)
            {
                const auto* Context = Menu->FindContext<UContentBrowserAssetViewContextMenuContext>();
                const auto View = Context ? Context->AssetView.Pin() : nullptr;
                if (!View || ((*View).*GetAssetViewTypeMethod(FAssetViewTypeAccess{}))() != EAssetViewType::Custom) { return; }
                auto& Section = Menu->FindOrAddSection("AssetThumbnails");
                Section.AddSubMenu("ThumbnailSize", LOCTEXT("ThumbnailSize", "缩略图尺寸"), FText::GetEmpty(),
                    FNewToolMenuDelegate::CreateLambda([Weak = TWeakPtr<SAssetView>(View)](UToolMenu* SubMenu)
                    {
                        auto& Sizes = SubMenu->FindOrAddSection("ThumbnailSizes");
                        for (int32 Index = static_cast<int32>(EThumbnailSize::Tiny); Index < static_cast<int32>(EThumbnailSize::MAX); ++Index)
                        {
                            const auto Size = static_cast<EThumbnailSize>(Index);
                            Sizes.AddMenuEntry(FName(*FString::Printf(TEXT("AssetAliasSize%d"), Index)),
                                SAssetView::ThumbnailSizeToDisplayName(Size), FText::GetEmpty(), FSlateIcon(),
                                FUIAction(FExecuteAction::CreateLambda([Weak, Size]
                                {
                                    if (const auto Owner = Weak.Pin()) { Owner->SetCurrentThumbnailSize(Size); }
                                })));
                        }
                    }));
            }), FToolMenuInsert(NAME_Default, EToolMenuInsertType::After));

        FToolMenuSection& ToolsMenu = Menus->ExtendMenu("LevelEditor.MainMenu.Tools")
            ->FindOrAddSection("AssetAlias", LOCTEXT("ToolsMenuLabel", "Asset Alias"));
        ToolsMenu.AddMenuEntry("AssetAliasInstallArgosRuntime", LOCTEXT("InstallArgosRuntime", "Asset Alias · 安装离线运行时…"),
            LOCTEXT("InstallArgosRuntimeTip", "选择配套的本地 Argos 运行时 ZIP。"), FSlateIcon(),
            FUIAction(FExecuteAction::CreateLambda([]
            {
                auto* Desktop = FDesktopPlatformModule::Get();
                TArray<FString> Files;
                if (!Desktop || !Desktop->OpenFileDialog(FSlateApplication::Get().FindBestParentWindowHandleForDialogs(nullptr),
                    TEXT("安装离线运行时"), FString(), FString(), TEXT("ZIP 压缩包 (*.zip)|*.zip"), 0, Files) || Files.IsEmpty()) { return; }
                FString Error;
                const bool bInstalled = AssetAliasArgos::InstallRuntime(Files[0], Error);
                FMessageDialog::Open(EAppMsgType::Ok, bInstalled ? LOCTEXT("ArgosRuntimeInstalled", "离线运行时已安装。现在可以安装所需的 Argos 模型。") : FText::FromString(Error));
            })));
        ToolsMenu.AddMenuEntry("AssetAliasInstallArgos", LOCTEXT("InstallArgos", "Asset Alias · 安装本地 Argos 模型…"),
            LOCTEXT("InstallArgosTip", "从模型 ZIP 或单个 .argosmodel 文件安装离线翻译模型。"), FSlateIcon(),
            FUIAction(FExecuteAction::CreateLambda([]
            {
                auto* Desktop = FDesktopPlatformModule::Get();
                TArray<FString> Files;
                if (!Desktop || !Desktop->OpenFileDialog(FSlateApplication::Get().FindBestParentWindowHandleForDialogs(nullptr),
                    TEXT("安装本地 Argos 模型"), FString(), FString(), TEXT("Argos 模型 (*.zip;*.argosmodel)|*.zip;*.argosmodel"), 0, Files) || Files.IsEmpty()) { return; }
                FString Error;
                FString Direction;
                if (FPaths::GetExtension(Files[0]).Equals(TEXT("zip"), ESearchCase::IgnoreCase))
                {
                    const TSharedRef<SCustomDialog> Dialog = SNew(SCustomDialog)
                        .Title(LOCTEXT("ModelDirectionTitle", "选择要安装的翻译方向"))
                        .Buttons({
                            SCustomDialog::FButton(LOCTEXT("ModelEnglishToChinese", "英译中")),
                            SCustomDialog::FButton(LOCTEXT("ModelChineseToEnglish", "中译英")),
                            SCustomDialog::FButton(LOCTEXT("ModelBothDirections", "全部安装")),
                            SCustomDialog::FButton(LOCTEXT("CancelModelInstall", "取消"))
                        });
                    const int32 Choice = Dialog->ShowModal();
                    switch (Choice)
                    {
                        case 0: Direction = TEXT("en-zh"); break;
                        case 1: Direction = TEXT("zh-en"); break;
                        case 2: Direction = TEXT("both"); break;
                        default: return;
                    }
                }
                const bool bInstalled = AssetAliasArgos::InstallModel(Files[0], Error, Direction);
                FMessageDialog::Open(EAppMsgType::Ok, bInstalled ? LOCTEXT("ArgosInstalled", "离线模型已安装，可直接使用翻译菜单。") : FText::FromString(Error));
            })));
        ToolsMenu.AddMenuEntry("AssetAliasScanNaming", LOCTEXT("ScanNaming", "Asset Alias · 扫描命名与重定向器"),
            LOCTEXT("ScanNamingTip", "只读检查 /Game 中的资产路径和重定向器。"), FSlateIcon(),
            FUIAction(FExecuteAction::CreateLambda([]
            {
                if (auto* Subsystem = GetAliasSubsystem())
                {
                    TArray<FString> Issues;
                    int32 Count = 0;
                    if (!Subsystem->ScanNaming(Issues, Count))
                    {
                        FMessageDialog::Open(EAppMsgType::Ok, LOCTEXT("ScanWait", "资产注册表仍在加载，请稍后重试。"));
                        return;
                    }
                    for (const FString& Issue : Issues)
                    {
                        UE_LOG(LogAssetAliasEditor, Display, TEXT("%s"), *Issue);
                    }
                    FMessageDialog::Open(EAppMsgType::Ok, FText::Format(
                        LOCTEXT("ScanSummary", "已检查 {0} 项，发现 {1} 个问题。详情见输出日志。"), Count, Issues.Num()));
                }
            })));
        ToolsMenu.AddMenuEntry(
            "AssetAliasReloadDictionary",
            LOCTEXT("ReloadDictionary", "Asset Alias · 重载词典"),
            LOCTEXT("ReloadDescription", "重新读取项目 Config/AssetAliasDictionary.json。"),
            FSlateIcon(),
            FUIAction(FExecuteAction::CreateLambda([]
                {
                    if (!UAssetAliasLibrary::ReloadDictionary())
                    {
                        FMessageDialog::Open(EAppMsgType::Ok, LOCTEXT("ReloadFailed", "词典读取失败。请检查 JSON 和输出日志。"));
                    }
                })));
    }

    FDelegateHandle MenuHandle;
    FDelegateHandle ViewFactoryHandle;
};

IMPLEMENT_MODULE(FAssetAliasEditorModule, AssetAliasEditor)

#undef LOCTEXT_NAMESPACE
