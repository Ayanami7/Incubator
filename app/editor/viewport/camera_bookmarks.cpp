#include "app/editor/viewport/camera_bookmarks.h"

#include <rapidjson/document.h>
#include <rapidjson/error/en.h>
#include <rapidjson/prettywriter.h>
#include <rapidjson/stringbuffer.h>
#include <spdlog/fmt/fmt.h>

#include <algorithm>
#include <cmath>
#include <glm/gtc/constants.hpp>
#include <span>

#include "app/common/orbit_camera.h"
#include "runtime/core/utils/utf8.h"
#include "runtime/platform/fileio/fileio.h"
#include "runtime/scene/camera.h"

namespace Incubator::Editor
{
    namespace
    {
        constexpr float kMinDistance = 0.01f;
        constexpr float kMaxDistance = 1000000.0f;
        constexpr float kMinFovDegrees = 5.0f;
        constexpr float kMaxFovDegrees = 150.0f;
        constexpr float kMaxPitch = glm::half_pi<float>() - 0.005f;

        bool isFiniteVec3(const glm::vec3& v) noexcept
        {
            return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
        }

        std::string defaultSlotName(size_t index)
        {
            return fmt::format("Camera {}", index + 1);
        }

        bool readFloatField(const rapidjson::Value& obj, const char* key, float& out)
        {
            const auto it = obj.FindMember(key);
            if (it == obj.MemberEnd() || !it->value.IsNumber())
                return false;
            const double val = it->value.GetDouble();
            if (!std::isfinite(val))
                return false;
            out = static_cast<float>(val);
            return true;
        }
    }  // namespace

    bool isValidCameraBookmark(const CameraBookmark& bookmark) noexcept
    {
        if (!isFiniteVec3(bookmark.target))
            return false;
        if (!std::isfinite(bookmark.yaw) || !std::isfinite(bookmark.pitch) || !std::isfinite(bookmark.distance) ||
            !std::isfinite(bookmark.fovDegrees))
            return false;
        if (bookmark.pitch <= -glm::half_pi<float>() || bookmark.pitch >= glm::half_pi<float>())
            return false;
        if (bookmark.distance < kMinDistance || bookmark.distance > kMaxDistance)
            return false;
        if (bookmark.fovDegrees < kMinFovDegrees || bookmark.fovDegrees > kMaxFovDegrees)
            return false;
        return true;
    }

    float shortestAngleDelta(float fromRadians, float toRadians) noexcept
    {
        constexpr float kTwoPi = glm::two_pi<float>();
        float diff = std::fmod(toRadians - fromRadians, kTwoPi);
        if (diff > glm::pi<float>())
            diff -= kTwoPi;
        else if (diff < -glm::pi<float>())
            diff += kTwoPi;
        return diff;
    }

    std::filesystem::path CameraBookmarkManager::projectBookmarksPath(const std::filesystem::path& projectRoot)
    {
        if (projectRoot.empty())
            return {};
        return (projectRoot / ".incubator" / "camera_bookmarks.json").lexically_normal();
    }

    CameraBookmark CameraBookmarkManager::captureFromCamera(const App::OrbitCamera& orbit, const Scene::Camera& camera,
                                                            std::string name)
    {
        CameraBookmark bookmark;
        bookmark.name = std::move(name);
        bookmark.target = orbit.target();
        bookmark.yaw = orbit.yaw();
        bookmark.pitch = std::clamp(orbit.pitch(), -kMaxPitch, kMaxPitch);
        bookmark.distance = std::clamp(orbit.distance(), kMinDistance, kMaxDistance);
        bookmark.fovDegrees = std::clamp(glm::degrees(camera.perspective().verticalFov), kMinFovDegrees, kMaxFovDegrees);
        return bookmark;
    }

