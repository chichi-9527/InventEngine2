# SlangShaderCompiler 使用说明

`SlangShaderCompiler` 是引擎内部对 Slang 编译 API 的轻量封装，提供：

- 全局编译器初始化与清理；
- 带独立模块、宏和编译选项的会话管理；
- 将 Slang 模块预编译为 `.slang-module`；
- 编译 Compute / Vertex / Fragment 着色器到 SPIR-V 或 GLSL；
- 通过类型一致性对象选择接口实现，支持编译期特化和动态分发。

公开头文件是纯 C++ 接口，不包含 Slang 头文件，调用者不需要直接接触 Slang 类型。

## 1. 基本概念

### 全局会话与编译会话

- **全局会话**：由 `ShaderCompiler::Init()` 创建，进程内只需要一份。
- **编译会话**：由 `ShaderCompiler::CreateSession()` 创建，通过 `SessionHandle` 使用。每个会话拥有自己的 Slang 会话、宏、编译选项、目标和已加载模块。
- **模块**：预先编译好的 `.slang-module` 产物。模块在 `CreateSession` 时加载进会话，`Compile` 阶段只编译主着色器源文件，不负责构建依赖模块。
- **Conformance**：某个具体类型实现某个接口的关系。它在 `Compile` 时按 `CompileInfo::conformanceTypeDatas` 加入程序；只加入一个实现时，Slang 会把动态分发折叠为该实现的直接调用。

### 推荐调用流程

```text
Init()
 │
 ├─ CreateSession(A)                       创建模块编译会话
 │    └─ Compile(A, type = Module)          生成 quality.slang-module
 │         └─ DestroySession(A)
 │
 ├─ CreateSession(B, moduleNamePath = ...)  创建目标编译会话
 │    ├─ Compile(B, 选择 LowQuality)         生成 main_low.spv
 │    ├─ Compile(B, 选择 HighQuality)        生成 main_high.spv
 │    └─ DestroySession(B)
 │
 └─ Clear()
```

不同编译会话**不共享**已加载的模块或 Slang 的编译缓存。会话 A 中编译出的模块必须落盘为 `.slang-module`，再由会话 B 通过 `moduleNamePath` 加载。

## 2. 快速示例

以下示例演示“先编译模块，再用包含该模块的新会话编译着色器”的完整流程。

### 2.1 模块源文件 `assets/quality.slang`

```slang
interface IQuality
{
    float getValue();
}

struct LowQuality : IQuality
{
    float bias;
    float getValue() { return 1.0 + bias; }
}

struct HighQuality : IQuality
{
    float bias;
    float getValue() { return 100.0 + bias; }
}
```

### 2.2 目标着色器 `assets/main.slang`

```slang
import quality;

RWStructuredBuffer<float> result;
uniform int qualityID;

[shader("compute")]
[numthreads(1, 1, 1)]
void computeMain(uint3 tid : SV_DispatchThreadID)
{
    IQuality q = createDynamicObject<IQuality>(qualityID, 0.5);
    result[tid.x] = q.getValue();
}
```

> 当一次编译只加入一个 conformance 时，`createDynamicObject` 会被 Slang 折叠成对该实现的直接调用，`qualityID` 不再决定实际实现。源码中的 ID 数值仍应与宿主选择的 conformance 类型一致，避免同源代码以后切换为动态分发时出现不一致。

### 2.3 宿主代码

