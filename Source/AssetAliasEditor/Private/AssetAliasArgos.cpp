#include "AssetAliasArgos.h"

#include "Dom/JsonObject.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformProcess.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "Serialization/JsonSerializer.h"

namespace
{
FString GetPluginPath()
{
    const auto Plugin = IPluginManager::Get().FindPlugin(TEXT("AssetAlias"));
    return Plugin ? FPaths::ConvertRelativePathToFull(Plugin->GetBaseDir()) : FString();
}
}

bool AssetAliasArgos::IsAvailable()
{
#if PLATFORM_WINDOWS
    const FString PluginPath = GetPluginPath();
    return !PluginPath.IsEmpty() && FPaths::FileExists(PluginPath / TEXT("Argos/Runtime/python.exe"));
#else
    return false;
#endif
}

bool AssetAliasArgos::InstallRuntime(const FString& Archive, FString& Error)
{
#if PLATFORM_WINDOWS
    const FString PluginPath = GetPluginPath();
    if (PluginPath.IsEmpty()) { Error = TEXT("找不到 Asset Alias 插件目录。"); return false; }
    const FString Argos = PluginPath / TEXT("Argos");
    const FString Destination = Argos / TEXT("Runtime");
    if (FPaths::DirectoryExists(Destination))
    {
        Error = TEXT("运行时目录已存在。如需重新安装，请先移走 Argos/Runtime 文件夹。");
        return false;
    }
    const auto Quote = [](FString Path)
    {
        return TEXT("'") + Path.Replace(TEXT("'"), TEXT("''")) + TEXT("'");
    };
    const FString Stage = Argos / (TEXT("Install-") + FGuid::NewGuid().ToString(EGuidFormats::Digits));
    ON_SCOPE_EXIT { IFileManager::Get().DeleteDirectory(*Stage, false, true); };
    // Verify the exact release archive before extracting or executing its contents.
    const FString Command = FString::Printf(TEXT(
        "$ErrorActionPreference='Stop'; $source=%s; $stage=%s; $destination=%s; "
        "try { [IO.Directory]::CreateDirectory($stage) | Out-Null; $zip=Join-Path $stage 'runtime.zip'; [IO.File]::Copy($source,$zip); "
        "if ((Get-FileHash -LiteralPath $zip -Algorithm SHA256).Hash -ne '4ff973dba0cfe5e0e5814994e50e32bac5bb7ec047581ac8fa468d6f383aee5a') { exit 2 }; "
        "Add-Type -AssemblyName System.IO.Compression.FileSystem; [IO.Compression.ZipFile]::ExtractToDirectory($zip,$stage); "
        "$runtime=Join-Path $stage 'Argos/Runtime'; "
        "$probe=Start-Process -FilePath (Join-Path $runtime 'python.exe') -ArgumentList ('-I -B -c ' + [char]34 + 'import ctranslate2,sentencepiece' + [char]34) -WorkingDirectory $runtime -Wait -PassThru -WindowStyle Hidden; "
        "if ($probe.ExitCode -ne 0) { exit 3 }; "
        "[IO.Directory]::Move($runtime,$destination); exit 0 } catch { exit 1 }"),
        *Quote(FPaths::ConvertRelativePathToFull(Archive)), *Quote(Stage), *Quote(Destination));
    const FString Arguments = TEXT("-NoLogo -NoProfile -NonInteractive -Command \"") + Command + TEXT("\"");
    int32 ExitCode = -1;
    const FString PowerShell = FPlatformMisc::GetEnvironmentVariable(TEXT("SystemRoot")) /
        TEXT("System32/WindowsPowerShell/v1.0/powershell.exe");
    if (FPlatformProcess::ExecProcess(*PowerShell, *Arguments, &ExitCode, nullptr, nullptr) && ExitCode == 0)
    {
        return true;
    }
    Error = ExitCode == 2 ? TEXT("ZIP 校验失败，请选择本版本配套的 Argos 运行时 ZIP。") :
        TEXT("运行时安装失败，请检查插件目录写入权限及 Python 推理库能否启动。");
#else
    Error = TEXT("此运行时仅支持 Windows 64 位编辑器。");
#endif
    return false;
}