    void CameraBookmarkManager::applyToCamera(const CameraBookmark& bookmark, App::OrbitCamera& orbit,
                                              Scene::Camera& camera)
    {
        if (!isValidCameraBookmark(bookmark))
            return;
        orbit.setOrbitState(camera, bookmark.target, bookmark.yaw, bookmark.pitch, bookmark.distance,
                            glm::radians(bookmark.fovDegrees));
    }

    void CameraBookmarkManager::setActiveSceneKey(std::string_view sceneKey)
    {
        std::string normalized = sceneKey.empty() ? std::string(UNSAVED_SCENE_KEY) : std::string(sceneKey);
        std::replace(normalized.begin(), normalized.end(), '\\', '/');
        if (activeSceneKey_ != normalized)
        {
            activeSceneKey_ = std::move(normalized);
            cancelFlight();
        }
    }

    const CameraBookmark* CameraBookmarkManager::slot(size_t index) const noexcept
    {
        if (index >= MAX_SLOTS)
            return nullptr;
        const auto it = scenes_.find(activeSceneKey_);
        if (it == scenes_.end() || !it->second[index].has_value())
            return nullptr;
        return &(*it->second[index]);
    }

    bool CameraBookmarkManager::saveSlot(size_t index, CameraBookmark bookmark)
    {
        if (index >= MAX_SLOTS || !isValidCameraBookmark(bookmark))
            return false;
        if (bookmark.name.empty())
            bookmark.name = defaultSlotName(index);
        scenes_[activeSceneKey_][index] = std::move(bookmark);
        return true;
    }

    bool CameraBookmarkManager::removeSlot(size_t index)
    {
        if (index >= MAX_SLOTS)
            return false;
        const auto it = scenes_.find(activeSceneKey_);
        if (it == scenes_.end() || !it->second[index].has_value())
            return false;
        it->second[index].reset();
        return true;
    }

    std::optional<size_t> CameraBookmarkManager::findFirstEmptySlot() const noexcept
    {
        const auto it = scenes_.find(activeSceneKey_);
        if (it == scenes_.end())
            return 0u;
        for (size_t i = 0; i < MAX_SLOTS; ++i)
        {
            if (!it->second[i].has_value())
                return i;
        }
        return std::nullopt;
    }

    void CameraBookmarkManager::clearAll() noexcept
    {
        scenes_.clear();
        cancelFlight();
    }