```cpp
#include "SlangShaderCompiler.h"

#include <iostream>

using SC = INVENT::ShaderCompiler;

static bool Check(SC::CompilerResult result, const char* what)
{
    if (result == SC::CompilerResult::Success)
        return true;

    std::cerr << what << ": " << SC::GetResultMessage(result) << '\n';

    const char* detail = SC::GetLastErrorMessage();
    if (detail && detail[0] != '\0')
        std::cerr << detail << '\n';

    return false;
}

int main()
{
    if (!Check(SC::Init(), "Init"))
        return 1;

    constexpr std::int32_t QUALITY_LOW  = 0;
    constexpr std::int32_t QUALITY_HIGH = 1;

    // 1. 先把模块编译成 assets 依赖的二进制产物。
    {
        SC::SessionCreateInfo sessionInfo{};
        sessionInfo.targets = SC::SPV;

        SC::SessionHandle moduleSession = SC::CreateSession(sessionInfo);
        if (moduleSession == SC::SessionHandleInvalid)
        {
            std::cerr << "CreateSession(module): "
                      << SC::GetLastErrorMessage() << '\n';
            SC::Clear();
            return 1;
        }

        SC::CompileInfo compileInfo{};
        compileInfo.type = SC::ShaderType::Module;
        compileInfo.srcPath = "assets/quality.slang";
        compileInfo.outPath = "build/shaders";
        compileInfo.outName = "quality";

        const bool ok = Check(
            SC::Compile(moduleSession, compileInfo),
            "Compile module");
        SC::DestroySession(moduleSession);

        if (!ok)
        {
            SC::Clear();
            return 1;
        }
        // 输出：build/shaders/quality.slang-module
    }

    // 2. 创建目标编译会话，加载刚才的预编译模块。
    SC::SessionCreateInfo sessionInfo{};
    sessionInfo.targets = SC::SPV; // 也可以 SPV | GLSL
    sessionInfo.matrixLayout = SC::MatrixLayout::RowMajor;
    sessionInfo.macroDescs = {
        { "ENGINE_SHADER", "1" },
    };
    sessionInfo.moduleNamePath = {
        { "quality", "build/shaders/quality.slang-module" },
    };
    sessionInfo.compilerOptions.optimization = SC::OptimizationLevel::High;
    sessionInfo.compilerOptions.debugInformation = SC::DebugInfoLevel::None;
    sessionInfo.compilerOptions.floatingPointMode = SC::FloatingPointMode::Default;
    sessionInfo.compilerOptions.warningsAsErrors = true;

    SC::SessionHandle targetSession = SC::CreateSession(sessionInfo);
    if (targetSession == SC::SessionHandleInvalid)
    {
        std::cerr << "CreateSession(target): "
                  << SC::GetLastErrorMessage() << '\n';
        SC::Clear();
        return 1;
    }

    SC::CompileInfo compileInfo{};
    compileInfo.type = SC::ShaderType::Compute;
    compileInfo.srcPath = "assets/main.slang";
    compileInfo.outPath = "build/shaders";
    compileInfo.entryPoint = "computeMain";

    // 只加入 LowQuality：得到编译期特化的变体。
    compileInfo.outName = "main_low";
    compileInfo.conformanceTypeDatas = {
        { "LowQuality", "IQuality", QUALITY_LOW },
    };

    if (!Check(SC::Compile(targetSession, compileInfo), "Compile low"))
    {
        SC::DestroySession(targetSession);
        SC::Clear();
        return 1;
    }
    // 输出：build/shaders/main_low.spv

    // 同一个会话、同一份主源码，可以再编译另一个变体。
    compileInfo.outName = "main_high";
    compileInfo.conformanceTypeDatas = {
        { "HighQuality", "IQuality", QUALITY_HIGH },
    };

    if (!Check(SC::Compile(targetSession, compileInfo), "Compile high"))
    {
        SC::DestroySession(targetSession);
        SC::Clear();
        return 1;
    }
    // 输出：build/shaders/main_high.spv

    SC::DestroySession(targetSession);
    SC::Clear();
    return 0;
}
```

## 3. API 说明

### `Init`

```cpp
static CompilerResult Init();
```

创建 Slang 全局会话。成功后 `IsValid()` 返回 `true`。

- 首次调用成功返回 `Success`。
- 已经初始化时返回 `ShaderCompilerIsValid`，表示无需重复初始化，不属于编译失败。
- 创建失败返回 `ErrorCreateGlobalSession`。

### `Clear`

```cpp
static void Clear();
```

清理所有会话和全局会话，并释放内部缓存。调用后可以重新 `Init()`。

### `IsValid`

```cpp
static bool IsValid();
```

返回当前是否已经成功初始化。该函数直接读取状态，不参与内部互斥锁；不要在 `Init()` 或 `Clear()` 并发执行时依赖它。

### `CreateSession`

