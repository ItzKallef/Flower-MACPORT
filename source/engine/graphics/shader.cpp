#include "shader.h"
#include "graphics.h"
#include "../engine.h"
#include "spirv_reflect.h"
#include <utils/compile_random.h>

#include <fstream>
#if _WIN32
    #include <shellapi.h>
    #pragma warning(disable : 6387)
#else
    #include <spawn.h>
    #include <sys/wait.h>
    #include <unistd.h>
    extern char** environ;
#endif

namespace engine
{
    static AutoCVarString cVarShaderCompilerPath(
        "r.RHI.ShaderCompilerPath",
        "Shader compiler store path, relative to install path.",
        "RHI",
        "tool/glslc.exe",
        CVarFlags::ReadOnly
    );

#ifdef APP_DEBUG
    static AutoCVarBool cVarShaderSourceDebug(
        "r.RHI.ShaderSourceDebug",
        "Enable shader source debug or not.",
        "RHI",
        true,
        CVarFlags::ReadAndWrite
    );
#endif

    static AutoCVarBool cVarShaderSkipIfCacheExist(
        "r.RHI.ShaderSkipIfCacheExist",
        "Shader skip if shader cache exist.",
        "RHI",
        true,
        CVarFlags::ReadOnly
    );

#if !_WIN32
    // Shader compiler discovery on macOS / Linux.
    // Order: configured path (".exe" stripped) -> $VULKAN_SDK/bin/glslc -> glslc in PATH.
    static std::string findShaderCompilerPosix(std::string configured)
    {
        namespace fs = std::filesystem;

        if (configured.size() > 4 && configured.compare(configured.size() - 4, 4, ".exe") == 0)
        {
            configured.resize(configured.size() - 4);
        }

        std::error_code ec;
        if (!configured.empty() && fs::exists(fs::absolute(configured), ec))
        {
            return fs::absolute(configured).string();
        }

        if (const char* sdk = std::getenv("VULKAN_SDK"))
        {
            const auto sdkGlslc = fs::path(sdk) / "bin" / "glslc";
            if (fs::exists(sdkGlslc, ec))
            {
                return sdkGlslc.string();
            }
        }

        // Fallback to PATH, posix_spawnp will search it.
        return "glslc";
    }

    static std::string wideToUtf8(const std::wstring& in)
    {
        std::string out;
        if constexpr (sizeof(wchar_t) == 4)
        {
            utf8::utf32to8(in.begin(), in.end(), std::back_inserter(out));
        }
        else
        {
            utf8::utf16to8(in.begin(), in.end(), std::back_inserter(out));
        }
        return out;
    }

    // Run compiler without a shell, return process exit code (-1 on spawn failure).
    static int runProcessPosix(const std::vector<std::string>& args)
    {
        std::vector<char*> argv;
        argv.reserve(args.size() + 1);
        for (const auto& a : args)
        {
            argv.push_back(const_cast<char*>(a.c_str()));
        }
        argv.push_back(nullptr);

        pid_t pid = 0;
        if (posix_spawnp(&pid, argv[0], nullptr, nullptr, argv.data(), environ) != 0)
        {
            return -1;
        }

        int status = 0;
        if (waitpid(pid, &status, 0) < 0)
        {
            return -1;
        }
        return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    }
#endif

    const std::array<ShaderStageInfoForCompile, kMaxShaderStage> engine::kShaderCompileInfos =
    { {
        { L"vert", L"VERTEX_SHADER"  },
        { L"frag", L"PIXEL_SHADER"   },
        { L"comp", L"COMPUTE_SHADER" },
    } };