    bool CameraBookmarkManager::loadFromFile(FileIO::FileIO& fileIO, const std::filesystem::path& filePath,
                                             std::string* errorMessage)
    {
        if (errorMessage)
            errorMessage->clear();
        if (filePath.empty())
            return true;
        try
        {
            if (!fileIO.exists(filePath) || fileIO.directoryExists(filePath))
                return true;
            auto handle = fileIO.open(filePath, FileIO::OpenMode::Read, FileIO::ShareMode::Read);
            if (!handle)
            {
                if (errorMessage)
                    *errorMessage = "Cannot open camera bookmarks file for reading";
                return false;
            }
            const uint64_t size = handle->size();
            if (size == 0)
                return true;
            if (size > 2u * 1024u * 1024u)
            {
                if (errorMessage)
                    *errorMessage = "Camera bookmarks file exceeds size limit";
                return false;
            }
            std::string json(static_cast<size_t>(size), '\0');
            const size_t read =
                handle->read(std::span<uint8_t>(reinterpret_cast<uint8_t*>(json.data()), json.size()));
            json.resize(read);

            rapidjson::Document doc;
            doc.Parse(json.c_str(), json.size());
            if (doc.HasParseError() || !doc.IsObject())
            {
                if (errorMessage)
                {
                    *errorMessage = fmt::format("Invalid camera bookmarks JSON: {}",
                                                doc.HasParseError() ? rapidjson::GetParseError_En(doc.GetParseError())
                                                                    : "root must be an object");
                }
                return false;
            }

            const auto scenesIt = doc.FindMember("scenes");
            if (scenesIt == doc.MemberEnd() || !scenesIt->value.IsObject())
            {
                if (errorMessage)
                    *errorMessage = "Camera bookmarks JSON missing 'scenes' object";
                return false;
            }

            std::map<std::string, SlotArray> loaded;
            for (auto sceneIt = scenesIt->value.MemberBegin(); sceneIt != scenesIt->value.MemberEnd(); ++sceneIt)
            {
                if (!sceneIt->name.IsString() || !sceneIt->value.IsArray())
                    continue;
                std::string key(sceneIt->name.GetString(), sceneIt->name.GetStringLength());
                std::replace(key.begin(), key.end(), '\\', '/');
                SlotArray slots{};
                const auto& arr = sceneIt->value;
                for (rapidjson::SizeType i = 0; i < arr.Size() && i < MAX_SLOTS; ++i)
                {
                    const auto& item = arr[i];
                    if (item.IsNull() || !item.IsObject())
                        continue;
                    CameraBookmark bm;
                    if (const auto nameIt = item.FindMember("name"); nameIt != item.MemberEnd() && nameIt->value.IsString())
                        bm.name.assign(nameIt->value.GetString(), nameIt->value.GetStringLength());
                    const auto targetIt = item.FindMember("target");
                    if (targetIt == item.MemberEnd() || !targetIt->value.IsArray() || targetIt->value.Size() != 3u)
                        continue;
                    if (!targetIt->value[0].IsNumber() || !targetIt->value[1].IsNumber() ||
                        !targetIt->value[2].IsNumber())
                        continue;
                    bm.target = {static_cast<float>(targetIt->value[0].GetDouble()),
                                 static_cast<float>(targetIt->value[1].GetDouble()),
                                 static_cast<float>(targetIt->value[2].GetDouble())};
                    if (!readFloatField(item, "yaw", bm.yaw) || !readFloatField(item, "pitch", bm.pitch) ||
                        !readFloatField(item, "distance", bm.distance) ||
                        !readFloatField(item, "fovDegrees", bm.fovDegrees))
                        continue;
                    if (!isValidCameraBookmark(bm))
                        continue;
                    if (bm.name.empty())
                        bm.name = defaultSlotName(i);
                    slots[i] = std::move(bm);
                }
                loaded[std::move(key)] = std::move(slots);
            }
            scenes_ = std::move(loaded);
            return true;
        }
        catch (const std::exception& error)
        {
            if (errorMessage)
                *errorMessage = error.what();
            return false;
        }
    }