```cpp
static SessionHandle CreateSession(const SessionCreateInfo& info);
```

创建一个独立的 Slang 编译会话，并加载 `info.moduleNamePath` 指定的全部预编译模块。

- 成功返回非 `SessionHandleInvalid` 的句柄。
- 失败返回 `SessionHandleInvalid`。
- 由于返回值是句柄而不是 `CompilerResult`，失败原因需要通过 `GetLastErrorMessage()` 查看。

内部会校验目标、参数、字符串以及预编译模块。任何模块加载失败都会使整个会话创建失败，不会留下半初始化的可用会话。

### `DestroySession`

```cpp
static CompilerResult DestroySession(SessionHandle handle);
```

释放一个会话及它加载的模块，并把句柄归还到空闲列表。

- 成功返回 `Success`。
- 句柄无效、已经释放或传入 `SessionHandleInvalid` 时返回 `ErrorInvalidSession`。
- 已释放的句柄之后可能被新会话复用，不要继续保存或使用旧句柄。

### `Compile`

```cpp
static CompilerResult Compile(SessionHandle handle, const CompileInfo& info);
```

使用指定会话编译一个模块或目标着色器。

- 成功返回 `Success`，产物写到 `info.outPath/info.outName` 对应的文件。
- 失败返回具体错误码，并通过 `GetLastErrorMessage()` 提供包含 Slang 诊断信息的详细文本。

### `GetResultMessage`

```cpp
static const char* GetResultMessage(CompilerResult result);
```

返回错误码的固定英文说明。返回值是静态字符串，不需要释放。

### `GetLastErrorMessage`

```cpp
static const char* GetLastErrorMessage();
```

返回最近一次调用的详细错误文本。该文本由调用线程维护，通常包含具体文件名、入口点、类型名以及 Slang 返回的诊断。返回的指针在下一次调用本库接口前有效；需要长期保存时应复制到自己的字符串中。

成功调用后该文本通常为空。

## 4. 数据结构

### `SessionCreateInfo`

```cpp
struct SessionCreateInfo
{
    Targets targets = SPV;
    MatrixLayout matrixLayout = MatrixLayout::RowMajor;
    std::vector<std::pair<const char*, const char*>> macroDescs;
    std::vector<std::pair<const char*, const char*>> moduleNamePath;
    CompilerOptions compilerOptions;
};
```

| 字段 | 含义 |
|---|---|
| `targets` | 目标位掩码，可组合 `SPV`、`GLSL`。默认 `SPV`。`DXIL` 当前不支持。 |
| `matrixLayout` | 默认矩阵内存布局，默认 `RowMajor`。应和引擎 CPU 数学库、上传数据的约定一致。 |
| `macroDescs` | `宏名 → 替换内容`。比如 `{ "DEBUG_DEPTH", "1" }`。 |
| `moduleNamePath` | `模块名 → 预编译 .slang-module 路径`。模块在创建会话时加载。 |
| `compilerOptions` | 见下一节。 |

宏、模块映射中的 `const char*` 只要求在 `CreateSession` 调用期间有效，属于非拥有视图。它们会在创建期间被 Slang 读取或复制；不要依赖本库长期保存调用者的字符串。

宏和大部分编译选项在创建会话时固定。需要不同宏或不同编译选项时，应创建不同的会话。

### `Targets`

| 值 | 含义 | 输出扩展名 |
|---|---|---|
| `SPV` | SPIR-V | `.spv` |
| `GLSL` | GLSL 文本 | `.glsl` |
| `DXIL` | 暂不支持，会返回错误 | — |

`targets` 可以为 `SPV | GLSL`。多个目标会在一次 `Compile` 中分别生成代码，按照 `SPV`、`GLSL` 的顺序输出。

当前实现中 SPIR-V 使用 `spirv_1_5`（不可用时回退 `spirv_1_4`），GLSL 使用 `glsl_460`（不可用时回退 `glsl_450`）。

### `CompilerOptions`

```cpp
struct CompilerOptions
{
    OptimizationLevel optimization = OptimizationLevel::Default;
    DebugInfoLevel debugInformation = DebugInfoLevel::None;
    FloatingPointMode floatingPointMode = FloatingPointMode::Default;
    bool warningsAsErrors = false;
};
```

