using UnrealBuildTool;

public class AssetAliasEditor : ModuleRules
{
    public AssetAliasEditor(ReadOnlyTargetRules Target) : base(Target)
    {
        RuntimeDependencies.Add("$(PluginDir)/Resources/Pinyin/pinyin.txt");
        RuntimeDependencies.Add("$(PluginDir)/Resources/Pinyin/LICENSE");
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
        PublicDependencyModuleNames.AddRange(new[]
        {
            "Core", "CoreUObject", "Engine", "EditorSubsystem"
        });
        PrivateDependencyModuleNames.AddRange(new[]
        {
            "UnrealEd", "DesktopPlatform", "SceneOutliner", "AssetRegistry", "AssetTools", "ContentBrowser", "ContentBrowserData",
            "InterchangeEngine", "InterchangeCore", "InputCore", "ApplicationCore", "Json", "Projects", "Slate", "SlateCore", "ToolMenus", "ToolWidgets"
        });
    }
}