    bool CameraBookmarkManager::saveToFile(FileIO::FileIO& fileIO, const std::filesystem::path& filePath,
                                           std::string* errorMessage) const
    {
        if (errorMessage)
            errorMessage->clear();
        if (filePath.empty())
        {
            if (errorMessage)
                *errorMessage = "Camera bookmarks file path is empty";
            return false;
        }
        try
        {
            std::error_code ec;
            const auto parent = filePath.parent_path();
            if (!parent.empty())
                std::filesystem::create_directories(parent, ec);

            rapidjson::StringBuffer buffer;
            rapidjson::PrettyWriter<rapidjson::StringBuffer> writer(buffer);
            writer.StartObject();
            writer.Key("version");
            writer.Int(1);
            writer.Key("scenes");
            writer.StartObject();
            for (const auto& [key, slots] : scenes_)
            {
                bool anyPresent = false;
                for (const auto& entry : slots)
                    anyPresent |= entry.has_value();
                if (!anyPresent)
                    continue;
                writer.Key(key.c_str(), static_cast<rapidjson::SizeType>(key.size()));
                writer.StartArray();
                for (size_t i = 0; i < MAX_SLOTS; ++i)
                {
                    if (!slots[i].has_value())
                    {
                        writer.Null();
                        continue;
                    }
                    const auto& bm = *slots[i];
                    writer.StartObject();
                    writer.Key("name");
                    writer.String(bm.name.c_str(), static_cast<rapidjson::SizeType>(bm.name.size()));
                    writer.Key("target");
                    writer.StartArray();
                    writer.Double(bm.target.x);
                    writer.Double(bm.target.y);
                    writer.Double(bm.target.z);
                    writer.EndArray();
                    writer.Key("yaw");
                    writer.Double(bm.yaw);
                    writer.Key("pitch");
                    writer.Double(bm.pitch);
                    writer.Key("distance");
                    writer.Double(bm.distance);
                    writer.Key("fovDegrees");
                    writer.Double(bm.fovDegrees);
                    writer.EndObject();
                }
                writer.EndArray();
            }
            writer.EndObject();
            writer.EndObject();

            const auto mode = static_cast<FileIO::OpenMode>(static_cast<uint8_t>(FileIO::OpenMode::Write) |
                                                            static_cast<uint8_t>(FileIO::OpenMode::Create) |
                                                            static_cast<uint8_t>(FileIO::OpenMode::Truncate));
            auto handle = fileIO.open(filePath, mode, FileIO::ShareMode::Exclusive);
            if (!handle)
            {
                if (errorMessage)
                    *errorMessage = fmt::format("Cannot open '{}' for writing", Utils::Utf8::toUtf8String(filePath));
                return false;
            }
            const std::span<const uint8_t> payload(reinterpret_cast<const uint8_t*>(buffer.GetString()),
                                                   buffer.GetSize());
            const size_t written = handle->write(payload);
            handle->flush();
            if (written != payload.size())
            {
                if (errorMessage)
                    *errorMessage = fmt::format("Incomplete write to '{}'", Utils::Utf8::toUtf8String(filePath));
                return false;
            }
            return true;
        }
        catch (const std::exception& error)
        {
            if (errorMessage)
                *errorMessage = error.what();
            return false;
        }
    }

    bool CameraBookmarkManager::startFlight(const CameraBookmark& from, const CameraBookmark& to,
                                            double durationSeconds)
    {
        if (!isValidCameraBookmark(from) || !isValidCameraBookmark(to))
            return false;
        flight_.start = from;
        flight_.target = to;
        flight_.elapsed = 0.0;
        flight_.duration = (std::isfinite(durationSeconds) && durationSeconds > 0.0) ? durationSeconds : 0.0;
        flight_.active = true;
        return true;
    }

    void CameraBookmarkManager::cancelFlight() noexcept
    {
        flight_.active = false;
        flight_.elapsed = 0.0;
    }

    std::optional<CameraBookmark> CameraBookmarkManager::updateFlight(double deltaSeconds)
    {
        if (!flight_.active)
            return std::nullopt;
        if (std::isfinite(deltaSeconds) && deltaSeconds > 0.0)
            flight_.elapsed += deltaSeconds;

        if (flight_.duration <= 0.0 || flight_.elapsed >= flight_.duration)
        {
            CameraBookmark endState = flight_.target;
            cancelFlight();
            return endState;
        }

        const float rawT = static_cast<float>(std::clamp(flight_.elapsed / flight_.duration, 0.0, 1.0));
        const float inv = 1.0f - rawT;
        const float eased = 1.0f - inv * inv * inv;  // Cubic Ease-Out

        CameraBookmark state;
        state.name = flight_.target.name;
        state.target = flight_.start.target + (flight_.target.target - flight_.start.target) * eased;
        state.yaw = flight_.start.yaw + shortestAngleDelta(flight_.start.yaw, flight_.target.yaw) * eased;
        state.pitch = flight_.start.pitch + (flight_.target.pitch - flight_.start.pitch) * eased;
        state.distance = flight_.start.distance + (flight_.target.distance - flight_.start.distance) * eased;
        state.fovDegrees = flight_.start.fovDegrees + (flight_.target.fovDegrees - flight_.start.fovDegrees) * eased;
        return state;
    }
}  // namespace Incubator::Editor
