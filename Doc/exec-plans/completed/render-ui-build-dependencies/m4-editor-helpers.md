### M4 — ComponentEditorHelpers 实现外移

现状：`Editor/Inc/Inspector/ComponentEditorHelpers.h` 约 55–483 行存在大量普通 inline 函数；该头被 43 路径解析（89.604s inclusive）。本阶段只移动实现与调整 include。

- 新增 `Editor/Src/Inspector/ComponentEditorHelpers.cpp`，首先包含自身头，然后直接包含 ColorPicker、ObjectAssetDropdown、UIFramework、UIRenderer、TextRenderer、Widget、UITheme 等实际实现依赖；不将这些依赖搬入新聚合头。
- 将所有非模板自由函数原样移 CPP，头内保留签名和原默认参数（CPP 不重复默认参数）。以实际清单为准，至少检查下列函数族：
  - 样式/颜色：StyleEditorText、ApplyEditorSurface、EditorSurfaceColor、EditorBorderColor、EditorSecondaryTextColor、EditorThemeTextColor、ApplyEditorInputStyle、ApplyEditorButtonStyle、ApplyEditorTextColor、ApplyEditorPropertyStyles。
  - 布局：AddSectionTitle、ApplyEditorPropertyLabelLayout、AddPropertyRow、AddAssetPropertyRow、AddInfoRow。
  - 工厂/交互：FormatColorButtonText、UpdateEditorColorButton、ShowEditorColorPicker、AddFloatInputRow、AddTextInputRow、AddFloatSliderRow、AddVec3InputRow、AddButtonRow、AddDropdownRow、AddObjectAssetDropdownRow、AddCheckBoxRow。
- 保留 `EditorText : UI::Text`、`EditorPropertyValueBox : UI::HorizontalBox` 的完整类定义、继承构造、虚函数与字段；外移普通方法（SetSecondary、ResolveStyle 等及第二类实际方法）。`AddChild<T>` 需要完整类时保留必要 Basic/Container include；不得为去掉这两个头改变继承或模板工厂。
- 前向声明只在签名中出现的 UI 类型；其余 Vector4f、Color、Array、String、std::function 等值或模板合同显式包含。头文件中常量（kPropLabelMargin 等）保持原定义/语义。
- 保持 lambda 捕获、delegate 注册、callback 执行、主题颜色、动态 cast、文字测量/UTF-8 省略、属性布局、事件响应及控件所有权完全不变。不要借机统一 UI 样式或改 Inspector 行为。
- 确认新增 CPP 纳入所有真正链接这些方法的 target（Editor、实际独立 Harness/SDK 等）；若辅助头以前被多目标消费，按现有共享源/库规则解决，不复制多个不同定义、不将 Editor 实现强加给 Engine/Player。

#### M4 Acceptance Criteria

- [x] 非模板函数清单逐个有一个声明和一个合法定义，移除不必要 inline；默认参数和签名一致。
- [x] EditorText/EditorPropertyValueBox 完整定义及 RTTI/虚函数契约不变，AddChild<T> 实例化路径仍有完整类型。
- [x] ComponentEditorHelpers 不再通过自身直接包含仅实现所需的主题、渲染、颜色选择器、字体操作等头；保留边有明确完整类型原因，消费者直接依赖已补齐。
- [x] 新 CPP 的各目标归属经静态核对；方法逻辑、UI 回调、布局及默认值与基线一致。

