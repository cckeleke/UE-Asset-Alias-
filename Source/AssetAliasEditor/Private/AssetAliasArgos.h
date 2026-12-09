#pragma once

#include "CoreMinimal.h"

namespace AssetAliasArgos
{
    bool IsAvailable();
    bool InstallRuntime(const FString& Archive, FString& Error);
    bool InstallModel(const FString& Archive, FString& Error, const FString& Direction = FString());
    bool HasModel(const TCHAR* Source, const TCHAR* Target);
    bool Translate(const TCHAR* Source, const TCHAR* Target, const TArray<FString>& Texts,
        TArray<FString>& Translations, FString& Error);
}