| 字段 | 可选值 | 一般用法 |
|---|---|---|
| `optimization` | `None`、`Default`、`High`、`Maximal` | 默认 `Default`。排错时可用 `None`；发布时可测试 `High`；`Maximal` 编译代价和代码取舍更大，不建议默认启用。 |
| `debugInformation` | `None`、`Minimal`、`Standard`、`Maximal` | 发布 `None`；开发可尝试 `Standard`。调试信息与优化级别是两个独立选项。 |
| `floatingPointMode` | `Default`、`Fast`、`Precise` | 通常 `Default`。`Fast` 允许改变浮点结果的优化；对数值一致性有要求时用 `Precise`。 |
| `warningsAsErrors` | `bool` | 为 `true` 时把所有 Slang 警告提升为错误。适合 CI 或排查，编译器升级后新警告可能导致原本通过的构建失败。 |

这些目标级代码生成选项会传给会话内的每个目标。矩阵布局通过单独的 `matrixLayout` 字段设置。

### `CompileInfo`

```cpp
struct CompileInfo
{
    ShaderType type = ShaderType::Compute;
    const char* outName = nullptr;
    const char* outPath = nullptr;
    const char* srcPath = nullptr;
    const char* entryPoint = nullptr;
    std::vector<ConformanceTypeData> conformanceTypeDatas;
};
```

| 字段 | 含义 |
|---|---|
| `type` | `Compute`、`Vert`、`Frag` 或 `Module`。 |
| `outPath` | 输出目录。目录不存在时会尝试递归创建。 |
| `outName` | 输出文件名。可以不写扩展名，也可以已经带上对应扩展名。 |
| `srcPath` | 本次要编译的主源文件路径，必须能从磁盘读取。 |
| `entryPoint` | 入口函数名。`Compute`、`Vert`、`Frag` 必填；`Module` 忽略。入口点阶段必须和 `type` 一致。 |
| `conformanceTypeDatas` | 本次编译选中的类型一致性列表。未使用 `createDynamicObject` / 接口动态分发的着色器可以留空。 |

#### `ShaderType` 对应关系

| `ShaderType` | 编译阶段 | 产物 |
|---|---|---|
| `Compute` | compute | 目标着色器代码 |
| `Vert` | vertex | 目标着色器代码 |
| `Frag` | fragment | 目标着色器代码 |
| `Module` | 不查找入口点 | 序列化模块 |

`Module` 阶段会读取 `srcPath` 指定的 Slang 源文件，把模块序列化为一个 `.slang-module` 文件。它不使用 `entryPoint`，`conformanceTypeDatas` 也不参与模块序列化。

### 输出路径规则

- `outPath` 是**目录**，`outName` 是**文件名**。
- `CompileInfo{ outPath = "build/shaders", outName = "main", type = Compute }` 在默认 SPV 会话中生成 `build/shaders/main.spv`。
- 会话同时启用 SPV 和 GLSL 时，会生成 `main.spv` 和 `main.glsl`。
- `Module` 总是生成 `<outName>.slang-module`，即使会话启用了多个目标。
- 如果给出的 `outName` 已以目标扩展名结尾，不会重复追加。推荐传不带扩展名的文件名，例如 `"main_low"`。
- 多目标编译时，如果后面的目标生成或写文件失败，前面已经写出的文件不会自动删除。失败后不要假定输出目录里不存在旧文件。

### `ConformanceTypeData`

```cpp
struct ConformanceTypeData
{
    const char* derivedName = nullptr;
    const char* baseName = nullptr;
    std::int32_t typeID = -1;
};
```

| 字段 | 含义 |
|---|---|
| `derivedName` | 实现类型名，例如 `"HighQuality"`。 |
| `baseName` | 接口类型名，例如 `"IQuality"`。 |
| `typeID` | 类型一致性 ID。必须与 `createDynamicObject` 中使用的数字对应；`-1` 表示让 Slang 自动分配。 |