bool AssetAliasArgos::HasModel(const TCHAR* Source, const TCHAR* Target)
{
    if (!IsAvailable()) { return false; }
    const FString Model = FPaths::ProjectSavedDir() / TEXT("AssetAlias/Argos/Installed") / (FString(Source) + TEXT("-") + Target);
    return FPaths::FileExists(Model / TEXT("metadata.json")) && FPaths::FileExists(Model / TEXT("model/model.bin")) && FPaths::FileExists(Model / TEXT("sentencepiece.model"));
}

static bool RunArgos(const TCHAR* Source, const TCHAR* Target, const TArray<FString>& Texts, TArray<FString>& Translations, FString& Error, const FString& Archive = FString(), const FString& Direction = FString())
{
    if (!AssetAliasArgos::IsAvailable()) { Error = TEXT("缺少 Argos Windows 运行时，请先从工具菜单安装。"); return false; }
    const FString Plugin = GetPluginPath();
    const FString Python = Plugin / TEXT("Argos/Runtime/python.exe");
    const FString Script = Plugin / TEXT("Resources/Argos/translate.py");
    const FString Store = FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("AssetAlias/Argos"));
    IFileManager& Files = IFileManager::Get(); Files.MakeDirectory(*Store, true);
    const FString Stem = Store / FGuid::NewGuid().ToString(EGuidFormats::Digits);
    const FString RequestFile = Stem + TEXT(".request.json"), ResultFile = Stem + TEXT(".result.json");
    ON_SCOPE_EXIT { Files.Delete(*RequestFile); Files.Delete(*ResultFile); };
    const auto Request = MakeShared<FJsonObject>();
    if (!Archive.IsEmpty()) { Request->SetStringField(TEXT("archive"), Archive); }
    if (!Direction.IsEmpty()) { Request->SetStringField(TEXT("direction"), Direction); }
    Request->SetStringField(TEXT("source"), Source); Request->SetStringField(TEXT("target"), Target);
    TArray<TSharedPtr<FJsonValue>> Inputs; for (const FString& Text : Texts) Inputs.Add(MakeShared<FJsonValueString>(Text));
    Request->SetArrayField(TEXT("texts"), MoveTemp(Inputs));
    FString Json; FJsonSerializer::Serialize(Request, TJsonWriterFactory<>::Create(&Json));
    if (!FFileHelper::SaveStringToFile(Json, *RequestFile, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM)) { Error=TEXT("无法写入离线翻译请求。"); return false; }
    const FString Args=FString::Printf(TEXT("-I -B \"%s\" \"%s\" \"%s\" \"%s\""),*Script,*Store,*RequestFile,*ResultFile);
    FProcHandle Proc=FPlatformProcess::CreateProc(*Python,*Args,false,true,true,nullptr,0,nullptr,nullptr);
    if(!Proc.IsValid()){Error=TEXT("无法启动 Argos 运行时。");return false;}
    const double Deadline=FPlatformTime::Seconds()+45.0;
    while(FPlatformProcess::IsProcRunning(Proc)){if(FPlatformTime::Seconds()>Deadline){FPlatformProcess::TerminateProc(Proc,true);FPlatformProcess::WaitForProc(Proc);FPlatformProcess::CloseProc(Proc);Error=TEXT("Argos 离线翻译超时。");return false;}FPlatformProcess::Sleep(0.01f);}
    int32 Exit=-1; FPlatformProcess::GetProcReturnCode(Proc,&Exit); FPlatformProcess::CloseProc(Proc);
    TSharedPtr<FJsonObject> Response;
    if(Exit!=0||!FFileHelper::LoadFileToString(Json,*ResultFile)||!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json),Response)||!Response){Error=TEXT("Argos 运行时未返回结果。");return false;}
    if(Response->TryGetStringField(TEXT("error"),Error))return false;
    const TArray<TSharedPtr<FJsonValue>>* Outputs=nullptr;
    if(!Response->TryGetArrayField(TEXT("translations"),Outputs)||Outputs->Num()!=Texts.Num()){Error=TEXT("Argos 返回了无效的翻译结果。");return false;}
    Translations.Reset();for(const auto& Output:*Outputs)Translations.Add(Output->AsString());return true;
}
bool AssetAliasArgos::Translate(const TCHAR* Source,const TCHAR* Target,const TArray<FString>& Texts,TArray<FString>& Translations,FString& Error){return RunArgos(Source,Target,Texts,Translations,Error);}
bool AssetAliasArgos::InstallModel(const FString& Archive, FString& Error, const FString& Direction)
{
    TArray<FString> Output;
    return RunArgos(TEXT(""), TEXT(""), {}, Output, Error, Archive, Direction);
}
