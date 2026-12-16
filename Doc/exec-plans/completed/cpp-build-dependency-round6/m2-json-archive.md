### M2 — JsonArchive 反射依赖隔离

**问题：** JsonArchive.h 直接包含 Type.h，普通 Object 操作及通用反射类型分支会重复解析 PropertyInfo 遍历。已有 SerializeReflectedProperties / DeserializeReflectedProperties 可直接复用，其语义是只遍历传入 Type 的 GetProperties。

**实现步骤**

1. 在 JsonArchive.h 的通用 operator<< / operator>> 模板中保留当前整数、浮点、bool、String、Object 派生和反射类型的分派顺序、转换方式、requires/static_assert。仅将 `value.GetType()->GetProperties()` 循环改为调用现有对应 helper，例如：

   ```cpp
   SerializeReflectedProperties(value.GetType(), &value, *this);
   DeserializeReflectedProperties(obj.GetType(), &obj, *this);
   ```

   以上示意需按现有 const_cast、对象局部变量及地址语义写成实际代码；不额外分配对象。
2. 将 `FArchive &operator<<(Object &obj)` 与 `FArchive &operator>>(Object &obj)` 从头移至现有 JsonArchive.cpp。保留 dynamic_cast<SerializeObject*> 的自定义分支，并保证读路径 PostDeserialize 在原来的时机、次数执行；普通分支调用对应 helper。
3. 删除头内完整 Type 依赖前检查其余声明、JsonValue/模板、宏、继承关系及 inline 方法；如发现仍有普通方法使用 Type，则将相关方法一同外移。必要的 Type 前声明、Object/Serialize 基类仍使用现有公共头。
4. 明确检查 exported JsonArchive 类 DLL 边界，保持方法 virtual/final、重载、const/引用、导出属性和 ABI 需要的签名。修复原本靠 JsonArchive.h 传入 Type.h 的真实使用者，不允许靠 PCH 弥补。
5. 不调整 JsonArchive 内部树存储，不改模板约束为另一套序列化框架。

**静态 Acceptance Criteria**

- [x] JsonArchive.h 不再直接 include Type.h，且没有直接调用 Type/PropertyInfo 的完整定义。
- [x] 两个 Object 重载均在 JsonArchive.cpp 唯一定义；泛型分支保留原路径和反射处理。
- [x] PostDeserialize、自定义 SerializeObject、异常、缺失字段、JSON 根/命名对象边界等未改变。
- [x] 检查新 helper 的声明/定义、DLL 导出、consumer include 自足性，并记录任何真实无法解除的传递依赖。
- [x] git diff --check 通过。


## 实施与静态验收 — 2026-12-15

状态：Static passed；编译/DLL/JSON运行 Pending。JsonArchive.h 删除 Type.h，补按值使用的 Vector.h/Map.h。两个泛型分支保持分派/转换/requires/static_assert和对象地址，只把当前 Type 属性循环替换为已有 exported helper。
两个 Object 重载在 JsonArchive.cpp 各唯一定义，保留 final、签名与类导出；SerializeObject 自定义 Serialize/Deserialize 和 Deserialize→PostDeserialize 顺序、次数保持。CPP补 SerializeObject.h、charconv、format。已有 helper 的当前类型属性遍历与原 JsonArchive 循环一致，未改变 Undo 基类遍历。

静态文本 include 图读取1983个本地头/TU，对受影响且使用 Type/Enum/PropertyInfo 完整 API 的消费者未发现失去Type可达性的遗漏；40个 JsonArchive消费者与8个 Undo消费者补直接 Type.h。仅传 Type* 或 PropertyInfo& 的位置无需额外完整定义。scoped diff --check通过；这不是编译通过证据。

48个单行 include修复：

- Editor/Src/{Assets/WidgetAuthoring.cpp,Dock/DockManagerInternal.h,Launcher/ProjectBrowser.cpp,Editors/Widget/WidgetEditor.cpp,Widgets/RenderView.cpp}。
- Engine/Src/{Scene/Scene.cpp,BuildPipeline/CookPipeline.cpp,BuildPipeline/BuildAssetGraph.cpp,Assets/AssetDocumentHelpers.h}。
- Test/{AnimationAuthoringSmoke,AnimationAutomationSmoke,AssetBatchPersistenceSmoke,AnimationPreviewAutomationSmoke,BuildAssetGraphSmoke,AssetMigrationSmoke,EditorStreamingUiSmoke,EditorSceneStreamingSmoke,CodebaseHygieneSmoke,GameUIM4AcceptanceSmoke,GameUIRuntimeSmoke,LauncherProjectBrowserSmoke,InspectorMultiEditSmoke,MeshPlacementAutomationSmoke,ObjectIdentitySmoke,Physics3DSerializationSmoke,PackageBuilderSmoke,ResourceRegistrationSmoke,SceneStreamingAutomationSmoke,SceneInvalidationSmoke,SceneAssetSeparationSmoke,ScriptDependencySmoke,ScriptResourceGraphSmoke,ScriptAssetReferenceSmoke,SceneStreamingSmoke,TerrainFoundationSmoke,TerrainFixtureTool,TerrainM5AutomationSmoke,VolumetricFogSmoke,WidgetAssetValidationSmoke,WidgetAuthoringSmoke,AssetDiagnosticsAutomationSmoke,GameUIObservationSmoke,VfxRuntimeAutomationSmoke,VfxAuthoringSmoke,TransactionRecoverySmoke,TerrainEditSmoke,TerrainAutomationSmoke}.cpp 与 Test/Src/TestAnimation.cpp。

## 追加授权后的构建验收 — 2026-12-15

用户追加授权编译，执行 cmake --build --preset build-debug，exit 0。正常codegen及Engine/Editor编译链接通过，本项涉及的主目标源码/生成源已收录。
未执行EXCLUDE_FROM_ALL独立目标或运行测试；行为与性能验收仍Pending。日志与警告摘要见progress.md的“后续构建验收”。此节更新前述静态阶段的编译/生成Pending状态。
