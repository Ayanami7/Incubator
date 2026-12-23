#pragma once

#include <memory>
#include <string>
#include <string_view>

namespace Incubator::Game
{
    /// @brief 受保护 Lua 文本块执行结果。
    struct ScriptExecuteResult
    {
        bool ok = false;
        std::string error;
    };

    /// @brief 管理单个 Lua 5.5.1 虚拟机实例，提供隔离环境与受保护的文本块执行。
    /// @note 公开头文件不暴露 Lua 头文件或裸 lua_State*，仅在内部实现使用原生 C API。
    class ScriptRuntime
    {
    public:
        ScriptRuntime();
        ~ScriptRuntime();

        ScriptRuntime(const ScriptRuntime&) = delete;
        ScriptRuntime& operator=(const ScriptRuntime&) = delete;
        ScriptRuntime(ScriptRuntime&&) noexcept;
        ScriptRuntime& operator=(ScriptRuntime&&) noexcept;

        /// @brief 按长度加载并受保护地执行 UTF-8 Lua 文本块（拒绝字节码）。
        /// @param source UTF-8 源码文本。
        /// @param virtualPath 资产虚拟路径，用作 Lua chunk 名（内部以 `@` 前缀标识）。
        /// @return 执行成功时 ok 为 true；失败时 ok 为 false，error 含虚拟路径与可用行号。
        ScriptExecuteResult executeChunk(std::string_view source, std::string_view virtualPath);

        /// @brief 返回当前 Lua 栈深度，用于校验受保护调用前后的栈平衡。
        int stackTop() const noexcept;

    private:
        struct Impl;
        std::unique_ptr<Impl> impl_;
    };
}  // namespace Incubator::Game