类型名先在本次主源模块的 layout 中查找，找不到时再依次在创建会话时加载的预编译模块中查找。类型名应是 Slang 反射可找到的完整名称；不同模块存在同名类型时，先找到的那个会生效，所以应避免歧义。

`Compile` 对每个列表项调用 `createTypeConformanceComponentType`，并把返回的组件加入程序组合：

- 只放一个 `ConformanceTypeData`：得到只包含该实现的**编译期特化**版本。
- 放多个不同的实现：得到包含多个分支的**动态分发**版本。此时 `typeID` 必须显式指定，并且与着色器运行时使用的 ID 映射一致。
- 着色器需要类型一致性但列表为空：组合或链接通常会失败，返回 `ErrorLink` 或 `ErrorCreateComposite`。
- `typeID` 不要留默认的 `-1` 后再假定它是某个具体数字；需要宿主和着色器匹配时必须显式填写。
- 传入的 `const char*` 在 `Compile` 调用期间必须有效。

## 5. 错误处理

`CompilerResult` 的主要返回值：

| 结果 | 含义 |
|---|---|
| `Success` | 调用成功。 |
| `ShaderCompilerIsValid` | `Init` 时检测到已经初始化；不是编译失败。 |
| `ErrorCreateGlobalSession` | 创建 Slang 全局会话失败。 |
| `Error` | 未分类的通用错误。 |
| `ErrorNotInitialized` | 调用 `CreateSession` / `DestroySession` / `Compile` 前没有成功初始化。 |
| `ErrorInvalidArgument` | 空路径、空入口点、空的类型名/接口名、参数组合不合法等。 |
| `ErrorInvalidSession` | 句柄无效、已经销毁，或传入了 `SessionHandleInvalid`。 |
| `ErrorUnsupportedTarget` | 目标为空，或包含不支持的位（例如单独的 DXIL）。 |
| `ErrorCreateSession` | 创建 Slang 会话失败。 |
| `ErrorReadSource` | 主源文件无法读取，或加载/解析 Slang 源失败。 |
| `ErrorLoadModule` | 预编译模块无法读取、为空，或反序列化失败。 |
| `ErrorSerializeModule` | Module 类型在序列化自身时失败。 |
| `ErrorEntryPointNotFound` | 入口点不存在，或者入口点的阶段与 `ShaderType` 不一致。 |
| `ErrorTypeNotFound` | 找不到 conformance 的实现类型或接口类型。 |
| `ErrorCreateTypeConformance` | Slang 创建类型一致性组件失败（名称、继承关系或 ID 可能不合法）。 |
| `ErrorCreateComposite` | 组合模块、入口点和一致性组件失败。 |
| `ErrorLink` | 链接失败，例如缺少类型一致性、未解析的 import、接口调用无法解析。 |
| `ErrorGetCode` | 目标代码生成失败。 |
| `ErrorWriteOutput` | 输出目录创建或文件写入失败。 |

建议的统一处理方式：

```cpp
const SC::CompilerResult result = SC::Compile(session, info);
if (result != SC::CompilerResult::Success)
{
    LogError("Shader compile failed: %s", SC::GetResultMessage(result));

    const char* detail = SC::GetLastErrorMessage();
    if (detail && detail[0] != '\0')
        LogError("%s", detail);
}
```

`GetResultMessage` 给出稳定的类别说明，`GetLastErrorMessage` 给出本次调用的具体上下文和 Slang 诊断。`CreateSession` 失败时只能通过后者查看原因。

## 6. 注意事项

### 必须先预编译模块

引擎规定模块依赖必须先编译为 `.slang-module`。`moduleNamePath` 中应填写这些**编译产物**的路径，而不是 `.slang` 源码路径。

- 模块映射在 `CreateSession` 时一次性加载；依赖缺失或不兼容会使会话创建失败或后续链接失败。
- 建议按依赖顺序填写映射，被依赖的模块放在前面，再填写依赖它们的模块。
- `CompileInfo::srcPath` 是本次要编译的主源文件，不是模块表的一部分，也不会被写回 `moduleNamePath`。
- 模块产物应当和当前使用的 Slang 版本、相关编译配置保持兼容。更换 Slang 版本后建议重新生成模块。
- 不要依赖 Slang 在 `Compile` 期间从源码搜索目录临时补编译依赖；预编译模块的提供是调用方的责任。

