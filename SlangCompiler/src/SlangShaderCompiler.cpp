#include "SlangShaderCompiler.h"

#include <slang/slang.h>
#include <slang/slang-com-helper.h>
#include <slang/slang-com-ptr.h>

#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace INVENT
{
    namespace
    {
        Slang::ComPtr<slang::IGlobalSession> GlobalSession;
        std::mutex GCompilerMutex;
        thread_local std::string GLastErrorMessage;

        struct LoadedModule
        {
            std::string name;
            Slang::ComPtr<slang::IModule> module;
        };

        struct MySession
        {
            Slang::ComPtr<slang::ISession> session;
            ShaderCompiler::Targets targets = ShaderCompiler::SPV;

            // 这些模块是在 CreateSession 时显式加载的编译产物。
            std::vector<LoadedModule> modules;

            void Clear()
            {
                for (auto& m : modules)
                {
                    m.module.setNull();
                }
                modules.clear();
                session.setNull();
                targets = ShaderCompiler::SPV;
            }
        };

        std::vector<MySession> MySessions;
        std::vector<ShaderCompiler::SessionHandle> MySessionFreeHandles;

        ShaderCompiler::CompilerResult Fail(
            ShaderCompiler::CompilerResult result,
            std::string message)
        {
            GLastErrorMessage = std::move(message);
            return result;
        }

        void AppendDiagnostics(std::string& message, slang::IBlob* diagnostics)
        {
            if (!diagnostics || diagnostics->getBufferSize() == 0)
                return;

            if (!message.empty() && message.back() != '\n')
                message.push_back('\n');

            message.append(
                static_cast<const char*>(diagnostics->getBufferPointer()),
                diagnostics->getBufferSize());

            if (message.empty() || message.back() != '\n')
                message.push_back('\n');
        }

        bool HasText(const char* text)
        {
            return text && text[0] != '\0';
        }

        bool ReadFileBytes(
            const char* path,
            std::vector<char>& outBytes,
            std::string& outError)
        {
            outBytes.clear();

            if (!HasText(path))
            {
                outError = "File path is empty.";
                return false;
            }

            std::ifstream file(
                std::filesystem::path(path),
                std::ios::binary | std::ios::ate);

            if (!file)
            {
                outError = "Cannot open file: ";
                outError += path;
                return false;
            }

            const std::streampos end = file.tellg();
            if (end < 0)
            {
                outError = "Cannot get file size: ";
                outError += path;
                return false;
            }

            outBytes.resize(static_cast<std::size_t>(end));
            file.seekg(0, std::ios::beg);

            if (!outBytes.empty() &&
                !file.read(outBytes.data(), static_cast<std::streamsize>(outBytes.size())))
            {
                outBytes.clear();
                outError = "Cannot read file: ";
                outError += path;
                return false;
            }

            return true;
        }

        bool WriteFileBytes(
            const std::filesystem::path& path,
            const void* data,
            std::size_t size,
            std::string& outError)
        {
            const std::filesystem::path parent = path.parent_path();
            if (!parent.empty())
            {
                std::error_code ec;
                std::filesystem::create_directories(parent, ec);
                if (ec)
                {
                    outError = "Cannot create output directory: ";
                    outError += parent.string();
                    outError += " (";
                    outError += ec.message();
                    outError += ")";
                    return false;
                }
            }

            std::ofstream file(path, std::ios::binary | std::ios::trunc);
            if (!file)
            {
                outError = "Cannot open output file: ";
                outError += path.string();
                return false;
            }

            if (size != 0)
            {
                file.write(
                    static_cast<const char*>(data),
                    static_cast<std::streamsize>(size));
            }

            if (!file)
            {
                outError = "Cannot write output file: ";
                outError += path.string();
                return false;
            }

            return true;
        }

        // outPath 按“输出目录”解释，outName 按“文件名”解释。
        // 如果 outName 已经带了目标扩展名，则不重复追加。
        bool BuildOutputPath(
            const ShaderCompiler::CompileInfo& info,
            const char* extension,
            std::filesystem::path& outPath,
            std::string& outError)
        {
            if (!HasText(info.outPath) || !HasText(info.outName))
            {
                outError = "outPath and outName must not be empty.";
                return false;
            }

            std::string name = info.outName;
            const std::string ext = extension;
            if (name.size() < ext.size() ||
                name.compare(name.size() - ext.size(), ext.size(), ext) != 0)
            {
                name += ext;
            }

            outPath = std::filesystem::path(info.outPath) / name;
            return true;
        }

        void AddIntOption(
            std::vector<slang::CompilerOptionEntry>& out,
            slang::CompilerOptionName name,
            std::int32_t value)
        {
            slang::CompilerOptionEntry entry{};
            entry.name = name;
            entry.value.kind = slang::CompilerOptionValueKind::Int;
            entry.value.intValue0 = value;
            out.push_back(entry);
        }

        // 成功返回 true；失败时 outError 给出原因。
        bool BuildSessionOptions(
            const ShaderCompiler::SessionCreateInfo& info,
            std::vector<slang::PreprocessorMacroDesc>& outMacros,
            std::vector<slang::CompilerOptionEntry>& outSessionOptions,
            std::string& outError)
        {
            outMacros.clear();
            outMacros.reserve(info.macroDescs.size());

            for (const auto& macro : info.macroDescs)
            {
                if (!HasText(macro.first) || !macro.second)
                {
                    outError = "Macro name/value must not be null, and macro name must not be empty.";
                    return false;
                }
                outMacros.push_back({ macro.first, macro.second });
            }

            outSessionOptions.clear();
            if (info.compilerOptions.warningsAsErrors)
            {
                slang::CompilerOptionEntry entry{};
                entry.name = slang::CompilerOptionName::WarningsAsErrors;
                entry.value.kind = slang::CompilerOptionValueKind::String;
                entry.value.stringValue0 = "all";
                outSessionOptions.push_back(entry);
            }

            return true;
        }

        SlangStage ToSlangStage(ShaderCompiler::ShaderType type)
        {
            switch (type)
            {
            case ShaderCompiler::ShaderType::Compute:
                return SLANG_STAGE_COMPUTE;
            case ShaderCompiler::ShaderType::Vert:
                return SLANG_STAGE_VERTEX;
            case ShaderCompiler::ShaderType::Frag:
                return SLANG_STAGE_FRAGMENT;
            default:
                return SLANG_STAGE_NONE;
            }
        }

        slang::TypeReflection* FindType(
            slang::IModule* mainModule,
            const std::vector<LoadedModule>& modules,
            const char* name)
        {
            if (slang::TypeReflection* type =
                    mainModule->getLayout()->findTypeByName(name))
            {
                return type;
            }

            // 类型可能声明在主模块 import 的预编译模块中。
            for (const LoadedModule& loaded : modules)
            {
                if (!loaded.module)
                    continue;

                if (slang::TypeReflection* type =
                        loaded.module->getLayout()->findTypeByName(name))
                {
                    return type;
                }
            }

            return nullptr;
        }

        struct TargetBuildInfo
        {
            ShaderCompiler::Targets bit = 0;
            const char* extension = nullptr;
        };
    }

    ShaderCompiler::CompilerResult ShaderCompiler::Init()
    {
        std::lock_guard<std::mutex> lock(GCompilerMutex);
        GLastErrorMessage.clear();

        if (_is_valid)
        {
            GLastErrorMessage = "ShaderCompiler is already initialized.";
            return CompilerResult::ShaderCompilerIsValid;
        }

        Slang::ComPtr<slang::IGlobalSession> globalSession;
        const SlangResult result = slang::createGlobalSession(globalSession.writeRef());
        if (SLANG_FAILED(result) || !globalSession)
        {
            return Fail(
                CompilerResult::ErrorCreateGlobalSession,
                "Failed to create the Slang global session.");
        }

        GlobalSession = globalSession;
        _is_valid = true;
        return CompilerResult::Success;
    }

    void ShaderCompiler::Clear()
    {
        std::lock_guard<std::mutex> lock(GCompilerMutex);

        for (MySession& session : MySessions)
            session.Clear();

        MySessions.clear();
        MySessionFreeHandles.clear();
        GlobalSession.setNull();
        _is_valid = false;
        GLastErrorMessage.clear();
    }

    ShaderCompiler::SessionHandle ShaderCompiler::CreateSession(const SessionCreateInfo& info)
    {
        std::lock_guard<std::mutex> lock(GCompilerMutex);
        GLastErrorMessage.clear();

        if (!_is_valid || !GlobalSession)
        {
            Fail(CompilerResult::ErrorNotInitialized,
                "ShaderCompiler is not initialized. Call Init() first.");
            return SessionHandleInvalid;
        }

        constexpr Targets supportedTargets =
            static_cast<Targets>(SPV) | static_cast<Targets>(GLSL);

        if (info.targets == 0 || (info.targets & ~supportedTargets) != 0)
        {
            Fail(CompilerResult::ErrorUnsupportedTarget,
                "Unsupported or empty target mask. Only SPV and GLSL are supported.");
            return SessionHandleInvalid;
        }

        std::vector<slang::PreprocessorMacroDesc> macros;
        std::vector<slang::CompilerOptionEntry> sessionOptions;
        std::string error;
        if (!BuildSessionOptions(info, macros, sessionOptions, error))
        {
            Fail(CompilerResult::ErrorInvalidArgument, std::move(error));
            return SessionHandleInvalid;
        }

        // SPV 放在前面，GLSL 放在后面；Compile 按同样的顺序取 targetIndex。
        std::vector<TargetBuildInfo> targetInfos;
        if (info.targets & SPV)
            targetInfos.push_back({ static_cast<Targets>(SPV), ".spv" });
        if (info.targets & GLSL)
            targetInfos.push_back({ static_cast<Targets>(GLSL), ".glsl" });

        std::vector<slang::TargetDesc> targetDescs(targetInfos.size());
        std::vector<std::vector<slang::CompilerOptionEntry>> targetOptions(targetInfos.size());
        for (std::size_t i = 0; i < targetInfos.size(); ++i)
        {
            slang::TargetDesc& target = targetDescs[i];
            std::vector<slang::CompilerOptionEntry>& options = targetOptions[i];

            if (targetInfos[i].bit == SPV)
            {
                target.format = SLANG_SPIRV;
                target.profile = GlobalSession->findProfile("spirv_1_5");
                if (target.profile == 0)
                    target.profile = GlobalSession->findProfile("spirv_1_4");

                // 直接生成 SPIR-V，调试信息也走直接生成路径。
                AddIntOption(options, slang::CompilerOptionName::EmitSpirvDirectly, 1);
            }
            else
            {
                target.format = SLANG_GLSL;
                target.profile = GlobalSession->findProfile("glsl_460");
                if (target.profile == 0)
                    target.profile = GlobalSession->findProfile("glsl_450");
            }

            AddIntOption(
                options,
                slang::CompilerOptionName::Optimization,
                static_cast<std::int32_t>(info.compilerOptions.optimization));

            AddIntOption(
                options,
                slang::CompilerOptionName::DebugInformation,
                static_cast<std::int32_t>(info.compilerOptions.debugInformation));

            AddIntOption(
                options,
                slang::CompilerOptionName::FloatingPointMode,
                static_cast<std::int32_t>(info.compilerOptions.floatingPointMode));

            target.compilerOptionEntries = options.empty() ? nullptr : options.data();
            target.compilerOptionEntryCount = static_cast<uint32_t>(options.size());
        }

        slang::SessionDesc sessionDesc{};
        sessionDesc.targets = targetDescs.data();
        sessionDesc.targetCount = static_cast<SlangInt>(targetDescs.size());

        sessionDesc.preprocessorMacros = macros.empty() ? nullptr : macros.data();
        sessionDesc.preprocessorMacroCount = static_cast<SlangInt>(macros.size());

        sessionDesc.compilerOptionEntries =
            sessionOptions.empty() ? nullptr : sessionOptions.data();
        sessionDesc.compilerOptionEntryCount =
            static_cast<uint32_t>(sessionOptions.size());
        
        sessionDesc.defaultMatrixLayoutMode =
            info.matrixLayout == MatrixLayout::RowMajor
                ? SLANG_MATRIX_LAYOUT_ROW_MAJOR
                : SLANG_MATRIX_LAYOUT_COLUMN_MAJOR;

        Slang::ComPtr<slang::ISession> slangSession;
        const SlangResult createResult =
            GlobalSession->createSession(sessionDesc, slangSession.writeRef());

        if (SLANG_FAILED(createResult) || !slangSession)
        {
            Fail(
                CompilerResult::ErrorCreateSession,
                "Failed to create Slang session (result " +
                    std::to_string(static_cast<int>(createResult)) + ").");
            return SessionHandleInvalid;
        }

        // 只加载已经编译好的模块；这里不会编译 .slang 源文件，也不会临时编译依赖。
        MySession newSession;
        newSession.session = slangSession;
        newSession.targets = info.targets;

        for (const auto& moduleEntry : info.moduleNamePath)
        {
            const char* moduleName = moduleEntry.first;
            const char* modulePath = moduleEntry.second;
            if (!HasText(moduleName) || !HasText(modulePath))
            {
                Fail(CompilerResult::ErrorInvalidArgument,
                    "Module name and path must not be empty.");
                return SessionHandleInvalid;
            }

            for (const LoadedModule& existing : newSession.modules)
            {
                if (existing.name == moduleName)
                {
                    Fail(CompilerResult::ErrorInvalidArgument,
                        std::string("Duplicate module name: ") + moduleName);
                    return SessionHandleInvalid;
                }
            }

            std::vector<char> moduleBytes;
            std::string readError;
            if (!ReadFileBytes(modulePath, moduleBytes, readError))
            {
                Fail(CompilerResult::ErrorLoadModule, std::move(readError));
                return SessionHandleInvalid;
            }

            if (moduleBytes.empty())
            {
                Fail(CompilerResult::ErrorLoadModule,
                    std::string("Precompiled module file is empty: ") + modulePath);
                return SessionHandleInvalid;
            }

            Slang::ComPtr<slang::IBlob> diagnostics;
            slang::IModule* loadedModule = ::slang_loadModuleFromIRBlob(
                slangSession.get(),
                moduleName,
                modulePath,
                moduleBytes.data(),
                moduleBytes.size(),
                diagnostics.writeRef());

            if (!loadedModule)
            {
                std::string message =
                    std::string("Failed to load precompiled module '") +
                    moduleName + "' from '" + modulePath + "'.";
                AppendDiagnostics(message, diagnostics.get());
                Fail(CompilerResult::ErrorLoadModule, std::move(message));
                return SessionHandleInvalid;
            }

            // 加载接口返回的是由会话持有的借用指针，通过构造函数增加一份引用。
            Slang::ComPtr<slang::IModule> moduleOwner(loadedModule);
            newSession.modules.push_back({ moduleName, std::move(moduleOwner) });
        }

        SessionHandle handle = SessionHandleInvalid;
        if (!MySessionFreeHandles.empty())
        {
            handle = MySessionFreeHandles.back();
            MySessionFreeHandles.pop_back();
            MySessions[handle] = std::move(newSession);
        }
        else
        {
            handle = static_cast<SessionHandle>(MySessions.size());
            MySessions.push_back(std::move(newSession));
        }

        return handle;
    }

    ShaderCompiler::CompilerResult ShaderCompiler::DestroySession(SessionHandle handle)
    {
        std::lock_guard<std::mutex> lock(GCompilerMutex);
        GLastErrorMessage.clear();

        if (!_is_valid || !GlobalSession)
            return Fail(CompilerResult::ErrorNotInitialized,
                "ShaderCompiler is not initialized. Call Init() first.");

        if (handle >= MySessions.size() || !MySessions[handle].session)
            return Fail(CompilerResult::ErrorInvalidSession,
                "Invalid or already destroyed session handle.");

        MySessions[handle].Clear();
        MySessionFreeHandles.push_back(handle);
        return CompilerResult::Success;
    }

    ShaderCompiler::CompilerResult ShaderCompiler::Compile(
        SessionHandle handle,
        const CompileInfo& info)
    {
        std::lock_guard<std::mutex> lock(GCompilerMutex);
        GLastErrorMessage.clear();

        if (!_is_valid || !GlobalSession)
            return Fail(CompilerResult::ErrorNotInitialized,
                "ShaderCompiler is not initialized. Call Init() first.");

        if (handle >= MySessions.size() || !MySessions[handle].session)
            return Fail(CompilerResult::ErrorInvalidSession,
                "Invalid or already destroyed session handle.");

        MySession& mySession = MySessions[handle];
        slang::ISession* session = mySession.session.get();

        if (!HasText(info.srcPath))
            return Fail(CompilerResult::ErrorInvalidArgument, "srcPath is empty.");

        if (!HasText(info.outPath) || !HasText(info.outName))
            return Fail(CompilerResult::ErrorInvalidArgument,
                "outPath and outName must not be empty.");

        if (info.type != ShaderType::Module && !HasText(info.entryPoint))
            return Fail(CompilerResult::ErrorInvalidArgument,
                "entryPoint is required for Compute, Vert and Frag shaders.");

        SlangStage stage = SLANG_STAGE_NONE;
        if (info.type != ShaderType::Module)
        {
            stage = ToSlangStage(info.type);
            if (stage == SLANG_STAGE_NONE)
                return Fail(CompilerResult::ErrorInvalidArgument,
                    "Unknown or unsupported ShaderType.");
        }

        std::vector<char> sourceBytes;
        std::string fileError;
        if (!ReadFileBytes(info.srcPath, sourceBytes, fileError))
            return Fail(CompilerResult::ErrorReadSource, std::move(fileError));

        const std::string source(sourceBytes.begin(), sourceBytes.end());

        // 主源文件每次都要按内容加载。预编译依赖已经在本会话中，Slang 的 import
        // 会直接使用它们；这里只编译主源文件，不负责依赖模块的构建。
        std::string moduleName = "__shader_entry__:";
        moduleName += std::filesystem::path(info.srcPath).generic_string();

        Slang::ComPtr<slang::IBlob> diagnostics;
        slang::IModule* mainModuleRaw = session->loadModuleFromSourceString(
            moduleName.c_str(),
            info.srcPath,
            source.c_str(),
            diagnostics.writeRef());

        if (!mainModuleRaw)
        {
            std::string message = std::string("Failed to load shader source '") +
                info.srcPath + "'.";
            AppendDiagnostics(message, diagnostics.get());
            return Fail(CompilerResult::ErrorReadSource, std::move(message));
        }

        // loadModuleFromSourceString 返回借用指针，不能直接 attach 接管。
        Slang::ComPtr<slang::IModule> mainModule(mainModuleRaw);

        // 模块阶段只生成可在之后会话中加载的序列化产物。
        if (info.type == ShaderType::Module)
        {
            diagnostics.setNull();
            Slang::ComPtr<slang::IBlob> serialized;
            const SlangResult serializeResult =
                mainModule->serialize(serialized.writeRef());

            if (SLANG_FAILED(serializeResult) || !serialized)
            {
                std::string message = "Failed to serialize module '" +
                    std::string(info.srcPath) + "'.";
                AppendDiagnostics(message, diagnostics.get());
                return Fail(CompilerResult::ErrorSerializeModule, std::move(message));
            }

            std::filesystem::path outputPath;
            std::string pathError;
            if (!BuildOutputPath(info, ".slang-module", outputPath, pathError))
                return Fail(CompilerResult::ErrorInvalidArgument, std::move(pathError));

            if (!WriteFileBytes(
                    outputPath,
                    serialized->getBufferPointer(),
                    serialized->getBufferSize(),
                    pathError))
            {
                return Fail(CompilerResult::ErrorWriteOutput, std::move(pathError));
            }

            return CompilerResult::Success;
        }

        diagnostics.setNull();
        Slang::ComPtr<slang::IEntryPoint> entryPoint;
        const SlangResult entryPointResult = mainModule->findAndCheckEntryPoint(
            info.entryPoint,
            stage,
            entryPoint.writeRef(),
            diagnostics.writeRef());

        if (SLANG_FAILED(entryPointResult) || !entryPoint)
        {
            std::string message = std::string("Entry point '") + info.entryPoint +
                "' was not found or does not match the requested ShaderType.";
            AppendDiagnostics(message, diagnostics.get());
            return Fail(CompilerResult::ErrorEntryPointNotFound, std::move(message));
        }

        std::vector<Slang::ComPtr<slang::ITypeConformance>> conformanceKeepAlive;
        conformanceKeepAlive.reserve(info.conformanceTypeDatas.size());

        std::vector<slang::IComponentType*> components;
        components.reserve(2 + info.conformanceTypeDatas.size());
        components.push_back(mainModule.get());
        components.push_back(entryPoint.get());

        for (const ConformanceTypeData& conformanceData : info.conformanceTypeDatas)
        {
            if (!HasText(conformanceData.derivedName) ||
                !HasText(conformanceData.baseName))
            {
                return Fail(CompilerResult::ErrorInvalidArgument,
                    "Conformance derivedName/baseName must not be empty.");
            }

            slang::TypeReflection* derived = FindType(
                mainModule.get(),
                mySession.modules,
                conformanceData.derivedName);

            if (!derived)
            {
                return Fail(CompilerResult::ErrorTypeNotFound,
                    std::string("Cannot find conformance derived type '") +
                        conformanceData.derivedName + "'.");
            }

            slang::TypeReflection* base = FindType(
                mainModule.get(),
                mySession.modules,
                conformanceData.baseName);

            if (!base)
            {
                return Fail(CompilerResult::ErrorTypeNotFound,
                    std::string("Cannot find conformance base type '") +
                        conformanceData.baseName + "'.");
            }

            diagnostics.setNull();
            Slang::ComPtr<slang::ITypeConformance> conformance;
            const SlangResult conformanceResult =
                session->createTypeConformanceComponentType(
                    derived,
                    base,
                    conformance.writeRef(),
                    static_cast<SlangInt>(conformanceData.typeID),
                    diagnostics.writeRef());

            if (SLANG_FAILED(conformanceResult) || !conformance)
            {
                std::string message =
                    std::string("Failed to create type conformance '") +
                    conformanceData.derivedName + "' : '" +
                    conformanceData.baseName + "'.";
                AppendDiagnostics(message, diagnostics.get());
                return Fail(CompilerResult::ErrorCreateTypeConformance, std::move(message));
            }

            // 组合、链接和取代码期间必须保持 conformance 组件存活。
            conformanceKeepAlive.push_back(conformance);
            components.push_back(conformanceKeepAlive.back().get());
        }

        diagnostics.setNull();
        Slang::ComPtr<slang::IComponentType> composedProgram;
        const SlangResult composeResult = session->createCompositeComponentType(
            components.data(),
            static_cast<SlangInt>(components.size()),
            composedProgram.writeRef(),
            diagnostics.writeRef());

        if (SLANG_FAILED(composeResult) || !composedProgram)
        {
            std::string message = "Failed to compose shader components.";
            AppendDiagnostics(message, diagnostics.get());
            return Fail(CompilerResult::ErrorCreateComposite, std::move(message));
        }

        diagnostics.setNull();
        Slang::ComPtr<slang::IComponentType> linkedProgram;
        const SlangResult linkResult = composedProgram->link(
            linkedProgram.writeRef(),
            diagnostics.writeRef());

        if (SLANG_FAILED(linkResult) || !linkedProgram)
        {
            std::string message = "Failed to link shader program.";
            AppendDiagnostics(message, diagnostics.get());
            return Fail(CompilerResult::ErrorLink, std::move(message));
        }

        // targetIndex 与 CreateSession 中 targetDescs 的次序一致。
        std::size_t targetIndex = 0;
        for (Targets bit = 1; bit != 0 && bit <= static_cast<Targets>(GLSL); bit <<= 1)
        {
            if ((mySession.targets & bit) == 0)
                continue;

            const char* extension = bit == static_cast<Targets>(SPV)
                ? ".spv"
                : ".glsl";

            diagnostics.setNull();
            Slang::ComPtr<slang::IBlob> code;
            const SlangResult codeResult = linkedProgram->getEntryPointCode(
                0,
                static_cast<SlangInt>(targetIndex),
                code.writeRef(),
                diagnostics.writeRef());

            if (SLANG_FAILED(codeResult) || !code)
            {
                std::string message = std::string("Failed to generate ") +
                    extension + " shader code.";
                AppendDiagnostics(message, diagnostics.get());
                return Fail(CompilerResult::ErrorGetCode, std::move(message));
            }

            std::filesystem::path outputPath;
            std::string pathError;
            if (!BuildOutputPath(info, extension, outputPath, pathError))
                return Fail(CompilerResult::ErrorInvalidArgument, std::move(pathError));

            if (!WriteFileBytes(
                    outputPath,
                    code->getBufferPointer(),
                    code->getBufferSize(),
                    pathError))
            {
                return Fail(CompilerResult::ErrorWriteOutput, std::move(pathError));
            }

            ++targetIndex;
        }

        return CompilerResult::Success;
    }

    const char* ShaderCompiler::GetResultMessage(CompilerResult result)
    {
        switch (result)
        {
        case CompilerResult::Success:
            return "Success.";
        case CompilerResult::ShaderCompilerIsValid:
            return "ShaderCompiler is already initialized.";
        case CompilerResult::ErrorCreateGlobalSession:
            return "Failed to create the Slang global session.";
        case CompilerResult::Error:
            return "Unspecified compiler error.";
        case CompilerResult::ErrorNotInitialized:
            return "ShaderCompiler is not initialized. Call Init() first.";
        case CompilerResult::ErrorInvalidArgument:
            return "Invalid argument.";
        case CompilerResult::ErrorInvalidSession:
            return "Invalid or already destroyed session handle.";
        case CompilerResult::ErrorUnsupportedTarget:
            return "Unsupported or empty target mask.";
        case CompilerResult::ErrorCreateSession:
            return "Failed to create the Slang session.";
        case CompilerResult::ErrorReadSource:
            return "Failed to read or parse the shader source.";
        case CompilerResult::ErrorLoadModule:
            return "Failed to load a precompiled module into the session.";
        case CompilerResult::ErrorSerializeModule:
            return "Failed to serialize the compiled module.";
        case CompilerResult::ErrorEntryPointNotFound:
            return "The entry point was not found or does not match the ShaderType.";
        case CompilerResult::ErrorTypeNotFound:
            return "A conformance derived/base type could not be found.";
        case CompilerResult::ErrorCreateTypeConformance:
            return "Failed to create a type conformance component.";
        case CompilerResult::ErrorCreateComposite:
            return "Failed to compose shader components.";
        case CompilerResult::ErrorLink:
            return "Failed to link the shader program.";
        case CompilerResult::ErrorGetCode:
            return "Failed to generate target shader code.";
        case CompilerResult::ErrorWriteOutput:
            return "Failed to write the compiled output file.";
        default:
            return "Unknown compiler result.";
        }
    }

    const char* ShaderCompiler::GetLastErrorMessage()
    {
        return GLastErrorMessage.c_str();
    }

} // namespace INVENT
