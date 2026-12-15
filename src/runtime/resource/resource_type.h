#pragma once

#include <cstdint>

#include "runtime/core/utils/hash.h"

namespace Incubator
{
    namespace Resource
    {
        /// @brief 资源类型
        ///
        /// 显式值为字符串 constHash，跨会话稳定；INVALID = 0 作为哨兵（无效类型）。
        /// 枚举值使用 UPPER_CASE，与 Log::Level 约定一致。
        enum class ResourceType : Utils::Hash
        {
            TEXTURE = Utils::constHash("TEXTURE"),
            /// @brief 引擎内置只读纹理（如默认 IBL/LUT），与项目纹理 TEXTURE 隔离存储避免同名冲突。
            ENGINE_TEXTURE = Utils::constHash("ENGINE_TEXTURE"),
            MODEL = Utils::constHash("MODEL"),
            SHADER = Utils::constHash("SHADER"),
            INVALID = 0
        };
    }  // namespace Resource
}  // namespace Incubator