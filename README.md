# UE Asset Alias

虚幻引擎 5.8 Win64 编辑器插件，支持资产和文件夹中文别名、双语显示、词典和拼音命名。

## 安装

从 [Releases](https://github.com/cckeleke/UE-Asset-Alias-/releases) 下载基础插件，将压缩包中的 `AssetAlias` 文件夹放入项目的 `Plugins` 目录。打开编辑器，在内容浏览器的视图设置中选择 Asset Alias。源码也可使用对应的 UE 版本编译。

## 可选离线翻译

1. 下载配套运行时 ZIP，在 UE 中选择 **Tools → Asset Alias · 安装离线运行时…**，直接选中 ZIP。
2. 在 **Tools → Asset Alias · 安装本地 Argos 模型…** 中直接选择模型 ZIP，然后选择 **英译中**、**中译英** 或 **全部安装**。也可以直接选择单个 `.argosmodel` 文件。
3. 安装完成后即可使用离线翻译。模型在 CPU 上运行，适用于短资产名称。

基础功能可独立使用。中文别名数据保存在项目的 `Saved/AssetAlias` 目录。
