#pragma once

#include "Experimental/ContentBrowserViewExtender.h"

template <typename ItemType>
class SListView;

/** Renders the native Content Browser's current items with Asset Alias display names. */
class FAssetAliasBrowserView final : public IContentBrowserViewExtender
{
public:
    static TSharedPtr<IContentBrowserViewExtender> Create();
    static void RefreshAll();
    static bool BeginInlineRename(const FSoftObjectPath& Path);

    ~FAssetAliasBrowserView() override;

    TSharedRef<SWidget> CreateView(TArray<TSharedPtr<FAssetViewItem>>* InItemsSource) override;
    void OnItemListChanged(TArray<TSharedPtr<FAssetViewItem>>* InItemsSource) override;

    FOnSelectionChanged& OnSelectionChanged() override;
    FOnItemScrolledIntoView& OnItemScrolledIntoView() override;
    FOnMouseButtonClick& OnItemDoubleClicked() override;
    FOnContextMenuOpening& OnContextMenuOpened() override;

    TArray<TSharedPtr<FAssetViewItem>> GetSelectedItems() override;
    void SetSelection(const TSharedPtr<FAssetViewItem>& Item, bool bSelected, ESelectInfo::Type SelectInfo) override;
    void ClearSelection() override;
    void FocusList() override;
    void RequestScrollIntoView(const TSharedPtr<FAssetViewItem>& Item) override;
    bool IsRightClickScrolling() override;
    FText GetViewDisplayName() override;
    FText GetViewTooltipText() override;

private:
    void RefreshNames();

    TWeakPtr<SListView<TSharedPtr<FAssetViewItem>>> ListView;
    FOnSelectionChanged SelectionChanged;
    FOnItemScrolledIntoView ItemScrolledIntoView;
    FOnMouseButtonClick ItemDoubleClicked;
    FOnContextMenuOpening ContextMenuOpening;
    FDelegateHandle RefreshHandle;
};
