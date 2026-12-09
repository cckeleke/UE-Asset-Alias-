# UE Asset Alias

面向中文用户的虚幻引擎 5.8 Win64 编辑器插件。制作这个插件，是因为我的项目用 Perforce（P4）同步，实际资产名和路径需要用英文，但团队在编辑器里更习惯按中文名称查找和管理资源。

插件让资产和文件夹保留英文实际名称，同时在 Asset Alias 浏览视图里显示中文别名，减少中文资源路径带来的打包兼容问题。支持中英切换、词典、拼音命名和可选的离线翻译。

## 安装

从 [Releases](https://github.com/cckeleke/UE-Asset-Alias-/releases) 下载基础插件，将压缩包中的 `AssetAlias` 文件夹放入项目的 `Plugins` 目录。打开编辑器，在内容浏览器的视图设置中选择 Asset Alias。源码也可使用对应的 UE 版本编译。

## 可选离线翻译

1. 下载配套运行时 ZIP，在 UE 中选择 **Tools → Asset Alias · 安装离线运行时…**，直接选中 ZIP。
2. 在 **Tools → Asset Alias · 安装本地 Argos 模型…** 中直接选择模型 ZIP，然后选择 **英译中**、**中译英** 或 **全部安装**。也可以直接选择单个 `.argosmodel` 文件。
3. 安装完成后即可使用离线翻译。模型在 CPU 上运行，适用于短资产名称。

基础功能可独立使用。中文别名数据保存在项目的 `Saved/AssetAlias` 目录。
