#pragma once

#include <cstdint>
#include <utility>
#include <vector>

namespace INVENT
{

	class ShaderCompiler
	{
	public:

		enum class CompilerResult : std::uint32_t 
		{
			Success = 0,
			// Init 时编译器已经初始化，不属于编译失败。
			ShaderCompilerIsValid,
			ErrorCreateGlobalSession,
			Error,

			// 以下为具体失败原因；详细文本可通过 GetLastErrorMessage() 获取。
			ErrorNotInitialized,
			ErrorInvalidArgument,
			ErrorInvalidSession,
			ErrorUnsupportedTarget,
			ErrorCreateSession,
			ErrorReadSource,
			ErrorLoadModule,
			ErrorSerializeModule,
			ErrorEntryPointNotFound,
			ErrorTypeNotFound,
			ErrorCreateTypeConformance,
			ErrorCreateComposite,
			ErrorLink,
			ErrorGetCode,
			ErrorWriteOutput
		};

		enum Target : std::uint32_t
		{
			SPV = 1u << 0u,
			GLSL = 1u << 1u,
			// 暂不支持。
			DXIL = 1u << 2u
		};

		enum class ShaderType : std::uint32_t
		{
			Compute = 0,
			Vert,
			Frag,
			Module

		};

		using SessionHandle = std::uint32_t;
		using Targets = std::uint32_t;

		inline static constexpr std::uint32_t SessionHandleInvalid = UINT32_MAX;

		enum class OptimizationLevel : std::int32_t
		{
			None = 0,
			Default = 1,
			High = 2,
			Maximal = 3
		};

		enum class DebugInfoLevel : std::int32_t
		{
			None = 0,
			Minimal = 1,
			Standard = 2,
			Maximal = 3
		};

		enum class FloatingPointMode : std::int32_t
		{
			Default = 0,
			Fast = 1,
			Precise = 2
		};

		enum class MatrixLayout : std::uint8_t
		{
			RowMajor,
			ColumnMajor
		};

		// 这是本静态库自己的配置类型，公开头文件不依赖 Slang。
		struct CompilerOptions
		{
			OptimizationLevel optimization = OptimizationLevel::Default;
			DebugInfoLevel debugInformation = DebugInfoLevel::None;
			FloatingPointMode floatingPointMode = FloatingPointMode::Default;

			// 将本次编译的警告提升为错误。排查阶段建议开启。
			bool warningsAsErrors = false;
		};

		struct SessionCreateInfo
		{
			Targets targets = SPV;

			// 显式指定，避免 CPU 数学库与着色器使用不同的矩阵内存布局。
			MatrixLayout matrixLayout = MatrixLayout::RowMajor;

			// 宏名、宏替换内容。字符串在 CreateSession 调用期间必须有效。
			std::vector<std::pair<const char*, const char*>> macroDescs;

			// 模块名、已经编译好的 .slang-module 路径。
			// 模块在 CreateSession 时加载，Compile 阶段不会临时编译依赖模块。
			// 字符串在 CreateSession 调用期间必须有效。
			std::vector<std::pair<const char*, const char*>> moduleNamePath;

			CompilerOptions compilerOptions{};
		};

		struct ConformanceTypeData
		{
			const char* derivedName = nullptr;
			const char* baseName = nullptr;

			// 对应 createDynamicObject 使用的 conformance ID。
			// 传 -1 表示让 Slang 自动分配；需要运行时或特化数值匹配时必须显式指定。
			std::int32_t typeID = -1;
		};

		struct CompileInfo
		{
			ShaderType type = ShaderType::Compute;

			// outPath 是输出目录，outName 是输出文件名（可以不含或已含扩展名）。
			// 非 Module 类型按目标追加 .spv / .glsl；
			// Module 类型固定输出 <outName>.slang-module。
			const char* outName = nullptr;
			const char* outPath = nullptr;

			// 本次编译的主源文件路径。它不属于 SessionCreateInfo 的预编译模块表。
			const char* srcPath = nullptr;

			// Compute / Vert / Frag 必填；Module 不使用。
			const char* entryPoint = nullptr;

			// 只加入这里选中的 conformance。
			// 只放一个时会得到编译期特化；加入多个时得到动态分发。
			std::vector<ConformanceTypeData> conformanceTypeDatas;
		};

	public:
		static CompilerResult Init();
		static void Clear();

		static SessionHandle CreateSession(const SessionCreateInfo& info);
		static CompilerResult DestroySession(SessionHandle handle);
		static CompilerResult Compile(SessionHandle handle, const CompileInfo& info);

		static bool IsValid() { return _is_valid; }

		// 对 CompilerResult 的固定说明。
		static const char* GetResultMessage(CompilerResult result);

		// 最近一次调用的详细错误；失败时包含 Slang 的诊断文本。
		// 返回的指针在下一次调用本库接口前有效。
		static const char* GetLastErrorMessage();
	private:


		inline static bool _is_valid{ false };
	};

} // namespace INVENT