### 会话的生命周期与缓存

- 会话会缓存已加载的模块和 Slang 内部结果。复用同一个会话编译同一入口点的不同 conformance 变体是预期用法。
- 同一会话内主源使用相同的模块名缓存。**修改了主源文件内容、宏、模块产物或会话级编译选项后，应创建新会话**，不要假设同一会话会重新读取磁盘变化。
- 不同会话之间不共享模块缓存。需要把一个会话编译的模块交给另一个会话时，先通过 `ShaderType::Module` 写出 `.slang-module`，再放到新会话的 `moduleNamePath` 中。
- 不再需要某个目标的所有变体时，调用 `DestroySession` 尽快释放会话占用的 Slang 缓存内存。全部结束时调用 `Clear`。
- 释放会话后句柄可能被复用。持有句柄的模块应确保不会在销毁后再调用。

### 编译期特化还是运行时动态分发

Slang 的 `createDynamicObject<T>(typeID, value)` 可以在两种模式下工作，取决于你给本次 `Compile` 加入多少个 conformance：

| 加入的 conformance | 生成结果 |
|---|---|
| 只加入 `LowQuality` | 直接调用 `LowQuality` 的实现，其他实现不会出现在产物中。 |
| 只加入 `HighQuality` | 直接调用 `HighQuality` 的实现。 |
| 同时加入两者 | 保留动态分发，运行时根据 `typeID` 选择。 |

因此，要为每种类型各编译一份特化 SPIR-V，只需对同一会话多次调用 `Compile`，每次改变 `outName` 和 `conformanceTypeDatas` 即可。

`createDynamicObject` 的第二个参数是对象的初始化 payload，不是类型 ID。实现类型没有实例状态时传 `0` 即可；有状态时应传入对应具体类型的有效初始值。使用动态分发时，实现类型不应携带纹理、缓冲区等 opaque 资源字段。

### 矩阵布局

默认是 `MatrixLayout::RowMajor`。这是接口约定中非常重要的一部分：

- 应显式设置 `matrixLayout`，并保持着色器、CPU 数学库、上传到 GPU 的矩阵数据布局一致。
- `MatrixLayout::RowMajor` 对应 Slang 的 `SLANG_MATRIX_LAYOUT_MODE_ROW_MAJOR`；`ColumnMajor` 对应 `SLANG_MATRIX_LAYOUT_MODE_COLUMN_MAJOR`。
- 布局选项影响生成代码和内存约定，不要只根据“性能更好”的说法在不同会话之间随意切换。

### 选项与诊断策略

- 起始阶段使用默认优化级别即可；有明确性能和编译时间数据时再调整。
- 开发期可组合 `OptimizationLevel::None` 与 `DebugInfoLevel::Standard`；发布通常使用 `None` 调试信息。
- `warningsAsErrors = true` 适合 CI 检查，但 Slang 升级可能新增警告，从而使旧着色器编译失败。
- 顶层宏在会话创建时确定。同一个会话同时编译多个目标时，前端只预处理一次，不能依赖不同目标拥有不同宏值；需要按目标区分的宏应分别创建会话。

### 输出与失败

- 路径来自原始 `const char*`，调用期间必须有效，不能是已经析构的临时字符串。
- 写文件失败返回 `ErrorWriteOutput`，不会通过异常报告 I/O 错误。
- 多目标编译可能已经写出前面目标的文件后，在后续目标失败；调用者应把非 `Success` 视为整个请求失败，并由上层决定是否清理部分输出。

### 线程安全

`Init`、`Clear`、`CreateSession`、`DestroySession`、`Compile` 在库内部由同一把互斥锁串行化，因此这些调用不会让 Slang 在多个线程中被不安全地并行访问。代价是多个线程编译着色器时实际仍是串行执行。

`GetLastErrorMessage` 是线程局部的，每个线程看到自己的最近错误。`IsValid` 不参与锁同步，应只在初始化完成后作为只读状态查询。
