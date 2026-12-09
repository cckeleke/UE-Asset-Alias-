#pragma once
#include "CoreMinimal.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "AssetAliasLibrary.generated.h"

UENUM(BlueprintType)
enum class EAssetAliasDisplayLanguage : uint8 { Chinese, English };

UCLASS()
class ASSETALIASEDITOR_API UAssetAliasLibrary : public UBlueprintFunctionLibrary
{
    GENERATED_BODY()
public:
    UFUNCTION(BlueprintCallable, Category="Asset Alias")
    static FString TranslateToEnglish(const FString& ChineseText);
    UFUNCTION(BlueprintCallable, Category="Asset Alias")
    static FString GetAlias(const FSoftObjectPath& Asset);
    UFUNCTION(BlueprintCallable, Category="Asset Alias")
    static void SetAlias(const FSoftObjectPath& Asset, const FString& ChineseName);
    UFUNCTION(BlueprintCallable, Category="Asset Alias")
    static FString GetDisplayName(const FSoftObjectPath& Asset);
    UFUNCTION(BlueprintCallable, Category="Asset Alias")
    static void SetDisplayLanguage(EAssetAliasDisplayLanguage Language);
    UFUNCTION(BlueprintPure, Category="Asset Alias")
    static EAssetAliasDisplayLanguage GetDisplayLanguage();
    UFUNCTION(BlueprintCallable, Category="Asset Alias")
    static bool RenameEnglish(const FSoftObjectPath& Asset, const FString& EnglishName);
    UFUNCTION(BlueprintCallable, Category="Asset Alias")
    static bool RenameWithAlias(const FSoftObjectPath& Asset, const FString& ChineseName);
    UFUNCTION(BlueprintCallable, Category="Asset Alias")
    static void AddDictionaryEntry(const FString& Chinese, const FString& English);
    UFUNCTION(BlueprintCallable, Category="Asset Alias")
    static bool ReloadDictionary();
    static bool DuplicateWithAlias(const FSoftObjectPath& Asset);
};
