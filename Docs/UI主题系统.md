# 《脏金》公共 UI 主题系统

## 使用方法

默认使用黑灰、暗金、暖白的工业淘金配色，无需创建资源或修改蓝图。编译后重新打开编辑器，在 `Edit → Project Settings → Game → Dirty Gold UI Theme` 中编辑 `Default Style`；颜色、按钮圆角、边框、HUD 透明度及字体缩放在这里统一维护。已构建的控件不会实时重建，修改主题后重新进入游戏/重新创建 UI 才能看到新样式。

如需管理多套主题，可在内容浏览器创建 Data Asset（类 `StudyUITheme`），例如 `Content/UI/Themes/DA_DirtyGoldTheme`，再在上述项目设置中选择 `Theme Override`。选中时以资产 Style 覆盖 Default Style；未选中时直接使用项目配置。打包时若采用覆盖资产，需要确保资产被烹饪（例如在 Packaging 的 Additional Asset Directories to Cook 中加入 `UI/Themes`）。默认内置主题不依赖该资源。

## C++ 结构

- `Source/study/UI/StudyUITheme.h/.cpp`：`FStudyUIStyle`、可选的数据资产、项目设置和统一配置入口。
- `Source/study/UI/StudyUIFactory.h/.cpp`：公共字体、文本、Primary/Secondary/Danger 按钮、面板、进度条、输入框和滑块。仅创建样式/控件，不接管事件、经济、网络或业务逻辑。
- 接入 `StudyMenuWidget`、`StudyHUDWidget`、`StudyBagWidget`、`StudyShelfWidget`、`StudyRankWidget`。现有单人/多人共用窗口继续共用；单机专属的货架、背包和排行未迁移多人业务。
- 基础文字颜色、按钮交互状态、载重绿/黄/红、加载进度统一使用主题。准星、拾取提示的白字黑影及全屏加载黑底保留，以保证可读性和遮罩。
- 当前只统一基础视觉，不增加背景图、音效、独立物品卡片或动画；这些可在下一轮基于公共样式添加。现有布局与按键、RPC、菜单返回逻辑保留。

用户验证：分别查看主菜单、模式选择、多人创建/加入页、设置、开采 HUD、商人数字输入框、背包、货架、排行；检查小分辨率下的可读性和原有交互。按协作规则不自动启动 PIE 或运行任何游戏测试。
