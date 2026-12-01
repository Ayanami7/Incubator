#pragma once

#include <spdlog/sinks/base_sink.h>

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include "runtime/core/log/logger.h"

namespace Incubator::Editor
{
    /// @brief 编辑器内嵌日志面板缓存的单条日志记录。
    struct LogEntry
    {
        uint64_t sequence = 0;
        Log::Level level = Log::Level::INFO;
        std::string logger;
        std::string message;
    };

    /// @brief 零 ImGui 依赖的线程安全编辑器日志环形缓冲，挂接至 Log::Registry 全局分发器。
    class EditorLogBuffer
    {
    public:
        explicit EditorLogBuffer(size_t capacity = 512) : capacity_(std::max<size_t>(1, capacity)) {}

        ~EditorLogBuffer()
        {
            detach();
        }

        EditorLogBuffer(const EditorLogBuffer&) = delete;
        EditorLogBuffer& operator=(const EditorLogBuffer&) = delete;

        /// @brief 将缓冲 sink 挂载到 Log::Registry（幂等）。
        void attach()
        {
            if (sink_)
                return;
            sink_ = std::make_shared<BufferSink>(*this);
            Log::Registry::addSink(sink_);
        }

        /// @brief 从 Log::Registry 卸载缓冲 sink（幂等）。
        void detach()
        {
            if (!sink_)
                return;
            Log::Registry::removeSink(sink_);
            sink_.reset();
        }

        /// @brief 清空已缓存日志条目。
        void clear()
        {
            std::lock_guard<std::mutex> lock(mutex_);
            entries_.clear();
        }

        /// @brief 返回当前缓存日志条目的只读快照（按时间先后排序）。
        std::vector<LogEntry> snapshot() const
        {
            std::lock_guard<std::mutex> lock(mutex_);
            return {entries_.begin(), entries_.end()};
        }

        /// @brief 返回当前缓存日志条数。
        size_t size() const
        {
            std::lock_guard<std::mutex> lock(mutex_);
            return entries_.size();
        }

        /// @brief 返回已写入的总序号（用于界面检测新日志以触发自动滚底）。
        uint64_t lastSequence() const
        {
            std::lock_guard<std::mutex> lock(mutex_);
            return nextSequence_;
        }

        /// @brief 判断日志条目是否满足最低级别与关键字（忽略大小写）筛选条件。
        static bool matchesFilter(const LogEntry& entry, Log::Level minLevel, std::string_view keyword)
        {
            if (static_cast<int>(entry.level) < static_cast<int>(minLevel))
                return false;
            if (keyword.empty())
                return true;
            const auto toLower = [](std::string_view text) {
                std::string out(text);
                for (char& ch : out)
                    ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                return out;
            };
            const std::string needle = toLower(keyword);
            return toLower(entry.logger).find(needle) != std::string::npos ||
                   toLower(entry.message).find(needle) != std::string::npos;
        }

    private:
        static Log::Level mapLevel(spdlog::level::level_enum level) noexcept
        {
            switch (level)
            {
                case spdlog::level::trace:
                    return Log::Level::TRACE;
                case spdlog::level::debug:
                    return Log::Level::DEBUG;
                case spdlog::level::info:
                    return Log::Level::INFO;
                case spdlog::level::warn:
                    return Log::Level::WARN;
                case spdlog::level::err:
                    return Log::Level::ERROR;
                case spdlog::level::critical:
                    return Log::Level::CRITICAL;
                case spdlog::level::off:
                    return Log::Level::OFF;
                default:
                    return Log::Level::INFO;
            }
        }

        void push(Log::Level level, std::string_view logger, std::string_view message)
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (entries_.size() >= capacity_)
                entries_.pop_front();
            entries_.push_back({++nextSequence_, level, std::string(logger), std::string(message)});
        }

        class BufferSink final : public spdlog::sinks::base_sink<std::mutex>
        {
        public:
            explicit BufferSink(EditorLogBuffer& owner) : owner_(owner) {}

        protected:
            void sink_it_(const spdlog::details::log_msg& msg) override
            {
                owner_.push(mapLevel(msg.level), std::string_view(msg.logger_name.data(), msg.logger_name.size()),
                            std::string_view(msg.payload.data(), msg.payload.size()));
            }
            void flush_() override {}

        private:
            EditorLogBuffer& owner_;
        };

        size_t capacity_ = 512;
        mutable std::mutex mutex_;
        std::deque<LogEntry> entries_;
        uint64_t nextSequence_ = 0;
        std::shared_ptr<BufferSink> sink_;
    };
}  // namespace Incubator::Editor