    VkShaderModule ShaderCache::createShaderModule(const ShaderVariant& variant, bool bRecompile) const
    {
        ZoneScoped;

        constexpr size_t kCompileValue = Dynlec::CTRandomTimeSeed;

        const auto compilerPath = std::filesystem::absolute(cVarShaderCompilerPath.get());
        const auto shaderPath = std::filesystem::absolute(variant.m_path);
        const auto saveFolderPath = std::filesystem::absolute(kShaderCacheFolder);

        auto saveName = shaderPath.filename().wstring() + std::to_wstring(hashCombine(kCompileValue, variant.getHash()));
        const auto saveShaderPath = saveFolderPath / saveName;

        if ((!bRecompile) && (std::filesystem::exists(saveShaderPath) && cVarShaderSkipIfCacheExist.get()))
        {

        }
        else
        {
            LOG_RHI_TRACE("Compiling shader {0} with uuid {1}...", shaderPath.filename().string(), std::to_string(variant.getHash()));
            uint64_t compileResult = 0U;
#if _WIN32
            while (true)
            {

                const auto& exePath = compilerPath.wstring();
                const auto& defineInfo = kShaderCompileInfos[size_t(variant.m_shaderStage)];

                std::wstring params =
                    std::format(L"-fshader-stage={} --target-env=vulkan1.3 -D{}", defineInfo.name, defineInfo.basicDefined);

                for (const auto& macro : variant.m_macroSet)
                {
                    params = std::format(L"{} -D{}", params, macro);
                }

#ifdef APP_DEBUG
                // Generate source level debug info for shader, use for nsight or renderdoc.
                if (cVarShaderSourceDebug.get())
                {
                    params = std::format(L"{} -g", params);
                }
#endif

                for (const auto& keyValue : variant.m_keyMap)
                {
                    params = std::format(L"{} -D{}={}", params, keyValue.first, std::to_wstring(keyValue.second));
                }

                //Use escaped double quotes " to enclose the path to avoid tokenization issues caused by spaces
                params = std::format(L"{} \"{}\" -O -o \"{}\"", params, shaderPath.wstring(), saveShaderPath.wstring());

                {
                    SHELLEXECUTEINFO ShExecInfo = { 0 };
                    ShExecInfo.cbSize = sizeof(SHELLEXECUTEINFO);
                    ShExecInfo.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NO_CONSOLE;
                    ShExecInfo.hwnd = NULL;
                    ShExecInfo.lpVerb = NULL;
                    ShExecInfo.lpFile = exePath.c_str();
                    ShExecInfo.lpParameters = params.c_str();
                    ShExecInfo.lpDirectory = NULL;
                    ShExecInfo.nShow = SW_HIDE;
                    ShExecInfo.hInstApp = NULL;
                    ShellExecuteEx(&ShExecInfo);
                    WaitForSingleObject(ShExecInfo.hProcess, INFINITE);

                    DWORD OutCompileResult = { 0 };
                    GetExitCodeProcess(ShExecInfo.hProcess, &OutCompileResult);
                    CloseHandle(ShExecInfo.hProcess);
                    compileResult = (uint64_t)OutCompileResult;
                }

                if (compileResult)
                {
                    MessageBox(NULL, L"Shader compile error, see log output, please fix me and recompile...",
                        L"ShaderCompiler", MB_OK);
                }
                else
                {
                    break;
                }
            }
#else
            {
                const auto& defineInfo = kShaderCompileInfos[size_t(variant.m_shaderStage)];

                std::vector<std::string> args;
                args.push_back(findShaderCompilerPosix(cVarShaderCompilerPath.get()));
                args.push_back("-fshader-stage=" + wideToUtf8(defineInfo.name));
                args.push_back("--target-env=vulkan1.3");
                args.push_back("-D" + wideToUtf8(defineInfo.basicDefined));

                for (const auto& macro : variant.m_macroSet)
                {
                    args.push_back("-D" + wideToUtf8(macro));
                }

#ifdef APP_DEBUG
                // Generate source level debug info for shader.
                if (cVarShaderSourceDebug.get())
                {
                    args.push_back("-g");
                }
#endif

                for (const auto& keyValue : variant.m_keyMap)
                {
                    args.push_back("-D" + wideToUtf8(keyValue.first) + "=" + std::to_string(keyValue.second));
                }

                args.push_back(shaderPath.string());
                args.push_back("-O");
                args.push_back("-o");
                args.push_back(saveShaderPath.string());

                compileResult = (uint64_t)(int64_t)runProcessPosix(args);
                if (compileResult)
                {
                    LOG_RHI_FATAL("Shader compile error ({}), see compiler output above. compiler: {}, shader: {}. "
                                  "Install the Vulkan SDK (glslc) and set VULKAN_SDK, or put glslc in install/tool/ or PATH.",
                                  (int64_t)compileResult, args[0], shaderPath.string());
                }
            }
#endif
        }

        auto file = std::ifstream(saveShaderPath, std::ios::binary);
        if (file.bad())
        {
            LOG_RHI_FATAL("Open shader compile result file: {} failed.", utf8::utf16to8(saveShaderPath.u16string()));
            return nullptr;
        }

        file.seekg(0, std::ios::end);
        int length = (int)file.tellg();

        std::vector<char> opcodes(length);
        file.seekg(0, std::ios::beg);
        file.read((char*)opcodes.data(), length);

        VkShaderModuleCreateInfo ci{};
        ci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        ci.codeSize = length;
        ci.pCode = (uint32_t*)opcodes.data();

        VkShaderModule shaderModule;
        RHICheck(vkCreateShaderModule(getDevice(), &ci, nullptr, &shaderModule));

        return shaderModule;
    }

    VkShaderModule ShaderCache::getShader(const ShaderVariant& variant, bool bReload, bool bRecompile)
    {
        const auto hash = variant.getHash();
        const bool bExist = m_moduleCache.contains(hash);
        if (bExist && bReload)
        {
            releaseModule(m_moduleCache[hash]);
        }

        const bool bLoad = (bReload) || (!bExist);
        if (bLoad)
        {
            m_moduleCache[hash] = createShaderModule(variant, bRecompile);
        }

        return m_moduleCache[hash];
    }

    void ShaderCache::release(bool bDeleteFiles)
    {
        for (auto& shaders : m_moduleCache)
        {
            releaseModule(shaders.second);
        }
        m_moduleCache.clear();

        if (bDeleteFiles)
        {
            // Clean all shader cache file force recompile.
            const auto saveFolderPath = std::filesystem::absolute(kShaderCacheFolder);
            for (const auto& entry : std::filesystem::directory_iterator(saveFolderPath))
            {
                std::filesystem::remove_all(entry.path());
            }
        }
    }

    void ShaderCache::releaseModule(VkShaderModule shader)
    {
        vkDestroyShaderModule(getDevice(), shader, nullptr);
    }

    size_t ShaderVariant::getHash() const
    {
        std::filesystem::path absolutePath = std::filesystem::absolute(m_path);
        CHECK(std::filesystem::exists(absolutePath));

        size_t hash = std::hash<std::filesystem::path>{}(absolutePath);

        hash = hashCombine(hash, std::hash<size_t>{}(size_t(m_shaderStage)));

        for (const auto& macro : m_macroSet)
        {
            hash = hashCombine(hash, std::hash<std::wstring>{}(macro));
        }

        for (const auto& pair : m_keyMap)
        {
            hash = hashCombine(hash, std::hash<std::wstring>{}(pair.first));
            hash = hashCombine(hash, std::hash<int32_t>{}(pair.second));
        }

        return hash;
    }
}